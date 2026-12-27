/* SPDX-License-Identifier: MIT */
/*
 * proven_proc (RFC-0080, D-108): the portable half. The rules that decide what runs - the PATH
 * search, the environment, the Windows command line, the batch-file refusal - are here and pure;
 * ../platform/proven_sys_proc.c holds the system calls.
 */
#include "proven/proc.h"
#include "proven/utf.h"
#include "proc_internal.h"
#include "../platform/proven_sys_proc.h"

#ifndef PROVEN_FREESTANDING

#include <stdalign.h>

// -----------------------------------------------------------------------------
// Small helpers (no C library string calls in src/)
// -----------------------------------------------------------------------------

static void *pp_alloc(proven_allocator_t a, proven_size_t n) {
    if (n == 0) n = 1;
    proven_result_mem_mut_t r = a.alloc_fn(a.ctx, n, alignof(max_align_t));
    return r.err == PROVEN_OK ? r.value.ptr : (void *)0;
}

static void pp_free(proven_allocator_t a, void *p) {
    if (p) a.free_fn(a.ctx, p);
}

static proven_size_t pp_len(const char *s) {
    proven_size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static void pp_copy(char *dst, const char *src, proven_size_t n) {
    for (proven_size_t i = 0; i < n; ++i) dst[i] = src[i];
}

static char pp_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

static bool pp_name_eq(const char *a, proven_size_t an, const char *b, proven_size_t bn, bool fold) {
    if (an != bn) return false;
    for (proven_size_t i = 0; i < an; ++i) {
        if (fold ? pp_lower(a[i]) != pp_lower(b[i]) : a[i] != b[i]) return false;
    }
    return true;
}

/* The length of an entry's name: up to the first '=' after the first character (Windows' hidden
 * "=C:=C:\dir" entries are named "=C:"). The whole string when there is no '='. */
static proven_size_t pp_env_name_len(const char *e) {
    proven_size_t i = e[0] ? 1 : 0;
    while (e[i] && e[i] != '=') ++i;
    return i;
}

static bool pp_valid_text(const char *s) {
    if (!s) return true;
    return proven_utf8_validate((proven_u8str_view_t){ (const proven_byte_t *)s, pp_len(s) }, (void *)0) == PROVEN_OK;
}

static bool pp_valid_list(const char *const *l) {
    if (!l) return true;
    for (; *l; ++l) if (!pp_valid_text(*l)) return false;
    return true;
}

// -----------------------------------------------------------------------------
// Pure rules (proc_internal.h)
// -----------------------------------------------------------------------------

proven_size_t proven_proc_internal_utf16_units(const char *s, proven_size_t n) {
    proven_size_t units = 0;
    for (proven_size_t i = 0; i < n; ++i) {
        const unsigned char b = (unsigned char)s[i];
        if ((b & 0xC0u) == 0x80u) continue;
        units += (b >= 0xF0u) ? 2u : 1u;
    }
    return units;
}

static bool pp_needs_quotes(const char *a) {
    if (!*a) return true;
    for (; *a; ++a) {
        if (*a == ' ' || *a == '\t' || *a == '\n' || *a == '\v' || *a == '"') return true;
    }
    return false;
}

/* Writes (or, with dst NULL, counts) one argument by the backslash rule. */
static proven_size_t pp_quote_arg(const char *a, char *dst) {
    proven_size_t n = 0;
#define PP_PUT(c) do { if (dst) dst[n] = (c); ++n; } while (0)
    if (!pp_needs_quotes(a)) {
        for (; *a; ++a) PP_PUT(*a);
        return n;
    }
    PP_PUT('"');
    for (;;) {
        proven_size_t slashes = 0;
        while (*a == '\\') { ++slashes; ++a; }
        if (!*a) {
            for (proven_size_t k = 0; k < slashes * 2; ++k) PP_PUT('\\');
            break;
        }
        if (*a == '"') {
            for (proven_size_t k = 0; k < slashes * 2 + 1; ++k) PP_PUT('\\');
            PP_PUT('"');
        } else {
            for (proven_size_t k = 0; k < slashes; ++k) PP_PUT('\\');
            PP_PUT(*a);
        }
        ++a;
    }
    PP_PUT('"');
#undef PP_PUT
    return n;
}

static proven_size_t pp_quote_program(const char *a, char *dst) {
    bool quote = !*a;
    for (const char *s = a; *s; ++s) if (*s == ' ' || *s == '\t') quote = true;
    proven_size_t n = 0;
    if (quote) { if (dst) dst[n] = '"'; ++n; }
    for (; *a; ++a) { if (dst) dst[n] = *a; ++n; }
    if (quote) { if (dst) dst[n] = '"'; ++n; }
    return n;
}

#define PP_WIN_LINE_MAX 32766u

proven_err_t proven_proc_internal_win_line(proven_allocator_t alloc, const char *const *argv, char **out, proven_size_t *out_size) {
    *out = (void *)0;
    *out_size = 0;
    if (!argv || !argv[0]) return PROVEN_ERR_INVALID_ARG;
    for (const char *s = argv[0]; *s; ++s) if (*s == '"') return PROVEN_ERR_INVALID_ARG;
    proven_size_t n = pp_quote_program(argv[0], (void *)0);
    for (proven_size_t i = 1; argv[i]; ++i) {
        n += 1 + pp_quote_arg(argv[i], (void *)0);
        if (n > PP_WIN_LINE_MAX * 4u) return PROVEN_ERR_INVALID_ARG;
    }
    char *line = pp_alloc(alloc, n + 1);
    if (!line) return PROVEN_ERR_NOMEM;
    proven_size_t at = pp_quote_program(argv[0], line);
    for (proven_size_t i = 1; argv[i]; ++i) {
        line[at++] = ' ';
        at += pp_quote_arg(argv[i], line + at);
    }
    line[at] = 0;
    if (proven_proc_internal_utf16_units(line, at) > PP_WIN_LINE_MAX) {
        pp_free(alloc, line);
        return PROVEN_ERR_INVALID_ARG;
    }
    *out = line;
    *out_size = n + 1;
    return PROVEN_OK;
}

bool proven_proc_internal_is_batch(const char *path, proven_size_t n) {
    while (n > 0 && (path[n - 1] == '.' || path[n - 1] == ' ')) --n;
    if (n < 4) return false;
    const char *e = path + n - 4;
    if (e[0] != '.') return false;
    return pp_name_eq(e + 1, 3, "bat", 3, true) || pp_name_eq(e + 1, 3, "cmd", 3, true);
}

bool proven_proc_internal_is_absolute(const char *path, proven_size_t n, bool win) {
    if (!win) return n > 0 && path[0] == '/';
    if (n >= 2 && (path[0] == '\\' || path[0] == '/') && (path[1] == '\\' || path[1] == '/')) return true;
    return n >= 3 && ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':' &&
           (path[2] == '\\' || path[2] == '/');
}

bool proven_proc_internal_has_separator(const char *name, bool win) {
    for (; *name; ++name) {
        if (*name == '/' || (win && (*name == '\\' || *name == ':'))) return true;
    }
    return false;
}

bool proven_proc_internal_path_next(const char **cursor, bool win, const char **entry, proven_size_t *len) {
    const char sep = win ? ';' : ':';
    const char *s = *cursor;
    while (s && *s) {
        const char *start = s;
        while (*s && *s != sep) ++s;
        const char *end = s;
        if (*s) ++s;
        if (win && end - start >= 2 && start[0] == '"' && end[-1] == '"') { ++start; --end; }
        const proven_size_t n = (proven_size_t)(end - start);
        if (n > 0 && proven_proc_internal_is_absolute(start, n, win)) {
            *cursor = s;
            *entry = start;
            *len = n;
            return true;
        }
    }
    *cursor = s;
    return false;
}

const char *proven_proc_internal_env_find(const char *const *list, proven_size_t n, const char *name, bool win) {
    const proven_size_t nl = pp_len(name);
    for (proven_size_t i = 0; i < n; ++i) {
        const char *e = list[i];
        const proven_size_t el = pp_env_name_len(e);
        if (e[el] == '=' && pp_name_eq(e, el, name, nl, win)) return e + el + 1;
    }
    return (void *)0;
}

static bool pp_listed(const char *e, proven_size_t el, const char *const *names, bool win, bool names_are_entries) {
    if (!names) return false;
    for (const char *const *k = names; *k; ++k) {
        const proven_size_t kl = names_are_entries ? pp_env_name_len(*k) : pp_len(*k);
        if (pp_name_eq(e, el, *k, kl, win)) return true;
    }
    return false;
}

proven_err_t proven_proc_internal_env_merge(proven_allocator_t alloc, const char *const *base, proven_size_t base_n,
                                            const char *const *set, const char *const *unset, bool clear, bool win,
                                            const char ***out, proven_size_t *out_n, proven_size_t *out_size) {
    *out = (void *)0;
    *out_n = 0;
    *out_size = 0;
    proven_size_t set_n = 0;
    if (set) {
        for (; set[set_n]; ++set_n) {
            const proven_size_t el = pp_env_name_len(set[set_n]);
            if (el == 0 || set[set_n][0] == '=' || set[set_n][el] != '=') return PROVEN_ERR_INVALID_ARG;
        }
    }
    if (clear) base_n = 0;
    proven_size_t total = 0;
    if (PROVEN_CKD_ADD(&total, base_n, set_n) || PROVEN_CKD_ADD(&total, total, (proven_size_t)1) ||
        PROVEN_CKD_MUL(out_size, total, sizeof(char *)))
        return PROVEN_ERR_NOMEM;
    const char **l = pp_alloc(alloc, *out_size);
    if (!l) return PROVEN_ERR_NOMEM;
    proven_size_t n = 0;
    for (proven_size_t i = 0; i < base_n; ++i) {
        const char *e = base[i];
        const proven_size_t el = pp_env_name_len(e);
        if (pp_listed(e, el, unset, win, false) || pp_listed(e, el, set, win, true)) continue;
        l[n++] = e;
    }
    for (proven_size_t i = 0; i < set_n; ++i) {
        /* A later entry of `set` with the same name wins. */
        bool later = false;
        const proven_size_t el = pp_env_name_len(set[i]);
        for (proven_size_t j = i + 1; j < set_n; ++j) {
            if (pp_name_eq(set[i], el, set[j], pp_env_name_len(set[j]), win)) { later = true; break; }
        }
        if (!later) l[n++] = set[i];
    }
    l[n] = (void *)0;
    *out = l;
    *out_n = n;
    return PROVEN_OK;
}

// -----------------------------------------------------------------------------
// Finding the program
// -----------------------------------------------------------------------------

/* dir + separator + name + ext, from `alloc`. */
static char *pp_join(proven_allocator_t a, const char *dir, proven_size_t dl, const char *name, proven_size_t nl,
                     const char *ext, proven_size_t xl, bool win) {
    const bool sep = dl > 0 && dir[dl - 1] != '/' && !(win && dir[dl - 1] == '\\');
    char *p = pp_alloc(a, dl + (sep ? 1 : 0) + nl + xl + 1);
    if (!p) return (void *)0;
    proven_size_t at = 0;
    pp_copy(p, dir, dl); at += dl;
    if (sep) p[at++] = win ? '\\' : '/';
    pp_copy(p + at, name, nl); at += nl;
    pp_copy(p + at, ext, xl); at += xl;
    p[at] = 0;
    return p;
}

/* The extension of the last component already one of PATHEXT's. */
static bool pp_has_listed_ext(const char *name, proven_size_t nl, const char *pathext) {
    while (nl > 0 && (name[nl - 1] == '.' || name[nl - 1] == ' ')) --nl;   /* Windows drops them: "x.cmd." is x.cmd */
    proven_size_t dot = nl;
    while (dot > 0 && name[dot - 1] != '.' && name[dot - 1] != '\\' && name[dot - 1] != '/') --dot;
    if (dot == 0 || name[dot - 1] != '.') return false;
    const char *ext = name + dot - 1;
    const proven_size_t xl = nl - (dot - 1);
    for (const char *s = pathext; *s;) {
        const char *st = s;
        while (*s && *s != ';') ++s;
        if (pp_name_eq(st, (proven_size_t)(s - st), ext, xl, true)) return true;
        if (*s) ++s;
    }
    return false;
}

/* One candidate path, tried as itself or (Windows) with each PATHEXT extension. *found from
 * `alloc` on PROVEN_OK; *saw_permission set by a file that exists but cannot run. */
static proven_err_t pp_try(proven_allocator_t a, const char *dir, proven_size_t dl, const char *name, proven_size_t nl,
                           const char *pathext, bool win, char **found, bool *saw_permission) {
    if (!win || pp_has_listed_ext(name, nl, pathext)) {
        char *c = pp_join(a, dir, dl, name, nl, "", 0, win);
        if (!c) return PROVEN_ERR_NOMEM;
        const proven_err_t e = proven_sys_proc_check_file(a, c);
        if (e == PROVEN_OK) { *found = c; return PROVEN_OK; }
        pp_free(a, c);
        if (e == PROVEN_ERR_PERMISSION) *saw_permission = true;
        if (e == PROVEN_ERR_NOMEM) return e;
        if (!win) return PROVEN_ERR_NOT_FOUND;
    }
    for (const char *s = pathext; *s;) {
        const char *st = s;
        while (*s && *s != ';') ++s;
        const proven_size_t xl = (proven_size_t)(s - st);
        if (*s) ++s;
        if (xl == 0) continue;
        char *c = pp_join(a, dir, dl, name, nl, st, xl, win);
        if (!c) return PROVEN_ERR_NOMEM;
        const proven_err_t e = proven_sys_proc_check_file(a, c);
        if (e == PROVEN_OK) { *found = c; return PROVEN_OK; }
        pp_free(a, c);
        if (e == PROVEN_ERR_NOMEM) return e;
    }
    return PROVEN_ERR_NOT_FOUND;
}

static proven_err_t pp_resolve(proven_allocator_t a, const char *name, const char *cwd, const char *const *env, proven_size_t env_n,
                               char **out) {
    const bool win = PROVEN_SYS_PROC_WINDOWS != 0;
    *out = (void *)0;
    const proven_size_t nl = pp_len(name);
    if (nl == 0) return PROVEN_ERR_INVALID_ARG;
    const char *pathext = (void *)0;
    if (win) {
        pathext = proven_proc_internal_env_find(env, env_n, "PATHEXT", true);
        if (!pathext || !*pathext) pathext = ".COM;.EXE;.BAT;.CMD";
    }
    bool saw_permission = false;
    proven_err_t e;
    char *found = (void *)0;
    if (proven_proc_internal_has_separator(name, win)) {
        if (!proven_proc_internal_is_absolute(name, nl, win) && cwd) {
            e = pp_try(a, cwd, pp_len(cwd), name, nl, pathext, win, &found, &saw_permission);
        } else {
            e = pp_try(a, "", 0, name, nl, pathext, win, &found, &saw_permission);
        }
    } else {
        e = PROVEN_ERR_NOT_FOUND;
        const char *cursor = proven_proc_internal_env_find(env, env_n, "PATH", win);
        const char *dir;
        proven_size_t dl;
        while (cursor && proven_proc_internal_path_next(&cursor, win, &dir, &dl)) {
            e = pp_try(a, dir, dl, name, nl, pathext, win, &found, &saw_permission);
            if (e != PROVEN_ERR_NOT_FOUND) break;
        }
    }
    if (e == PROVEN_ERR_NOT_FOUND && saw_permission) e = PROVEN_ERR_PERMISSION;
    if (e != PROVEN_OK) return e;
    if (win && proven_proc_internal_is_batch(found, pp_len(found))) {
        pp_free(a, found);
        return PROVEN_ERR_INVALID_ARG;
    }
    *out = found;
    return PROVEN_OK;
}

// -----------------------------------------------------------------------------
// The object
// -----------------------------------------------------------------------------

struct proven_proc {
    proven_allocator_t alloc;
    proven_sys_proc_t *sys;
};

proven_time_t proven_proc_deadline_in(proven_u32 ms) {
    return proven_time_monotonic_now() + (proven_time_t)ms * 1000000;
}

static bool pp_stdio_ok(proven_proc_stdio_t s, bool err) {
    return s == PROVEN_PROC_STDIO_NULL || s == PROVEN_PROC_STDIO_PIPE || s == PROVEN_PROC_STDIO_INHERIT ||
           (err && s == PROVEN_PROC_STDIO_MERGE_OUT);
}

proven_err_t proven_proc_spawn(proven_allocator_t alloc, const proven_proc_spec_t *spec, proven_proc_t **out) {
    if (out) *out = (void *)0;
    if (!out || !spec || !proven_alloc_is_valid(alloc) || !spec->argv || !spec->argv[0] || !spec->argv[0][0])
        return PROVEN_ERR_INVALID_ARG;
    if (!pp_stdio_ok(spec->in, false) || !pp_stdio_ok(spec->out, false) || !pp_stdio_ok(spec->err, true))
        return PROVEN_ERR_INVALID_ARG;
    if ((spec->flags & ~(PROVEN_PROC_NEW_GROUP | PROVEN_PROC_WIN_RAW_LINE)) != 0) return PROVEN_ERR_INVALID_ARG;
    const bool raw = (spec->flags & PROVEN_PROC_WIN_RAW_LINE) != 0 && PROVEN_SYS_PROC_WINDOWS;
    if (raw && !spec->win_command_line) return PROVEN_ERR_INVALID_ARG;
    if (!pp_valid_list(spec->argv) || !pp_valid_text(spec->cwd) || !pp_valid_list(spec->env_set) ||
        !pp_valid_list(spec->env_unset) || (raw && !pp_valid_text(spec->win_command_line)))
        return PROVEN_ERR_INVALID_ARG;

    proven_sys_proc_env_t env = { 0 };
    const char **merged = (void *)0;
    proven_size_t merged_n = 0, merged_size = 0;
    char *program = (void *)0, *line = (void *)0;
    proven_size_t line_size = 0;
    proven_proc_t *p = (void *)0;

    proven_err_t e = proven_sys_proc_env_get(alloc, &env);
    if (e != PROVEN_OK) goto done;
    const bool changes = spec->env_set || spec->env_unset || spec->env_clear;
    if (changes) {
        e = proven_proc_internal_env_merge(alloc, env.items, env.count, spec->env_set, spec->env_unset, spec->env_clear,
                                           PROVEN_SYS_PROC_WINDOWS != 0, &merged, &merged_n, &merged_size);
        if (e != PROVEN_OK) goto done;
    }
    e = pp_resolve(alloc, spec->argv[0], spec->cwd, changes ? merged : env.items, changes ? merged_n : env.count, &program);
    if (e != PROVEN_OK) goto done;
    if (PROVEN_SYS_PROC_WINDOWS && !raw) {
        e = proven_proc_internal_win_line(alloc, spec->argv, &line, &line_size);
        if (e != PROVEN_OK) goto done;
    } else if (raw && proven_proc_internal_utf16_units(spec->win_command_line, pp_len(spec->win_command_line)) > PP_WIN_LINE_MAX) {
        e = PROVEN_ERR_INVALID_ARG;
        goto done;
    }
    p = pp_alloc(alloc, sizeof *p);
    if (!p) { e = PROVEN_ERR_NOMEM; goto done; }
    p->alloc = alloc;
    p->sys = (void *)0;
    const proven_sys_proc_start_t start = {
        .program = program,
        .argv = spec->argv,
        .command_line = raw ? spec->win_command_line : line,
        .cwd = spec->cwd,
        .envp = changes ? merged : (void *)0,
        .env_count = merged_n,
        .in = (int)spec->in,
        .out = (int)spec->out,
        .err = (int)spec->err,
        .new_group = (spec->flags & PROVEN_PROC_NEW_GROUP) != 0,
    };
    e = proven_sys_proc_spawn(alloc, &start, &p->sys);
    if (e == PROVEN_OK) {
        *out = p;
        p = (void *)0;
    }
done:
    pp_free(alloc, p);
    pp_free(alloc, line);
    pp_free(alloc, program);
    pp_free(alloc, (void *)merged);
    proven_sys_proc_env_free(alloc, &env);
    return e;
}

proven_err_t proven_proc_write_in(proven_proc_t *p, proven_mem_view_t data, proven_time_t until, proven_size_t *written) {
    if (written) *written = 0;
    if (!p || (!data.ptr && data.size)) return PROVEN_ERR_INVALID_ARG;
    proven_size_t w = 0;
    const proven_err_t e = proven_sys_proc_write(p->sys, data, until, &w);
    if (written) *written = w;
    return e;
}

proven_err_t proven_proc_close_in(proven_proc_t *p) {
    if (!p) return PROVEN_ERR_INVALID_ARG;
    return proven_sys_proc_close_in(p->sys);
}

proven_err_t proven_proc_read(proven_proc_t *p, proven_mem_mut_t out, proven_size_t *out_n,
                              proven_mem_mut_t err, proven_size_t *err_n, proven_time_t until) {
    if (out_n) *out_n = 0;
    if (err_n) *err_n = 0;
    if (!p || (!out.ptr && out.size) || (!err.ptr && err.size)) return PROVEN_ERR_INVALID_ARG;
    proven_size_t on = 0, en = 0;
    const proven_err_t e = proven_sys_proc_read(p->sys, out, &on, err, &en, until);
    if (out_n) *out_n = on;
    if (err_n) *err_n = en;
    return e;
}

proven_err_t proven_proc_wait(proven_proc_t *p, proven_time_t until, proven_proc_status_t *st) {
    if (!p) return PROVEN_ERR_INVALID_ARG;
    int how = 0, code = 0;
    const proven_err_t e = proven_sys_proc_wait(p->sys, until, &how, &code);
    if (e == PROVEN_OK && st) {
        st->how = how == 2 ? PROVEN_PROC_SIGNALED : PROVEN_PROC_EXITED;
        st->code = code;
    }
    return e;
}

proven_err_t proven_proc_kill(proven_proc_t *p) {
    if (!p) return PROVEN_ERR_INVALID_ARG;
    return proven_sys_proc_kill(p->sys, false);
}

proven_err_t proven_proc_kill_tree(proven_proc_t *p) {
    if (!p) return PROVEN_ERR_INVALID_ARG;
    return proven_sys_proc_kill(p->sys, true);
}

proven_i64 proven_proc_id(const proven_proc_t *p) {
    return p ? proven_sys_proc_id(p->sys) : -1;
}

void proven_proc_close(proven_proc_t *p) {
    if (!p) return;
    const proven_allocator_t a = p->alloc;
    proven_sys_proc_destroy(a, p->sys);
    pp_free(a, p);
}

// -----------------------------------------------------------------------------
// proven_proc_run
// -----------------------------------------------------------------------------

#define PP_LINE_MAX ((proven_size_t)64 * 1024)
#define PP_CHUNK 16384
#define PP_MS ((proven_time_t)1000000)

typedef struct {
    proven_allocator_t alloc;
    const proven_proc_run_opts_t *opts;
    char *line;
    proven_size_t line_n;
    bool nomem;
} pp_lines_t;

static void pp_line_emit(pp_lines_t *l) {
    proven_size_t n = l->line_n;
    if (n > 0 && l->line[n - 1] == '\r') --n;
    l->opts->on_err_line(l->opts->line_ctx, (proven_u8str_view_t){ (const proven_byte_t *)l->line, n });
    l->line_n = 0;
}

static void pp_lines_feed(pp_lines_t *l, const proven_byte_t *b, proven_size_t n) {
    if (!l->opts->on_err_line || l->nomem) return;
    if (!l->line) {
        l->line = pp_alloc(l->alloc, PP_LINE_MAX);
        if (!l->line) { l->nomem = true; return; }
    }
    for (proven_size_t i = 0; i < n; ++i) {
        if (b[i] == '\n') { pp_line_emit(l); continue; }
        if (l->line_n == PP_LINE_MAX) {
            /* A piece; a '\r' at its end is the text's own, not a line end. */
            l->opts->on_err_line(l->opts->line_ctx, (proven_u8str_view_t){ (const proven_byte_t *)l->line, l->line_n });
            l->line_n = 0;
        }
        l->line[l->line_n++] = (char)b[i];
    }
}

static proven_err_t pp_keep(proven_allocator_t a, proven_u8str_t *s, proven_size_t cap, bool *cut, const proven_byte_t *b, proven_size_t n) {
    if (n == 0) return PROVEN_OK;
    const proven_size_t have = proven_u8str_as_view(s).size;
    const proven_size_t room = have < cap ? cap - have : 0;
    const proven_size_t take = n < room ? n : room;
    if (take < n) *cut = true;
    if (take == 0) return PROVEN_OK;
    return proven_u8str_append_grow(a, s, (proven_u8str_view_t){ b, take });
}

static proven_time_t pp_min(proven_time_t a, proven_time_t b) { return a < b ? a : b; }

proven_err_t proven_proc_run(proven_allocator_t alloc, const proven_proc_spec_t *spec,
                             const proven_proc_run_opts_t *opts, proven_proc_run_result_t *res) {
    if (!res) return PROVEN_ERR_INVALID_ARG;
    *res = (proven_proc_run_result_t){ 0 };
    if (!spec || !opts || (!opts->in.ptr && opts->in.size)) return PROVEN_ERR_INVALID_ARG;
    proven_proc_spec_t s = *spec;
    s.out = PROVEN_PROC_STDIO_PIPE;
    if (s.err != PROVEN_PROC_STDIO_MERGE_OUT) s.err = PROVEN_PROC_STDIO_PIPE;
    if (opts->in.size > 0) s.in = PROVEN_PROC_STDIO_PIPE;
    s.flags |= PROVEN_PROC_NEW_GROUP;
    proven_proc_t *p;
    proven_err_t e = proven_proc_spawn(alloc, &s, &p);
    if (e != PROVEN_OK) return e;

    pp_lines_t lines = { .alloc = alloc, .opts = opts };
    const proven_time_t deadline = opts->until ? opts->until : PROVEN_PROC_NO_DEADLINE;
    proven_size_t in_off = 0;
    bool in_open = s.in == PROVEN_PROC_STDIO_PIPE;
    bool streams_done = false, exited = false;
    proven_time_t exited_at = 0;
    proven_byte_t ob[PP_CHUNK], eb[PP_CHUNK];
    proven_err_t keep_err = PROVEN_OK, fatal = PROVEN_OK;

    for (;;) {
        const proven_time_t now = proven_time_monotonic_now();
        if (opts->stop && opts->stop(opts->stop_ctx)) { res->stopped = true; break; }
        if (now >= deadline) { res->timed_out = true; break; }
        if (!exited) {
            proven_proc_status_t st;
            const proven_err_t we = proven_proc_wait(p, PROVEN_PROC_DONT_WAIT, &st);
            if (we == PROVEN_OK) { exited = true; exited_at = now; }
            else if (we != PROVEN_ERR_TIMEOUT) { fatal = we; break; }   /* the status is lost: no wait will end */
        }
        if (exited && streams_done) break;
        /* After the exit, pipes held open by something it started are read 2 s at most. */
        if (exited && now - exited_at >= 2000 * PP_MS) break;
        if (in_open) {
            proven_size_t w = 0;
            const proven_err_t we = proven_proc_write_in(p, (proven_mem_view_t){ opts->in.ptr + in_off, opts->in.size - in_off },
                                                         PROVEN_PROC_DONT_WAIT, &w);
            in_off += w;
            if (we != PROVEN_ERR_TIMEOUT) {
                (void)proven_proc_close_in(p);
                in_open = false;
            }
        }
        proven_time_t slice = pp_min(deadline, now + 50 * PP_MS);
        if (in_open) slice = pp_min(slice, now + 10 * PP_MS);
        if (!streams_done) {
            proven_size_t on = 0, en = 0;
            const proven_err_t re = proven_proc_read(p, (proven_mem_mut_t){ ob, sizeof ob }, &on, (proven_mem_mut_t){ eb, sizeof eb }, &en, slice);
            if (re == PROVEN_OK) {
                if (keep_err == PROVEN_OK) keep_err = pp_keep(alloc, &res->out, opts->out_cap, &res->out_cut, ob, on);
                if (keep_err == PROVEN_OK) keep_err = pp_keep(alloc, &res->err, opts->err_cap, &res->err_cut, eb, en);
                pp_lines_feed(&lines, eb, en);
            } else if (re != PROVEN_ERR_TIMEOUT) {
                streams_done = true;
            }
        } else if (!exited) {
            proven_proc_status_t st;
            const proven_err_t we = proven_proc_wait(p, slice, &st);
            if (we == PROVEN_OK) { exited = true; exited_at = proven_time_monotonic_now(); }
            else if (we != PROVEN_ERR_TIMEOUT) { fatal = we; break; }
        }
    }
    if (res->stopped || res->timed_out || !exited || !streams_done) (void)proven_proc_kill_tree(p);
    if (in_open) (void)proven_proc_close_in(p);
    e = fatal != PROVEN_OK ? fatal : proven_sys_proc_settle(p->sys);
    if (e == PROVEN_OK) e = proven_proc_wait(p, PROVEN_PROC_NO_DEADLINE, &res->status);
    if (lines.line && lines.line_n > 0 && opts->on_err_line) pp_line_emit(&lines);
    pp_free(alloc, lines.line);
    proven_proc_close(p);
    if (e == PROVEN_OK && (keep_err != PROVEN_OK || lines.nomem)) e = PROVEN_ERR_NOMEM;
    if (e != PROVEN_OK) proven_proc_run_result_destroy(alloc, res);
    return e;
}

void proven_proc_run_result_destroy(proven_allocator_t alloc, proven_proc_run_result_t *res) {
    if (!res) return;
    proven_u8str_destroy(alloc, &res->out);
    proven_u8str_destroy(alloc, &res->err);
    *res = (proven_proc_run_result_t){ 0 };
}

#endif /* PROVEN_FREESTANDING */
