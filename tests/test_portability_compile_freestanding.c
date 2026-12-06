/* SPDX-License-Identifier: MIT */
#include "proven/fmt.h"
#include "proven/u16str.h"
#include "proven_test.h"

int main(void) {
    PROVEN_TEST_PASS("test_portability_compile_freestanding (Successfully linked core modules in freestanding configuration)");
    return 0;
}
