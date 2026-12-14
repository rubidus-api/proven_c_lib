/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_REGEX_UMBRELLA_H
#define PROVEN_REGEX_UMBRELLA_H

/**
 * @file proven_regex.h
 * @brief Entry point for the regular-expression library, proven_regex (RFC-0075): patterns over
 *        UTF-8 text in time linear in the text. It stands on the base library's public headers
 *        alone and is built from the same tree, under one version.
 *
 * Its headers live in regex/include: add that directory to the include path, compile regex/src
 * with the base library, and proven.h includes this file too. No state; allocation only through
 * the caller's allocator. Part of the freestanding profile.
 */

#include "proven.h"
#include "proven/regex.h"

#endif /* PROVEN_REGEX_UMBRELLA_H */
