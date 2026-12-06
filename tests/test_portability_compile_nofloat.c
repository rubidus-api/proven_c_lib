/* SPDX-License-Identifier: MIT */
#include "proven/fmt.h"
#include "proven/u16str.h"
#include "proven_test.h"

int main(void) {
    PROVEN_TEST_PASS("test_portability_compile_nofloat (Successfully linked with PROVEN_FMT_NO_FLOAT)");
    return 0;
}
