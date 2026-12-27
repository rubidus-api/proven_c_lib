/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_PLATFORM_SYS_PROC_H
#define PROVEN_PLATFORM_SYS_PROC_H

/**
 * @file proven_sys_proc.h
 * @brief The system calls of proven_proc (RFC-0080): spawning, pipes, waiting, killing, the
 *        environment and the executable check. The portable rules - PATH search, the environment
 *        merge, Windows quoting, the batch-file refusal - are in proc/src.
 */

#include "proven/allocator.h"
#include "proven/memory.h"
#include "proven/time.h"
#include "proven/types.h"

#if defined(_WIN32) || defined(_WIN64)
#define PROVEN_SYS_PROC_WINDOWS 1
#else
#define PROVEN_SYS_PROC_WINDOWS 0
#endif

#ifndef PROVEN_FREESTANDING

/* proven_proc_stdio_t's values, repeated here so the PAL needs no public proc header. */
enum { PROVEN_SYS_PROC_NULL = 0, PROVEN_SYS_PROC_PIPE, PROVEN_SYS_PROC_INHERIT, PROVEN_SYS_PROC_MERGE_OUT };

typedef struct {
    const char *program;            /* the resolved path, UTF-8 */
    const char *const *argv;        /* POSIX: the argv given (argv[0] as the caller wrote it) */
    const char *command_line;       /* Windows: the whole line, UTF-8 */
    const char *cwd;                /* NULL: this process's */
    const char *const *envp;        /* NULL: this process's, unchanged; else the whole list */
    proven_size_t env_count;
    int in, out, err;               /* PROVEN_SYS_PROC_* */
    bool new_group;
} proven_sys_proc_start_t;

typedef struct proven_sys_proc proven_sys_proc_t;

proven_err_t proven_sys_proc_spawn(proven_allocator_t alloc, const proven_sys_proc_start_t *start, proven_sys_proc_t **out);
proven_err_t proven_sys_proc_write(proven_sys_proc_t *p, proven_mem_view_t data, proven_time_t until, proven_size_t *written);
proven_err_t proven_sys_proc_close_in(proven_sys_proc_t *p);
proven_err_t proven_sys_proc_read(proven_sys_proc_t *p, proven_mem_mut_t out, proven_size_t *out_n,
                                  proven_mem_mut_t err, proven_size_t *err_n, proven_time_t until);
/* *how: 1 exited, 2 signaled. */
proven_err_t proven_sys_proc_wait(proven_sys_proc_t *p, proven_time_t until, int *how, int *code);
proven_err_t proven_sys_proc_kill(proven_sys_proc_t *p, bool tree);
/* End the child itself and wait for it. One this process may not kill is waited for 2 s at most, once:
 * then PROVEN_ERR_TIMEOUT, and the child is left running. PROVEN_ERR_INVALID_STATE: its status is lost. */
proven_err_t proven_sys_proc_settle(proven_sys_proc_t *p);
proven_i64 proven_sys_proc_id(const proven_sys_proc_t *p);
void proven_sys_proc_destroy(proven_allocator_t alloc, proven_sys_proc_t *p);

/* This process's environment as UTF-8 "NAME=value" strings. POSIX: borrowed from environ (read it
 * before anything changes the environment); Windows: converted into one owned block. Entries that
 * are not valid text are left out of the list (they are still inherited when nothing changes). */
typedef struct {
    const char **items;
    proven_size_t count;
    void *block;
    proven_size_t block_size, items_size;
} proven_sys_proc_env_t;

proven_err_t proven_sys_proc_env_get(proven_allocator_t alloc, proven_sys_proc_env_t *out);
void proven_sys_proc_env_free(proven_allocator_t alloc, proven_sys_proc_env_t *env);

/* PROVEN_OK: a file that can be run; PROVEN_ERR_PERMISSION: a file that cannot (POSIX);
 * PROVEN_ERR_NOT_FOUND: nothing, or a folder. */
proven_err_t proven_sys_proc_check_file(proven_allocator_t alloc, const char *path);

#endif /* PROVEN_FREESTANDING */

#endif /* PROVEN_PLATFORM_SYS_PROC_H */
