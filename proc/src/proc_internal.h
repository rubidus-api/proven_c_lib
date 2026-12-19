/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_PROC_INTERNAL_H
#define PROVEN_PROC_INTERNAL_H

/*
 * The pure rules of proven_proc (RFC-0080 section 10): no system call, so tests/test_unit_proc
 * checks the Windows ones on every system. `win` selects the Windows rule where they differ.
 */

#include "proven/allocator.h"
#include "proven/types.h"

/* The command line CommandLineToArgvW and the C runtime read back as `argv`: argv[0] quoted
 * whole when it has a space or tab (a quote in it: INVALID_ARG), every other argument by the
 * backslash rule. *out is NUL-terminated, from `alloc`, *out_size bytes allocated.
 * INVALID_ARG also over 32,766 UTF-16 units. */
proven_err_t proven_proc_internal_win_line(proven_allocator_t alloc, const char *const *argv, char **out, proven_size_t *out_size);

/* The number of UTF-16 units of valid UTF-8 `s` (`n` bytes). */
proven_size_t proven_proc_internal_utf16_units(const char *s, proven_size_t n);

/* A Windows batch file: the last component ends in .bat or .cmd, case ignored, after trailing
 * dots and spaces (which Windows drops) are removed. */
bool proven_proc_internal_is_batch(const char *path, proven_size_t n);

/* An absolute path: '/' first (POSIX); "X:\", "X:/", "\\" or "//" first (Windows). */
bool proven_proc_internal_is_absolute(const char *path, proven_size_t n, bool win);

/* Whether the name has a separator ('/'; Windows also '\\' and ':'). */
bool proven_proc_internal_has_separator(const char *name, bool win);

/* The next usable entry of a PATH value at *cursor (advanced): empty and relative entries are
 * skipped (they mean the current folder); Windows strips quotes around an entry. False at the end. */
bool proven_proc_internal_path_next(const char **cursor, bool win, const char **entry, proven_size_t *len);

/* The value of `name` in a "NAME=value" list (Windows: name case ignored); NULL if absent. */
const char *proven_proc_internal_env_find(const char *const *list, proven_size_t n, const char *name, bool win);

/* The child's environment: `base` (none when `clear`), less `unset`, with `set` added or
 * replacing; every pointer borrowed from the inputs. Windows keeps the hidden "=C:" entries and
 * compares names with case ignored. *out from `alloc` (*out_size bytes), NULL-terminated.
 * INVALID_ARG for a set entry with no '=' or an empty name. */
proven_err_t proven_proc_internal_env_merge(proven_allocator_t alloc, const char *const *base, proven_size_t base_n,
                                            const char *const *set, const char *const *unset, bool clear, bool win,
                                            const char ***out, proven_size_t *out_n, proven_size_t *out_size);

#endif /* PROVEN_PROC_INTERNAL_H */
