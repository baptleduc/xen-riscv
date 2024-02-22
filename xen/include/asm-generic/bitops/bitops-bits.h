/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_GENERIC_BITOPS_BITS_H_
#define _ASM_GENERIC_BITOPS_BITS_H_

#ifndef BITOP_BITS_PER_WORD
#define BITOP_BITS_PER_WORD     32
#endif

#ifndef BITOP_MASK
#define BITOP_MASK(nr)          (1U << ((nr) % BITOP_BITS_PER_WORD))
#endif

#ifndef BITOP_WORD
#define BITOP_WORD(nr)          ((nr) / BITOP_BITS_PER_WORD)
#endif

#ifndef BITOP_TYPE
typedef uint32_t bitops_uint_t;
#endif

#endif /* _ASM_GENERIC_BITOPS_BITS_H_ */
