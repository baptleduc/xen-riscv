/* SPDX-License-Identifier: GPL-2.0-or-later */

/*
 * RISC-V instruction emulation for trapped guest accesses
 */

#include <xen/bug.h>
#include <xen/errno.h>
#include <xen/sched.h>
#include <xen/types.h>

#include <asm/cpufeature.h>
#include <asm/csr.h>
#include <asm/current.h>
#include <asm/emulate.h>
#include <asm/guest_access.h>
#include <asm/mmio.h>
#include <asm/processor.h>
#include <asm/riscv_encoding.h>
#include <asm/traps.h>

/*
 * Determine the trapped load or store instruction which caused a guest MMIO
 * trap.
 */
struct decoded_insn {
    /* The instruction itself, and its length in bytes. */
    unsigned long insn;
    unsigned int insn_len;
    /* Width of the memory access, in bytes. */
    unsigned int len;
    /* Number of the register operand: rd for a load, rs2 for a store. */
    unsigned int reg;
    /* The access is a store rather than a load. */
    bool is_write;
    /* The load zero-extends its result rather than sign-extending it. */
    bool is_unsigned;
};

/*
 * The hardware-reported details of a guest page fault, gathered once by
 * handle_guest_page_fault() and passed down to the emulation of the faulted
 * access.
 */
struct guest_fault {
    /* The guest register state as saved on entry to do_trap(). */
    struct cpu_user_regs *regs;
    /* scause: a fetch, a load or a store/AMO guest page fault. */
    unsigned long cause;
    /*
     * htinst: the trapped instruction in its transformed form, or one of the
     * special values (zero, or a pseudoinstruction).
     */
    unsigned long htinst;
    /* htval: as written by hardware; see resolve_faulting_gpa(). */
    unsigned long htval;
    /* stval: the guest virtual address of the faulting access. */
    unsigned long stval;
    /* The faulting guest physical address, filled by resolve_faulting_gpa(). */
    paddr_t gpa;
};

static bool is_load_guest_page_fault(unsigned long scause)
{
    return scause == CAUSE_LOAD_GUEST_PAGE_FAULT;
}

static void advance_pc(struct cpu_user_regs *regs, unsigned int step)
{
    regs->sepc += step;
}

/*
 * The effective XLEN of the guest at the point of the trap: hstatus.VSXL for a
 * trap taken from VS-mode, vsstatus.UXL for one taken from VU-mode.
 *
 * VSXL is consulted whichever mode the trap came from, as it also gives the
 * width of vsstatus itself: where VSXL says 32, that register has no UXL field
 * to consult and VU-mode is 32-bit as well, there being nothing to configure.
 *
 * It is needed to decode a trapped instruction: the encodings which exist only
 * for XLEN=64 must not be recognized for a 32-bit guest. Besides those simply
 * being reserved there, the compressed ones are ambiguous: C.LD and C.FLW
 * share the encoding 0x6000 (mask 0xe003), and likewise C.SD/C.FSW,
 * C.LDSP/C.FLWSP and C.SDSP/C.FSWSP.
 *
 * IS_ENABLED() can't be used here as HSTATUS_VSXL is defined for
 * __riscv_xlen == 64 only, the field not existing on RV32 in the first place.
 */
static unsigned int guest_xlen(const struct cpu_user_regs *regs)
{
#ifdef CONFIG_RISCV_32
    return 32;
#else
    unsigned long xl = MASK_EXTR(regs->hstatus, HSTATUS_VSXL);

    if ( (xl == XLEN_FIELD_64) && !(regs->sstatus & SSTATUS_SPP) )
        xl = MASK_EXTR(csr_read(CSR_VSSTATUS), SSTATUS64_UXL);

    switch ( xl )
    {
    case XLEN_FIELD_32:
        return 32;

    case XLEN_FIELD_64:
        return 64;

    default:
        /*
         * The field holds nothing else in practice: XLEN_FIELD_128 would mean
         * RV128, which no implementation provides, and the only value left is
         * reserved. ASSERT_UNREACHABLE() being debug-only, a width still has
         * to be answered in release builds.
         *
         * Answer 32, that being the safe way to be wrong: the decoder then
         * fails to recognize the RV64-only encodings and emulation gives up.
         * Answering 64 for what may well be a 32-bit guest would instead have
         * it take C.FLW for C.LD and C.FSW for C.SD (see above), i.e. quietly
         * emulate an access of the wrong width against the wrong register.
         */
        ASSERT_UNREACHABLE();
        return 32;
    }
#endif
}

/*
 * Is @htinst one of the pseudoinstructions reported for a guest page fault
 * taken on an implicit memory access done for VS-stage address translation?
 *
 * All four values are recognized regardless of the hypervisor's XLEN: the
 * width they encode is that of a VS-stage PTE, i.e. it follows the guest's
 * paging mode (4 bytes for Sv32, 8 otherwise). On RV32 the 64-bit forms
 * simply never occur.
 */
static bool htinst_is_pseudo(unsigned long htinst)
{
    switch ( htinst )
    {
    case INSN_PSEUDO_VS_LOAD32:
    case INSN_PSEUDO_VS_STORE32:
    case INSN_PSEUDO_VS_LOAD64:
    case INSN_PSEUDO_VS_STORE64:
        return true;

    default:
        return false;
    }
}

/* Resolves the guest physical address the access faulted on into @gf->gpa. */
static void resolve_faulting_gpa(struct guest_fault *gf)
{
    /*
     * A zero htval is either a genuine fault on guest physical address 0-3, or
     * an implementation which does not report the address at all; only Shtvala
     * tells the two apart.
     *
     * TODO: where it is absent, recover the address in software rather than
     * giving up.
     */
    if ( !gf->htval &&
         !riscv_isa_extension_available(NULL, RISCV_ISA_EXT_shtvala) )
        panic("Shtvala isn't supported by h/w; s/w VS-stage walk required\n");

    /*
     * htval does not carry the two low bits of the address: for an explicit
     * access they are those of the faulting guest virtual address in stval,
     * and for an implicit access made for VS-stage translation they are zero.
     */
    gf->gpa = ((paddr_t)gf->htval << 2) |
              (htinst_is_pseudo(gf->htinst) ? 0 : (gf->stval & 3));
}

/*
 * Where the value of a decoded instruction's register operand is held.
 *
 * Relies on x0..x31 being laid out at the start of struct cpu_user_regs in
 * architectural register-number order; see the comment there.
 */
static unsigned long *guest_gpr(struct cpu_user_regs *regs, unsigned int reg)
{
    ASSERT(reg < 32);

    return REG_PTR(reg, 0, regs);
}

/*
 * Obtain the instruction which caused a guest MMIO trap, filling in
 * @di->insn and @di->insn_len. It either comes transformed in htinst, or has
 * to be fetched from guest memory.
 *
 * Returns true if the fetch faulted in turn; the resulting trap has then
 * already been redirected to the guest and there is nothing further for the
 * caller to do. Where it returns false, @di has been filled in and emulation
 * is to continue.
 */
static bool insn_fetch_faulted(const struct guest_fault *gf,
                               struct decoded_insn *di)
{
    unsigned long htinst = gf->htinst;

    /*
     * A pseudoinstruction says nothing about the instruction the guest was
     * executing, and comes with a guest physical address which isn't the one
     * that instruction accessed. handle_guest_page_fault() deals with such a
     * fault on its own, so no emulation can ever start for one.
     */
    ASSERT(!htinst_is_pseudo(htinst));

    if ( htinst & BIT(0, UL) )
    {
        /*
         * Bit[0] == 1 implies trapped instruction value is
         * transformed instruction or custom instruction.
         *
         * The transformation always yields the 32-bit format, with bits[1:0]
         * holding a marker instead of the original opcode bits: bit[0] set to
         * flag the transformation, bit[1] clear if the trapped instruction
         * was a compressed one. Restoring the opcode bits makes the value the
         * valid 32-bit encoding decode_ldst_insn() matches against. Its
         * INSN_MASK_C_* cases exist for the branch below, where a compressed
         * instruction is read from guest memory as is: a trapped one arrives
         * here already expanded to its 32-bit equivalent, and the opcode bits
         * just restored keep it from matching those cases anyway.
         *
         * The length then cannot come from the value anymore, only from
         * bit[1]. And only a 16- or a 32-bit instruction is ever reported
         * this way: the standard load and store instructions the hardware
         * transforms are all of one of these two lengths, anything else comes
         * as the zero special value handled below.
         */
        di->insn = htinst | INSN_16BIT_MASK;
        di->insn_len = (htinst & BIT(1, UL)) ? 4 : 2;
    }
    else
    {
        const struct cpu_user_regs *regs = gf->regs;
        struct trap_info utrap = {};

        /*
         * Bit[0] == 0 implies trapped instruction value is
         * zero or special value. With the pseudoinstructions ruled out
         * above, only zero is left: the instruction has to be read from
         * guest memory.
         */

        di->insn = riscv_read_guest(regs->sepc, true, &utrap);
        if ( utrap.scause )
        {
            /*
             * If during getting of trapped instruction a fault happen in
             * G-stage translation then CAUSE_LOAD_GUEST_PAGE_FAULT is
             * generated. Such faults during this operation is considered as
             * bus error.
             */
            if ( is_load_guest_page_fault(utrap.scause) )
                utrap.scause = CAUSE_FETCH_ACCESS;

            utrap.sepc = regs->sepc;

            trap_redirect(&utrap);

            return true;
        }

        /*
         * riscv_read_guest() fetches at most two halfwords, so a wider
         * encoding has been read in part only and cannot be decoded here.
         *
         * Report an illegal instruction, which is what the guest would have
         * got for such an encoding anyway: the ISA defines no instruction
         * wider than 32 bits.
         */
        if ( !INSN_IS_16BIT(di->insn) && !INSN_IS_32BIT(di->insn) )
        {
            utrap.sepc = regs->sepc;
            utrap.scause = CAUSE_ILLEGAL_INSTRUCTION;
            /*
             * stval is left zero: the spec allows that for an illegal
             * instruction, and only part of the instruction is in hand.
             */

            trap_redirect(&utrap);

            return true;
        }

        di->insn_len = INSN_LEN(di->insn);
    }

    return false;
}

/*
 * Decode the load or store instruction fetched into @di, filling in the
 * remaining fields of it (@di->insn and @di->insn_len are filled by
 * insn_fetch_faulted()).
 *
 * @xlen is the effective XLEN of the guest, needed as
 * the encodings which exist for XLEN=64 only must not be recognized for a
 * 32-bit guest.
 *
 * Returns false if the instruction is not a load or store which can be
 * emulated here.
 */
static bool decode_ldst_insn(struct decoded_insn *di, unsigned int xlen)
{
    unsigned long insn = di->insn;
    /* Register fields of the uncompressed forms ... */
    unsigned int rd = RV_RD(insn);
    unsigned int rs2 = RV_RS2(insn);
    /*
     * ... and of the compressed ones, where the 3-bit field selects one of
     * x8..x15, while the stack-pointer-relative forms have a full-width one.
     */
    unsigned int rs2s = RVC_RS2S(insn);
    unsigned int rs2c = RVC_RS2(insn);

    di->is_write = false;
    di->is_unsigned = false;
    di->reg = rd;

    if ( (insn & INSN_MASK_LB) == INSN_MATCH_LB )
        di->len = 1;
    else if ( (insn & INSN_MASK_LBU) == INSN_MATCH_LBU )
    {
        di->len = 1;
        di->is_unsigned = true;
    }
    else if ( (insn & INSN_MASK_LH) == INSN_MATCH_LH )
        di->len = 2;
    else if ( (insn & INSN_MASK_LHU) == INSN_MATCH_LHU )
    {
        di->len = 2;
        di->is_unsigned = true;
    }
    else if ( (insn & INSN_MASK_LW) == INSN_MATCH_LW )
        di->len = 4;
    else if ( xlen == 64 && (insn & INSN_MASK_LWU) == INSN_MATCH_LWU )
    {
        di->len = 4;
        di->is_unsigned = true;
    }
    else if ( (insn & INSN_MASK_C_LW) == INSN_MATCH_C_LW )
    {
        di->len = 4;
        di->reg = rs2s;
    }
    /* c.lwsp and c.ldsp are reserved with rd being x0. */
    else if ( (insn & INSN_MASK_C_LWSP) == INSN_MATCH_C_LWSP && rd )
        di->len = 4;
    else if ( xlen == 64 && (insn & INSN_MASK_LD) == INSN_MATCH_LD )
        di->len = 8;
    else if ( xlen == 64 && (insn & INSN_MASK_C_LD) == INSN_MATCH_C_LD )
    {
        di->len = 8;
        di->reg = rs2s;
    }
    else if ( xlen == 64 && (insn & INSN_MASK_C_LDSP) == INSN_MATCH_C_LDSP &&
              rd )
        di->len = 8;
    else if ( (insn & INSN_MASK_SB) == INSN_MATCH_SB )
    {
        di->len = 1;
        di->is_write = true;
        di->reg = rs2;
    }
    else if ( (insn & INSN_MASK_SH) == INSN_MATCH_SH )
    {
        di->len = 2;
        di->is_write = true;
        di->reg = rs2;
    }
    else if ( (insn & INSN_MASK_SW) == INSN_MATCH_SW )
    {
        di->len = 4;
        di->is_write = true;
        di->reg = rs2;
    }
    else if ( (insn & INSN_MASK_C_SW) == INSN_MATCH_C_SW )
    {
        di->len = 4;
        di->is_write = true;
        di->reg = rs2s;
    }
    else if ( (insn & INSN_MASK_C_SWSP) == INSN_MATCH_C_SWSP )
    {
        di->len = 4;
        di->is_write = true;
        di->reg = rs2c;
    }
    else if ( xlen == 64 && (insn & INSN_MASK_SD) == INSN_MATCH_SD )
    {
        di->len = 8;
        di->is_write = true;
        di->reg = rs2;
    }
    else if ( xlen == 64 && (insn & INSN_MASK_C_SD) == INSN_MATCH_C_SD )
    {
        di->len = 8;
        di->is_write = true;
        di->reg = rs2s;
    }
    else if ( xlen == 64 && (insn & INSN_MASK_C_SDSP) == INSN_MATCH_C_SDSP )
    {
        di->len = 8;
        di->is_write = true;
        di->reg = rs2c;
    }
    else
        return false;

    return true;
}

static int emulate_load(const struct guest_fault *gf)
{
    struct cpu_user_regs *regs = gf->regs;
    mmio_info_t info = { .is_write = false };
    struct decoded_insn di;
    unsigned int shift = 0;
    int rc;

    /* A fault taken re-reading the instruction is redirected to the guest. */
    if ( insn_fetch_faulted(gf, &di) )
        return 0;

    if ( !decode_ldst_insn(&di, guest_xlen(regs)) || di.is_write )
        return -EOPNOTSUPP;

    if ( !di.is_unsigned )
        shift = BITS_PER_BYTE * (sizeof(unsigned long) - di.len);

#ifdef EMULATE_LOAD_DEBUG
    gdprintk(XENLOG_DEBUG, "pc=%#lx, addr=%#"PRIpaddr", len=%u, shift=%u\n",
             regs->sepc, gf->gpa, di.len, shift);
#endif

    rc = do_mmio(&info, gf->gpa, di.len);
    if ( rc )
        return rc;

    /*
     * A load into x0 discards its result: writing regs->zero would break the
     * invariant that it reads as zero when x0 is a source operand elsewhere.
     */
    if ( di.reg )
        *guest_gpr(regs, di.reg) = (long)(info.data << shift) >> shift;

    advance_pc(regs, di.insn_len);

    return 0;
}

static int emulate_store(const struct guest_fault *gf)
{
    struct cpu_user_regs *regs = gf->regs;
    mmio_info_t info = { .is_write = true };
    struct decoded_insn di;
    int rc;

    if ( insn_fetch_faulted(gf, &di) )
        return 0;

    if ( !decode_ldst_insn(&di, guest_xlen(regs)) || !di.is_write )
        return -EOPNOTSUPP;

    info.data = *guest_gpr(regs, di.reg);

    rc = do_mmio(&info, gf->gpa, di.len);
    if ( rc )
        return rc;

    advance_pc(regs, di.insn_len);

    return 0;
}

static void inject_access_fault(const struct guest_fault *gf)
{
    struct trap_info utrap = {};

    switch ( gf->cause )
    {
    case CAUSE_FETCH_GUEST_PAGE_FAULT:
        utrap.scause = CAUSE_FETCH_ACCESS;
        break;

    case CAUSE_LOAD_GUEST_PAGE_FAULT:
        utrap.scause = CAUSE_LOAD_ACCESS;
        break;

    case CAUSE_STORE_GUEST_PAGE_FAULT:
        utrap.scause = CAUSE_STORE_ACCESS;
        break;

    default:
        domain_crash(current->domain, "Impossible cause (%#lx) in %s?\n",
                     gf->cause, __func__);
        return;
    }

    utrap.sepc = gf->regs->sepc;
    utrap.stval = gf->stval;

    trap_redirect(&utrap);
}

void handle_guest_page_fault(struct cpu_user_regs *regs, unsigned long cause)
{
    struct guest_fault gf = {
        .regs = regs,
        .cause = cause,
        .htinst = csr_read(CSR_HTINST),
        .htval = csr_read(CSR_HTVAL),
        .stval = csr_read(CSR_STVAL),
        .gpa = INVALID_PADDR,
    };
    int rc;

    /*
     * A guest-page fault may arise due to an implicit memory access during
     * first-stage (VS-stage) address translation, in which case a guest
     * physical address written to htval is that of the implicit memory
     * access that faulted - for example, the address of a VS-level page
     * table entry that could not be read. (The guest physical address
     * corresponding to the original virtual address is unknown when
     * VS-stage translation fails to complete)
     *
     * In such cases htinst reports one of the pseudoinstructions recognized
     * by htinst_is_pseudo(), and the fault requires separate handling (since
     * G-stage translation failed on an unpopulated/unmapped guest physical
     * address during a hardware page-table walk). To match bare hardware
     * behavior, we must inject an access fault of the ORIGINAL access type
     * (Instruction, Load, or Store/AMO) that initiated the address
     * translation.
     */
    if ( htinst_is_pseudo(gf.htinst) )
    {
        inject_access_fault(&gf);

        return;
    }

    resolve_faulting_gpa(&gf);

    switch ( cause )
    {
    case CAUSE_LOAD_GUEST_PAGE_FAULT:
        rc = emulate_load(&gf);
        break;

    case CAUSE_STORE_GUEST_PAGE_FAULT:
        rc = emulate_store(&gf);
        break;

    case CAUSE_FETCH_GUEST_PAGE_FAULT:
        /*
         * Guest is trying to reach unmapped/unpopulated or G-stage PTE doesn't
         * allow execution (X=0). Generate fetch fault in this case.
         */
        inject_access_fault(&gf);
        rc = 0;
        break;

    default:
        rc = -EOPNOTSUPP;
        ASSERT_UNREACHABLE();
        break;
    }

    if ( rc )
        domain_crash(current->domain,
                     "%s: unable to handle guest page fault (cause=%#lx) at "
                     "gpa %#"PRIpaddr"\n",
                     __func__, cause, gf.gpa);
}
