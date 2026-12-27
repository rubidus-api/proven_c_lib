/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_PROC_H
#define PROVEN_PROC_H

/**
 * @file proc.h
 * @brief Child processes: start a program, feed its input, read its output and errors at the same
 *        time, wait with a deadline, and end it with everything it started (RFC-0080, D-108).
 *
 * Hosted only (excluded when PROVEN_FREESTANDING is defined). Library proven_proc, on the base.
 *
 * WHAT EVERY CALL HERE PROMISES
 *
 * - No shell. argv[0] names the program; to run a shell command, name the shell and its -c (or
 *   cmd.exe and its /c) yourself.
 * - The program is found on PATH by this library, never in the current folder (a name with no
 *   separator). The PATH searched is the child's: the environment after env_set/env_unset/
 *   env_clear. Empty and relative PATH entries are skipped. On Windows each PATHEXT extension is
 *   tried; a batch file (.bat, .cmd, whatever the case and with trailing dots or spaces) is refused
 *   with PROVEN_ERR_INVALID_ARG: run it through cmd.exe, named as the program.
 * - The child holds the three standard handles this call gives it and nothing else of this
 *   process: POSIX pipes are made close-on-exec atomically (pipe2) and, where the system offers it,
 *   every other descriptor is closed in the child; Windows passes an explicit handle list.
 * - With env_set, env_unset or env_clear the child's environment is built here, and entries of this
 *   process's environment that are not valid UTF-8 are left out of it; without them it is inherited
 *   as it is.
 * - A cwd needs posix_spawn_file_actions_addchdir_np (glibc 2.29+, macOS); elsewhere it is
 *   PROVEN_ERR_UNSUPPORTED. Waiting polls the child every 1 to 10 ms.
 * - A write to a child that is gone answers PROVEN_ERR_EOF; it never raises SIGPIPE in this
 *   process. No signal handler is installed and SIGCHLD is not touched.
 * - proven_proc_close does not leave a running child behind: it kills it (its tree with
 *   PROVEN_PROC_NEW_GROUP) and reaps it. A child this process may not kill (a set-uid program that
 *   changed its user) is waited for 2 s at most and then left running, in proven_proc_close and also in
 *   proven_proc_run after `until` or `stop`, which then answers PROVEN_ERR_TIMEOUT. On POSIX such a
 *   child stays a zombie, once it ends, until this process ends.
 *
 * Deadlines are absolute readings of proven_time_monotonic_now, as proven_net_deadline_t is.
 *
 * Errors: PROVEN_ERR_NOT_FOUND (no such program, or not on PATH), PROVEN_ERR_PERMISSION (not
 * executable), PROVEN_ERR_INVALID_ARG (no argv, malformed UTF-8, a quote in a Windows program
 * name, a batch file, a Windows command line over 32,766 units), PROVEN_ERR_UNSUPPORTED (a cwd
 * where the system cannot set one for a spawned child; kill_tree without NEW_GROUP), TIMEOUT, EOF,
 * NOMEM, IO otherwise.
 */

#include "proven/allocator.h"
#include "proven/memory.h"
#include "proven/time.h"
#include "proven/types.h"
#include "proven/u8str.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PROVEN_FREESTANDING

/** @brief Wait as long as it takes. */
#define PROVEN_PROC_NO_DEADLINE ((proven_time_t)INT64_MAX)
/** @brief Do not wait: what can be done now is done, anything else is PROVEN_ERR_TIMEOUT. */
#define PROVEN_PROC_DONT_WAIT ((proven_time_t)INT64_MIN)

/** @brief The deadline `ms` milliseconds from now on the monotonic clock. */
[[nodiscard]] proven_time_t proven_proc_deadline_in(proven_u32 ms);

/** @brief Where one of the child's standard streams goes. */
typedef enum {
    PROVEN_PROC_STDIO_NULL = 0,  /**< the null device (the default) */
    PROVEN_PROC_STDIO_PIPE,      /**< a pipe to this process */
    PROVEN_PROC_STDIO_INHERIT,   /**< this process's own (the null device where it has none) */
    PROVEN_PROC_STDIO_MERGE_OUT, /**< stderr only: into wherever stdout goes */
} proven_proc_stdio_t;

/** @brief The child leads a new process group (POSIX) or job (Windows), so proven_proc_kill_tree
 *         reaches what it starts. Off, the child shares this process's group: a terminal's Ctrl-C
 *         reaches it, as under a shell. */
#define PROVEN_PROC_NEW_GROUP 0x1u
/** @brief Windows: give win_command_line to the program as it is, instead of a line built from
 *         argv[1...]. For a caller that must build the line itself (cmd.exe /c). Ignored on POSIX. */
#define PROVEN_PROC_WIN_RAW_LINE 0x2u

/** @brief What to start. Zero-initialised fields are the defaults. */
typedef struct {
    const char *const *argv;      /**< UTF-8, NULL-terminated; argv[0] the program (required) */
    const char *cwd;              /**< the child's folder; NULL: this process's */
    const char *const *env_set;   /**< "NAME=value" added or replaced, NULL-terminated; NULL: none */
    const char *const *env_unset; /**< names removed, NULL-terminated; NULL: none */
    bool env_clear;               /**< start from an empty environment, then env_set */
    proven_proc_stdio_t in, out, err;
    proven_u32 flags;             /**< PROVEN_PROC_NEW_GROUP, PROVEN_PROC_WIN_RAW_LINE */
    const char *win_command_line; /**< with PROVEN_PROC_WIN_RAW_LINE: the whole line, program included */
} proven_proc_spec_t;

/** @brief A started child. Opaque; from the allocator given to proven_proc_spawn. */
typedef struct proven_proc proven_proc_t;

/** @brief How a child ended. */
typedef enum {
    PROVEN_PROC_EXITED = 1, /**< it exited; code is its exit status (Windows: the DWORD as int) */
    PROVEN_PROC_SIGNALED,   /**< POSIX: a signal ended it; code is the signal number */
} proven_proc_end_t;

typedef struct {
    proven_proc_end_t how;
    int code;
} proven_proc_status_t;

/**
 * @brief Start a child.
 * @return PROVEN_OK and *out; the errors in the file comment. Nothing is left running on failure.
 */
[[nodiscard]] proven_err_t proven_proc_spawn(proven_allocator_t alloc, const proven_proc_spec_t *spec, proven_proc_t **out);

/**
 * @brief Write to the child's stdin (PROVEN_PROC_STDIO_PIPE) until all of `data` is taken or `until`.
 * @param written how many bytes were taken (may be NULL).
 * @return PROVEN_OK when all was taken; PROVEN_ERR_TIMEOUT with the rest not taken
 *         (PROVEN_PROC_DONT_WAIT takes what the pipe holds now); PROVEN_ERR_EOF when the child
 *         closed its input or is gone; PROVEN_ERR_INVALID_STATE when stdin is no pipe or closed.
 *         Windows: after a TIMEOUT up to 4 KiB may still be in flight inside the object; it
 *         counts as taken, the next write finishes it first, and proven_proc_close_in drops it.
 */
[[nodiscard]] proven_err_t proven_proc_write_in(proven_proc_t *p, proven_mem_view_t data, proven_time_t until,
                                                proven_size_t *written);

/** @brief Close the child's stdin: it reads end of input. PROVEN_OK also when already closed. */
proven_err_t proven_proc_close_in(proven_proc_t *p);

/**
 * @brief Read stdout and stderr together, so a child never blocks on the one not being read.
 *
 * Waits until something happens on either pipe - bytes, or one of them ending - or `until`.
 * A buffer of size 0 drops that stream's bytes (they are read and discarded).
 * @return PROVEN_OK with *out_n and *err_n (either may be 0 when only bytes were dropped or a
 *         stream ended); PROVEN_ERR_EOF when both have ended (or neither is a pipe);
 *         PROVEN_ERR_TIMEOUT when nothing happened by `until`.
 */
[[nodiscard]] proven_err_t proven_proc_read(proven_proc_t *p, proven_mem_mut_t out, proven_size_t *out_n,
                                            proven_mem_mut_t err, proven_size_t *err_n, proven_time_t until);

/**
 * @brief Wait for the child to end, up to `until`. Repeating it after it ended gives the same status.
 * @return PROVEN_OK and *st; PROVEN_ERR_TIMEOUT; PROVEN_ERR_INVALID_STATE when the status is lost
 *         (POSIX: this process ignores SIGCHLD, or something reaped the child with wait(-1)).
 *         The child stays a zombie until proven_proc_close, so its id is not reused before that.
 */
[[nodiscard]] proven_err_t proven_proc_wait(proven_proc_t *p, proven_time_t until, proven_proc_status_t *st);

/** @brief End the child alone (SIGKILL; TerminateProcess with exit code 1). PROVEN_OK after it ended too. */
proven_err_t proven_proc_kill(proven_proc_t *p);

/**
 * @brief End the child and what it started: its process group (SIGKILL) or its job.
 * @return PROVEN_ERR_UNSUPPORTED without PROVEN_PROC_NEW_GROUP. A grandchild that made its own
 *         group or session (POSIX), or broke away from the job (Windows), is not reached.
 */
proven_err_t proven_proc_kill_tree(proven_proc_t *p);

/** @brief The child's process id. */
[[nodiscard]] proven_i64 proven_proc_id(const proven_proc_t *p);

/**
 * @brief Close the pipes, end the child if it runs (its tree with NEW_GROUP, also after the child
 *        itself exited), reap it and free the object; one that may not be killed is left after 2 s. NULL is ignored. Wait first to let it finish.
 */
void proven_proc_close(proven_proc_t *p);

/** @brief Options of proven_proc_run. Zero-initialised: no input, nothing kept, no deadline. */
typedef struct {
    proven_mem_view_t in;          /**< written to stdin, which is then closed */
    proven_size_t out_cap, err_cap; /**< bytes kept of each; the rest read and dropped */
    proven_time_t until;           /**< 0: none; then the tree is killed and timed_out set */
    bool (*stop)(void *ctx);       /**< polled at least every 50 ms; true: the tree is killed */
    void *stop_ctx;
    void (*on_err_line)(void *ctx, proven_u8str_view_t line); /**< each stderr line without its end
                                     ("\n" or "\r\n"), on the calling thread; a line longer than
                                     64 KiB in pieces; an unterminated last line too */
    void *line_ctx;
} proven_proc_run_opts_t;

typedef struct {
    proven_proc_status_t status;  /**< how it ended (after a kill, the kill's status) */
    bool timed_out, stopped;
    proven_u8str_t out, err;      /**< what was kept; destroy with proven_proc_run_result_destroy */
    bool out_cut, err_cut;        /**< more was printed than the cap */
} proven_proc_run_result_t;

/**
 * @brief Start, feed, collect and wait in one call.
 *
 * stdout and stderr are pipes (whatever spec->out and spec->err say; MERGE_OUT is kept); stdin is
 * a pipe when opts->in has bytes and as spec->in says otherwise. After the child exits its pipes may
 * still be held by something it started: they are read until they end, `until`, or 2 s after the
 * exit, whichever comes first. A child cut short
 * by `until` or `stop` is killed with its tree (NEW_GROUP is added).
 * @return PROVEN_OK when the child ran (look at timed_out and stopped); a spawn error; or
 *         PROVEN_ERR_INVALID_STATE when its status was lost (as proven_proc_wait); or PROVEN_ERR_TIMEOUT
 *         when `until` or `stop` was to end it and this process may not kill it: it still runs. On an error
 *         *res is empty and needs no destroy.
 */
[[nodiscard]] proven_err_t proven_proc_run(proven_allocator_t alloc, const proven_proc_spec_t *spec,
                                           const proven_proc_run_opts_t *opts, proven_proc_run_result_t *res);

void proven_proc_run_result_destroy(proven_allocator_t alloc, proven_proc_run_result_t *res);

#endif /* PROVEN_FREESTANDING */

#ifdef __cplusplus
}
#endif

#endif /* PROVEN_PROC_H */
