/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_SYS_MP_H
#define PROVEN_SYS_MP_H

#include <stdbool.h>

/* Whether the processor has BMI2 and ADX (x86-64), which the assembly declared in
 * proven_sys_field.h needs. The answer does not change while the process runs. */
bool proven_sys_mp_available(void);

#endif /* PROVEN_SYS_MP_H */
