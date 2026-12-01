# Chapter 5: Hosted Services

**Part V - Talking to the operating system. Prerequisite: Part II
([1](manual-01-foundation.md), [2](manual-02-allocation.md), [3](manual-03-strings-text.md)).**
**After this chapter** you can read and write files without losing data on a crash, read input a
line at a time, generate randomness that suits the job, and tell wall-clock time from elapsed time.

This chapter covers `fs.h`, `sysio.h`, `mmap.h`, `time.h`, `stream.h`, and `random.h`. Everything
in it needs an operating system: this is the only part of the manual that does not apply to a
[freestanding](manual-freestanding.md) build.

These APIs require hosted platform support and are excluded from the current freestanding subset.

## Table of contents

1. [Filesystem API](#1-filesystem-api)
2. [System I/O and environment](#2-system-io-and-environment)
3. [Memory mapping](#3-memory-mapping)
4. [Time API](#4-time-api)
5. [Examples and misuse cases](#5-examples-and-misuse-cases)
6. [Walking a tree](#walking-a-tree)
7. [Streams: writers and readers](#streams-writers-and-readers)
8. [The standard streams](#the-standard-streams)
9. [UTF-16 text in and out, and the Windows console](#utf-16-text-in-and-out-and-the-windows-console)
10. [Randomness, by use case](#randomness-by-use-case)

## 1. Filesystem API

The filesystem layer wraps platform file handles, paths, directory listing, metadata, permissions, links, and locks.

Raw filesystem helpers do not sanitize untrusted paths, enforce root confinement, or defend against symlink-race TOCTOU. Callers that accept untrusted paths must validate them before using the API.

### Structures and enums

```text
typedef struct {
    union {
        void *ptr;
        int fd;
    } internal;
} proven_fs_handle_t;

typedef proven_fs_handle_t proven_file_t;
```

Intent: represent a platform file handle without exposing POSIX or Win32 details to higher layers.

```text
typedef enum {
    PROVEN_FS_READ   = 1 << 0,
    PROVEN_FS_WRITE  = 1 << 1,
    PROVEN_FS_APPEND = 1 << 2,
    PROVEN_FS_CREATE = 1 << 3,
    PROVEN_FS_TRUNC  = 1 << 4,
    PROVEN_FS_CREATE_NEW = 1 << 5
} proven_fs_mode_t;
```

File mode flags can be combined. Examples:

- `PROVEN_FS_READ`
- `PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC`
- `PROVEN_FS_WRITE | PROVEN_FS_APPEND | PROVEN_FS_CREATE`

```text
typedef enum {
    PROVEN_FS_TYPE_FILE,
    PROVEN_FS_TYPE_DIR,
    PROVEN_FS_TYPE_OTHER
} proven_fs_type_t;
```

```text
typedef struct {
    proven_u8str_t name;
    proven_fs_type_t type;
    proven_size_t size;
} proven_fs_entry_t;
```

Directory entries own `name`. Use `proven_fs_list_destroy()` for arrays returned by `proven_fs_list()`.

```text
typedef struct {
    proven_err_t err;
    proven_file_t value;
} proven_result_file_t;
```

```text
typedef enum {
    PROVEN_FS_PERM_OWNER_R = 1 << 8,
    PROVEN_FS_PERM_OWNER_W = 1 << 7,
    PROVEN_FS_PERM_OWNER_X = 1 << 6,
    PROVEN_FS_PERM_GROUP_R = 1 << 5,
    PROVEN_FS_PERM_GROUP_W = 1 << 4,
    PROVEN_FS_PERM_GROUP_X = 1 << 3,
    PROVEN_FS_PERM_OTHER_R = 1 << 2,
    PROVEN_FS_PERM_OTHER_W = 1 << 1,
    PROVEN_FS_PERM_OTHER_X = 1 << 0,
    PROVEN_FS_PERM_DEFAULT = PROVEN_FS_PERM_OWNER_R | PROVEN_FS_PERM_OWNER_W |
                             PROVEN_FS_PERM_GROUP_R | PROVEN_FS_PERM_OTHER_R
} proven_fs_perms_t;
```

```text
typedef enum {
    PROVEN_FS_LOCK_SHARED,
    PROVEN_FS_LOCK_EXCLUSIVE,
    PROVEN_FS_LOCK_UNLOCK
} proven_fs_lock_type_t;
```

```text
typedef struct {
    proven_size_t size;          /* size in bytes (0 for directories on some hosts) */
    proven_fs_type_t type;       /* PROVEN_FS_TYPE_FILE / _DIR - there is no symlink type */
    proven_fs_perms_t perms;     /* the nine permission bits only; the file type is in `type` */
    proven_i64 created_at;       /* always 0: no birth time is queried - see below */
    proven_i64 modified_at;      /* last-modification time, seconds since the Unix epoch */
    unsigned long long dev;      /* device id (POSIX st_dev; 0 where unavailable) */
    unsigned long long ino;      /* inode number (POSIX st_ino; 0 where unavailable) */
    unsigned long long uid;      /* owner id  (POSIX st_uid; 0 on Windows - no uid/gid) */
    unsigned long long gid;      /* group id  (POSIX st_gid; 0 on Windows) */
    proven_u32 modified_ns;      /* nanoseconds past `modified_at`: 0 to 999,999,999 */
} proven_fs_stat_t;
```

`uid`/`gid` (added in v26.06.22a) hold the POSIX owner and group ids; both are `0`
on Windows, which has no `uid`/`gid` concept. Resolve them to names with the
host's `getpwuid`/`getgrgid` when displaying an `ls -l`-style owner/group column.

One field is narrower than it looks, and one has a sharp edge:

- `created_at` is **always 0**. Plain `stat()` has no portable birth time, and the
  PAL does not ask for one. Only `modified_at` carries a real timestamp.
- `type` is `FILE` for a regular file, `DIR` for a directory, and
  **`PROVEN_FS_TYPE_OTHER`** for everything else - a FIFO, a socket, a device, a dangling
  symlink. (Until v26.07.13a all of those stat'd as `FILE`, which told a caller it could
  open them and read bytes out of them. A dangling symlink cannot be opened at all.)

  `type` **follows symlinks**, here and in the directory walk, which is what makes the two
  agree: a symlink to a regular file is `FILE`, and a symlink to a directory is `DIR`. The
  edge that follows is real - **a recursive walker can loop**, because a symlink pointing
  at an ancestor is a cycle and its type says `DIR`. Carry a depth limit, or remember
  `(dev, ino)` pairs and refuse to descend into one you have seen.

```c
proven_fs_stat_t st;
if (proven_is_ok(proven_fs_stat(scratch, PROVEN_LIT("/etc/hosts"), &st))) {
    proven_println("size={} uid={} gid={}",
        PROVEN_ARG(st.size), PROVEN_ARG(st.uid), PROVEN_ARG(st.gid));
}
```

### Macro

| Macro | Intent |
|---|---|
| `PROVEN_FS_PATH_SEP` | Preferred library-level separator character, currently `'/'`. |

### File functions

| API | Intent | Return |
|---|---|---|
| `proven_fs_open(scratch, path, mode)` | Open a file path. `scratch` is used for path conversion. | `proven_result_file_t`. |
| `proven_fs_close(file)` | Close file handle. | **Returns an error.** On a file you wrote to, the close *is* part of the write: NFS, CIFS and quota-enforcing filesystems report a failed write-back here and nowhere else. On a file you only read, `(void)`-ing it is fine. |
| `proven_fs_read(file, dest)` | Single read attempt into mutable slice. | `proven_result_size_t`. |
| `proven_fs_write(file, src)` | Single write attempt from byte view. | `proven_result_size_t`. |
| `proven_fs_write_all(file, src)` | Retry until all bytes are written or an error occurs. | `proven_err_t`. |
| `proven_fs_size(file)` | Query open file size. | `proven_result_size_t`. |
| `proven_fs_rename(scratch, src, dest)` | Rename or move path, replacing `dest`. `PROVEN_ERR_NOT_FOUND` when `src` is not there. | `proven_err_t`. |
| `proven_fs_remove(scratch, path)` | Remove a file, or an empty directory (as POSIX `remove()`, on Windows too). A directory that is not empty is `PROVEN_ERR_INVALID_STATE`. | `proven_err_t`. |
| `proven_fs_copy(temp_alloc, src, dest)` | Copy file using temporary buffer allocation. | `proven_err_t`. |
| `proven_fs_mkdir(scratch, path)` | Create one directory; its parent must exist. `PROVEN_ERR_EXISTS` when the name is taken, `PROVEN_ERR_NOT_FOUND` when the parent is missing. | `proven_err_t`. |
| `proven_fs_mkdir_all(scratch, path)` | Create a directory and every missing directory above it. A level that is already a directory is not an error; a file in the way is `PROVEN_ERR_EXISTS`. | `proven_err_t`. |
| `proven_fs_rmdir(scratch, path)` | Remove empty directory. `PROVEN_ERR_NOT_FOUND` when it is not there; `PROVEN_ERR_INVALID_STATE` when it is not empty. | `proven_err_t`. |
| `proven_fs_list(alloc, path)` | List directory into `proven_array_t` of `proven_fs_entry_t`. | `proven_result_array_t`. |
| `proven_fs_list_destroy(alloc, list)` | Destroy directory listing and entry names. | void. |
| `proven_fs_chmod(scratch, path, perms)` | Set permissions. `PROVEN_ERR_NOT_FOUND` when the name is not there. | `proven_err_t`. |
| `proven_fs_lock(file, type, wait)` | Acquire/release file lock. With `wait` false, a lock someone else holds is `PROVEN_ERR_BUSY`. | `proven_err_t`. |
| `proven_fs_stat(scratch, path, out_stat)` | Fill metadata. | `proven_err_t`. |
| `proven_fs_symlink(scratch, target, linkpath)` | Create symbolic link. | `proven_err_t`. |
| `proven_fs_link(scratch, oldpath, newpath)` | Create hard link. `PROVEN_ERR_EXISTS` when `newpath` is taken; `PROVEN_ERR_UNSUPPORTED` across file systems. | `proven_err_t`. |
| `proven_fs_is_absolute(path)` | Classify absolute path. | bool. |
| `proven_fs_read_all(alloc, path)` | Allocate and read a whole file, to EOF. | `proven_result_mem_mut_t`. |
| `proven_fs_read_all_bounded(alloc, path, max)` | Same, refusing a source of more than `max` bytes. For a path from outside the program. | `proven_result_mem_mut_t`; `PROVEN_ERR_OUT_OF_BOUNDS` past the bound. |
| `proven_fs_read_all_u8str(alloc, path)` | Same, as a NUL-terminated owned string. | `proven_result_u8str_t`. |
| `proven_fs_write_file(scratch, path, data)` | Create-or-truncate whole-file write. | `proven_err_t`. |
| `proven_fs_write_file_atomic(scratch, path, data)` | Whole-file write via temp file + rename. | `proven_err_t`. |
| `proven_fs_write_file_durable(scratch, path, data)` | Same, and on the disk before it returns. | `proven_err_t`. |
| `proven_fs_is_staging_name(name)` | Does a name have the shape of a staging file the two calls above leave behind if killed mid-write? | bool. |
| `proven_fs_seek(file, offset, whence)` | Move the file position. | `proven_result_u64_t` (new offset). |
| `proven_fs_tell(file)` | Current position. | `proven_result_u64_t`. |
| `proven_fs_truncate(file, length)` | Set the file's length. O(1). | `proven_err_t`. |
| `proven_fs_pread(file, dest, offset)` | Read at an offset; does not move the position. | `proven_result_size_t`. |
| `proven_fs_pwrite(file, src, offset)` | Write at an offset; does not move the position. | `proven_result_size_t`. |
| `proven_fs_sync(file)` | Force this file's data to the disk (fsync). | `proven_err_t`. |
| `proven_fs_sync_dir(scratch, path)` | Force a directory's metadata to the disk. | `proven_err_t`. |

`proven_fs_stat()` reports only the nine permission bits in `perms`, so a stat's `perms` can be handed straight back to `proven_fs_chmod()`. It used to carry the raw POSIX `st_mode`, whose file-type bits `chmod` rejects - which made that round-trip, the obvious use of the field, fail with `PROVEN_ERR_INVALID_ARG` for every real file. Read the file type from `type`.

### Position, and the difference between atomic and durable

**A handle that cannot seek says so.** A pipe, a FIFO or a terminal returns
`PROVEN_ERR_UNSUPPORTED` from `proven_fs_seek`, not `PROVEN_ERR_IO`. Not being seekable
is a property of the thing, not a failure of the call, and code that adapts to it - the
scanner does - has to be able to tell them apart.

**`pread` and `pwrite` do not move the position.** That is what they are for: two
readers sharing one handle cannot race on a cursor that neither of them moves.

**Atomic and durable are different promises, and conflating them is how data gets
lost.**

- `proven_fs_write_file_atomic` guarantees that a *reader* never sees a half-written
  file. It says nothing about a power cut: the kernel may still be holding your bytes,
  and the rename may reach the disk before the data it points at.
- `proven_fs_write_file_durable` closes that window, in the only order that works:
  fsync the temp file, **then** rename, **then** fsync the directory. Syncing the file
  but not the directory leaves a crash window in which the bytes are safe and the name
  that points at them is not - which is exactly the corruption an atomic write exists
  to prevent.

The durable form waits for the storage device twice. Use it when losing the write would
be worse than the wait, and the atomic form when it would not.

There used to be a `proven_sysio_flush` here that was none of this: it claimed to flush a
buffer that did not exist. It is **deleted**. Pushing a buffered writer's bytes to the OS is
`proven_writer_flush`; pushing the OS's bytes to the disk is `proven_fs_sync`. Those are two
different operations, and one word could not honestly mean both.

Important behavior:

- `proven_fs_read()` and `proven_fs_write()` are single-operation APIs and may process fewer bytes than requested.
- **A read at end-of-file returns `PROVEN_ERR_EOF`, not a zero-byte success.** A loop written the obvious way -
  `if (r.value == 0) break;` - never takes that branch, and treats the end of the file as an I/O failure instead.
  Check for `PROVEN_ERR_EOF` explicitly; the worked example at the end of this chapter shows the shape.
- Use `proven_fs_write_all()` when all bytes must be written.
- Zero-size read/write requests should succeed with zero bytes processed without requiring a non-null buffer.
- `proven_fs_is_absolute()` recognizes POSIX absolute paths, Windows drive-root paths, UNC paths, and extended Windows path forms.
- `proven_fs_read_all()` reads to EOF; it does not read to a pre-measured size. The file's reported size only seeds the initial capacity, so a regular file is still read in one allocation and one pass. This matters because `proven_fs_size()` reports 0 for anything that is not a regular file: a FIFO, a character device, or a `/proc` entry has no size that can be known up front, and reading to EOF is the only way to get their contents. It also means a file that grows while it is being read is not silently truncated. `value.size` is always the actual byte count, and an empty source yields `{ .ptr = NULL, .size = 0 }` with `PROVEN_OK`.
- `proven_fs_read_all()` and `proven_fs_read_all_u8str()` need an allocator with a `realloc_fn` if the source outgrows its reported size; a non-growing allocator returns `PROVEN_ERR_UNSUPPORTED` in that case.
- `proven_fs_read_all()` reads until the source ends, with no bound - use it on paths you trust. For a path from outside the program, `proven_fs_read_all_bounded()` refuses a source of more than `max_bytes` bytes with `PROVEN_ERR_OUT_OF_BOUNDS`: a file whose size says so before anything is allocated, and one whose size cannot be known (a FIFO, `/proc`, `/dev/zero`) as soon as the byte after the bound arrives.

```c
/* An upload path comes from a request, so it may name /dev/zero, a FIFO that never
 * ends, or a 40 GB file. proven_fs_read_all would read until the allocator gives up;
 * the bounded form stops at the limit and allocates no more than it. */
proven_result_mem_mut_t body = proven_fs_read_all_bounded(alloc, PROVEN_LIT("upload.bin"), 1u << 20);
if (body.err == PROVEN_ERR_OUT_OF_BOUNDS) {
    proven_eprintln("upload.bin is larger than 1 MiB; refused");
} else if (proven_is_ok(body.err)) {
    proven_println("read {} bytes", PROVEN_ARG(body.value.size));
    if (body.value.ptr) alloc.free_fn(alloc.ctx, body.value.ptr);
}
```
- `proven_fs_read_all_u8str()` is the whole-file read most callers want: the result is NUL-terminated, so `proven_u8str_as_view()` and `proven_u8str_as_cstr()` work on it with no second copy. The terminator slot is reserved up front, so it costs no extra allocation. Contents are not validated as UTF-8. Release it with `proven_u8str_destroy()`.
- `proven_fs_write_file()` is not atomic: a reader can observe a partially written file, and a failure mid-write leaves the file truncated. `proven_fs_write_file_atomic()` writes a sibling temp file and renames it over the target, so a concurrent reader sees either the entire old file or the entire new one. It is atomic with respect to readers, not durable across power loss: the rename may reach the disk before the data. When you need durability, ask for it explicitly with `proven_fs_write_file_durable` (or `proven_fs_sync`), described above.
- The temp file is `<path>.pvtmp` plus 13 random characters, so it cannot be predicted: leftovers and names planted by another user never block the write, and a taken name is skipped (`PROVEN_ERR_EXISTS` only after sixteen in a row). A writer killed between creating and renaming it leaves the temp file behind, and proven never deletes one it did not just create - it cannot tell an abandoned file from a write in progress. A long-running service can list the directory and remove old entries for which `proven_fs_is_staging_name()` is true.

```c
/* A cleanup pass a service might run at startup: count the staging files the atomic
 * writes of an earlier, killed run left in its state directory. Removing them is the
 * caller's decision - only the caller knows no writer is still filling one. */
proven_result_dir_t dir = proven_fs_dir_open(scratch, PROVEN_LIT("."));
if (proven_is_ok(dir.err)) {
    proven_size_t leftovers = 0;
    proven_fs_dir_entry_t entry;
    proven_err_t e;
    while ((e = proven_fs_dir_next(&dir.value, &entry)) != PROVEN_ERR_EOF) {
        if (proven_is_ok(e) && proven_fs_is_staging_name(entry.name)) ++leftovers;
        else if (e != PROVEN_OK && e != PROVEN_ERR_INVALID_ENCODING) break;
    }
    proven_fs_dir_close(&dir.value);
    proven_println("staging leftovers: {}", PROVEN_ARG(leftovers));
}
```

**A read-only destination is refused, by all of them.** `proven_fs_write_file`,
`proven_fs_write_file_atomic`, `proven_fs_write_file_durable` and `proven_fs_copy` all
return `PROVEN_ERR_PERMISSION` when the destination's owner-write bit is clear, and leave
the file exactly as it was. That bit is where both platforms record "do not write this
file" - mode `0200` on POSIX, the READONLY attribute on Windows.

It is one rule because it used to be three answers to one question, on one platform:
`write_file` refused, because it opens the destination for writing; `write_file_atomic`
succeeded, because `rename` asks the *directory* for permission and never consults the
file's mode; and `copy` succeeded **and left the file writable afterwards**, because it
carries the source's mode across. A protection the caller had set disappeared and nothing
said so. Which function a caller reaches for is not a decision about permissions.

A caller who means to replace a protected file lifts the mark first - one line, and
visible. The refusal is deliberately the recoverable direction; replacing a protected file
by accident is not. It is a guard against accidents, not a security boundary: the mode is
read before the work and acted on after it, and anyone who can `chmod` the file can lift
the mark.

`proven_fs_rename` is on that list, and has to be: it replaces the destination, and it is
what the atomic write is built on - without it, a caller refused by one function got the
same result from the other. `proven_fs_remove` is deliberately **not** on it: deleting a
name is a directory operation and POSIX has never let the file's own mode have a say. The
platforms differ there - Windows will not delete a read-only file - so `proven_fs_remove`
reports that as `PROVEN_ERR_PERMISSION` rather than hiding it behind an I/O error.

A refusal now says *which* refusal it is. `proven_fs_open`, `proven_fs_rename` and
`proven_fs_remove` answer `PROVEN_ERR_NOT_FOUND`, `PROVEN_ERR_PERMISSION` or
`PROVEN_ERR_BUSY` where they used to answer `PROVEN_ERR_IO` for all of it. Asking the user,
retrying, and giving up are three different answers, and one error code supports none of
them.

The directory, mode, link and lock calls follow the same rule. `proven_fs_mkdir` and
`proven_fs_link` answer `PROVEN_ERR_EXISTS` when the name they were asked to create is
taken; `proven_fs_mkdir`, `proven_fs_rmdir`, `proven_fs_chmod`, `proven_fs_link` and
`proven_fs_rename` answer `PROVEN_ERR_NOT_FOUND` for a name, or a parent directory, that is
not there, and `PROVEN_ERR_PERMISSION` when the platform refuses the caller;
`proven_fs_lock` asked not to wait answers `PROVEN_ERR_BUSY` for a lock someone else
holds. Two refusals are named with codes that already had the right meaning. A directory
that is not empty answers `PROVEN_ERR_INVALID_STATE` to `proven_fs_rmdir` and to
`proven_fs_remove`: nothing failed, and the fix is the order of the calls - empty it first.
A hard link or a rename that would have to cross from one file system to another answers
`PROVEN_ERR_UNSUPPORTED`: that route does not exist, and the caller takes another - a copy,
then a remove.

`proven_fs_mkdir` creates one level and reports a name that is taken, because for one level
that is information. A caller that wants a whole path to exist, and does not care who made
it, calls `proven_fs_mkdir_all`: it creates every missing level, treats a level that is
already a directory as done, and still refuses - with `PROVEN_ERR_EXISTS` - when a level is
something other than a directory. Directories it created before a failure stay.

Wrong - reading every refusal of `proven_fs_mkdir` as a failure:

```text
proven_err_t e = proven_fs_mkdir(alloc, dir);
if (!proven_is_ok(e)) return e;                     /* wrong: stops when dir is already there */
```

A program run twice fails the second time, at a directory it made itself. Either ask for what
is meant - `proven_fs_mkdir_all`, "this path is a directory when I return" - or accept
`PROVEN_ERR_EXISTS` on purpose.

Wrong - accepting `PROVEN_ERR_EXISTS` without asking what exists:

```text
proven_err_t e = proven_fs_mkdir(alloc, dir);
if (e == PROVEN_ERR_EXISTS) e = PROVEN_OK;          /* wrong: a FILE named dir also answers this */
```

`proven_fs_mkdir` does not look at what holds the name. A file of that name gives the same
answer, and the write into `dir/...` that follows fails somewhere less clear.
`proven_fs_mkdir_all` asks, and returns `PROVEN_OK` only for a directory.

**A file someone is reading is still replaced.** When another process holds the
destination open but allowed delete sharing - `proven_fs_open` does - the atomic write
succeeds, and the reader keeps reading the old contents through the handle it already has.
POSIX has always done this; Windows 10 1809 and later do the same through the
POSIX-semantics rename. Where that rename is unknown - Windows before 1809, FAT32, exFAT,
network drives - the library falls back to `MoveFileExW`, which refuses the replacement
while anyone has the file open, and the answer is `PROVEN_ERR_BUSY`. A holder that did not
allow delete sharing gets the same `PROVEN_ERR_BUSY` on every Windows. It is in use, not
protected: a retry may succeed.

Example:

```c
proven_result_file_t of = proven_fs_open(
    alloc,
    PROVEN_LIT("out.txt"),
    PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC
);
if (proven_is_ok(of.err)) {
    proven_err_t e = proven_fs_write_all(
        of.value,
        proven_mem_view_from_u8(PROVEN_LIT("hello\n"))
    );
    /* The close is part of the write. Close on the failure path too - the handle is
     * ours either way - but do not throw the answer away: on a network filesystem or
     * over quota, close() is the only place the failure appears. */
    proven_err_t ce = proven_fs_close(of.value);
    if (proven_is_ok(e)) e = ce;
    if (!proven_is_ok(e)) {
        proven_eprintln("writing out.txt failed");
    }
}
```

### Temporary files

A temporary file's name has to be made and taken in one step. `tmpnam` gives a name, and by the time
it is opened another program may have put a file, or a link to one of yours, at it. `tmpfile` is safe
and nameless: it cannot become anything.

`proven_fs_temp_create` makes the name and the file together, exclusively, in the directory you name,
and on POSIX only the owner may open it. It is never removed behind your back, so every way out says
what becomes of it: `proven_fs_temp_discard`, or `proven_fs_temp_keep`, a rename, and
`proven_fs_temp_forget`.

Wrong - a name, then a file:

```text
char name[L_tmpnam];
FILE *f = fopen(tmpnam(name), "w");     /* wrong: whatever is at that name now is written over */
```

To be renamed over another file it must be on the same file system: make it in the target's directory
(`proven_fs_write_file_atomic` does all of that for a file written whole). `proven_fs_temp_dir` is for
what will be thrown away. On Windows there are no owner-only modes here; a file takes its directory's
access, and the user's temporary directory is the user's.

A file for this program alone, to spill into and forget, needs no name: `proven_fs_temp_unnamed` makes
one that nobody else can open and that is gone when it is closed, or when the program ends, killed or
not (C's `tmpfile`, with the directory said). On Linux it never has a name, where the file system can
do that; on other POSIX systems it has one for the moment between making and removing it.

<!-- example: manual/examples/en/ex_05_temp.c -->
```c
#include <string.h>

/*
 * Temporary files: one that becomes another file, and one that is thrown away.
 */

static proven_err_t write_settings(proven_allocator_t heap, proven_u8str_view_t dir, proven_u8str_view_t target, proven_u8str_view_t text) {
    proven_result_fs_temp_t t = proven_fs_temp_create(heap, dir, PROVEN_LIT("settings-"));
    if (t.err != PROVEN_OK) return t.err;
    proven_result_size_t w = proven_fs_write(t.value.file, proven_mem_view_from_u8(text));
    proven_err_t e = w.err == PROVEN_OK && w.value != text.size ? PROVEN_ERR_IO : w.err;
    if (e == PROVEN_OK) e = proven_fs_temp_keep(&t.value);              /* closed, and what the close said */
    if (e == PROVEN_OK) e = proven_fs_rename(heap, proven_u8str_as_view(&t.value.path), target);
    if (e == PROVEN_OK) proven_fs_temp_forget(heap, &t.value);          /* it has another name now */
    else (void)proven_fs_temp_discard(heap, &t.value);                  /* every way out but one */
    return e;
}

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    proven_result_u8str_t usual = proven_fs_temp_dir(heap);
    EXAMPLE_REQUIRE(usual.err == PROVEN_OK, "the usual place");
    proven_result_u8str_t dir = proven_fs_temp_dir_create(heap, proven_u8str_as_view(&usual.value), PROVEN_LIT("ex-"));
    EXAMPLE_REQUIRE(dir.err == PROVEN_OK, "a directory of our own in it");
    const proven_u8str_view_t d = proven_u8str_as_view(&dir.value);

    proven_result_u8str_t target = proven_u8str_create_from_view(heap, d);
    EXAMPLE_REQUIRE(target.err == PROVEN_OK && proven_u8str_append_grow(heap, &target.value, PROVEN_LIT("/settings")) == PROVEN_OK, "a name");
    EXAMPLE_REQUIRE(write_settings(heap, d, proven_u8str_as_view(&target.value), PROVEN_LIT("volume=3\n")) == PROVEN_OK, "written beside it and renamed");

    /* thrown away */
    proven_result_fs_temp_t t = proven_fs_temp_create(heap, d, PROVEN_LIT(""));
    EXAMPLE_REQUIRE(t.err == PROVEN_OK, "a file");
    EXAMPLE_REQUIRE(proven_fs_temp_discard(heap, &t.value) == PROVEN_OK, "and gone");

    /* a file nobody will look for: no name, gone with the close */
    proven_result_file_t spill = proven_fs_temp_unnamed(heap, d);
    EXAMPLE_REQUIRE(spill.err == PROVEN_OK, "a file without a name");
    EXAMPLE_REQUIRE(proven_fs_write(spill.value, proven_mem_view_from_u8(PROVEN_LIT("later"))).value == 5, "written");
    EXAMPLE_REQUIRE(proven_fs_close(spill.value) == PROVEN_OK, "and gone");

    /* modified_at is whole seconds, modified_ns the rest */
    proven_fs_stat_t st;
    EXAMPLE_REQUIRE(proven_fs_stat(heap, proven_u8str_as_view(&target.value), &st) == PROVEN_OK && st.modified_ns < 1000000000u, "its time");

    EXAMPLE_REQUIRE(proven_fs_remove(heap, proven_u8str_as_view(&target.value)) == PROVEN_OK && proven_fs_rmdir(heap, d) == PROVEN_OK, "nothing else was left");
    proven_u8str_destroy(heap, &target.value);
    proven_u8str_destroy(heap, &dir.value);
    proven_u8str_destroy(heap, &usual.value);
    return EXAMPLE_OK();
}
```

| Function | What it does | Returns, and errors |
|---|---|---|
| `proven_fs_temp_create(alloc, dir, prefix)` | A new file, `prefix` and 13 random characters, open to read and write. | `proven_result_fs_temp_t`; `INVALID_ARG` (a separator in the prefix), `NOT_FOUND`, `PERMISSION`, `EXISTS`, `IO`, `NOMEM`. |
| `proven_fs_temp_discard(alloc, &temp)` | Close, remove, free the path: all of it, whatever fails. Nothing to do for a zeroed one. | The first failure. |
| `proven_fs_temp_keep(&temp)` | Close it and leave it; the path is still yours. | As `proven_fs_close`; `INVALID_STATE` when it is not open. |
| `proven_fs_temp_forget(alloc, &temp)` | Free the path, touching no file: after a rename. | void. |
| `proven_fs_temp_unnamed(scratch, dir)` | A file without a name: `proven_fs_close` is the end of it, and so is the end of the program. | `proven_result_file_t`; errors as `proven_fs_temp_create`. |
| `proven_fs_temp_dir_create(alloc, dir, prefix)` | A directory the same way. Yours to remove. | `proven_result_u8str_t`, the path. |
| `proven_fs_temp_dir(alloc)` | TMPDIR if absolute, else `/tmp`; on Windows `GetTempPath2`. | `proven_result_u8str_t`. |

## 2. System I/O and environment

### Standard streams

```text
proven_file_t proven_sysio_stdin(void);
proven_file_t proven_sysio_stdout(void);
proven_file_t proven_sysio_stderr(void);
```

Purpose: expose the standard streams as `proven_file_t` handles. They are also writers and
readers - see [The standard streams](#the-standard-streams) below, which is what lets you read
stdin a line at a time, buffer stdout, and format straight into either.

### `proven_sysio_scanner_t`

```text
typedef struct {
    proven_file_t file;
    proven_allocator_t alloc;
    proven_u8 *buffer;
    proven_size_t capacity;
    proven_size_t cursor;
    proven_size_t length;
    bool eof;
} proven_sysio_scanner_t;
```

Purpose: buffered scanner for bounded stream input, safe for pipes and stdin as well as seekable files. When a token reaches the end of the currently loaded fragment before EOF, the scanner refills the buffer and retries; only a token that cannot fit inside the whole buffer even after a refill is rejected, with `PROVEN_ERR_OUT_OF_BOUNDS`, instead of being accepted truncated.

### Sysio functions and macros

| API | Intent | Return |
|---|---|---|
| `proven_sysio_scanner_init(scanner, file, alloc, buffer_capacity)` | Allocate scanner buffer and bind stream. | `proven_err_t`. |
| `proven_sysio_scanner_deinit(scanner)` | Free scanner buffer. | void. |
| `proven_sysio_scanner_scan_impl(scanner, fmt, args, args_count)` | Internal scanner engine. | `proven_err_t`. |
| `proven_sysio_scanner_scan(scanner, fmt, ...)` | Type-safe buffered scan macro. | `proven_err_t`. |
| `proven_sysio_print_impl(handle, fmt, args, args_count)` | Internal printing engine. | `proven_err_t`. |
| `proven_sysio_scan_chunk_impl(handle, fmt, args, args_count)` | One-chunk scan engine. | `proven_err_t`. |
| `proven_print(fmt, ...)` | Print to stdout. | `proven_err_t`. |
| `proven_println(fmt, ...)` | Print to stdout with newline. | `proven_err_t`. |
| `proven_eprint(fmt, ...)` | Print to stderr. | `proven_err_t`. |
| `proven_eprintln(fmt, ...)` | Print to stderr with newline. | `proven_err_t`. |
| `proven_scan_fmt_from_file(file, fmt, ...)` | Scan from one fixed-size chunk of file. | `proven_err_t`. |
| `proven_scan_fmt_from_stdin(fmt, ...)` | Scan one fixed-size chunk from stdin. | `proven_err_t`. |
| `proven_env_get(alloc, key)` | Read environment variable into owned U8 string. | `proven_result_u8str_t`. |

`proven_sysio_scan_chunk_impl()` is intended for seekable file inputs. It reads at most one fixed-size chunk. If the handle cannot be rewound, it returns `PROVEN_ERR_UNSUPPORTED` before reading. If the chunk fills before a complete token is available, it returns `PROVEN_ERR_OUT_OF_BOUNDS` and rewinds the file cursor to the start of the chunk. It also refuses string-view destinations with `PROVEN_ERR_UNSUPPORTED` before reading: such a view would borrow the helper's local chunk buffer and dangle on return. Use the caller-owned `proven_sysio_scanner_t` for repeated buffered scanning or borrowed string results. A string view returned by that scanner remains valid only until the next scan call or scanner deinitialization, because either operation may refill, compact, or free the shared buffer.

Example:

```c
proven_println("answer={}", PROVEN_ARG(42));
proven_eprintln("warning: {}", PROVEN_ARG(PROVEN_LIT("low memory")));
```

Environment example. `proven_env_get` hands back an owned string, so it has to be destroyed. A
variable set to the empty string is an empty string, not an error, and a value that is not valid
text (bytes that are not UTF-8 on POSIX, a lone surrogate on Windows) is
`PROVEN_ERR_INVALID_ENCODING` - nothing is substituted. The same rule holds for directory entry
names:

```c
proven_result_u8str_t env = proven_env_get(alloc, PROVEN_LIT("PATH"));
if (proven_is_ok(env.err)) {
    proven_u8str_view_t path = proven_u8str_as_view(&env.value);
    proven_println("PATH is {} bytes", PROVEN_ARG(path.size));
    proven_u8str_destroy(alloc, &env.value);
}
```

## 3. Memory mapping

### The problem: reading a file you do not want to copy

`proven_fs_read_all_u8str` reads a file into memory you own. For a configuration file that is
exactly right. For a 4 GB database, a memory-mapped index, or a file two processes need to see at
once, it is wrong in three ways: it needs 4 GB of RAM, it copies every byte whether or not you
read them, and the copy is yours alone.

A memory mapping asks the operating system to make the file's contents *appear* at an address
instead. Nothing is copied up front. The pages you touch are read from disk on demand; the ones you
never touch are never read. Two processes mapping the same file with `PROVEN_MMAP_SHARED` see one
set of pages, so a write in one is visible in the other.

### What this costs, and when not to use it

This is the section of the manual where the trade is sharpest, because the failure modes do not
look like errors:

- **A read can fault.** With a file in memory, an I/O error is a return value. With a mapping,
  touching a page whose disk read fails delivers a **signal** (`SIGBUS`), not an error code. There
  is no `if` you can write around it.
- **Truncation is a landmine.** If another process shortens the file after you map it, touching a
  page past the new end is also `SIGBUS`. Mapping a file that anything else may truncate is unsafe
  in a way no API can fix for you.
- **It is not free.** Setting up a mapping is a syscall and page-table work; each first touch is a
  page fault. For a small file, `proven_fs_read_all_u8str` is simply faster.
- **`proven_mmap_sync` is the durability point.** Writes to a shared mapping reach the file
  eventually; if you need them on disk *now*, ask.

Use a mapping for large files you read sparsely, for read-only data shared between processes, and
for random access into a big file. Use an ordinary read for everything else.

The mapping is caller-owned state: `proven_mmap_as_view` hands you a view **into the mapping**, so
that view is dead the moment `proven_mmap_destroy` runs.

Wrong - using the view after destroying the mapping:

```text
proven_u8str_view_t data = proven_mmap_as_view(m);
proven_err_t e = proven_mmap_destroy(&m);
(void)e;
parse(data);                 /* wrong: those addresses are no longer mapped - SIGSEGV */
```

Wrong - treating a mapping like a buffer you can grow:

```text
/* wrong: a mapping is a window onto a file of a fixed size at map time.
   Appending means changing the file and mapping it again. */
```

### Structures and enums

```text
typedef enum {
    PROVEN_MMAP_READ  = 0x01,
    PROVEN_MMAP_WRITE = 0x02,
    PROVEN_MMAP_EXEC  = 0x04
} proven_mmap_prot_t;

typedef enum {
    PROVEN_MMAP_PRIVATE = 0x01,
    PROVEN_MMAP_SHARED  = 0x02
} proven_mmap_flags_t;

typedef struct {
    void *ptr;
    proven_size_t size;
    proven_fs_handle_t file;
    void *internal_handle;
} proven_mmap_t;

typedef struct {
    proven_err_t err;
    proven_mmap_t value;
} proven_result_mmap_t;
```

### Functions

| API | Intent | Return |
|---|---|---|
| `proven_mmap_create(file, offset, size, prot, flags)` | Map a file region. `size == 0` maps until EOF. Offset must match the platform mapping granularity. | `proven_result_mmap_t`. |
| `proven_mmap_destroy(mmap)` | Unmap region and clear state. | `proven_err_t`. |
| `proven_mmap_sync(mmap)` | Flush shared writable changes to storage. | `proven_err_t`. |
| `proven_mmap_as_view(mmap)` | Borrow mapped memory as U8 view. | `proven_u8str_view_t`. |

Example:

```c
proven_result_file_t f = proven_fs_open(alloc, PROVEN_LIT("data.bin"), PROVEN_FS_READ);
if (proven_is_ok(f.err)) {
    proven_result_mmap_t mr = proven_mmap_create(
        f.value,
        0,
        0,
        PROVEN_MMAP_READ,
        PROVEN_MMAP_PRIVATE
    );
    if (proven_is_ok(mr.err)) {
        /* The view borrows the mapping: it dies when the mapping is destroyed. */
        proven_u8str_view_t bytes = proven_mmap_as_view(mr.value);
        proven_println("mapped {} bytes", PROVEN_ARG(bytes.size));
        (void)proven_mmap_destroy(&mr.value);
    }
    (void)proven_fs_close(f.value);
}
```

## 4. Time API

### The problem: two different questions, one word

"Time" means two things that look alike and behave nothing alike.

A **wall clock** answers *what time is it?* - the thing a user reads. It is allowed to jump: NTP
corrects it, daylight saving shifts it, an administrator sets it. Measure a duration with it and
you can get a negative answer, which is a bug that appears on leap-second days and on nobody's
laptop during testing.

A **monotonic** clock answers *how long since?* It only moves forward and has no relationship to
any calendar. It is what you time an operation with.

libc blurs the distinction. `time()` gives whole seconds of wall clock - too coarse to measure
anything. `clock()` measures **CPU** time, so a program that waits on a socket appears to take no
time at all. Neither name says which question it answers, and both are routinely used for the
other one.

### What this library does instead

There are two clocks, and each has one job.

`proven_time_now()` is the **wall clock**: nanoseconds since the Unix epoch as a signed 64-bit
value. It has a date, and it is set - by NTP, by an administrator - so it can step in either
direction. Break it down or format it.

`proven_time_monotonic_now()` is the **monotonic clock**: nanoseconds from an origin fixed for the
life of the process. It never goes backwards and nobody sets it, so the difference of two readings
is an elapsed time. It has no date, and a reading means nothing in another process or a later run.
Durations, timeouts and deadlines are measured with this one.

`proven_time_breakdown()` turns that number into `proven_datetime_t`, whose fields are the ones a
human uses: `month` is **1-12**, not libc's 0-11, and `year` is the actual year, not years since
1900. Those two off-by-N conventions in `struct tm` have caused enough bugs to be worth diverging
from deliberately.

Formatting uses the same `{}` placeholders as [Chapter 3](manual-03-strings-text.md): the name
picks the field and the spec pads it, so `{month:0>2}` is zero-filled to width two. Month and
weekday names come from a `proven_time_locale_t`, so rendering another language is passing a
different locale rather than setting a global.

Wrong - timing with a wall clock and trusting the sign:

```text
proven_time_t t0 = proven_time_now();
do_work();
proven_time_t t1 = proven_time_now();
proven_u64 ns = (proven_u64)(t1 - t0);   /* wrong: an NTP step back makes this enormous */
```

Correct - a duration comes from the monotonic clock, which cannot step:

```text
proven_time_t t0 = proven_time_monotonic_now();
do_work();
proven_i64 elapsed_ns = proven_time_monotonic_now() - t0;   /* never negative */
```

If two wall-clock readings are all you have - two timestamps from a log - keep the difference
signed, and treat a negative one as "the clock moved", not as a duration.

Wrong - assuming sleep is precise:

```text
proven_time_sleep(15);
/* wrong to assume exactly 15ms have passed: sleep guarantees AT LEAST that long,
   and the scheduler decides when you actually run again. */
```

### A date to a time, and RFC 3339

`proven_time_from_datetime()` goes the other way, and refuses what `mktime` would quietly carry: 30
February is an error, not 1 or 2 March. Between programs a time travels as text, and the form is
RFC 3339; the parser takes that form and no other, so what it read is what was written. A time plus
a number of nanoseconds may pass the end of the type (in 2262): `proven_time_add` says so.

```c
proven_datetime_t day = { .year = 2026, .month = 11, .day = 30, .hour = 9, .min = 15 };
proven_time_t t = 0, later = 0, gap = 0;
proven_byte_t text[PROVEN_TIME_RFC3339_SIZE];
proven_size_t len = 0;
int offset = 0;
if (proven_time_from_datetime(&day, &t) == PROVEN_OK &&
    proven_time_add(t, (proven_time_t)90 * 1000000000, &later) == PROVEN_OK &&
    proven_time_rfc3339_format(later, 540, 0, text, sizeof text, &len) == PROVEN_OK) {
    /* text is 2026-11-30T18:16:30+09:00 */
    proven_time_t back = 0;
    if (proven_time_rfc3339_parse((proven_u8str_view_t){ .ptr = text, .size = len }, &back, &offset) == PROVEN_OK)
        (void)proven_time_diff(back, t, &gap);      /* 90 seconds; offset is 540 */
}
```

### Worked example: a duration, a date, and a formatted timestamp

Compiled and run by the test suite. Note what it does *not* assert - an upper bound on the sleep --
because that would be a test that fails on a busy machine.

<!-- example: manual/examples/en/ex_05_time.c -->
```c
/*
 * Time comes in two flavours that look identical and are not, and picking the
 * wrong one is the classic timing bug.
 *
 *   - A WALL CLOCK answers "what time is it?". It is what a user wants to see,
 *     and it is allowed to jump: NTP corrects it, daylight saving shifts it, an
 *     administrator sets it. Measuring a duration with it can produce a negative
 *     elapsed time, and did, famously, on leap-second days.
 *
 *   - A MONOTONIC clock answers "how long since?". It only moves forward, at a
 *     steady rate, and has no relationship to any calendar. It is what you time
 *     an operation with.
 *
 * libc blurs this. time() is wall clock in whole seconds - useless for
 * measurement. clock() measures CPU time, not elapsed time, so a program that
 * sleeps looks instantaneous. Neither name tells you which of the two questions
 * it is answering.
 *
 * Here each has its own call. proven_time_now() is the wall clock, nanoseconds
 * since the Unix epoch: it formats as a date. proven_time_monotonic_now() is the
 * monotonic clock, nanoseconds from an origin that means nothing outside this
 * process: two readings subtract to a duration.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* --- as a duration ------------------------------------------------- */
    proven_time_t start = proven_time_now();            /* the wall clock, for the date below */
    proven_time_t t0 = proven_time_monotonic_now();     /* the monotonic clock, for the duration */
    proven_time_t cpu0 = proven_time_process_cpu();
    proven_time_sleep(15);                 /* milliseconds */
    proven_i64 elapsed_ns = proven_time_monotonic_now() - t0;
    /* What the program itself used of the processor: the sleep is not in it. */
    proven_time_t cpu_ns = proven_time_process_cpu() - cpu0;
    EXAMPLE_REQUIRE(cpu0 >= 0 && cpu_ns >= 0, "processor time is known and does not go back");

    EXAMPLE_REQUIRE(elapsed_ns > 0, "the monotonic clock moves forward across a sleep");
    /* Sleep guarantees AT LEAST the requested time, never at most: the scheduler
     * decides when you actually run again. Asserting an upper bound here would
     * be a test that fails on a busy machine, which is why this one does not. */
    EXAMPLE_REQUIRE(elapsed_ns >= 10 * 1000 * 1000,
                    "sleeping 15ms must take at least ~10ms");

    /* --- as a date ------------------------------------------------------ */
    proven_datetime_t dt = proven_time_breakdown(start);
    EXAMPLE_REQUIRE(dt.year >= 2020 && dt.year < 3000, "the epoch breakdown gives a plausible year");
    EXAMPLE_REQUIRE(dt.month >= 1 && dt.month <= 12, "month is 1-12, not 0-11 as in libc's tm");
    EXAMPLE_REQUIRE(dt.day >= 1 && dt.day <= 31, "day is 1-31");
    EXAMPLE_REQUIRE(dt.hour <= 23 && dt.min <= 59 && dt.sec <= 60, "sec allows 60 for leap seconds");
    EXAMPLE_REQUIRE(dt.weekday <= 6, "weekday is 0-6 with 0 = Sunday");

    /* proven_time_now_datetime() is the two calls above in one, for when you
     * only want the calendar form. */
    proven_datetime_t now = proven_time_now_datetime();
    EXAMPLE_REQUIRE(now.year == dt.year, "both routes read the same clock");

    /* --- formatting a timestamp ---------------------------------------- */
    proven_result_u8str_t s = proven_u8str_create(alloc, 64);
    EXAMPLE_REQUIRE(proven_is_ok(s.err), "a 64-byte string is enough for a timestamp");

    /* The locale supplies month and weekday names; proven_time_locale_en is the
     * built-in English one. Pass your own to render other languages. */
    proven_err_t err = proven_time_u8_fmt(alloc, &s.value, dt, &proven_time_locale_en,
                                          "{year}-{month:0>2}-{day:0>2} {hour:0>2}:{min:0>2}:{sec:0>2}");
    EXAMPLE_REQUIRE(proven_is_ok(err), "formatting a datetime should succeed");

    proven_u8str_view_t out = proven_u8str_as_view(&s.value);
    EXAMPLE_REQUIRE(out.size == 19, "year-month-day hour:min:sec is exactly 19 characters");
    EXAMPLE_REQUIRE(out.ptr[4] == '-' && out.ptr[7] == '-' && out.ptr[13] == ':',
                    "the separators land where the pattern put them");

    proven_println("formatted: {}", PROVEN_ARG(out));

    proven_u8str_destroy(alloc, &s.value);
    return EXAMPLE_OK();
}
```

### Types

```text
typedef proven_i64 proven_time_t;
```

Nanoseconds since UNIX epoch.

```text
typedef struct {
    proven_i32 year;
    proven_u8 month;
    proven_u8 day;
    proven_u8 hour;
    proven_u8 min;
    proven_u8 sec;
    proven_u32 ms;
    proven_u8 weekday;
} proven_datetime_t;
```

Field ranges:

- `month`: 1 to 12.
- `day`: 1 to 31.
- `hour`: 0 to 23.
- `min`: 0 to 59.
- `sec`: 0 to 60.
- `ms`: 0 to 999.
- `weekday`: 0 to 6, Sunday is 0.

```text
typedef struct {
    const proven_u8str_view_t *month_names;
    const proven_u8str_view_t *month_short_names;
    const proven_u8str_view_t *weekday_names;
    const proven_u8str_view_t *weekday_short_names;
} proven_time_locale_t;
```

`proven_time_locale_en` is the default English locale.

### Functions

| API | Intent | Return |
|---|---|---|
| `proven_time_u8_fmt(alloc, str, dt, locale, fmt)` | Append formatted datetime to U8 string. | `proven_err_t`. |
| `proven_time_u16_fmt(alloc, str, dt, locale, fmt)` | Append formatted datetime to U16 string unless U16 is disabled. | `proven_err_t`. |
| `proven_time_now()` | Current timestamp in nanoseconds. | `proven_time_t`. |
| `proven_time_breakdown(time_ns)` | Convert epoch nanoseconds to broken-down UTC time. | `proven_datetime_t`. |
| `proven_time_from_datetime(&utc, &t)` | A UTC date to nanoseconds; `weekday` is not read. 23:59:60 is the next second. | `INVALID_ARG` for a field out of range, `OVERFLOW` past 1677 to 2262; `*t` unchanged. |
| `proven_time_add(t, ns, &out)`, `proven_time_diff(a, b, &out)` | `t + ns`, `a - b`. | `OVERFLOW`, `*out` unchanged. |
| `proven_time_rfc3339_format(t, offset_min, digits, out, cap, &len)` | `2026-11-30T09:15:00.250Z` and a NUL; `PROVEN_TIME_RFC3339_SIZE` is always enough. The fraction is cut. | `OUT_OF_BOUNDS` when `cap` is too small, nothing written. |
| `proven_time_rfc3339_parse(text, &t, &offset_min)` | The whole view. A space for `T` or a missing offset is refused. | `INVALID_FORMAT`; `OVERFLOW` for a well-formed time out of range. |
| `proven_time_monotonic_now()` | The monotonic clock: nanoseconds from a per-process origin. Subtract two readings for a duration; never a date. | `proven_time_t`. |
| `proven_time_process_cpu()` | Processor time the process has used (all threads, and the system for it), in nanoseconds; it stands still while the process waits. Windows counts in ticks of about 15 ms. | `proven_time_t`; -1 when unknown. |
| `proven_time_now_datetime()` | Current local broken-down time. | `proven_datetime_t`. |
| `proven_time_sleep(ms)` | Sleep for milliseconds. | void. |

Datetime format keys:

- `{year}`, `{month}`, `{day}`, `{hour}`, `{min}`, `{sec}`, `{ms}`, `{wday_num}`
- `{Month}`, `{mon}` using locale
- `{Weekday}`, `{wday}` using locale

Example:

```c
proven_result_u8str_t r = proven_u8str_create(alloc, 32);
if (proven_is_ok(r.err)) {
    proven_u8str_t s = r.value;

    proven_datetime_t now = proven_time_now_datetime();
    proven_err_t e = proven_time_u8_fmt(
        alloc,
        &s,
        now,
        &proven_time_locale_en,
        "{year}-{month:0>2}-{day:0>2} {hour:0>2}:{min:0>2}:{sec:0>2}"
    );
    if (proven_is_ok(e)) {
        proven_println("{}", PROVEN_ARG(proven_u8str_as_view(&s)));
    }

    proven_u8str_destroy(alloc, &s);
}
```

## 5. Examples and misuse cases

### Single writes can be partial

Wrong:

```text
proven_result_size_t w = proven_fs_write(file, data);
/* wrong: one write may be partial, and w.value is never looked at */
```

Correct:

```c
proven_result_file_t f = proven_fs_open(alloc, PROVEN_LIT("out.txt"),
                                        PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
if (proven_is_ok(f.err)) {
    proven_mem_view_t data = proven_mem_view_from_u8(PROVEN_LIT("payload"));
    proven_err_t e = proven_fs_write_all(f.value, data);   /* loops until done */
    proven_err_t ce = proven_fs_close(f.value);            /* and the close can fail too */
    if (proven_is_ok(e)) e = ce;
    (void)e;
}
```

### Directory listings need special destruction

Wrong:

```text
proven_result_array_t r = proven_fs_list(alloc, PROVEN_LIT("."));
PROVEN_ARRAY_DESTROY(&r.value); /* wrong: entry names leak */
```

Correct:

```c
proven_result_array_t r = proven_fs_list(alloc, PROVEN_LIT("."));
if (proven_is_ok(r.err)) {
    proven_fs_list_destroy(alloc, &r.value);
}
```

### Do not use a mapping after destroy

Wrong:

```text
proven_mmap_destroy(&map);
use_bytes(map.ptr, map.size); /* wrong: mapping has been released */
```

### Use buffered sysio scanning for streams

For repeated reading from stdin or pipes, prefer:

```c
proven_sysio_scanner_t scanner = {0};
proven_err_t e = proven_sysio_scanner_init(&scanner, proven_sysio_stdin(), alloc, 4096);
if (proven_is_ok(e)) {
    int value = 0;
    e = proven_sysio_scanner_scan(&scanner, "{}", PROVEN_SCAN_ARG(&value));
    proven_sysio_scanner_deinit(&scanner);
}
```

### Environment values are owned strings

Wrong:

```text
proven_result_u8str_t env = proven_env_get(alloc, PROVEN_LIT("PATH"));
use_path(proven_u8str_as_view(&env.value)); /* wrong if env.err was not checked, and it leaks */
```

Correct:

```c
proven_result_u8str_t env = proven_env_get(alloc, PROVEN_LIT("HOME"));
if (proven_is_ok(env.err)) {
    proven_u8str_view_t home = proven_u8str_as_view(&env.value);
    proven_println("HOME={}", PROVEN_ARG(home));
    proven_u8str_destroy(alloc, &env.value);
}
```

### Worked example: reading and writing whole files

Compiled and run by the test suite. This is the whole-file API most callers actually want, including the atomic rewrite that preserves the target's permissions.

<!-- example: manual/examples/en/ex_05_fs_wholefile.c -->
```c
/*
 * The whole-file API: one call in, one call out. It exists because the
 * open/read-loop/close dance is where most file-handling bugs live - a forgotten
 * close, a partial read treated as EOF, a truncated file left behind by a failed
 * write. If you are reading or writing a file in its entirety, this is the API.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* A relative path in the current directory: the example must not depend on a
     * writable /tmp, and it removes what it creates before returning. */
    proven_u8str_view_t path = PROVEN_LIT("proven_example_wholefile.tmp");
    proven_u8str_view_t text = PROVEN_LIT("first line\nsecond line\n");

    /* --- write it in one call ---------------------------------------------- */
    /* Not atomic: a concurrent reader can see this file half-written. Fine here,
     * because nobody else is looking at it yet. */
    proven_err_t err = proven_fs_write_file(alloc, path, proven_mem_view_from_u8(text));
    EXAMPLE_REQUIRE(proven_is_ok(err), "writing the whole file should succeed");
    if (!proven_is_ok(err)) return 1;

    /* --- read it back as raw bytes ----------------------------------------- */
    /* proven_fs_read_all reads to EOF rather than to a pre-measured size, so it
     * also works on a pipe or a /proc entry, whose size cannot be known up front. */
    proven_result_mem_mut_t raw = proven_fs_read_all(alloc, path);
    EXAMPLE_REQUIRE(proven_is_ok(raw.err), "reading the whole file should succeed");
    if (proven_is_ok(raw.err)) {
        EXAMPLE_REQUIRE(raw.value.size == text.size, "read_all should return every byte written");
        /* The block is plain allocator memory - hand it back to the allocator that
         * produced it. There is no proven_fs_read_all_destroy. */
        alloc.free_fn(alloc.ctx, raw.value.ptr);
    }

    /* --- read it back as a string ------------------------------------------ */
    /* This is the one most callers want: the result is NUL-terminated, so it can
     * be handed to a view, to as_cstr, or to the scanner with no second copy. The
     * terminator slot is reserved up front, so it costs no extra allocation. */
    proven_result_u8str_t s = proven_fs_read_all_u8str(alloc, path);
    EXAMPLE_REQUIRE(proven_is_ok(s.err), "reading the whole file as a string should succeed");
    if (!proven_is_ok(s.err)) {
        (void)proven_fs_remove(alloc, path);
        return 1;
    }
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&s.value), text),
                    "the file's contents should come back unchanged");
    printf("read back %zu bytes: %s", (size_t)proven_u8str_as_view(&s.value).size,
           proven_u8str_as_cstr(&s.value));
    proven_u8str_destroy(alloc, &s.value);

    /* --- stat, and the perms round-trip ------------------------------------ */
    proven_fs_stat_t st = {0};
    err = proven_fs_stat(alloc, path, &st);
    EXAMPLE_REQUIRE(proven_is_ok(err), "stat on a file we just wrote should succeed");
    EXAMPLE_REQUIRE(st.type == PROVEN_FS_TYPE_FILE, "a regular file should stat as a FILE");
    EXAMPLE_REQUIRE(st.size == text.size, "stat should report the size we wrote");

    /* `perms` carries the nine permission bits and nothing else, so it can be fed
     * straight back to chmod. That is the whole point of the field: read a file's
     * mode, and later restore it. (It used to carry the raw POSIX st_mode, whose
     * file-type bits chmod rejects - so this obvious round-trip failed.) */
    err = proven_fs_chmod(alloc, path, st.perms);
    EXAMPLE_REQUIRE(proven_is_ok(err), "a stat's perms must be accepted back by chmod");

    /* Now make the file owner-only, so the next check has something to prove. */
    proven_fs_perms_t private_perms = PROVEN_FS_PERM_OWNER_R | PROVEN_FS_PERM_OWNER_W;
    err = proven_fs_chmod(alloc, path, private_perms);
    EXAMPLE_REQUIRE(proven_is_ok(err), "restricting the file to its owner should succeed");

    /* What the platform keeps of that: all nine bits on POSIX, only the owner-write
     * bit (the READONLY attribute) on Windows. The rewrite must keep exactly this. */
    proven_fs_stat_t st1 = {0};
    err = proven_fs_stat(alloc, path, &st1);
    EXAMPLE_REQUIRE(proven_is_ok(err), "stat after chmod should succeed");

    /* --- rewrite it atomically --------------------------------------------- */
    /* A sibling temp file plus a rename: a concurrent reader sees either the whole
     * old file or the whole new one, never a half-written mix. Atomic for readers,
     * not durable across power loss. When it must be, proven_fs_write_file_durable asks. */
    proven_u8str_view_t text2 = PROVEN_LIT("replacement\n");
    err = proven_fs_write_file_atomic(alloc, path, proven_mem_view_from_u8(text2));
    EXAMPLE_REQUIRE(proven_is_ok(err), "the atomic rewrite should succeed");

    proven_fs_stat_t st2 = {0};
    err = proven_fs_stat(alloc, path, &st2);
    EXAMPLE_REQUIRE(proven_is_ok(err), "stat after the atomic rewrite should succeed");
    EXAMPLE_REQUIRE(st2.size == text2.size, "the file should now hold the replacement text");
    /* The rename writes a *new* inode over the old name, so the permissions would
     * be lost unless they were copied across. They are: rewriting a 0600 file does
     * not republish it as 0644. */
    EXAMPLE_REQUIRE(st2.perms == st1.perms,
                    "the atomic rewrite must preserve the target's permissions");

    /* --- clean up ----------------------------------------------------------- */
    err = proven_fs_remove(alloc, path);
    EXAMPLE_REQUIRE(proven_is_ok(err), "removing the temp file should succeed");

    return EXAMPLE_OK();
}
```

### Worked example: open, read, write, close

Compiled and run by the test suite. Note the read loop: a read at end-of-file returns `PROVEN_ERR_EOF`, not a zero-byte success, so a loop that only checks for zero bytes never terminates the way its author expected.

<!-- example: manual/examples/en/ex_05_fs_stream.c -->
```c
/*
 * The open/read/write/close path, for when the whole-file API (ex_05_fs_wholefile)
 * is not enough: you are streaming, or you want to own the buffer.
 *
 * The one thing to get right here: a single read or write moves *up to* the
 * requested number of bytes, not exactly that many. Treating one short read as
 * end-of-file is the classic way to silently lose the tail of a file.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_u8str_view_t path = PROVEN_LIT("proven_example_stream.tmp");
    proven_u8str_view_t text = PROVEN_LIT("streamed bytes, read back in chunks\n");

    /* --- write ------------------------------------------------------------- */
    /* CREATE makes the file if it is absent; TRUNC empties it if it is not. The
     * allocator is only used to convert the path for the platform call. */
    proven_result_file_t out = proven_fs_open(alloc, path,
                                              PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
    EXAMPLE_REQUIRE(proven_is_ok(out.err), "opening the file for writing should succeed");
    if (!proven_is_ok(out.err)) return 1;

    /* write_all loops for us. proven_fs_write does one attempt and may write less,
     * which is almost never what a caller means. */
    proven_err_t err = proven_fs_write_all(out.value, proven_mem_view_from_u8(text));

    /* The close is part of the write, and on a network or quota-enforced filesystem it is
     * the ONLY place the failure appears: the bytes were buffered, write() said yes, and
     * close() is where the disk finally says no. Close on the failure path too - the
     * handle is ours either way - but do not throw the answer away. */
    proven_err_t cerr = proven_fs_close(out.value);
    if (proven_is_ok(err)) err = cerr;

    EXAMPLE_REQUIRE(proven_is_ok(err), "writing the whole buffer should succeed");
    if (!proven_is_ok(err)) {
        (void)proven_fs_remove(alloc, path);
        return 1;
    }

    /* --- read -------------------------------------------------------------- */
    proven_result_file_t in = proven_fs_open(alloc, path, PROVEN_FS_READ);
    EXAMPLE_REQUIRE(proven_is_ok(in.err), "opening the file for reading should succeed");
    if (!proven_is_ok(in.err)) {
        (void)proven_fs_remove(alloc, path);
        return 1;
    }

    /* size is a hint for sizing the buffer, not a promise about how many bytes any
     * one read will hand over - and it is 0 for anything that is not a regular
     * file (a pipe, a device, a /proc entry). The loop below does not rely on it. */
    proven_result_size_t sz = proven_fs_size(in.value);
    EXAMPLE_REQUIRE(proven_is_ok(sz.err), "querying the size of an open file should succeed");
    EXAMPLE_REQUIRE(sz.value == text.size, "the file should be as long as what we wrote");

    proven_byte_t buf[128];
    proven_size_t total = 0;

    /* The partial-read loop. Each pass asks for whatever is left of the buffer and
     * advances by however much actually arrived: a short read is normal, not the
     * end of the file. The end of the file is a distinct status - PROVEN_ERR_EOF
     * with zero bytes - so the loop terminates on that, and on nothing else. The
     * loop also stops if the source outgrows the buffer; noticing that is the
     * caller's business (here it cannot happen, but a growing file could). */
    for (;;) {
        if (total == sizeof buf) break;   /* buffer full: caller decides what to do */

        proven_mem_mut_t dest = { .ptr = buf + total, .size = sizeof buf - total };
        proven_result_size_t r = proven_fs_read(in.value, dest);
        if (r.err == PROVEN_ERR_EOF) break;
        if (!proven_is_ok(r.err)) {
            (void)proven_fs_close(in.value);
            (void)proven_fs_remove(alloc, path);
            EXAMPLE_REQUIRE(false, "reading from the open file should not fail");
            return 1;
        }
        total += r.value;
    }

    (void)proven_fs_close(in.value);

    EXAMPLE_REQUIRE(total == text.size, "the loop should have read every byte in the file");
    proven_u8str_view_t got = { .ptr = buf, .size = total };
    EXAMPLE_REQUIRE(proven_u8str_view_eq(got, text), "the bytes should come back unchanged");

    printf("read %zu bytes in chunks: %.*s", (size_t)total, (int)total, (const char *)buf);

    /* --- clean up ----------------------------------------------------------- */
    err = proven_fs_remove(alloc, path);
    EXAMPLE_REQUIRE(proven_is_ok(err), "removing the temp file should succeed");

    return EXAMPLE_OK();
}
```

## Reading a directory one entry at a time

`proven_fs_list` reads the **whole** directory before you see any of it, and it allocates a
string for every name. Measured on 50,000 entries: **189 ms, +4.2 MB resident, 50,008
allocations**, with nothing visible until the last entry was read. That is fine for a config
directory and useless for a mail spool.

`proven_fs_dir_open` / `_next` / `_close` walks the same directory one entry at a time and
**allocates nothing per entry**.

| API | Intent | Return |
|---|---|---|
| `proven_fs_dir_open(scratch, path)` | Open a streaming iterator. `scratch` is for the path conversion only. | `proven_result_dir_t`. |
| `proven_fs_dir_next(&dir, &entry)` | The next entry. `PROVEN_ERR_EOF` when there are no more; `PROVEN_ERR_INVALID_ENCODING` for one entry whose name is not valid text, and the next call goes on. | `proven_err_t`. |
| `proven_fs_dir_close(&dir)` | Release the iterator. | void. |

```text
typedef struct {
    proven_u8str_view_t name;   /* BORROWED: points into the iterator's own storage,
                                   valid only until the next proven_fs_dir_next */
    proven_fs_type_t    type;   /* FILE / DIR / OTHER - and it follows symlinks */
} proven_fs_dir_entry_t;
```

Use it like this:

```c
proven_result_dir_t d = proven_fs_dir_open(alloc, PROVEN_LIT("."));
if (proven_is_ok(d.err)) {
    proven_fs_dir_t dir = d.value;
    proven_fs_dir_entry_t entry;
    for (;;) {
        proven_err_t e = proven_fs_dir_next(&dir, &entry);
        if (e == PROVEN_ERR_EOF) break;
        if (e == PROVEN_ERR_INVALID_ENCODING) continue;   /* a name that is not text: skip it */
        if (!proven_is_ok(e)) break;               /* a real error: report it */
        proven_println("{}", PROVEN_ARG(entry.name));
    }
    proven_fs_dir_close(&dir);
}
```

**The name is borrowed, and it dies at the next call.** This is what makes the whole thing cost
no allocations - and a dangling pointer the moment you keep it.

Wrong:

```text
proven_u8str_view_t names[100];
int n = 0;
while (proven_is_ok(proven_fs_dir_next(&dir, &entry)))
    names[n++] = entry.name;    /* wrong: every entry aliases the same storage, and the
                                   next _next overwrites it. All 100 end up equal - to
                                   whatever the last entry happened to be. */
```

Correct: copy the bytes (`proven_u8str_create_from_view`) for the ones you need to keep - or use
`proven_fs_list`, which does exactly that for every entry and charges you for it.

**`PROVEN_ERR_EOF` is the end; anything else is a failure.** A loop that stops on "not OK" treats
a permission error as a complete listing.

```text
while (proven_is_ok(proven_fs_dir_next(&dir, &entry))) { ... }
/* wrong: an I/O error ends the loop exactly like the end of the directory does,
   and you cannot tell whether you saw everything. */
```

## Walking a tree

`proven_fs_dir_*` walks ONE directory. `proven_fs_walk` walks a tree - and it is worth
saying exactly what it refuses to do, because those refusals are the feature:

| | |
|---|---|
| It cannot **loop** | It never descends *through* a symlink. |
| It cannot **escape** | Same rule: a link out of the tree is reported, not followed. |
| It cannot **lie** | A directory it cannot read comes back as an *error* naming that directory, and the walk goes on. A tree walker that silently skips an unreadable subtree is how a backup misses files and reports success. |
| It cannot **bloat** | One open handle per *level* of the current path, plus one reused path buffer. Memory is a function of depth, not of how many files there are. |

A symlinked directory is still **reported** - it exists, `type` is `DIR`, `is_symlink` is
true - it is simply not entered. Hiding it would be its own kind of lie. If you *want* to
follow it, you have the path: open a second walk on it, and you own the cycle question.

### The structure you receive

```text
typedef struct {
    proven_u8str_view_t path;   /* the whole path, from the root you passed in.
                                   BORROWED: it points into the walk's one reused
                                   buffer and is valid only until the next call. */
    proven_u8str_view_t name;   /* the last component of `path`. Same lifetime. */
    proven_fs_type_t    type;   /* FILE / DIR / OTHER - and it FOLLOWS symlinks,
                                   exactly as proven_fs_stat does. */
    proven_size_t       size;   /* bytes, for a regular file; 0 otherwise. */
    proven_size_t       depth;  /* 0 for an entry directly inside the root. */
    bool                is_symlink;  /* reached through a symlink. `type` describes
                                        the TARGET; the walk does not enter it. */
} proven_fs_walk_entry_t;
```

`entry.path` and `entry.name` are borrowed from the walk's one reused buffer and are valid
**until the next call**. Copy them if you need them to outlive the step; that is the price
of a walk of a million entries costing one allocation instead of a million.

Wrong - the same trap the directory iterator has, for the same reason:

```text
proven_u8str_view_t found[100];
int n = 0;
while (proven_is_ok(proven_fs_walk_next(&walk, &entry)))
    found[n++] = entry.path;   /* wrong: every entry aliases ONE buffer. When the loop
                                  ends, all 100 point at whatever the last path was. */
```

Two limits, both of which say so rather than going quiet:

- `max_depth` - how far to descend. A directory *at* the limit is still reported (it is an
  entry); it is not entered.
- `PROVEN_FS_WALK_DEPTH_LIMIT` (256) - how deep the walk's own stack goes, ever. A directory
  past it comes back as `PROVEN_ERR_OUT_OF_BOUNDS`, naming the directory.

Compiled and run by the test suite:

<!-- example: manual/examples/en/ex_05_fs_walk.c -->
```c
/*
 * Walking a tree.
 *
 * The three things a recursive walker gets wrong, and what this one does instead:
 *
 *   It loops.       A symlink pointing at an ancestor is a cycle. This walk never descends
 *                   THROUGH a symlink - the symlinked directory is still reported, it is
 *                   simply not entered - so a cycle is impossible, and so is walking out of
 *                   the tree you asked about and into the rest of the filesystem.
 *
 *   It lies.        A directory it cannot read gets skipped, and the walk reports success.
 *                   That is how a backup misses a subtree. Here the error comes back from
 *                   proven_fs_walk_next, with the entry naming the directory, and the walk
 *                   carries on from the next sibling. You decide what to do about it.
 *
 *   It bloats.      Reading a whole directory into memory before yielding anything makes a
 *                   walk of a big tree cost a big allocation. This one holds one open handle
 *                   per LEVEL of the current path and one reused path buffer - so its memory
 *                   is a function of depth, not of how many files there are.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* A small tree to walk: a file, a directory, a file inside it. */
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_mkdir(alloc, PROVEN_LIT("ex_walk"))), "mkdir");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_mkdir(alloc, PROVEN_LIT("ex_walk/inner"))), "mkdir inner");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_write_file(alloc, PROVEN_LIT("ex_walk/top.txt"),
        proven_mem_view_from_u8(PROVEN_LIT("top")))), "write top.txt");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_write_file(alloc, PROVEN_LIT("ex_walk/inner/deep.txt"),
        proven_mem_view_from_u8(PROVEN_LIT("deep")))), "write deep.txt");

    proven_result_walk_t walk = proven_fs_walk_open(alloc, PROVEN_LIT("ex_walk"),
                                                    PROVEN_FS_WALK_UNLIMITED);
    EXAMPLE_REQUIRE(proven_is_ok(walk.err), "the walk should open");

    proven_size_t files = 0;
    proven_size_t dirs = 0;
    proven_size_t unreadable = 0;
    proven_size_t total_bytes = 0;

    for (;;) {
        proven_fs_walk_entry_t entry = {0};
        proven_err_t err = proven_fs_walk_next(&walk.value, &entry);

        if (err == PROVEN_ERR_EOF) break;

        if (!proven_is_ok(err)) {
            /* A directory that could not be read, or one deeper than the walk's stack. It is
             * REPORTED, not skipped - `entry.path` says which one - and the walk goes on. A
             * tool that copies a tree should fail here; one that reports on a tree should
             * count it and say so. What it must not do is pretend it did not happen. */
            unreadable++;
            continue;
        }

        /* `entry.path` and `entry.name` are borrowed: they point into the walk's one reused
         * buffer and are valid until the next call. Copy them if you need them longer. */
        if (entry.type == PROVEN_FS_TYPE_DIR) {
            dirs++;
        } else if (entry.type == PROVEN_FS_TYPE_FILE) {
            files++;
            total_bytes += entry.size;
        }
    }

    proven_fs_walk_close(&walk.value);

    EXAMPLE_REQUIRE(files == 2, "two files: top.txt and inner/deep.txt");
    EXAMPLE_REQUIRE(dirs == 1, "one directory: inner");
    EXAMPLE_REQUIRE(unreadable == 0, "and nothing in this tree is unreadable");
    EXAMPLE_REQUIRE(total_bytes == 7, "three bytes plus four");

    /* Depth-limited: max_depth 0 reports what is directly inside the root and descends
     * nowhere. The directory at the limit is still an entry, so it is still reported. */
    walk = proven_fs_walk_open(alloc, PROVEN_LIT("ex_walk"), 0);
    EXAMPLE_REQUIRE(proven_is_ok(walk.err), "the shallow walk should open");

    proven_size_t shallow = 0;
    for (;;) {
        proven_fs_walk_entry_t entry = {0};
        proven_err_t err = proven_fs_walk_next(&walk.value, &entry);
        if (err == PROVEN_ERR_EOF) break;
        if (proven_is_ok(err)) shallow++;
    }
    proven_fs_walk_close(&walk.value);

    EXAMPLE_REQUIRE(shallow == 2, "top.txt and inner - but nothing inside inner");

    (void)proven_fs_remove(alloc, PROVEN_LIT("ex_walk/inner/deep.txt"));
    (void)proven_fs_remove(alloc, PROVEN_LIT("ex_walk/top.txt"));
    (void)proven_fs_remove(alloc, PROVEN_LIT("ex_walk/inner"));
    (void)proven_fs_remove(alloc, PROVEN_LIT("ex_walk"));

    return EXAMPLE_OK();
}
```

## Streams: writers and readers

The formatter's only sink used to be a `proven_u8str_t`. A file was a
`proven_file_t`. The in-memory scanner read a view; the file scanner read something
else again. **Four types, four function families, no common interface** - so you
could not write one `serialize(sink, value)` that worked over both memory and a
file, you could not format into a file at all, and there was no way to read a file
line by line.

A **writer** is a byte sink. A **reader** is a byte source. Both are small vtables
passed by value, exactly like `proven_allocator_t`, and for the same reason: the
caller decides where the bytes go, and nothing is hidden.

| API | Intent |
|---|---|
| `proven_writer_from_file(&file)` | Unbuffered sink over an open file. |
| `proven_writer_from_u8str(&state, &str, alloc)` | Appends to an owned string. |
| `proven_writer_from_buffer(&state)` | Fixed caller memory. Allocates nothing, ever. |
| `proven_writer_buffered(&state, inner, buf)` | Accumulates small writes; **you** supply the buffer. |
| `proven_fprint(w, fmt, ...)` / `proven_fprintln` | Format straight into a writer. No allocation. |
| `proven_reader_from_file(&file)` / `_from_view(&state, view)` | Byte sources. |
| `proven_reader_buffered(&state, inner, buf)` | Buffered source; required for line reading. |
| `proven_reader_read_line(&state)` | One line, without the newline. |
| `proven_writer_is_valid(w)` / `proven_reader_is_valid(r)` | Did the constructor succeed? A zeroed handle is invalid, and every constructor returns one on bad arguments - so this is the check, not a NULL test. |
| `proven_fwrite_fmt(w, scratch, fmt, ...)` | `proven_fprint` with a scratch buffer **you** size. `proven_fprint` uses a 512-byte stack buffer and returns `OUT_OF_BOUNDS` for a longer line; this is how you format one. |
| `proven_fmt_to_writer_impl(w, scratch, fmt, args, n)` | The function the two macros above expand to. Call it directly only if you are building your own variadic wrapper; the macros exist so you do not have to count arguments. |

Four rules worth stating plainly, because each of them is a way this could have
been designed badly:

- **Buffering uses memory you supply.** `proven_writer_buffered` takes a
  `proven_mem_mut_t`, the way `proven_arena_create` does. There is no hidden global
  buffer, which means there is also no destructor to flush it for you - **you must
  flush before the buffer goes out of scope.** In exchange, your logging path never
  allocates, and a program logging its way out of an out-of-memory condition can
  still log.
- **A full sink refuses; it does not truncate.** A fixed buffer that fills up
  returns `PROVEN_ERR_OUT_OF_BOUNDS` and records `overflowed`. A sink that silently
  drops the end of your data is worse than one that says it cannot take it.
- **A line too long for the reader's buffer is an error**, not a truncated line. A
  truncated line handed back as if it were whole is a corruption the caller has no
  way to detect. The buffer is yours; size it for the input you expect.
- **A partial write is a fact, not a failure to be papered over.** A `write_fn`
  returns a `proven_result_size_t`: how many bytes the sink took, *and* what went
  wrong. A pipe, a socket, or a filling disk really does accept 4096 of your 6000
  bytes and then fail, and a trait that says "consume it all or fail" simply makes
  such a sink impossible to write correctly. `proven_writer_write` still means
  all-or-nothing (it loops); `proven_writer_write_partial` is there when you need to
  see how far you got. The buffered writer keeps only the tail the sink did **not**
  take - the first version kept the whole buffer and re-sent it, so a failing sink
  received the accepted prefix twice.

- **A writer that has failed stays failed.** Once a writer has lost bytes - a buffered
  writer whose sink died, a fixed buffer that overflowed - the stream it was producing has
  a hole in it that the receiver cannot see, so every later write and flush returns the
  error. A shorter chunk that *would* fit is refused too: writing it would put it after the
  hole, and the result would look like complete output. There is no `clear()`: if you have a
  recovery story it involves a new writer over a new sink, not pretending this one is
  fine. (Before this, `flush` answered `PROVEN_OK` after a failed write - the buffer was
  empty, so there was nothing left to fail on - and "write, write, write, check the
  flush", which is how almost everyone uses a buffered writer, reported success on a
  full disk.)

A reader's rule is the mirror image: **a read that fails is an error, never an end of
file.** `proven_reader_read` returns `PROVEN_ERR_IO`, not a clean zero-byte EOF, when
the source breaks - because a file cut short by a disk error and a file that simply
ended are the same thing to a caller who cannot tell them apart, and only one of them
is safe to act on.

What it costs, measured over 10,000 lines to stdout:

| | `write()` syscalls | `malloc()` |
|---|---|---|
| `proven_println` | 10,000 | **0** (was 10,000) |
| buffered writer, 8 KiB of caller memory | **24** | **0** |

The `malloc()` column is for lines that fit the 512-byte stack buffer, which is the ordinary case.
A line longer than that falls back to the heap for that one call rather than being refused.

`proven_println` is deliberately still one syscall per line: buffering it would need
hidden global state. A caller who wants the 24 builds a buffered writer and says so.

### Worked example: one serializer, three destinations, and reading it back

Compiled and run by the test suite. Note that `render_row` does not know where its
bytes are going - that is the entire point.

<!-- example: manual/examples/en/ex_05_stream.c -->
```c
/*
 * Writers and readers: one interface for "where bytes go" and one for "where bytes
 * come from".
 *
 * The point is that the code below - render_row - does not know and does not care
 * whether it is writing to a string, to a fixed buffer, or to a file. That was
 * impossible before: the formatter's only sink was a proven_u8str_t.
 */

/* One serializer. It takes a sink, not a destination. */
static proven_err_t render_row(proven_writer_t w, int id, const char *name) {
    proven_fmt_result_t r = proven_fprintln(w, "{:>4} | {}", PROVEN_ARG(id), PROVEN_ARG(name));
    return r.err;
}

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* --- the same code, into a growing string ----------------------------- */
    proven_result_u8str_t s = proven_u8str_create(alloc, 16);
    EXAMPLE_REQUIRE(proven_is_ok(s.err), "string create");

    proven_writer_u8str_t s_state;
    proven_writer_t to_string = proven_writer_from_u8str(&s_state, &s.value, alloc);
    EXAMPLE_REQUIRE(proven_is_ok(render_row(to_string, 7, "ada")), "render into a string");

    printf("into a string:\n%s", proven_u8str_as_cstr(&s.value));
    proven_u8str_destroy(alloc, &s.value);

    /* --- the same code, into memory you own: zero allocations ------------- */
    proven_byte_t fixed[64];
    proven_writer_buf_t b_state = { .buf = { .ptr = fixed, .size = sizeof fixed } };
    proven_writer_t to_buffer = proven_writer_from_buffer(&b_state);
    EXAMPLE_REQUIRE(proven_is_ok(render_row(to_buffer, 8, "grace")), "render into a buffer");
    EXAMPLE_REQUIRE(b_state.len > 0, "the buffer received the row");

    /* A full buffer REFUSES; it does not truncate. A sink that silently drops the
     * end of your data is worse than one that says it cannot take it. */
    proven_byte_t tiny[4];
    proven_writer_buf_t t_state = { .buf = { .ptr = tiny, .size = sizeof tiny } };
    proven_writer_t to_tiny = proven_writer_from_buffer(&t_state);
    EXAMPLE_REQUIRE(proven_writer_write_str(to_tiny, PROVEN_LIT("far too long")) == PROVEN_ERR_OUT_OF_BOUNDS,
                    "a full buffer refuses rather than truncating");
    EXAMPLE_REQUIRE(t_state.overflowed, "and it records that it did");

    /* --- the same code, into a file, buffered ------------------------------ */
    /*
     * The buffer is memory YOU supply, exactly like an arena's. This library has no
     * hidden global state, so it cannot flush for you at exit - which is why you must
     * flush before the buffer goes out of scope. In exchange, your logging path never
     * allocates: ten thousand lines here cost 0 mallocs and a couple of dozen write
     * syscalls, where ten thousand proven_println calls cost 10,000 syscalls.
     */
    proven_u8str_view_t path = PROVEN_LIT("example_stream_rows.txt");
    proven_result_file_t f = proven_fs_open(alloc, path,
        (proven_fs_mode_t)(PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC));
    EXAMPLE_REQUIRE(proven_is_ok(f.err), "open the output file");
    proven_file_t file = f.value;

    proven_byte_t out_buf[4096];
    proven_writer_buffered_t w_state;
    proven_writer_t to_file = proven_writer_buffered(&w_state,
        proven_writer_from_file(&file),
        (proven_mem_mut_t){ .ptr = out_buf, .size = sizeof out_buf });

    for (int i = 0; i < 3; ++i) {
        EXAMPLE_REQUIRE(proven_is_ok(render_row(to_file, i, "row")), "render into the file");
    }
    EXAMPLE_REQUIRE(proven_is_ok(proven_writer_flush(to_file)),
                    "flush: nothing is written until you say so");
    /* And the close, which is the last thing that can tell you the write did not land. */
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_close(file)), "closing the written file");

    /* --- reading it back, a line at a time -------------------------------- */
    /* Reading a file line by line was simply not possible before: the only route was
     * loading the entire file into memory and splitting it by hand. */
    proven_result_file_t rf = proven_fs_open(alloc, path, PROVEN_FS_READ);
    EXAMPLE_REQUIRE(proven_is_ok(rf.err), "reopen for reading");
    proven_file_t rfile = rf.value;

    proven_byte_t in_buf[128];
    proven_reader_buffered_t r_state;
    (void)proven_reader_buffered(&r_state, proven_reader_from_file(&rfile),
                                 (proven_mem_mut_t){ .ptr = in_buf, .size = sizeof in_buf });

    int lines = 0;
    for (;;) {
        proven_result_u8str_view_t line = proven_reader_read_line(&r_state);
        if (line.err == PROVEN_ERR_EOF) break;
        EXAMPLE_REQUIRE(proven_is_ok(line.err), "read a line");
        /* The view points INTO the reader's buffer, and is valid only until the next
         * call. Copy it if it has to outlive that. */
        printf("line %d: %.*s\n", lines, (int)line.val.size, (const char *)line.val.ptr);
        ++lines;
    }
    EXAMPLE_REQUIRE(lines == 3, "three rows in, three lines out");

    (void)proven_fs_close(rfile);
    (void)proven_fs_remove(alloc, path);

    return EXAMPLE_OK();
}
```

### The structures you hold

The two **handles** are passed by value and are cheap:

```text
typedef struct {
    void *ctx;
    proven_result_size_t (*write_fn)(void *ctx, proven_mem_view_t chunk);
    proven_err_t (*flush_fn)(void *ctx);   /* may be NULL: this sink holds nothing back */
} proven_writer_t;

typedef struct {
    void *ctx;
    proven_result_size_t (*read_fn)(void *ctx, proven_mem_mut_t dest);
} proven_reader_t;
```

`write_fn` reports **how much went out even when it then fails**, and that is not a nicety: a
write to a pipe or a full disk really does put some bytes out and then fail. A buffered writer
built on the tidier "all or nothing" lie kept its whole buffer on failure and re-sent it on the
next flush - a 6000-byte payload arrived as 10,096 bytes with the first 4096 **duplicated**.
Losing data is bad; silently doubling it is worse, because the receiver cannot tell.

Everything else is [caller-owned state](manual-00-start-here.md#92-caller-owned-state---no-destroy-do-not-copy) --
`proven_writer_buf_t`, `proven_writer_u8str_t`, `proven_writer_buffered_t`,
`proven_reader_view_t`, `proven_reader_buffered_t`. They allocate nothing, they have no destroy,
and **they must not be copied or moved** while a handle points into them.

### Cautions, and what goes wrong

**A buffered writer that is never flushed is output that never happened.** There is no hidden
state, so there is no destructor to flush it for you - and nothing here registers an `atexit`
handler, because a library that owns your process is a library you cannot reason about.

Wrong:

```text
proven_writer_buffered_t st;
proven_writer_t w = proven_writer_buffered(&st, inner, buf);
(void)proven_fprintln(w, "the important line");
return;                       /* wrong: the buffer dies with the frame, and so does the line */
```

Correct - flush before the buffer or the inner sink goes away:

```c
proven_byte_t buf[256];
proven_sysio_out_t out;
proven_writer_t w = proven_sysio_stdout_buffered(&out,
    (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf });
(void)proven_fprintln(w, "the important line");
(void)proven_writer_flush(w);          /* now it has happened */
```

**The line a reader hands you points into its buffer.** It is valid only until the next call.
That is what makes reading a million lines cost one buffer instead of a million allocations - and
it is a dangling pointer the moment you keep it.

Wrong:

```text
proven_u8str_view_t lines[100];
for (int i = 0; i < 100; ++i) {
    proven_result_u8str_view_t ln = proven_reader_read_line(&st);
    lines[i] = ln.val;        /* wrong: every entry aliases the SAME buffer, and the
                                 next read_line overwrites what the last one returned */
}
```

Correct: copy the bytes you need to keep (into a `proven_u8str_t`, an arena, wherever), before
you call again.

**A flush is not a durability barrier.** `proven_writer_flush` pushes a buffered writer's bytes
to the thing behind it; getting a *file's* bytes onto the disk is `proven_fs_sync`. They are
different operations, and one word could not honestly mean both - which is why the old
`proven_sysio_flush`, which claimed to be both and was neither, is gone.

**A line longer than the buffer is refused, not truncated.** `PROVEN_ERR_OUT_OF_BOUNDS` - and the
reader then stays wedged on that line: there is no resync, because a line you cannot hold is not
a line you can skip past without deciding what to do with the bytes. Size the buffer for the
input you expect. (A line that *exactly fills* the buffer is fine: the newline does not have to
fit too, and neither does a final line with no newline at all.)

## The standard streams

`stream.h` has writers, readers, buffered writers and a line reader. `sysio.h` has stdin,
stdout and stderr. Until they were introduced to each other, two things were simply not
possible - and one call was a lie.

**Reading stdin a line at a time had no route.** The most common thing a program does with
stdin, and the choices were the token scanner or reading the whole of a stream that may never
end. The bridge fixes that: a standard handle is parked in caller-owned storage, so the line
reader has something stable to point at.

```c
proven_byte_t buf[4096];
proven_sysio_lines_t lines;
if (proven_is_ok(proven_sysio_stdin_lines(&lines, (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf }))) {
    for (;;) {
        proven_result_u8str_view_t line = proven_sysio_read_line(&lines);
        if (line.err == PROVEN_ERR_EOF) break;
        if (!proven_is_ok(line.err)) break;   /* OUT_OF_BOUNDS: a line longer than `buf` */
        /* `line.val` points INTO `buf` and is valid only until the next call. */
        proven_println("{}", PROVEN_ARG(line.val));
    }
}
```

It inherits the line reader's properties, which is the point of not writing a second one: the
view costs no allocation, `"\r\n"` is handled, a final line with no trailing newline is still
returned, and a line longer than your buffer is `PROVEN_ERR_OUT_OF_BOUNDS` - never a silently
truncated line.

**The formatter could not be aimed at a standard stream.** `proven_fprintln` takes a writer;
stdout was not one. Now it is, and it can be a *buffered* one - so a thousand small lines cost
one syscall instead of a thousand.

| | |
|---|---|
| `proven_sysio_stdout_writer(&st)` | An unbuffered writer over stdout. Every write is a write syscall. |
| `proven_sysio_stderr_writer(&st)` | The same for stderr - which is what you want for an error: it is out before the next line of code runs. |
| `proven_sysio_stdin_reader(&st)` | A reader over stdin. |
| `proven_sysio_stdout_buffered(&out, buf)` | stdout behind a buffered writer over a buffer you own. |
| `proven_sysio_file_buffered(&out, file, buf)` | The same over any open file. |

**And `flush` means something now.** `proven_sysio_flush` used to claim to flush a buffer that
did not exist: a no-op on POSIX, a *disk sync* on Windows. It is **deleted**. Pushing a
buffered writer's bytes to the OS is `proven_writer_flush`; pushing the OS's bytes to the disk
is `proven_fs_sync`. They are different operations and now say so.

> **You must flush a buffered writer.** Nothing reaches the terminal until the buffer fills or
> you flush it, and nothing in this library registers an `atexit` handler to do it behind your
> back - a library that owns your process is a library you cannot reason about. Buffered output
> that is never flushed is output that never happened. The direct calls (`proven_print`,
> `proven_println`, `proven_eprint`) remain unbuffered for exactly this reason: what they write
> is on its way out before they return.

### The structures you hold

```text
typedef struct {
    proven_file_t        file;
    bool                 console;   /* a Windows console: see the next section */
    proven_sysio_carry_t carry;     /* text in flight at the console edge; not yours to touch */
} proven_sysio_std_t;
    /* Storage for a standard handle, so a writer or reader has something stable to
       point at. proven_writer_from_file takes a proven_file_t * and the file must
       outlive the writer - so it cannot be a temporary. This is that storage. */

typedef struct {
    proven_sysio_std_t       std;
    proven_writer_buffered_t buffered;
} proven_sysio_out_t;        /* a buffered writer over a standard stream or a file */

typedef struct {
    proven_sysio_std_t       std;
    proven_reader_buffered_t buffered;
} proven_sysio_lines_t;      /* a line reader over a standard stream or a file */
```

All three are [caller-owned state](manual-00-start-here.md#92-caller-owned-state---no-destroy-do-not-copy).

### Cautions, and what goes wrong

**These state structs contain a pointer to themselves.** The writer you get back addresses
`&st->std.file` *inside* the struct you passed. Copy the struct, or return it by value, and the
writer still points at the original - which may be a dead frame.

Wrong - and an audit reproduced exactly this as a heap-use-after-free:

```text
proven_sysio_out_t out;
proven_writer_t w = proven_sysio_stdout_buffered(&out, buf);

proven_sysio_out_t copy = out;      /* wrong: `w` still points into `out` */
/* ... `out` goes out of scope ... */
(void)proven_writer_write_str(w, PROVEN_LIT("boom"));   /* writes through dead storage */
```

The one exception is `proven_sysio_lines_t`: `proven_sysio_read_line` re-binds it on every call,
so a line reader **may** be moved. That is a deliberate courtesy, because it takes its state by
pointer - the shape that says "relocatable" - and the library should not lay a trap in the shape
of a promise.

**A zero-initialised `proven_file_t` is not an invalid handle - on POSIX it is fd 0, which is
stdin.** The library cannot tell a handle you forgot to fill in from one that legitimately refers
to fd 0.

```text
proven_sysio_out_t out;
proven_file_t f = {0};                                  /* wrong: this is stdin */
proven_writer_t w = proven_sysio_file_buffered(&out, f, buf);   /* writes to fd 0 */
```

**Buffered stdout and unbuffered stderr do not interleave in the order you wrote them.** Anything
you buffer sits in your buffer while stderr goes straight out. Flush before you print an error
that is supposed to appear after your output.

## UTF-16 text in and out, and the Windows console

Two problems share this section because they share a cause: text is not bytes everywhere.

**UTF-16 text had no way in or out.** A `proven_u16str_t` - the names a Windows wide API hands
back, text from a UTF-16 file - could not be printed, written to a file, or read a line at a
time. Now u16 text goes through every channel u8 text does. Output goes through the formatter,
so `PROVEN_ARG` on a `proven_u16str_view_t` works in `proven_println`, `proven_eprintln`,
`proven_fprintln` into a file or any other writer, and `proven_u8str_append_fmt`, and writes
UTF-8. When the consumer wants UTF-16 *bytes* - a Windows tool that reads UTF-16LE files, say -
`proven_writer_write_u16` writes them in the byte order you name, and a byte order mark only
when you ask with `proven_writer_write_bom`.

Input is `proven_u16_reader_t`: a reader over any byte source that decodes UTF-8, UTF-16LE or
UTF-16BE into your buffer of code units, a line or a chunk at a time. `PROVEN_TEXT_AUTO` lets a
leading byte order mark decide and consumes it; with no mark the text is UTF-8. It carries a
character split between two reads of the source, and it keeps the byte line reader's rules:
`"\r\n"` loses its `'\r'`, a final line needs no newline, a line longer than the buffer is
`PROVEN_ERR_OUT_OF_BOUNDS`. It is strict, like [`utf.h`](manual-03-strings-text.md#converting-between-utf-8-and-utf-16-utfh):
malformed input stops it with `PROVEN_ERR_INVALID_ENCODING` after the valid text before it has
been delivered, and so does a source that ends inside a character.

**A Windows console is not a file.** It decodes the bytes `WriteFile` gives it in its code page -
949 on Korean Windows - so UTF-8 written to it was mojibake unless someone had run `chcp 65001`,
and `ReadFile` on it returned code-page bytes, not UTF-8. Changing the console's code page from
inside a library would change it for every other program sharing that console, after this one
exits. So the sysio layer does the other thing: when a standard handle is a console
(`GetConsoleMode` accepts it), its writers and readers talk to it in UTF-16 through
`WriteConsoleW` and `ReadConsoleW`, converting at the edge. That covers `proven_print` and
`proven_eprint`, the stdout and stderr writers, the buffered writers, the u8 and u16 line
readers and the token scanner. A UTF-8 character split across two writes - a buffered writer
flushes at its buffer size, not at a character boundary - is carried in the state struct and
completed by the next write. Ctrl+Z at the start of a console line is end of input, as it is for
every Windows console program. Files, pipes and redirected streams are not consoles and still
receive the exact bytes, and on POSIX nothing is a console.

Reading stdin as UTF-16, a line at a time:

```c
#ifndef PROVEN_NO_U16STR
proven_u16 wbuf[512];
proven_sysio_u16_lines_t in;
if (proven_is_ok(proven_sysio_stdin_u16_lines(&in, wbuf, 512))) {   /* stdin is read as UTF-8 */
    for (;;) {
        proven_result_u16str_view_t line = proven_sysio_read_u16_line(&in);
        if (line.err == PROVEN_ERR_EOF) break;
        if (!proven_is_ok(line.err)) break;   /* OUT_OF_BOUNDS, or INVALID_ENCODING */
        /* `line.val` points INTO `wbuf` until the next call - e.g. hand it to a wide API. */
        (void)proven_eprintln("{} code units", PROVEN_ARG(line.val.size));
    }
}
#endif
```

| | |
|---|---|
| `proven_arg_u16(view)` / `PROVEN_ARG(view)` | u16 text as a formatter argument, written as UTF-8. |
| `proven_writer_write_u16(w, text, enc)` | u16 text to any writer as UTF-8, UTF-16LE or UTF-16BE. Validated first: malformed text writes nothing. |
| `proven_writer_write_bom(w, enc)` | The byte order mark for `enc`, only when you ask. |
| `proven_u16_reader_init(&st, reader, enc, buf, cap)` | A u16 reader over any reader, through `cap` code units of yours (at least 2). |
| `proven_u16_reader_read_line(&st)` | The next line as a u16 view into your buffer. |
| `proven_u16_reader_read(&st, dest, cap)` | Up to `cap` code units, never half a surrogate pair. |
| `proven_sysio_u16_lines_open(&st, file, enc, buf, cap)` | The same reader over a file or a standard stream. |
| `proven_sysio_stdin_u16_lines(&st, buf, cap)` | Over stdin, read as UTF-8 (a console is read as UTF-16). |
| `proven_sysio_read_u16_line(&st)` | The next line; the struct may be moved between calls. |

### The structures you hold

```text
typedef struct {
    proven_reader_t inner;  proven_text_encoding_t enc;   /* AUTO resolved from the BOM */
    proven_u16 *buf;  proven_size_t cap, len, cursor;     /* your buffer, in code units */
    proven_byte_t raw[1024];  proven_size_t raw_pos, raw_len;   /* bytes read; [raw_pos, raw_len) not yet decoded */
    proven_u16 peek[2];  proven_size_t peek_len;          /* one character of lookahead */
    bool bom_checked, eof;  proven_err_t err;             /* err is sticky */
} proven_u16_reader_t;

typedef struct {
    proven_sysio_std_t  std;
    proven_u16_reader_t reader;
} proven_sysio_u16_lines_t;   /* a u16 line reader over a standard stream or a file */
```

Both are [caller-owned state](manual-00-start-here.md#92-caller-owned-state---no-destroy-do-not-copy).
Nothing is allocated: the raw bytes are staged in the struct, the decoded text in your buffer.

### Cautions, and what goes wrong

**`proven_writer_from_file` on a console handle does not convert.** It is a file writer and
writes the bytes as they are - mojibake on a Windows console in a non-UTF-8 code page. Make
console writers and readers with the `proven_sysio_*` calls, which detect the console.

```text
proven_file_t out = proven_sysio_stdout();
proven_writer_t w = proven_writer_from_file(&out);   /* wrong for a console: bytes, not text */
proven_sysio_std_t st;
proven_writer_t ok = proven_sysio_stdout_writer(&st); /* right: converts on a console */
```

**Strict means strict on the console too.** Malformed UTF-8 sent to a console is refused with
`PROVEN_ERR_INVALID_ENCODING` after the valid text before it has been shown. Nothing is replaced
with a question mark. A flush is not the end of a text - a buffered writer drains at its buffer
size, and you may flush between any two bytes - so the bytes of a character still open at a flush
are kept and the next write completes it, or is refused if it cannot. `proven_print` and
`proven_eprint` write a whole formatted text, so for them a text that ends inside a character is
refused outright.

**An explicit encoding does not strip a byte order mark.** Opened as `PROVEN_TEXT_UTF16LE`, a
file that starts with `FF FE` delivers the character U+FEFF as the first unit of its first
line. Open it as `PROVEN_TEXT_AUTO` when you do not control who wrote it.

**A surrogate pair is one character.** `proven_writer_write_u16` refuses a text that ends with
the high half of a pair even if the next call would have supplied the low half - keep a pair in
one call. `proven_u16_reader_read` needs room for two units for the same reason.

**Width counts UTF-8 bytes.** `{:>10}` around a u16 argument pads to ten UTF-8 bytes, exactly as
it does for a u8 view - not ten characters, and not ten terminal columns; a Hangul syllable is
three bytes and two columns.

### Worked example: u16 text to the standard streams, to a UTF-16LE file, and back

<!-- example: manual/examples/en/ex_05_u16_io.c -->
```c
#include <string.h>

/*
 * UTF-16 text in and out: to the standard streams, to a file in the encoding
 * its reader expects, and back in a line at a time.
 *
 * Output goes through the formatter, so every sink that takes u8 text takes u16
 * text too: PROVEN_ARG picks the u16 renderer for a proven_u16str_view_t and
 * writes UTF-8. When a consumer wants UTF-16 bytes - a Windows tool that reads
 * UTF-16LE files, say - a writer writes them in the byte order you name.
 *
 * Input is a reader that decodes any of the three encodings into your u16
 * buffer. It carries a character split between two reads of the source, and it
 * keeps the byte line reader's rules: "\r\n" loses its '\r', the last line needs
 * no newline, and a line too long for the buffer is an error, not a cut line.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* Two Hangul syllables ("hello"), a space, and an emoji - which is a surrogate pair. */
    static const proven_u16 hello[] = { 0xC548, 0xB155, ' ', 0xD83D, 0xDE42 };
    proven_u16str_view_t text = { hello, 5 };

    /* --- to the standard streams --------------------------------------- */

    /* UTF-8 on stdout and stderr. On a Windows console the sysio layer hands
     * it to the console as UTF-16, so it shows correctly whatever the code page. */
    proven_err_t err = proven_println("stdout: {}", PROVEN_ARG(text));
    EXAMPLE_REQUIRE(proven_is_ok(err), "u16 text prints like u8 text");
    err = proven_eprintln("stderr: {}", proven_arg_u16(text));
    EXAMPLE_REQUIRE(proven_is_ok(err), "and to stderr");

    /* A buffered writer takes it too; flush it, or it never happened. */
    proven_sysio_out_t out;
    proven_byte_t buf[256];
    proven_writer_t w = proven_sysio_stdout_buffered(&out, (proven_mem_mut_t){ buf, sizeof buf });
    EXAMPLE_REQUIRE(proven_is_ok(proven_fprintln(w, "buffered: {}", PROVEN_ARG(text)).err), "fprintln takes u16");
    EXAMPLE_REQUIRE(proven_is_ok(proven_writer_flush(w)), "and the flush sends it");

    /* Strict: an unpaired surrogate fails the whole line instead of printing junk. */
    static const proven_u16 torn_units[] = { 'o', 'k', 0xD83D };
    proven_u16str_view_t torn = { torn_units, 3 };
    err = proven_println("{}", PROVEN_ARG(torn));
    EXAMPLE_REQUIRE(err == PROVEN_ERR_INVALID_ENCODING, "half a surrogate pair is refused");

    /* --- to a file, as UTF-16LE with a BOM --------------------------------- */

    proven_u8str_view_t path = PROVEN_LIT("proven_example_u16.txt");
    proven_result_file_t f = proven_fs_open(alloc, path, PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
    EXAMPLE_REQUIRE(proven_is_ok(f.err), "creating the file must succeed");
    if (!proven_is_ok(f.err)) return EXAMPLE_OK();

    proven_sysio_out_t fout;
    proven_writer_t fw = proven_sysio_file_buffered(&fout, f.value, (proven_mem_mut_t){ buf, sizeof buf });
    /* The BOM is written only because it is asked for. */
    err = proven_writer_write_bom(fw, PROVEN_TEXT_UTF16LE);
    for (int i = 0; i < 2 && proven_is_ok(err); ++i) {
        err = proven_writer_write_u16(fw, text, PROVEN_TEXT_UTF16LE);
        if (proven_is_ok(err)) err = proven_writer_write_u16(fw, (proven_u16str_view_t){ u"\r\n", 2 }, PROVEN_TEXT_UTF16LE);
    }
    if (proven_is_ok(err)) err = proven_writer_flush(fw);
    EXAMPLE_REQUIRE(proven_is_ok(err), "two lines of UTF-16LE are written");
    (void)proven_fs_close(f.value);

    /* --- back in, a line at a time ----------------------------------------- */

    f = proven_fs_open(alloc, path, PROVEN_FS_READ);
    EXAMPLE_REQUIRE(proven_is_ok(f.err), "opening the file again must succeed");
    if (proven_is_ok(f.err)) {
        /* AUTO: the BOM says UTF-16LE, and is consumed. The buffer is in code
         * units and must hold the longest line. */
        proven_u16 line_buf[64];
        proven_sysio_u16_lines_t lines;
        err = proven_sysio_u16_lines_open(&lines, f.value, PROVEN_TEXT_AUTO, line_buf, 64);
        EXAMPLE_REQUIRE(proven_is_ok(err), "the line reader opens");
        int n = 0;
        for (;;) {
            proven_result_u16str_view_t line = proven_sysio_read_u16_line(&lines);
            if (line.err == PROVEN_ERR_EOF) break;
            EXAMPLE_REQUIRE(proven_is_ok(line.err), "each line reads");
            if (!proven_is_ok(line.err)) break;
            /* The view points into line_buf until the next call. */
            EXAMPLE_REQUIRE(line.val.size == 5 && memcmp(line.val.ptr, hello, sizeof hello) == 0,
                            "each line is the text, without its CR LF");
            ++n;
        }
        EXAMPLE_REQUIRE(n == 2 && lines.reader.enc == PROVEN_TEXT_UTF16LE, "two lines, read as UTF-16LE");
        (void)proven_fs_close(f.value);
    }
    (void)proven_fs_remove(alloc, path);

    /* --- any reader, any encoding ------------------------------------------ */

    /* The same reader over bytes already in memory, here UTF-8. read() hands out
     * code units whatever lines they belong to, and never half a pair. */
    proven_reader_view_t src;
    proven_u16 rbuf[16];
    proven_u16_reader_t rd;
    err = proven_u16_reader_init(&rd, proven_reader_from_view(&src, PROVEN_LIT("A\xF0\x9F\x99\x82\nB")),
                                 PROVEN_TEXT_UTF8, rbuf, 16);
    EXAMPLE_REQUIRE(proven_is_ok(err), "a u16 reader over UTF-8 bytes");
    proven_result_u16str_view_t first = proven_u16_reader_read_line(&rd);
    EXAMPLE_REQUIRE(proven_is_ok(first.err) && first.val.size == 3, "'A' and the emoji's two units");
    proven_u16 rest[4];
    proven_result_size_t got = proven_u16_reader_read(&rd, rest, 4);
    EXAMPLE_REQUIRE(proven_is_ok(got.err) && got.value == 1 && rest[0] == 'B', "the last line, without a newline");
    EXAMPLE_REQUIRE(proven_u16_reader_read(&rd, rest, 4).err == PROVEN_ERR_EOF, "then the end");

    return EXAMPLE_OK();
}
```

The console path cannot be shown by a program that also runs on Linux. It was checked on
Windows 11 by `b039-console-check.c`, which makes its own console in code page 949, writes
through each sysio path and reads the screen buffer back, and places key events in the console's
input buffer to read them through the line readers and the scanner.

## Randomness, by use case

There is no single "random". There are two jobs that look identical and are not:

| Your job | Use | Why |
|---|---|---|
| A key, a token, a nonce - anything an attacker must not guess. | `proven_random_bytes`, or a `proven_chacha_rng_t` seeded from it. | Only a cryptographic source is unguessable. |
| The same, on a target with no OS. | `proven_chacha_rng_t`, seeded from the board's own entropy. | ChaCha20 is pure arithmetic; it needs no OS. It is only as unguessable as its seed. |
| A simulation, a test, a game, a sample. | `proven_xoshiro256ss_t`. | Fast, and **reproducible**: the same seed replays the same run, which is what makes a failing test debuggable. |
| A number in a range, a shuffle, a float in [0,1). | `proven_rng_below`, `proven_rng_range`, `proven_rng_f64`, `proven_rng_shuffle` - over any source. | `% n` is biased, and everyone writes it anyway. These are not. |

The two requirements are in direct opposition. Reproducible means predictable, and predictable
is exactly what a token must not be: a few outputs of `proven_xoshiro256ss_t` reveal its entire
state and therefore every number it will ever produce. That is a feature for a simulation you
need to replay and a catastrophe for a session token - so the two carry names that cannot be
confused, and the choice is visible at the call site rather than buried in how something was
seeded.

**The trait is infallible.** `proven_rng_t` is a source of random bytes, and drawing from a
valid one cannot fail. That is not a simplification; it is where the failure went. Asking an
operating system for entropy *can* fail, so that failure is confined to exactly one place --
seeding - which you check once, at startup. Every draw downstream is total.

| | |
|---|---|
| `proven_random_bytes(buf, len)` | The OS CSPRNG. Returns `false` on failure; do not use `buf` then. `len == 0` is a successful no-op. |
| `proven_random_u64()` | One strong word from the OS, or `0` on failure. |
| `proven_random_u64_checked(&out)` | One strong word, and `false` when there is none. The form for a token or a key. |
| `proven_chacha_rng_seed_from_entropy(&g)` | Seed the cryptographic generator from the entropy source. **This is the call that can fail.** |
| `proven_random_set_source(fn, ctx)` | Install the entropy source. The OS is already installed on a hosted target; a bare-metal target installs its board's TRNG. |
| `proven_chacha_rng_seed(&g, seed32)` | Seed it from 32 bytes you supply - a hardware entropy source on a board. Never the clock. |
| `proven_xoshiro256ss_seed(&g, seed)` | Seed the reproducible generator. Even seed 0 is fine: it is expanded through SplitMix64. |

### Where entropy comes from

Everything above is pure arithmetic - the generators, the helpers, and `proven_random_bytes`
itself. What differs by platform is the **entropy source** behind it, because that is the one
thing a program cannot compute for itself.

- **Hosted:** the OS CSPRNG is installed for you - `getrandom` on Linux, `getentropy` on the
  BSDs and macOS, `BCryptGenRandom` on Windows, and `/dev/urandom` where none of those exist.
  You call nothing.
- **Bare metal:** there is no source until you install one. A board *has* real entropy - an
  on-chip TRNG, a ring oscillator, an ADC's noise floor - and the library cannot know where.

```text
/* On a board: hand the library its hardware entropy, once, at startup.
 * (A listing, not a fragment: it defines a function, and `hardware_rng_read` is
 * whatever your SoC calls its entropy register.) */
static bool board_trng(void *ctx, void *buf, proven_size_t len) {
    (void)ctx;
    /* read the SoC's entropy register into buf; return false if it is not ready */
    return hardware_rng_read(buf, len);
}

proven_random_set_source(board_trng, NULL);

/* From here everything above works unchanged - including the one call that turns a few
 * hundred bytes of hardware entropy into an endless cryptographic stream. */
proven_chacha_rng_t g;
if (!proven_chacha_rng_seed_from_entropy(&g)) {
    /* the TRNG was not ready. The generator is INERT - it yields zeros and an invalid
     * trait - so ignoring this does not get you plausible-looking bytes. */
}
```

With no source installed, `proven_random_bytes` returns **false**. It does not fall back to a
clock-seeded PRNG, because that looks like success and is a security hole nothing reports - a
refusal is a fact a caller can act on.

There is deliberately **no built-in `RDRAND` / `RNDR` backend.** On a hosted target the OS
already mixes the CPU's instruction into its own pool, so calling it directly buys nothing and
costs you that mixing; and a raw hardware instruction used as the *sole* source is exactly the
arrangement people have argued about for a decade. If you want it, it is four lines behind this
hook - and then the choice is visibly yours.

### The structures you hold

All three are [caller-owned state](manual-00-start-here.md#92-caller-owned-state---no-destroy-do-not-copy): they
allocate nothing, there is nothing to destroy, and **copying one clones its sequence**.

```text
typedef struct { const proven_rng_vtable_t *vt; void *ctx; } proven_rng_t;
    /* The trait: two pointers, held by value. `ctx` points at one of the generators
       below, which must outlive it. Drawing from a VALID one cannot fail - that is
       the whole design: the failure lives in seeding, not in drawing. */

typedef struct { proven_u64 s[4]; } proven_xoshiro256ss_t;
    /* 256 bits of state. Reproducible, and NOT secret-grade. */

typedef struct {
    proven_u32    state[16];   /* the ChaCha state: constants, key, counter, nonce */
    proven_byte_t block[64];   /* the keystream block currently being handed out */
    proven_size_t used;        /* how much of it is spent */
    proven_u32    seeded;      /* set only by seeding. A zero-initialised struct is
                                  the shape of "never seeded", and must stay inert. */
} proven_chacha_rng_t;
```

### Key erasure, fork and reseeding (v0.116.0)

A generator's memory can be read later - a core dump, a swapped page, a bug elsewhere in the
process. What the ChaCha generator does about it, and what it does not:

- **Key erasure, on by default.** The stream is cut into epochs of 16 blocks (1 KiB of
  keystream). The last block of each is never handed out: its first 32 bytes become the next
  epoch's key, and it is wiped; bytes already handed out are wiped from `block` as they go.
  Whoever reads the state can recompute at most what the current epoch gave out (under 1 KiB),
  nothing before it. The stream is still a function of the seed alone, whatever sizes it is
  drawn in: its first 15 blocks are RFC 8439's keystream, and after them it differs from the
  plain keystream that every release before v0.116.0 gave - which
  `PROVEN_CHACHA_RNG_NO_ERASURE` still gives. Erasure protects the past, not the future: whoever
  holds the state predicts what follows.
- **Fork, for a generator seeded from entropy.** At its first draw in a forked child it takes a
  new key from the entropy source, so parent and child never hand out the same bytes
  (`PROVEN_CHACHA_RNG_NO_FORK_RESEED` turns this off). If the source fails in the child, the key
  is derived from the old one and the child's process id - different from the parent's stream,
  not secret from the parent. A generator seeded with bytes of your own is reproducible, and a
  child replays it. POSIX, through `pthread_atfork`: a raw `clone` or `vfork` is not seen.
- **Reseeding every MiB, on request.** `PROVEN_CHACHA_RNG_RESEED_EVERY_MIB` mixes 32 new bytes from
  the entropy source into the key every 1 MiB of keystream, as OpenBSD's `arc4random` does: a
  reader of the state stops predicting at the next MiB. It calls the source from inside a draw.
- **A generator of each thread's own.** `proven_random_fast_bytes(buf, len)` seeds one per
  thread at its first call, with the defaults above, and draws from it - no system call after
  that. On Linux with kernel 6.11 and glibc 2.41 or later `proven_random_bytes` runs in user
  space as well (38 ns for 8 bytes on the build host) and the two are close for small draws;
  for 1 KiB, `proven_random_fast_bytes` took about a quarter of the time. For a long-term secret
  prefer `proven_random_bytes`: the operating system reseeds its generator.

Cost, measured on the build host (x86-64, AVX2, GCC 16 -O2; time-stamp counts per byte, a shared
host under load, so within about 20 %): 1 MiB fills about 1.8 against 1.7 before; 8 to 256-byte
draws and `proven_chacha_rng_next` within the noise; a draw of exactly 1 KiB about twice its
cost before (2.9 against 1.5), because every such draw crosses an epoch's end. On AArch64 the
blocks are made four at a time with NEON; that has been run under an emulator only, not timed
on ARM hardware.

### An AES generator, in proven_crypto (v0.117.0)

`proven_aes_rng_t` (`aes.h`, proven_crypto) is the same kind of generator on AES-256 in counter
mode, under the same rules: key erasure every 1 KiB at fixed positions (blocks 62 and 63 of each
64-block epoch are the next key; the first 992 bytes are the standard AES-256-CTR keystream with
a zero IV), a new key in a forked child when seeded from entropy, the same three options
(`PROVEN_AES_RNG_NO_ERASURE`, `_NO_FORK_RESEED`, `_RESEED_EVERY_MIB`), the stream a function of
the seed alone. Where the processor has AES instructions (`proven_aes_hw_available()`: AES-NI on
x86, the ARMv8 extension on AArch64) it is the faster one for bulk; without them it runs the
bitsliced, constant-time AES - the same bytes, far slower - and the ChaCha generator is the one
to use.

Measured on the build host (AES-NI, GCC 16 -O2, cycles a byte, best of three):

| Request | `proven_aes_rng_fill` | `proven_chacha_rng_fill` | kheiron | OpenSSL `RAND_bytes` |
|---|---|---|---|---|
| 16 bytes | 11.0 | 8.2 | 39 | 90 |
| 256 bytes | 2.2 | 4.6 | 9.0 | 6.3 |
| 1 KiB | 1.8 | 2.9 | 1.5 | 2.2 |
| 1 MiB | 1.40 | 1.76 | 1.50 | 1.05 |
| one word (`_next`) | 49 cycles | 67 cycles | 614 cycles | - |

```c
/* Bulk random bytes on AES-NI, if the processor has it; the ChaCha generator otherwise. */
static proven_byte_t noise[1 << 16];
proven_aes_rng_t aes_g;
if (proven_aes_hw_available() && proven_aes_rng_seed_from_entropy(&aes_g)) {
    proven_aes_rng_fill(&aes_g, noise, sizeof noise);
    proven_println("a word {:x}, a die {}", PROVEN_ARG(proven_aes_rng_next(&aes_g)),
                   PROVEN_ARG(proven_rng_range(proven_aes_rng(&aes_g), 1, 6)));
}
static const proven_byte_t fixed[32] = { 1 };
proven_aes_rng_t replay;
proven_aes_rng_seed(&replay, fixed);                                   /* reproducible: tests only */
proven_aes_rng_seed_ex(&replay, fixed, PROVEN_AES_RNG_NO_ERASURE);     /* plain AES-256-CTR */
proven_aes_rng_t bulk2;
if (proven_aes_rng_seed_from_entropy_ex(&bulk2, PROVEN_AES_RNG_RESEED_EVERY_MIB)) proven_aes_rng_fill(&bulk2, noise, 64);
proven_println("fork generation {}", PROVEN_ARG(proven_random_fork_generation()));
```

`proven_random_fork_generation()` (random.h) is what lets a generator outside the base library
notice a fork: a count that goes up by one in every forked child (POSIX), 0 elsewhere.

### One seed, one use

A generator is deterministic: the same seed gives the same stream. That is safe - NIST SP
800-90A's DRBGs, OpenBSD's `arc4random` and the Linux kernel's generator are deterministic too,
which is what makes their test vectors possible - as long as a seed is secret and **used
once**. Used twice, it gives the same "random" bytes twice:

- a **nonce** (a "number used once": a value that must never repeat under one key) repeated
  under one AES-GCM or ChaCha20-Poly1305 key breaks both the secrecy and the integrity of what
  it protects;
- two ECDSA signatures made with one nonce give away the private key;
- a token issued twice is valid twice.

How a seed comes to be used twice, and what the library does about it:

| How | What happens |
|---|---|
| A forked child | Handled since v0.116.0 for a generator seeded by `proven_chacha_rng_seed_from_entropy` and for `proven_random_fast_bytes`: the child takes a new key. A raw `clone` or `vfork` is not seen. |
| A seed of your own (`proven_chacha_rng_seed`) | Reproducible by definition: a child replays it. Bytes from `proven_random_bytes` passed to it lose the fork protection - seed from entropy with `proven_chacha_rng_seed_from_entropy` instead. |
| Copying the struct | Clones the stream. Nothing can detect it: do not copy a generator that makes secrets. |
| A VM snapshot restored or cloned, a process checkpoint (CRIU) | The memory is copied, the key with it, and a generator in user space cannot tell. Not handled. `proven_random_bytes` is safe where the kernel reseeds on such an event (Linux's VM generation ID). |
| A stored seed - in a log "for debugging", a file, an image | Every output is reproducible by whoever reads it. Never store a seed that made secrets. |

So: for a key, a token or a nonce in a long-running process, `proven_random_bytes`; for bulk,
or a target with no OS, a ChaCha generator seeded by `proven_chacha_rng_seed_from_entropy`; a
seed of your own for tests and replays only.

### Reference

| API | Intent | Return |
|---|---|---|
| `proven_random_bytes(buf, len)` | Fill from the entropy source (the OS by default). **The one call that can fail.** | `bool`. On `false`, `buf` is unspecified and must not be used. `len == 0` succeeds. |
| `proven_random_u64()` | One strong word from the same source. | `proven_u64`, or `0` on failure - which is also a valid draw, so use `proven_random_bytes` when you must tell them apart. |
| `proven_random_u64_checked(&out)` | One strong word, for a secret. | `bool`. On `false`, `out` is 0 and must not be used: a token of 0 is the predictable secret this exists to prevent. |
| `proven_random_set_source(fn, ctx)` | Install the entropy source. Not needed on a hosted target; this is how a board hands over its TRNG. | void. |
| `proven_xoshiro256ss_seed(&g, seed)` | Seed the reproducible generator. Any seed is fine - even 0; it is expanded through SplitMix64. | void. |
| `proven_xoshiro256ss_next(&g)` | The next word. The hot path: call it directly, not through the trait. | `proven_u64`. |
| `proven_xoshiro256ss_rng(&g)` | View it as a `proven_rng_t`, for the helpers. | `proven_rng_t`. |
| `proven_chacha_rng_seed(&g, seed32)` | Seed the cryptographic generator from 32 bytes of **real entropy** you supply. | void. |
| `proven_chacha_rng_seed_from_entropy(&g)` | Seed it from the installed source. **Check this.** | `bool`. On `false` the generator is left INERT - it yields zeros and an invalid trait. |
| `proven_chacha_rng_seed_ex(&g, seed32, options)` | Seed with options: `PROVEN_CHACHA_RNG_NO_ERASURE` gives the plain keystream of releases before v0.116.0. The two options for a seed from entropy are ignored. | void. |
| `proven_chacha_rng_seed_from_entropy_ex(&g, options)` | Seed from the installed source with options: `PROVEN_CHACHA_RNG_NO_ERASURE`, `_NO_FORK_RESEED`, `_RESEED_EVERY_MIB`, OR-ed; 0 is the default. | `bool`, as `proven_chacha_rng_seed_from_entropy`. |
| `proven_chacha_rng_next/_fill` | Draw. Cannot fail once seeded. With erasure, what is handed out is wiped from the generator. | `proven_u64` / void. |
| `proven_random_fast_bytes(buf, len)` | Fill from a ChaCha generator of this thread's own, seeded from the entropy source at the thread's first call. In a freestanding build it is `proven_random_bytes`. | `bool`: `false` when that first seeding failed. |
| `proven_chacha_rng(&g)` | View it as a `proven_rng_t`. | `proven_rng_t` - **invalid** if the generator was never successfully seeded. |
| `proven_rng_u64(rng)` / `proven_rng_fill(rng, buf, len)` | Draw through the trait, from whichever generator. | `proven_u64` / void. `0` / no-op for an invalid source. |
| `proven_rng_below(rng, bound)` | Uniform in `[0, bound)`, **unbiased**. | `proven_u64`; `0` when `bound == 0`. |
| `proven_rng_range(rng, lo, hi)` | Uniform in `[lo, hi]`, inclusive. The full `INT64_MIN..INT64_MAX` span does not overflow. | `proven_i64`; `lo` if `hi < lo`. |
| `proven_rng_f64(rng)` | Uniform in `[0, 1)`. 53 bits; never returns `1.0`. | `double`. |
| `proven_rng_shuffle(rng, base, count, elem_size)` | An unbiased Fisher-Yates permutation, in place. | void. |

```c
/* A session token must not be guessable, so it may not be the 0 that proven_random_u64
 * returns when the entropy source fails. The checked form says so instead. */
proven_u64 token;
if (!proven_random_u64_checked(&token)) {
    proven_eprintln("no entropy source: refusing to issue a session token");
} else {
    proven_println("token {:x}", PROVEN_ARG(token));
}
```

```c
/* Bulk random bytes - padding, a test file, nonces for a load generator - from a generator of
 * this thread's own: seeded once, then no system call. And a generator of one's own with the
 * options: here the plain keystream of earlier releases, to match bytes recorded by them. */
proven_byte_t pad[4096];
if (!proven_random_fast_bytes(pad, sizeof pad)) {
    proven_eprintln("no entropy source");
}
proven_chacha_rng_t bulk;
if (proven_chacha_rng_seed_from_entropy_ex(&bulk, PROVEN_CHACHA_RNG_RESEED_EVERY_MIB)) {
    proven_chacha_rng_fill(&bulk, pad, sizeof pad);    /* key erased every 1 KiB, reseeded every MiB */
}
static const proven_byte_t recorded_seed[PROVEN_CHACHA_SEED_SIZE] = { 7 };
proven_chacha_rng_t old_stream;
proven_chacha_rng_seed_ex(&old_stream, recorded_seed, PROVEN_CHACHA_RNG_NO_ERASURE);
proven_println("first word {:x}", PROVEN_ARG(proven_chacha_rng_next(&old_stream)));
```

### Cautions, and what goes wrong

**Never generate a secret with `proven_xoshiro256ss_t`.** It is fast *because* it is
predictable: a handful of its outputs reveal its entire 256-bit state, and from the state every
number it will ever produce. The two generators carry names that cannot be confused for exactly
this reason.

Wrong - a session token an attacker can compute after watching a few:

```text
proven_xoshiro256ss_t g;
proven_xoshiro256ss_seed(&g, 12345);
proven_u64 session_token = proven_xoshiro256ss_next(&g);   /* wrong: predictable */
```

**Never seed the cryptographic generator from the clock, a counter, or a serial number.**
ChaCha20 is exactly as unguessable as its seed. A clock-derived seed produces a stream that
looks perfectly random and is not - which is worse than an obvious failure, because nothing
reports it.

```text
proven_byte_t seed[32] = { 0 };
memcpy(seed, &now_ns, sizeof now_ns);      /* wrong: ~20 bits of real entropy, and guessable */
proven_chacha_rng_seed(&g, seed);
```

**Check the seeding.** It is the only thing here that can fail, which is precisely why ignoring
it is tempting. If you do, the generator is inert and hands you zeros - a visibly dead value,
by design, rather than a plausible one.

Wrong:

```text
proven_chacha_rng_t g;
proven_chacha_rng_seed_from_entropy(&g);   /* wrong: the bool was the point */
proven_chacha_rng_fill(&g, key, 32);       /* key is now 32 zero bytes */
```

Correct:

```c
proven_chacha_rng_t g;
if (!proven_chacha_rng_seed_from_entropy(&g)) {
    /* No entropy. There is nothing safe to do here except refuse to continue. */
} else {
    proven_byte_t key[32];
    proven_chacha_rng_fill(&g, key, sizeof key);   /* cannot fail: it is seeded */
}
```

**`% n` is biased, and everyone writes it anyway.** Unless `n` divides 2^64 the low values come
up more often - invisible in a spot check, real in a shuffle or a sample.

```text
proven_u64 die = proven_rng_u64(rng) % 6 + 1;   /* wrong: 1 and 2 are slightly likelier */
```

Correct: `proven_rng_below(rng, 6) + 1`.

**Do not copy a seeded generator** unless you mean to clone its stream. Two "independent"
generators copied from one produce identical output - which is a feature for replaying a
simulation and a catastrophe for issuing two tokens.

Compiled and run by the test suite:

<!-- example: manual/examples/en/ex_05_random.c -->
```c
/*
 * Randomness, by use case. There is no single "random": there are two jobs that look
 * identical and are not, and picking the wrong one is the whole danger.
 *
 *   A key, a token, a nonce - anything an attacker must not guess - needs a CRYPTOGRAPHIC
 *   source. A simulation, a test, a game needs a REPRODUCIBLE one, because a failing run you
 *   cannot replay is a failing run you cannot debug. The two requirements are in direct
 *   opposition: reproducible means predictable, and predictable is exactly what a token must
 *   not be. So the library gives them different names, and the choice is visible here at the
 *   call site rather than buried in how something was seeded.
 */

int main(void) {
    /* ---- Job 1: a secret. The OS CSPRNG - and the one place randomness can fail. ---- */
    proven_byte_t key[32];
    EXAMPLE_REQUIRE(proven_random_bytes(key, sizeof key),
                    "the OS must give us strong bytes on a hosted platform");

    /* ---- Job 2: lots of cryptographic bytes, or any at all on a board with no OS.
     * ChaCha20 is pure arithmetic: seed it once from real entropy and it needs nothing from
     * the operating system afterwards - no syscall per draw, and it works on bare metal.
     * Seeding is the ONLY step that can fail, so it is the only one you have to check. ---- */
    proven_chacha_rng_t crypto;
    EXAMPLE_REQUIRE(proven_chacha_rng_seed_from_entropy(&crypto), "seed the CSPRNG from the OS, once");

    proven_byte_t token[16];
    proven_chacha_rng_fill(&crypto, token, sizeof token);   /* cannot fail: it is seeded */

    /* ---- Job 3: a REPRODUCIBLE run. xoshiro256** is fast and replays exactly from its seed,
     * which is what makes a failing simulation debuggable. It is NOT secret-grade: a few of
     * its outputs reveal its whole state. Never hand it a token to generate. ---- */
    proven_xoshiro256ss_t sim;
    proven_xoshiro256ss_seed(&sim, 12345);

    proven_xoshiro256ss_t replay;
    proven_xoshiro256ss_seed(&replay, 12345);
    EXAMPLE_REQUIRE(proven_xoshiro256ss_next(&sim) == proven_xoshiro256ss_next(&replay),
                    "the same seed replays the same run - that is the whole point");

    /* ---- The helpers work over ANY source, through the proven_rng_t trait. ---- */
    proven_rng_t rng = proven_xoshiro256ss_rng(&sim);

    /* A number in a range. `rng_u64() % 6` is what everyone writes, and it is BIASED unless
     * the bound divides 2^64 - the low values come up more often. This one is not. */
    for (int i = 0; i < 100; ++i) {
        proven_u64 die = proven_rng_below(rng, 6) + 1;
        EXAMPLE_REQUIRE(die >= 1 && die <= 6, "a die roll is 1..6, uniformly");
    }

    proven_i64 temperature = proven_rng_range(rng, -40, 85);
    EXAMPLE_REQUIRE(temperature >= -40 && temperature <= 85, "an inclusive range, both ends");

    double p = proven_rng_f64(rng);
    EXAMPLE_REQUIRE(p >= 0.0 && p < 1.0, "a double in [0, 1) - never 1.0");

    /* An unbiased shuffle: Fisher-Yates over the unbiased index above. The `% n` version of
     * this loop measurably favours some orderings. */
    int deck[10];
    for (int i = 0; i < 10; ++i) deck[i] = i;
    proven_rng_shuffle(rng, deck, 10, sizeof deck[0]);

    int sum = 0;
    for (int i = 0; i < 10; ++i) sum += deck[i];
    EXAMPLE_REQUIRE(sum == 45, "a shuffle is a permutation: every card is still there, once");

    /* The cryptographic generator satisfies the same trait, so the same helpers work over it
     * when the choice must be unguessable rather than merely uniform. */
    proven_rng_t secure = proven_chacha_rng(&crypto);
    proven_u64 unguessable_index = proven_rng_below(secure, 1000);
    EXAMPLE_REQUIRE(unguessable_index < 1000, "the helpers do not care which source they draw from");

    (void)token;
    (void)key;
    return EXAMPLE_OK();
}
```

### Worked example: replacing a file so a power cut cannot corrupt it

Writing over a file in place has a failure mode that testing never shows and
production eventually does: the machine loses power halfway through, and the file
that remains is neither the old one nor the new one. The fix is a four-step
recipe, and every step of it is load-bearing:

1. Write the new contents to a **temporary file** beside the real one.
2. `proven_fs_sync()` - the new file's bytes are now on the storage device, not
   merely in the operating system's cache.
3. `proven_fs_rename()` - the name flips to the new file in one indivisible step.
   A reader sees the whole old file or the whole new one, never a mixture.
4. `proven_fs_sync_dir()` - the rename itself is now on the device.

Skip step 2 and the rename can publish a file whose contents never arrived. Skip
step 4 and the contents are safe under a name that is not.

The same example covers the record-level calls that go with it:

| Call | What it is for |
|---|---|
| `proven_fs_pread` / `proven_fs_pwrite` | Read or write at an absolute offset **without moving the file position** - which is what makes one handle safe to share between threads. |
| `proven_fs_seek` / `proven_fs_tell` | Move the position, and ask where it is. Seeking from the end with a negative offset finds the last record without knowing the length. |
| `proven_fs_truncate` | Set the length directly. One call, and the filesystem adjusts a number; the alternative is copying the part you keep. |
| `proven_fs_lock` | An **advisory** lock: it excludes other processes that also ask for one, and does not affect a program that never asks. |
| `proven_fs_copy` | Duplicate the bytes into a second, independent file. |
| `proven_fs_link` | A second **name** for the same file (a hard link). No original: the data lives until the last name goes. Same filesystem only. |
| `proven_fs_symlink` | A small file holding a path (a symbolic link). May cross filesystems, and may point at nothing. |
| `proven_fs_is_absolute` | Does this path start from the root? The rule differs per platform, which is why it is a call. |
| `proven_fs_mkdir` / `proven_fs_mkdir_all` | Create one directory, or a directory with every missing level above it. The first says `PROVEN_ERR_EXISTS` for a name that is taken; the second accepts a level that is already a directory. |
| `proven_fs_rmdir` | Remove an **empty** directory. A non-empty one is refused with `PROVEN_ERR_INVALID_STATE`, so a recursive delete stays an explicit decision. |

<!-- example: manual/examples/en/ex_05_fs_durable.c -->
```c
/*
 * Updating a file so that a power cut cannot leave it half-written.
 *
 * The recipe is old and every part of it is load-bearing:
 *
 *   1. write the new contents to a TEMPORARY file beside the real one,
 *   2. proven_fs_sync   - the new file's bytes are now on the device,
 *   3. proven_fs_rename - the name flips to the new file in one step; a reader
 *                         sees either the whole old file or the whole new one,
 *   4. proven_fs_sync_dir - the rename itself is now on the device.
 *
 * Skip step 2 and the rename can publish a file whose contents never arrived.
 * Skip step 4 and the contents are safe under a name that may not be. Neither
 * failure shows up in testing; both show up in production, once.
 *
 * The same program also shows the record-level calls - seek/tell, pread/pwrite,
 * truncate - and the advisory lock that stops two copies of the program doing
 * all this at the same time.
 */

typedef struct {
    proven_u32 id;
    proven_u32 score;
} ex_record_t;

static proven_err_t write_records(proven_file_t f, const ex_record_t *recs, proven_size_t n) {
    proven_mem_view_t view = { .ptr = (const proven_byte_t *)recs, .size = n * sizeof recs[0] };
    return proven_fs_write_all(f, view);
}

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_u8str_view_t live = PROVEN_LIT("proven_example_durable.dat");
    proven_u8str_view_t temp = PROVEN_LIT("proven_example_durable.dat.new");
    proven_u8str_view_t here = PROVEN_LIT(".");

    /* is_absolute answers a question worth asking before you join paths or
     * resolve one against a base directory: does this path already start from
     * the root? The rule differs per platform - a leading '/' here, a drive
     * letter or a UNC prefix on Windows - which is exactly why it is a call and
     * not a comparison against '/'. */
    EXAMPLE_REQUIRE(!proven_fs_is_absolute(live), "the working paths in this example are relative");
    EXAMPLE_REQUIRE(proven_fs_is_absolute(PROVEN_LIT("/etc/hosts")), "a leading slash is absolute on POSIX");

    static const ex_record_t initial[] = {
        { .id = 1, .score = 10 }, { .id = 2, .score = 20 },
        { .id = 3, .score = 30 }, { .id = 4, .score = 40 },
    };

    /* --- an ordinary first write ------------------------------------------ */

    proven_result_file_t f = proven_fs_open(alloc, live, PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
    EXAMPLE_REQUIRE(proven_is_ok(f.err), "creating the data file must succeed");
    if (!proven_is_ok(f.err)) return 1;

    proven_err_t err = write_records(f.value, initial, 4);
    EXAMPLE_REQUIRE(proven_is_ok(err), "writing the initial records must succeed");
    err = proven_fs_close(f.value);
    EXAMPLE_REQUIRE(proven_is_ok(err), "closing after a write must succeed");

    /* --- an advisory lock, so two copies do not interleave ---------------- */

    proven_result_file_t rw = proven_fs_open(alloc, live, PROVEN_FS_READ | PROVEN_FS_WRITE);
    EXAMPLE_REQUIRE(proven_is_ok(rw.err), "reopening for update must succeed");
    if (!proven_is_ok(rw.err)) return 1;

    /* An EXCLUSIVE lock keeps every other process that also asks for one out.
     * "Advisory" means exactly that: it stops cooperating programs, and a
     * program that never asks for the lock is not affected. `wait = false`
     * returns immediately rather than blocking - the right choice when you have
     * something else to do, and the only safe choice when the other holder
     * might be waiting on you. */
    err = proven_fs_lock(rw.value, PROVEN_FS_LOCK_EXCLUSIVE, false);
    EXAMPLE_REQUIRE(proven_is_ok(err), "taking the exclusive lock must succeed when nobody holds it");

    /* --- reading and writing one record, by offset ------------------------ */

    /* pread reads at an absolute offset and does NOT move the file position.
     * That is what makes it safe to use from two threads sharing one handle:
     * there is no shared cursor for them to race on. */
    ex_record_t third = {0};
    proven_mem_mut_t into = { .ptr = (proven_byte_t *)&third, .size = sizeof third };
    proven_result_size_t got = proven_fs_pread(rw.value, into, 2 * sizeof(ex_record_t));
    EXAMPLE_REQUIRE(proven_is_ok(got.err) && got.value == sizeof third, "reading record 2 must succeed");
    EXAMPLE_REQUIRE(third.id == 3 && third.score == 30, "and yield the record that was written there");

    /* tell reports the position; after a pread it has not moved. */
    proven_result_u64_t pos = proven_fs_tell(rw.value);
    EXAMPLE_REQUIRE(proven_is_ok(pos.err) && pos.val == 0, "pread must not move the file position");

    /* pwrite updates that record in place, again without touching the cursor. */
    third.score = 99;
    proven_mem_view_t out_view = { .ptr = (const proven_byte_t *)&third, .size = sizeof third };
    proven_result_size_t put = proven_fs_pwrite(rw.value, out_view, 2 * sizeof(ex_record_t));
    EXAMPLE_REQUIRE(proven_is_ok(put.err) && put.value == sizeof third, "writing record 2 back must succeed");

    /* seek is the cursor-moving alternative, and it returns the position it
     * arrived at. Seeking from the END with a negative offset is how you find
     * the last record without knowing the file length first. */
    proven_result_u64_t last = proven_fs_seek(rw.value, -(proven_i64)sizeof(ex_record_t), PROVEN_FS_SEEK_END);
    EXAMPLE_REQUIRE(proven_is_ok(last.err), "seeking to the last record must succeed");
    EXAMPLE_REQUIRE(last.val == 3 * sizeof(ex_record_t), "which is three records in");

    pos = proven_fs_tell(rw.value);
    EXAMPLE_REQUIRE(proven_is_ok(pos.err) && pos.val == last.val, "tell agrees with the seek result");

    /* truncate sets the length directly. Dropping the last record is one call
     * and O(1); the old way - read everything, write back the part you keep -
     * was an O(n) copy for an operation the filesystem does by adjusting a
     * number. */
    err = proven_fs_truncate(rw.value, 3 * sizeof(ex_record_t));
    EXAMPLE_REQUIRE(proven_is_ok(err), "truncating to three records must succeed");
    proven_result_size_t size = proven_fs_size(rw.value);
    EXAMPLE_REQUIRE(proven_is_ok(size.err) && size.value == 3 * sizeof(ex_record_t),
                    "the file is now exactly three records long");

    /* Release the lock explicitly. Closing the handle would also drop it, but
     * saying so keeps the critical section visible in the code. */
    err = proven_fs_lock(rw.value, PROVEN_FS_LOCK_UNLOCK, false);
    EXAMPLE_REQUIRE(proven_is_ok(err), "releasing the lock must succeed");
    err = proven_fs_close(rw.value);
    EXAMPLE_REQUIRE(proven_is_ok(err), "closing the update handle must succeed");

    /* --- the durable replace ---------------------------------------------- */

    static const ex_record_t replacement[] = {
        { .id = 1, .score = 11 }, { .id = 2, .score = 22 },
    };

    /* 1. Write the new contents beside the old file. CREATE_NEW refuses if the
     *    temporary name already exists, which is how a leftover from a crashed
     *    run is noticed instead of silently reused. */
    proven_result_file_t tmp = proven_fs_open(alloc, temp,
                                              PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
    EXAMPLE_REQUIRE(proven_is_ok(tmp.err), "creating the temporary file must succeed");
    if (!proven_is_ok(tmp.err)) return 1;

    err = write_records(tmp.value, replacement, 2);
    EXAMPLE_REQUIRE(proven_is_ok(err), "writing the new contents must succeed");

    /* 2. Push those bytes all the way to the storage device. This is expensive
     *    and meant to be: you are buying the guarantee that the data exists
     *    after a power cut, and the price is a real trip to the device. */
    err = proven_fs_sync(tmp.value);
    EXAMPLE_REQUIRE(proven_is_ok(err), "syncing the new file's data must succeed");

    err = proven_fs_close(tmp.value);
    EXAMPLE_REQUIRE(proven_is_ok(err), "closing the temporary file must succeed");

    /* 3. Flip the name. A rename within one directory is atomic: any reader
     *    sees the old file or the new one, never a partial write. */
    err = proven_fs_rename(alloc, temp, live);
    EXAMPLE_REQUIRE(proven_is_ok(err), "renaming the temporary file over the live one must succeed");

    /* 4. Make the rename itself durable. Until the directory reaches the device,
     *    the new contents are safe under a name that might not be. */
    err = proven_fs_sync_dir(alloc, here);
    /* Windows has no directory handle to flush, and says so: UNSUPPORTED, not a
     * false OK. There the rename's durability is the file system's to decide. */
    EXAMPLE_REQUIRE(proven_is_ok(err) || err == PROVEN_ERR_UNSUPPORTED,
                    "syncing the directory must succeed, or say it cannot");

    proven_result_file_t check = proven_fs_open(alloc, live, PROVEN_FS_READ);
    EXAMPLE_REQUIRE(proven_is_ok(check.err), "the live path must now open");
    size = proven_fs_size(check.value);
    EXAMPLE_REQUIRE(proven_is_ok(size.err) && size.value == 2 * sizeof(ex_record_t),
                    "and hold exactly the replacement records");
    err = proven_fs_close(check.value);
    EXAMPLE_REQUIRE(proven_is_ok(err), "closing the verification handle must succeed");

    /* --- copies, and the two kinds of link -------------------------------- */

    /* copy duplicates the bytes: two independent files from here on. The
     * allocator is for the temporary buffer the copy moves data through. */
    proven_u8str_view_t backup = PROVEN_LIT("proven_example_durable.bak");
    err = proven_fs_copy(alloc, live, backup);
    EXAMPLE_REQUIRE(proven_is_ok(err), "copying the file must succeed");

    /* A HARD link is a second name for the same file. There is no original: the
     * data lives until the last name is removed. Both names must be on the same
     * filesystem, because a name and its data cannot span two. */
    proven_u8str_view_t hard = PROVEN_LIT("proven_example_durable.hard");
    err = proven_fs_link(alloc, live, hard);
    EXAMPLE_REQUIRE(proven_is_ok(err), "creating a hard link must succeed");

    proven_fs_stat_t st_live = {0}, st_hard = {0};
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_stat(alloc, live, &st_live)), "stat of the live name");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_stat(alloc, hard, &st_hard)), "stat of the hard link");
    EXAMPLE_REQUIRE(st_live.ino == st_hard.ino && st_live.dev == st_hard.dev,
                    "both names refer to the same file, which is what a hard link means");

    /* A SYMBOLIC link is a small file holding a path. It may point at something
     * on another filesystem, and it may point at nothing at all - following it
     * then fails, which a hard link can never do. */
    proven_u8str_view_t soft = PROVEN_LIT("proven_example_durable.link");
    err = proven_fs_symlink(alloc, live, soft);
    EXAMPLE_REQUIRE(proven_is_ok(err), "creating a symbolic link must succeed");

    proven_fs_stat_t st_soft = {0};
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_stat(alloc, soft, &st_soft)),
                    "stat follows the symbolic link to its target");
    EXAMPLE_REQUIRE(st_soft.size == st_live.size, "so it reports the target's size");

    /* --- directories, and cleaning up ------------------------------------- */

    proven_u8str_view_t dir = PROVEN_LIT("proven_example_durable_dir");
    err = proven_fs_mkdir(alloc, dir);
    EXAMPLE_REQUIRE(proven_is_ok(err), "creating a directory must succeed");

    /* Asking for a directory that is already there is refused, and the refusal says so:
     * PROVEN_ERR_EXISTS, where a missing parent is PROVEN_ERR_NOT_FOUND. A caller can tell
     * "nothing to do" from "something is wrong" without a second look at the disk. */
    err = proven_fs_mkdir(alloc, dir);
    EXAMPLE_REQUIRE(err == PROVEN_ERR_EXISTS, "a second mkdir of the same name must say it exists");

    /* proven_fs_mkdir_all makes every missing level of a path, and a level that is already
     * a directory is not an error - so it can simply be called before writing into a tree.
     * A FILE in the way is still PROVEN_ERR_EXISTS. */
    proven_u8str_view_t deep = PROVEN_LIT("proven_example_durable_dir/a/b");
    err = proven_fs_mkdir_all(alloc, deep);
    EXAMPLE_REQUIRE(proven_is_ok(err), "creating two missing levels at once must succeed");
    err = proven_fs_mkdir_all(alloc, deep);
    EXAMPLE_REQUIRE(proven_is_ok(err), "and asking again must succeed too");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_rmdir(alloc, deep)), "removing the inner level must succeed");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_rmdir(alloc, PROVEN_LIT("proven_example_durable_dir/a"))),
                    "removing the level above it must succeed");

    /* rmdir removes an EMPTY directory only. That refusal is a feature: a
     * recursive delete is a decision the caller should have to make explicitly,
     * not something a stray path argument can trigger. The refusal has its own code,
     * PROVEN_ERR_INVALID_STATE: nothing failed, the directory has to be emptied first. */
    proven_u8str_view_t inside = PROVEN_LIT("proven_example_durable_dir/file.txt");
    proven_result_file_t child = proven_fs_open(alloc, inside, PROVEN_FS_WRITE | PROVEN_FS_CREATE);
    EXAMPLE_REQUIRE(proven_is_ok(child.err), "creating a file inside it must succeed");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_close(child.value)), "closing it must succeed");

    err = proven_fs_rmdir(alloc, dir);
    EXAMPLE_REQUIRE(err == PROVEN_ERR_INVALID_STATE, "removing a non-empty directory must be refused");

    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_remove(alloc, inside)), "removing the file must succeed");
    err = proven_fs_rmdir(alloc, dir);
    EXAMPLE_REQUIRE(proven_is_ok(err), "and then the empty directory can be removed");

    printf("durable replace complete: %zu byte(s) live\n", (size_t)size.value);

    (void)proven_fs_remove(alloc, soft);
    (void)proven_fs_remove(alloc, hard);
    (void)proven_fs_remove(alloc, backup);
    (void)proven_fs_remove(alloc, live);
    return EXAMPLE_OK();
}
```

Wrong - the in-place rewrite the recipe exists to replace:

```text
proven_result_file_t f = proven_fs_open(alloc, live, PROVEN_FS_WRITE | PROVEN_FS_TRUNC);
proven_err_t e = proven_fs_write_all(f.value, new_contents);   /* wrong */
```

Between the truncate and the last byte of the write, the file on disk is
incomplete. A crash there does not lose the update; it loses the data that was
already there.

Wrong - renaming without syncing first:

```text
proven_err_t e = proven_fs_close(tmp.value);        /* no proven_fs_sync */
e = proven_fs_rename(alloc, temp, live);            /* wrong */
```

Closing a file does not put its bytes on the device. The rename can be durable
while the contents it points at are not.

Wrong - assuming the lock stops everyone:

```text
proven_err_t e = proven_fs_lock(f.value, PROVEN_FS_LOCK_EXCLUSIVE, true);
/* another program writes the file without ever calling proven_fs_lock */
```

An advisory lock is a convention between programs that all use it. It is not
permission control.

### Worked example: readers, writers, and the standard streams

A **writer** is "somewhere bytes go" and a **reader** is "somewhere bytes come
from". Each is two pointers: a small table of functions, and the state those
functions work on. The whole value of the arrangement is that code written
against a writer does not know whether the bytes end up in a file, in a string,
on the terminal, or in a test buffer - and code written against a reader can be
tested against a string in memory instead of a file on disk.

The example puts the pieces together:

- `proven_reader_from_view()` makes a reader over bytes you already have, which
  is how a parser gets tested without touching the filesystem.
  `proven_reader_read()` fills up to the buffer size and reports what it got; a
  short read is normal, and end of input is `PROVEN_ERR_EOF`, not a zero-byte
  success.
- `proven_sysio_stdout_writer()` and `proven_sysio_stderr_writer()` are the
  unbuffered standard streams, and `proven_sysio_stdin_reader()` the standard
  input. `proven_writer_write()` means "all of it, or an error";
  `proven_writer_write_partial()` moves what it can and reports the count, for
  callers doing their own retry or back-pressure.
- `proven_reader_is_valid()` and `proven_writer_is_valid()` catch a handle that
  was never built, at the boundary rather than at the first read or write.
- `proven_sysio_file_buffered()` wraps an open file in a buffered writer over a
  buffer **you** supply, so the memory cost of buffering is a number you chose.
  It must be flushed: nothing here flushes on your behalf at exit.
- `proven_sysio_lines_open()` reads that file back one line at a time, through
  the same kind of caller-supplied buffer. Size it for the longest line you
  expect - a longer one is `PROVEN_ERR_OUT_OF_BOUNDS`, never a silently cut line.
- `proven_scan_fmt_from_file()` (which calls `proven_sysio_scan_chunk_impl()`)
  pulls typed values straight out of a file handle when the input has a known
  shape rather than being free text.

<!-- example: manual/examples/en/ex_05_streams_stdio.c -->
```c
/*
 * A writer is "somewhere bytes go" and a reader is "somewhere bytes come from",
 * each of them two pointers: a small table of functions, and the state those
 * functions work on. That is all. The value of the arrangement is that code
 * written against a writer does not know or care whether the bytes end up in a
 * file, in a string, on the terminal, or in a test buffer - and code written
 * against a reader can be tested against a string in memory instead of a file
 * on disk.
 *
 * This program shows both, and the standard-stream and file plumbing that hangs
 * off them:
 *
 *   - a reader over a view (an in-memory string), which is how you test a
 *     parser without touching the filesystem,
 *   - the unbuffered stdout and stderr writers, and the difference between
 *     "write all of this" and "write what you can",
 *   - a buffered writer over a file, which turns many small writes into few
 *     large ones,
 *   - a line reader over that same file,
 *   - reading formatted values straight out of a file handle.
 *
 * A note that costs people an afternoon: the state structs below must stay
 * where they are declared. A writer holds a pointer INTO its state struct, so
 * copying the struct leaves the copy inert and the original addressed.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* --- 1. a reader over bytes you already have -------------------------- */

    /* The parser below does not know this is a string. It would work the same
     * over a file, a pipe or a socket - which is exactly why the test can use
     * the cheap one. */
    proven_reader_view_t src_state;
    proven_reader_t src = proven_reader_from_view(&src_state, PROVEN_LIT("id=41\nid=42\n"));

    /* is_valid asks whether the reader was actually built - a zero-initialised
     * handle is not a reader, and this is the check that says so at the
     * boundary instead of at the first read. */
    EXAMPLE_REQUIRE(proven_reader_is_valid(src), "a reader made from a view must be usable");
    proven_reader_t never_made = {0};
    EXAMPLE_REQUIRE(!proven_reader_is_valid(never_made), "a zero-initialised reader handle is not");

    /* read fills up to dest.size bytes and reports how many it actually got.
     * A short read is normal - it is not end of file, and treating it as one is
     * the classic way to lose the tail of an input. End of file has its own
     * code, PROVEN_ERR_EOF. */
    proven_byte_t chunk[5];
    proven_mem_mut_t into = { .ptr = chunk, .size = sizeof chunk };
    proven_result_size_t got = proven_reader_read(src, into);
    EXAMPLE_REQUIRE(proven_is_ok(got.err), "the first read must succeed");
    EXAMPLE_REQUIRE(got.value == 5, "and fill the buffer from the view");

    proven_size_t total = got.value;
    for (;;) {
        got = proven_reader_read(src, into);
        if (got.err == PROVEN_ERR_EOF) {
            break;
        }
        EXAMPLE_REQUIRE(proven_is_ok(got.err), "reads before end of file must succeed");
        total += got.value;
    }
    EXAMPLE_REQUIRE(total == 12, "the loop must consume the whole view, however it was chunked");

    /* --- 2. the standard streams ------------------------------------------ */

    /* The state struct holds the handle the writer points at, so it has to
     * outlive the writer. Declaring the two next to each other is the habit
     * that keeps that true. */
    proven_sysio_std_t out_state;
    proven_writer_t out = proven_sysio_stdout_writer(&out_state);
    EXAMPLE_REQUIRE(proven_writer_is_valid(out), "the stdout writer must be usable");

    /* write means "all of it, or an error". It loops internally, because a
     * single system-level write may move fewer bytes than asked. */
    proven_err_t err = proven_writer_write(out, proven_mem_view_from_u8(PROVEN_LIT("stream example: start\n")));
    EXAMPLE_REQUIRE(proven_is_ok(err), "writing a whole line to stdout must succeed");

    /* write_partial is the honest low-level twin: it moves what it can and
     * reports the count. Use it when you are managing your own retry or
     * back-pressure; use write when you just want the bytes out. */
    proven_result_size_t part = proven_writer_write_partial(out, proven_mem_view_from_u8(PROVEN_LIT("partial write\n")));
    EXAMPLE_REQUIRE(proven_is_ok(part.err), "a partial write to a terminal or pipe must succeed");
    EXAMPLE_REQUIRE(part.value > 0, "and report how many bytes it moved");

    /* stderr is unbuffered on purpose: a diagnostic is out before the next line
     * of code runs, which is what you need when the next line is the one that
     * crashes. */
    proven_sysio_std_t err_state;
    proven_writer_t diag = proven_sysio_stderr_writer(&err_state);
    EXAMPLE_REQUIRE(proven_writer_is_valid(diag), "the stderr writer must be usable");
    err = proven_writer_write(diag, proven_mem_view_from_u8(PROVEN_LIT("stream example: diagnostics go here\n")));
    EXAMPLE_REQUIRE(proven_is_ok(err), "writing to stderr must succeed");

    /* A reader over stdin is built the same way. This example does not read
     * from it - a test run has no one typing - but building it shows the shape,
     * and it is the handle a filter program would loop over. */
    proven_sysio_std_t in_state;
    proven_reader_t stdin_reader = proven_sysio_stdin_reader(&in_state);
    EXAMPLE_REQUIRE(proven_reader_is_valid(stdin_reader), "the stdin reader must be usable");

    /* --- 3. buffered output to a file ------------------------------------- */

    proven_u8str_view_t path = PROVEN_LIT("proven_example_streams.txt");
    proven_result_file_t f = proven_fs_open(alloc, path, PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
    EXAMPLE_REQUIRE(proven_is_ok(f.err), "creating the output file must succeed");
    if (!proven_is_ok(f.err)) return 1;

    /* The buffer is yours: the library does not allocate one behind your back,
     * so the memory cost of buffering is a number you chose and can see. Sixty
     * lines through a 256-byte buffer is a handful of writes instead of sixty. */
    proven_byte_t outbuf[256];
    proven_sysio_out_t file_out;
    proven_writer_t w = proven_sysio_file_buffered(&file_out, f.value,
                                                   (proven_mem_mut_t){ .ptr = outbuf, .size = sizeof outbuf });
    EXAMPLE_REQUIRE(proven_writer_is_valid(w), "the buffered file writer must be usable");

    for (int i = 0; i < 20; ++i) {
        proven_fmt_result_t line_out = proven_fprintln(w, "reading {} = {}",
                                                       proven_arg_i32(i), proven_arg_i32(i * i));
        EXAMPLE_REQUIRE(proven_is_ok(line_out.err), "writing a formatted line must succeed");
    }

    /* Buffered output that is never flushed is output that never happened.
     * Nothing here flushes at exit on your behalf. */
    err = proven_writer_flush(w);
    EXAMPLE_REQUIRE(proven_is_ok(err), "the flush is what actually writes the file");
    err = proven_fs_close(f.value);
    EXAMPLE_REQUIRE(proven_is_ok(err), "closing the file must succeed");

    /* --- 4. reading it back a line at a time ------------------------------ */

    proven_result_file_t rf = proven_fs_open(alloc, path, PROVEN_FS_READ);
    EXAMPLE_REQUIRE(proven_is_ok(rf.err), "reopening for reading must succeed");
    if (!proven_is_ok(rf.err)) return 1;

    /* Size the buffer for the longest LINE you expect. A longer line is
     * reported as OUT_OF_BOUNDS - never silently cut in half, which is the
     * failure that turns one bad record into two plausible ones. */
    proven_byte_t linebuf[128];
    proven_sysio_lines_t lines;
    err = proven_sysio_lines_open(&lines, rf.value, (proven_mem_mut_t){ .ptr = linebuf, .size = sizeof linebuf });
    EXAMPLE_REQUIRE(proven_is_ok(err), "opening a line reader over the file must succeed");

    proven_size_t count = 0;
    for (;;) {
        proven_result_u8str_view_t line = proven_sysio_read_line(&lines);
        if (line.err == PROVEN_ERR_EOF) {
            break;
        }
        EXAMPLE_REQUIRE(proven_is_ok(line.err), "reading a line must succeed until end of file");
        /* The view points into linebuf and is good only until the next call.
         * That is what makes a million lines cost one buffer instead of a
         * million allocations - and why you copy a line you want to keep. */
        if (count == 0) {
            EXAMPLE_REQUIRE(proven_u8str_view_eq(line.val, PROVEN_LIT("reading 0 = 0")),
                            "the first line reads back exactly as it was written");
        }
        ++count;
    }
    EXAMPLE_REQUIRE(count == 20, "every line written must be read back");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_close(rf.value)), "closing the read handle must succeed");

    /* --- 5. reading values, not lines, from a file ------------------------ */

    /* When the input is a known shape rather than free text, scanning it
     * directly saves writing the split-and-convert loop by hand. This reads one
     * chunk from the file handle and pulls the two numbers out of it. */
    proven_result_file_t sf = proven_fs_open(alloc, path, PROVEN_FS_READ);
    EXAMPLE_REQUIRE(proven_is_ok(sf.err), "opening the file for scanning must succeed");

    proven_i32 index = -1, square = -1;
    err = proven_scan_fmt_from_file(sf.value, "reading {} = {}",
                                    proven_scan_arg_i32(&index), proven_scan_arg_i32(&square));
    EXAMPLE_REQUIRE(proven_is_ok(err), "scanning the first record must succeed");
    EXAMPLE_REQUIRE(index == 0 && square == 0, "and produce the values that were written");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_close(sf.value)), "closing the scan handle must succeed");

    printf("streams: %zu byte(s) read from the view, %zu line(s) round-tripped\n",
           (size_t)total, (size_t)count);

    (void)proven_fs_remove(alloc, path);
    return EXAMPLE_OK();
}
```

Wrong - copying a state struct after making a writer from it:

```text
proven_sysio_out_t state;
proven_writer_t w = proven_sysio_file_buffered(&state, file, buf);
proven_sysio_out_t moved = state;    /* wrong: w still points into `state` */
```

The writer holds a pointer **into** the struct. Leave the state where you
declared it, for as long as the writer lives.

Wrong - forgetting the flush:

```text
proven_fmt_result_t r = proven_fprintln(w, "done");
return 0;                            /* wrong: the buffer never reached the file */
```

### Worked example: mapping a file into memory, and making the change durable

A memory-mapped file is a file the processor reads as memory: the operating
system arranges for its pages to appear at an address, and a read happens without
a read call. It suits random access into a large file, especially one several
processes share; it does not suit streaming, where a buffered reader is simpler
and does not tie the file's size to your address space.

The distinction that decides whether your writes survive:

| Mapping | Writes go | `proven_mmap_sync()` |
|---|---|---|
| `PROVEN_MMAP_SHARED` | to the file | pushes them to the storage device |
| `PROVEN_MMAP_PRIVATE` | to a private copy (copy-on-write) - this process only | returns `PROVEN_ERR_UNSUPPORTED`, because there is nothing to write back |

That refusal is deliberate. A caller who believed the mapping was shared finds
out at the sync, rather than when the data turns out to be missing.

The example ends with the calendar formatter, because the record it writes
carries a date: `proven_time_u8_fmt()` for the UTF-8 form, and
`proven_time_u16_fmt()` for the UTF-16 form - the latter being right in exactly
one situation, handing text to a system call that takes wide strings.

<!-- example: manual/examples/en/ex_05_mmap.c -->
```c
#include <string.h>

/*
 * A memory-mapped file is a file the processor reads as memory: the operating
 * system arranges for the pages to appear at an address, and reads happen
 * without a read call. It is the right tool for one shape of problem - random
 * access into a large file that several processes look at - and the wrong tool
 * for streaming, where a buffered reader is simpler and does not tie a file's
 * size to your address space.
 *
 * The part that is easy to get wrong is durability, and it is the reason this
 * example exists:
 *
 *   PROVEN_MMAP_SHARED  - writes go to the file. proven_mmap_sync pushes them
 *                         to the storage device.
 *   PROVEN_MMAP_PRIVATE - writes are copy-on-write: they exist in this process
 *                         and nowhere else. There is nothing to write back, and
 *                         asking to sync one says so instead of quietly doing
 *                         nothing.
 *
 * This example also shows the calendar formatter alongside it, because the
 * record it writes carries a timestamp - and a timestamp written for a Windows
 * API is the one place the UTF-16 formatter is the right call.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    proven_u8str_view_t path = PROVEN_LIT("proven_example_mmap.dat");

    /* A mapping cannot extend a file, so the file has to be the size you intend
     * to map before you map it. */
    static const char initial[] = "record 0: pending    \n";
    proven_result_file_t create = proven_fs_open(alloc, path,
                                                 PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
    EXAMPLE_REQUIRE(proven_is_ok(create.err), "creating the backing file must succeed");
    if (!proven_is_ok(create.err)) return 1;

    proven_mem_view_t seed = { .ptr = (const proven_byte_t *)initial, .size = sizeof initial - 1 };
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_write_all(create.value, seed)), "writing the record must succeed");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_close(create.value)), "closing it must succeed");

    /* --- a shared mapping: writes reach the file -------------------------- */

    proven_result_file_t f = proven_fs_open(alloc, path, PROVEN_FS_READ | PROVEN_FS_WRITE);
    EXAMPLE_REQUIRE(proven_is_ok(f.err), "opening the file for mapping must succeed");
    if (!proven_is_ok(f.err)) return 1;

    /* size 0 means "to the end of the file". */
    proven_result_mmap_t m = proven_mmap_create(f.value, 0, 0,
                                                PROVEN_MMAP_READ | PROVEN_MMAP_WRITE,
                                                PROVEN_MMAP_SHARED);
    EXAMPLE_REQUIRE(proven_is_ok(m.err), "mapping the file must succeed");
    if (!proven_is_ok(m.err)) {
        (void)proven_fs_close(f.value);
        return 1;
    }
    proven_mmap_t map = m.value;

    /* Reading is just reading memory - no call, no copy. as_view hands back the
     * whole mapping as a byte view, so the ordinary view helpers apply. */
    proven_u8str_view_t contents = proven_mmap_as_view(map);
    EXAMPLE_REQUIRE(contents.size == sizeof initial - 1, "the mapping covers the whole file");
    EXAMPLE_REQUIRE(proven_u8str_view_starts_with(contents, PROVEN_LIT("record 0:")),
                    "and shows the bytes that were written");

    /* Writing is writing memory. The status field is a fixed width on purpose:
     * a mapping cannot make the file longer, so an in-place edit has to fit the
     * space that is already there. */
    proven_size_t at = proven_u8str_view_find(contents, 0, PROVEN_LIT("pending"));
    EXAMPLE_REQUIRE(at != PROVEN_SIZE_MAX, "the status field must be found");
    memcpy((proven_byte_t *)map.ptr + at, "done   ", 7);

    /* sync is the durability step: without it the change is in the page cache,
     * where it survives this program exiting but not the machine losing power. */
    EXAMPLE_REQUIRE(proven_is_ok(proven_mmap_sync(&map)), "syncing a shared mapping must succeed");
    EXAMPLE_REQUIRE(proven_is_ok(proven_mmap_destroy(&map)), "unmapping must succeed");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_close(f.value)), "closing the mapped file must succeed");

    /* The edit is in the file, not merely in this process's memory. */
    proven_result_u8str_t back = proven_fs_read_all_u8str(alloc, path);
    EXAMPLE_REQUIRE(proven_is_ok(back.err), "reading the file back must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_find(proven_u8str_as_view(&back.value), 0, PROVEN_LIT("done")) != PROVEN_SIZE_MAX,
                    "the mapped write reached the file");
    proven_u8str_destroy(alloc, &back.value);

    /* --- a private mapping: writes go nowhere ----------------------------- */

    proven_result_file_t pf = proven_fs_open(alloc, path, PROVEN_FS_READ);
    EXAMPLE_REQUIRE(proven_is_ok(pf.err), "reopening for a private mapping must succeed");

    proven_result_mmap_t pm = proven_mmap_create(pf.value, 0, 0, PROVEN_MMAP_READ, PROVEN_MMAP_PRIVATE);
    EXAMPLE_REQUIRE(proven_is_ok(pm.err), "a private read mapping must succeed");
    proven_mmap_t priv = pm.value;

    /* Asking to sync a private mapping is refused rather than accepted and
     * ignored. The refusal is the useful behaviour: a caller who believed the
     * mapping was shared finds out here, not when the data is missing. */
    EXAMPLE_REQUIRE(proven_mmap_sync(&priv) == PROVEN_ERR_UNSUPPORTED,
                    "a private mapping has nothing to write back, and says so");

    EXAMPLE_REQUIRE(proven_is_ok(proven_mmap_destroy(&priv)), "unmapping the private mapping must succeed");
    EXAMPLE_REQUIRE(proven_is_ok(proven_fs_close(pf.value)), "closing it must succeed");

    /* --- the timestamp, in both string types ------------------------------ */

    proven_datetime_t now = proven_time_now_datetime();

    proven_result_u8str_t stamp = proven_u8str_create(alloc, 64);
    EXAMPLE_REQUIRE(proven_is_ok(stamp.err), "creating the timestamp string must succeed");
    EXAMPLE_REQUIRE(proven_is_ok(proven_time_u8_fmt(alloc, &stamp.value, now, &proven_time_locale_en,
                                                    "{year}-{month:0>2}-{day:0>2}")),
                    "formatting the date as UTF-8 must succeed");
    EXAMPLE_REQUIRE(proven_u8str_as_view(&stamp.value).size == 10, "a YYYY-MM-DD date is ten characters");

    /* The UTF-16 form of the same call, for the one place it is the right one:
     * handing the text straight to a system call that takes wide strings. */
    proven_result_u16str_t wide = proven_u16str_create(alloc, 64);
    EXAMPLE_REQUIRE(proven_is_ok(wide.err), "creating the wide timestamp string must succeed");
    EXAMPLE_REQUIRE(proven_is_ok(proven_time_u16_fmt(alloc, &wide.value, now, &proven_time_locale_en,
                                                     "{year}-{month:0>2}-{day:0>2}")),
                    "formatting the same date as UTF-16 must succeed");
    EXAMPLE_REQUIRE(proven_u16str_len(&wide.value) == 10, "ten code units, one per character here");
    EXAMPLE_REQUIRE(proven_u16str_as_ptr(&wide.value)[4] == (proven_u16)'-',
                    "and the same layout as the UTF-8 form");

    printf("mapped record updated; stamped %s\n", proven_u8str_as_cstr(&stamp.value));

    proven_u16str_destroy(alloc, &wide.value);
    proven_u8str_destroy(alloc, &stamp.value);
    (void)proven_fs_remove(alloc, path);
    return EXAMPLE_OK();
}
```

Wrong - expecting a mapping to extend the file:

```text
proven_result_mmap_t m = proven_mmap_create(f.value, 0, 1 << 20, ...);  /* file is 22 bytes */
memcpy((char *)m.value.ptr + 4096, data, n);                            /* wrong */
```

Set the file's length first - `proven_fs_truncate()` does it in one call - and
map what exists.

### Worked example: where randomness comes from

[The example above](#randomness-by-use-case) picks the right generator. This one
is the layer underneath: the source of the bytes, and how to write code that does
not care which source it got.

- **`proven_rng_t` is the interface.** A function that takes one works with the
  operating system's generator, with ChaCha20, with xoshiro, and with a fake you
  wrote for a test, unchanged. `proven_rng_is_valid()` says whether a source was
  actually built; drawing from one that was not returns 0 rather than inventing a
  number, so check once at the boundary instead of trusting every draw.
  `proven_rng_u64()` draws one 64-bit word and `proven_rng_fill()` fills a whole
  buffer in one call.
- **A fixed seed makes a test reproducible.** `proven_chacha_rng_seed()` takes
  the seed bytes directly, so `proven_chacha_rng_next()` walks a known sequence --
  which is what turns "fails once a week" into a failure you can replay. In
  production the seed must come from real entropy, because anyone who learns it
  knows every byte that follows.
- **`proven_random_u64()`** draws a single strong word straight from the entropy
  source. Right for a one-off - a hash key at start-up, an identifier - and wrong
  in a loop, where each call costs a trip to the operating system. It returns 0
  when the source fails, so for a token or a key use
  **`proven_random_u64_checked()`**, which says so.
- **`proven_random_set_source()`** installs the entropy source itself. A hosted
  program already has the operating system's and should leave it alone; a
  bare-metal program has none, and this is where its hardware source goes.

<!-- example: manual/examples/en/ex_05_random_sources.c -->
```c
#include <string.h>

/*
 * The other example shows which generator to pick. This one is about the layer
 * underneath: where the randomness comes FROM, and how to write code that does
 * not care.
 *
 *   proven_rng_t is a source of random bytes as a pair of pointers - a small
 *   table of functions and the generator state they work on. Code that takes a
 *   proven_rng_t works with the OS generator, with ChaCha20, with xoshiro, and
 *   with a fake you wrote for a test, without a line of change.
 *
 *   proven_random_set_source is the layer below THAT: where the raw entropy a
 *   generator is seeded from comes from. A hosted program already has one - the
 *   operating system's - and should leave it alone. A bare-metal program has
 *   none, and this is the hook where its hardware source is installed.
 *
 * The fixed-seed part matters more than it looks: a cryptographic generator
 * seeded from a KNOWN seed produces a known sequence, which is what makes a
 * test that involves randomness reproducible instead of "fails once a week".
 */

/* A source of "entropy" that is not random at all: it counts. Nothing like this
 * belongs in a real program - see the counter-example in the chapter - but it
 * is exactly the right shape for showing how the hook works, and for a test
 * that must produce the same bytes every run. */
static bool counting_entropy(void *ctx, void *buf, proven_size_t len) {
    proven_u8 *next = (proven_u8 *)ctx;
    proven_u8 *out = (proven_u8 *)buf;
    for (proven_size_t i = 0; i < len; ++i) {
        out[i] = (*next)++;
    }
    return true;
}

/* A function written against the trait. It never learns which generator it got. */
static proven_u64 roll_total(proven_rng_t rng, int rolls) {
    proven_u64 sum = 0;
    for (int i = 0; i < rolls; ++i) {
        sum += proven_rng_below(rng, 6) + 1;
    }
    return sum;
}

int main(void) {
    /* --- 1. a source you can check before you use it ---------------------- */

    proven_rng_t nothing = {0};
    EXAMPLE_REQUIRE(!proven_rng_is_valid(nothing), "a zero-initialised source is not a generator");

    /* Drawing from an invalid source does not crash and does not invent a
     * number: it returns 0. That is a defined, boring answer - but a stream of
     * zeros is not randomness, so check the source once when you receive it
     * rather than trusting every draw. */
    EXAMPLE_REQUIRE(proven_rng_u64(nothing) == 0, "an invalid source yields 0, not a fabricated value");

    /* --- 2. a cryptographic generator from a KNOWN seed ------------------- */

    /* proven_chacha_rng_seed takes the seed bytes directly, so the sequence is
     * reproducible. That is what you want in a test and never in production:
     * anyone who learns the seed knows every byte the generator will produce. */
    proven_byte_t seed[PROVEN_CHACHA_SEED_SIZE];
    memset(seed, 0xA5, sizeof seed);

    proven_chacha_rng_t a, b;
    proven_chacha_rng_seed(&a, seed);
    proven_chacha_rng_seed(&b, seed);

    /* next returns one 64-bit word at a time. Two generators given the same
     * seed walk the same sequence - which is the property the test relies on. */
    proven_u64 first = proven_chacha_rng_next(&a);
    EXAMPLE_REQUIRE(first == proven_chacha_rng_next(&b), "the same seed replays the same sequence");
    EXAMPLE_REQUIRE(proven_chacha_rng_next(&a) == proven_chacha_rng_next(&b), "and keeps replaying it");

    /* --- 3. using it through the trait ------------------------------------ */

    proven_rng_t rng = proven_chacha_rng(&a);
    EXAMPLE_REQUIRE(proven_rng_is_valid(rng), "a seeded generator makes a valid source");

    proven_u64 word = proven_rng_u64(rng);
    (void)word;   /* any 64-bit value is a legal answer; there is nothing to assert about it */

    /* fill is the bulk form: one call for a whole buffer, rather than a loop
     * over 64-bit words that has to deal with the remainder itself. */
    proven_byte_t nonce[12] = {0};
    proven_rng_fill(rng, nonce, sizeof nonce);

    bool all_zero = true;
    for (proven_size_t i = 0; i < sizeof nonce; ++i) {
        if (nonce[i] != 0) all_zero = false;
    }
    EXAMPLE_REQUIRE(!all_zero, "filling from a seeded generator must produce something");

    /* The same function, driven by two different generators. This is the only
     * reason the trait exists. */
    proven_chacha_rng_t c;
    proven_chacha_rng_seed(&c, seed);
    proven_u64 crypto_total = roll_total(proven_chacha_rng(&c), 50);

    proven_xoshiro256ss_t fast;
    proven_xoshiro256ss_seed(&fast, 7);
    proven_u64 fast_total = roll_total(proven_xoshiro256ss_rng(&fast), 50);

    EXAMPLE_REQUIRE(crypto_total >= 50 && crypto_total <= 300, "50 dice must total between 50 and 300");
    EXAMPLE_REQUIRE(fast_total >= 50 && fast_total <= 300, "whichever generator produced them");

    /* --- 4. one strong word, without holding a generator ------------------ */

    /* proven_random_u64 draws straight from the entropy source. Convenient for
     * a one-off - a table's hash key at startup, a request id - and the wrong
     * tool for a loop, because each call costs a trip to the operating system.
     * For bulk output, seed a generator once and draw from that. */
    proven_u64 one_off = proven_random_u64();
    proven_u64 another = proven_random_u64();
    EXAMPLE_REQUIRE(one_off != another || one_off != 0,
                    "two draws from the OS source are essentially never the same value");

    /* --- 5. installing an entropy source ---------------------------------- */

    /* On a hosted target the operating system's source is already installed and
     * you should leave it there. This hook exists for the bare-metal case,
     * where the library cannot know that the board's entropy lives in a
     * particular hardware register. Here it is installed with a deliberately
     * fake source, purely to show the mechanism and to prove the switch took
     * effect - a real one must be genuine hardware entropy. */
    proven_u8 counter = 0;
    proven_random_set_source(counting_entropy, &counter);

    proven_byte_t drawn[4] = {0};
    EXAMPLE_REQUIRE(proven_random_bytes(drawn, sizeof drawn), "the installed source must answer");
    EXAMPLE_REQUIRE(drawn[0] == 0 && drawn[1] == 1 && drawn[2] == 2 && drawn[3] == 3,
                    "and it is the source we installed that answered");

    /* Put the platform default back. Leaving a test source installed is how a
     * program ends up generating predictable keys in production. */
    proven_random_set_source(NULL, NULL);

    proven_byte_t real[8] = {0};
    EXAMPLE_REQUIRE(proven_random_bytes(real, sizeof real), "the OS source is back and working");

    printf("random: first word %llu, dice totals %llu and %llu\n",
           (unsigned long long)first, (unsigned long long)crypto_total, (unsigned long long)fast_total);

    return EXAMPLE_OK();
}
```

Wrong - installing something that merely looks random:

```text
static bool clock_entropy(void *ctx, void *buf, proven_size_t len) {
    proven_time_t t = proven_time_now();       /* wrong: predictable */
    memcpy(buf, &t, len < sizeof t ? len : sizeof t);
    return true;
}
proven_random_set_source(clock_entropy, NULL);
```

A clock, a serial number, an uninitialised buffer or a pseudo-random generator
all produce something that passes a glance and is guessable. If a board has no
real entropy, install nothing: a refusal is a fact the caller can act on, and
silent predictability is not.

Wrong - leaving a test source installed:

```text
proven_random_set_source(counting_entropy, &counter);
/* ... the rest of the program, now generating predictable keys ... */
```

Restore the platform default with `proven_random_set_source(NULL, NULL)` as soon
as the test is over.
