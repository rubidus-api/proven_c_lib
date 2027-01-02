# Changelog

All notable changes to this project will be documented in this file.

The format follows Keep a Changelog:

- keep the log human-curated
- order entries chronologically with the newest first
- group notable changes by release or by `Unreleased`
- use the standard sections `Added`, `Changed`, `Deprecated`, `Removed`,
  `Fixed`, and `Security` when they apply
- avoid dumping raw commit history into the file

Versions are semantic - `MAJOR.MINOR.PATCH` - from v0.0.1 (2026-09-04), and a release
section is `## [x.y.z] - YYYY-MM-DD`. The entries below v0.0.1 carry the date-based
numbers those releases were published under (`proven_c_lib-v26.MM.DDx`) and are left as
written; their tags still exist.

## [Unreleased]

## [0.156.0] - 2027-01-03

Reads of a proven_db server that do not wait for the disk, and several commits with one sync.

### Added

- proven_db: `PROVEN_TDB_READ_KEPT`, a read that a server (`tdb_server.h`) answers while the disk is at work, from the
  tables as they are on the disk. It sees all that was answered before it was handed in. From the first one on the
  server has a second thread, for the syncs. Manual chapter 20, section 7.

### Changed

- proven_db: with `PROVEN_TDB_FULL`, transactions that write and wait one right behind another in a server share one
  sync, and `PROVEN_ERR_IO` if it fails. `kept` in `proven_tdb_status_t`, and `replayed` and `dropped` in
  `proven_tdb_open_info_t`, count such a group as one. The files are as before.

## [0.155.0] - 2027-01-02

One text put in the place of another within a proven_db column.

### Added

- proven_db: `proven_tdb_replace_text` puts one text in the place of another within a TEXT column, in every row that
  meets the conditions, in all or in none, and tells in how many places. A unique column refuses it only when two
  rows would be equal at the end. Manual chapter 20, section 4.

## [0.154.1] - 2027-01-01

A proven_db text search that stays fast after cells were changed.

### Changed

- proven_db: a `PROVEN_TDB_CONTAINS` search stays fast after cells of its column were changed. It compared row by row from
  the first change until the column's bytes were next written together; now only the changed rows are compared one by one.
  At 100,000 rows with one cell changed a search takes about 1 ms instead of 6 to 7 ms. The cost is one bit of memory a row,
  from the first change on. Answers, their order, the API and the files are as before.

## [0.154.0] - 2026-12-29

One proven_db database for many threads, a fairer event-driven HTTP server and client, a faster Zstandard encoder.

### Added

- `tdb_server.h` in proven_db (RFC-0074 phase 4): one database for many threads. `proven_tdb_server_start` gives a
  database to a thread of its own, which runs the transactions other threads hand in, one at a time and in order.
  `proven_tdb_server_run` waits for the answer; `proven_tdb_submit` returns at once, and the answer comes by a ticket
  (`proven_tdb_wait` with a deadline, `proven_tdb_done`, `proven_tdb_cancel`) or by a callback, which an event loop
  posts to itself. The number of requests held is bounded. While a server has the database, calls on it from other
  threads are `PROVEN_ERR_INVALID_STATE`. Manual chapter 20, section 7.

### Changed

- The Zstandard encoder is faster with the same output: levels 7 to 9 take 22 to 35 % less time on sources, text and a
  binary, level 6 4 to 11 %. Its tables are now asked of the allocator with an alignment of 64 bytes instead of 16.

### Fixed

- The event-driven HTTP server and client: one connection could keep the loop to itself. A response body written in
  pieces (HTTP/1.1 and HTTP/2) or an HTTP/1.1 request body, to a peer that read as fast as it was written, took up to
  40-60 MiB (the server) and 16 MiB (the client) in one round of the loop, on Linux as on Windows, while the
  other connections, timers and accepts waited. A connection now writes about 1 MiB a round and goes on in the next;
  `proven_http_stream_write` and `proven_http_event_request_write` take nothing more until `on_writable`, as when
  the output is full.

## [0.153.0] - 2026-12-29

A new library, proven_db: small typed tables in memory and in files, changed by transactions.

### Added

- **proven_db** (`db/`, RFC-0074 phases 1 to 3): small typed tables held in memory and changed only by transactions
  (`proven/tdb.h`). A transaction is a function: `PROVEN_OK` keeps what it did, any other answer undoes it. Rows keep
  their numbers; searches take conditions (comparison, range, prefix, contained text, NULL), a count, one row or a
  sorted answer (the first few rows of one cost a pass, not a sort); columns may be hash-indexed or unique; a column
  can be added to a table with rows.
  `proven_tdb_open` keeps them in files: a transaction is in the log, and with `PROVEN_TDB_FULL` on the disk, before
  it is answered. Opening after a crash gives the first k transactions, whole and in order; a file that cannot is
  `PROVEN_ERR_CORRUPT` and is left as it was. Checkpoints, `PROVEN_TDB_RELAXED`, one opener at a time, and
  `proven_tdb_backup`. Tested on a played disk that loses what was not synced, not by cutting a real machine's power;
  file renames on Windows 11 were checked by hard resets of a virtual machine.
  `proven_tdb_export` writes all tables as JSON Lines and `proven_tdb_import` takes such a text back, into an empty
  database or merged into one with tables (four modes for a number that is used), all of it or nothing. It uses
  proven_float for its numbers. Manual chapter 20.
- `PROVEN_ERR_CORRUPT` (`types.h`): a file of the library's own is damaged. `PROVEN_ERR_LAST` moves to it.

### Fixed

- `proven_fs_write_file_durable` on Windows: the new file could be gone after a power cut, and the old one back, although
  the call had answered `PROVEN_OK`. A directory cannot be flushed there, and the step was skipped (as documented). The
  renamed file is now flushed, which on NTFS puts the rename on the disk. If that fails, the call says so.

## [0.152.1] - 2026-12-28

What the review of v0.152.0 had left to read, fuzz targets for five more parts, and the repair of what they found.

### Changed

- `proven_zstd_encoder_create` and `proven_zstd_encode_all` refuse a dictionary of more than 1 GiB
  (`PROVEN_ERR_INVALID_ARG`). The encoder's positions are 32 bits, and with a dictionary of a few gibibytes they
  would have wrapped.
- `proven_path_join` refuses a join whose result `proven_path_classify` calls invalid (`PROVEN_ERR_INVALID_ARG`), such as
  `\\?\UNC\` and `server`, a server without its share. It gave that path.

### Fixed

- `proven_luapat_find`, `_iter_next`, `_gsub` and `_gsub_fn`: an empty subject given as a view without a pointer
  was "no match" even to a pattern that matches nothing. It now answers as `""` does. The pointer arithmetic on the
  null pointer was undefined behaviour.
- The Zstandard encoder at levels 16 and up read one element past a table of prices when a full 128 KiB block was
  literals to its very end. The value was used only to compare two ways of writing the block; the frames decoded.

### Security

- RSA key generation wipes what its primality test worked in: the primes it chose stayed on the stack. An EC private
  key refused for its range is wiped as an accepted one is.

## [0.152.0] - 2026-12-27

A review of the whole library (its hand-written code, in parts) and the repair of what it found.

### Changed

- A file opened with `proven_fs_open` is close-on-exec on POSIX: a child process no longer inherits it, as it never
  did on Windows. A program that hands an open file to a child by its descriptor must clear the flag itself.
- `proven_fs_copy_file` and the tree copies and moves between volumes answer `PROVEN_ERR_INVALID_STATE` for a FIFO or
  another source that is no regular file, where opening a FIFO used to wait for a writer.
- `proven_path_normalize` under Windows rules keeps `./` in front of a relative path whose next name would read as a
  drive: `x/../C:/y` is now `./C:/y`, not `C:/y`.
- `proven_fs_dir_open` tells why it failed: `PROVEN_ERR_NOT_FOUND`, `PROVEN_ERR_PERMISSION`, `PROVEN_ERR_INVALID_STATE` when
  it is not a directory, `PROVEN_ERR_IO` otherwise; it used to be NOT_FOUND whatever the reason. `proven_fs_list`, which used
  to say IO, and the start of `proven_fs_walk_open` say the same.
- A child that this process may not kill (a set-uid program that changed its user) is waited for 2 seconds at most, where
  `proven_proc_close` and `proven_proc_run` used to wait until it ended by itself. It is left running, and `proven_proc_run`
  answers `PROVEN_ERR_TIMEOUT`.
- An HTTP/3 datagram with an ECN mark also carries the DSCP set with `proven_net_udp_set_dscp` on POSIX; it went out as 0.
- `max_steps` of the Lua patterns (`luapat.h`) counts the bytes that `%b` and a back reference read, one step for 16.
- The platform layer has two more source files: `fs/platform/proven_sys_fs_win.c`, the Windows half of
  `proven_sys_fs.c`, and `net/platform/proven_sys_net_port.c`, the completion ports of `proven_sys_net.c`. A build that
  lists its source files needs both; one that uses wildcards does not change.

### Fixed

- `proven_fs_scope_open_file` with TRUNC emptied a file that the owner-only rule then refused. With CREATE under that
  rule it made the file with the umask's mode, refused it and left it there; it is now made owner-only.
- `proven_fs_scope_stat`, `proven_fs_canonical` and the sandbox calls waited for ever on a FIFO without a writer.
- `proven_fs_copy` set the permission bits of whatever it wrote to: run as root with `/dev/null` as `dest`, it changed
  the device's. It also emptied `dest` before it had its buffer, and so lost it when memory was short.
- `proven_path_relative` from `.` answered one `..` too many. `proven_path_safe_name` cut a name over 512 bytes inside
  a UTF-8 character and lost its extension, and let a cut end in a space or make a device name; `CONIN$`, `CONOUT$`
  and `COM`/`LPT` with a superscript digit now count as device names.
- An atomic write whose name is long and not ASCII failed on Windows: its staging name was cut inside a character.
- A subtree watch on Linux held one descriptor for each directory of a level, and past the limit left the rest out
  without a word. It now holds one at a time. Out of memory in a rename under it is reported as an overflow.
- Windows: a deep directory could not be watched; a directory link opened under a handle with links followed was the link itself;
  a sandbox deny rule did not know a file by its identity when the file could not be opened for reading.
- On 32-bit systems whose C library has a 32-bit `off_t`, positions past 2 GiB in a file named another place. The library
  asks for the 64-bit one, and refuses a position it cannot hold.
- A regular expression with very many characters in one class compiled in quadratic time: 21,800 took 163 milliseconds and take
  2.2. `(.*)%1x` as a Lua pattern on 128 KiB of one letter took 16.6 seconds to reach the default step limit and takes 0.1.
- Formatting a string view with a null pointer, a size and a precision read through the pointer; it is
  `PROVEN_ERR_INVALID_ARG`, as without a precision.
- The event loop on io_uring: a wake-up or a cancel that found the submission queue full was lost, and is tried again.
  A directory watch the loop could not arm again now makes one more `ready` call, so that reading it tells the error.
- `proven_proc_spawn` tells an out-of-memory from a bad argument or an unusable current directory. `proven_time_sleep`
  no longer repeats for ever when the system refuses the sleep. Two very long HTTP/3 client timeouts no longer add up to a short one.

### Security

- `proven_fs_sandbox_deny` did nothing for a path that was not there yet when the path was relative or went through a
  linked directory: once made, the file was allowed. Such a path is now resolved as a candidate is.

## [0.151.1] - 2026-12-27

### Changed

- The HPACK encoder no longer puts a `:path` in its table when it is neither the connection's first nor the same as
  the one before it. A client that asks for a new path each time had its own `user-agent`, `accept` and the rest
  pushed out of the table and sent whole again: on twelve browser-like fields a head took 1.15 microseconds to
  encode and takes 0.36. A path that repeats is still sent as one table reference.
- `proven_fs_rename_at` without `replace`, and with it `proven_fs_copy_file`, `proven_fs_move` and the calls built on
  them, work on a POSIX file system that has no rename refusing a taken name: a file or a link gets the new name as
  a second hard link, refused by the system when the name is taken, and then loses the old one. They were
  `PROVEN_ERR_UNSUPPORTED` there. A directory still is.
- The Zstandard encoder's inlining is the compiler's choice under a sanitizer. Forced, GCC 14 took minutes over
  `codec/src/zstd_encode.c` at `-O1` with ASan and UBSan. GCC does not say when UBSan is on alone:
  `-DPROVEN_ZSTD_NO_FORCED_INLINE` does the same there. Code built without a sanitizer is unchanged.

## [0.151.0] - 2026-12-26

### Added

- HTTP priorities (RFC 9218) in the event-driven server, over HTTP/2 and HTTP/3: the request's `Priority` field and the
  client's PRIORITY_UPDATE frames order the responses on a connection. `proven_http_stream_priority` reads what
  a response is sent with, `proven_http_stream_set_priority` lets the handler choose, and `no_priorities` in the
  server's configuration gives every response an equal turn, as before. `h2.h` names the frame and the setting
  (`PROVEN_H2_PRIORITY_UPDATE`, `PROVEN_H2_SETTINGS_NO_RFC7540_PRIORITIES`).

### Changed

- SHA-256 runs on the processor's SHA instructions where it has them, on x86 and AArch64: 5.5 times as fast on a
  Ryzen 9 5900XT (16 KiB in 7.5 microseconds instead of 41). HMAC, HKDF and PBKDF2 with SHA-256, TLS and certificate
  checks gain with it. A build that lists its source files needs the new `crypto/platform/proven_sys_sha.c`.
- AES-GCM on x86-64 does two blocks to a register where the processor has VAES and VPCLMULQDQ, on messages of 256
  bytes and more: 16 KiB with a 128-bit key in 2.1 microseconds instead of 3.5 on the same machine.
- P-256 and X25519 have their field in assembly on x86-64, used where the processor has BMI2 and ADX. With the gains of
  the C code further down, on the same machine and with GCC 14: a P-256 key pair in 15 microseconds instead of 49, an ECDSA signature
  in 24 instead of 68, a shared secret in 54 instead of 131, a verification in 60 instead of 113; an X25519 shared
  secret in 28 instead of 39. The results are the same bytes.
- RSA signatures, and Diffie-Hellman over the finite-field groups, have their products whole in assembly on the same
  processors: with GCC 14 an RSA-2048 signature in 0.44 milliseconds instead of 0.69, a 3072-bit one in 1.4 instead of
  2.0, a 4096-bit one in 3.2 instead of 4.7. The results are the same bytes.
- **The library has three assembly files now**, `crypto/platform/proven_sys_p256_x86_64.S`, `proven_sys_25519_x86_64.S` and
  `proven_sys_mp_x86_64.S`, which GCC and Clang take like C files, on Linux, macOS and Windows. `./nob` and
  `scripts/build-modules.sh` build them. A build of your own that compiles the C files alone still works, on the C code; to have the assembly, compile the
  three files too and define `PROVEN_CRYPTO_ASM` as 1 for the C files. **Without them RSA is slower than in v0.150.0** on
  a processor with BMI2 and ADX, a 2048-bit signature 0.84 milliseconds instead of 0.69: the inline assembly that was in
  `proven_sys_mp.c` is gone.
- P-256 is faster on every platform with 64-bit limbs, without the assembly too. On the same machine, built with GCC 14: a key
  pair in 24 microseconds instead of 49, an ECDSA signature in 32 instead of 68, a shared secret in 94 instead of 131, a
  verification in 91 instead of 113. RSA-2048 verification takes 18 instead of 27. The results are the same bytes.
- The constant table behind P-256's key pairs and signatures is 8 KiB instead of 1. A build of the library may choose
  another: `-DPROVEN_CRYPTO_P256_TABLE=PROVEN_CRYPTO_P256_TABLE_LARGE` takes 148 KiB (with the assembly a key pair in
  12 microseconds instead of 15, a signature in 21 instead of 24), and `PROVEN_CRYPTO_P256_TABLE_SMALL` 1 KiB, as
  before (27 and 36).
- An HTTP/2 connection of the event-driven server asks Linux and macOS to take no more than about 128 KiB of
  output that cannot be sent yet (`TCP_NOTSENT_LOWAT`), so that an urgent response does not wait behind a
  megabyte already given to the socket: at 10 MB/s, 30 ms instead of 115 for one of 20 KiB beside ten of 1 MiB.
  Not with `no_priorities`; Windows has no such option.
- **The order of responses on one HTTP/2 or HTTP/3 connection.** A client that says nothing of priorities used to have
  its responses sent by turns; now they go one after another in the order asked for, RFC 9218's default, so a
  long response holds up those asked for after it. Mark such a response incremental
  (`proven_http_stream_set_priority`), or set `no_priorities`, to have the turns back.
- Over HTTP/3 a PRIORITY_UPDATE frame that breaks RFC 9218's rules (naming what is not a request stream, or a
  stream not granted yet; cut short; sent to a client or on a request stream) ends the connection with that
  RFC's error. It used to be skipped as an unknown frame.
- Responses that share an HTTP/2 connection by turns, `no_priorities` included, have turns of 64 KiB, not of however
  much there was room for: one cut short by a full socket goes on, so those alike end within a turn of each other.
- An HTTP/2 client connection that receives a PRIORITY_UPDATE frame, and either end that receives
  SETTINGS_NO_RFC7540_PRIORITIES with a value above 1, ends the connection with PROTOCOL_ERROR (RFC 9218).
- Collation (`proven_locale`) reads the canonical classes and decompositions of `proven_base` instead of a copy
  of its own; every result is the same. A program that sorts by a locale is about 37 KB smaller on x86-64.
- The manual's web pages carry the home button as a link, so it is there without JavaScript too.

### Fixed

- **QUIC: a stream the reader stopped leaked the connection's window.** What arrived of it after
  STOP_SENDING, and what the RESET_STREAM's final size named, was never given back to the connection's
  receive window (RFC 9000 sections 4.1 and 4.5). A long-lived HTTP/3 client connection on which responses are
  given up half way, or a server that answers before an upload has all arrived, received less and less and in
  the end nothing. The bytes are given back as they come, and the stream is kept until its final size is known.
- `./nob build` in a fresh clone of the public repository stopped at a documentation check: the README's table of
  libraries had the number of headers wrong for `proven_fs` and `proven_net`. The release archive was not affected.

## [0.150.0] - 2026-12-25

### Added

- `opaque.h` (proven_crypto): OPAQUE (RFC 9807), a password login in which the server never sees the
  password, with ristretto255-SHA512, HKDF- and HMAC-SHA-512 and 3DH. `proven_opaque_register_*` and
  `proven_opaque_login_*` make and take the messages; `proven_opaque_server_t` holds the server's secrets,
  with a fake record that answers for accounts that do not exist; the stretching function is the
  application's, with `proven_opaque_ksf_argon2id` ready made and no default. On the server a login has
  succeeded only when `proven_opaque_login_check` says so. Freestanding, no allocation of its own. Tested
  against RFC 9807's vectors and against opaque-ke 4.0.1 in both roles. Not audited (RFC-0085).
- Manual chapter 14: a password login tied to its TLS connection, with `proven_tls_export`'s bytes as OPAQUE's
  context, and a compiled example in which a relay between two connections is refused. `test_unit_tls` checks
  the same, a resumed connection included. No library change.

## [0.149.0] - 2026-12-24

### Added

- `proven_fs_copy_each` and `proven_fs_move_each` (`proven/fs_ops.h`): many files, directories and links
  into one directory, going on past a failure. Each item gets a `proven_fs_each_t`: its error, whether it was
  skipped, and its receipt with the name it got. `proven_fs_each_release` releases them. `CLASH_OVERWRITE`
  never replaces what an earlier item of the same call put there, and a move never merges directories (RFC-0086).
- `proven_fs_op_opts_t.item`: called before each item of those two calls with its index; `progress` counts
  the bytes of the whole call.
- `PROVEN_FS_LINKS_COPY_OR_SKIP`: a link in a copied tree is made again where the system allows it, else left
  out and counted in the receipt's new `links_left_out` (and in its log line when not 0).
- `PROVEN_FS_DIR_OPT_SKIP_BAD_NAMES`: `proven_fs_listing_read` and its forms leave out an entry whose name is
  not text and count it in the listing's new `bad_names`, instead of failing the whole call. Not in
  `PROVEN_FS_DIR_OPT_ALL`.

### Changed

- The new members of `proven_fs_op_opts_t`, `proven_fs_op_record_t` and `proven_fs_listing_t` are at the end;
  code that uses these structures has to be compiled again.
- `proven_fs_copy_tree` of a directory onto itself under `PROVEN_FS_CLASH_RENAME_FREE` makes a copy beside it,
  as `proven_fs_copy_file` does for a file; it was `PROVEN_ERR_INVALID_ARG`.

### Fixed

- Windows: a junction in a tree copied with `PROVEN_FS_LINKS_COPY` is made again as a junction, which needs no
  privilege; it became a symbolic link, and the copy failed without Developer Mode. A link to a directory
  whose target is not there (yet) stays a directory link; it became a file link that did not open.
- `proven_fs_move` of a directory below itself is `PROVEN_ERR_INVALID_ARG`; on Linux it was
  `PROVEN_ERR_UNSUPPORTED`, which reads as "another volume".

## [0.148.0] - 2026-12-24

### Added

- `sha3.h` (proven_crypto): SHA3-224, SHA3-256, SHA3-384 and SHA3-512 (FIPS 202), one-shot
  (`proven_sha3_256`, ...) and incremental (`proven_sha3_init`, `_update`, `_final`), and the
  extendable-output functions SHAKE128 and SHAKE256 (`proven_shake128`, `proven_shake256`;
  `proven_shake_update`, then `proven_shake_squeeze` for as much output as is wanted). Whole-byte
  messages. Freestanding, no allocation. The first part of ML-KEM (RFC-0084); not in
  `proven_hmac_hash_t`. Tested against NIST's ACVP vectors.
- `mlkem.h` (proven_crypto): ML-KEM-512, ML-KEM-768 and ML-KEM-1024 (FIPS 203), a key exchange that
  a quantum computer is not known to break: `proven_mlkem_keygen`, `proven_mlkem_keygen_from_seed`,
  `proven_mlkem_encaps`, `proven_mlkem_decaps`. A changed ciphertext is not an error: it gives
  another secret (FIPS 203's implicit rejection). Every input check of FIPS 203 section 7 is made
  inside. Freestanding, no allocation, about 12 KiB of stack; constant time, and no division.
  Tested against ACVP, Wycheproof and CCTV vectors and against OpenSSL 3.5. Not audited: use it
  beside X25519.
- TLS 1.3 and QUIC take the hybrid key-exchange group X25519MLKEM768 (RFC 10024), in both roles:
  X25519 and ML-KEM-768 together, so that traffic recorded now stays closed to a later quantum
  computer (RFC-0084). `proven_tls_options_t` gains `groups` and `group_count` at its end, the groups
  this side takes in order of preference (`PROVEN_TLS_GROUP_X25519MLKEM768`, `_X25519`, `_P256`); the
  hybrid named alone means it or no connection. `proven_tls_group` says what a connection agreed on.
  Checked against OpenSSL 3.5 in both roles, over TLS and in QUIC mode.

### Changed

- **X25519MLKEM768 is the first choice of a TLS configuration that names no groups**, HTTP/1.1, HTTP/2
  and HTTP/3 included; X25519 and P-256 follow, and a peer without it is served as before, with no
  extra round trip. A ClientHello is about 1,220 bytes larger, in QUIC two datagrams where it was one
  (a server that asks for a Retry answers each), and a handshake takes about 12 KiB of stack. For the
  behavior of v0.147.0, set `groups` to X25519 and P-256. A server with that default asks a client
  that lists the group but sent no share for it to send one: one round trip more. Tickets sealed by
  an earlier version were never valid across a restart; a client's saved session still is.
- `LICENSE` and the READMEs write the author's address as "rubidus [at] gmail.com". The licence text is
  unchanged.

### Fixed

- `tests/test_unit_aead_stream` tests what `TEST.md` said it did: swapped and duplicated segments,
  and every STREAM attack on the age format as well as Tink's (RFC-0083). The library's behavior
  is unchanged; every new check passes on v0.147.0's code.
- `TEST.md`: the sub-checks of `test_unit_aead_kex` are under its own entry again, and
  `test_unit_aead_stream` lists its own.
- The Korean manual's chapter 14 gives the TLS 1.2 record limit as 2^24, as the English one does.
- Manual appendix A lists all 2,600 `xcv_`/`XCV_` aliases; 64 were missing (`xcv_proc_*`,
  `xcv_pkcs12_*`, `xcv_spsc_*` and part of `xcv_net_udp_*`).

## [0.147.0] - 2026-12-21

### Added

- Streaming AEAD in `crypto/include/proven/aead_stream.h` (RFC-0069, D-51, D-54): incremental
  and one-shot authenticated encryption for messages of any length over Google Tink
  `AES256-GCM-HKDF-SHA256` (40-byte header, configurable ciphertext segment size 4 KiB to
  16 MiB, default 64 KiB, up to 2^32 segments) and `age-encryption.org/v1` STREAM payload
  (ChaCha20-Poly1305, 16-byte nonce header, fixed 64 KiB chunks, 16- or 32-byte key, empty
  AAD). Pure computation, freestanding, constant-time tag checks, zeroed output on failure,
  and full prefix wipe on `open_all` failure (plus `xcv_` aliases).

## [0.146.0] - 2026-12-21

### Added

- Directory change watching in `fs/include/proven/fs_watch.h` and event-loop integration in
  `net/include/proven/loop_fs_watch.h` (RFC-0070 P3, D-117):
  `proven_fs_watch_open`, `proven_fs_watch_open_ex` (`subtree`, `buffer_bytes` default 65536 /
  min 256, `max_watches`), `proven_fs_watch_next` (borrowed root-relative `/` UTF-8 views),
  `proven_fs_watch_wait` (standalone, including `PROVEN_NO_NET`), `proven_fs_watch_close`,
  `proven_loop_fs_watch_attach`, and `proven_loop_fs_watch_close` (plus `xcv_` aliases).
  Linux uses `inotify` (one watch per subdir without following symlinks; `IN_MODIFY` ->
  `MODIFIED`, `IN_ATTRIB` -> `ATTRIBUTES`; `OVERFLOW` queued on new subdirs) with `SELECTOR`
  (epoll/poll) and `URING` (`IORING_OP_POLL_ADD`). Windows uses `ReadDirectoryChangesW` (armed
  in `open`, bound natively to the loop's IOCP with `CancelIoEx` drain before `closed`; content,
  size, attribute, and security changes report `MODIFIED`). Other targets return
  `PROVEN_ERR_UNSUPPORTED`.

### Fixed

- `proven_fs_rename` on Windows now passes `FILE_FLAG_BACKUP_SEMANTICS` when opening the source
  in `posix_rename_w` (`FileRenameInfoEx`), so renaming directories succeeds on Windows as on
  POSIX instead of failing with `ERROR_ACCESS_DENIED`.

## [0.145.0] - 2026-12-21

### Added

- Local time zone conversion in `time.h` (RFC-0082 phase 1, D-116):
  `proven_time_local_offset_min` and `proven_time_to_local_datetime` (plus `xcv_` aliases).
  Uses `gmtime_r`/`localtime_r` on POSIX (with `time_t` range check and civil-minute offset)
  and `GetTimeZoneInformationForYear`/`SystemTimeToTzSpecificLocalTime` on Windows (full
  1677-2262 range, DST applied). Freestanding builds return `PROVEN_ERR_UNSUPPORTED`.
- Stable sorting in `algorithm.h` (RFC-0082 phase 2, D-116): `proven_compare_ctx_fn_t`,
  `proven_sort_stable` (raw byte view, scratch aligned to `alignof(max_align_t)`), and
  `proven_array_sort_stable` (preserving `proven_array_t` alignment), plus `xcv_` aliases.
  Uses iterative bottom-up merge sort with `n <= 32` stack insertion sort, requires a valid
  `scratch_alloc`, and leaves the input buffer untouched on `PROVEN_ERR_NOMEM`.
- Custom resolver callback and deadline in `http_client.h` (RFC-0082 phase 3, D-116):
  `proven_http_resolve_fn`, `resolve_timeout_ms`, `resolve`, and `resolve_ctx` on
  `proven_http_client_config_t` (applied to HTTP/1.1 origins, proxies, and HTTP/3; no hidden
  threads; `connect_timeout_ms` starts after resolution succeeds).
- Per-exchange and per-stream request body limits (RFC-0082 phase 4, D-116):
  `proven_http_body_set_limit` (`http.h`), `proven_http_exchange_set_body_limit`
  (`http_server.h`), and `proven_http_stream_set_body_limit` (`http_event.h`, HTTP/1.1,
  HTTP/2, and HTTP/3). Tightens (never raises above `cfg.max_body_bytes`), suppresses
  `100 Continue`, and auto-answers 413 if the handler returns without sending a response.

## [0.144.0] - 2026-12-20

### Added

- `proven_array_pop_sized` in `array.h` (and `xcv_array_pop_sized` in `alias_xcv.h`): pops the
  last element only when `arr->elem_size == expected_elem_size`, returning `PROVEN_ERR_INVALID_ARG`
  before mutating length or writing output on mismatch.
- Local network interface enumeration in `net.h` (RFC-0079 phase 2, D-112, D-114):
  `proven_net_interfaces`, `proven_net_interfaces_free`, `proven_net_iface_t`, and
  `PROVEN_NET_IF_UP`, `PROVEN_NET_IF_LOOPBACK`, `PROVEN_NET_IF_BROADCAST`,
  `PROVEN_NET_IF_MULTICAST`. Enumerates IPv4 and IPv6 addresses with NUL-terminated UTF-8 names
  (POSIX system name; Windows friendly name truncated at a UTF-8 code-point boundary), interface
  index, port-zero `addr`/`netmask`/`broadcast`, and IPv6 link-local `scope_id` fallback. Windows
  loads `iphlpapi.dll` lazily via `LoadLibraryW` (no new consumer link flag) and uses the caller
  allocator for the adapter buffer.
- UDP socket options in `net.h` (RFC-0079 phase 1, D-112, D-113, D-114, D-115):
  `proven_net_udp_open_ex` with `PROVEN_NET_UDP_REUSE_ADDR` (and matching `bound` out-parameter),
  `proven_net_udp_set_broadcast`, IPv4/IPv6 multicast `proven_net_udp_join_group`,
  `proven_net_udp_leave_group`, `proven_net_udp_set_multicast_ttl`,
  `proven_net_udp_set_multicast_loop`, `proven_net_udp_set_multicast_iface`,
  `proven_net_udp_set_buffers`, `proven_net_udp_set_dscp`, and `proven_net_udp_clear_dscp`.
  POSIX DSCP uses `IP_TOS` / `IPV6_TCLASS` while preserving ECN bits. Windows loads `qwave.dll`
  lazily via `LoadLibraryW` (no new consumer link flag) for routable unicast destinations (refusing
  loopback, broadcast, and multicast with `PROVEN_ERR_UNSUPPORTED`), falls back to the nearest
  traffic type (`0`, `8`, `40`, `56`, lower on a tie) without elevated rights, and tracks up to
  `PROVEN_NET_UDP_DSCP_MAX` (32) flows inline inside `proven_net_udp_t` with no heap allocation.
- `spsc.h` in proven_base (RFC-0079 phase 3, D-112): a fixed-capacity queue one producer thread
  and one consumer thread share without a lock. `proven_spsc_create` makes it in one allocation
  (capacity rounded up to a power of two, slots aligned as asked); `push` / `push_n` and `pop` /
  `pop_n` copy elements in and out, `PROVEN_ERR_BUSY` when full and `PROVEN_ERR_EOF` when empty,
  never waiting and never allocating; `size_approx` and `capacity` for either thread. The two
  indexes sit on their own cache lines, published with release and read with acquire. Without
  lock-free `size_t` atomics (`PROVEN_SPSC_LOCK_FREE` 0) create answers `PROVEN_ERR_UNSUPPORTED`.

### Changed

- `math.h` / `float_math.h` / `float_ops.h` / `complex.h` / `math_config.h`: documented the
  two-path floating-point exception-flag contract explicitly (the default FPU/instruction path may
  set hardware `<fenv.h>` exception flags as a side effect without modifying `errno` or rounding
  mode; the integer-only path under `PROVEN_FLOAT_SOFT=1` / `PROVEN_FLOAT_MATH_SMALL=1` leaves
  them unchanged; use `float_env.h` for deterministic value-based flags). Added MXCSR and `errno`
  regression checks to `tests/test_unit_float_math.c`.
- Public documentation (`README.md`, `README.ko.md`, `TEST.md`, `docs/why-provenance*.md`):
  synchronized the library count (12 libraries including `proven_fs` and `proven_proc`), public
  header counts, Argon2id / `proven_proc` / `path.h` scope statements, and `TEST.md` policy links;
  added unconditional public relative-link and README library-table checks to
  `scripts/check-docs.py`.

### Fixed

- `PROVEN_ARRAY_POP(arr_ptr, type, out_ptr)` now checks at compile time that `out_ptr` is a
  writable `type *` or a null pointer constant (evaluating arguments once) and checks at run time
  that `arr->elem_size == sizeof(type)` via `proven_array_pop_sized` before modifying `len` or
  writing output.
- `tests/test_portability_nob_std_probe.c` and `nob.c`: isolated temporary wrapper, log, nested
  build root (via `mkdtemp`), and PID-scoped standard-probe files so concurrent builds in one
  checkout do not collide.
- `tests/test_unit_http_client.c` and `tests/test_unit_net_tcp.c`: injected deterministic
  `EAI_NONAME` and `EAI_AGAIN` resolver errors through an internal test hook so unit tests do
  not fail on transient external DNS responses (`PROVEN_ERR_NOT_FOUND` vs `PROVEN_ERR_TIMEOUT`).

## [0.143.0] - 2026-12-19

### Added

- `proc.h`, a new library proven_proc (RFC-0080 phase 1, D-108): child processes.
  `proven_proc_spawn` with stdin, stdout and stderr each the null device, a pipe, this process's
  own, or stderr merged into stdout; a folder; the environment inherited with names set or removed,
  or cleared. `proven_proc_read` reads stdout and stderr in one call, so a child never blocks on
  the pipe not being read; `proven_proc_write_in`, `_close_in`, `_wait` (exited with a code or
  ended by a signal), `_kill`, `_kill_tree`, `_id`, `_close`, all with deadlines on the monotonic
  clock. `proven_proc_run` does it in one call with caps, a deadline, a stop callback and stderr
  line by line.
  The program is looked up on PATH by the library on every system, never in the current folder
  and never through an empty or relative PATH entry; on Windows a `.bat` or `.cmd` is refused
  (run it through `cmd.exe` with `PROVEN_PROC_WIN_RAW_LINE`) and the command line follows the C
  runtime's quoting. The child receives its three streams and no other handle of the process
  (POSIX: close-on-exec pipes, and every other descriptor closed in the child with glibc 2.34 or
  later; Windows: an explicit handle list). `PROVEN_PROC_NEW_GROUP` puts it in a process group or
  a job, so `proven_proc_kill_tree` and `proven_proc_close` end what it started. No signal handler
  is installed; a write to a child that is gone is `PROVEN_ERR_EOF`, not `SIGPIPE`.
- `pkcs12.h` in proven_crypto (RFC-0081, D-110): PKCS #12 key stores. `proven_pkcs12_read` turns a
  ".p12" or ".pfx" from keytool or OpenSSL 3 (Windows' AES export uses the same algorithms, not
  yet tried) into the certificate PEM (the key's own first) and the PKCS #8 key PEM that
  `proven_tls_options_t` takes: PBES2 with PBKDF2
  over HMAC-SHA1/256/384/512 and AES-128/192/256-CBC, the appendix B MAC with SHA-1/256/384/512
  checked before anything is decrypted, DER or BER. A wrong password is `PROVEN_ERR_UNTRUSTED`;
  every refusal also carries a reason (`proven_pkcs12_why_t`). Each iteration count and their sum
  are capped, one key is required unless an alias picks it, a store without a MAC is refused
  unless allowed, and the old 3DES/RC2 forms are refused. `proven_pkcs12_write` writes one as
  keytool does (PBKDF2-HMAC-SHA256, AES-256-CBC, the SHA-256 MAC); keytool and OpenSSL open it.

## [0.142.0] - 2026-12-18

### Added

- `proven_fs_trash_each` (D-106): the trash for every item of a selection, going on past a
  failure, with each item's result; on Windows the paths the shell takes as they are go in one
  shell run instead of one each.
- The freedesktop.org trash at a mount point (D-106): an item on another file system than the
  home trash goes to `$topdir/.Trash/$uid` (an administrator's `.Trash` with the sticky bit, not a
  link) or `$topdir/.Trash-$uid`, each used only when it is the caller's own with no access for
  anyone else; `Path=` is relative to `$topdir`. Before, such an item was `PROVEN_ERR_UNSUPPORTED`.
  Nothing is copied into the home trash.
- A trashed directory gets its line in the trash's `directorysizes` (trash specification 1.0).
- Windows: `proven_fs_trash` takes a path the shell cannot take as it is - `MAX_PATH` or longer, a
  name ending in a dot or a space, a device's name - by its 8.3 name, or after one rename on its
  own volume to the nearest folder above it the shell takes; it is renamed back when the bin
  refuses it. An alternate data stream is `PROVEN_ERR_UNSUPPORTED`. Before, all of these were
  `PROVEN_ERR_UNSUPPORTED`.
- `tests/test_unit_fs_faults`: the file operations and listings under an allocator that refuses
  from the n-th request on, for every n (RFC-0078 section 10).

### Changed

- `proven_fs_stat` of a path with nothing at it (or under a missing directory) is
  `PROVEN_ERR_NOT_FOUND`, as `proven_fs_stat_at` already said; it was `PROVEN_ERR_IO`, which a
  caller could not tell from a failed disk. A caller that read `PROVEN_ERR_IO` as "not there"
  should test for `PROVEN_ERR_NOT_FOUND` (D-107).

### Fixed

- Windows: `proven_fs_copy_file` of a directory is `PROVEN_ERR_INVALID_STATE`, as on POSIX; it was
  `PROVEN_ERR_PERMISSION`, because Windows opens no directory as a file. Found by the first
  Windows run of `tests/test_unit_fs_ops`.
- Windows: a receipt's `dst_path` for a name chosen by `PROVEN_FS_CLASH_RENAME_FREE` (and a
  stranded backup's place) keeps the caller's spelling of the path - `a/f.txt` gives
  `a/f (2).txt`, where it was joined with `\` as `a\f (2).txt`.
- Found by `tests/test_unit_fs_faults`, each when the allocator refuses at one request:
  - `proven_fs_copy_tree` left the part of the copy it had made: its rollback listed the names to
    remove with the allocator that had just refused. A rollback (and a cross-volume move's removal
    of its source) now removes one name at a time without a list when memory is refused.
  - `proven_fs_replace_keeping` could stop after the swap, with the old file under its staging
    name and the call `PROVEN_ERR_NOMEM`: its renames copied the names through the allocator.
    They are built on the stack.
  - `proven_fs_mkdir_all` answered `PROVEN_ERR_EXISTS` for a directory that is there when the
    check that it is one was refused memory; it is now `PROVEN_ERR_NOMEM`.

## [0.141.0] - 2026-12-18

### Added

- Argon2id and BLAKE2b (D-105), for a key made from a password or a password to store:
  - `proven/argon2.h`: Argon2id (RFC 9106, version 0x13), `proven_argon2id` with an optional
    secret and associated data. The memory comes from the caller's allocator, is wiped before it
    is freed, and a refusal is `PROVEN_ERR_NOMEM`. Lanes are computed one after another on the
    calling thread. Parameters are checked against fixed limits (memory up to 4 GiB, passes up to
    1024, lanes up to 16, output 4 to 1024 bytes, salt at least 8 bytes).
  - `proven_argon2id_phc_hash` and `proven_argon2id_phc_verify`: the `$argon2id$v=19$...` string
    the reference implementation and libsodium write, verified in constant time. `verify` takes
    the caller's cap on the cost a stored string may ask for (`PROVEN_ERR_LIMIT` over it, before
    any memory is taken).
  - `blake2.h`: BLAKE2b (RFC 7693), one-shot (`proven_blake2b`) and incremental, 1 to 64 bytes
    out, keyed with up to 64 bytes.
  - Tested against RFC 7693 (Appendix A and the Appendix E self-test), the BLAKE2b reference keyed
    KAT file, RFC 9106 section 5.3, the reference implementation's Argon2id cases, and cases
    computed with OpenSSL's Argon2id.

## [0.140.0] - 2026-12-17

### Changed

- `proven_fs_copy_file` on Windows copies with `CopyFileExW` into its staging name (D-103):
  alternate data streams, such as a download's Mark of the Web, and file attributes now come with
  the copy, and a network share can copy on the server. Staging, clash policies, progress, cancel
  and the receipt are unchanged; where `CopyFileExW` cannot copy, the read/write loop still does.
  `proven_fs_scope_copy_file`, `proven_fs_copy_tree` and `proven_fs_move` keep the loop.
- `proven_fs_trash` on Windows goes through `IFileOperation` instead of `SHFileOperationW`
  (D-103): it never shows a window, and where the shell would delete the item for good instead
  of putting it in the Recycle Bin (a file too large for the bin) the call is
  `PROVEN_ERR_UNSUPPORTED` with the item left in place. Before, Windows asked with a dialog.

## [0.139.0] - 2026-12-17

### Added

- What a WireGuard client needs beside X25519 and ChaCha20-Poly1305 (D-104):
  - `proven/blake2.h`: BLAKE2s (RFC 7693), one-shot (`proven_blake2s`) and incremental
    (`proven_blake2s_init`, `_update`, `_final`), 1 to 32 bytes out, keyed with up to 32 bytes.
  - `PROVEN_HMAC_BLAKE2S`: HMAC, HKDF and PBKDF2 over BLAKE2s-256. WireGuard's Kdf1..Kdf3 are
    `proven_hkdf` with the chaining key as salt and no info. The signing functions of `sign.h`
    refuse it with `PROVEN_ERR_INVALID_ARG`.
  - `proven_xchacha20_poly1305_seal` / `_open` (draft-irtf-cfrg-xchacha-03, 24-byte nonce) and
    `proven_hchacha20`.
  - Tested against RFC 7693 (Appendix B and the Appendix E self-test), the BLAKE2 reference keyed
    KAT file, and the draft's HChaCha20 and AEAD vectors; included in the constant-time
    (Valgrind) check.
- Safe file management (`proven/fs_ops.h`, RFC-0078 phase 4), path forms:
  - `proven_fs_copy_file`: written under a staging sibling and renamed into place only when
    complete, so a failure, a full disk or a cancel from the progress callback
    (`PROVEN_ERR_CANCELLED`) leaves no partial file; the same file or a hard link of it is
    refused before anything is created; mode and modification time kept; `copy_file_range` on
    Linux. Clash policies: fail (decided in the renaming step), skip, overwrite (a read-only
    file only with `PROVEN_FS_OP_OVERWRITE_READONLY`), or a free name (`proven_fs_free_name`,
    `<stem> (2)<ext>`).
  - `proven_fs_copy_tree` (links refused, skipped or copied as links; a destination inside the
    source refused by object identity; what it made rolled back on failure),
    `proven_fs_move` (one rename on a volume; copy, sync and remove across volumes only with
    `PROVEN_FS_OP_ALLOW_CROSS_VOLUME`; a tree holding what cannot be copied, such as a FIFO, is
    refused with its source untouched), `proven_fs_replace_keeping` (`ReplaceFileW` on
    Windows, a hard link and renames on POSIX: the target never goes missing, and a failed swap
    keeps an older backup), and
    `proven_fs_remove_tree` (children first through directory handles, links removed as
    links, read-only entries only with `PROVEN_FS_OP_FORCE_READONLY`, mount points not entered).
  - Headless OS trash: `proven_fs_has_trash`, `proven_fs_trash`, `proven_fs_trash_many` - the
    Recycle Bin of a fixed drive (Windows, shell32 loaded at run time) or the freedesktop.org
    home trash (Trash Specification 1.0); `PROVEN_ERR_UNSUPPORTED` with the item untouched
    where there is none, never a permanent delete in its place.
  - Scoped forms of each call (`proven_fs_scope_copy_file`, `_copy_tree`, `_move`,
    `_replace_keeping`, `_remove_tree`, `_trash`, `_free_name`): paths relative to a
    `proven_fs_scope_t`, resolved under its rules and capabilities, with the refusal in a
    `proven_fs_deny_reason_t`; inside a tree `NO_HARDLINKED_FILES` and `NO_CROSS_MOUNT` hold for
    every entry, and a scoped call makes no link.
  - An operation receipt (`proven_fs_op_record_t`) on every call, with the inverse operation
    when the library knows one, and `proven_fs_op_record_format` /
    `proven_fs_op_record_append_log` for one escaped log line per operation.

## [0.138.0] - 2026-12-16

Windows 11 (x86-64 and i686): the full suite found `fs_scope`'s cross-volume check refusing every
entry on Windows (a 32-bit and a 64-bit volume serial compared); fixed before this release, and the
57 tests it touches run again with 0 FAIL ([TEST.md](TEST.md)).

### Added

- Bulk directory enumeration, OS filesystem discovery, and usage measurement
  (`proven/fs_walk.h`, RFC-0078 phase 3):
  - Single-pass directory entry expansion (`proven_sys_fs_dir_step_ex`,
    `PROVEN_FS_DIR_OPT_*`) exposing `mtime`, `ctime`, `atime`, attributes, cluster
    on-disk bytes, and reliable object IDs without N extra `stat` calls.
  - Non-blocking OS root/drive enumeration (`proven_fs_roots`, probing `GetVolumeInformationW`
    strictly on `DRIVE_FIXED`), standard user/system directories (`proven_fs_known_dir`,
    runtime-loaded `SHGetKnownFolderPath` on Windows), non-blocking remote classification
    (`proven_fs_is_remote`), and lexical absolute path normalization (`proven_fs_absolute`).
  - Zero-per-entry-malloc collections (`proven_fs_listing_read*`, `_read_arena` for O(1)
    arena reset), index permutation sorting and filtering (`proven_fs_listing_sort_indices`,
    `_filter_indices`), scoped O(depth) tree walking (`proven_fs_tree_walk_*`), and
    hardlink-deduplicated subtree usage measurement (`proven_fs_measure_usage*`).

- Path-aliasing defense, canonical object identity, and scoped access confinement
  (`proven/fs_scope.h`, RFC-0078 phase 2):
  - Canonical object IDs (`proven_fs_obj_id_t`, 128-bit NTFS/ReFS `FileIdInfo` on Windows,
    `(dev, ino)` on POSIX, `reliable` flag excluding FAT/exFAT), `proven_fs_obj_id_*`,
    `proven_fs_same_object`, `proven_fs_same_path_object`, `proven_fs_dirh_final_name`, and
    `proven_fs_canonical`.
  - Root-handle capability scopes (`proven_fs_scope_t`, `proven_fs_policy_t`,
    `proven_fs_cap_t`, `proven_fs_rule_flags_t`, `proven_fs_deny_reason_t`): component-wise
    kernel descent refusing symlinks, name-surrogate reparse points (or all reparse points
    by default with opt-in `PROVEN_FS_RULE_ALLOW_NON_LINK_REPARSE`), cross-mount escape,
    `..` escape, multi-hardlink files, ADS `:`, trailing dots/spaces, reserved DOS device
    names, and 8.3/case aliases across `scope_open_file`, `scope_open_dir`, `scope_stat`,
    `scope_mkdir`, `scope_remove`, `scope_rename`, and `scope_chmod`.
  - Multi-root allow/deny sandbox (`proven_fs_sandbox_t`) resolving candidate paths against
    allowed scopes while enforcing object-ID-pinned deny targets.

- Standalone **`proven_fs`** library (`fs/include/proven_fs.h`, `fs/include/proven/fs.h`,
  `fs/include/proven/path.h`, `fs/src/`, `fs/platform/proven_sys_fs.[ch]`) extracted from
  `proven_io` and `platform/`, preserving `#include "proven/fs.h"` and `proven.h`
  umbrella discovery (RFC-0078 phase 1).
- Freestanding cross-platform path and namespace algebra (`proven/path.h`): unifies `/`
  and `\` under Windows rules while keeping `\` literal under POSIX; classifies DOS
  drives (`C:\`, `C:rel`), rooted `\dir`, UNC (`\\server\share`), Win32 device (`\\.\`),
  normalization-skipping extended (`\\?\`, `\\?\UNC\`) paths, and NTFS Alternate Data
  Streams; provides `proven_path_normalize`, `proven_path_join`, `proven_path_relative`,
  `proven_path_dirname`/`basename`/`stem`/`ext`, `proven_path_same_lexical`,
  `proven_path_name_ok`, `proven_path_safe_name`, `proven_path_win_wants_extended`, and
  `proven_path_win_to_extended`.
- `PROVEN_ERR_NO_SPACE` (`XCV_ERR_NO_SPACE`) mapping POSIX `ENOSPC`/`EDQUOT` and Windows
  `ERROR_DISK_FULL`/`ERROR_HANDLE_DISK_FULL` across file writes, `truncate`, `sync`,
  `mkdir`, `rename`, and checked `close`.
- Handle permissions, attributes, symlink target inspection, and volume space queries:
  `proven_fs_fchmod`, `proven_fs_chmod_at`, `proven_fs_readlink_at`, `proven_fs_readlink`,
  `proven_fs_attrs_t` (`attrs` and `attrs_supported` on `proven_fs_stat_t`),
  `proven_fs_set_attrs`, `proven_fs_set_attrs_at`, `proven_fs_statfs_dirh`,
  `proven_fs_statfs_file`, `proven_fs_statfs`, `proven_fs_make_owner_only_at`, and
  `proven_fs_is_owner_only_at`, with matching `xcv_*` / `XCV_*` aliases.

- Lua 5.4 byte-oriented string pattern matching (`proven/luapat.h`, included via
  `proven_fmt.h`, RFC-0075 phases 3 and 4): `proven_luapat_validate`,
  `proven_luapat_find`, `proven_luapat_iter_init`/`proven_luapat_iter_next` (`gmatch`-style
  iterator with Lua 5.4 literal leading `^` and `lastmatch` semantics), and atomic
  `proven_luapat_gsub`/`proven_luapat_gsub_fn`, plus `xcv_luapat_*` / `XCV_LUAPAT_*`
  aliases. Pure freestanding computation with eager syntax validation, 0-based byte
  offsets, recursion depth cap (`PROVEN_LUAPAT_DEPTH_MAX`, 200), and bounded backtracking
  (`max_steps` returning `PROVEN_ERR_LIMIT`).

- `proven_http_exchange_close` (`xcv_http_exchange_close`) and
  `proven_http_server_config_t.drain_timeout_ms` (0: 1,000 ms, capped by `body_timeout_ms`)
  to stop unread request-body draining from holding HTTP/1.1 server handlers on slow or
  refused uploads.

### Documentation

- The README's "Using it in a real project" section, written from one terminal editor, is now a
  page of its own, `docs/in-practice.md` (Korean: `docs/in-practice.ko.md`), widened to the
  projects built on the library since: who uses it and how much (counts as of 2026-12-15), what it
  gave them, the requests they sent upstream and when each was released, and what it cost them.
  The editor's notes are kept on that page unchanged; the README keeps a short summary and a link.

### Security

- All cryptographic hash finalizers (`proven_sha256_final`, `proven_sha384_final`,
  `proven_sha512_final`, `proven_sha1_final`, `proven_md5_final`) and their one-shot helpers
  now wipe the hashing context with `proven_mem_wipe` before returning.

## [0.137.1] - 2026-12-15

### Changed

- Manual table of contents (web edition, Markdown indexes, and PDF book order): switched
  the section list from CSS 2-column vertical fill to a single-column vertical list, removed
  each chapter's redundant in-page table-of-contents heading from the manual index, and
  ordered chapters numerically (`T`, `0`, `1`..`6`, `8`..`19`, Freestanding, Appendix A).

## [0.137.0] - 2026-12-14

### Added

- Independent io, fmt and float modules, a static installation script,
  counted format cursors and lists, record parsing, direct buffered transfers,
  32-bit decimal integer conversions and bounded console calls. See
  [Counted I/O and formatting](docs/counted-io.md).

- Define `PROVEN_SCAN_NO_FLOAT` when compiling the scanner to omit its dependency
  on decimal conversion. Valid double scans return `PROVEN_ERR_UNSUPPORTED`.
  The default scanner and the output option `PROVEN_FMT_NO_FLOAT` are unchanged.

- A regular-expression library, **proven_regex** (`regex/`, RFC-0075 phases 1 and 2), on the
  base library's public headers alone: `proven_regex_compile` makes an immutable pattern that
  threads share; `proven_regex_find`, `proven_regex_at`, `proven_regex_matches` and
  `proven_regex_next` run it in a scratch area the caller owns (`proven_regex_scratch_create`)
  and within steps the caller bounds. Patterns without back references (`info.linear == true`)
  run on a Pike VM in time linear in the text; patterns with back references `\1`..`\9`
  (`info.linear == false`) run on a bounded explicit-stack backtracking executor limited by both
  `max_steps` and scratch `max_bytes`, with an active-path empty-loop guard and staged group open
  slots. The meaning is that of the text editor prov: leftmost-first, `.` and `^ $` with `\n`
  only (or LF, CR, CRLF, U+0085, U+2028 and U+2029 under `PROVEN_REGEX_UNICODE_LINES`,
  `XCV_REGEX_UNICODE_LINES`), ASCII `\d \w \s \b` and case, `\zs \ze`, and empty loops ended
  where a path would pass the same point twice at one position. Added to it: classes of code
  points (`[\x{AC00}-\x{D7A3}]`), inline flags `(?i) (?m) (?s)` and `(?i:...)`, one-character
  look-around, `\Q...\E`, `\x{...}` and `\uhhhh`. Malformed text is matched as U+FFFD per
  maximal subpart; a position inside a character is refused.
- `PROVEN_ERR_LIMIT`, the new last error code (`PROVEN_ERR_LAST` names it): a limit on the work or
  the size was reached - a caller's steps or bytes, or a documented limit such as a pattern's
  length. The answer is not known; it is not a "no".

### Changed

- Breaking source and ABI changes to I/O, formatting and scanning. Rebuild
  callers and regenerate source lists. Macro support uses versioned v2
  entry points for the new argument layouts. Fixed output uses
  `proven_fmt_fixed_internal`. These helpers are private to the macros.
  Time formatting moved to fmt. Environment lookup remains in base.
  Crypto reads system trust files through its own platform layer.
- Nonempty sequential transfers reject zero progress without a status and
  counts beyond the request. Buffered flush failures persist. Complete
  lines received with an error remain readable before the error surfaces.

- Breaking change (RFC-0077). U8 and U16 strings, `proven_fmt_to`, both
  float policy formatters and
  `proven_u16str_view_copy_to` use their full capacity without adding a terminator.
  Rebuild callers and pass the returned length. Empty strings may have null storage.
  The stack writer accepts 512 bytes. Replace the removed `proven_u8str_as_cstr`
  and its xcv alias with a view or an explicit `proven_u8str_view_to_cstr` copy.

- The README and manual site use a checked C on a Chili Pepper background. The icon
  has a wider opening at small sizes and a grayscale SVG for print.

### Fixed

- Realign the stack to 16 bytes on 32-bit x86 (`__i386__`) Win32 thread/callback
  trampolines (`CreateThread`, `_beginthreadex`, threadpool wait, console ctrl) and
  x86 SIMD entry points so AES-NI/SSE instructions with 128-bit memory operands do
  not fault under Windows threads.

## [0.136.0] - 2026-12-11

### Added

- Owner-only files and directories (RFC-0070 P2), asked for by a downstream project for its keys
  and pin files. `PROVEN_FS_OWNER_ONLY`, a `proven_fs_mode_t` bit taken with `PROVEN_FS_CREATE`
  or `PROVEN_FS_CREATE_NEW`, makes a file owner-only on the call that creates it, through
  `proven_fs_open` and `proven_fs_open_at`; `proven_fs_mkdir_owner_only` and
  `proven_fs_mkdir_owner_only_at` make a directory so; `proven_fs_make_owner_only` narrows what
  exists; `proven_fs_is_owner_only` (an open file) and `proven_fs_path_is_owner_only` check.
  POSIX: 0600 or 0700 on the creating call, and the check is "owned by the effective user, no group
  or other bit". Windows: the user as owner and a protected DACL allowing the user and SYSTEM only
  (Administrators count as others); the check fails closed on no DACL or an entry of an unknown
  kind. The Windows calls are advapi32's, which mingw-w64 links by default (no change to the link
  line); for MSVC the source names the library with a pragma (not built with MSVC here). Test `tests/test_unit_fs_owner_only`, manual chapter 5 "Files only
  the owner may read", five `xcv_` aliases.

### Changed

- TLS's internal byte comparison and Ed25519 verification's last check call
  `proven_mem_equal_ct` instead of their own copies, and the
  HTTP/2 frame code reads and writes big-endian fields with `bit.h`'s load and store helpers.
  No change in behaviour; the HTTP/2 interoperability checks ran before and after.
- Chapter 0 of the manual and the README say which part of proven_base engine code and
  application code each lean on.
- The README, the Pages home and the provenance essay give the current counts: 1,067
  `[[nodiscard]]` in the public headers (was 1,044), 225 tests and 228 manual examples (the Pages
  home said 223 and 224). A maintainers' documentation check now derives these counts
  and fails the build when a quoted one differs.

### Fixed

- `nob.h` (the build driver's vendored nob v3.8.2, changed in one place): on POSIX
  `nob_needs_rebuild` compared modification times in whole seconds, so an input changed in the
  second its output was made was taken as up to date. It now compares nanoseconds (`st_mtim`,
  `st_mtimespec` on macOS) and rebuilds on a tie. Reported by a downstream project.

## [0.135.0] - 2026-12-10

### Added

- **Names under a directory handle** (`fs.h`): `proven_fs_dirh_open` opens a directory once, and
  `proven_fs_open_at`, `_mkdir_at`, `_remove_at`, `_rename_at`, `_stat_at`, `_set_times_at` and
  `proven_fs_dirh_open_at` then take one name under it. The name is one component, checked before any
  system call (on Windows also no `\`, `:`, reserved character, trailing dot or space, or device name).
  A link (a symlink, a junction, any reparse point) at the name is never followed: opening it, or making
  something where it stands, is the new `PROVEN_ERR_IS_LINK`, decided by the open itself, so a link put
  there between a check and the open is refused too; removing, renaming and setting times act on the
  link. `proven_fs_rename_at` without `replace` refuses a taken name in the same step as the rename
  (Linux, Windows) or says `UNSUPPORTED`. Also `proven_fs_fstat`, `proven_fs_dirh_stat`,
  `proven_fs_set_times`, `proven_fs_dir_open_dirh` (a listing of a handle) and `proven_fs_final_name`
  (an open file's name on disk). Every new name has its `xcv_` alias.
- **`proven_fs_stat_t`** carries the access and change times (`accessed_at`, `changed_at`, each with its
  `_ns`), the link count `links`, and `is_link`; **`proven_fs_dir_entry_t`** carries `dev` and `ino`,
  equal to what `proven_fs_stat_at` gives for that name. Both structures grew: code built against an
  earlier header must be rebuilt.
- `PROVEN_ERR_IS_LINK` is the last error code; `PROVEN_ERR_LAST` names it.

### Changed

- On Windows a directory is listed through its handle (`GetFileInformationByHandleEx`) rather than
  `FindFirstFileW`, so that each entry carries its file id. Entry names, kinds and sizes, and the handling of
  a name that is not valid UTF-16 are as before.

## [0.134.1] - 2026-12-10

### Changed

- **The web site's addresses are language first:** each language's home page is at `/en/` and `/ko/`,
  the manual at `/en/manual/` and `/ko/manual/`, and the site root chooses the language (the saved
  choice, then the browser's, then English). Every old address still answers and leads to the same
  page: `/ko.html`, and each `/en/<page>.html` and `/ko/<page>.html` of the manual. The README's links
  name the new addresses. The manual's HTML packages are laid out as before. No code changed.
- **The project icon** has one colouring in light and dark themes: the rubidus red (#9b1b30) behind
  it, a white C and a gold check.

### Fixed

- **Links between the two editions of the manual:** the language switch and three links from one
  edition's text to the other's now open the page in the other language; the three had pointed at the
  Markdown sources.

## [0.134.0] - 2026-12-09

### Added

- **NFC and NFD** (UAX #15, Unicode 18.0.0; DECISIONS D-56) in `unicode.h`: `proven_u8str_append_nfc` and
  `proven_u8str_append_nfd` append any text in either canonical form, the other form included - two
  canonically equivalent texts (an accent precomposed or combined, a Hangul syllable whole or as its jamo)
  come out byte for byte the same; malformed UTF-8 is `PROVEN_ERR_INVALID_ENCODING`, all or nothing as the
  case functions. `proven_u8str_view_is_nfc` and `_is_nfd` say whether a text is in the form already with no
  allocation and memory that does not grow with the text: Quick_Check answers most text in one pass, and
  for the rest the composition is run over the decomposed text as it is produced, a code point at a time.
  A text already in the form is copied as it is; a long run of marks is put in order by a merge, not a
  quadratic sort. The compatibility forms (NFKC, NFKD) are not here. Checked against the whole of
  NormalizationTest.txt (20,171 lines and every code point, by a private check), and in the suite by a
  sample of 982 of its lines (`tests/normalization_sample.h`) and digests over every code point.
  `scripts/generate_unicode_tables.py` reads DerivedNormalizationProps.txt too; the tables it made before
  are unchanged. Short names `xcv_u8str_append_nfc`, `_nfd`, `xcv_u8str_view_is_nfc`, `_is_nfd`; manual
  chapter 3 and its Unicode example. Test `test_unit_unicode`.

## [0.133.1] - 2026-12-09

### Changed

- **The README's opening on AI, in both languages and on the project home page:** AI made work
  possible on a scale one person could not have done alone, and, as with work handed to people, it is
  made up for with review and checks. It says how: decisions on the public API and security are a
  person's, and a result is accepted because it passes the checks listed there (independent
  implementations, Wycheproof, every finite binary32 value, sanitizers, injected allocation
  failures, constant-time checks, compiled manual examples, a Windows run), not because of who wrote
  it. It also says that these checks cannot take the place of an expert external audit, needed
  above all for cryptography and TLS; that help with one is wanted; and that none has been done
  yet. No code changed.

## [0.133.0] - 2026-12-09

### Added

- **`proven_tls_export`: the TLS 1.3 exporter** (RFC 8446 section 7.5, with RFC 5705's interface;
  DECISIONS D-55). Both ends of one connection get the same bytes for a label, a context and a
  length, and no other connection - a resumption of it included - gets them: what a login or a
  channel binding (RFC 9266, `EXPORTER-Channel-Binding`) puts into what it signs, so that it cannot
  be replayed through another connection. Either role, after the handshake, fresh or resumed; a
  label of up to 249 bytes (`PROVEN_TLS_EXPORT_LABEL_MAX`), up to 255 hash lengths of output. A TLS
  1.2 connection answers `PROVEN_ERR_UNSUPPORTED`. Checked against OpenSSL's `-keymatexport` in both
  roles and against answers computed outside the library from RFC 8448's exporter secret. Tests
  `test_unit_tls`, `test_unit_tls_keys`; manual chapter 14, section 7, and its engine example.
  Short names `xcv_tls_export` and `XCV_TLS_EXPORT_LABEL_MAX`.

### Changed

- **A TLS connection holds 48 bytes more**, the exporter's secret, kept from the handshake on: an
  idle client and server pair is under 2,700 bytes (the test's bound was 2,600; measured 2,668), a
  TLS 1.0 CBC pair under 3,000 (2,900; 2,948), and an idle server-side TLS connection quiet for a
  second, in `test_unit_http_event`, under 1,216 (1,152; 1,144 on Linux, 1,184 on Windows x86-64).

- **The README is an introduction now, in both languages.** It opens with why the library exists:
  what C's library has kept since 1989 and K&R (1978), what that costs, and what this library does
  and does not change about it. It then shows one short program, the six
  libraries in a table, what was checked and how, where the library fits and where it stops, what it
  still takes from the C library, and a quick start; the per-module examples it carried are in the
  manual and the tutorial. The essay on pointer provenance that made up its first half moved, whole,
  to `docs/why-provenance.md` and `docs/why-provenance.ko.md` (its count of `[[nodiscard]]` brought
  up to date: 1,044). The project home page on GitHub Pages names the six libraries one card each.

## [0.132.1] - 2026-12-09

### Fixed

- TLS 1.3 client: the TLS 1.2 extensions its hello carries when it also offers 1.2
  (extended_master_secret, renegotiation_info, ec_point_formats, session_ticket,
  encrypt_then_mac), in a ServerHello or EncryptedExtensions, are refused with illegal_parameter
  as 0.132.0 states for an extension the engine knows; 0.132.0 still sent unsupported_extension
  for them. Refused at once, before and after.

## [0.132.0] - 2026-12-08

### Added

- `tests/test_unit_tls_adversary`: the TLS engine against a peer that misbehaves. Each handshake
  state of TLS 1.3 and 1.2, on both sides and with and without a client certificate, is given
  every message out of place (971 cells); changed ClientHellos, ServerHellos and
  HelloRetryRequests, a resumption's binder and ticket byte by byte, a CertificateVerify under a
  scheme not offered and a TLS 1.2 ClientKeyExchange with a bad point are each refused at once.
- `tests/test_unit_cert`: fifty chain cases (was forty): CA loops, the depth limit from both
  sides, a 1,024-bit RSA intermediate and leaf, SHA-1 with RSA, IDNA names.

### Changed

- TLS 1.3 client: the alerts of RFC 8446 4.2 and 4.2.1. A ServerHello whose supported_versions
  names anything but TLS 1.3 is refused with illegal_parameter (was protocol_version; one whose
  value is not two bytes long, decode_error). An extension the engine knows, in a ServerHello or
  EncryptedExtensions that may not carry it (server_name or a cookie in a ServerHello, key_share
  in EncryptedExtensions), is refused with illegal_parameter (was unsupported_extension); an
  extension of a type it does not know is still unsupported_extension. Refused as before; only
  the alert sent, and `proven_tls_alert_sent`, change. TLS 1.2 is unchanged.
- `proven_cert_verify`: an issuer whose RSA key is outside the sizes verification accepts (below
  2,048 bits, above 8,192) is now the fault `PROVEN_CERT_FAULT_ALGORITHM`, a key not accepted
  (was `PROVEN_CERT_FAULT_BAD_SIGNATURE`). The chain is refused as before. A TLS peer that
  presents such a chain now gets unsupported_certificate where it got bad_certificate.

## [0.131.0] - 2026-12-07

### Changed

- **`proven_tls_random_fn` returns `bool`** (breaking): true when `out` was filled, false when the
  source cannot fill it. A false ends what needed the bytes with `PROVEN_ERR_IO`, never with the
  bytes as they were: `proven_tls_config_create` (its ticket key is drawn at once), a
  connection's creation or handshake (with `internal_error` where an alert can still be sealed;
  over QUIC, a close with INTERNAL_ERROR or CRYPTO_ERROR 0x150), a TLS 1.0 CBC record's IV in
  `proven_tls_write`. A session ticket or a QUIC NEW_TOKEN the server could not make is left out
  (TLS 1.2: an empty ticket, RFC 5077 section 3.3), and a QUIC Version Negotiation, Retry or
  stateless reset is not sent. The default source, `proven_random_bytes`, reports its failures
  the same way. A random function written for an earlier version needs `return true;`.
- **A TLS 1.2 connection stops writing at 2^24 records**, not 2^31 (RFC-0068 A-8): TLS 1.2 cannot
  replace a key, and AES-GCM's limit is about 2^24.5 full records (RFC 8446 section 5.5) - the
  point where TLS 1.3 updates its key. After about 256 GiB in full records a write is
  `PROVEN_ERR_OVERFLOW`; open another connection, or use TLS 1.3.
- **RSA-PSS signature schemes are bound to the kind of RSA key** (RFC 8446 section 4.2.3;
  RFC-0068 A-10): a peer's `rsa_pss_rsae_*` and PKCS #1 signatures are taken only from an
  rsaEncryption key, `rsa_pss_pss_*` only from an id-RSASSA-PSS key (RFC 4055), whose parameters
  are not read; TLS 1.0/1.1 signatures and RSA key exchange use rsaEncryption keys only. A peer
  that mixes them is refused (`PROVEN_ERR_PROTOCOL`). This side signs with `rsa_pss_rsae_*`, so a
  configuration whose certificate holds an id-RSASSA-PSS key is `PROVEN_ERR_UNSUPPORTED`. A TLS 1.2
  server does not offer `rsa_pss_pss_*` in its CertificateRequest, so a TLS 1.2 client with such a
  certificate cannot authenticate to it (TLS 1.3 can).

### Security

From the second part of the audit of the cryptography under TLS (2026-12-07):

- **A failed random source no longer gives TLS predictable keys.** A configuration without its
  own `random` drew from `proven_random_bytes` and ignored a failure, leaving the buffer as it
  was: with a source that fails (an installed `proven_random_set_source` returning false, or an
  old kernel without getrandom and no free descriptor for /dev/urandom), key shares, randoms and
  ticket keys were zeros. Such a draw is now an error (see Changed).
- **QUIC (HTTP/3) keeps to the AEAD limits of RFC 9001 section 6.6** (RFC-0068 A-9). Packets that
  fail to open are counted across all keys, and at the integrity limit (AES-GCM 2^52,
  ChaCha20-Poly1305 2^36) the connection closes with AEAD_LIMIT_REACHED. Under AES-GCM a key that
  nears its confidentiality limit (2^23 packets) without a possible update - the peer has
  acknowledged nothing under it - closes the connection the same way at 2^23 - 2^16, before the
  limit; until now the update after 2^22 packets waited for an acknowledgement with no bound.
- **TLS buffers are wiped when they grow.** Records are opened in place; a buffer that moved left
  a decrypted handshake or alert record in memory given back (application data was already wiped
  when read). The shared secret is also wiped on the error paths between its computation and the
  key schedule.

### Fixed

- A TLS 1.2 server sends `renegotiation_info` only to a client that sent the extension or
  `TLS_EMPTY_RENEGOTIATION_INFO_SCSV` (RFC 5746 section 3.6; RFC 5246 section 7.4.1.4).

## [0.130.0] - 2026-12-06

### Added

- **Collation (RFC-0067): text in a language's order.** `collation.h` in proven_locale:
  `proven_collator_init(c, locale, options)`, `proven_collate(c, a, b)` and
  `proven_collate_key(c, s, out, &n)`, a key that `memcmp` orders as the strings.
  - The Unicode Collation Algorithm over CLDR 49's root collation (UCA 18), with canonical
    decomposition inside: text need not be normalized.
  - Each language's tailoring is a constant of its own (`collation_ready.h`: 108 of them,
    `proven_collation_all` for every one), compiled from CLDR's rules by
    `scripts/generate_collation_data.py` and linked only when named. A locale whose language CLDR
    tailors and whose tailoring was not given is `PROVEN_ERR_NOT_FOUND`.
  - `Intl.Collator`'s options: strength (base, accent, case, variant), punctuation passed over,
    numbers by value, case first; zero is the language's own way.
  - No allocation and no state. The root's tables are about 200 KB; Korean's 60 KB, Japanese's
    64 KB, Chinese's 181 KB (pinyin) and 204 KB (strokes, Taiwan).
  - Checked against every line of CLDR's conformance files and against ICU 78 for every tailoring
    it has (`tests/test_unit_collation` holds a sample). Chapter 19 of the manual, section 8.

### Security

From the audit of the cryptography under TLS (2026-12-04):

- **Constant time under clang.** clang at `-O2` compiled the masked selections of the big-number,
  P-256/P-384 and Ed25519/X25519 code - the final subtraction of every Montgomery multiplication,
  the table look-ups of RSA and Diffie-Hellman exponentiation and of the scalar multiplications -
  into a choice of address by the secret bit (a conditional move of two pointers, then a load):
  memory accesses that depended on keys. Every mask made from secret data now passes through an
  optimization barrier, and the constant-time check runs with gcc and clang, at `-O0`, `-O2` and
  `-O3`, with 64- and 32-bit limbs. gcc's code was not affected.
- **AEAD length limits.** `proven_aes_gcm_seal` and `proven_chacha20_poly1305_seal` given more
  than one call's limit (`PROVEN_AES_GCM_MAX_BYTES`, about 64 GiB; `PROVEN_CHACHA20_POLY1305_MAX_BYTES`,
  about 256 GiB) wrapped their 32-bit block counter onto the block that protects the tag; they now
  call `proven_panic`, the opens return `PROVEN_ERR_INVALID_ARG`, and `proven_chacha20` panics when its
  counter would wrap. TLS and QUIC records are far below the limits.
- **Ed25519 signing** makes the signature with the public key computed from the seed, whatever is
  passed as `pub`: a wrong one could give the private key away (two signatures of one message).
- **TLS 1.3 records** whose inner plaintext with its padding is over 2^14 + 1 bytes are refused with
  `record_overflow`, and one of zeros only with `unexpected_message` (RFC 8446 section 5.4).
- **TLS 1.2's RSA key exchange** (legacy, off by default) no longer branches on the random padding
  bytes or on a comparison of the premaster's encoding.

### Changed

- **The manual is published, not kept in the repository.** Its sources, its example programs and
  the checks that read them now live with the maintainers (the workspace's document standard).
  What readers get:
  - the web edition on the project's Pages site, unchanged in address;
  - with each release, per language, the PDF (`proven_c_lib-manual-<version>-<lang>.pdf`) and a
    package of the web edition with every example program and the licence
    (`proven_c_lib-manual-<version>-<lang>-html.zip`);
  - the source archive (`proven_c_lib-<version>.zip`) holds the library, its headers and its tests.

  Every example is still compiled and run, and every documentation gate still passes, before a
  release. A public clone's `./nob build` runs the 222 library tests; it skips the manual's
  checks and says so.
- `README-ko.md` is now `README.ko.md`; the README's top line links the PDFs and HTML packages,
  and its documentation section links the web manual.
- The generated site is no longer committed: the Pages site is published from its own branch at
  each release.
- The home page carries the project's icon.
- Every source file, header and script starts with an `SPDX-License-Identifier` line: `MIT`, or
  `MIT AND Unicode-3.0` for the tables generated from CLDR and the UCD, `MIT AND BSD-3-Clause` for
  the Brotli dictionary from RFC 7932 (THIRD_PARTY_NOTICES.md). The generators write it too.
  `nob.h` keeps its own notice. LICENSE's copyright line names the holder with a contact address.
- **Site:** the home pages link their stylesheets with a hash of their content
  (`assets/home.css?v=...`), so a browser that kept an old stylesheet for a few minutes after a
  publish fetches the new one.

## [0.129.0] - 2026-12-03

### Added

- proven_locale, RFC-0066: plurals, messages, lists and times from now, on the same locale object.
  `proven_locale_plural` (a number as written: 1 and 1.0 differ), `_plural_int`, `_plural_range` and `_plural_forms`,
  cardinal and ordinal, by CLDR's rules held as data; `proven_locale_message` writes an ICU MessageFormat pattern
  (plural with offset and `=n`, selectordinal, select, number, date, time, money) and `proven_locale_message_check`
  says where one is malformed; `proven_locale_list` (and, or, unit; three widths; Spanish y/e and o/u, Hebrew vav as
  ICU); `proven_locale_relative` ("3 days ago", "yesterday"). Compared with ICU 78 over CLDR 48.2 in 563 locales:
  no difference. Manual chapter 19 section 7, example `ex_19_messages`.

### Changed

- The locale data grows by these strings: all 657 locales link to about 680 KB (370 KB before), Korean with the root
  to 4.1 KB. `scripts/generate_locale_data.py` reads `cldr-misc-full` too and writes locale files of format 2; files
  of format 1 are still read, and the new calls answer `PROVEN_ERR_UNSUPPORTED` for their locales.

## [0.128.0] - 2026-12-02

### Added

- `locale.h` in proven_locale: places' ways of writing dates, times, numbers, percent and money as objects that are
  passed, all 657 of CLDR 49. There is no current locale: several are alive at once, in threads and in one line.
  Ready ones are `const` and need no allocation; `proven_locale_create` makes one from a source by its tag and the
  caller's options, in one block that depends on nothing. Sources: a list, all, a chain, a file, or the program's own.
  The words of eleven other calendars, where they are named.
- `proven_numfmt_t` gains `digits` and `min_grouping` at its end; zero is what it was. Reading takes its digits too. A
  positional initializer of it still compiles, with a warning under `-Wextra`: name its fields.

## [0.127.0] - 2026-12-01

### Added

- A sixth library, **proven_locale** (`locale/`), begun with `calendar.h`: calendars as objects that are passed.
  Sixteen of them - Gregorian, Julian, Thai, Minguo, Japanese, Indian, Persian, Hebrew, Ethiopian, Coptic, three
  Hijri, Chinese, Korean, Vietnamese - each linked only when named, without state or allocation.
- `proven_time_process_cpu`: the processor time the process has used, in nanoseconds.
- `proven_fs_temp_unnamed`: a temporary file without a name, gone when it is closed or the program ends,
  however it ends; nobody else can open it.
- `proven_fs_stat_t.modified_ns`, at the struct's end: the nanoseconds past `modified_at`.

## [0.126.0] - 2026-12-01

### Added

- Temporary files in `fs.h`: `proven_fs_temp_create` (named and made at once, exclusively, owner-only on
  POSIX), `proven_fs_temp_discard`, `_keep`, `_forget`, `proven_fs_temp_dir_create`, `proven_fs_temp_dir`.
- `thread.h`: threads (`proven_thread_create`, `_join`), `proven_mutex_t`, `proven_cond_t` with deadlines on
  the monotonic clock, and `proven_once`. Nothing allocates; wrong use of a lock is `proven_panic`. No
  detaching; atomics and thread-local variables are C's own.
- `stop.h` in proven_net: `proven_stop_watch_create` turns Ctrl-C, SIGTERM, SIGHUP and Windows' console events
  into a call on the loop's thread, until `proven_stop_watch_destroy` puts back what was there. One at
  a time; nothing is changed in a program that does not call it.

### Fixed

- A server with HTTP/3 listening on port 0 (`proven_http_event_server_listen`, `proven_http_event_port_open`)
  could fail with `PROVEN_ERR_BUSY` on Windows, which denies UDP runs of 100 and more of the numbers it hands
  to TCP in order: seventeen tries did not leave the run. Every other try now takes a number UDP was given.
- Windows: `proven_net_connect_finish`, called while the connect was under way, said it was connected; and a
  selector that watched a connect was not told when it failed (a refused loopback port: no event in 4 s, now
  after the 2 s Windows takes). Both asked `getpeername`, which succeeds while a connect is under way.
- Windows: `proven_net_connect` and `proven_net_connect_finish` could take a timer tick, about 15 ms, after the
  connection was made. On a test machine a loopback connect took 12 to 16 ms and takes 0.4 ms.

## [0.125.0] - 2026-11-30

### Added

- `proven_zstd_decode_all_max`: `proven_zstd_decode_all` with the window limit given, for frames
  whose window is above 8 MiB (levels 20 to 22). `proven_zstd_decode_all` is unchanged.
- `proven_float_lgamma_sign` and `proven_float32_lgamma_sign`: `lgamma` with the sign of Gamma, as a
  value (C's `signgam`).
- Calendar time in `time.h`: `proven_time_from_datetime` (a UTC date to a time, C's `timegm` with a field
  out of range refused), `proven_time_add` and `proven_time_diff` (overflow is an error),
  `proven_time_rfc3339_format` and `proven_time_rfc3339_parse`. Pure integer code, freestanding.
- `PROVEN_HTTP_STREAM_CHECKS=1`, a build switch (`proven/config.h`) for debugging handlers of the
  event-driven server: a stream used after `on_done`, and a lent body changed before it, are
  `proven_panic`. Off, nothing of it is compiled.
- `unicode.h`: case and character classes beyond ASCII, from the Unicode Character Database 18.0.0. Simple
  mappings (`proven_cp_to_lower`, `_upper`, `_title`, `_fold`), classes (`proven_cp_is_alphabetic`,
  `_uppercase`, `_lowercase`, `_whitespace`, `_decimal`, `_id_start`, `_id_continue`), and text by the full
  mappings (`proven_u8str_append_lower`, `_upper`, `_fold`, `proven_u8str_view_eq_fold`), with the Turkic and
  Lithuanian rules as a value. No locale, no normalization. About 36 KB when all of it is linked (-Os).
- Manual chapter 17, "Common mistakes in a handler", with a program that does each thing right.

### Changed

- X25519 and Ed25519 are faster on 64-bit targets: the field's sums are left uncarried where the
  next multiplication has room for them, and an X25519 public key is made with Ed25519's comb
  instead of the ladder. On the build machine, gcc / clang: a shared secret 69 to 56 / 50 us, a public
  key 69 to 33 / 25 us (OpenSSL 4.1: 35 and 42). Still constant-time (checked under Valgrind), the
  same results.
- AES-GCM is faster on x86 processors with AVX (the same instructions in their three-operand form,
  chosen at run time): 16 KiB records on the build machine, gcc 1.09-1.18 to 0.83 cycles a byte,
  clang 0.97-1.08 to 0.86 (OpenSSL 4.1: 0.75). `proven_sys_aes.c` is about 4 KB larger. Without AVX
  the results and the instructions are as before.
- RSA and finite-field Diffie-Hellman are faster on x86-64 processors with BMI2 and ADX, by a row of
  MULX, ADCX and ADOX chosen at run time (`proven_sys_mp.c`, constant-time): signing with RSA-2048 on
  the build machine, gcc 1,400 to about 1,160 us, clang 1,330 to about 1,020; RSA-3072, 4,240 to
  about 3,300 and 4,100 to 2,900 (OpenSSL 4.1: 585 and 1,760).
- `float_math.h`'s integer path is faster: shorter limb walks, division by a small number through its
  inverse, 64-bit products on x86-64 and AArch64, and Newton's iteration without a repeated last
  step. On the build machine, -O2: `rsqrt` 3.2 to 2.0 us, `cbrt` 2.9 to 1.9, `asin` 7.5 to 5.3, `atan2`
  4.7 to 3.5, `erfc` 18.2 to 13.5, `compoundn` 13.7 to 9.2; `exp`, `log` and `sin` within 10 %. The results are
  the same: 73 million inputs against MPFR, both multiplication widths, none wrong.
- `proven_float32_compoundn` has an FPU path, CORE-MATH's `compoundf` (`n` up to 2^24): 9 us to 26 ns.

### Fixed

- The event-driven client over HTTP/2 writes at most about 1 MiB for a connection in one round of the
  loop. An upload to a server with a large window could keep the loop for as long as the window
  lasted: up to 171 MiB and 62 ms in one round, measured on loopback with a 1 GiB window; about 1 MiB
  now, on every backend, the throughput within noise.
- `zstd_encode.c` no longer warns of an unused variable under `PROVEN_ZSTD_NO_BUILTINS`.

## [0.124.0] - 2026-11-29

### Added

- `PROVEN_FLOAT_DECIMAL_SMALL=1`, a build switch (`proven/float_config.h`) that leaves out the fast
  paths of decimal conversion (Grisu3, Eisel-Lemire) and their tables; the exact big-integer path
  answers instead, with the same digits, bits and errors. `float_decimal.o` goes from 48.9 to
  14.5 KB (gcc -Os, x86-64). At -Os on the build machine, an everyday number prints in about 2 us
  and parses in 0.3 us; a number with an exponent in the hundreds prints in about 45 us and parses
  in 3 us (requested by pinax_lang).

### Changed

- The web site's first page is the project's home page, in English (`index.html`) and Korean
  (`ko.html`): what the library is, its background, features and notes. The full contents and the
  search are on each edition's own first page (`en/index.html`, `ko/index.html`), as before;
  `scripts/site_root.py`, which repeated both contents on one page, is gone. `build-site.sh` needs
  `DOC_HOME`.
- The CRC size switches, `PROVEN_CRC32_SMALL` and `PROVEN_CRC64_SMALL`, are tested:
  `test_unit_small_tables` compares both, and the new switch, with the default build.

## [0.123.1] - 2026-11-28

### Fixed

- `proven_float_atan2` on the integer path (every target without the FPU path, and
  `PROVEN_FLOAT_SOFT` or `PROVEN_FLOAT_MATH_SMALL` builds) could round up when `y/x` was exactly
  halfway between two results and below 2^-100. That happens for subnormal results such as
  y = 0x0.000000ec6656bp-1022 with x = 10 (reported by pinax_lang). atan2 is just below y/x
  there, by less than the multiple-precision levels resolve. Those cases are now decided with
  integers: y/x rounded once, or the value below when y/x is the midpoint under that rounding.
  On 40,000 binary64 inputs built on such midpoints, 1,535 were a unit too high before and none
  are now; binary32 was not affected. The FPU path was right throughout.

## [0.123.0] - 2026-11-28

### Added

- `float_math.h`: `proven_float_erf` and `proven_float_erfc`, and the binary32
  `proven_float32_erf` and `proven_float32_erfc`. They are correctly rounded on both paths
  (RFC-0058 3.2, D-17).
  - **`erfc`** keeps its digits for a large `x`, down to the subnormals; from about 27.23
    (binary32: 10.06) it rounds to +0.
  - **The FPU path** is CORE-MATH 03948b7's code. `erfc`'s calls to `ldexp` go to
    `float_ops.h`'s.
  - **The integer path** sums a series of positive terms for `erf` below 4. Above 4 `erfc` is a
    continued fraction whose convergents are sums of positive terms, so neither cancels. In between
    the result is `1 - erf` or `1 + erf`. A call takes 1-25 us on x86-64.
  - **Checked against MPFR on both paths:** CORE-MATH's lists (65,957 inputs for `erf` and 118,638
    for `erfc`), every 61st binary32 input (70.4 million a function) and 200,000 random inputs a
    function and format, 0 wrong. Each Ziv level is within 1.0 unit of the last place of the next,
    against the 4 the rounding test allows.
  - **Size:** the largest stack is unchanged (about 7.5 KiB on Cortex-M3), and `float_math.o` grows
    from 59 KB to 62 KB.
  - `xcv_` aliases for the four functions (1888 in all).
- `float_math.h`: `proven_float_tgamma` and `proven_float_lgamma`, and the binary32
  `proven_float32_tgamma` and `proven_float32_lgamma`. They are correctly rounded on both paths
  (RFC-0058 3.2, D-17).
  - **The sign of Gamma.** `lgamma` is `log|Gamma(x)|`. Unlike C's, it sets no global `signgam`:
    nothing in proven keeps state. Where `tgamma` is in range, its sign is that sign.
  - **Exact results.** `tgamma` of a positive integer is the factorial computed exactly and
    rounded once. `lgamma(1)` and `lgamma(2)` are +0.
  - **The FPU path** is CORE-MATH 03948b7's code. Its writes to `signgam` are dropped
    (port.py).
  - **The integer path** computes `log Gamma` by Stirling's series. It starts from 32 at the
    first precision (higher at the higher ones) and uses a table of 50 coefficients. Smaller
    arguments are shifted up to the start and negative ones reflected; `tgamma` is `exp` of the
    result. Near `lgamma`'s zeros (1, 2 and two between each pair of negative integers) the
    cancellation is measured and the parts made again with more bits: at most 71 bits are lost,
    on the floats next to each of the 117 zeros. A call takes 3-30 us on x86-64.
  - **Checked against MPFR on both paths, 0 wrong:**
    - CORE-MATH's lists: 545,538 inputs for `tgamma` and 1,618,158 for `lgamma`;
    - every 509th binary32 input, and every 61st on the FPU path;
    - 200,000 random inputs a function and format;
    - every positive integer for `tgamma`;
    - the floats next to `lgamma`'s zeros.
  - **Size:** `float_math.o` on Cortex-M3 grows from 62 KB to 74 KB, and the largest stack from
    about 7.5 KiB to 8.7 KiB, through the reflection's `log Gamma(1 - x)`.
  - `xcv_` aliases for the four functions (1892 in all).
- `float_math.h`: C23's `sinpi`, `cospi`, `tanpi`, `rsqrt`, `pown`, `rootn` and `compoundn`, in
  binary64 and binary32 (`proven_float_*`, `proven_float32_*`), correctly rounded on both paths.
  `pown`, `rootn` and `compoundn` take the integer as a `proven_i64`. This completes RFC-0058
  3.2's list (D-17).
  - **`sinpi`, `cospi`, `tanpi`** reduce exactly for every finite `x`. The signs of their zeros
    and poles are C23's.
  - **`rsqrt`** rounds `1 / sqrt(x)` once. `rsqrt(-0)` is -inf, as in C23 and IEEE 754's rSqrt;
    MPFR's `rec_sqrt` gives +inf there.
  - **`pown`** is `pow` with an exact `y` while `n` fits the format, on both paths. Past that it
    is `exp(n log|x|)`.
  - **`rootn` and `compoundn`** take the integer path everywhere: CORE-MATH has neither. Perfect
    powers, and exact or halfway powers, are found with integers first.
  - **`compoundn(x, 0)`** is 1 for `x >= -1` and for a quiet NaN. Below -1 it is a NaN (IEEE 754
    9.2).
  - **The FPU path** for the first four is CORE-MATH 03948b7's code. port.py now also sends
    `__builtin_nan` with a string to float_ops' NaN.
  - **Checked against MPFR on both paths, 0 wrong:**
    - CORE-MATH's lists for the first four (234,321 inputs);
    - every 509th binary32 input, and every 61st on the FPU path;
    - 200,000 random inputs a function and format;
    - the edge cases.

    The `compoundn` reference is `mpfr_pow_si` on `1 + x` computed exactly. MPFR 4.2.2's
    `mpfr_compound_si` was a unit off in the last place for some negative `n`; exact rational
    arithmetic decided those cases.
  - **Ziv gaps:** at most 1.0 unit.
  - **Speed:** 3-24 us a call on the integer path, at a load of 17.
  - **Size:** `float_math.o` on Cortex-M3 grows to 79 KB, and the largest stack to 8.8 KiB.
- `float_ops.h` and `float_env.h`, the rest of RFC-0058 3.2's exact functions:
  - `proven_float32_nexttoward(float, double)`: C's `nexttowardf`, whose target can lie between
    two floats. binary64 has no wider type here, so its `nexttoward` is `nextafter`.
  - `proven_float_round_to_i32` and `_rint_to_i32`, and their binary32 forms: C's `lround` and
    `lrint` where `long` has 32 bits.
  - `proven_float_env_nearbyint` and `proven_float32_env_nearbyint`: `rint` in the
    environment's direction without raising inexact.
- `xcv_` aliases for the 21 new functions (1913 in all).

### Changed

- The web manual's bar and menu panel follow the workspace document standard (DS-G6, DS-G6a,
  DS-G6b), as every published site does:
  - **The bar** shows Back, Prev, TOC and Next on every page and screen. A button that does not
    apply is greyed. On a narrow screen the place name gives way first, then the words of Prev and
    Next.
  - **The panel** has a row of buttons for each setting: language, text width (960 or fit the
    window), layout (Auto, PC or Mobile), theme (System, Light or Dark) and a document's colours.
    Below them are a line of tools: the edition, the detailed contents, the PDF, Git, all projects
    and all repositories. The search and "On this page" follow.
  - **Settings** are kept as one record under `doc-read`.
  - **The markup and its script** come from the workspace's document kit (`docweb.py`), as on the
    other sites. `scripts/build-site.sh` needs `DOC_KIT`, the kit's tools folder. The function
    search and "On this page" stay this manual's own.
- README: the top line links the project's Pages home.

### Fixed

- The web manual's search finds the functions of proven_net, proven_crypto, proven_codec and
  proven_math as well (1,330 functions, from 578). It had read only proven_base's headers since
  those libraries moved under their own `include/`.

## [0.122.0] - 2026-11-28

### Added

- RFC-0058's first group - parts of the C library proven did not have, rebuilt in its style:
  - `bit.h`: C23's `<stdbit.h>` - counts of ones and zeros, leading and trailing zeros and ones,
    bit width, power-of-two floor and ceiling and test, rotations - for 8, 16, 32 and 64 bits,
    with an answer for every input (the leading zeros of 0 is the width, a ceiling that does not
    fit is 0, where C23 leaves them undefined), `PROVEN_BIT_*` macros that pick the width, and
    byte order: byte swaps and big- and little-endian loads and stores at any alignment. Header
    only; freestanding.
  - `bytes.h`: `proven_mem_find_byte`, `_find_last_byte` (memchr), a 256-bit byte set,
    `proven_mem_span`, `_span_not`, `_find_any`, `_find_last_any` (strspn, strcspn, strpbrk) over
    views, never reading past them; the ASCII classes (`proven_ascii_is_alpha` ... twelve, as the
    "C" locale has them for ASCII and false from 0x80), `proven_ascii_upper` and
    `proven_ascii_digit_value`. `proven_ascii_lower` moved here from `u8str.h`, which includes
    `bytes.h`, so no include changes; `PROVEN_INDEX_NOT_FOUND` moved to `types.h`.
  - `proven_err_name` and `proven_err_message` (`error.h`): C's strerror for `proven_err_t`.
  - `proven_u8str_view_parse_u64`, `_u32`, `_i64`, `_i32`: integers in any base from 2 to 36, the
    contract of the u16 parsers.
  Manual chapters 1, 3 and 4 (both editions) with two new runnable examples each edition,
  appendix D, the freestanding table and the `xcv_` aliases; `tests/test_unit_libc_gaps`.
- The rest of `math.h`'s exact functions (`float_ops.h`, RFC-0058), binary64 and binary32:
  `proven_float_remainder` and `_remquo` (IEEE 754's remainder; a zero result has x's sign, which
  glibc gets wrong when y is the smallest subnormal), `_nextafter`, `_modf`, `_ilogb` (with
  `PROVEN_FLOAT_ILOGB_ZERO`, `_NAN`), `_logb`, `_fdim`, `_round_to_i64` and `_rint_to_i64` (C's
  llround and llrint, `PROVEN_ERR_OUT_OF_BOUNDS` instead of an unspecified value). Checked against
  glibc on 20 million pairs of each, edges and subnormals included.
- `numfmt.h` (RFC-0058 D-19): numbers written and read with a place's conventions, as a value
  instead of C's process-wide locale. A `proven_numfmt_t` is the decimal mark, the group
  separator (any UTF-8), the group sizes from the right and the minus sign; presets
  `proven_numfmt_c`, `_en`, `_de`, `_fr`, `_ch`, `_in`. `proven_numfmt_u64`, `_i64`, `_f64`
  (correctly rounded decimals) write, refusing a short buffer; `proven_numfmt_parse_i64` and
  `_parse_f64` read. `{}` and the parsers stay locale-independent.
- `float_env.h` (proven_math, RFC-0058 D-18): the floating-point environment as a value. A
  `proven_float_env_t` holds a rounding direction (`PROVEN_ROUND_NEAREST`, `_TOWARD_ZERO`, `_UP`,
  `_DOWN`) and the five IEEE exception flags, sticky; `proven_float_env_add`, `_sub`, `_mul`,
  `_div`, `_fma`, `_sqrt`, `_rint`, `_to_i64`, `_to_float32`, `_from_i64` and their
  `proven_float32_env_` forms round in it and raise into it, and touch nothing else - the
  processor's mode is neither read nor changed. By the integer core, so the same bits and flags on
  every target; underflow judged after rounding (x86, RISC-V). Checked against the x86-64
  processor in every direction on 3 million operations of each format, bits and flags.
  `float_ops.h`'s integer core now carries the direction through; its nearest-even results are
  unchanged (`tests/test_unit_float_arith` against the instruction). Manual chapter 8 (both
  editions) with an interval-arithmetic example; `tests/test_unit_float_env`.
- The rest of `math.h`'s transcendental functions (`float_math.h`, proven_math, RFC-0058 D-17),
  binary64 and binary32, correctly rounded as the first seven are: `proven_float_exp2`, `_exp10`,
  `_expm1`, `_log2`, `_log10`, `_log1p`, `_cbrt`, `_hypot`, `_asin`, `_acos`, `_atan`, `_sinh`,
  `_cosh`, `_tanh`, `_asinh`, `_acosh`, `_atanh` and their `proven_float32_` forms. The FPU path
  is CORE-MATH's code for each (34 more files in `math/src/cm`, ported as before); the integer
  path is the library's own (0.5-10 us a call on x86-64), with the exact and halfway results found
  by integers first (`exp10(23)` is a tie, to even; `hypot` wholly by integers). Checked against
  MPFR on both paths: every CORE-MATH list of hard-to-round inputs for them (about four million),
  every 61st binary32 input, two million random inputs per function and format, natively and
  under WebAssembly. Manual chapter 8 (both editions), the freestanding table (stack up to about
  7.5 KiB on Cortex-M3), the `xcv_` aliases; `tests/test_unit_float_math` with 149 special rows
  and about 3,500 vectors.
- `complex.h` (proven_math, RFC-0058 D-20): C's `<complex.h>` as a pair of values.
  `proven_complex_t` (two binary64 parts) and `proven_complex32_t`, built by `proven_complex()`;
  `proven_complex_add`, `_sub`, `_mul`, `_div`, `_abs`, `_arg`, `_conj`, `_proj`, `_exp`, `_log`,
  `_pow`, `_sqrt`, `_sin`, `_cos`, `_tan`, `_asin`, `_acos`, `_atan`, `_sinh`, `_cosh`, `_tanh`,
  `_asinh`, `_acosh`, `_atanh` and their `proven_complex32_` forms (computed in binary64, each
  part rounded once). Each is a fixed formula of correctly rounded operations, so the same bits on
  every target; not correctly rounded as a whole: the largest error measured against GNU MPC,
  part by part, is 0.5-4.6 units of the last place (`pow`, as `exp(w log z)`, grows with
  `w log z`). C23 Annex G's branch cuts and special values; nothing overflows or underflows on
  the way to a result in range. Manual chapter 8 (both editions), the freestanding table, the
  `xcv_` aliases; `tests/test_unit_complex` (Annex G's rows, exact results, a hash of every
  function's bits).
  - `proven_complex_from_c`, `proven_complex_to_c`, `proven_complex32_from_c` and
    `proven_complex32_to_c`: to and from `double _Complex` and `float _Complex`, the parts
    moved bit for bit, without `<complex.h>` or libm. Declared only where the compiler has
    `_Complex` (not under `__STDC_NO_COMPLEX__`, in C++ or with Microsoft's own compiler), and
    `PROVEN_HAVE_C_COMPLEX` says so.

- Manual chapter 15 (both editions), "A coroutine per connection": a session coroutine per
  connection that drives chapter 6's reader, on the loop as it is - a reason written before
  every return of 0, a ready queue inside the requests with one `proven_loop_post` a pass,
  read first and then park on a receive of zero bytes, and only a step closes, so `closed` may
  free the request. A worked example, `manual/examples/{en,ko}/ex_15_coro.c`, checks that the
  sessions take turns, that a waiting one is never stepped, and that nothing reaches a request
  after its `closed`. It stays a pattern, with no `loop.h` API (RFC-0057), because measured
  against parsing in `received` it did not show the bar set for an API met: 0.88-0.98 of the
  throughput and a p99 1.03-1.19 times as long with every connection busy (the bar: 0.95 and
  1.10), on a machine that was not quiet, and 0.77-0.89 and about 1.2 us more per reply with
  one message at a time.

### Fixed

- The `xcv_` alias appendix (manual chapter 7, both editions) is regenerated from
  `include/proven/alias_xcv.h`: it had fallen 89 rows behind the header (the binary32 math
  functions among them) and showed `XCV_VERSION_ENCODE`'s expansion cut at a comma. 1884 aliases.

## [0.121.1] - 2026-11-27

### Changed

- The web edition of the manual (`scripts/site_pages.py`, `scripts/site_root.py`,
  `site/manual.css`) takes the site's menu bar and settings, as the landing page
  rubidus-api.github.io has them (the site's design rules): from the left the menu button, back and where the
  reader is, then the items (contents, previous, next, PDF, the repository, the site), which move
  into the menu on a window of 900 or less; in the menu the search, this page's sections, the
  language, the theme (system, light, dark), the text width (960 by default, or the window's)
  and the layout (auto, wide, narrow), kept under the site's storage key so a choice holds
  across the site. The colours are the site's document palette; focus is a visible 2 px outline;
  only short background changes move, none with reduced motion. The colour pickers of the old
  settings are gone. What it does not follow, and why, is at the head of `site/manual.css`.

### Fixed

- `PROVEN_CORO_AWAIT` (`coro.h`) warned under `-Wextra` (`-Wimplicit-fallthrough`, gcc and
  clang), and so failed a `-Werror` build: storing the resume line falls into its `case`
  label on purpose, now marked `[[fallthrough]]`. The expansion is otherwise the same. Found by
  the new chapter 6 example; `tests/test_unit_coro` now uses `AWAIT`, which the strict modes
  build with `-Werror`.

### Changed

- README (both languages) and chapter 0 section 6: the list of what proven still takes from the C
  library made complete from the built objects' undefined symbols (v0.121.0 named only part of
  it): also `calloc`, `memcmp`, `memchr`, `strlen`, `getenv`, `remove`, `rename`, `errno`, and the
  system-call wrappers on POSIX.

### Added

- Manual chapter 6 (both editions): waiting for another coroutine - a parent that puts the
  child's step in its `PROVEN_CORO_AWAIT`, the two rules (one driver; done is sticky) and the
  trap (`AWAIT(PROVEN_CORO_IS_DONE(&child))` never steps it), with a runnable example
  (`manual/examples/{en,ko}/ex_06_coro_await.c`, a reader of a two-byte length that takes its
  bytes as they arrive). `tests/test_unit_coro` checks the step counts and the sticky done.

## [0.121.0] - 2026-11-27

### Changed

- README (both languages), chapter 0 section 6 and the manual's first page say what the project
  is now: an attempt to rebuild the C library as a whole, from the bottom up, in a modern style
  for C23 and after - begun as allocators passed in and strings with a length, mixed into
  ordinary C programs, and once described as "not a libc replacement". They also say where it
  still stands on the C library: the default allocator (`malloc` and its family), `memcpy`,
  `memmove` and `memset`, the C runtime's startup, and the platform's threads.

- `float_math.h` on WebAssembly takes the FPU path (CORE-MATH's code) instead of the integer
  path: the same bits, under Node.js binary32 about 10-35 ns a call (was 1.0-5.4 us) and
  binary64 30 ns to 1.9 us (was 1.4-6.9 us). wasm has no fused multiply-add: fma(a, b, -a*b) is
  computed exactly by Dekker's product, any other fma by `float_ops.h`'s integers. A wasm module
  grows by about 200 KB (`PROVEN_FLOAT_MATH_SMALL=1` leaves the path out). clang lowers the
  code's `__int128` arithmetic to `__multi3`, `__lshrti3` and `__ashlti3` there; the new
  `math/src/cm/cm_rt_wasm.c` defines them, weak, for a `-nostdlib` link (a hand-listed build
  takes it with `math/src/cm/*.c`). Checked in the wasm module against GNU MPFR on every list
  of hard-to-round inputs and every 509th binary32 input, and by a hash of the output bits of
  3.25 billion inputs (every 7th binary32 pattern, 20 million random ones of each binary64
  function and of binary32 atan2 and pow) against the native gcc and clang builds: equal.
- `float_math.h`'s FPU path is compiled with contraction within an expression
  (`-ffp-contract=on`), which CORE-MATH's code allows: x86-64, gcc, binary32 pow 21.2 to 15.2
  ns, atan2 15.8 to 11.8, binary64 exp 10.3 to 8.7; now 0.65-1.9 times glibc's libm in both
  formats. The same bits: every list of hard-to-round inputs and every 61st binary32 input
  checked against MPFR with gcc 14 and 16 and clang 19 and 23.
- `float_math.h` on its FPU path (x86-64 with FMA and AVX2, AArch64): the arguments' and
  results' bits are taken inline, no longer by calls into `float_ops.c`, and CORE-MATH's
  `round`, `fmax` and `fmin` are inline functions with `float_ops.h`'s results. The same bits;
  x86-64, ns a call, binary64: exp 12.8 to 10.3, log 16.9 to 8.6, sin 15.0 to 13.9, cos 14.9 to
  13.6, tan 38.1 to 36.3, atan2 27.6 to 18.8, pow 30.6 to 29.0; binary32 5 to 29 % less. Checked
  again against GNU MPFR on every list of hard-to-round inputs and every 61st binary32 input,
  gcc and clang builds.

### Fixed

- `tests/test_unit_float_ops` did not build under Clang 23's `-Werror` (`-Wunused-but-set-global`
  on an unused counter). Tests only.

## [0.120.0] - 2026-11-27

### Added

- **proven_math**, a fifth library under `math/` (`math/include/proven/`, `math/src/`, umbrella
  `math/include/proven_math.h`): the floating-point operations with the same bits on every
  target. `float_ops.h` below is in it, and `PROVEN_FLOAT_SOFT` is in its `math_config.h`. Like
  proven_crypto and proven_codec it stands on the base's public headers alone, and `proven.h`
  includes it when `math/include` is on the include path. A hand-listed build adds
  `-Imath/include`, `math/src/*.c` and `math/src/cm/*.c`. Decimal parsing and formatting of floats
  (`float_parse.h`, `float_format.h`) stay in the base.

- `proven_crc64` and `proven_crc64_update` (`hash.h`, asked by FultaArc): CRC-64/XZ (ECMA-182,
  reflected), the check xz writes, the same shape as CRC-32's pair. Slicing-by-8 tables (16 KiB;
  `PROVEN_CRC64_SMALL=1` keeps one 2 KiB table), and carry-less-multiply folding where the
  processor has it. 100 MiB in 64 KiB calls: 13.5 GB/s folded, as liblzma's `lzma_crc64`
  (13.7 GB/s); 1.8 GB/s on the tables.
- `float_ops.h` (RFC-0054, asked by Pinax): binary64 operations that have one right answer and
  give it on every target - `proven_float_sqrt` (correctly rounded; the IEEE instruction on
  SSE2, AArch64 and WebAssembly, an integer root with the same bits elsewhere),
  `_floor` `_ceil` `_trunc` `_round` (halves away) `_rint` (halves to even), `_fabs`
  `_copysign`, `_fmin`/`_fmax` (a number wins over a NaN, -0 below +0), `_fmod` (exact),
  `_frexp`/`_ldexp`, `_from_i64`, `_to_i64` (`PROVEN_ERR_OUT_OF_BOUNDS` outside
  [-2^63, 2^63) and for NaN), `_is_nan` `_is_inf` `_is_finite`, `_to_bits`/`_from_bits`.
  On the bits with integers: no libm, no `errno`, no effect of `-ffast-math` or
  `-ffp-contract`; freestanding. A NaN given keeps its payload, quieted; a NaN made is
  `0x7FF8000000000000`. On 32-bit x86 a signalling NaN does not survive any function's
  return (the calling convention returns floats in the x87 register, which quiets it); quiet
  NaNs and their payloads are kept there too. Tested against bit tables and, on random inputs,
  references computed another way (`tests/test_unit_float_ops`; on 32-bit x86, the Windows test
  VM's i686 and `gcc -m32`, with quiet NaNs for the signalling rows and no binary64 reference
  from the x87 operators, which round twice).
- `float_ops.h` arithmetic and binary32 (RFC-0055), for targets without an FPU or with a
  single-precision one: `proven_float_add` `_sub` `_mul` `_div` `_fma`, `_compare` `_eq` `_lt`
  `_le` `_unordered`, `_to_float32`/`_from_float32`, `_from_i32` `_from_u32` `_from_u64`,
  `_to_i32` `_to_u32` `_to_u64`; and `proven_float32_*`, every one of these and of RFC-0054's
  functions for `float`. Correctly rounded to nearest even, subnormals in full, fma and the
  binary32 results rounded once. The instruction where it is IEEE by construction (x86 SSE2,
  AArch64 by inline assembly; ARM VFP, RISC-V F/D and WebAssembly by the operator, not under
  x87 evaluation; fma only where the target says it is fused; none of them under
  `-ffast-math`, whose startup code turns on flush-to-zero), an integer
  implementation with the same bits elsewhere that needs no soft-float runtime. A NaN result
  is the first NaN operand quieted, or `0x7FF8000000000000` (`0x7FC00000`), whatever the
  instruction made. No exception flags; the instruction path assumes the default rounding mode
  and no flush-to-zero. `PROVEN_FLOAT_SOFT=1` (`math_config.h`) makes every function take the
  integers, the square root included. Tested against this host's SSE and FMA instructions on
  inputs weighted to the edges, fma also against Dekker's exact product error
  (`tests/test_unit_float_arith`); the AArch64, ARM, RISC-V and WebAssembly branches were
  compiled with `clang --target=`, not run (AArch64's operand order checked by disassembly). On
  armv6-M and RV32 without M the integers call the compiler's 64-bit shift and multiply
  helpers; no floating-point or division helper on any target.
- `float_math.h` (RFC-0056, proven_math, asked by Pinax): `proven_float_exp`, `_log`, `_pow`,
  `_sin`, `_cos`, `_tan`, `_atan2` and their binary32 forms `proven_float32_*`, correctly
  rounded to nearest even - the one right answer, so the same bits on every target and in every
  build, and the same as any other correctly rounded library. Special values as C23 Annex F says;
  NaNs as `float_ops.h` (a signalling NaN to `pow` with `y = 0` or `x = 1` comes back quieted, as
  IEEE 754 says); the trigonometric functions reduce exactly for every finite argument. Two
  paths with the same bits:
  - the FPU path: CORE-MATH's code (MIT, ported in `math/src/cm`; `THIRD_PARTY_NOTICES.md`), on
    x86-64 with FMA and AVX2 (chosen at run time in a hosted build) and on AArch64: 10-39 ns a
    call on x86-64, 1.0-3.0 times glibc's libm, which is not correctly rounded;
  - the integer path: this library's own multiple-precision integer arithmetic with Ziv's
    rounding test - 192-bit tables and fixed-point series at the first level - everywhere else
    and with `PROVEN_FLOAT_SOFT=1` or the new `PROVEN_FLOAT_MATH_SMALL=1` (which leaves out the
    FPU path's code). No FPU and no soft-float runtime; 0.7-4.9 us a call on x86-64, about
    40 KiB of code and tables on a 32-bit target.
  Checked against GNU MPFR on both paths: every input of CORE-MATH's lists of hard-to-round cases
  (about 9.4 million, the binary64 functions and binary32 `atan2` and `pow`), every 61st binary32
  input of `exp`, `log`, `sin`, `cos`, `tan` on the FPU path (70 million each) and every 251st on
  the integer path (17 million each), and random inputs; `tests/test_unit_float_math` carries about 1,350 of them
  with MPFR's results and checks the two paths against each other. The FPU path passed the lists
  built by gcc (`-std=c23` and `-std=gnu23 -O2`, `-O3 -march=native`) and clang; the integer path
  also ran under WebAssembly (Node.js, 562,096 inputs with MPFR's results). The integer path's
  error, measured at every Ziv level against the next, is at most 1 unit of the last place
  against the 4 its rounding test allows. The AArch64 FPU path is compiled, not run.
- `proven_http_stream_respond_borrowed` (RFC-0053 phase 2): `proven_http_stream_respond` without
  the copy - the body must stay valid until `on_done`. Over HTTP/2 in the clear it is sent from
  the caller's memory (frame headers in the engine, the body lent between them), and `on_done`
  comes once the server no longer needs it: after its last byte was written or when the
  connection is gone, which may be after the response ended. Over HTTP/1.1, TLS, HTTP/3 and
  when compressed it is copied, under the same rule. Under h2load: 1.21-1.52 x the requests a
  second of `proven_http_stream_respond` (64 KiB and 1 MiB bodies), 0.92-1.62 x libnghttp2's.
- HTTP/2: the last piece of a response body carries END_STREAM itself, instead of an empty DATA
  frame after it.

### Changed

- `proven_crc32_update` folds with PCLMULQDQ (x86) or PMULL (AArch64) where the processor has
  it, chosen at run time and used only after a self-test gives the tables' answer; the result
  is unchanged on every length and alignment, the build flags too (per-function target
  attributes). 100 MiB in 64 KiB calls: 2.6 to 13.5 GB/s, 4 times zlib 1.3.1's `crc32_z`;
  in 256-byte calls 7.7 GB/s. The freestanding build keeps the tables. Asked by FultaArc.
  A build that lists its sources by hand adds `platform/proven_sys_crc.c` (hosted builds);
  without it `hash.c` does not link.
- HTTP/2 in the clear on the event-driven server and client (`net/src/http_event.c`,
  `net/src/http_event_client_h2.c`, `net/src/loop.c`): when nothing waits for the socket, all
  of the connection's pending output is offered to it in one write; the 32 KiB bound now limits
  only what the loop holds of what the socket did not take, not what one write may carry. A
  1 MiB response took 33 `send` calls and now takes about one. Under nghttp2's h2load (one
  server core, loopback, median of three): 64 KiB bodies 1.39 x and 1 MiB bodies 1.35 x the
  requests a second of before; heads unchanged. Public API, wire format and memory bounds
  unchanged; TLS connections unchanged.
- HTTP/2 in the clear on the event-driven server (RFC-0053 phase 1, `net/src/h2_conn.c`,
  `net/src/http_event_h2.c`): a response body the driver keeps because it is over the output
  bound is lent to the engine, which sends it in place between the frame headers, gathered into
  writes of up to 128 pieces, instead of copying it a second time. Under h2load on a loaded
  machine no row was slower and no response took more writes (1 MiB bodies at a 2 MiB bound:
  1.19 x the requests a second, within a wide spread). Public API, wire format, `on_done`'s
  timing and memory bounds unchanged; TLS connections unchanged.
- HTTP/2 on the event-driven server (`net/src/http_event_h2.c`): a connection writes at most
  1 MiB each time the loop calls it, then lets the loop's other connections have their turn
  and is called back behind them. Where the socket takes all it is given (loopback, a fast
  network), a connection that owed ten 1 MiB answers wrote all ten before the loop moved on,
  and the requests of the others waited unread: under h2load, 1 MiB bodies on ten
  connections, one connection made twice the requests of another and the 99th percentile of
  a request's time was 59-60 ms against a median of 13-14 ms. Now every connection makes the
  same number, and the 99th percentile is 25 ms against a median of 20 ms (libnghttp2's server:
  38-39 ms against 30-31), the requests a second unchanged. Public API, wire format, memory
  bounds and the number of writes unchanged.

- Manual chapter 17 (both editions), section 5: a table of the published HTTP/2 denial-of-service
  attacks (CVE-2016-6581, CVE-2019-9511 to 9518, CVE-2020-11080, CVE-2023-44487, CVE-2025-8671, the 2024
  CONTINUATION flood), each with the bound that answers it and the test that drives it.
  `test_unit_h2_conn` gains the rows that had none: unread SETTINGS acknowledgements, a PRIORITY
  flood, empty names and empty values, an empty HEADERS frame, resets this side is made to send.

### Fixed

- The build's repository check ran again: since the maintainers' script moved, every `./nob`
  mode logged `[PROJECT_CHECK][SKIP] reason=not-present` and passed. `./nob` now runs the
  maintainers' script where there is one and `scripts/check-docs.py` (the public half: no
  private file in the public tree, no local path or key, no link followed by `(`) where there
  is not; `scripts/check-docs.py` itself no longer fails for a script it cannot have, and
  `scripts/release.sh` runs the same check.
- Manual chapter 17 (both editions) listed extended CONNECT (RFC 8441) under "Not here"; it is
  there since v0.56.0 (`enable_connect_protocol`, chapter 15's `http2_websocket`).
- Manual chapter 17 (both editions) also said that the event-driven server passes no trailers and
  that WebSocket needs HTTP/1.1: both are there (trailers since v0.107.0, `proven_http_stream_trailers`
  and `proven_http_stream_end_trailers`; WebSocket over HTTP/2 with `http2_websocket`).

### Security

- HTTP/2 floods that cost the server far more than the peer, each now bounded (measured on
  the engine alone against small requests, a byte fed for a byte); HTTP/3 shares the first's
  fix for its field sections:
  - The HPACK bomb (CVE-2016-6581's attack): past `max_header_list_bytes` a header block was
    still read to its end, and each one-byte reference to a large table entry copied it - 30
    to 55 times a request's cost. A field from the table is now counted, not copied, past the
    limit, and `proven_hpack_decode` refuses a block whose decoding would copy more than four
    times the larger of its scratch and `max_list_bytes` plus twice the block
    (`PROVEN_ERR_INVALID_FORMAT`; in HTTP/2 `COMPRESSION_ERROR`). QPACK field sections count
    the same way past the limit.
  - Data dribble (CVE-2019-9511): each SETTINGS frame raising INITIAL_WINDOW_SIZE by one
    drew a one-byte DATA frame from every waiting stream - 36 to 156 times a request's cost.
    DATA frames a window cuts below 256 bytes now count against the frames the peer sends;
    past 4 x `max_concurrent_streams` + 64 the connection ends with `ENHANCE_YOUR_CALM`.
  - INITIAL_WINDOW_SIZE changed over and over (as in CVE-2020-11080): each change moved
    every open stream, up to 5 times a request's cost at 1,000 streams. A connection now takes
    32 x `max_concurrent_streams` stream moves, a stream that ends properly giving 16 back;
    past that, `ENHANCE_YOUR_CALM`. An entry that changes nothing costs nothing.
- HTTP/3: the QPACK encoder stream's Duplicate (one byte) copied a whole table entry out and
  in again, about 1,000 times a small insert's cost per byte at the default 4,096-byte table.
  The bytes encoder instructions copy now count against sixteen for each byte of the stream;
  past four times the table size allowed, `QPACK_ENCODER_STREAM_ERROR`. Measured after:
  1.5 times a small insert, the table made again included. An instruction that arrives in
  pieces is now decoded once it is whole: before, each piece decoded its name again - a
  2,000-byte Huffman name fed a byte at a time cost 2,050 ns a byte, now 38.

## [0.119.3] - 2026-11-21

### Changed

- Zstandard decoder (`codec/src/zstd.c`, `codec/src/proven_internal_zstd.h`): eliminated Clang 23
  `-O2` register spills and improved GCC 16 `-O2` across all 12 benchmark streams (best of 7
  interleaved `perf stat` cycles vs `libzstd 1.5.7`, byte-identical output; public API, wire
  format, and memory bounds unchanged): force-inlined hot bit-reader, table, and copy helpers
  (`ZSTD_HOT`/`ZDEC_HOT`), moved sequence decoding into a fast branchless loop while >= 24 source
  bytes remain (with four separate `ZSTD_UNLIKELY` bounds checks, GCC `b.used <= 64` loop guard,
  and Clang preheader guard), and kept `literals`/`sequences` non-inlined under Clang to avoid
  combined-frame spills (`0.89-0.98x` of `libzstd` on Clang 23, `-12.1%` to `-16.6%`; `0.89-1.09x`
  on GCC 16, `-1.6%` to `-4.9%`).
- Brotli decoder (`codec/src/brotli.c`): reduced cycles per byte by `17.0-25.2%` on GCC 16 `-O2`
  (`1.00-1.20x` of `libbrotli 1.2.1`) and `19.4-27.2%` on Clang 23 `-O2` (`1.01-1.24x`; text q5/q9
  now `1.00-1.02x` on both compilers; byte-identical output; public API, wire format, and memory
  bounds unchanged) via a 704-entry `CMD_LUT` with single-shift extra-bit extraction, `mask_bits()`
  (`bzhi` under BMI2), hoisted hot state locals, fast skip when `insert == 0`, 3-literal fast
  batching with conditional tail refill, branchless `dx_bits` distance extra lookup and conditional
  refill, inline non-wrapping `d >= 16` copy loops, root-table store unrolling for 6-8-bit codes
  in `build()`, `STEP8` copy step lookup, and `realloc_fn` buffer growth in `room()`/`tab_room()`.

## [0.119.2] - 2026-11-21

### Fixed

- Fixed-buffer UTF converters (`utf.h`, all six: `proven_utf8_to_utf16`, `proven_utf16_to_utf8`,
  `proven_utf8_to_utf16_lossy`, `proven_utf16_to_utf8_lossy`, `proven_utf8_to_utf16_partial`,
  `proven_utf16_to_utf8_partial`) now reject any byte overlap between `src` and the declared output
  `[out, out + out_cap * sizeof(elem))` with `PROVEN_ERR_INVALID_ARG` (leaving `out` untouched and
  output counts at 0), returning `PROVEN_ERR_OVERFLOW` when `proven_u16` byte sizing overflows
  `proven_size_t`, matching the disjoint-buffer contract of the growable `_append_to_*` forms.
  `utf8_to_utf16_lossy_run` and `utf16_to_utf8_lossy_run` also enforce `out_cap` during their
  conversion pass, closing an out-of-bounds write risk when an overlapping buffer changed unread
  input between the measuring and writing passes.
- `tests/test_docs_manual_symbols`: raise `MAX_SYMS` from 1200 to 4096 and assert that none of
  the symbol tables overflow (at 1205 distinct `manual/` mentions, the 1200 cap silently
  dropped symbols depending on directory-read order).

## [0.119.1] - 2026-11-19

### Fixed

- `proven_chacha_rng_t` with `PROVEN_CHACHA_RNG_RESEED_EVERY_MIB`: where an epoch drawn whole on
  eight lanes (AVX2) ended at the wrap of the block counter's low word - once in 2^32 blocks,
  256 GiB - the high word was stepped twice, so the counter no longer matched the one of the
  same draw made in smaller pieces. It is stepped once. Found by rubrapack's review; a test sets
  the counter there.
- The exact `%e`/`%g` digits (internal `proven_float_scaled_round_sig_digits`) need room for
  one digit more than asked, which since v0.114.2 the single division builds whenever the
  exponent's estimate is one low (10, 12, 100, ...), not only on a rounding carry: the check
  asked for one byte too few, so a buffer of exactly digits + NUL failed for some values and
  not others. It now asks for digits + 2. The formatters' own buffers were always far larger:
  no output changes. Found by rubrapack's review.

### Changed

- The vector ChaCha keystream (`proven_sys_random.c`) wipes its state with `memset` and a
  barrier, as `secure_zero` does, instead of a byte loop the compiler had to widen (it did at
  -O1 and up; not at -O0).

## [0.119.0] - 2026-11-19

### Added

- Zstandard encoder levels 20 to 22 (zstd.h; RFC-0052): level 19 with libzstd 1.5.7's larger
  tables for them (hashes of 2^23 to 2^25 entries, trees of 2^24 to 2^26 positions, 128, 128 and
  512 nodes compared; for a whole buffer of 256 KiB or less its 1,024 to 8,192) and, with a
  `window_log` of 0, its windows of 32, 64 and 128 MiB. A frame streamed at those levels with their
  own window - or a whole buffer above 8 MiB - states a window that the default decoder and
  `proven_zstd_decode_all` (8 MiB) refuse: it needs a decoder made with a `window_max` that large.
  Memory: 160, 320 and 640 MiB of tables (8 MiB with a 512 KiB window) and, for a stream, an input
  buffer of 48 to 192 MiB. Sizes, at level 22 against level 19 at its default window: 0.973 to
  0.996 on 1 to 5 MB inputs, half on 40 MiB repeating from 20 MiB back; against libzstd's level 22,
  1.003 to 1.013.
- `window_log` up to 30 (1 GiB; it was 23). Offsets from 2^29 take codes 29 and 30, which the
  format's predefined table cannot write: the table choice no longer picks a table that cannot
  write every code of a block. The HTTP servers keep 10 to 23 and levels 1 to 9.

### Changed

- Zstandard level 19 and up parse a frame's first block twice, as libzstd's level 19 does - the
  first time only for what its symbols cost, the second with those prices - when nothing precedes
  the block (no dictionary). **The output of level 19 changes** (1 to 18 do not; every frame is
  decoded by libzstd in the private checks): on 16 to 256 KiB 0.02 to 1.8 % smaller, mostly 0.2
  to 0.6 %, in about twice the time; on 1 to 5 MB 0.01 to 0.04 % smaller, 2 to 21 % more cycles.

## [0.118.0] - 2026-11-19

### Changed

- Zstandard encoder levels 4 to 12 (zstd.h; RFC-0051): every position is kept in rows, as
  libzstd's row match finder, in place of the hash chains - a hash names a row of the last 16
  to 128 positions with that hash (16 where a level compares up to 16 candidates, 32, 64, and
  128 at 11 and 12), a byte more of the hash kept beside each position is compared for a whole
  row at once (SSE2 where the compiler targets it, 64-bit words elsewhere, with the same result),
  and only the positions whose byte agrees are compared, newest first; at the lazy levels (6 to
  12) the row of the position eight ahead is fetched before it is needed. **The output of these
  levels changes** (the format, and levels 1 to 3 and 13 to 19, do not; every frame is decoded
  by libzstd in the private checks); sizes are within -1.1 to +0.6 % of before on seven files
  at the default and the largest window, mostly within 0.2 %. User cycles on the build host,
  gcc -O2, against before (a 5 MB executable, 1 MB of C, 1.7 MB of Markdown): 26 to 42 % fewer
  at level 9 (0.63 to 0.65 of libzstd 1.5.7's speed, from 0.37 to 0.46), 32 to 43 % at 10, 35
  to 50 % at 11, 40 to 53 % at 12, 3 to 29 % at 5 to 8; level 4 19 % fewer on the executable
  and 2 to 4 % more on the C and the Markdown, where its output is 0.4 % smaller. The tables are
  smaller: 648 KiB at levels 4 to 9 (768 KiB at 4 and 1 MiB at 5 to 9 before); for
  proven_zstd_encode_all above 256 KiB 2.6 MiB at 6 and 5.1 MiB at 7 to 9 (3, 6, 6 and 8 MiB);
  at 10 to 12 5.1 MiB with the default window (8 MiB), 20.1 MiB at 10 and 11 and 40.1 MiB at
  12 with the largest (24, 24 and 48 MiB).

### Documentation

- Chapter 16 (en/ko): the DEFLATE speed table and the comparison with zlib measured again -
  since v0.117.3 the compressor runs at 0.95 to 1.07 of zlib's speed, where the text still said
  zlib was about twice as fast; the Zstandard tables and memory at levels 4 to 12 as above.

## [0.117.3] - 2026-11-18

### Changed

- DEFLATE encoder (deflate.h, and so gzip and zlib output): bits go out four bytes at a time,
  the length and distance symbols are table lookups instead of searches, input, output, stored
  blocks and the window's slide are bulk copies, the slide's position update has no branch,
  and a match is compared eight bytes at a time. User cycles on the build host, gcc -O2: 53 to
  57 % fewer at level 1, 22 to 30 % at 6, 1 to 26 % at 9 (a binary, C sources, text); against
  zlib 1.3 in the same process 0.88 to 0.95 of its speed at level 1 (it was about 0.4), 0.76 to
  0.93 at 6, 0.74 to 0.88 at 9 - at level 1 the output is 3 to 6 % smaller than zlib's. The
  output is unchanged byte for byte: every level, format and window size, whole and streamed,
  gives the same bytes and the same count from each call as before.

## [0.117.2] - 2026-11-18

### Changed

- Zstandard decoder (RFC-0050): a sequence whose literals, match and offset lie well inside
  the buffers, the block's limit and the window passes one combined test and is copied as
  libzstd copies (32 bytes at a time; offsets under 8 without a byte loop); the rest take the
  checks there were. Four Huffman streams are decoded five symbols a round with no checks
  inside, as many rounds as every stream has room for; table entries are one load; the
  sequence tables a block describes are built in one pass. User cycles on the build host, gcc
  -O3: 18.6 to 28.1 % fewer (a binary, C sources and text at levels 1, 3, 9 and 19), -O2: 17
  to 28 %; against libzstd 1.5.7 in the same process, 0.89 to 1.07 of its speed (it was 0.72
  to 0.80). Output and verdicts unchanged: the private checks decode 130 streams six ways under
  the sanitizers, and on 60,432 changed streams give libzstd's verdict exactly as before.

### Tests

- `test_unit_zstd`: literal sections and matches of every shape, from this library's encoder.

## [0.117.1] - 2026-11-18

### Changed

- Brotli decoder: each prefix code's table is built in one pass where there is room for the
  largest any code can need (it was counted, then built), and a literal's context is two table
  lookups whatever the mode, instead of a branch on the mode for each literal. User cycles on
  the build host, -O2: 5.7 to 7.5 % fewer (text at qualities 5 and 9, C source at 9, a binary at
  1 and 9); against libbrotli 1.2.1 in the same process, 0.79 to 0.95 of its speed. Output
  unchanged: the private Brotli checks decode 2,242 streams byte for byte and agree with
  libbrotli on 1.4 million changed ones.

## [0.117.0] - 2026-11-16

### Added

- `proven_aes_rng_t` (`aes.h`, proven_crypto; RFC-0049): a cryptographic random generator on
  AES-256 in counter mode, under the ChaCha generator's rules - key erasure every 1 KiB at fixed
  positions (blocks 62 and 63 of each 64-block epoch are the next key; the first 992 bytes are
  the standard AES-256-CTR keystream with a zero IV), handed-out bytes wiped, a new key in a
  forked child when seeded from entropy, the stream a function of the seed alone whatever the
  draw sizes. `proven_aes_rng_seed`, `_seed_ex`, `_seed_from_entropy`, `_seed_from_entropy_ex`,
  `_next`, `_fill`, `proven_aes_rng` (the `proven_rng_t` view); options
  `PROVEN_AES_RNG_NO_ERASURE` (plain AES-256-CTR), `_NO_FORK_RESEED`, `_RESEED_EVERY_MIB`. On
  AES-NI (and the ARMv8 extension) it is the faster generator for bulk: on the build host 1.40
  cycles a byte for 1 MiB fills against the ChaCha generator's 1.76 (kheiron 1.50, OpenSSL's
  `RAND_bytes` 1.05), 2.2 for 256 bytes (ChaCha 4.6), 49 cycles a word from `_next` (ChaCha 67).
  Without AES instructions it runs the bitsliced, constant-time AES: the same bytes, far slower.
- `proven_random_fork_generation()` (`random.h`): a count that goes up by one in every forked
  child (POSIX, `pthread_atfork`), 0 on Windows and freestanding - for a generator outside the
  base library to notice a fork.

### Tests

- `test_unit_aes_rng`: OpenSSL's AES-256-CTR bytes, an independent model of the erasure stream
  drawn whole, in pieces and as words, the plain stream across the 32-bit counter's wrap,
  hardware and bitsliced giving the same bytes, wiping, the reseed every MiB, an inert zeroed
  generator, and fork (POSIX).

## [0.116.1] - 2026-11-16

### Changed

- `proven_chacha_rng_fill` with key erasure: a whole epoch with room behind it in the buffer is
  written straight into it - the key block lands where the next epoch's first block goes, is
  read, and is overwritten by that block before the call returns - instead of half of it being
  made aside, copied and wiped. Fills of 64 KiB and 1 MiB: 2.24-2.30 to 1.74 cycles a byte on the
  build host (quiet; cycles:u, best of three; the plain stream 1.56-1.59). The stream is
  unchanged.

### Documentation

- `random.h` and manual chapter 5 (both languages): "One seed, one use" - why a deterministic
  generator is safe while its seed is secret and used once, what a repeated nonce, ECDSA nonce or
  token costs, and the ways a seed gets used twice: a forked child (handled for generators seeded
  from entropy), a seed of one's own (no fork protection), a copied struct, a restored or cloned
  VM snapshot or a process checkpoint (not handled), a stored seed.

## [0.116.0] - 2026-11-15

### Changed

- **Behaviour: `proven_chacha_rng_t` erases its key** (RFC-0048; `random.h`). The stream is cut
  into epochs of 16 blocks (1 KiB of keystream): the last block of each is not handed out - its
  first 32 bytes become the next epoch's key, and it is wiped - and bytes handed out are wiped
  from the generator's `block`. Whoever later reads the generator's memory can recompute at most
  what the current epoch gave out (under 1 KiB), not what came before. The stream is still a
  function of the seed alone, however it is drawn, and its first 15 blocks (960 bytes) are RFC
  8439's keystream as before; **from byte 960 on, the same seed gives different bytes than in
  earlier releases.** `PROVEN_CHACHA_RNG_NO_ERASURE` (with the new `proven_chacha_rng_seed_ex`)
  gives the earlier stream exactly.
- **Behaviour: a generator seeded by `proven_chacha_rng_seed_from_entropy` takes a new key in
  a forked child** (POSIX, through `pthread_atfork`), at its first draw there, so parent and
  child never hand out the same bytes; `PROVEN_CHACHA_RNG_NO_FORK_RESEED` turns it off. If the
  entropy source fails in the child, the key is derived from the old one and the process id:
  distinct from the parent's stream, not secret from it. A generator seeded with bytes of the
  caller's own is reproducible and is not reseeded. A raw `clone` or `vfork` is not seen.
- The library's own WebSocket clients (`ws_conn.c`, `ws_event.c`) seed their mask generators
  with `proven_chacha_rng_seed_from_entropy`, so a forked child does not repeat its parent's
  mask keys.
- Cost, measured on the build host (AVX2, GCC 16 -O2, time-stamp counts per byte, a shared host
  under load): 1 MiB fills about 1.8 against 1.7; 8 to 256-byte draws and
  `proven_chacha_rng_next` within the noise; a draw of exactly 1 KiB about twice as long (2.9
  against 1.5), since each crosses an epoch's end.

### Added

- `proven_chacha_rng_seed_ex` and `proven_chacha_rng_seed_from_entropy_ex`, with the options
  `PROVEN_CHACHA_RNG_NO_ERASURE`, `PROVEN_CHACHA_RNG_NO_FORK_RESEED` and
  `PROVEN_CHACHA_RNG_RESEED_EVERY_MIB` (off by default: mixes 32 bytes from the entropy source
  into the key every 1 MiB of keystream, as OpenBSD's `arc4random` does).
- `proven_random_fast_bytes(buf, len)`: cryptographically strong bytes from a ChaCha generator
  of the calling thread's own, seeded from the entropy source at the thread's first call (key
  erasure and the fork rule apply); no system call after that. For 1 KiB it took about a
  quarter of `proven_random_bytes`'s time on the build host; on Linux with kernel 6.11 and
  glibc 2.41 or later the two are close for a few bytes (`getrandom` runs in user space there).
  In a freestanding build it is `proven_random_bytes`.
- AArch64: ChaCha keystream four blocks at a time with NEON, and one block in its row form, for
  `proven_chacha_rng_fill` and `_next` (little-endian, GCC or Clang, hosted;
  `PROVEN_SYS_CHACHA_DISABLE` turns it off). Checked with `test_unit_rng` built by
  aarch64-linux-gnu-gcc and run under qemu-aarch64; **not timed on ARM hardware** (none here).

### Tests

- `test_unit_rng`: the erasure stream against an independent model, drawn whole, in pieces of
  fourteen sizes and as words; `NO_ERASURE` against the plain keystream; wiping of what was
  handed out; the key replaced at an epoch's end; reseeding every MiB with and without the
  option; `proven_random_fast_bytes`; and fork (POSIX): different bytes in parent and child when
  seeded from entropy, the same with `NO_FORK_RESEED` or a seed of one's own. Switching off the
  fork check or the wiping fails the test.

## [0.115.0] - 2026-11-15

### Changed

- **Behaviour: a WebSocket send that loses the connection no longer calls `on_closed` inside
  the call** (`ws_event.h`; on the server and on a client). When `proven_ws_stream_send`,
  `_send_piece` or `_ping` answers `PROVEN_ERR_RESET` because the transport refused the frame
  during the call (a socket error, or no memory for the output), `ws` stays valid: every send,
  piece and ping on it answers `PROVEN_ERR_RESET`, close, pause and resume do nothing, and
  `on_closed` is called once from the loop's next turn, with 1006 (or the code of a close
  already sent) and the error met. `proven_ws_stream_abort` calls the waiting `on_closed` at
  once, inside the call, and so does `proven_http_event_server_destroy`. Another WebSocket on
  the same HTTP/2 connection that the loss ends is treated the same. Before, `on_closed` ran
  inside the send, so a caller that did anything after a send had to ask whether its state had
  just been freed (a deployed server re-entered its own flush that way, and this library's own
  client test used freed state). **What to change:** code that, on `PROVEN_ERR_RESET` from a
  send, treated the connection as already gone and freed its state must leave that to
  `on_closed`; code that stopped using `ws` at that answer needs no change. Nothing is
  allocated when a loss is put off (the loss is often a failed allocation): the pending end is
  kept in fields a connection without its transport no longer reads, and one timer per server
  (or client) runs them, so an idle connection on the server holds what it held - 984 bytes
  plain, 1,016 compressed without takeover, measured by `test_unit_ws_event`; a client's
  connection holds that timer and its count behind its struct, about 80 bytes more on 64-bit.

### Tests

- `test_unit_ws_event`: a send that loses the connection, with an allocator that refuses during
  a 16 MiB send - from outside the loop and from inside `on_message`; then left to the loop,
  aborted, closed, or the server destroyed before the loop turns. `test_unit_ws_event_client`:
  the same on a client, left to the loop and aborted. With the old behaviour the first fails
  under AddressSanitizer (use after free) and the second fails its check.

## [0.114.4] - 2026-11-15

### Changed

- `proven_chacha_rng_fill` writes whole blocks straight into the caller's buffer, and on x86
  (64-bit and 32-bit, GCC or Clang, hosted builds) computes them on vector lanes chosen at run
  time: eight blocks at once with AVX2, four with SSE2, and a single block with SSE2 for draws
  under 256 bytes and for `proven_chacha_rng_next`. `proven_chacha_rng_next` reads its word from
  the buffered block directly. The stream is unchanged, byte for byte, however it is drawn. User
  cycles a byte on the build host (AVX2, GCC 16 -O2): 10.3 to 1.6 for 1 MiB fills, 12.0 to 3.8
  for 256 bytes, 12.1 to 6.1 for 64; a word from `next`, 196 to 92 (best of three
  on a shared, loaded host; repeat runs varied by up to about 20 %). A freestanding build, or
  another processor, keeps the portable block function. `PROVEN_SYS_CHACHA_DISABLE` turns the
  vector code off, as it does in proven_crypto.
- Checked, no change: the Zstandard 2 GiB and 4 GiB cases (13, levels 1 to 19, dictionaries,
  long-distance matching) all pass: encoded, decoded and compared byte for byte.

## [0.114.3] - 2026-11-14

### Fixed

- Tests: `test_unit_http_server`'s graceful-end case no longer waits without end when the
  server could not take its `/shutdown` connection (seen when an allocation fails on purpose):
  it turns the loop itself, at most 10 s, until the handler has begun the shutdown, and only
  then calls `proven_http_server_run`. `test_unit_http_event_client_h2`'s mixed-limit case
  waits up to 10 s, not 2, for the connection the idle HTTP/2 connection's close lets through
  (it failed once on a loaded machine).
- No library code changed. The Zstandard decoder's second bit reload in one sequence (long
  offsets with long length codes), which no frame from libzstd was seen to need, is now
  exercised by a private check with a hand-written frame; the decoder gives its content back.

## [0.114.2] - 2026-11-14

### Changed

- `%e` and `%g` round to their significant digits with one exact division at the estimated
  decimal exponent; the exponent is no longer settled first by two exact comparisons, each of
  which built a power of five as large as the division's. When the estimate is one too low, the
  quotient's extra digit and the remainder decide the rounding (ties to even) without dividing
  again. The quotient's last limb is written in decimal by machine division, not the general
  big-integer one. 4,066 to 2,718 instructions a call on random bit patterns (0.76 of glibc
  2.41's `snprintf`), 1,768 to 1,333 on everyday values (0.62). Output is unchanged: 32,000,000
  random cases against glibc in four runs, and 250,734 values next to powers of ten, subnormals
  and halfway cases at precisions 0 to 1000, all byte-identical.
- The QUIC engine's receive step lost a statement that did nothing (`amp_rx += 0`).

## [0.114.1] - 2026-11-13

### Changed

- The exact float engine multiplies 64 by 64 bits in one instruction where the compiler has a
  128-bit integer (as the rest of that file already did): `%g` and `%e` on doubles of any
  magnitude take about 40 % fewer instructions (6,850 to 4,060 a call on random bit patterns;
  1,870 to 1,780 on everyday values), and the parsers' exact steps gain the same. Output is
  unchanged. Targets without the type (i686) keep the four 32-bit products.

### Documentation

- `proven_ws_stream_send` (and `_send_piece`, `_ping`): a `PROVEN_ERR_RESET` from a connection
  lost during the call means `on_closed` has already been called inside it; neither `ws` nor what
  `on_closed` freed may be used after the return. This was the behaviour; the header and Chapter
  15 did not say it.

### Tests

- `test_unit_ws_event_client` no longer touches its connection state after a send that answered
  `RESET` (a use after free under an allocation failure, found by the allocation-failure sweep);
  `test_unit_http_event_client_h2` waits for its server a bounded time.

## [0.114.0] - 2026-11-12

printf's `%g` in the formatter (RFC-0046), asked for by a project that prints results with
`%g` and compares them with the C library's. **One breaking change: `{:g}` now means printf's
`%g`; the shortest round-trip form is `{:r}`.**

### Changed

- **`{:g}` is printf's `%g`**: six significant digits by default, `{:.Ng}` N of them (it used to
  ignore N), the fixed or the scientific form by the exponent of the value rounded to them, trailing
  zeros removed - 0.1 + 0.2 is `0.3`, 999999.5 is `1e+06`. It was the shortest form that reads
  back (`0.30000000000000004`), which moves to `{:r}`. **Migrating:** a `{:g}` whose output is
  read back by a program (serialization, a round-trip) becomes `{:r}`; one shown to a person can
  stay.
- Under the printf letters `f`, `e` and `g` infinity and NaN are printf's spellings, `inf`,
  `-inf`, `nan`, and `-nan` for a NaN whose sign bit is set (they were `Inf`, `-Inf`, `NaN`,
  which `{}` and `{:r}` keep). Under a `0` flag infinity and NaN are padded with spaces, as
  printf pads them, in every float form (`{:08}` on infinity was `00000Inf`).

### Added

- `{:G}` and `{:E}` (printf's `%G` and `%E`: `E` in the exponent, `INF` and `NAN`).
- `#` on `{:f}`, `{:e}` and `{:g}`: printf's alternative form (the point always written; `g` keeps
  its trailing zeros). Where glibc 2.41's `%#g` loses the zeros because rounding carried into a new
  digit (`%#g` on 999999.5 gives `1.e+06`), this library writes C17's `1.00000e+06`.
- `{:r}`: the shortest form that reads back. A precision or `#` on it is refused.
- `proven_float_format`: `PROVEN_FLOAT_FORMAT_MODE_GENERAL`, `proven_float_format_options_general()`,
  and the option flags `alternate`, `uppercase` and `printf_specials`.
- The scanner takes scanf's float letters `{:f}`, `{:e}`, `{:E}`, `{:g}`, `{:G}` on a double
  argument, read as `{}` reads it; on any other argument they are `PROVEN_ERR_INVALID_FORMAT`.
- `tests/test_unit_fmt_general`: 660 vectors against C17's rules (equal to glibc's), the
  special values, the refusals, the GENERAL mode, and the scanner's letters with a write-read
  round trip.

## [0.113.0] - 2026-11-10

Cryptography, certificates and compression leave proven_base for two libraries of their own, as
the network code did in v0.111.0 (RFC-0045). Moving a project across:
[docs/migrating-to-proven-crypto-and-codec.md](docs/migrating-to-proven-crypto-and-codec.md).

### Changed

- **proven_crypto** - `crypto/include/proven/`, `crypto/src/`, `crypto/platform/` - holds SHA-2,
  HMAC and the legacy hashes, AES and the AEAD ciphers, key exchange (with finite-field DH), signing
  keys, DER and X.509 certificates (with the system trust store and the test certificate writer).
  **proven_codec** - `codec/...` - holds DEFLATE with zlib and gzip framing, Zstandard and Brotli.
  Each includes only proven_base's public headers and its own, not each other; proven_net now
  stands on both; proven_base includes nothing of either. Header names, function names and outputs
  are unchanged. Umbrellas: `crypto/include/proven_crypto.h`, `codec/include/proven_codec.h`;
  `include/proven.h` includes them when their directories are on the include path.
- **SHA-256, SHA-384 and SHA-512 move from `hash.h` to the new `sha2.h`** (proven_crypto). `hash.h`
  keeps FNV-1a, SipHash-2-4 and CRC-32. Code that uses SHA-2 through `hash.h` alone adds
  `#include "proven/sha2.h"`.
- `random.h` stays in proven_base.
- The system trust store reads `SSL_CERT_FILE` through `proven_env_get`: a value that is not
  valid UTF-8 is no longer taken. `der.c` copies through `proven_mem_copy`/`proven_mem_move`.
  Neither changes what is computed.

### Tests

- `test_portability_module_boundary`: the crypto and codec libraries on the base library's public
  headers and their own, and the base on nothing of either (two planted includes caught).
- `scripts/check-vartime.py` reads `crypto/` (and `codec/`, `net/`); it would have passed on
  nothing with the old paths.

## [0.112.6] - 2026-11-10

Speed only, judged by cycles: P-256 under GCC, and the Zstandard and Brotli decoders.

### Changed

- P-256 under GCC: the field's products and reduction carry through comparisons of 64-bit words
  instead of the high half of 128-bit sums, which GCC compiled with a zeroed register for each sum
  and spilled to the stack. An ECDH shared secret (x86-64, `-O3`, best of nine alternated runs,
  hardware counters): 6 % fewer cycles with GCC 14, 13 % with GCC 16. Clang, 5 % slower that way,
  keeps the earlier form. Branch-free at every optimisation level with both; outputs unchanged.
- Brotli decoder: the command code and the four distance codes of the current block types are
  held as pointers, made again at a block switch, instead of being looked up through the type,
  the context map and the code table at every command - a chain of dependent loads on the path
  from one command to the next.
- Zstandard and Brotli decoders on x86: the block decoder of each is built twice, as the build
  compiles it and once more with BMI2 allowed, and the processor is asked once which to run, as
  the Zstandard encoder already did. Their bit readers shift by amounts held in registers: three
  micro-operations an instruction without BMI2, one with it. With the change above, against
  v0.112.5 (best of seven alternated runs, one core, hardware counters): Zstandard 12 to 14 % fewer
  cycles at levels 3 and 19, Brotli 5 to 10 % at qualities 5 and 11, on C source, text and an
  executable. Output unchanged.

### Tests

- `test_unit_zstd` and `test_unit_brotli`: the vectors and the damage sections run on both builds
  of the block decoder (`proven_zstd_decode_force_plain_`, `proven_brotli_decode_force_plain_`).

## [0.112.5] - 2026-11-10

One change in the library: P-256's field addition and subtraction.

### Changed

- P-256: the field's modular addition and subtraction on named words, each carry the high half
  of a 128-bit sum, in place of loops over arrays. GCC made over a hundred instructions and a
  vector select of each and kept them out of line; now they are inlined. An ECDH shared secret
  (x86-64, `-O3`, hardware counters): GCC 14 6 % fewer instructions and 17 % fewer cycles, GCC 16
  7 % and 5 %, Clang 2 % and no change. Branch-free at -O0, -Og, -O1, -O2, -O3 and -Os as before;
  outputs unchanged.

### Tests

- `test_unit_crypto`: P-256's own addition and subtraction against the general code at the edges
  of p and 2^256 (155 pairs), through a new internal hook; it catches a sum of exactly p left
  unreduced, which no earlier case did.

## [0.112.4] - 2026-11-10

One change in the library: the Zstandard decoder's literal copy.

### Changed

- Zstandard decoder: a sequence's literals are copied sixteen bytes at a time even when it has
  none, where the output has the slack, instead of branching on a length that is zero about as
  often as not. Measured with the processor's counters (one core, x86-64, gcc 16, `-O3`, three
  inputs at levels 3 and 19): branch mispredictions per KiB of output 44-103 down to 17-46, cycles
  per byte 3 to 9 % fewer. Output unchanged.

## [0.112.3] - 2026-11-08

One fix in the library (`fmt`); the rest is the tests, the build driver and the release gate.

### Fixed

- `fmt`: a C-string argument that starts exactly at the end of the output buffer was refused
  with `PROVEN_ERR_INVALID_ARG` as if it were the output's own text: the self-alias check used an
  empty range, which takes the one-past-the-end pointer too. Nothing is written there; it is now
  taken, and a text that starts inside the buffer is still refused. Found by the release gate on
  gcc 16, which laid a test's array directly after its output buffer
  (`proven_fmt_to(b, sizeof b, "{:.3}", PROVEN_ARG(raw))` failed); any caller whose string
  happened to follow its buffer in memory saw the same.
- `test_unit_http_event_h3`, "several loops on one port": the check that a NEW_TOKEN token from
  one loop is good at the other made eight connections and asserted that one crossed, with the
  connect, the Retry and the crossing in one condition; it failed twice under load (2026-11-05,
  2026-11-07) with no word of which. Now connections are made until one is aimed at the other
  loop - the loop is the first byte of the client's first destination ID modulo the loops, read
  from the Initial it sends - at most 64; each must be answered with no Retry at the loop its ID
  names, and a failure prints its counts. The test client's waits are ten times as long under
  ThreadSanitizer (`PROVEN_TEST_BULK_SCALE`): its "goodbye" section failed 2 of 6 such runs on them. Passed 16, 24 and 32 copies at once (the last
  beside 16 busy loops), and 6 ThreadSanitizer copies beside 12 debug ones in each of two runs.
- `test_unit_http_event_h3` did not compile with `PROVEN_NO_HTTP3` since v0.100.0: a copy of the
  several-loops case sat in the skip branch.
- `test_unit_http_event_client_resume` failed with `PROVEN_NO_HTTP3`: its server's TLS offered
  `h3`, which a server without HTTP/3 rightly refuses.
- `test_docs_manual_claims` did not compile with `PROVEN_NO_NET`: the chapter 9 section was
  outside the guard the rest of its network claims are in.
- `./nob ... -jobs N -build-root /absolute/path` ran no test: the executable's path was joined to
  the working directory a second time.

### Changed

- `scripts/release.sh` also builds and runs the whole suite with `PROVEN_NO_HTTP3`
  (`build/no-http3`, `-jobs 4`): nothing else built that option's tests, which is how the two
  failures above went unseen.

## [0.112.2] - 2026-11-07

No change to the library's code since v0.112.1 beyond the version number.

### Removed

- A Python bytecode cache (`scripts/__pycache__/`) committed by accident; `.gitignore` now
  ignores `__pycache__/`.

## [0.112.1] - 2026-11-06

### Fixed

- Pointer arithmetic on a null pointer: an empty buffer's NULL advanced by zero in the network
  code (`h2`, `h2_conn`, `h3_conn`, `http_client`, `http_coding`, `http_event`, `http_event_client`,
  `http_event_h2`, `http_event_h3`, `http_server`, `ws_conn`, `ws_deflate`, `ws_event`) and in
  `deflate`; through the new `PROVEN_NET_AT` in the network library's own platform header.
  Undefined in C and reported by clang's UBSan; no output changed.
- `zstd_encode.c`: a backward match extension indexed `st[-1 - off]` with an unsigned `off`, an
  offset that wraps around the address space (clang's UBSan: pointer overflow); now `st - 1 - off`.

### Changed

- `./nob ubsan` stops at the first report (`-fno-sanitize-recover=undefined`), so undefined
  behaviour fails the test that ran into it; before, a run with reports in its log passed.
- `scripts/release.sh` also runs `./nob ubsan` with clang when there is one.

## [0.112.0] - 2026-11-06

### Added

- `u16str.h`: the view vocabulary of `u8str.h` in 16-bit units, for code that holds Win32 wide
  strings (RFC-0044): `proven_u16_cstr_len`, `proven_u16str_view_from_cstr` (a `wchar_t *` passes
  on Windows without a cast), `proven_u16str_as_view`; `eq`, `cmp`, `starts_with`, `ends_with`,
  `find`, `find_last`, `find_unit`, `find_last_unit`, `contains`, `slice`, `trim`, `trim_start`,
  `trim_end`, `remove_prefix`, `remove_suffix`; ASCII case-insensitive `eq_ascii_ci`,
  `cmp_ascii_ci`, `starts_with_ascii_ci`, `ends_with_ascii_ci` and `proven_u16_ascii_lower`;
  `split`/`split_next` (n separators, n + 1 fields) and `tokens`/`tokens_next` (wcstok without its
  hidden state); `parse_u64`, `parse_i64`, `parse_u32`, `parse_i32` in base 10 or 16, the whole
  view or a prefix - stricter than `wcstoul`: no whitespace skipped, no sign on the unsigned forms;
  `proven_u16str_view_copy_to`, a bounded copy that always ends with a 0 unit and reports a cut.
  All pure; like the rest of `u16str.h`, outside the freestanding profile.
- `u8str.h`: `proven_u8str_view_ends_with_ascii_ci` and `proven_u8str_view_cmp_ascii_ci`, so the
  two view vocabularies match.
- `der.h`: `proven_der_from_ber` and `PROVEN_DER_BER_MAX_DEPTH` - BER (indefinite lengths, long
  lengths, constructed OCTET STRINGs, as in PKCS#12 files Windows exports) rewritten into the DER
  `proven_der_read` reads, into caller memory, with a measuring call. Not a canonical form of any
  BER: SET order and other string types are left as they are.
- `utf.h`: lossy conversion, asked for by name - `proven_utf8_to_utf16_lossy`,
  `proven_utf16_to_utf8_lossy` and their `_size` forms put U+FFFD where a character cannot be
  decoded (one per maximal subpart of UTF-8, one per unpaired surrogate unit of UTF-16, as
  `WideCharToMultiByte` without `WC_ERR_INVALID_CHARS` does - checked on Windows), all or nothing
  on a full buffer. The strict functions are unchanged.
- Tests: `test_unit_u16str_views`, `test_unit_der_ber`; `test_unit_utf` covers the lossy forms.

### Fixed

- `proven_sha256_update`, `proven_sha1_update` and `proven_md5_update` with an empty view
  (`{NULL, 0}`) while a block was partly filled advanced a NULL pointer by zero - undefined
  behaviour that UBSan reports; the digest was right. They now return at once for an empty view
  (reported by rubrapack's fuzzing). `proven_hash_keyed` did the same for any empty view and no
  longer does.

### Not added

- A 16-bit `fmt_to`: the formatter writes UTF-8; use `proven_fmt_to`, then `proven_utf8_to_utf16`.

## [0.111.0] - 2026-11-06

### Added

- `aead.h`: AES-GCM (`proven_aes_gcm_t`, `proven_aes_gcm_init`, `_seal`, `_open`) and
  ChaCha20-Poly1305 (`proven_chacha20_poly1305_seal`, `_open`); the raw ChaCha20 stream
  (`proven_chacha20`) and one AES block (`proven_aes_t`, `proven_aes_init`,
  `proven_aes_encrypt_block`); `proven_aes_hw_available`. A failed open is
  `PROVEN_ERR_UNTRUSTED` and leaves zeros.
- `kex.h`: X25519 (`proven_x25519`, `proven_x25519_public`), ECDH over P-256 and P-384
  (`proven_ec_public`, `proven_ecdh`), and finite-field Diffie-Hellman over the six known groups
  (`proven_dh_ffdhe2048`, `proven_dh_known`, `proven_dh_exponent_len`, `proven_dh_public`,
  `proven_dh_shared`).
- `sign.h`: Ed25519 with a seed (`proven_ed25519_public`, `_sign`, `_verify`), ECDSA with a
  scalar (`proven_ecdsa_sign_scalar`), `PROVEN_SIGN_RSA_PKCS1_RAW` (v1.5 padding with no
  DigestInfo, TLS 1.0 and 1.1) for `proven_pkey_sign` and `proven_verify_rsa`, and
  `proven_rsa_encrypt_pkcs1` (TLS 1.2's RSA key exchange).
- `aes.h`: a CBC key prepared once (`proven_aes_cbc_key_t`, `proven_aes_cbc_key_init`,
  `proven_aes_cbc_encrypt_with`, `proven_aes_cbc_decrypt_with`).
- The hashes' compression functions: `proven_sha256_compress`, `proven_sha512_compress`
  (`hash.h`), `proven_sha1_compress`, `proven_md5_compress` (`hash_legacy.h`).
- Manual chapter 13, section 12; `tests/test_unit_aead_kex`; `tests/test_portability_net_boundary`.

### Changed

- **The network code is a library of its own, proven_net, under `net/`** (RFC-0043): sockets, the
  event loop, TLS, QUIC, HTTP/1.1, 2 and 3, WebSocket and server-sent events moved from
  `src/proven/`, `include/proven/` and `platform/` to `net/src/`, `net/include/proven/` and
  `net/platform/`. The rest is proven_base, unchanged in place. Header and symbol names did not
  change; a program that uses the network adds `-Inet/include` and compiles `net/src/*.c` and
  `net/platform/*.c`, and `proven.h` includes the network headers when `net/include` is on the
  path (`net/include/proven_net.h` is the network library's own entry point). A program without
  networking changes nothing. `src/proven/tls_dh.c` is `src/proven/dh.c` and
  `src/proven/tls_issue.c` is `src/proven/cert_issue.c`, both in the base. Step by step, for a
  person or an agent: `docs/migrating-to-proven-net.md`.
- RFC-0043 phase 1: the network code (TLS, QUIC, HTTP/1.1, 2 and 3, WebSocket, SSE, sockets, the
  loop) uses only the public headers of the rest of the library - the functions above, `der.h` for
  key files, and `proven_pkey_t` for a TLS configuration's RSA key - so that it can become a
  library of its own. `tests/test_portability_net_boundary` holds the line. No change on the wire.
- `proven_pkey_sign` may run on several threads at once with one key (an RSA key's blinding pair
  moves under a flag of its own); before, one thread at a time.

## [0.110.0] - 2026-11-03

### Added

- `proven_ascii_lower` (`u8str.h`, inline): one byte with 'A' to 'Z' made lower case and every
  other byte as it is - the rule of `proven_u8str_view_eq_ascii_ci`. The library's ten private
  copies of it (the HTTP/1.1, HTTP/2 and HTTP/3 drivers, cookies, certificates, strings) now use
  it, and the TLS session cache and the WebSocket handshake compare names through it or
  `proven_u8str_view_eq_ascii_ci`. No behavior changes.

## [0.109.0] - 2026-11-03

### Security

- **A cookie set over plain HTTP could replace or delete a `Secure` one** of the same name, host
  and path - so anyone between the client and an `http://` URL of the site could fix the session
  an `https://` login had stored. `proven_http_cookie_jar_store` now refuses it with
  `PROVEN_ERR_PERMISSION`, as RFC 6265bis section 5.7 step 16 asks: over a connection that is not
  secure, no cookie of the name of a live `Secure` one whose host is this host, a parent or a child
  of it, and whose path covers the new cookie's. `test_unit_http_cookie` has the cases.
- **The event-driven server: a handler that answered another connection could find its own
  request head changed under it.** Every connection read its request head into one array of the
  server's, and HTTP/2 its fields into one buffer; answering a held request on connection B from
  the handler of A's let B read its next pipelined request at once, into that memory - A's handler
  then read B's fields as A's (a long poll answered from another request is the usual shape). No
  connection now reads a request head while an `on_request` of the server's runs, whatever its
  protocol: it is read as soon as the outermost one returns, in the same call. The event client
  has one array too but reads a head only from the loop, never from inside a callback.
  `test_unit_http_event` has the long poll.

### Fixed

- **`proven_ws_event_connect`: a 101 whose head arrived in more than one read ended the
  connection** with `PROVEN_ERR_INVALID_FORMAT`. `wsc_answer` waited for `PROVEN_ERR_AGAIN`, but
  `proven_http_parse_response` says `PROVEN_ERR_NEED_MORE` for a head that is not all there, so the
  first piece was taken for a malformed answer. It now waits for the rest. `test_unit_ws_event_client`
  answers an upgrade in two writes.
- **HTTP/2: a request that `proven_h2_conn_submit_request` refused left its stream's slot in the
  stream map.** The refusal (a header list over the peer's `SETTINGS_MAX_HEADER_LIST_SIZE`, or no
  memory) took the stream back by its count alone; the next request takes the same number, and once
  an earlier stream had ended and the table moved, that number was found at the refused one's old
  place: `proven_h2_conn_send_data` said `PROVEN_ERR_INVALID_STATE` on a stream whose head had gone,
  and its end was recorded on a record no longer in the table. The stream is now taken out as any
  other is. `test_unit_h2_conn` has the sequence.
- **The blocking HTTP client wrote the URL's userinfo into the request target sent to an HTTP
  proxy** (`GET http://user:password@host/ HTTP/1.1`), which RFC 9110 section 4.2.4 forbids and which
  handed those credentials to the proxy and, through it, to the origin. The absolute form is now the
  scheme, the authority without userinfo, the path and the query; a proxy's Digest `uri` is the same.
- **`proven_sse_feed` forgot a `retry` sent in an event with no data line**, which `sse.h` says is
  remembered and the HTML standard applies when the field is read; `retry: 10000` sent alone, as
  servers do, was lost. It now comes with the next event delivered.

### Added

- **Public signing crypto** (RFC-0042), asked by a downstream signer that carried its own copies
  of what the TLS engine already had inside:
  - `sign.h`: private keys (`proven_pkey_t`) read from PEM or DER - "PRIVATE KEY" (PKCS #8),
    "RSA PRIVATE KEY", "EC PRIVATE KEY" - or made from parts (RSA n, e, d, p, q, dP, dQ, qInv; an
    EC scalar): RSA 2048 to 4096 bits, P-256 and P-384. `proven_pkey_sign` signs a digest with
    RSA PKCS #1 v1.5 or PSS, or ECDSA (DER or raw, nonces of RFC 6979); v1.5 and ECDSA are
    deterministic. RSA signatures are blinded (the caller's `proven_rng_t`) and checked against
    the public key before they are given out. `proven_verify_rsa`, `proven_verify_ecdsa` and
    `proven_verify_spki` verify; the parts, the point and a SubjectPublicKeyInfo can be read
    back. v1.5 signatures are byte for byte OpenSSL's, and each side verifies the other's PSS and
    ECDSA (checked by hand with OpenSSL 3.5).
  - `der.h`: the strict DER reader X.509 and the keys use, and a writer into caller memory with
    lengths fixed up on close and `proven_der_end_set_of` putting a SET OF in DER order.
  - `aes.h`: AES-CBC with 128-, 192- and 256-bit keys over whole blocks, and
    `proven_pkcs7_unpad`, for opening encrypted key files.
  - `hmac.h`: `proven_pbkdf2` (RFC 8018), and `PROVEN_HMAC_SHA1` for PKCS #12, RSA v1.5 over
    SHA-1 and old signatures. Certificate verification still refuses SHA-1 signatures.
  - `cert.h`: `PROVEN_CERT_USE_CODE_SIGNING` and `PROVEN_CERT_USE_TIMESTAMPING` for
    `proven_cert_verify` (the leaf must name the purpose; a time-stamping one alone and critical,
    RFC 3161 2.3); `PROVEN_CERT_EKU_CODE_SIGNING` and `_TIME_STAMPING`, which were `_OTHER`;
    `subject_key_id`, `authority_key_id`, `ext_key_usage_critical` and `ext_key_usage_count`.
  Chapter 13 has a section for each and a runnable example; `test_unit_sign` the vectors.
- **`proven_fmt_to(buf, cap, fmt, ...)`**: snprintf's shape for a fixed buffer - always NUL-terminated
  when `cap > 0`, cut between UTF-8 characters, `required` reported, `cap == 0` to measure. Asked by
  a downstream project replacing its `snprintf` calls. The macro calls `proven_fmt_to_internal`,
  marked MACRO SUPPORT like `proven_u8str_fmt_internal`: not a stable interface.
- **`{:.N}` on C strings and views**: at most N bytes, as `%.Ns`, cut back to the start of a UTF-8
  character the N-th byte would split; width and alignment apply to what is kept, and a C string
  is not read past N bytes. It was `PROVEN_ERR_INVALID_FORMAT`. A string's precision may be up to
  10000; a float's stays at most 60.
- **`proven_fmt_arg_count(fmt)`** and the rule it applies, now stated in `fmt.h` and chapter 8: how
  many arguments a call with a format must pass, for a test or a project's own script to check its
  literal formats. A library built with `-DPROVEN_FMT_CHECK_ARGS` panics on a call whose arguments
  are too few or too many, with the format and both counts, instead of writing nothing and saying
  `PROVEN_ERR_INVALID_ARG` - a diagnostic that would have come out empty stops where it was written.
- Chapter 8 lists every difference from printf for the integer and string conversions (`{:#x}` on
  0, `{:#o}`, a NULL C string, a precision inside a character).

### Changed

- **`proven_u8str_append_fmt_trunc` cuts only between UTF-8 characters**: a character that does not
  fit whole is left out, where the first bytes of it were kept before.

- **QUIC: an ACK frame's ranges are taken in one pass.** Each range that acknowledged anything moved
  every later sent-packet record down, so a frame of many ranges - its sender's choice - cost the
  ranges times the packets in flight (up to 8,192 records of 224 bytes a space). The records
  acknowledged are now marked and leave together at the end.
- **Bulk copies in the drivers go through the platform's block copy** (`proven_sys_mem_copy` /
  `_move`), as the event-driven drivers' have since v0.49.0: the loop's send queue (every byte a
  socket did not take at once, and with sends through io_uring every byte), every DATA payload
  `proven_h2_conn_send_data` frames, the blocking client's and server's body reads, the blocking
  WebSocket connection's message assembly and masking, long values in the HTTP/1.1 head writers,
  and SSE data lines. At `-O2` gcc 14 had left them loops of single bytes. A server's unmasked
  WebSocket payload is no longer copied at all after the piece that leaves with the frame header.
- **String literals in the network code are `PROVEN_LIT` views**: the per-file helpers that
  measured a literal at run time (`cl_lit`, `sv_lit`, `ws_lit`, `wc_lit`, `http_cstr`) and the
  ten copies of a compile-time one are gone, the method and trailer tables of `http.c` hold views,
  and byte-by-byte equality helpers are `proven_u8str_view_eq`. Nothing a caller sees changes.

## [0.108.0] - 2026-11-02

### Added

- **`proven_parse_double_ascii` and `proven_strtod` read hexadecimal floats**, as C's `strtod`
  does: `0x` or `0X`, hex digits with an optional point, and an optional binary exponent `p` with
  a sign and decimal digits - `"0x1.8p3"` is 12, `"0x1p-2"` 0.25, `"0x10"` 16. The value is
  rounded to nearest, ties to even, from every digit, and needs no C library (the freestanding
  build reads them too). `"0x"` with no hex digit after it is still the decimal 0 with the `x`
  not taken. `proven_scan_f64` reads decimal only, as before. Asked by a downstream compiler whose
  language has hex float literals and which kept the C library's `strtod` for them alone. The
  test reads 200,000 doubles written in hex six ways each, and the spellings were compared with
  glibc's `strtod` (25 million random ones, no difference).

### Changed

- **`proven_parse_double_ascii` reports a number too large for binary64 as `PROVEN_ERR_OVERFLOW`**,
  with `val` the signed infinity and `consumed` its length. Up to v0.107.3 it said
  `PROVEN_ERR_INVALID_ARG` with nothing consumed, the same as for text that is not a number, so a
  caller could not tell `"1e400"` from `"abc"` without `proven_strtod` and `errno`. A caller that
  checks `err != PROVEN_OK` sees no change; one that compares with `PROVEN_ERR_INVALID_ARG`
  should take `PROVEN_ERR_OVERFLOW` too.

## [0.107.3] - 2026-11-02

### Security

- **A field section could crash an HTTP/3 server or client that keeps no QPACK table.** With
  `http3_no_header_table` set, the decoder has no dynamic table, and a field section with a Base
  above 0 that named an entry below it was looked up in the table that is not there - a null
  dereference, from one HEADERS frame of the peer's. The reference is now refused first, as one
  at or past the Required Insert Count (`QPACK_DECOMPRESSION_FAILED`), as the other forms already
  were. With a table (the default) the same sections were refused already. Found by reading the
  decoder; `test_unit_qpack` has the three sections.

### Fixed

- **A Zstandard stream at the high levels ran about twice as slow as `encode_all` in place.** Once
  the encoder's input buffer was full it slid after every block - 128 KiB - and each slide goes
  through all the match tables, 80 MiB at level 19 with the largest window. It now slides when no
  whole block is left to compress, as far as it can, about every half window: 32 MiB at level 19
  went from 16.6 s to 9.0 s of CPU (in place: 8.9 s), and the 2 GiB check's 4,403 s against 1,772 s
  in place is explained. The frames are the same, byte for byte (149 cases compared: levels 1 to
  19, windows of 1 KiB to 8 MiB, input in pieces of 999 bytes to all at once, with and without
  block flushes, long-distance matching and a dictionary).

- Tests: `test_unit_http_event_alloc_fail` now also reaches the HTTP/2 server's fix of v0.107.2: a
  peer that closes before the program answers makes the server's send fail inside `begin`, `write`
  or `flush`, and each of the three, undone alone, fails the test. It also fails the loop's own
  allocations. v0.107.2's entry said the fault was in all six drivers; read again, the step after the
  old answer can end a stream in the HTTP/2 server and client, in HTTP/1.1 only when the operating
  system refuses to watch the socket, and in HTTP/3 not at all - there the change keeps the drivers
  alike.

- Tests: three event-client tests gave up a request after a pause without asking whether it had
  ended meanwhile, and aborted freed memory when it had (found by the allocation-failure sweep;
  tests only).

### Changed

- `THIRD_PARTY_NOTICES.md` names the data in `src/proven/brotli_dict.h` - the static dictionary,
  transforms and context tables generated from the text of RFC 7932 - and carries the IETF Trust's
  license text for code components extracted from an RFC, in case these tables count as such.

## [0.107.2] - 2026-11-02

### Fixed

- **A write that ended its stream said it had succeeded.** In the event-driven server and client,
  `proven_http_stream_write`, `proven_http_stream_flush` and `proven_http_event_request_write` decided
  their answer before the last of their work - offering the output to the connection, or asking the
  loop for what the connection waits for - and that work can end the connection (memory, a refused
  request to the loop). Then `on_done` had been called, and the object freed, while the call said
  `PROVEN_OK`, and a caller that went on to use it used freed memory. The answer is now taken after
  that work, in all six drivers (HTTP/1.1, HTTP/2 and HTTP/3, server and client), and the same in
  `proven_http_stream_begin` over HTTP/2 and HTTP/3: `PROVEN_ERR_RESET`, as over HTTP/1.1. A
  WebSocket accepted inside `on_request` whose connection ended in that moment was handed to the
  caller already freed; it is now `PROVEN_ERR_RESET`, as documented. `proven_http_stream_pause` and
  `proven_http_event_request_pause` no longer leave behind a request or connection that the loop's
  refusal ended inside them. Found by failing each allocation of the tests in turn under ASan;
  `test_unit_http_event_alloc_fail` now fails every allocation of an exchange in turn, the client's and
  then the server's, over the three protocols (it would have caught the HTTP/2 client's).
- `proven_http_stream_write`'s documentation gave no `PROVEN_ERR_RESET`, and none of these calls said
  that `on_done` has run by the time they return it: they now do, in the headers and in chapter 15.
- The float parser's 256-bit shift indexed past a struct member (undefined behaviour that compilers
  have so far compiled as intended); it now copies the four limbs into an array. Found by Clang's
  static analyzer.
- Documentation: chapter 0 of the manual now lists chapters 16 and 17 in its reading map and chapter
  list, and its header map no longer says nine Zstandard levels or leaves HTTP/3 out of the HTTP
  drivers; chapter 17 is titled for HTTP/3 too. The README no longer says the event-driven client
  has no HTTP/3 fallback or uses one connection per request, that the blocking client speaks only
  HTTP/1.1, or that 0-RTT is for QUIC only, and its status names the Windows runs.

## [0.107.1] - 2026-11-01

### Fixed

- **`proven_zstd_encode_all` of 2 GiB or more states the size in its frame**, as its documentation
  says. From 2^31 bytes on it compresses through the streaming buffer, and that path wrote a frame
  with no size (it decoded to the same bytes; a decoder that sizes its output from the frame could
  not). Found by a new check, not a registered test (it needs up to 13 GiB of memory and minutes):
  inputs of 2^31 - 1, 2^31 and 2^32 + 12,345 bytes - mixed and incompressible - at levels 1, 3, 9,
  13 and 19, with long-distance matching and with a dictionary, each decoded byte for byte by
  libzstd and by this library within exactly `proven_zstd_encode_bound`. That is the backlog's
  "an input of 2 GiB through `encode_all` tested".

## [0.107.0] - 2026-11-01

### Added

- **Trailers in the event-driven server and client** (RFC-0041 H-5, second part), over HTTP/1.1,
  HTTP/2 and HTTP/3: `proven_http_stream_trailers` reads a request's after its body and
  `proven_http_stream_end_trailers` ends a response of no stated length with trailers;
  `proven_http_event_request_end_trailers` ends a request body written with no length with trailers
  and `proven_http_event_request_trailers` reads a response's after its body. Over HTTP/1.1 after the
  last chunk, over HTTP/2 and HTTP/3 a HEADERS frame that ends the stream. Received fields that may
  not be trailers are left out; one sent is refused (`PROVEN_ERR_INVALID_ARG`) and leaves the message
  open. Over HTTP/1.1 a chunked body holds an 8 KiB buffer for its trailer section while it arrives.
  Manual chapter 15.

## [0.106.0] - 2026-11-01

### Added

- **`expect_continue` in the event-driven client** (RFC-0041 H-4), as the blocking client's: for an
  HTTP/1.1 request with a body, the head goes with `Expect: 100-continue` and the body - held, or
  written with `proven_http_event_request_write` meanwhile - only on the server's `100 Continue`, or
  after `expect_timeout_ms` (new, 1 s) of silence; a final answer first is the response, the body is
  never sent, what is written of it is dropped, and the connection is not kept. An `Expect` field of
  the caller's with the flag is `PROVEN_ERR_INVALID_ARG`. Ignored over HTTP/2 and HTTP/3.
- **Trailers in the codec and the blocking drivers** (RFC-0041 H-5, first part): the fields sent
  after a chunked body (RFC 9110 section 6.5), which were checked and dropped, are handed over and can
  be sent. In `http.h`, `proven_http_body_keep_trailers` keeps the section as it arrives (bounded by
  `PROVEN_HTTP_MAX_TRAILER_BYTES`) and `proven_http_body_trailers` reads its fields;
  `proven_http_trailer_allowed` says which fields may be trailers (not those that frame, route,
  control, authenticate or describe the content); `proven_http_write_trailers` writes the last chunk
  and a section. A received field that may not be a trailer is left out. The blocking server reads a
  request's with `proven_http_exchange_trailers` and ends a chunked response with
  `proven_http_exchange_end_trailers`; the blocking client sends `request.trailers` after a
  `body_stream` and reads a response's with `proven_http_client_trailers` (HTTP/1.1; HTTP/3 is
  `PROVEN_ERR_UNSUPPORTED`). Checked against Node's `http` both ways. Manual chapters 10 and 11.

### Changed

- `proven_http_body_t` is 8 bytes larger (the trailer buffer and its size).

## [0.105.0] - 2026-11-01

### Added

- **Reading multipart bodies** (RFC-0041 H-1): a reader that takes a `multipart/*` body (RFC 2046
  section 5.1: `form-data`, `byteranges`, `mixed`) in pieces of any size and reports, one event a call,
  each part's head (its fields), its bytes, its end and the end of all - as views into what it was
  given, holding only one part's head (in the caller's buffer) and as many bytes as a boundary line
  has: `proven_http_multipart_boundary_parse`, `proven_http_multipart_init`, `_feed`, `_end`; and
  `proven_http_content_disposition_parse` (`name`, `filename`, `filename*` undecoded). Strict as RFC 2046
  is: a line that begins with the boundary and goes on with other text is refused. Checked against 300
  bodies Python's email parser agreed with, in eight piece sizes (2,400 readings).
- **Several ranges** (RFC-0041 H-2): `proven_http_range_parse_list` resolves a `Range` of up to a
  caller's number of ranges, drops the unsatisfiable, sorts and merges overlapping or touching ones, and
  refuses (as `PROVEN_ERR_UNSUPPORTED`: send it all) more than the caller's number or ranges that together
  ask for more than the resource, as RFC 9110 section 14.2 lets a server; `proven_http_byteranges_write_content_type`
  and `proven_http_byteranges_write_part` write a `multipart/byteranges` body.
- **Digest's other half** (RFC-0041 H-3): `SHA-512-256` and `SHA-512-256-sess` - SHA-512/256 as FIPS 180-4
  defines it, as curl and Python compute it (RFC 7616 section 3.9.2's printed example was worked out with
  SHA-512 cut to 256 bits and matches none of them) - `qop=auth-int` (`proven_http_digest_auth_body`, the
  answer covering the request's body), `userhash=true` (the user name sent hashed) and `charset=UTF-8`
  (a name that cannot be quoted sent as `username*`, RFC 8187); the challenge struct reports
  `qop_auth_int`, `userhash` and `charset_utf8`, and a challenge offering several algorithms is answered
  with the strongest. The blocking client answers a server's `auth-int` with the body it sends, and an
  HTTP proxy's Digest challenge (407, `Proxy-Authenticate`) with the proxy URL's user and password, once,
  for a plain request through it and for its `CONNECT`. Checked against a Python server that verifies
  every answer itself (every algorithm, `-sess`, `auth-int` with and without a body, `userhash`,
  `username*`, through a Digest proxy); curl 8.14 against the same server agrees but for `auth-int`
  with a body, where curl covers an empty one.

### Fixed

- The user and password in the blocking client's `proxy` URL are percent-decoded, as RFC 3986 has
  them; they were used as written (`p%40ss` was sent as those five characters, for Basic, SOCKS5 and now
  Digest).

## [0.104.0] - 2026-10-31

### Added

- **Zstandard dictionaries** (RFC-0039 L-3), used, not trained: `proven_zstd_decoder_use_dictionary`,
  `proven_zstd_dictionary_id` and `dictionary` in `proven_zstd_encoder_options_t`. Raw dictionaries
  (any 8 bytes or more) and formatted ones (`zstd --train`'s: an ID, entropy tables, repeat offsets,
  content). Every frame starts from the dictionary's content, and a formatted one's tables and
  offsets, which the first block may repeat without writing them; the encoder names the ID in the
  frame header; while a frame has produced no more than its window its matches may reach any byte of
  the content (RFC 8878, section 5). A decoder with a dictionary takes frames that name its ID or none,
  and refuses others. Checked against libzstd 1.5.7 both ways: 62,858 frames libzstd made with a
  trained and a raw dictionary decoded here, 536,000 made here decoded by libzstd, at levels 1 to 19;
  on records of about 190 bytes, 0.89 to 1.01 of libzstd's size with the same dictionary. Nothing in
  the HTTP drivers uses dictionaries (RFC 8878, section 6).

- **The blocking WebSocket notices silence** (RFC-0040 W-1): `ping_interval_ms` and `pong_timeout_ms`
  in `proven_ws_conn_config_t`, as `ws_event`'s (30 s and 10 s): after the interval with nothing from
  the peer a ping goes out while `proven_ws_conn_receive` waits (there is no timer: a receive reads no
  longer than to the next ping), and after the timeout more `receive` returns `PROVEN_ERR_RESET`, close
  code 1006. Any byte from the peer counts as an answer.
- **A cap on upgraded connections in the blocking server** (RFC-0040 W-2): `max_upgraded` in
  `proven_http_server_config_t` (0: 1,024) counts connections handed out by
  `proven_http_exchange_upgrade` until each is closed - from any thread, even after the server is gone.
  At the cap an upgrade is `PROVEN_ERR_BUSY`, and `proven_ws_conn_accept` answers `503` with
  `Retry-After: 1`. Before, nothing limited them. The event-driven server is unchanged: its WebSockets
  count against `max_connections`, and its pings were already sent.

### Changed

- The bit readers and the FSE and Huffman table readers of the decoder moved to the internal header
  shared with the encoder, which reads a dictionary's tables with them. No change of behaviour.

## [0.103.0] - 2026-10-31

### Added

- **Zstandard long-distance matching** (RFC-0039 L-2): `long_distance` in
  `proven_zstd_encoder_options_t`, as libzstd's `--long` - a rolling hash of the last 64 bytes keeps
  about one position in 128 for the whole window, and matches of 64 bytes or more found through it are
  taken, the level's own matching between them. Levels 1 to 5 (from 6 the option does nothing: the
  level's matching finds about as much, and from 9 forced long matches cost more than they save).
  With the largest window: 25 to 29 % smaller at levels 1 to 3 on 9.3 MB that repeats 6.6 MB back
  (within 1.5 % of libzstd's level 3 with `--long`), 1 to 10 % on an executable, under 1 % on C
  sources, nothing on JSON; 4 to 22 % slower where nothing far repeats. 8 bytes of memory for each
  128 bytes of window. Off by default.

### Changed

- **Zstandard levels 6 to 9 on a whole buffer of more than 256 KiB** (RFC-0039 L-1):
  proven_zstd_encode_all gives them libzstd's larger tables for such inputs - a hash of 2^19 to 2^21
  entries and a chain of 2^18 to 2^20, each cut to the window - where they had a stream's 1 MiB:
  about 1 % smaller on megabyte inputs, 2 % with the largest window, within about 1 % of libzstd at
  the same level and window. Memory, for such a buffer: 3 MiB at level 6, 6 MiB at 7 and 8, 8 MiB at 9
  with the default window and 12 MiB with the largest. Streams, and the servers, are as before. Two
  pinned frames re-pinned (levels 6 and 9), decoded by libzstd.

## [0.102.0] - 2026-10-31

### Added

- **Zstandard encoder levels 13 to 19** (RFC-0038 Z-2 and Z-3), for files compressed once and sent
  many times. 13 to 15: the lazy2 parse over binary trees - each position kept in a tree of the earlier
  positions with its hash, ordered by the bytes that follow (trees of 2^21 to 2^22 positions; 32, 64
  and 128 nodes compared). 16 to 19: optimal parsing over the same trees - every match found at a
  position and the three repeat offsets priced at what they would cost to write, from what the frame
  has written so far, and the cheapest path through each stretch of up to 4,096 bytes taken; 18 and 19
  also take three-byte matches. A whole buffer of 256 KiB or less is parsed optimally from level 13, as
  libzstd does. Against libzstd's same levels at `window_log` 23 on four inputs: 0.959 to 1.010 of its
  size; level 19 is 7 to 13 % smaller than level 9. Tables 8 MiB at the default window, up to 80 MiB at
  level 19 with the largest; about 380 KiB more for the optimal parse. (libzstd's level 19 also makes a
  first pass over the first block to learn its statistics; this one does not.)

## [0.101.0] - 2026-10-31

### Added

- **Zstandard encoder levels 10 to 12** (RFC-0038 Z-1): lazy2 with libzstd's larger tables for those
  levels (a hash of 2^22 to 2^23 entries and a chain of 2^21 to 2^22, each cut to the window) and 48,
  96 and 128 candidates - for files compressed once and sent many times. Against libzstd's same levels
  at `window_log` 23: 0.973 to 1.013 of its size on four inputs; 2 to 5 % smaller than level 9 at a
  fifth to a half of its speed. Tables 8 MiB at the default window, up to 48 MiB at the largest. The
  HTTP servers' `compress_zstd_level` stays 1 to 9.

### Changed

- **The Brotli decoder is 5 to 8 % faster on text** (C, HTML, Markdown, JSON at qualities 1 to 11;
  about the same on an executable): a meta-block's distance codes are taken apart once into a table
  rather than at every command, and the last two bytes are read for the literals' contexts only when
  the command has literals whose code depends on them. Against libbrotli 1.1.0 on text it is now at
  0.62 to 0.75 of the speed (0.59 to 0.71 before). The decoder is about 24 KiB when made (22 before).
  (A table of the 704 insert-and-copy codes was also tried: fewer instructions, slower - dropped.)
- **A Zstandard frame given whole in one call is decoded straight into the caller's buffer** when the
  frame states its size and the output has room for it - as `proven_zstd_decode_all` already did -
  rather than through the decoder's own history: a 200,000-byte frame decodes holding about 20 KiB
  instead of its 200,000 bytes, and skips the copy out of the history. A frame that arrives over
  several calls is decoded as before.

- **P-256 is faster with GCC 14** (and a little with GCC 16): its field's product, square and
  reduction work on named words instead of arrays, which GCC 14 kept in memory through the loops.
  Measured (curve benchmark, -O3, one core): with GCC 14 a public key 114 to 89 us, ECDH 319 to
  248, ECDSA signing 142 to 117, verification 254 to 206 (0.78 to 0.83 of the time); with GCC 16
  0.87 to 0.93; with Clang the same. Branch-free as before at every optimisation level (the
  constant-time check under Valgrind, both limb sizes, -O0 and -O2); Wycheproof's 5,622 cases
  agree.

## [0.100.0] - 2026-10-31

### Added

- **Several loops on one port, HTTP/3 included** (Linux; RFC-0037): `proven_http_event_port_open`
  opens, at once and in order, a TCP listener and (with `http3`) a UDP socket for each of N loops on
  one address and port with `SO_REUSEPORT`; each server takes its share with
  `proven_http_event_server_listen_port`; `proven_http_event_port_close` frees the port. The system
  spreads TCP connections. A small classic BPF program given to the UDP group picks the socket from
  a QUIC packet's destination connection ID, and every connection ID a server of the port issues
  names its loop in its first byte - so a client whose address changes is still answered by the loop
  that has its connection. The servers share one static key (a Retry, NEW_TOKEN or stateless reset
  token from one loop is good at another) and send no stateless reset for an ID another loop issued.
  Elsewhere than Linux the port is `PROVEN_ERR_UNSUPPORTED`. Measured on 8 cores over loopback, this
  library at both ends, 32 clients over HTTP/3: one loop 6.1 to 6.8 Gbit/s, two 10.1 to 11.2, four
  15.3 to 18.2 (where HTTP/2 through the same port was 18.3: the clients sharing the machine are the
  limit there). Manual chapter 15 section 13, with `ex_15_port.c`.

### Changed

- **QUIC searches for a larger datagram size again** (RFC 8899 section 5.3): a search that stopped
  below 1,452 bytes because a size failed runs again ten minutes later, from the size in use, the
  next time the connection sends with data in flight - a path that widens (a route that changes) is
  used. An idle connection sends nothing for it.

### Fixed

- Manual chapter 17's list of what HTTP/3 lacks still said "QUIC versions other than 1" after
  v0.99.0; it says 1 and 2.

## [0.99.0] - 2026-10-30

### Added

- **QUIC version 2** (RFC 9369) **and version negotiation** (RFC 9368; RFC-0036), for the event server
  and client: version 2's salt, labels, Retry key and type bits; the version_information transport
  parameter sent, read and checked (a malformed one is a TRANSPORT_PARAMETER_ERROR; a chosen version
  that does not match, or a server list that shows a Version Negotiation was forged, a
  VERSION_NEGOTIATION_ERROR). The server answers a client in the version it starts in and lists both
  versions in Version Negotiation; it does not move a version-1 client to 2 itself. The client starts
  in 1 listing 2 (or in the version its ticket came from), follows a server that moves it
  (compatible negotiation: 0-RTT stays in the original version), ignores a Version Negotiation that
  lists the version it started in, and starts again in 2, once, when one lists only 2. Session
  tickets, NEW_TOKEN and Retry tokens are bound to their version (RFC 9369 section 5).

## [0.98.0] - 2026-10-30

### Added

- **ECN for QUIC** (RFC 9000 section 13.4, RFC 9002 section 7.1; RFC-0035), on Linux and Windows,
  for the event server and client in both roles: datagrams leave marked ECT(0) through a control
  message per send (Linux `IP_TOS` / `IPV6_TCLASS`, Windows `IP_ECN` / `IPV6_ECN`; GSO batches
  are split where the mark changes); the ECN field of what arrives is read on every receive path
  (readiness, IOCP, io_uring, GRO batches) and counted per packet number space, and
  acknowledgements carry the counts (ACK_ECN). Each path is validated: the first ten packets are
  marked, then none until an acknowledgement shows the marks arrived; missing counts, counts below
  the marked packets newly acknowledged, an ECT(1) count, counts above what was sent, or every
  test packet lost end ECN on the path, and a probe timeout ends the test. A path a server moves
  to is tested again. A rise in the CE count is a congestion event, as a loss is, with nothing
  retransmitted. No setting; elsewhere nothing is marked or read.

## [0.97.0] - 2026-10-30

### Added

- **The blocking client speaks HTTP/3 when a request asks** (RFC-0034): a client made with `http3`
  and a `tls` configuration offering `h3` sends a request that sets `http3`, to an `https` URL, over
  QUIC. Underneath is the event-driven client on a loop of the client's own, which the calling
  thread runs while it waits in `proven_http_client_send` (the head) and `proven_http_client_read`
  (body bytes) - no thread is made. Redirects, challenges, cookies and decoding are decided as for
  HTTP/1.1; a redirect keeps HTTP/3 within the origin and is an ordinary request elsewhere. The
  QUIC connection is kept between calls and remade when the server let it go. Not through a proxy
  and not with `upgrade` (`PROVEN_ERR_UNSUPPORTED`); `http3_fallback` passes RFC-0031's fallback on.

### Changed

- **QUIC's congestion control is CUBIC** (RFC 9438; RFC-0033), for every connection in both roles,
  in integer arithmetic: a loss keeps 0.7 of the window, and the window comes back with the time
  since the loss rather than a datagram a round trip - on a 100 ms path with a 1.25 MB window
  about 9.5 s instead of 52 s. On short paths it behaves as NewReno did. NewReno's own growth also
  lost a fraction of a byte per acknowledgement to integer division and stopped above about
  1.44 MB of window: before this release QUIC's congestion avoidance stalled there.

## [0.96.0] - 2026-10-29

### Added

- **HTTP/3: this side's QPACK encoder uses the peer's table** (RFC-0032, the encoder half): when a
  peer's SETTINGS allow a dynamic table, the event server and client fill it - up to the smaller
  of the two sides' sizes (`http3_header_table_bytes`) - with the fields they send: not one marked
  sensitive, nor an `authorization`, `proxy-authorization` or `cookie` value under 20 bytes, nor
  one whose entry is over a quarter of the table. A section refers only to entries the peer has
  acknowledged, so the peer never waits; an entry is evicted only once its insert is acknowledged
  and no unacknowledged section refers to it. Against pylsqpack over the hpack-test-case corpus,
  field sections came to about half their size without a table. A peer that never sends Insert
  Count Increment (aioquic) is sent the inserts and no references. `http3_no_header_table` turns
  the table off in both directions.

## [0.95.0] - 2026-10-29

### Added

- **HTTP/3: a QPACK dynamic table for the peer's encoder** (RFC-0032, its decoder half): the event
  server and the event client announce a table of `http3_header_table_bytes` (0: 4,096; 32 to
  1 MiB) and 16 blocked streams, so a peer's encoder - curl's nghttp3, aioquic's pylsqpack,
  browsers - can send repeated fields as references instead of in full. A request or response
  head that needs inserts not yet arrived waits for them (its stream is not read meanwhile); a
  section that used the table is acknowledged and inserts are counted on this side's decoder
  stream; a stream given up before its head was read is cancelled there. The table's memory -
  about twice its size - is made when the peer first uses it. `http3_no_header_table` keeps the
  table at 0, as before. This side's own encoder still uses none (the encoder half comes next).

## [0.94.0] - 2026-10-29

### Added

- **The event client falls back to TCP when asked** (RFC-0031): with `http3_fallback` in its
  configuration, a request asked over HTTP/3 whose QUIC connection does not come up - no
  handshake within `http3_fallback_ms` (0: 1 s, at most `connect_timeout_ms`), an address the
  system reports unreachable or a port refused, a server that refuses `h3` - starts again over
  TCP as it would have without `http3`: HTTP/2 where the client has `http2` and the server agrees,
  HTTP/1.1 otherwise. The caller keeps the object it was given; its calls and callbacks are
  unchanged and `proven_http_event_request_protocol` says 2 or 1. The origin is then spoken to
  over TCP from the start for five minutes (64 origins remembered). Not for an untrusted
  certificate, nor for a QUIC connection lost after it came up. Off by default: without it,
  nothing changes. The client still never follows `Alt-Svc`.

### Changed

- **On Linux 6.0 or later a loop that names no backend is made on io_uring** (RFC-0030 D-4, the
  owner's decision of 2026-10-29, once the ring had run under AddressSanitizer and
  ThreadSanitizer): `proven_loop_create`, and `proven_loop_create_ex` with
  `PROVEN_LOOP_BACKEND_AUTO`, take io_uring where the kernel has multishot receives into a pool of
  buffers and lets the process use it, and epoll where it does not (an older kernel, a seccomp
  filter, `io_uring_disabled`) - so the event server and clients, made on such loops, go through
  the ring there. `PROVEN_LOOP_BACKEND_SELECTOR` asks for epoll whatever the kernel. Windows and
  the other systems are unchanged.
- Tests: the time limits of the bulk transfers in `test_unit_http_coding` (16 MiB),
  `test_unit_http_event_client_h2` (8 MiB) and `test_unit_http_event_h2` (20 MB, and the 3 and
  6 MB after it) are ten times longer under ThreadSanitizer (`PROVEN_TEST_BULK_SCALE` in
  `proven_test.h`), where they ran out on a busy host in an emulated machine; other builds keep
  them.

## [0.93.0] - 2026-10-29

### Changed

- **On io_uring every send goes through the ring** (RFC-0030 D-3, the owner's decision of
  2026-10-28): `proven_loop_send` copies the bytes and the loop hands them to the kernel in its
  next round, together with the receives, instead of trying the socket first.
  `proven_loop_send_queued` counts them until the kernel has taken them, and `proven_loop_close`
  writes to the socket what had not been handed over yet before it drops the rest. The selector
  and Windows' completion port are unchanged. To keep the bounds that rest on what is queued:
  the HTTP/2 server stops taking requests when the engine's output and what the loop holds for
  the connection together reach the engine's bound (before, the engine's alone - on the ring the
  engine stopped short of it, and a client that read nothing could have every request taken); a
  WebSocket over HTTP/2 that was refused is asked again whenever the connection's output moves;
  the event client keeps a connection for reuse while the loop still holds its last bytes; and
  the event server shuts the write side of a TLS connection only once its close alert has left.
  When a send through the ring completes, an owner waiting to send (`proven_loop_send_wait`) is
  answered before the rest of the chain is handed over, so that what it adds goes in the same
  send (otherwise a bulk sender's sends alternated between the remainder and the refill, each
  waiting a round).

### Fixed

- **io_uring: a connection read with `proven_loop_read` could be closed while the kernel still
  held its receive** (since v0.92.0, io_uring loops only). When the multishot receive ran out of
  pool buffers and its last report came in the same batch as the bytes before it, a receive asked
  for from inside `received` started a new one before that last report was delivered, and the
  report then ended the new receive in the loop's books. Its later reports were taken for a plain
  receive's, and `closed` could come while the kernel held the receive: the socket stayed open in
  the kernel, and after the owner freed the connection the next report read freed memory (found
  by AddressSanitizer in the event client's test, in an emulated machine). A new receive now
  waits until the last report has been delivered. A test in `test_unit_loop_ops` reads from
  inside `received` over a pool of four buffers and checks that the far end sees the close.

## [0.92.0] - 2026-10-28

### Added

- **`proven_loop_read`** (RFC-0030): read what has arrived on an attached connection after a
  receive of zero bytes. On epoll, kqueue, poll and Windows it is `proven_net_read` with
  `PROVEN_NET_DONT_WAIT`. On an io_uring loop with Linux 6.0 or later, a connection read this way
  is received for by the kernel - one multishot receive that stays armed - into a pool of the
  loop's, and the read is a copy from there instead of a system call. A buffer is taken only when
  data arrives, so an idle connection still holds none; a connection whose data nobody reads holds
  four at most, and its receive is then stopped so that the kernel's window holds the peer; with
  the pool empty a socket is received for as before. `proven_loop_options_t` gains
  `ring_buffers` and `ring_buffer_bytes` (0: 64 buffers of 16 KiB, made at the first such read).
  Alias `xcv_loop_read`.

### Changed

- **The event server and clients read through `proven_loop_read`** (HTTP/1.1, HTTP/2,
  WebSocket; five places). On io_uring that removes the read after each receive: an HTTP/1.1
  server with sixteen kept-alive connections went from 2.07 system calls a request to 1.01, counted
  exactly in an emulated Linux 7.2 machine (the response's send remains). Times there were not
  better than epoll's, so epoll stays the default and io_uring stays the caller's choice.
  Sends still go to the socket first: through the ring they would have cost 0.07 calls a
  request, but an HTTP/2 server then took every request of a client that read nothing, and a
  response head written just before a close was cancelled instead of sent.

- **A QUIC PMTU probe carries nothing but its PING and padding.** It was built like any packet,
  so an acknowledgement owed at that moment rode in it - in the one packet the path may drop for
  its size (RFC 8899 section 4.1 keeps probes to probe data). The acknowledgement now goes in an
  ordinary packet.

### Fixed

- **GCC 16 at `-O3` with `-Werror`** stopped in `float_decimal.c` (a `-Wmaybe-uninitialized` on a
  rounding midpoint) and in the console writer (a `-Wstringop-overflow` on the bytes of a character
  carried to the next write). Neither value could be read or written out of bounds; the first is
  now set before the copy that GCC could not follow, and the second has an explicit bound. Every
  source of the library now builds with GCC 16 at `-O3 -Wall -Wextra -Werror`, 32- and 64-bit.
- An internal 128-bit value with a zero low half was stored as its high half alone (a value
  2^64 times too small). Not reachable: its one caller, a rounding midpoint, is under 2^56.
- **Tests:** `test_unit_quic_conn`: a stream's send and receive buffers remember a large fill and
  forget it an eighth at a time; a lost PATH_CHALLENGE is sent again and the new path validated in one validation.

## [0.91.0] - 2026-10-28

### Added

- **io_uring under the loop on Linux, by the caller's choice** (RFC-0029):
  `proven_loop_create_ex(alloc, &(proven_loop_options_t){ .backend = PROVEN_LOOP_BACKEND_URING }, &loop)`
  makes a loop whose receives, sends, accepts and connects are entries of an io_uring ring -
  the completion model the Windows port already had, on Linux 5.19 or later.
  `proven_loop_backend(loop)` says which backend a loop has. `PROVEN_LOOP_BACKEND_AUTO` (and
  `proven_loop_create`) stays the selector on POSIX and the completion port on Windows: in an
  emulated machine the HTTP/1.1 event server made the same number of system calls per request
  on both (2.07: one send, one receive, and the wait shared among requests) at the same rate,
  so nothing yet says io_uring is the better default. Asked for where the kernel refuses it -
  too old, a seccomp filter, `io_uring_disabled` - it is `PROVEN_ERR_UNSUPPORTED`; built
  without `<linux/io_uring.h>`, or with `PROVEN_SYS_NO_URING`, there is none. The event server
  and clients need nothing new: they run on the loop they are given. Chapter 15, section 2.

### Changed

- **`proven_loop_sock_t` is 80 bytes on Linux** (72 before; 120 on Windows, unchanged): it
  holds what an io_uring operation keeps. The server's connection record packs its flags into
  bits and gives the 8 bytes back and 8 more: an idle plain connection measures 480 bytes (488
  before), an idle WebSocket 976 (984), an idle HTTP/2 connection 2,360 (2,368).

## [0.90.0] - 2026-10-27

### Changed

- **P-256 has a field code of its own** (RFC-0028 S-6; RFC-0014's C-7, reopened by the owner):
  four 64-bit limbs, the multiplication, squaring, addition and subtraction written out for
  P-256's prime - whose shape makes each step of the Montgomery reduction one multiplication
  where the general code has four - and the inversion by a fixed chain of 255 squarings and
  12 multiplications. Same representation as the general code, so every value and result is
  the same; branch-free at every optimisation level, as before. Built with GCC 16 or Clang,
  P-256 key agreement, signing and verification take 0.43 to 0.56 of the time they did (ECDH
  350-390 to 150-170 us, signature 160 to 86-91, verification 280-300 to 140-170); with GCC
  14, whose add-with-carry chains are weaker, 0.82 to 0.88. 64-bit builds with a 128-bit integer only; the
  32-bit-limb build and P-384 keep the general code. Tests: `test_unit_crypto` compares public
  keys, shared secrets, signatures and verifications from P-256's own field and from the
  general code at scalars 1, 2, n - 1, n - 2 and others.

## [0.89.0] - 2026-10-27

### Changed

- **The Zstandard encoder is about 6 % faster on x86 processors with BMI2** (RFC-0028 S-5): its
  block coder - matching, literals, sequences - is compiled a second time with BMI2 allowed
  (shifts by a register without the flags) and that build runs where the processor has it,
  asked once through the platform layer (new `platform/proven_sys_cpu.c`); elsewhere, and in
  the freestanding build, the plain build runs as before. The same C, the same frames. Levels 1
  to 3 went from 0.76-0.88 of libzstd's speed to 0.82-0.96 on four inputs; the target of 0.9 is
  met for text, not quite for C source, JSON or an executable (0.82-0.89). Tests:
  `test_unit_zstd_encode` checks its thirteen pinned frames from both builds.

## [0.88.0] - 2026-10-27

### Changed

- **RSA and finite-field Diffie-Hellman are about 16 to 24 % faster** (RFC-0028 S-4): a
  Montgomery squaring of its own (each product of two different limbs computed once and
  doubled: about three quarters of a multiplication's work), used for every squaring of the
  exponentiations; a multiplication whose product and reduction go in one pass; the inner
  loops four limbs a turn. With 64-bit limbs, RSA-2048 signing went from about 1,500 to 1,250 us,
  RSA-4096 from 11.0 to 8.4 ms, verification by 21 to 24 %, an ffdhe2048 shared secret from 727
  to 560 us; with 32-bit limbs RSA-2048 signing went from 5.9 to 3.4 ms. Signatures are the same
  bytes; nothing branches on or indexes by secret data (`ct-poison`, both limb sizes).
  **Tests:** `test_unit_crypto` checks the squaring against the product of a value with itself,
  in place too, on every modulus case and at operands of all ones and n - 1.

## [0.87.0] - 2026-10-27

### Changed

- **The Brotli decoder is 1.1 to 1.2 times faster** (RFC-0028 S-3): a copy inside the history
  goes sixteen bytes at a time at any length where the ring does not wrap (eight from 8 to 15
  back, and closer than 8 from a multiple of the distance), each as one load and one store - a
  loop of byte stores had stayed a loop; the bit reader no longer clears the bits above its
  count on every fill (they are the input's own next bits), and a code's table is built with a
  byte-table bit reversal. On four inputs at qualities 5 to 11, from 0.53-0.73 of libbrotli's
  speed (same process) to 0.62-0.84; the target of 0.7 is met for the executable and JSON at
  11, not for text (0.62-0.66). Output and verdicts unchanged: 2,362 streams decode byte-equal
  under the sanitizers, and libbrotli's verdicts on 1,437,490 damaged streams are as before.

## [0.86.0] - 2026-10-27

### Changed

- **The Zstandard decoder is 1.3 to 1.7 times faster** (RFC-0028 S-2): matches and literals
  copied sixteen bytes at a time into the output's slack (and a match closer than eight bytes
  from a multiple of its distance, eight at a time, instead of a byte at a time), each sequence
  table entry carrying its base value and extra bits, the repeat offsets kept in locals through
  the loop, and a second reload only where the bits could run out. On four inputs at levels 3
  and 19, `proven_zstd_decode_all` went from 0.40-0.51 of libzstd's speed (same process) to
  0.63-0.74, and a decoder given everything in one call from 0.40-0.50 to 0.51-0.72. A made
  decoder holds about 20 KiB of tables (14 before).
- **`proven_zstd_decode_all` decodes in place**: a frame that states its size and fits in what
  is left of `out` is decoded straight into `out`, with no window of its own - a 200,000-byte
  frame now holds about 20 KiB instead of more than 200 KiB. Bytes of `out` past `*written` may now
  be written (at most 32 past each such frame, inside `out`). What is accepted and refused is
  unchanged: 67,032 damaged streams gave libzstd's verdicts as before.
- **Tests:** `test_unit_zstd` adds `decode_all` into the caller's buffer - the memory held, no
  byte written past `out`, frames with and without a stated size in one input, a frame that
  does not fit after one that does, and matches one to 40 bytes back, whole and in steps.

## [0.85.0] - 2026-10-27

### Changed

- **ChaCha20-Poly1305 is about four times faster on x86** (RFC-0028 S-1). ChaCha20 runs four
  blocks at a time with SSE2 and eight with AVX2, and Poly1305 four blocks at a time with AVX2,
  in the platform layer (`platform/proven_sys_chacha.c`), chosen at run time as the AES
  instructions are; where neither exists, and in the freestanding build, the portable code runs
  as before. The portable Poly1305 uses three 64-bit limbs with 128-bit products where the
  compiler has them (five 26-bit limbs elsewhere, and in the build with 32-bit limbs). Sealing
  16 KiB went from 376 to 1,503 MiB/s on the development machine (AVX2), and 1,400 bytes from
  about 370 to 883 MiB/s. Output is bit-identical; no branch or index depends on the key or the
  text on any path. Tests: `test_unit_crypto` runs every ChaCha20-Poly1305 case on the portable
  code and on each width the processor has, adds ChaCha20 alone (counters to 2^32, and the wrap
  past it compared between the paths) and Poly1305 alone (RFC 8439 appendix A.3's edge cases).

## [0.84.0] - 2026-10-27

### Added

- **0-RTT over TCP** (RFC-0027): TLS early data for HTTP/1.1 and HTTP/2, in the event-driven
  server and client and the blocking server and client, when both TLS configurations set
  `early_data` (it was HTTP/3 only). A GET, HEAD or OPTIONS without a body on a new connection
  that resumes goes with the ClientHello and is answered before the client's Finished - one
  round trip of three saved. The server takes it under RFC-0021's rules (once per ticket, a
  10 s freshness window, the same suite and protocol), at most 16,384 bytes per ticket
  (`unexpected_message` past it), marks each request that arrived early
  (`proven_http_stream_early`; new: `proven_http_exchange_early` for the blocking server) and
  answers 425 itself to anything that is not safe to repeat. A client sends early only what
  is safe to repeat; a refusal sends the same bytes again after the handshake, and a 425 the
  request once more, not early. Over HTTP/2 the preface, the settings and one request go early.
  The engine's TCP handshake gains EndOfEarlyData and 0.5-RTT writes; only a connection whose
  owner asks sends or takes early data, so a program that drives the engine itself sees none.
- **Sessions for the transport wrapper.** A client configuration with `early_data` keeps the
  newest session of eight server names; `proven_tls_transport_client` given no session, and
  so `proven_tls_http_wrap`, resumes with it and keeps the one the connection ends with.
  Configurations without `early_data` behave as before.

### Changed

- **A TLS 1.3 server over TCP sends its ticket with its Finished** when it asks for no client
  certificate (RFC 8446 section 4.6.1): it computes the client's Finished, so the ticket no
  longer waits a round trip for it. A client that reads its answer and closes at once still
  leaves with a ticket - before this, one 0-RTT connection in fifteen went without one.
- **Tests:** `test_unit_ws_compress` waits for the server to be refused, or to be done pushing,
  instead of 10 s: under ThreadSanitizer the server was slower than that (seen at v0.53.0 and
  again now).
- **A response head over `max_head_bytes` is PROVEN_ERR_OUT_OF_BOUNDS over every protocol.** The
  event client said so over HTTP/1.1, as manual chapter 15 states; over HTTP/2 and HTTP/3 the
  stream was reset and the request ended with PROVEN_ERR_RESET. `proven_h2_event_t` gains
  `too_large`: a STREAM_RESET this side sent because the peer's header list was over
  `max_header_list_bytes` (the reset's code is still PROTOCOL_ERROR on the wire).
- **TLS over TCP refuses `quic_transport_parameters`.** A server that receives the extension
  in a ClientHello over TCP ends the handshake with a fatal `unsupported_extension` alert, as RFC
  9001 section 8.2 requires; until now it passed it over. A client already refused it in a
  server's EncryptedExtensions. No conforming client sends it over TCP.
- **Tests:** `test_unit_http_event_early` waits for the open connection's new ticket instead of
  30 ms (an internal hook): under a load average of 34 the ticket came later, and the first
  connection could still be open with a ticket of its own; it failed once that way in a release
  run. `test_unit_http_event` adds a head in three pieces whose leftover the server moves to the
  front of a buffer it already holds, and `test_unit_ws_event` a compressed message whose handler
  pauses in the middle of it: each fails if that copy is a byte short, which no test did before.
- **Documentation:** README-ko's module list names `zstd` and `brotli`, as the English one does.

## [0.83.0] - 2026-10-26

### Removed

- **The server's half of RSA key exchange** (the owner's decision of 2026-10-26). A server has
  refused `PROVEN_TLS_LEGACY_RSA_KEY_EXCHANGE` since v0.78.0; the code that decrypted a
  ClientKeyExchange stayed, reached only through an internal test hook as the peer the client
  was tested against. It is gone, with the hook: nothing in the library decrypts an RSA key
  exchange. No public API changes; a client still offers and performs RSA key exchange when its
  configuration names it. Tests: `test_unit_tls` runs the legacy suites against this library's
  server without the six of RSA key exchange (51 handshakes, was 69), and drops the two cases of
  a malformed RSA premaster; `test_unit_tls_legacy` checks the client's encryption by opening
  it with the private exponent. The client's RSA key exchange is run against OpenSSL's server
  outside the registered tests.

### Changed

- **Documentation:** both READMEs link the tutorial (`manual/manual-t-tutorial.md`, nine short
  programs, one new idea each) beside Chapter 0, with its web page, and list it
  under Documentation; until now it was reached only from the manual's contents page and Chapter 0.

- **Tests:** `test_unit_loop_ops` adds Unix-domain sockets through the loop (accepted, received
  on, connected by path) and batched datagrams received through the loop with URO/GRO asked for;
  `test_unit_net_selector` adds a datagram socket registered with either kind of selector. On
  Windows these reach AcceptEx on a Unix-domain listener, URO through an overlapped
  `WSARecvMsg`, and the selector's notice path for a datagram socket.

## [0.82.0] - 2026-10-25

RFC-0026: the other side's WebSocket takeover forbidden, and the event server's window changed
while it runs (the owner's decisions of 2026-10-25).

### Added

- **`compress_peer_no_takeover`** in `proven_ws_event_config_t` (the event server and the event
  client) and `proven_ws_conn_config_t`: with `compress` and takeover, this side keeps its own
  window and the other side must compress each message on its own. A server answers
  `client_no_context_takeover` unasked (RFC 7692 section 7.1.1.2); a client offers
  `server_no_context_takeover`, and a server that will not honour it declines the extension. An
  idle compressed connection that has sent and received a message holds 30,338 bytes instead of
  66,218 (event server, measured); the other side's short, similar messages shrink far less.
  `proven_ws_conn_open`, which negotiates nothing, refuses it with `PROVEN_ERR_INVALID_ARG`.
  The same for a program on the codec alone: `PROVEN_WS_DEFLATE_OFFER_PEER_NO_TAKEOVER`,
  `proven_ws_deflate_accept_peer_no_takeover` and `proven_ws_check_response_peer_no_takeover`.
  Aliases for each; chapter 12 (en/ko) and its example `ex_12_ws_deflate.c`.
- **`proven_http_event_server_set_window(server, n)`**: while the server runs, a ceiling on the
  request body a client may send ahead of the handler - per stream and per connection, HTTP/2 and
  HTTP/3 - for the connections open and those to come. Room is given back only up to it; windows
  that grow stop at it and grow again when it is raised; a configured window stays the most a
  protocol gives. What was granted stands (an HTTP/2 window said lower holds once acknowledged;
  QUIC credit cannot be taken back, and a stream opened later on an open HTTP/3 connection may
  still use the window promised at its handshake). Each HTTP/2 connection says `min(n, its window)`
  as its initial window. `INVALID_ARG` for 0 or more than 2^31-1. Alias
  `xcv_http_event_server_set_window`; chapter 15 and 17 (en/ko), used in `ex_17_server.c`.
  `struct proven_h2_conn` stays 400 bytes.

## [0.81.0] - 2026-10-25

RFC-0025: the event loop becomes a completion model, and Windows gets IOCP (the owner's
decisions of 2026-10-24: one release with everything).

### Added

- **`PROVEN_ERR_CANCELLED`**, after `PROVEN_ERR_PROTOCOL`: an operation started on an event loop
  was cancelled before it finished. **`PROVEN_ERR_LAST` moves to it**; an exhaustive `switch`
  over `proven_err_t` needs the new case. Alias `XCV_ERR_CANCELLED`.
- **The loop's operations that complete** (`loop.h`, chapter 15 section 5): a connection given
  to the loop (`proven_loop_sock_t`, `proven_loop_attach`, or `proven_loop_connect`) with a table
  of functions (`proven_loop_sock_fns_t`: `received`, `writable`, `connected`, `closed`);
  `proven_loop_recv` (a receive of zero bytes holds no buffer while it waits, or a receive into a
  buffer) and `proven_loop_recv_cancel`; `proven_loop_send` (straight to the socket, the rest
  copied into the loop's buffers, up to 64 KiB per connection), `proven_loop_send_queued` and
  `proven_loop_send_wait`; `proven_loop_close`, after which `closed` comes last; and
  `proven_loop_accept` with `proven_loop_accept_cancel`. Every operation is answered exactly
  once, on the loop's thread, never from inside the call that started it; a cancelled one with
  `PROVEN_ERR_CANCELLED`. A `proven_loop_sock_t` is 72 bytes (120 on Windows). Aliases for each.
  A new manual example, `ex_15_echo.c`, uses every one; `tests/test_unit_loop_ops` runs every
  operation on the system's selector and on the poll kind.
- **`PROVEN_NET_SELECTOR_IOCP`**, after `PROVEN_NET_SELECTOR_KQUEUE`: the kind of selector
  `proven_net_selector_create` makes on Windows (below). Alias `XCV_NET_SELECTOR_IOCP`. A
  `switch` over `proven_net_selector_kind_t` without a default needs the new case.

### Changed

- **On Windows the selector is built on an I/O completion port** (RFC-0025 step 7), where it
  was the poll kind over `WSAPoll`: a connection is watched for reading by a receive of zero
  bytes; room to write, a connection waiting to be accepted, a datagram, and a connection lost
  while nothing is asked of it by `WSAEventSelect` and a wait of the system's thread pool, which
  posts to the port (about 500 bytes and two handles per socket while asked). Each wait checks
  the sockets so reported with `WSAPoll` at no wait, so what it reports is what the poll kind
  reports; `tests/test_unit_net_selector` (which now also fills a socket and checks that a sleeping wait is told when it can write again) passes, three times
  in a row on Windows 11 for x86-64 and for i686, with the blocking HTTP server and client,
  WebSocket and TLS-over-socket tests. What it changes for a program: `alloc` holds about 170
  bytes more per registered socket (64-bit); a connection the selector has watched for reading stays
  bound to its port while open, so it cannot later be read through a loop or another selector
  (another selector falls back to a notice); `proven_net_selector_destroy` cancels what the
  system holds and waits for it, up to two seconds. An accepted socket no longer inherits its
  listener's `WSAEventSelect`. `proven_net_selector_create_poll` still makes the poll kind.
- **Windows, measured** (RFC-0025 step 8; documentation only). The whole suite on a Windows 11
  test virtual machine: 366 PASS, 0 FAIL, 10 SKIP (the POSIX-only fixtures) on x86-64 and on i686.
  The loop, selector, event server and client, WebSocket event and blocking server tests pass
  again with the system's full page heap on, both word sizes. A load program, server and client
  on that machine over loopback, two runs: ten connections making requests among 10,000 held
  were answered 51,000 to 53,000 times a second at a median of 0.15 ms - as among 1,000, where
  under `WSAPoll` it was 147 a second at 66 ms - with 536 bytes allocated per idle connection;
  the blocking server on the selector, 52,000 to 53,000 at 0.15 ms. The figures replace "not yet
  measured" in README, chapters 9, 11 and 15 (section 14 has the table) and `http_server.h`.

- **On Windows the loop is built on an I/O completion port** (RFC-0025 step 6), where it waited
  with `WSAPoll` before: receives (of zero bytes, or into a buffer), sends of a connection's
  buffers in one `WSASend`, accepts (`AcceptEx`), connects (`ConnectEx`), UDP receives
  (`WSARecvMsg`, segment sizes included), and a post to the port as the waker. Nothing it calls
  is undocumented. A round looks at the port again without waiting, up to 64 times, while it
  reports something, so that many connections waiting are accepted in one round as the
  selector's drain did. The loop and event tests (ten programs) pass on Windows 11 built for
  x86-64 and for i686; the whole suite runs there before the release. What it changes for a program: the system writes into a
  receive's buffer until the receive is answered, so on Windows a receive into a buffer that is
  cancelled after data reached it is answered with that data rather than `PROVEN_ERR_CANCELLED`;
  `proven_loop_destroy` cancels what the system still holds and waits for it (up to two seconds)
  before it frees anything; a `proven_loop_sock_t` is 120 bytes there and a
  `proven_loop_accept_t` 400, and an idle connection holds 48 bytes more than on Linux (plain
  536, WebSocket 1,032, HTTP/2 without header tables 2,064 bytes measured on x86-64): the tests
  bound them there at 576, 1,088 and 2,112. A Unix-domain connect through the loop is made at once (it is not
  an operation of the port).
- **The event-driven server runs on the loop's operations** (RFC-0025 step 2): each connection
  waits for input with a receive of zero bytes and sends through the loop - straight to the
  socket when nothing waits, the rest held in the loop's chunks; a response's head and body go
  in one write. Behaviour seen through `http_event.h`, HTTP/2 and WebSocket included, is
  unchanged. An idle plain connection now holds 488 bytes (448 before; the test still fails above
  512), an idle TLS connection 1,736 (1,704), an idle HTTP/2 connection 2,368. On one Linux machine,
  with 50,000 connections held and 500 active, requests per second are as before (medians of
  four runs each, 179,800 against 178,900).
- **TLS on the event-driven server costs less memory and fewer copies** (RFC-0025 step 3): an
  HTTP/1 TLS connection quiet for a second between requests gives back the expanded form of its
  record keys (wiped) and keeps the keys they were made from; the next request remakes them. An
  idle TLS connection quiet for a second now holds 1,080 bytes (1,704 in v0.80.0). Records are
  sealed straight into the loop's send buffers - the engine keeps no output buffer for them and
  nothing the socket does not take is copied again. The CBC suites keep the former path.
- **AES key schedule on the processor's instructions** (x86 with AES-NI): a key is expanded in
  about 0.12 microseconds where it took 5.9 (AES-128; 0.14 against 7.7 for AES-256), which also
  shortens every TLS handshake's key installs. Other processors keep the portable schedule.
- **The event-driven client (HTTP/1.1 and HTTP/2) and the WebSocket event client run on the
  loop's operations** (RFC-0025 step 4): connections are made by the loop, read with a receive of
  zero bytes and written through the loop. Behaviour seen through `http_event_client.h` and
  `ws_event.h` is unchanged. `proven_http_event_client_destroy`, like the server's: connections
  the loop has not answered `closed` for keep their memory, and the client's struct, until the
  loop's next round or `proven_loop_destroy`.
- **HTTP/3 (server and client) runs on the loop's operations** (RFC-0025 step 5): each UDP socket
  receives into a buffer of its own while a receive is in flight - 64 KiB for each HTTP/3 server
  socket and each HTTP/3 client connection, where one buffer was shared before. The internal
  readiness calls the drivers used until now are gone: nothing in the library watches a socket for
  readiness through the loop any more.
- `proven_http_event_server_destroy`: what the loop has not answered yet - a listener's accept,
  a connection's socket - keeps its memory, and the server's struct, until the loop's next round
  or `proven_loop_destroy`. A program that counts its allocator to zero right after the destroy
  now gives the loop one round first.
- `proven_loop_destroy` now gives what has already ended its last answer - `closed` of a socket
  given to `proven_loop_close`, `PROVEN_ERR_CANCELLED` of a cancelled accept - so that its owner
  can free it; nothing else is called.
- `proven_http_stream_write` may take part of a short piece more often than before, as its
  contract always allowed: the chapter 15 example's pump, which assumed all or nothing for one
  line, now keeps its place within the line.

### Removed

- **`proven_loop_io_add`, `proven_loop_io_set`, `proven_loop_io_remove`, `proven_loop_io_count`,
  `proven_loop_io_t` and `proven_loop_io_fn`** (the owner's decision of 2026-10-23: removed in the
  release that brings the operations, with no deprecation period), and their six `xcv_` aliases.
  A program that watched a socket of its own with them now starts a receive of zero bytes
  (`proven_loop_recv` with an empty buffer) where it asked for readable, and sends with
  `proven_loop_send` instead of asking for writable.

### Fixed

- **The freestanding build compiles with clang 23**, whose `-Wunused-but-set-global` (an error
  under the build's `-Werror`) stopped the wasm32 target at `crypto_aes.c`: the portable-AES
  switch, set but never read where there is no hardware path, is now read there.

## [0.80.0] - 2026-10-24

RFC-0024 piece B: WebSocket context takeover (the owner's decisions of 2026-10-24: on whenever
compression is, with a window of 11 bits unless set; and public helpers for the codec).

### Changed

- **A WebSocket connection with `compress` now keeps its window from one message to the next
  (context takeover, RFC 7692), in both drivers and both directions, unless the other side
  forbids it or the new `compress_no_takeover` is set.** Short, similar messages now shrink:
  measured over 2,000 messages each, chat JSON of about 140 bytes to 22% of its size (81% each
  on its own), quotes of about 60 bytes and pings of about 25 to 39% and 26% (not compressed
  before: under 64 bytes). A message of 8 bytes or more is compressed (64 without takeover);
  shorter ones go as they are and stay out of the window. The price is memory for the life of
  the connection from its first compressed message: a compressor of about 28 KiB at the new
  default window (`compress_window_bits` 0 is now 11 under takeover, 15 without) and a
  decompressor of about 35 KiB - an idle compressed connection on the event-driven server
  measured at about 64 KiB, against under 1 KiB with `compress_no_takeover`. Connections
  without `compress` are unchanged.
- A client with `compress` offers `permessage-deflate; client_max_window_bits` and accepts any
  answer RFC 7692 allows; a server answers an offer with no parameter unless the offer forbade
  takeover. With `compress_no_takeover` both send what they sent before, byte for byte.
- **`proven_ws_conn_open` (no handshake) now means takeover in both directions with
  `compress`.** Two ends must agree: an end built before v0.80.0 means none, and reading a
  v0.80.0 sender's second compressed message it ends the connection with 1007. Give the newer
  end `compress_no_takeover`.
- The warning about compressing a secret beside text the other side chose now says that under
  takeover the two need not share a message: earlier messages change a later one's length.

### Added

- `PROVEN_WS_DEFLATE_OFFER_TAKEOVER`, `proven_ws_deflate_terms_t`,
  `proven_ws_deflate_accept_takeover` and `proven_ws_check_response_takeover`: the codec's
  negotiation with takeover, for a program that drives frames itself; the terms say who may
  keep a window and how large each side's may be. `proven_ws_deflate_accept` and
  `proven_ws_check_response_deflate` are unchanged.
- `proven_inflate_restart`: a new stream that keeps the last 32 KiB, for a takeover peer that
  ends a message with a final block (RFC 7692 section 7.2.3.4).
- `compress_no_takeover` in `proven_ws_conn_config_t` and `proven_ws_event_config_t`.
- Aliases for the five new names; chapter 12 (en/ko) section 9 with the measurements, chapter
  16 (en/ko) on `proven_inflate_restart`; the codec example uses the new helpers.

### Fixed

- `ws.h` said the library had no DEFLATE and spoke no extension; `ws_conn.h` said a connection
  does not compress.

## [0.79.0] - 2026-10-23

RFC-0024 piece A: HTTP/2 settings changed after the connection is made (the owner's decisions
of 2026-10-23: both the stream count and the window, the engine and the event server).

### Added

- `proven_h2_conn_set_max_streams` and `proven_h2_conn_set_initial_window` change
  SETTINGS_MAX_CONCURRENT_STREAMS and SETTINGS_INITIAL_WINDOW_SIZE after the opening. The
  values given at creation are the ceilings (`PROVEN_ERR_INVALID_ARG` above them), so what a
  connection may hold stays fixed when it is made. A new value holds once the peer
  acknowledges it; until then the larger of the two is enforced, so nothing the peer sent in
  good faith is refused. Streams already open are not touched; a window change moves every
  open stream's window by the difference (RFC 9113 section 6.9.2), a raise at once. One change
  is in flight at a time: calls made while it waits are sent together, with the latest values,
  when it is acknowledged. On a client the stream number also caps this side's own opening, at
  once. An idle connection still holds one block of at most 400 bytes.
- `proven_http_event_server_set_max_streams` changes `max_concurrent_streams` while the server
  runs, 1 to the configured value. HTTP/2 connections open now say the new number and those
  made later open with it. HTTP/3 cannot take back what a client was allowed (RFC 9000 section
  4.6): from then on credit follows the new number, so a lower one shows as requests end, and a
  higher one is given at once. The window has no event-server call yet.
- Aliases `xcv_h2_conn_set_max_streams`, `xcv_h2_conn_set_initial_window`,
  `xcv_http_event_server_set_max_streams`; chapter 17 (en/ko) documents all three, and its
  examples use them.

### Fixed

- Chapter 14 (en/ko) named one test file, `tests/test_docs_tls_examples.c`, where two run its
  examples: `test_docs_tls_example_https.c` and `test_docs_tls_example_engine.c`.

## [0.78.0] - 2026-10-23

Three of the owner's decisions of 2026-10-23.

### Removed

- `proven_tls_self_signed` (and `xcv_tls_self_signed`) is no longer public API. An identity
  comes from files: make a self-signed pair with a tool - `openssl req -x509 -newkey ed25519
  -nodes -days 30 -subj /CN=NAME -addext subjectAltName=DNS:NAME -keyout key.pem -out cert.pem`
  - and pass the two PEM texts as `certificate_pem` and `private_key_pem`. Chapter 14 says how.
  The function stays inside the library for its tests.

### Changed

- **A server refuses RSA key exchange.** `proven_tls_server_create` returns
  `PROVEN_ERR_INVALID_ARG` for a configuration with `PROVEN_TLS_LEGACY_RSA_KEY_EXCHANGE`, and so
  does every server on it (the transport server, the event-driven server when it is made, the
  QUIC server). A server that decrypts what a client chose is one mistake from signing anything
  with its key, in every protocol (Bleichenbacher; ROBOT). Clients keep the bit, to reach old
  servers and devices; the risk is not theirs.
- Chapter 14's two examples take the certificate and key as command-line arguments; with none,
  they print the OpenSSL command. Two registered tests issue an identity and run them with it,
  so the suite still runs both. The engine example now uses the system clock.
- The idle-connection target for TLS on the event-driven server is 2 KiB (plain stays 1 KiB):
  a test measures 1,704 bytes for an idle TLS connection and fails at 2 KiB.

## [0.77.1] - 2026-10-23

### Fixed

- `proven_http_event_server_listen` with `http3` at port 0 could fail with
  `PROVEN_ERR_BUSY` when the UDP port with the number TCP was given belonged to another
  socket. It now tries another number, up to 17 in all; a port the caller named is unchanged.
  Seen as a rare failure of `test_unit_http_event_h3` when many ran at once.
- `test_unit_http_event_h3`'s check that a failed listen leaves its TCP port free took its port
  from port 0, and a test running at the same time could be given it in between. It now uses a
  port below every system's ephemeral range. 400 runs, 16 at a time, passed.

### Changed

- Every type the library defines carries its prefix: 105 file-local and internal names ending
  in `_t` gained `proven_` (no public name changed). The manual's examples name their own types
  with `ex_`, and chapter 0 says why: POSIX reserves the `_t` suffix, and a prefix is what
  keeps a name from meeting a system's.
- `./nob cross` has four more targets, the other optimisation levels: gcc at `-O1` and `-Os`,
  clang at `-O2`, and 32-bit gcc at `-O1`. Every other mode compiles at `-O0` or `-O3`.

## [0.77.0] - 2026-10-23

### Changed

- AES-GCM on x86 seals and opens in one pass (RFC-0023): the counter mode's blocks go through
  their rounds while the ciphertext blocks are multiplied for GHASH, with the same AES-NI and
  PCLMULQDQ instructions as before, chosen at run time as before; the powers of the GHASH key are
  made once a key instead of once a call. Measured on one Coffee Lake host at `-O3`, AES-128-GCM
  on a 1,452-byte QUIC packet: sealing 2,394 to about 1,750 cycles, opening 2,454 to about 1,790
  (-26 %); a 16 KiB TLS record 1.26 to 0.91 cycles a byte. 32-bit x86 (four blocks at a time):
  -9 to -13 % a packet. AArch64 and the portable code are unchanged.
- gcc at `-O2` left the hardware AES-GCM's loops over the blocks in flight rolled, and it ran at
  2.2 cycles a byte instead of 1.7; that part of the file is now compiled as at `-O3` by gcc
  whenever the build optimises (clang unrolls them itself). At `-O2` the packet seal is 1.21
  cycles a byte, from 2.21. On loopback, this library at both ends, gcc `-O2`, 1 GiB, median of
  five: HTTP/3 6,392 to 8,458 Mbit/s and HTTP/2 5,304 to 6,695, with 25 to 34 % less user time
  per GiB on each side.
- Opening: the plaintext is now written while the tag is computed and, when the tag does not
  match, cleared before the call returns (it was decrypted only after the check). The result
  either way is `false` and an output of zeros; no caller in this library reads the output before
  the call returns.
- An idle TLS connection holds about 1.25 KiB instead of about 1 KiB (the kept powers: 112 bytes
  per direction); a QUIC connection 864 bytes more (nine key sets). Header protection keeps an
  AES key with no GHASH state. The test bounds on idle TLS pairs are raised to 2,600 bytes (2,900 with CBC).
- A received 1-RTT packet makes its header-protection mask once instead of twice.

## [0.76.0] - 2026-10-22

### Added

- Five string helpers (RFC-0022), all pure computation and freestanding-available, with `xcv_`
  aliases: `proven_u8str_view_eq_ascii_ci` and `proven_u8str_view_starts_with_ascii_ci` (ASCII
  letters compared without case, every other byte as it is - for HTTP field names, URL schemes,
  MIME types); `proven_utf8_encode_one` (one code point as UTF-8, 0 for a surrogate or past
  U+10FFFF); `proven_utf8_validate` (all of a view well-formed UTF-8, with the offset of the first
  bad byte); `proven_u8str_view_from_bytes` (a view of any object's bytes without a cast).

### Changed

- The library's own fifteen private copies of ASCII case-insensitive comparison (the HTTP, URL,
  cookie, WebSocket and certificate code) now use `proven_u8str_view_eq_ascii_ci`. No behaviour
  changes; a view with a NULL pointer and a nonzero size now compares unequal instead of being
  read.

## [0.75.0] - 2026-10-22

### Changed

- HTTP/2's windows grow while bodies are read, as HTTP/3's have since v0.71.0: with
  `http2_window_bytes` 0 (the default) in `proven_http_event_server_config_t` and
  `proven_http_event_client_config_t`, a stream's receive window starts at 65,535, doubles while
  its reader takes half of it within two round trips (the round trip taken from this side's
  first SETTINGS to their acknowledgement), up to 16 MiB, and the connection's follows up to
  24 MiB; a body not read stops the growth, so a paused request holds what it held. A value set
  stays fixed. One 64 MiB download between this library's client and server through a relay with
  10 ms each way: 16 Mbit/s with the window fixed at 65,535, 1,310 growing (25 ms each way: 6
  and 603). The public `h2_conn` engine is unchanged unless the event drivers turn growth on.

## [0.74.0] - 2026-10-22

### Changed

- HTTP/3 on Windows sends and receives datagrams in batches, as on Linux since v0.68.0: one
  `WSASendMsg` with `UDP_SEND_MSG_SIZE` carries a round's datagrams of one size (USO), and a
  socket asks for `UDP_RECV_MAX_COALESCED_SIZE` (URO, at most 65,507 bytes) and splits what
  `WSARecvMsg` hands back by the size it reports. A Windows that refuses the option is
  remembered and sends one datagram a call, as before. On the Windows 11 test VM, this server to
  this client over loopback, 256 MiB: 2,545 Mbit/s over HTTP/3 against 1,021 one call a datagram
  (x86-64; i686 1,807 against 845), and kernel time per GiB from 5.62 s to 0.81 s; HTTP/2 1,919.
  No public API change.

## [0.73.2] - 2026-10-22

### Fixed

- HTTP/3 is held to the ALPN name `h3` over QUIC (RFC 9114 section 3.1). The event client offered
  its TLS configuration's whole list over QUIC (`h2` and `h3`, say) and took whatever the server
  chose, and the event server chose its own first preference: between this library's client and
  server every HTTP/3 connection since v0.65.0 agreed `h2` and spoke HTTP/3 under it, unseen
  because neither end looked at the name. Now the client offers `h3` alone and takes nothing
  else, and the server agrees `h3` alone whatever its list's order; a QUIC server that does not
  offer `h3` ends the request with PROVEN_ERR_UNSUPPORTED, as chapter 17 already said. Other
  implementations were not affected: curl, aioquic and browsers offer `h3` alone over QUIC, and
  public servers chose `h3`. No public API change.

### Changed

- `test_unit_http_event_client_h3` has a scripted server: QUIC from the engine and HTTP/3 written
  by hand, so that the client meets what the event server never sends - an interim response, a
  malformed head, a body shorter or longer than its Content-Length, a reset, a request refused
  with `H3_REQUEST_REJECTED`, trailers, a `br` body. And `max_connections` across HTTP/2 and
  HTTP/3, both ways. No library change.
- The comment on `max_connections` in `proven_http_event_client_config_t` names HTTP/3, which it
  has counted since v0.65.0.

## [0.73.1] - 2026-10-22

### Fixed

- A TLS server over TCP now passes over early data it does not take, as RFC 8446 section 4.2.10
  asks: a client of another make that presents a ticket issued over QUIC on a TCP connection,
  with early data after its ClientHello, completes the handshake instead of failing it. After a
  HelloRetryRequest the server skips application_data records until the second ClientHello;
  otherwise records that do not open under the handshake keys, until one does; at most 64 KiB,
  each record counted with its header. Past that the connection ends as before. No public API
  change. Test: `test_unit_tls` section "early data over TCP, passed over".
- `test_unit_http_event_h2` no longer passes a null pointer to `memcpy` for an empty DATA event
  (undefined behaviour in the test's own code, seen by UBSan).

## [0.73.0] - 2026-10-21

### Added

- 0-RTT over HTTP/3 (RFC-0021): `early_data` in `proven_tls_options_t`, and
  `proven_http_stream_early` (alias `xcv_http_stream_early`). With it on both sides, a client
  that resumes sends GET, HEAD and OPTIONS requests without a body in its first packet and the
  server answers them in its first reply: one round trip instead of two for a new connection
  (measured over a relay with a 20 ms round trip: 43 ms to 22 ms for a GET of 1,000 bytes). A
  server accepts early data only on a ticket it issued over QUIC under the same configuration,
  for the same cipher suite, protocol and transport limits, with an age within 10 s of the truth,
  never after a HelloRetryRequest, and **once per ticket** - a register of 4,096 tickets per
  configuration (96 KiB, made with it), early data refused when it is full. Early data can still
  be replayed by an attacker who holds the client's flight back: a handler sees
  `proven_http_stream_early` and may answer 425 (Too Early), the server answers 425 itself to
  anything other than GET, HEAD and OPTIONS without a body that arrives early, and the client
  sends a refused or 425 request again once after the handshake. Off by default; not with
  `no_resumption`. Over TCP nothing changes: tickets issued there never allow early data (a
  client of another make that offers early data over TCP on a ticket issued over QUIC fails its
  handshake - see chapter 14).
- QUIC NEW_TOKEN (RFC 9000 section 8.1.3): the HTTP/3 server gives each client a token bound to
  its IP address and good for a day; the client's next connection brings it back and is
  validated at once - no limit of three times what it sent, no Retry under `http3_retry` - so a
  first answer above about 3.6 KB is not held back a round trip (an 8 KB answer over 0-RTT: 42 to
  22 ms at a 20 ms round trip). The event client keeps the token in the origin's session and uses
  it once.
- Tests: `test_unit_http_event_early`; early data in `test_unit_tls_quic` (each condition, a
  replayed ClientHello, a full register, a TCP ticket, a ticket with another early_data value);
  0-RTT and NEW_TOKEN in `test_unit_quic_conn` (one round trip, a refusal, a loss, limits too
  small after a refusal, the frames a 0-RTT packet may not carry, a token from another address or
  too old).

### Changed

- `PROVEN_TLS_SESSION_SIZE` is 2,048 bytes (was 1,024) and `proven_tls_session_t` is aligned to
  8: a session also keeps the protocol agreed, the server's 0-RTT limits and a NEW_TOKEN token.
  **Callers must be recompiled**; a session written by an older version reads as empty (one full
  handshake). The event client's sessions take at most 256 KiB (was 128 KiB).
- The QUIC Retry token now begins with a byte naming its kind; a Retry token issued by an older
  version is dropped (it is good for ten seconds anyway).

### Fixed

- The event client's session cache (v0.72.0): a connection that closed late stored its session
  again, putting an older ticket back over the newer one a later connection had stored; it now
  stores only what it learned since it last stored. An HTTP/3 connection's ticket that came after
  its last request ended reached the cache only when the connection was gone, after QUIC's
  closing period; the client now stores it before it makes the next connection to that origin.
  Neither stopped resumption (an older ticket still resumes), but with 0-RTT, whose tickets carry
  early data once, half the attempts at a 100 ms round trip were refused before these fixes.
- `proven_tls_session_t` is aligned to 8 bytes: the engine reads its record in place, and a
  session embedded at an odd offset was read unaligned (UBSan found it once the size changed).
- Chapter 17 said the event client keeps no TLS session; since v0.72.0 it does.

## [0.72.0] - 2026-10-21

### Changed

- The event-driven client resumes TLS sessions (RFC-0020; no API change). A second connection to
  an origin - over HTTP/1.1, HTTP/2 or HTTP/3 - offers the session the last connection to it
  learned from the server's ticket, and when the server takes it skips the certificates and a
  signature: measured in memory, a client's handshake with a P-256 server from 765 to 177 us, a
  server's with an RSA-2048 chain from 1,691 to 180 us, the server's first flight from 2,189 to 235
  bytes (which over QUIC also keeps it under the amplification limit). The client keeps the
  sessions of 64 origins for TCP and 64 for QUIC (at most 128 KiB), gives up and wipes the least
  recently used, never offers a session learned over TCP on QUIC, and wipes them all when it is
  destroyed; a ticket the server refuses is answered by a full handshake, and if no new one comes
  in its place it is dropped rather than offered again. A connection stores only a ticket it
  learned, so connections made together do not overwrite one another's. The TLS configuration's
  `no_resumption` turns it off. The WebSocket client and the blocking client do not keep sessions.
- Tests: `test_unit_http_event_client_resume` - a second connection resumes over each protocol,
  none does with `no_resumption`, TCP's sessions stay off QUIC, a server with new ticket keys is
  answered, a refused ticket with nothing in its place dropped, connections made together, and the
  cache's bound.

## [0.71.0] - 2026-10-19

### Changed

- HTTP/3 flow-control windows grow (RFC-0019 section 9). With `http3_window_bytes` left at 0 - in
  the event server and the event client - a stream's window starts at 256 KiB and doubles, up to
  16 MiB, each time the reader has emptied half of it within two round trips of its last move; the
  connection's starts at 1 MiB, keeps one and a half of the largest stream window and grows the
  same way, up to 24 MiB. A body that is not read stops the growth, so a paused or slow reader
  holds no more than the window it had. The send buffers grow with what the path carries - twice
  the congestion window - within what the peer has granted beyond what it acknowledged, up to the
  same caps: a peer that grants 24 MiB and acknowledges nothing leaves them at their configured
  256 KiB and 1 MiB. A value set in `http3_window_bytes` is fixed, as
  before. The fixed 256 KiB had held one HTTP/3 download over a 20 ms round trip to about 46
  Mbit/s; through a relay with 10 ms each way it now runs at 64 to 70 (100 MiB: about 68, the
  same as with every window quadrupled - the relay's ceiling), and with 25 ms each way 19 to 43.
  No function changed; the default's documentation in `http_event.h`, `http_event_client.h` and
  manual chapters 15 and 17 did.
- Tests: `test_unit_quic_conn` - 8 MiB over a 20 ms round trip in less than four tenths of the time
  with growth on (0.22 s against 1.09 s), a reader that reads nothing holding with growth on what it
  held with fixed windows, and a sender facing a 24 MiB grant that is never acknowledged holding no
  more than its configured buffers.

## [0.70.0] - 2026-10-19

### Changed

- The event loop's timers fire at the time asked for (RFC-0019 T-1). `proven_loop_timer_set`
  rounded `ms` up to the loop's 16 ms tick and fired at the next boundary after it - up to 16 ms
  late, more for short timers; each timer now keeps its exact due time inside the same 16 ms wheel,
  the loop sleeps until the earliest one, and timers that come due together fire earliest first,
  within a slot too. On POSIX a timer fires within about a millisecond of its time; on Windows the
  wait still ends at the system timer's interval (about 16 ms). A timer never fires early, an idle
  loop wakes no more often than before (a flat 1 ms tick, measured, would have doubled it; a timer
  a whole turn of the wheel away - 16.4 s - never makes the loop's deadline a time already past),
  a poll with 10,000 far timers costs about 1 us (0.8 before: the walk is capped), and no
  function or structure changed - only the documented rounding (`loop.h`, manual chapters 15 and
  17). Every event driver's timers fire sooner, within their contracts. Measured for HTTP/3
  through a relay with 1 ms of delay each way: a 20 MiB download from 149 to 213 Mbit/s; with 2 %
  loss, the 90th percentile of a request from 17-52 ms (two runs) to 10 ms; paths with 10 ms each
  way unchanged.
- Tests: `test_unit_loop` checks a 3 ms timer's firing (never early; within 12 ms on POSIX) and the
  order of two timers due within one slot.

## [0.69.0] - 2026-10-18

### Fixed

- HTTP/3: the event server's and the event client's UDP sockets set the don't-fragment bit and
  fragment nothing on this side (RFC-0018 section 11; RFC 9000 section 14) - on Linux
  `IP_PMTUDISC_PROBE` and `IPV6_PMTUDISC_PROBE` (`_DO` where `_PROBE` is missing), on Windows
  `IP_DONTFRAGMENT` and `IPV6_DONTFRAG`, on the BSDs `IP_DONTFRAG` and `IPV6_DONTFRAG`. They had
  kept the system's default, which on Linux fragments a datagram locally once the kernel has
  learned a smaller path MTU: a PMTU probe could pass in fragments and the search settle on a size
  the path does not carry whole. A datagram the kernel now refuses as too large is lost as UDP may
  lose it, which is what the search reads. With the bit set the two public servers checked still
  take what they took before (1,350 and 1,452 bytes). No API change.
- Tests: `test_unit_net_udp_segments` checks the mode the socket reports on Linux (IPv4 and IPv6)
  and that 1,452-byte datagrams still flow.

## [0.68.0] - 2026-10-18

### Changed

- HTTP/3 on Linux sends a round's datagrams together and receives them together (RFC-0018 S-3;
  no API change). The event server and the event client gather the datagrams a connection has
  for one address while they are one size and hand them to the kernel in one call
  (`UDP_SEGMENT`, GSO: up to 64 datagrams and 65,507 bytes - 45 of 1,452); their UDP sockets ask
  for `UDP_GRO`, and a receive that holds several datagrams is split and each handed to the QUIC
  connection as if alone. A kernel without `UDP_SEGMENT` is told apart before the first batch (by
  asking for the socket option: a kernel before 4.18 would otherwise ignore the request and send a
  batch as one large datagram); a refusal before GSO has ever worked in the process is remembered,
  and any failure after that - a route whose MTU shrank below the size - is that batch's alone; a
  refused batch goes one datagram at a time, not dropped. Every other platform sends one datagram
  a call, as before (Windows' USO and URO are not used). What the socket will not take is kept, a batch's
  worth, and sent when it will. Measured on Linux loopback with this library at both ends, one
  1 GiB download through a handler that costs next to nothing, median of five: HTTP/3 from 2,675
  to 4,380 Mbit/s, 0.95 of HTTP/2 (4,604 in the same run); system time per GiB from 1.40 to 0.15 s
  on the client and from 1.86 to 0.25 s on the server - below HTTP/2's 0.40 and 0.58. One 100 MiB
  download from the event server to curl: 219 to 369 MiB/s (HTTP/2 382).
- Tests: `test_unit_net_udp_segments` - batches of 1 to 64 datagrams of 1,452, 1,200 and 60
  bytes, with and without a shorter last one, sent in one call and one at a time, received with
  GRO and without: every datagram, its size and every byte; the refusals.
  `test_unit_http_event_h3_fallback` and `test_unit_http_event_client_h3_fallback` - the two
  HTTP/3 event tests again with datagrams sent one a call and no GRO, so the path every other
  platform takes is tested on Linux too.

## [0.67.0] - 2026-10-18

### Changed

- HTTP/3: a QUIC connection finds its path's datagram size (RFC-0018 S-2; RFC 9000 section 14.3,
  in the shape of RFC 8899; no API change). Datagrams start at 1,200 bytes as before; once the
  handshake is confirmed, a probe - a packet of PING and padding, alone, not counted in flight,
  its loss no congestion signal - tries 1,452 (or the peer's `max_udp_payload_size`, if less),
  then halves the interval between what passed and what failed, three tries a size, until they
  are less than 32 bytes apart. A path that carries 1,452 takes one probe; one that carries no
  more than 1,280 settles at 1,263. A path that stops carrying the size found is noticed by ten
  larger packets lost with none of them acknowledged, or by two probe timeouts in a row; the
  size goes back to 1,200 and is found again, and probes lost while nothing at all gets through
  do not count against any size. A new peer address starts again at 1,200. An idle connection
  sends nothing once the size is found. Measured on loopback with this library at both ends, one
  1 GiB download through a handler that costs next to nothing, median of five: HTTP/3 from 2,254
  to 2,675 Mbit/s, 0.55 of HTTP/2 (4,894 in the same run); system time per GiB from 1.74 to 1.40
  s on the client and from 2.33 to 1.86 s on the server. Against aioquic (the private check)
  both roles reach 1,452.
- Tests: `test_unit_quic_conn` gains the datagram size - 1,452 reached with one probe; a path
  that carries no more than 1,280 found without a packet lost or the window touched; a path that
  narrows, and one dark for thirty seconds, falling back and finding the size again.

## [0.66.0] - 2026-10-18

### Changed

- HTTP/3 is faster (RFC-0018 S-1; no API change). The QUIC connection's stream buffers copied,
  moved and zeroed a byte at a time; they now copy in blocks through the platform layer, as the
  event path has since v0.49.0. A receive buffer zeroes only a gap that arrives ahead of the data
  (not every byte), and one drained and given back grows again at once to the size its last fill
  needed - a larger fill before that forgotten by an eighth at each fill after - not from 1 KiB
  through doublings that copied what it held; a stream's send buffer is a ring, so
  the bytes waiting for acknowledgement are never moved. Bytes touched per byte delivered in the
  stream buffers: receiver 4.2 to 2.1, sender 2.0 to 1.0. Measured on loopback with this library
  at both ends, one 1 GiB download through a handler that costs next to nothing, median of five:
  HTTP/3 from 1,667 to 2,254 Mbit/s, 0.34 of HTTP/2 to about 0.46 (HTTP/2's median moved between
  4,654 and 4,958 from run to run); user time per GiB from 2.73 to 1.73 s on the client and from 2.89 to 1.51 s on the
  server. One 100 MiB download from the event server to curl: 174 to 217 MiB/s. What is left is
  mostly system calls (one per datagram) and the per-packet AES-GCM.

## [0.65.0] - 2026-10-17

### Added

- **The event-driven client speaks HTTP/3** (RFC 9114, over QUIC), the fifth and last piece of
  RFC-0017: `http3` and `http3_window_bytes` in `proven_http_event_client_config_t`, and `http3` in
  `proven_http_event_request_options_t`. A request that asks for it - with an `https` URL, on a
  client with `http3` - goes over HTTP/3, on one QUIC connection kept for its origin on a UDP
  socket of its own and shared by its requests; every other request goes as before, and nothing
  follows a server's `Alt-Svc`. **No fallback**: a server that does not answer over UDP ends the
  request with `PROVEN_ERR_TIMEOUT` after `connect_timeout_ms`, one that refuses `h3` with
  `PROVEN_ERR_UNSUPPORTED`, an untrusted one with `PROVEN_ERR_UNTRUSTED`, and no TCP connection is
  tried. The same callbacks and request calls; `proven_http_event_request_protocol` says 3;
  bodies both ways, `decompress` with zstd and br, pause by flow control (`http3_window_bytes`, as
  the server's), `retry_unsent` for a request the server refused unprocessed, `max_connections`
  counting QUIC connections with the TCP ones, the idle goodbye. In a build with
  `PROVEN_NO_HTTP3`, `http3` makes `proven_http_event_client_create` return
  `PROVEN_ERR_UNSUPPORTED`.
- `PROVEN_NO_HTTP3` now leaves 140,086 bytes out (1,140,207 bytes of code and data with it,
  1,000,121 without, at `-O2` on x86-64; the client's part, `http_event_client_h3.o`, is 19,591).
- Tests: `test_unit_http_event_client_h3` - the client against the event server on one loop over
  real UDP: the cases of the HTTP/2 client test the server can answer, the client's refusals, no
  fallback (a port where only TCP listens: `PROVEN_ERR_TIMEOUT`, no TCP connection tried), an
  untrusted server, the timeouts, and a server's GOAWAY sending the requests that wait for a
  stream to a new connection (`retry_unsent`).

## [0.64.0] - 2026-10-17

### Added

- **The event-driven server speaks HTTP/3** (RFC 9114, over QUIC, RFC 9000), the fourth piece
  of HTTP/3: `http3`, `http3_retry` and `http3_window_bytes` in
  `proven_http_event_server_config_t`, off by default. With `http3` on - over TLS, whose
  configuration must offer `h3` - each `proven_http_event_server_listen` also opens a UDP
  socket on the same address and port (a listen whose UDP socket cannot be had fails), and
  connections on it are told apart by their connection IDs. **Handlers do not change**: the same
  callbacks and `proven_http_stream_*` calls answer HTTP/1.1, HTTP/2 and HTTP/3, and
  `proven_http_stream_protocol` says 3. HTTP/1.1 and HTTP/2 responses carry
  `Alt-Svc: h3=":PORT"` unless the handler wrote its own. Bodies of any size both ways, gzip and
  zstd, a paused request held by QUIC's flow control (`http3_window_bytes`: 0 for 256 KiB a
  stream and 1 MiB a connection), the limits and timeouts of the configuration (each in the
  field's comment), and `max_connections` counting QUIC connections. `stop_listening` says
  goodbye in two GOAWAYs a round trip apart (RFC 9114 section 5.2), so that a request already on
  its way is answered; the UDP socket stays open until its last connection has gone, and
  listening again on the same port uses it. `http3_retry` answers every client's first packet
  with a Retry, so no state is kept for an address that has not shown it receives; without it
  an address is never sent more than three times what it sent, and a connection that asks
  nothing is let go after `head_timeout_ms`. The key for Retry tokens and stateless resets is
  drawn when the server is made; a short header to an unknown connection ID is answered with a
  stateless reset. WebSocket over HTTP/3 is not taken (`proven_ws_event_accept` refuses the
  stream); `proven_http_event_server_adopt` takes TCP connections only. In a build with
  `PROVEN_NO_HTTP3`, `http3` makes `proven_http_event_server_create` return
  `PROVEN_ERR_UNSUPPORTED`.
- HTTP/3: a server's goodbye in two steps (`proven_h3_conn_goaway_step`, internal).
- `PROVEN_NO_HTTP3` now leaves 119,455 bytes out (1,119,138 bytes of code and data with it,
  999,683 without, at `-O2` on x86-64; the server's part, `http_event_h3.o`, is 23,958).
- Tests: `test_unit_http_event_h3` - the event server over real UDP on loopback against a client
  made of this library's QUIC and HTTP/3 engines: every route of the HTTP/2 event tests that is
  not WebSocket, three hundred requests on one connection, a paused request, Alt-Svc, the
  limits, each timeout (a stalled request beside a busy download included), the two goodbyes, a
  listen again while the old socket is still in use, shutdown and destroy, Retry and a stateless
  reset.

### Fixed

- QUIC (since v0.62.0): a packet that held only acknowledgements was answered with one - RFC
  9000 section 13.2.1 says such a packet is not acknowledged - so two of these engines answered
  each other's ACKs for ever: a hundred datagrams a second on an idle connection in the
  simulated network, tens of thousands a second on loopback. Acknowledgements now go when an
  ack-eliciting packet is owed one, or with frames that are being sent anyway. aioquic never
  answers an ACK, so the interop check could not see it; seen while the event server's HTTP/3
  test was run, and `test_unit_quic_conn` reproduces it (an idle second: 100 datagrams before,
  none now).
- QUIC (since v0.62.0): an application's close (`proven_quic_conn_close`, whose call has no
  time) timed its closing period from the last time the engine had seen the clock, so a close
  asked for after a quiet spell was over at once and never sent; and a close to an address owed
  nothing more (the amplification limit) waited for the idle timeout. The closing period now
  starts at the first chance to send the close, and a peer's close that arrives before this
  side's own drains for three probe timeouts. Seen while the event server closed idle and
  half-open connections; `test_unit_quic_conn` reproduces each.
- HTTP/3 (since v0.63.0): an end with no bytes (`proven_h3_send_data` with nothing and the end)
  was not taken while the response's head waited behind a full send buffer, and a caller that
  does not offer it again never ended the response; `test_unit_h3_conn` reproduces it (a head
  behind five downloads). A request for `http` or `https` with neither `:authority` nor `Host`
  is now malformed (RFC 9114 section 4.3.1; HTTP/2's rules, which the head follows otherwise,
  only advise it), and a GOAWAY or CANCEL_PUSH frame that says it is larger than any control
  frame is H3_EXCESSIVE_LOAD, as SETTINGS is, rather than H3_FRAME_ERROR - both found by h3spec.

## [0.63.0] - 2026-10-17

### Added

- **The third piece of HTTP/3: QPACK and HTTP/3 itself** (RFC 9204, RFC 9114), internal to the
  library like the first two - no public function is added or changed; the event server and
  client that use them follow in the next two releases. QPACK with a dynamic table of capacity
  0, which is what this side announces (no state from one field section to the next, no
  blocked streams; headers are larger than with a table): RFC 9204's 99-entry static table,
  literals with HPACK's Huffman code where shorter, the never-indexed bit kept on decoding and
  set for `authorization` and `proxy-authorization` and for fields the caller marks; the peer's
  encoder and decoder streams taken for what a table of capacity 0 allows, anything else
  refused with its code. An HTTP/3 connection over a QUIC connection it borrows, both roles,
  no I/O of its own: the control stream and SETTINGS, requests and responses with bodies of any
  size passed through without being held, trailers, interim responses, a stream paused by not
  reading it (QUIC's flow control then stops the peer), a response that ends before its request
  asking the client to stop, GOAWAY both ways and a close with H3_NO_ERROR only once what was
  sent is acknowledged. The head rules are HTTP/2's (`proven_h2_request_head` and its kin);
  extended CONNECT (`:protocol`) and server push are refused. Every rule broken is refused with
  the code RFC 9114 or RFC 9204 names. Bounded: a field section of 16 KiB by default (at most 1
  MiB), a HEADERS frame of twice that, control frames of 16 KiB, resets beyond those that
  finish at 100; an idle connection holds a 16 KiB read buffer. Part of the freestanding
  profile.
- QUIC: the bytes a stream would take now (`proven_quic_stream_room`) and whether stream data
  is still unacknowledged (`proven_quic_conn_sending`), both internal.
- `PROVEN_NO_HTTP3` now leaves 93,921 bytes out (1,093,188 bytes of code and data with it,
  999,267 without, at `-O2` on x86-64).
- Tests: `test_unit_qpack` (the static table, RFC 9204 appendix B - B.1 decoded, B.2 to B.5
  refused as a table of capacity 0 must - the encoder's choices, four thousand lists both ways,
  nineteen malformed sections, the limits, the peer's encoder and decoder streams, every
  truncation and bit change); `test_unit_h3_conn` (two HTTP/3 ends over the simulated network
  of `test_unit_quic_conn`: requests and responses of every shape, a hundred at once under
  loss, a paused stream, an early response, GOAWAY both ways, and seventy-six scripts of raw
  QUIC streams producing each code of RFC 9114 section 8.1 and RFC 9204 section 6 from the
  input that should produce it).

### Fixed

- QUIC: a stream whose write was cut short by the connection's send buffer, not its own, was
  never told when room came back - only the stream whose data was acknowledged was. Every
  stream held back is now told (STREAM_WRITABLE). Seen in the code while HTTP/3 was built on
  it; `test_unit_h3_conn` reproduces it (eight POST bodies that together pass the 1 MiB buffer,
  sent only when told, stalled without the fix).

## [0.62.0] - 2026-10-16

### Added

- **The second piece of HTTP/3: the QUIC transport** (RFC 9000, RFC 9002), internal to the
  library like the first - no public function is added or changed; HTTP/3 and the event server
  and client that use it follow in the next three releases. A connection that, like the HTTP/2
  one, has no socket and no clock of its own: datagrams and the time go in, datagrams and a
  deadline come out. Long and short headers, every frame of QUIC version 1, packets coalesced
  and padded as RFC 9000 requires; streams in both directions and of both kinds with flow
  control per stream and per connection; acknowledgements, loss detection, the probe timeout
  and NewReno congestion control with pacing (RFC 9002), its packet and time thresholds raised
  when a loss proves to have been reordering (RFC 9002 section 6.1.1), and Initial and Handshake
  data never held behind the window (a lost Finished behind 1-RTT data would otherwise wait for
  an acknowledgement that cannot come); the handshake over the
  TLS engine's QUIC mode, keys dropped as RFC 9001 says, the peer's key updates followed and
  this side's own made after 2^22 packets under one key (RFC 9001 section 6.6);
  Retry (a server may require one, its tokens bound to the address for ten seconds), version
  negotiation (version 1 only), the amplification limit before an address is validated,
  connection IDs issued and retired, a client's change of address validated (passive migration
  only), the idle timeout, closing and draining, and stateless resets sent and recognised. Each
  rule broken closes the connection with the code RFC 9000 names. Every buffer has a cap: 100
  streams of each kind, 256 KiB per stream and 1 MiB per connection received ahead of the
  reader, the same sent and not yet acknowledged, 64 ACK ranges per space, 64 KiB of CRYPTO
  data per level out of order, four datagrams held for keys not yet there. Part of the
  freestanding profile.
- `PROVEN_NO_HTTP3` now leaves 65,654 bytes out (1,064,921 bytes of code and data with it,
  999,267 without, at `-O2` on x86-64; v0.61.0's tree measured the same way today gives
  1,011,190 and 999,267 - its 11,923 as stated then, the absolute figures 250 bytes apart).
- Tests: `test_unit_quic_frame` (RFC 9001 appendix A's headers read and written byte for byte,
  every frame type both ways, every truncation and each malformed frame refused with its code);
  `test_unit_quic_conn` (two engines over a simulated network with a virtual clock: the
  handshake and data at 0 to 20 percent loss with reordering and duplication, a hundred streams
  at once, Retry, version negotiation, closes, eighteen rule breaches and their codes, the idle
  timeout, a stateless reset, the amplification limit, a change of address, key updates, the
  windows and the memory they bound, and about 21,000 changed or cut datagrams dropped).

## [0.61.0] - 2026-10-16

### Added

- **The first piece of HTTP/3: QUIC's packet protection and TLS 1.3 in QUIC mode** (RFC 9001),
  internal to the library - no public function is added or changed in this release; the QUIC
  transport, HTTP/3 and the event server and client that use them follow in the next four.
  Packet protection: the Initial secrets from a connection ID, each level's key, IV and header
  protection key, AES-GCM and ChaCha20-Poly1305 packets with header protection, the next key
  phase's secret, and the Retry integrity tag - all reproduce RFC 9001's appendix A byte for
  byte. Variable-length integers and packet numbers (RFC 9000 section 16, appendix A.3), and the
  transport parameters of RFC 9000 section 18, encoded and decoded with each range and rule
  checked. The TLS engine's QUIC mode hands handshake bytes in and out one encryption level at
  a time instead of in records, hands each level's traffic secrets to the QUIC layer, carries
  the transport parameters in their extension, and keeps QUIC's rules: TLS 1.3 only, no session
  id, no ChangeCipherSpec, no KeyUpdate, a protocol (ALPN) agreed; a breach ends the handshake
  with the error code RFC 9001 names (0x0100 + the alert, or a transport error). TLS over TCP
  does not change: `tls.h` is as it was, and a server over TCP passes over the transport
  parameters extension as it always has. Part of the freestanding profile.
- **`PROVEN_NO_HTTP3`**: a build option that leaves QUIC, QPACK and HTTP/3 out. In this release
  that is 11,923 bytes (1,010,940 bytes of code and data with it, 999,017 without, at `-O2` on
  x86-64); it grows as the later pieces arrive.
- Tests: `test_unit_quic_crypto` (RFC 9001 appendix A and RFC 9000 appendix A as printed, every
  bit change and truncation of the sample packets - 12,204 - refused, the bits header protection
  covers, every transport parameter and each refusal); `test_unit_tls_quic` (two engines in QUIC
  mode: the same secrets on both sides at every level under each suite, through a retry, a
  resumption and a client certificate; the parameters both ways; each rule broken and its code;
  a server over TCP's records opened with the QUIC-mode client's secret; and 6,920 handshakes
  with one bit of a flight changed, none of which completes); `test_portability_compile_nohttp3`.

## [0.60.0] - 2026-10-16

### Added

- **Brotli decompression (RFC 7932): `brotli.h`.** `proven_brotli_decoder_create`, `_destroy`,
  `_reset`, `proven_brotli_decode` and `proven_brotli_decode_all`, used as `proven_zstd_decode`
  is: a step that takes what input there is and fills what output space there is, and can stop
  between any two bits of a code or in the middle of a copy. A step may allocate: the history
  grows with the stream's output up to the window the stream states (2^WBITS bytes, 16 MiB at
  most), and each meta-block's prefix codes go into a table that grows with how many there are
  - tens of KiB for what encoders write, 1,343,024 bytes at most. The caller sets the window
  limit (`window_max`, 0 is 16 MiB, which takes every stream of RFC 7932); a stream that needs
  more is `PROVEN_ERR_OUT_OF_BOUNDS` before anything is allocated for it, and the "large window"
  variant is refused as malformed. One stream: `done` where it ends, and the bytes after it are
  not consumed (`decode_all` refuses them). The static dictionary (122,784 bytes) and its 121
  transforms were taken from the text of RFC 7932 and checked against the CRC-32s the RFC gives
  and against libbrotli's copy. Decoding is 0.54 to 0.68 of libbrotli's speed on the
  development machine. Part of the freestanding profile. Decompression only: the library does
  not write Brotli. Manual chapter 16, section 8, with an example run by the suite.
- **`PROVEN_NO_BROTLI`**: a build option that leaves the decoder and its dictionary out -
  162,351 bytes, about a sixth of the library (998,985 bytes of code and data with it, 836,634
  without, at `-O2` on x86-64). `proven.h` then does not include `brotli.h`.
- **The HTTP clients decode `br` when asked: `decompress_brotli`** in both client
  configurations, beside `decompress_zstd`. The client then asks for `br` too (`Accept-Encoding:
  br, gzip`, or `zstd, br, gzip` with both switches) and decodes a `br` body - the blocking
  client, the event-driven one and its HTTP/2 connections - with the 16 MiB window limit. It is
  a separate switch for the same reason as `decompress_zstd`: the window is memory a server
  may make the client hold for one response. Without `decompress` it is
  `PROVEN_ERR_INVALID_ARG`; in a build with `PROVEN_NO_BROTLI`, `PROVEN_ERR_UNSUPPORTED`. A
  `br` body followed by other bytes is `PROVEN_ERR_INVALID_FORMAT`. The servers do not send
  `br`.
- `PROVEN_HTTP_CODING_BROTLI`, after `PROVEN_HTTP_CODING_ZSTD`.
- Tests: `test_unit_brotli` (110 streams libbrotli made, 66 hand-built streams it decodes -
  metadata, every window size, all 121 transforms, every context mode, context maps, every
  short distance code, block switches in each category, every shape of prefix code - and 25
  it refuses; every prefix and
  single-bit change of the short streams; the end of a stream; the window limit; the memory
  held; failed allocations); `test_portability_compile_nobrotli`; `test_unit_http_coding` has
  ten `br` bodies made by libbrotli (decoded, or refused, as libbrotli's verdict says) through
  both clients, and a client without `decompress_brotli` that is given `br` as sent.

### Changed

- `proven_http_content_coding` returns `PROVEN_HTTP_CODING_BROTLI` for `Content-Encoding: br`,
  where it returned `PROVEN_HTTP_CODING_OTHER`.
- The decoding clients of `test_unit_http_coding` ask for `zstd, br, gzip`; its handler that
  names its own coding names `compress`, which no client decodes, where it named `br`.

## [0.59.0] - 2026-10-15

### Added

- **Zstandard levels 4 to 9** in `zstd.h`'s encoder, as libzstd's: a hash table of 2^17
  entries and a hash chain of 2^16 or 2^17, the first 4, 8, 12, 12, 24 and 32 positions of it
  looked at - greedy at levels 4 and 5, lazy at 6 (one byte on), lazy2 at 7 to 9 (two bytes
  on). On the three files of RFC-0015's profile, level 6 is no larger than this library's gzip
  6 (22.79 % / 21.66 % / 32.68 % against 22.88 / 22.62 / 32.89) at 2.65 to 3.16 times its speed;
  levels 5 to 9 are within 0.3 points of libzstd's same level at 0.76 to 1.01 of its speed (level
  9 the slowest, level 4 a different method from libzstd's, 1.1 points smaller at about half the
  speed). Level 6 looks at 12 candidates where libzstd's looks at 8, to stay at or below gzip 6 on
  every file. A stream's blocks are byte for byte those of the same input compressed whole.
  Memory: the tables are 768 KiB at level 4 and 1 MiB at 5 to 9, zeroed when an encoder is
  made or reset; `encode_all` sizes them to a short input.
- Tests: `test_unit_zstd_encode` compresses at all nine levels, streamed at 1 to 4, 6 and 8,
  checks that a stream's blocks are the whole buffer's at every level, and pins three more
  streamed frames; `test_unit_http_coding` runs the event-driven server at zstd level 6.

### Changed

- `level` in `proven_zstd_encoder_options_t` and `compress_zstd_level` in both server
  configurations accept 1 to 9 (they accepted 1 to 3); the defaults (3, and 1 for the servers)
  and the meaning of the old values are unchanged.

## [0.58.0] - 2026-10-15

### Added

- **Zstandard compression (RFC 8878) in `zstd.h`.** `proven_zstd_encoder_create` with
  `proven_zstd_encoder_options_t` (`alloc`, `level` 1 to 3 - zero is 3, libzstd's default -,
  `window_log` 10 to 23 - zero is 19 -, `checksum`), `_destroy`, `_reset`, `proven_zstd_encode`
  (a step with a flush: `PROVEN_ZSTD_FLUSH_NONE`, `_BLOCK` - everything given so far decodable,
  the frame goes on - and `_FINISH`), `proven_zstd_encode_bound` and `proven_zstd_encode_all`.
  Three single-pass levels: one hash table at level 1, two at levels 2 and 3, as libzstd's
  "fast" and "double fast"; each block's literals Huffman-coded and its sequences FSE-coded,
  each table chosen per block by its cost (predefined, written for the block, the previous
  block's, or a single symbol); a block that does not shrink is stored. Measured on the three
  files of the RFC's profile, level 1 is 5.5 to 5.9 times as fast as this library's gzip at
  level 1 and smaller (24.9 % / 36.2 % / 26.7 % against 26.3 / 36.8 / 27.2); against libzstd
  1.5.7 every level runs at 0.80 to 0.90 of its speed, within half a point of its size.
  `encode_all` compresses the caller's buffer in place and states the size, with tables and
  buffers sized to the input; a stream holds its hash tables (64 KiB to 768 KiB by level),
  about 500 KiB for a block and an input buffer of one and a half windows. Part of the
  freestanding profile, in its own object file: a program that only decodes links no encoder.
  Manual chapter 16, section 7, with an example run by the suite.
- **The HTTP servers compress in Zstandard when configured to: `compress_zstd`**, with
  `compress_zstd_level` (1 to 3, zero is 1) and `compress_zstd_window_log` (10 to 23, zero is
  17), in both server configurations - the blocking server, the event-driven one and its
  HTTP/2 connections. A response a handler asked to have compressed goes as `zstd` when the
  request's `Accept-Encoding` weighs zstd at least as high as gzip (curl and browsers send the
  two at one weight), and as gzip otherwise, as before. Without `compress_zstd` nothing
  changes.
- `proven_http_accept_weight`: the weight a request's `Accept-Encoding` gives a coding, in
  thousandths, by the rules of `proven_http_accepts_coding` - for choosing among codings.
- Tests: `test_unit_zstd_encode` (eleven inputs at every level and three windows, whole and
  streamed, decoded by this library's decoder; the frame header, the bound, flushes, the end
  and a reset, memory, failed allocations, eight pinned frames that libzstd decoded);
  `test_unit_http_coding` chooses the coding for sixteen `Accept-Encoding` values and runs the
  servers with zstd offered through the clients and raw sockets; `test_unit_http_event_client_h2`
  gets a compressed download in zstd over TLS.

### Changed

- `proven_http_accepts_coding` is now `proven_http_accept_weight(...) > 0`; its answers are
  the same.
- `zstd.c` takes the checksum and the code tables from a new internal header shared with the
  encoder; the decoder's behaviour is unchanged.

## [0.57.0] - 2026-10-15

### Added

- **Zstandard decompression (RFC 8878): `zstd.h`.** `proven_zstd_decoder_create`, `_destroy`,
  `_reset`, `proven_zstd_decode` and `proven_zstd_decode_all`, used as `proven_inflate` is: a
  step that takes what input there is and fills what output space there is. Two differences
  the format makes necessary: a step may allocate - a block is held whole and decoded whole
  next to its history, in buffers that grow with a frame's output - and output can wait in
  the decoder by up to one block. The caller sets the window limit (`window_max`, 0 is 8 MiB,
  which RFC 9659 sets for HTTP); a frame that needs more is `PROVEN_ERR_OUT_OF_BOUNDS` before
  anything is allocated for it, and one that needs a dictionary is `PROVEN_ERR_UNSUPPORTED`.
  A stream is a sequence of frames: `done` at each frame's end, the next call goes on;
  skippable frames are read past. At most a decoder holds its window limit, 384 KiB and about
  16 KiB of tables. Part of the freestanding profile. Decompression only: the library does
  not write Zstandard. Manual chapter 16, section 7, with an example run by the suite.
- **The HTTP clients decode `zstd` when asked: `decompress_zstd`** in both client
  configurations, beside `decompress`. The client then sends `Accept-Encoding: zstd, gzip`
  and decodes a `zstd` body as it decodes gzip - the blocking client, the event-driven one and
  its HTTP/2 connections - with the 8 MiB window limit of RFC 9659. It is a separate switch
  because that window is memory a server may make the client hold for one response (gzip
  needs 35 KiB). `decompress_zstd` without `decompress` is `PROVEN_ERR_INVALID_ARG`. Without
  it nothing changes: `zstd` is not asked for, and a body sent in it anyway arrives as sent.
- `PROVEN_HTTP_CODING_ZSTD`, after `PROVEN_HTTP_CODING_OTHER` so that the values before it keep
  their numbers; `proven_http_accepts_coding` answers for it, so a handler can send its own
  Zstandard where it is accepted.
- Tests: `test_unit_zstd` (91 streams libzstd made, thirteen unusual frames it accepts,
  twenty refused with their reasons, every prefix and single-bit change of the short streams, frames in
  sequence, the window limit, the memory held, failed allocations); `test_unit_http_coding`
  has thirteen `zstd` bodies made by libzstd (decoded, or refused, as libzstd's or curl's
  verdict says) through both clients, and a client without `decompress_zstd` that asks for
  gzip alone and is given `zstd` as sent; `test_unit_http_event_client_h2` decodes a handler's
  own Zstandard over HTTP/2.

### Changed

- `proven_http_content_coding` returns `PROVEN_HTTP_CODING_ZSTD` for `Content-Encoding: zstd`,
  where it returned `PROVEN_HTTP_CODING_OTHER`.

## [0.56.0] - 2026-10-15

### Added

- **WebSocket over HTTP/2 (RFC 8441) on the event-driven server.** With `http2_websocket`
  (beside `http2`) in its configuration, the server says `SETTINGS_ENABLE_CONNECT_PROTOCOL`,
  and a client that knows RFC 8441 opens its WebSocket as a stream of its HTTP/2 connection.
  The handler does not change: the request reaches `on_request` as CONNECT with its path and a
  `:protocol` field first, `proven_ws_check_request` recognises it (its key is empty: there is
  none), and `proven_ws_event_accept` answers 200. Each such WebSocket holds a stream for its
  life; its end is END_STREAM from each side, a reset is 1006, and a shutdown closes it with
  1001. Tested against Node's HTTP/2 client and the `ws` package's frame reader; no browser was
  tried. Not here: this library's WebSocket client over HTTP/2.
- In `h2.h`: `PROVEN_H2_SETTINGS_ENABLE_CONNECT_PROTOCOL`; `enable_connect_protocol` in
  `proven_h2_config_t` (a server takes extended CONNECT, and ends such a stream from its side
  with END_STREAM, not a reset); `protocol` at the end of `proven_h2_request_head_t`. Both
  structs grew by a field. `proven_h2_request_head` accepts `:protocol` with CONNECT when
  scheme, authority and path are present; a peer's ENABLE_CONNECT_PROTOCOL must be 0 or 1 and,
  once 1, may not become 0.

### Changed

- `proven_ws_check_request` gives an empty key for an HTTP/2 request; code that answered
  101 with `proven_ws_accept_key(key)` on the event-driven server never saw one before.
- Chapter 15's WebSocket server example turns on HTTP/2 and WebSocket over it.

## [0.55.0] - 2026-10-14

### Added

- **A server's graceful end.** `proven_http_server_shutdown(server, grace_ms)` (from any
  thread or a handler) and `proven_http_event_server_shutdown(server, grace_ms, on_drained,
  ctx)` (on the loop's thread): nothing new is taken; an HTTP/1.1 connection with no request on
  it is closed at once; one where a request has begun to arrive, or is being answered,
  finishes it with `Connection: close`; HTTP/2 says goodbye and finishes its open streams; a
  WebSocket on the event server is closed with 1001 and its answer waited for. At the deadline
  what is left is ended. The blocking server's `run` then returns `PROVEN_OK`, or
  `PROVEN_ERR_TIMEOUT` when something was cut; the event server calls `on_drained` once with
  the same. A connection whose handler is still running on a worker stays the handler's until
  it returns, and `destroy` waits for it as before. `proven_http_server_shutting_down` tells a
  handler that keeps an upgraded connection to let it go; `proven_http_server_drained` is for a
  program that calls `poll`. A shutdown is final. `stop`, `destroy` and the rest keep their
  meanings.

### Changed

- The two server examples of chapters 11 and 15 end with a shutdown instead of a stop.

### Fixed

- `proven_http_event_server_stop_listening` did not make HTTP/1.1 responses say
  `Connection: close`, though its documentation ("for shutting down gracefully") and its code's
  comment said they would: a kept-alive connection went on being reused, and an idle one stayed
  until `idle_timeout_ms`. They now say it, and the connection ends after the response.
- Chapter 7 gave the number of aliases as 1270 (931 lowercase) where the header had one more.

## [0.54.0] - 2026-10-14

### Added

- Chapter 15 has a program in which one thread waits for a WebSocket connection's messages
  while another decides what to send (`ex_15_ws_duplex.c`, compiled and run by the suite):
  the loop's connection, and `proven_loop_post` to hand it each message.

### Changed

- **An HTTP/2 response is complete when the server resets the stream with `NO_ERROR`
  after every byte its `content-length` declared**, in place of ending it. The event-driven
  client reports `PROVEN_OK` with the whole body where it reported `PROVEN_ERR_RESET`; the
  engine's `PROVEN_H2_EVENT_STREAM_RESET` has `end_stream` set in that case and after a
  response's END_STREAM. One byte short, with no length (or one that describes no body:
  HEAD, 204, 304), or with another code, the response is not complete, as before. Some
  servers (Node's among them) end a response this way; the client used to fail it.
- Chapter 12's caution on threads no longer offers a lock around every call as the way to
  send while another thread receives: `proven_ws_conn_receive` holds such a lock for as long
  as it waits. It points to chapter 15's program instead.

## [0.53.0] - 2026-10-14

### Added

- `scripts/check-vartime.py`, run by `./nob build` in every mode (skipped, and saying so,
  without python3 or a POSIX shell): it fails the build when a function named `*_vartime`
  is called from anywhere but signature verification or the suite's hooks, is not
  `static`, is named in a macro or taken by address, or when it finds no such function to
  check. It reads the call sites in the source, and in the object code compiled without
  inlining when `objdump` is there.

### Changed

- **Signature verification is variable-time.** A verification has no secret - the key,
  the message and the signature are public - and P-256, P-384 and Ed25519 now take its two
  multiples in one pass that branches on them: a width-5 NAF of the second scalar against
  eight odd multiples of the key, the generator's (or base point's) signed comb for the
  first, and for the NIST curves Jacobian formulas that are not complete, branching to the
  cases they get wrong. The check above keeps these functions out of everything that
  handles a secret, which stays constant-time. The suite compares the pass against the
  constant-time code on the cases where its formulas branch, and on scalars and points that
  meet them. This is the last of four steps of the plan for the curves (RFC-0014).
- **Ed25519 takes a multiple of the base point from a table**: sixteen points (1 KiB) read
  by the same signed comb of five teeth as the NIST curves' generators, every lookup a full
  pass under a mask. The table was computed by another implementation, and the suite
  recomputes each entry with the general code. A public key now reduces the expanded secret
  modulo L before the multiplication; the point is the same.
- Reducing a long number modulo another - a hash to a scalar, among others - goes a chunk
  of the modulus's size at a time by Montgomery multiplication, where it went a bit at a
  time: 6.6 us became about 0.5 for a SHA-512 output modulo Ed25519's L.
- Measured on the development machine (x86-64, one core, GCC `-O3`; before, after):
  Ed25519 public key 70 -> 30 us, signing 90 -> 33, verifying 149 -> 79; P-256 verifying
  527 -> 295 and signing 165 -> 159; P-384 verifying 1,202 -> 725. A full TLS 1.3 handshake
  in memory with X25519, the server's certificate being the client's anchor: with a P-256
  certificate 0.34 -> 0.33 ms of the server's time and 0.67 -> 0.47 ms of the client's;
  with Ed25519 0.26 -> 0.21 and 0.32 -> 0.25. With 32-bit limbs the P-256 handshake's
  client side is 1.6 -> 1.1 ms.
- Chapter 14 of the manual gives the new figures, and says which arithmetic is
  constant-time and which is not.

### Fixed

- Four sentences that name a past release named the current one: chapter 16's "before
  v0.42.0" (in both editions), a case of TEST.md and a comment in a test that name v0.43.0.
  Each release's version change since v0.43.0 had rewritten them along with the version.

## [0.52.0] - 2026-10-14

### Changed

- **P-256 and P-384: formulas for a = -3, and a table for the generator.** Points are added
  and doubled with the complete formulas of Renes, Costello and Batina for a curve whose a
  is -3, as both of these are: fourteen multiplications for an addition (twelve, and two by
  b) and thirteen for a doubling (eight, three squarings and two by b), where every
  operation was seventeen; a point given in affine coordinates is added with thirteen
  (eleven, and two by b). A multiple of the generator - a public key,
  the first half of a signature, half of a verification - is taken from a table of sixteen
  fixed points a curve (1 KiB for P-256, 1.5 KiB for P-384) by a signed comb of five teeth:
  a fifth of the doublings, every lookup a full pass under a mask. The table's points were
  computed by another implementation, and the suite recomputes each with the general code.
  This is the third of four steps of the plan for the curves (RFC-0014).
- A power with a long public exponent modulo a number of up to 384 bits - the inversions
  of the curves - takes the exponent in sliding windows of four bits.
- Measured on the development machine (x86-64, one core, GCC `-O3`; before, after): P-256
  public key 438 -> 132 us, signing 475 -> 166, key agreement 438 -> 369, verifying
  882 -> 527; P-384 public key 1,076 -> 315, signing 1,168 -> 386, key agreement
  1,083 -> 890, verifying 2,165 -> 1,202. A full TLS 1.3 handshake in memory with X25519 and
  a P-256 certificate that is the client's anchor: 0.64 -> 0.34 ms of the server's time and
  1.05 -> 0.67 ms of the client's. With 32-bit limbs P-256 signing is 1,101 -> 379 us.
- Chapter 14 of the manual gives the new figures.

## [0.51.0] - 2026-10-14

### Changed

- **Curve25519's field is five limbs of 51 bits on a 64-bit target.** Where the
  multi-precision arithmetic has 64-bit limbs (pointers of 64 bits and a compiler with a
  128-bit integer: GCC and Clang; run here on x86-64), a field element of X25519 and Ed25519
  is five limbs whose products are that integer - 25 machine multiplications for a product
  where there were 100 - and a squaring is its own function of 15. Everywhere else, and with
  `-DPROVEN_CRYPTO_MP_LIMB_BITS=32`, the field is the ten limbs of 26 and 25 bits it was.
  The ladder, the point arithmetic, the constant-time table lookups and every result are
  the same. This is the second of four steps of the plan for the curves (RFC-0014).
- Measured on the development machine (x86-64, one core, GCC `-O3`; before, after): X25519
  211 -> 56 us; an Ed25519 public key 245 -> 72, a signature 276 -> 91, a verification
  511 -> 150. A full TLS 1.3 handshake in memory with X25519, the server's certificate being
  the client's anchor: with an Ed25519 certificate 0.75 -> 0.27 ms of the server's time and
  0.98 -> 0.32 ms of the client's; with P-256 0.95 -> 0.64 and 1.36 -> 1.05; with RSA-2048
  2.14 -> 1.84 and 0.56 -> 0.25.
- Chapter 14 of the manual gives the new figures.

## [0.50.0] - 2026-10-14

### Changed

- **The numbers of P-256, P-384, RSA and Diffie-Hellman are held in 64-bit limbs on a 64-bit
  target.** Where pointers are 64 bits and the compiler has a 128-bit integer for the product
  of two (GCC and Clang; run here on x86-64), the multi-precision arithmetic under the TLS
  unit works on limbs of 64 bits; everywhere else, and in any build with
  `-DPROVEN_CRYPTO_MP_LIMB_BITS=32`, it works on limbs of 32 as before. The algorithms and
  their constant-time shape are the same, and so is every result. This is the first of four
  steps of the plan for the curves (RFC-0014).
- A modulus is prepared faster: the constant a Montgomery multiplication needs is reached
  by a few squarings instead of by doubling all the way, and for a public modulus the
  doubling starts just below it. A public exponent's leading zeros are no longer squared
  through. Together they are most of what verifying an RSA signature cost.
- Measured on the development machine (x86-64, one core, GCC `-O3`; before, after):
  P-256 key agreement 1,037 -> 440 us, signing 1,123 -> 474, verifying 2,090 -> 875; P-384
  key agreement 3,069 -> 1,080 us, signing 3,314 -> 1,170, verifying 6,108 -> 2,166; an RSA
  signature 6.3 -> 1.7 ms at 2048 bits, 19.9 -> 5.1 at 3072 and 45.6 -> 11.7 at 4096; an
  RSA verification 948 -> 66 us at 2048 bits; a Diffie-Hellman exponentiation 3.1 -> 0.73 ms
  for ffdhe2048 and 19.7 -> 4.7 for ffdhe4096. A full TLS 1.3 handshake in memory with
  X25519 and a P-256 certificate that is the client's anchor: 1.59 -> 0.95 ms of the
  server's time and 2.52 -> 1.36 ms of the client's; with an RSA-2048 certificate
  6.8 -> 2.1 ms and 1.45 -> 0.56 ms. With
  32-bit limbs the curve and signing figures are the earlier ones, and an RSA-2048
  verification is 226 us. X25519 and Ed25519 have their own field arithmetic and are not
  changed by this release.
- Chapter 14 of the manual gives the new handshake and RSA figures, and what a build with
  32-bit limbs pays.

## [0.49.0] - 2026-10-14

### Changed

- **The event-driven servers and clients copy their buffers as blocks.** Fourteen copies
  that went a byte at a time - into and out of a connection's input and output buffers in
  the HTTP/1.1 and HTTP/2 servers and clients, a WebSocket message being masked or held, and
  what a TLS transport keeps for its next read - are block copies and, where a buffer is
  compacted, block moves. Nothing about what the buffers hold or when they are freed changes.
- Measured on the development machine, client and server on it, one-megabyte bodies with
  sixteen requests in flight, requests a second before and after: HTTP/1.1 responses 961 to
  6,869 in the clear and 569 to 1,175 over TLS; HTTP/1.1 uploads 937 to 5,144 and 557 to
  1,113; HTTP/2 responses 590 to 911 and 434 to 578; HTTP/2 uploads 418 to 556 and 327 to
  416. The measuring program is not part of the repository.

## [0.48.0] - 2026-10-13

### Changed

- **32-bit x86 uses the processor's AES instructions.** The hardware path - AES-GCM, and CBC
  decryption for the legacy suites - was compiled for x86-64 only, and a 32-bit build ran
  the portable bitsliced code on processors that have AES-NI. It is the same code now, with
  four blocks at a time where x86-64 takes eight (there are eight registers, not sixteen),
  chosen at run time as before. Measured as a 32-bit Linux build on the development machine:
  AES-128-GCM on 16 KiB from 9 to 2,540 MiB/s.
- On such a processor a 32-bit build therefore **offers the AES suites before ChaCha20**, as
  a 64-bit build does: the order follows whether the instructions are there.

## [0.47.0] - 2026-10-13

### Changed

- **AES-GCM on x86-64 takes eight blocks at a time.** The counter mode runs eight blocks
  through the rounds together, and GHASH adds eight carry-less products before one reduction,
  where each did one block and waited for it. The instructions are the same (AES-NI,
  PCLMULQDQ, SSSE3, SSE4.1, found at run time), so no processor that had the hardware path
  loses it; nothing is kept with the key - the powers of the hash key are made for each call
  of at least eight blocks and wiped after it. Shorter inputs, the other processors and the
  portable code are as they were.
- Measured on the development machine, one core, under other users' load: AES-128-GCM on
  16 KiB from 581 to 2,660 MiB/s (AES-256-GCM 494 to 2,218; 1,400 bytes 565 to 1,774; 64 bytes
  unchanged at 340); a megabyte through two TLS 1.3 engines in memory from 275 to 1,066 MiB/s;
  one-megabyte responses from the event-driven server over TLS to sixteen requests in flight
  from 334 to 566 a second on HTTP/1.1 and 284 to 416 on HTTP/2, client and server on the
  same machine. The measuring programs are not part of the repository.

## [0.46.0] - 2026-10-13

### Changed

- **`proven_mem_wipe` is a block fill followed by a barrier** the compiler cannot see through
  (GCC and Clang; any other compiler keeps the loop through a `volatile` pointer that it was).
  The promise is the same - the bytes named are zero and the writes are performed - and a
  private check reads the generated code of both compilers for it at four optimisation levels
  and with link-time optimisation. It was one store a byte: on a TLS connection, whose buffers
  are wiped as they are freed, that was four processor cycles for every byte carried.
- **A TLS connection copies a record's bytes as blocks** where it copied them one at a time:
  into its input buffer, out to the caller of `proven_tls_read`, and into the record being
  sealed. Nothing else about the buffers changes, and what an idle connection holds is the
  same.
- With the two, a megabyte through two TLS 1.3 engines in memory (AES-128-GCM, 16 KiB writes)
  went from 151 to 275 MiB/s on the development machine: what is left is the two passes of the
  cipher. One machine, under other users' load; the measuring program is not part of the
  repository.

## [0.45.0] - 2026-10-13

### Added

- **`expect_continue`** in a request of the blocking client (`http_client.h`), with
  `expect_timeout_ms` in its configuration: the head goes with `Expect: 100-continue` and the
  body is held back until the server says `100`. A server that answers instead - `401`,
  `413`, `417` - is sent none of the body, that answer is the response, and the connection is
  not kept; one that says nothing for `expect_timeout_ms` (1 s unless set) is sent the body
  anyway. A request without a body does not ask. The event-driven client has no such option.
- **`no_proxy`** in the blocking client's configuration: hosts reached without the proxy. A
  name excuses itself and every name under it, with a leading dot or without and in any
  letter case; an address excuses only itself (no ranges); `*` excuses every host. An excused
  name is looked up on this machine.
- **`linger_ms`** in the configuration of both servers (`http_server.h`, `http_event.h`): how
  long a connection being closed after its answer is still read from. It was fixed at one
  second, which it still is when the field is zero.
- **`proven_ws_check_origin`** (`ws.h`): whether a request's `Origin` is one of the origins a
  server serves - `PROVEN_OK`, `PROVEN_ERR_NOT_FOUND` for a request without one, and
  `PROVEN_ERR_PERMISSION` for another origin or two `Origin` fields. No server calls it by
  itself.
- `scripts/check-docs.py` refuses a Markdown link followed directly by `(`: the site's
  converter reads the second parenthesis into the first, and a release once stopped on one.

### Changed

- The blocking client reads the response when writing a request body fails. A server may
  answer the head and stop reading - a `413` in the middle of an upload - and the call now
  returns that answer where it returned the write's error. With no answer there the error is
  the write's, as before, and a write that timed out is reported at once. On Windows a reset
  discards what had arrived unread, so there the answer may still be lost.

## [0.44.0] - 2026-10-13

### Added

- **`proven_ws_event_connect`** (`ws_event.h`): a WebSocket connection made by this side, on
  a loop. It returns at once, and what it gives back is a `proven_ws_stream_t` - the type the
  event-driven server's connections are - so every `proven_ws_stream_` call works on it as on
  one of those and its messages arrive through the same callbacks: a handler written for one
  side serves the other. `ws` and `wss`; subprotocols; fields of the caller's; compression
  offered; a server's pings answered. Nothing may be sent until the server has accepted
  (`on_open` says when), and `on_closed` is called exactly once for every connection that
  was begun - with code 0 and the reason for one that never became a WebSocket. Names are
  not resolved, no redirect is followed, and there is no proxy and no reconnection.

### Changed

- An idle WebSocket connection on the event-driven server is 16 bytes larger (944 bytes,
  measured): it reaches its connection through a table now, so that a client's can be
  reached the same way.

## [0.43.0] - 2026-10-13

### Added

- **`retry_delay_max_ms`** in `proven_http_event_client_config_t`: when it is set, the wait
  before a try doubles with each try of a request, from `retry_delay_ms` up to this bound,
  in either protocol. Zero, the default, keeps the wait the same for every try, as before.
  Below `retry_delay_ms`, or set with no `retry_delay_ms`, it is `PROVEN_ERR_INVALID_ARG`.
  Nothing is added at random.

### Changed

- **An HTTP/2 request waits for the client-wide limit, as an HTTP/1.1 request does.** With
  `max_connections` reached and no connection idle, a request over HTTP/2 to an origin that
  had no connection was refused: `PROVEN_ERR_BUSY` from `proven_http_event_client_start`.
  It is now taken, and waits on no connection until a place can be had - or until a
  connection to its origin exists - for `connect_timeout_ms` at most (`PROVEN_ERR_TIMEOUT`).
  No more of them wait than `max_waiting_requests`; the next start is `PROVEN_ERR_BUSY`, so
  a caller that handled that answer still meets it, later. The same holds for a request
  whose wait before another try is over, and for one a goodbye left out while its connection
  finishes the others: they wait for the place and are not ended. When requests of both
  protocols wait, a place goes to an HTTP/1.1 request first. A client that sets no
  `max_connections` is unchanged.

## [0.42.0] - 2026-10-13

### Changed

- **Decompression is about four times as fast.** `proven_inflate` found each code a bit at a
  time; it now finds whole symbols by table when the input and the output are there in
  plenty, and keeps the bit-at-a-time code for what the end of either cuts short - which is
  also the code that names errors, so what is accepted and what is refused, and where, are
  unchanged. Measured on this library's own sources and manual, 3.2 MiB: 75 to 90 MiB/s
  before, 330 to 380 after. Into 16 KiB of output at a time, as the HTTP and WebSocket
  drivers call it, about three to four times. A WebSocket message of 100 bytes: 3.1
  microseconds before, 0.4 after. Bytes that were stored and not compressed are copied, not
  moved one at a time.
- `proven_inflate` may now write up to seven bytes of `out` beyond the ones it reports as
  produced - inside the space given, never past it. A copy is made eight bytes at a time;
  stopping at the last byte instead cost a quarter of the speed on text. The header and the
  manual say so: give as `out` space that is free.
- A decompressor is made without building anything: the fixed code's tables are generated
  and constant. Making one for a message and keeping one cost the same to within 50
  nanoseconds, which settles the question v0.41.0 left - none is kept. Its size is
  unchanged, about 35 KiB.
- **An RSA key keeps its moduli prepared.** Every signature prepared the three moduli of its
  key again, and the step that follows it a fourth time: about a sixth of the work at 2048
  bits. A signature and that step together: 12.6 ms before, 10.3 after (2048 bits); 37.3 and
  32.0 (3072); 86.5 and 74.0 (4096). The signatures are the same bytes. A TLS configuration
  with an RSA key is about 6 KiB larger for it.

## [0.41.0] - 2026-10-13

### Added

- **`proven_http_stream_flush`** and **`proven_http_exchange_flush`**: hand over what a
  response being compressed holds back, so that everything written so far reaches the client
  in a form it can read at once, and the response goes on. In the event-driven server it
  works for HTTP/1.1 and HTTP/2 alike. A compressed response that the client must see piece
  by piece - an event stream - was not possible before: what a handler wrote waited in the
  compressor until more was written or the response ended. For a response that is not being
  compressed the calls do nothing, successfully.
- **`proven_ws_conn_set_compress`** and **`proven_ws_stream_set_compress`**: whether the
  messages this side sends from now on are compressed, on a connection that agreed to
  `permessage-deflate`. For the message that must not be - a secret beside text the other
  side chose, or bytes that are compressed already: off, send, on. Read when a message
  begins; what arrives is not affected.
- **`proven_h2_conn_next_sensitive`**: mark fields of the next header list given to an
  HTTP/2 connection, one flag a field, so that they are sent in the form no hop may index -
  as `authorization` and `proxy-authorization` always were. The marks are for that one list,
  sent or refused.
- **`proven_hpack_decode_marked`**: `proven_hpack_decode`, and which fields arrived in the
  never-indexed form - what something that passes fields on needs in order to send them on
  the same way.
- **The text of a GOAWAY frame**: `PROVEN_H2_EVENT_GOAWAY` now carries in `data` the debug
  text the peer sent with its goodbye - the first 256 bytes of it, kept in memory that is
  allocated only when such a frame arrives. Bytes from the peer: for a log, not for a
  decision. The event is reported when the text has been read, so it comes no earlier than
  before and, for a text split over several reads, later.

### Changed

- `proven_h2_conn_t` is 24 bytes larger (384 bytes for a connection that has only opened, on
  a 64-bit target): the pointer to the text above, its two counts, and the marks.

### Fixed

- **The event-driven server, HTTP/2: a response begun while the client was not taking output
  could be reset.** A response's head was offered to the connection like any output, and when
  the connection already held its bound - the socket full, the client slow for a moment - the
  head was refused and the stream reset with `INTERNAL_ERROR`, through no fault of the
  handler or of the client. A hundred small answers were enough on Windows, where the system
  holds less: one run of the suite in thirty there, never on Linux, which is how it stayed
  hidden. A head is now always queued. What bounds a client that asks and never reads is
  that the server takes no more input from a connection while twice `max_buffered_output`
  waits for it; the rest stays in the socket, and is read when there is room.

## [0.40.0] - 2026-10-13

### Added

- **`retry_delay_ms`** in `proven_http_event_client_config_t`: how long the client waits
  before each try that `retry_unsent` makes, in either protocol. A fixed time; 0, the default,
  is no wait, as before. While it waits the request has no connection - the one it lost is
  closed - and `connect_timeout_ms` of the try begins when the wait ends. Abort during the
  wait ends the request as any abort; destroying the client ends it as destroying ends any
  request of its protocol (`PROVEN_ERR_AGAIN` over HTTP/2). The one re-send on a kept
  HTTP/1.1 connection that turned out to be dead is not delayed.
- **`max_connections`** in the same structure: a bound on the connections of the whole
  client, HTTP/1.1 and HTTP/2, busy and idle; 0, the default, is no bound, as before. A
  request that would make one more first has an idle connection closed for it (an HTTP/1.1
  one, the one idle longest, before an HTTP/2 one with nothing on it). With none idle the
  protocols differ: an HTTP/1.1 request waits in the queue v0.36.0 gave it, and a connection
  that closes serves a request to its own origin first and then the one that has waited
  longest and whose origin has room; **an HTTP/2 request to an origin with no connection is
  refused, `PROVEN_ERR_BUSY` from `proven_http_event_client_start`** - what waits in HTTP/2
  waits on its connection, and there is none. `max_kept_connections` set above it is
  `PROVEN_ERR_INVALID_ARG`. Measured, a hundred HTTP/1.1 requests in flight to one origin,
  the machine under another user's load: 124,000 a second with the bound unset, 124,800 at
  six (the origin's own limit), 103,700 at two; no request failed.

## [0.39.0] - 2026-10-12

### Added

- **`http2_window_bytes`**, in `proven_http_event_server_config_t` and in
  `proven_http_event_client_config_t`: the HTTP/2 flow-control window this side grants - how
  much of a body the peer may send on one stream, and on a connection as a whole, before the
  application has taken it. 0 is the protocol's default, 65,535, which is what both drivers
  always used; at most 2^31-1. It is what a paused request can make a connection hold, so it
  is a bound on memory; and a large body moves in steps of it, so it is a bound on speed.
  Measured on loopback, sixteen bodies of 1 MiB at once on one connection: responses 568 a
  second at the default and 1,208 with a window of 1 MiB (HTTP/1.1 on six connections: 936);
  requests 416 and 537 (HTTP/1.1: 913). A window of 16 MiB was slower than 1 MiB: 917 and
  496. For the requests the client's `max_buffered_output` was left at its default, which is
  then what bounds them; raising it was not measured.

### Fixed

- **HTTP/2, both event-driven drivers: bodies bounded by `max_buffered_output` were not sent
  in turn.** Where what limits a connection is this side's own output bound and not the
  peer's window - a client that sends several request bodies to a server with large windows;
  a server that sends several responses to a client that announces large windows and reads
  more slowly than the server writes (the test's client reads nothing for 300 ms) - each
  round began with the newest stream, which took all the room there was. An older stream went unserved
  for as long as newer ones had something to send. Measured in the client, sixteen uploads
  of 1 MiB at once to a window of 1 MiB: one request took six seconds of a six-second run;
  after, the slowest takes 63 ms. Streams now take turns of 64 KiB, each round beginning
  behind the stream that had the last turn. v0.37.1 fixed the same kind of thing one layer
  down, where the peer's window is what limits.

## [0.38.0] - 2026-10-12

### Changed

- **A selector reports a lost connection once for a socket of which nothing is asked**
  (`proven_net_selector_*`, and so `loop.h` and everything on it). A socket registered with
  `want` of 0 - a request or a stream that is paused - whose connection was reset or hung up
  was reported on every wait, because the system reports an error whether asked or not: the
  loop did not sleep until the socket was resumed or removed. Known of the portable (poll)
  kind on Windows since v0.26.0; the test written for it showed the same on Linux's `epoll`
  for a reset. It is now reported one time and again when `proven_net_selector_modify`
  changes what is asked. A caller that acted on the first report sees no difference. (The
  `kqueue` kind, which has not been run, registers nothing for such a socket and so reports
  nothing for it until something is asked.)
- **The HPACK encoder no longer remembers `content-length`, `content-range`, `etag`, `age`,
  `if-none-match` or `if-modified-since`.** Their values are seldom the same twice, and each
  new one took a place in the table from a field that repeats. Measured, a response head of
  six fields with a new `content-length` each time, encoded and decoded: 26.1 bytes and
  430,000 a second before, 12.8 bytes and 1,020,000 after. A head whose `content-length` is
  the same every time is two bytes longer than it was.
- **Huffman coding of a header string of 2 to 127 bytes is one pass**, not a pass to measure
  and a pass to code: it is coded in place and given up where it stops being shorter. (A
  longer string is still measured first.) The bits leave four bytes at a time. A request head
  of twelve fields, encoded and decoded with no table: 352,000 to 356,000 a second before,
  423,000 after, the decoder unchanged. The output is the same bytes.
- **The event-driven client's HTTP/2 connection asks the loop for its round, not the
  socket.** A request started from outside the connection's own read asked to be told the
  socket was writable: two changes of the socket's watch and a turn of the loop. It now uses
  a hook inside `loop.c` that runs when the loop has delivered the round it is in, or before
  it next sleeps, with no system call. What that saves was not measured: the load program
  starts its requests inside a read, where nothing is asked for at all, and started from a
  timer the rate is too low for the CPU time to show (the median round trip was 330 to 421
  microseconds against 446 to 489, two runs each). At a hundred requests in flight on one
  connection the release as a whole is where it was: 471,000 to 489,000 a second against
  468,000 to 481,000, four runs each.

### Added

- Tests: WebSocket compression over TLS through both servers; the renewal of an RSA key's
  blinding pair after 65,536 uses (the count is set by an internal call); the two changes
  above. `test_unit_http_event` gives its raw reads ten seconds, not three: they end when the
  server has answered, so nothing takes longer, and a loaded machine under TSan has room.

## [0.37.1] - 2026-10-12

### Fixed

- **HTTP/2: several bodies on one connection, and one of them could wait for all the
  others.** When room came back in the connection's flow-control window, the engine
  (`proven_h2_conn_t`) looked for a stream to tell from the same place every time, and the
  stream it told took the whole window. With more bodies in flight than the window holds -
  sixteen responses or requests of 64 KiB and more, measured - a stream could go unserved for
  as long as others had something to send: in a ten-second run one request took the ten
  seconds. Streams are now told in turn. It was so in both directions, in the event-driven
  server and client and for anyone driving the engine by `PROVEN_H2_EVENT_STREAM_WRITABLE`.
  Measured after, sixteen 1 MiB responses in flight: the slowest of 2,900 took 54 ms. The
  throughput is the same.

### Added

- Tests that were missing: a connection that has used its stream numbers (v0.37.0's fix was
  made by reading; it holds); `body_timeout_ms` and `write_timeout_ms` of the event-driven
  client in both protocols; `INADEQUATE_SECURITY` from the event-driven server for TLS 1.2
  with a CBC suite; the TLS 1.2 limit of 2^31 records; the engine's turns. No defect was found
  by the first four. The HTTP/2 tests were also run as 32-bit Linux programs.

## [0.37.0] - 2026-10-12

### Changed

- **`max_idle_connections` of the event-driven client is now `max_kept_connections`**
  (`proven_http_event_client_config_t`, added in v0.36.0). The meaning is the same - idle
  HTTP/1.1 connections kept in the whole client, 0 for the default of 8, `no_connection_reuse`
  to keep none. The old name was also the name of a field of the blocking client
  (`proven_http_client_config_t`), where 0 means that no connection is kept: one name with
  two zeros. A program that set the field in v0.36.0 no longer compiles until it is renamed;
  the blocking client's field is untouched.

### Fixed

- An HTTP/2 connection of the event-driven client that had used every stream number it has
  (2^30 requests on one connection) went on being chosen for new requests, each of which
  failed with `PROVEN_ERR_AGAIN`, until it had been idle for `idle_timeout_ms`. It is now
  finished with at the first such request, and the next makes a new connection. Found by
  reading; no test reaches that many requests.

### Added

- **`retry_unsent`** in `proven_http_event_client_config_t`: how many times the event-driven
  client itself puts to the server again a request the server did not act on. Zero, the
  default, is none, and nothing changes for a program that does not set it.
  - Over HTTP/2 it covers what ends with `PROVEN_ERR_AGAIN`: a request waiting behind a
    goodbye (GOAWAY) or left out by one, a stream refused (`REFUSED_STREAM`), a request
    waiting on a connection that was lost. It goes on the same connection when one stream
    was refused and the connection goes on, otherwise on another for the origin, made if
    there is none; requests that move together keep their order.
  - Over HTTP/1.1 it covers one case: a connection made and lost before any of the request
    was given to it - in practice a server that goes away during the TLS handshake - which
    ends with `PROVEN_ERR_RESET` without the setting.
  - Never a request whose body is written in pieces, never after `on_response`, never
    `PROVEN_ERR_UNSUPPORTED`, `PROVEN_ERR_RESET` after something was sent, or a time limit.
  - At once, with no delay between tries. The time limits apply to each try. A body held in
    memory is kept until the response begins. A try that fails for another reason ends the
    request with that reason. `on_done` is called once, and nothing is told of a try that
    failed.
- Tests of v0.36.0's behaviour that were missing: a TLS server's goodbye (`close_notify`) on
  a kept connection - read after the next request went, read before it, read while the
  connection was idle, read after part of an answer - and the closing of the connection idle
  longest across three origins. No defect was found by them.

## [0.36.0] - 2026-10-12

A MINOR release with new API - three settings of the event-driven client - and **a change of
behaviour every program that uses that client over HTTP/1.1 will see**: its connections are
kept and used again, and an origin has a limit on them.

### Changed

- **The event-driven client keeps HTTP/1.1 connections, and opens at most six to one origin.**
  Until now a request made a connection, sent `Connection: close`, and closed it. Now a
  connection whose exchange ended cleanly is kept for the next request to the same origin
  (scheme, host, port, and the address connected to), up to `max_idle_connections` (8) in a
  client and `idle_timeout_ms` (60 s) each; an origin has at most
  `max_connections_per_origin` (6) at a time; and a request beyond that **waits**, in the
  order of starting, for a connection of its origin to come free.
  - **What to check in your program.** If it keeps more than six requests open to one server
    at once - long polls, responses that do not end - the seventh is not sent until one
    ends, and after `connect_timeout_ms` it ends with `PROVEN_ERR_TIMEOUT`. Raise
    `max_connections_per_origin`. A burst of a hundred requests to one server now makes six
    connections, not a hundred.
  - `proven_http_event_client_requests` counts waiting requests too. At most
    `max_waiting_requests` (1,000) wait in a client; the next `start` is `PROVEN_ERR_BUSY`.
    `connect_timeout_ms` covers the wait, from the start of the request. `idle_timeout_ms`,
    which was HTTP/2's, is both protocols'.
  - **A request may be sent twice.** A kept connection may have been closed by the server
    when it is used again. A request lost on such a connection before anything came back
    is taken not to have been seen by the server, and is sent once more on a new
    connection, silently: one `on_done`. A request whose body is written in pieces cannot
    be sent again and ends with `PROVEN_ERR_AGAIN` - new for HTTP/1.1, and only there. After
    any byte of an answer, or on a connection made for the request, a loss is
    `PROVEN_ERR_RESET` as before. The blocking client has always done the same.
  - `no_connection_reuse` gives back `Connection: close` and a connection closed after every
    response. It does not give back the absence of a limit.
- The client's HTTP/1.1 connections now have `TCP_NODELAY` set, as its HTTP/2 connections and
  both servers' always had.
- Measured as before (loopback, two processes, one loop each, a handler that answers two
  bytes): a hundred requests in flight, 22,500 a second before and 129,000 after, on six
  connections; one at a time, 15,700 before and 44,000 after, on one. With the limit raised
  to twenty the figure is 132,000 and to a hundred 113,000: past six connections it is the
  client's one thread that is the limit, not the number.

### Added

- `proven_http_event_client_config_t`: `max_connections_per_origin`, `max_idle_connections`,
  `no_connection_reuse`. (`max_idle_connections` is also the name of a field of the blocking
  client's configuration, where 0 keeps none. Here 0 is the default, 8, as every zero field
  of this configuration is its default.)
- Registered tests, plain and over TLS: eleven requests of every shape one after another on
  one connection; twenty-one in a chain, each started from the `on_done` before it, on one;
  twenty at once on six, answered in the order of starting; the queue's bound, a waiting
  request aborted, timed out, and ended with its client; idle connections bounded in number
  and in time; reuse off; two origins. And with the test as the server: the three responses
  after which a connection is not kept; a kept connection found dead - the request sent
  again whole, once and not twice, not after part of an answer, not when its body was written
  in pieces (`PROVEN_ERR_AGAIN`), not when its caller gave it up; a connection closed while
  idle; and a real server that closes idle connections after 60 ms, with requests that cross
  its close, plain and over TLS.
- Not tested: over TLS, a server's goodbye (`close_notify`) read on a kept connection before
  the loss is seen - the code takes only decrypted data for an answer, so the request is sent
  again as on a plain connection, but no test makes that order happen on one machine; an
  idle connection of one origin closed to make room for another's. Not there: pipelining;
  any order among waiting requests but the order of starting; a limit on connections for a
  client as a whole.

## [0.35.0] - 2026-10-12

A MINOR release that changes one answer of the event-driven client, and ends a wait that had
no end.

### Changed

- **`http2_cleartext` against a server that does not speak HTTP/2: `on_done` says
  `PROVEN_ERR_UNSUPPORTED`, not `PROVEN_ERR_AGAIN`.** In the clear a connection is HTTP/2
  because the caller said so, and the server's SETTINGS are the first sign that it is. A
  connection that was made and ended before them - on bytes that were not HTTP/2, or closed
  without a word - ended every request with `PROVEN_ERR_AGAIN` since v0.32.0, because none had
  been sent; but `PROVEN_ERR_AGAIN` means "start it again", and starting it again ended the
  same way, for ever, for a caller that did not count. Now those requests end with
  `PROVEN_ERR_UNSUPPORTED`, and `PROVEN_ERR_AGAIN` is left meaning one thing: an HTTP/2
  server did not act on this request. **A caller that tested for `PROVEN_ERR_AGAIN` in this
  case must test for the new value.** Nothing else moves: over TLS, where the handshake
  settles the protocol, a connection lost before SETTINGS is `PROVEN_ERR_AGAIN` as before; a
  connection that cannot be made is `PROVEN_ERR_REFUSED`, `PROVEN_ERR_UNREACHABLE` or
  `PROVEN_ERR_TIMEOUT` as before; and once SETTINGS have arrived every ending is what it was.
  A client destroyed while its connection waits for SETTINGS ends its requests with
  `PROVEN_ERR_AGAIN` as before: that says nothing about the server. A server that was
  restarting at that moment is not told apart: it gets `PROVEN_ERR_UNSUPPORTED` too.

### Fixed

- **A server that took an HTTP/2 connection and then said nothing held the client's requests
  for ever.** Nothing is sent ahead of the server's SETTINGS, and no clock ran while the
  client waited for them: once the connection was made (and the TLS handshake done)
  `connect_timeout_ms` had stopped, and a request not yet sent has no `response_timeout_ms`.
  So against a server that accepted the connection, read the preface and sent nothing, in
  the clear or over TLS, `on_done` never came. Since v0.32.0. Becoming an HTTP/2 connection
  is now part of connecting: `connect_timeout_ms` runs until the server's SETTINGS arrive,
  and when it passes the requests end with `PROVEN_ERR_TIMEOUT`.

### Added

- Registered tests for each branch of the rule: an HTTP/1.1 server and a listener that
  closes without a word (`PROVEN_ERR_UNSUPPORTED`), a port nobody listens on
  (`PROVEN_ERR_REFUSED`), an HTTP/2 server in the clear destroyed with requests waiting
  (`PROVEN_ERR_AGAIN`), a TLS peer that agrees to `h2` and closes before its SETTINGS
  (`PROVEN_ERR_AGAIN`), a client destroyed while it waits (`PROVEN_ERR_AGAIN`), and a server
  that reads and says nothing (`PROVEN_ERR_TIMEOUT` after `connect_timeout_ms`).

## [0.34.0] - 2026-10-12

A MINOR release with no new API: **a second pass over HTTP/2's speed, this time on the
client's side**, and a registered test for a fix of v0.33.0 that had none.

### Changed

- **The HTTP/2 connection finds a stream by its number, not by walking its table.** Beside the
  table of open streams there is now a map from a stream's number to its place - two slots of
  four bytes for each place, in the table's own allocation, so it is there only while streams
  are open and an idle connection holds what it did (2,264 bytes in the event-driven server).
  A stream whose slot is taken when it arrives - one open far longer than its neighbours makes
  that happen - is found by walking, as before. With a hundred requests in flight on one
  connection this was the largest single cost in the library's client.
- **The event-driven client reads a request's URL once, and a small request is one allocation.**
  A request over HTTP/2 had its URL parsed when it was started and again when it was put on a
  stream, and its copy of the URL, method, fields and body was an allocation beside the
  request's own. The path, query and authority are now taken from the first reading, and a
  copy of up to 1,024 bytes lies in the request's allocation (a larger one - a body, mostly -
  is still its own, and still given back as soon as it has been sent).
- Measured as in v0.33.0 (loopback, two processes, one loop, a handler that answers two bytes):
  the library's client with a hundred requests in flight on one connection, 403,000 requests a
  second before and 471,000 to 486,000 after, in three runs. The same client with ten in
  flight or one at a time, and the server's rows with one or a hundred in flight, are where
  they were, within what one run differs from the next. **The server's row with ten in
  flight on each of ten connections is 1 to 2% slower** - 768,000 to 781,000 a second against
  783,000 to 793,000 for v0.33.0, three runs of each in turn - and so is the engine alone in
  memory (381,000 to 386,000 against 390,000): where the stream asked for was nearly always
  the one asked for last, trying that one first was a little cheaper than the map is.
- Tried and left out: keeping the server's per-request stream object for the next request made
  no difference that could be measured (under 2%). The server's three allocations for a
  request that arrives alone on an idle connection - the stream table, the output buffer, the
  stream - are what keeps an idle connection at 2,264 bytes, and they are a few percent of a
  request that is mostly two system calls.

### Added

- Registered tests: thousands of streams opened and ended in no order with a few open far
  longer than the rest, every open stream asked for after every change (the map, through
  growth, through streams that move, and through slots already taken); what a server is told
  by the client - path and query as written, the authority in lower case, in brackets for an
  IPv6 address, with its port - for a request that waits for its connection and for one that
  does not, with the caller's URL overwritten as soon as the call returns; and **a hundred
  whole-body responses of 300,000 bytes each to a client that is not reading yet**, which
  fails when a whole body is again given all of the engine's room - the second fix of
  v0.33.0, which until now only a private check caught.

## [0.33.0] - 2026-10-12

A MINOR release with no new API: **HTTP/2 measured over a socket and made faster where the
measurement pointed** - several times faster when requests are in flight together - and one
defect of the event-driven server's HTTP/2 found on the way and fixed.

### Changed

- **HTTP/2 in the event-driven server and client: what one read sets off is written once.** The
  server answered each request with a write of its own, also when a hundred requests had arrived
  in one read; it now works through the read and writes what that made in one piece. (While
  little is held, that is: past a quarter of `max_buffered_output` it leaves at once, as
  before.) The client does the same with the requests its answers set off. Measured over
  loopback with a load program that is not part of the suite, ten connections with a hundred
  requests in flight on each went from 198,000 to 1,368,000 requests a second; one request at a
  time on a connection is as it was, about 155,000. What a handler or a caller is given has not
  changed. One thing it may notice: a body written in pieces from inside a callback, while other
  requests of the same read are still being worked through, may have less of it taken at once -
  and is asked for the rest (`on_writable`) when the read is done, as the contract always
  allowed. The table is in manual chapter 17, section 8, beside HTTP/1.1 rows made the same day.
- **`hpack.h`: the encoder finds a static-table name by its length.** A field's name was
  compared with each of the sixty-one entries; it is compared with the two to six as long as
  it is. Encoding a response head of three fields went from about 200 to about 100
  nanoseconds, and the engine's in-memory figure from 268,000 to 390,000 requests a second.
  The bytes produced are the same.
- **`h2.h`: header fields are checked with one table look-up a byte**, and the names that
  have no place in HTTP/2 (`connection` and its kin) are told apart by length first. What is
  accepted and refused is the same.
- **The HTTP/2 connection tries the stream it found last before it walks its table**, which
  is most of the look-ups there are (a stream's HEADERS and then its DATA, a response's head
  and then its body).
- **The event-driven client no longer walks its requests at every round**: the timer goes by
  a time no later than the earliest request's (and is set right when it fires), and requests
  that are waiting are counted only when there could be too many. With a hundred requests in
  flight on one connection the client went from 216,000 to 403,000 requests a second against
  the library's server, all of the above together.

### Fixed

- **Event-driven server, HTTP/2: a response given whole no longer takes the room that other
  responses' heads need.** `proven_http_stream_respond` handed its body to the connection up
  to the connection's own bound, which is twice `max_buffered_output` so that heads have room
  beside bodies; a large body could fill all of it, and a response that began on another
  stream before any of that had left was then reset (`INTERNAL_ERROR`) for want of room. In
  v0.30.0 to v0.32.0 that needed a client slow to read while several large whole-body
  responses were in progress, and no test had made it happen; it was found when the change
  above, as first written, made it happen for any burst - Node's client, in the private
  checks, had 945 of 7,392 checks fail, and the registered tests none. A body is now offered
  as far as `max_buffered_output` and the rest follows, as a body written in pieces always
  did. A registered test now sends a hundred requests in one write to a server whose bound is
  smaller than the hundred heads.

### Added

- Tests, no new API: every entry of the HPACK static table asked of the encoder, as itself
  and with another value; a smaller header table taking effect when the peer has
  acknowledged it and not before (and the old table refused after); six hundred requests
  started at once on one connection; and `http2_cleartext` against a server that speaks only
  HTTP/1.1, where each request ends once with `PROVEN_ERR_AGAIN` and no response (nothing
  is sent ahead of a server's settings, so none of them was sent). The manual now says so,
  and that starting such a request again ends the same way.

## [0.32.0] - 2026-10-11

A MINOR release: **the event-driven HTTP client speaks HTTP/2**, on one connection kept for
each origin. With it, phase 8 of the networking plan is complete: HTTP/2 from the codec to
both event-driven ends. It is off unless asked for; the blocking server and the blocking
client speak HTTP/1.1 as before.

### Added

- **`http_event_client.h`: `http2` and `http2_cleartext` in the client's configuration.**
  With `http2`, an `https` origin whose handshake chooses `h2` (ALPN) is spoken to in HTTP/2
  on one connection the client keeps and shares between its requests; an origin that chooses
  HTTP/1.1 is remembered and served as before. With `http2_cleartext`, every `http` request
  of the client is HTTP/2 by prior knowledge. The callbacks and the request calls are
  unchanged, and so is what `start` promises.
- A request may now wait - for its connection, for the server's settings, for a free stream
  under the server's limit - holding a copy of what it was started with; `max_waiting_requests`
  (default 1,000) bounds that, and `idle_timeout_ms` (default 60 s) says how long a
  connection with no request is kept.
- `on_done` may say `PROVEN_ERR_AGAIN`: the server did not act on the request, which may be
  started again. The client does not retry by itself.
- `proven_http_event_request_protocol`, which answers 1 or 2; `h2.h`:
  `proven_h2_conn_has_peer_settings`.
- Manual chapter 17 gains "HTTP/2 in the event-driven client", with a compiled example; the
  registered test `test_unit_http_event_client_h2`.

### Changed

- At creation the client compares `http2` with what its TLS configuration offers by ALPN and
  refuses a pair that disagrees, as the server does since v0.30.0.
- An HTTP/1.1 request of the event-driven client is 16 bytes larger (360 where it was 344).

### Not included

- HTTP/2 in the blocking client and the blocking server. A retry of requests the server did
  not act on. Redirects, name resolution, and connection reuse for HTTP/1.1, as before.

## [0.31.0] - 2026-10-11

A MINOR release: HTTP/2 made smaller and faster, and held to a conformance suite. Nothing
existing changes in meaning; three things are added to the event-driven server's
configuration.

### Added

- `http_event.h`: **`http2_header_table_bytes`** (default 4,096) and
  **`http2_no_header_table`** in the server's configuration - the ceiling on what an idle
  HTTP/2 connection keeps for header compression, or none at all.
- **A handler can tell that an HTTP/2 request has a body the way it always could**: a request
  whose body comes with no `content-length` - which HTTP/2 allows, the frames saying where it
  ends - is given `Transfer-Encoding: chunked` in the fields the handler sees.

### Changed

- **An idle HTTP/2 connection holds what it was sent, not what it might be sent.** The header
  compression tables (`hpack.h`) grow as entries are added instead of being allocated whole
  at the first entry: an idle connection of the event-driven server after one small request
  is 2,264 bytes, where v0.30.0's was 12,840. Full tables cost what they did.
- **Huffman decoding is about three times as fast** (204 MB/s where it was 70, for a request
  head of twelve fields on one core): the next eight bits are looked up in a table generated,
  like the code itself, from the text of RFC 7541. Every decision is unchanged - the same
  5,000,000 damaged blocks are accepted, refused and bounded in the same numbers.
- **`body_timeout_ms` on HTTP/2 is each request's own.** A request whose body has stopped
  arriving is reset when *it* has been silent that long, though other requests on the
  connection are busy; in v0.30.0 the connection's silence was what was measured.
- A stream that is said to depend on itself - in a HEADERS frame's priority fields or a
  PRIORITY frame - is an error of that stream (`PROTOCOL_ERROR`), as RFC 7540 had it. The
  priority fields are otherwise ignored, as before.

### Tested

- **h2spec 2.6.0** against the event-driven server: 146 of 146 cases over TLS, 145 of 146 in
  the clear (the one: bytes that are not the HTTP/2 preface are, in the clear, HTTP/1.1 here).
  Its first run is where the two additions above came from.

## [0.30.0] - 2026-10-11

A MINOR release: **the event-driven HTTP server speaks HTTP/2**, beside HTTP/1.1 on the same
port and through the same handlers. It is off unless asked for. The blocking server and both
clients speak HTTP/1.1 as before.

### Added

- **`http_event.h`: `http2` in `proven_http_event_server_config_t`.** With it on, a
  connection is HTTP/2 when the TLS handshake chose `h2` (ALPN) or, in the clear, when the
  client begins with the HTTP/2 preface; every other connection is HTTP/1.1. The four
  callbacks and the `proven_http_stream_*` calls are the same for both: a request arrives as
  the same `proven_http_request_t` (with a `Host` field made from `:authority`), a response
  is written the same way, `proven_http_stream_pause` still means "no `on_body` until
  resumed", and `on_done` is still called once for every `on_request`. A handler written for
  HTTP/1.1 serves HTTP/2 unchanged.
- `max_concurrent_streams` (default 100) in the same configuration;
  `proven_http_stream_protocol`, which answers 1 or 2.
- The server's limits and timeouts for HTTP/2: `max_buffered_output` for a connection's
  streams together; `max_body_bytes` (413) and `max_headers` (431) per request;
  `body_timeout_ms` resets the streams that were waiting and keeps the connection;
  `idle_timeout_ms` and `proven_http_event_server_stop_listening` say goodbye with GOAWAY
  and let open streams finish. A request whose `host` and `:authority` disagree is refused.
- **`h2.h`: `header_buffer` in `proven_h2_config_t`**, and `proven_h2_header_buffer_size`:
  memory of the caller's for reading header lists, which the connections of one thread may
  share. The server gives all its HTTP/2 connections one, so the 80 KiB a busy connection
  held in v0.29.0 for this is no longer per connection.
- Manual chapter 17 gains "HTTP/2 in the event-driven server", with a compiled example of
  one port serving both protocols; the registered test `test_unit_http_event_h2`.

### Changed

- At creation the server compares its `http2` setting with what its TLS configuration
  offers by ALPN, and refuses a pair that disagrees - `h2` offered without `http2`, or
  `http2` without `h2` offered - with `PROVEN_ERR_INVALID_ARG`. A server that offered `h2`
  in its TLS configuration before this release answered such clients in HTTP/1.1, which
  they could not read; it is now told so when it is made.

### Fixed

- The manual and the changelog of v0.29.0 said an HTTP/2 connection that is idle after
  traffic holds "under 8 KiB with the default header tables". That was measured with one of
  its two tables in use. With both it is 12,320 bytes (under 14 KiB): each table is about
  6 KiB, and the protocol gives every connection two. The test now fills both.

### Not included

- HTTP/2 in the blocking server and in the clients. Server push, priorities, `Upgrade: h2c`,
  extended CONNECT (WebSocket over HTTP/2 - a WebSocket still needs an HTTP/1.1 connection,
  which the same port accepts), trailers in the event-driven server.

## [0.29.0] - 2026-10-11

A MINOR release: an HTTP/2 connection, as an object with no socket. **The servers and clients
of this library still speak HTTP/1.1**: this is the engine they will be built on, usable
today by a program that carries the bytes itself. Nothing existing changes.

### Added

- **`h2.h`: `proven_h2_conn_t`, one HTTP/2 connection for either end (RFC 9113).** It is
  given the bytes the peer sent (`proven_h2_conn_feed`) and reports one event at a time - a
  request or a response head already checked as section 8 of the RFC requires, a piece of a
  body as a view into the caller's buffer, trailers, a reset, a goodbye, the end - and it
  queues what is to be sent (`proven_h2_conn_pending_output`,
  `proven_h2_conn_output_sent`). It does no I/O and reads no clock.
- Sending: `proven_h2_conn_submit_request`, `proven_h2_conn_submit_response` (interim
  responses included), `proven_h2_conn_send_data` - which takes as much as the stream's
  window, the connection's window and the output bound allow, and says how much -
  `proven_h2_conn_send_trailers`, `proven_h2_conn_reset`, `proven_h2_conn_ping`,
  `proven_h2_conn_shutdown`. Receiving: `proven_h2_conn_consumed` returns room to the peer
  when the application has dealt with a body's bytes, not when they arrive, so a handler
  that falls behind stops its peer.
- **Every amount a peer can make a connection hold or do has a setting with a default**
  (`proven_h2_config_t`): streams open at once (100), the stream and connection windows
  (65,535), the frame size (16,384), the header list (16 KiB), the header tables (4,096),
  output queued for a peer that does not read (64 KiB, with the answers the protocol owes
  counted apart), and streams reset beyond those that finished properly (100) - the bound on
  the "rapid reset" pattern, kept by counting, with no clock.
- A connection that has only opened holds one block of at most 400 bytes; idle after
  traffic, under 8 KiB with the default header tables and under 1,280 bytes with none.
- Manual chapter 17 gains "A connection", with a compiled example of both ends in memory;
  the registered test `test_unit_h2_conn` (98 scripted conversations held to the verdict the
  RFC names, each bound driven to its edge, 12,214 replays of a damaged conversation).
  Available in the freestanding build.

### Not included

- A socket: HTTP/2 in the HTTP servers and clients, and with it ALPN and timeouts. Server
  push, priorities, `Upgrade: h2c`, extended CONNECT (WebSocket over HTTP/2).

## [0.28.0] - 2026-10-11

A MINOR release: the codec of HTTP/2 - header compression and frames - as two new headers.
**It is the codec, not yet the protocol**: nothing holds a connection together, and the HTTP
servers and clients of this library speak HTTP/1.1 as before. Nothing existing changes.

### Added

- **`hpack.h`: HPACK (RFC 7541).** An encoder and a decoder, each with its dynamic table -
  one allocation of the table's size (4,096 bytes by default, 0 for none), made on first
  use. `proven_hpack_decode` takes a whole header block and gives the fields as
  `proven_http_header_t`, bounded three ways by the caller: the decoded list (names, values
  and 32 bytes a field, as the RFC counts), the number of fields, and the scratch. Over a
  bound the block is still read to its end and the decoder stays usable; a block that is
  not HPACK ends it. `proven_hpack_encode` uses the tables, Huffman-codes what gets shorter,
  and keeps secrets out of its table: `authorization` and `proxy-authorization` are sent
  never-indexed, `cookie` and `set-cookie` are not remembered, and any field can be marked.
  Table sizes follow the peer's settings in both directions, with the size updates the
  protocol requires. The string code is available alone (`proven_hpack_huffman_*`).
- **`h2.h`: HTTP/2 frames and header lists (RFC 9113).** Frame headers read and written;
  `proven_h2_frame_check`, which applies each frame type's rule for size and stream and says
  which error code to send and whether the stream or the connection ends;
  `proven_h2_frame_content` for padding; settings read with their ranges held; writers and
  readers for SETTINGS, PING, WINDOW_UPDATE, RST_STREAM and GOAWAY; and
  `proven_h2_request_head`, `proven_h2_response_head` and `proven_h2_trailers_check`, which
  refuse a malformed header list - capitals, control bytes or line breaks, misplaced or
  missing pseudo-header fields, connection-specific fields - before it can be passed on.
- The static table and the Huffman code are generated from the published text of RFC 7541
  and checked to be whole (61 entries; 257 codes that are prefix-free and fill the code
  space) both when generated and by the registered test.
- Manual chapter 17, "HTTP/2 - frames and header compression", with two compiled examples;
  the registered tests `test_unit_hpack` (every example of RFC 7541 Appendix C) and
  `test_unit_h2`. Both headers are in the freestanding build.

### Not included

- The HTTP/2 connection itself - streams, flow control, settings exchange - and so HTTP/2 in
  the servers and clients. Server push, priorities, `Upgrade: h2c`, WebSocket over HTTP/2.

## [0.27.0] - 2026-10-11

A MINOR release: compressed WebSocket messages - `permessage-deflate` (RFC 7692) - in the
codec and both drivers. **Nothing changes for a program that sets nothing**, and a connection
that is idle holds no compression state even when the extension is on. In bytes: a connection
of the event-driven server is the size it was (488 on x86-64) and 24 larger when the
extension was agreed; a `proven_ws_conn_t`, which holds 21 KiB of buffers, is 40 larger
whether it compresses or not.

### Added

- **`compress` in `proven_ws_conn_config_t` and `proven_ws_event_config_t`**, with
  `compress_level` and `compress_window_bits`. A client offers the extension, a server
  accepts it when offered; `proven_ws_conn_compressed` and `proven_ws_stream_compressed` say
  whether the other side agreed. Messages of 64 bytes or more are then compressed as they
  are sent, and compressed messages are inflated as they arrive - whole from
  `proven_ws_conn_receive`, in pieces of at most 16 KiB from the event-driven server.
  `max_message_bytes` bounds the inflated size (1009 past it); text is checked after
  inflating and bytes that do not inflate end the connection with 1007.
- **Every message is compressed on its own** ("no context takeover", negotiated in both
  directions, always). A compressor exists for one send and a decompressor for one message,
  so an idle connection is the size it was, and the length of one message says nothing about
  another. The form that keeps a window between messages is not offered and not accepted.
- `ws.h`: `rsv1` in `proven_ws_frame_t` (parsed and written on the first frame of a message),
  `compressed` in `proven_ws_event_t`, `proven_ws_decoder_allow_compressed`,
  `PROVEN_WS_DEFLATE_OFFER`, `proven_ws_deflate_accept` (a server's choice among a request's
  offers), `proven_ws_check_response_deflate` (a client's check of the answer). Pure; in a
  freestanding build.
- Manual chapter 12, section 9, "Compressed messages", with two compiled examples; the
  registered tests `test_unit_ws_deflate` (which reads the published examples of RFC 7692)
  and `test_unit_ws_compress`.

### Changed

- `proven_ws_frame_parse` reports the first reserved bit in `rsv1` instead of refusing it,
  where a message begins. It is still refused on continuations and control frames, as are the
  other two bits; and a decoder that was not told about the extension still refuses it
  everywhere. `proven_ws_check_response` is unchanged: a client that offered nothing refuses
  every extension.

### Not included

- Compression that carries its window from one message to the next; a way to send one
  message uncompressed on a connection that compresses; other extensions.

## [0.26.0] - 2026-10-11

A MINOR release: `Content-Encoding` in the four HTTP drivers, on the codec of 0.24.0.
**Nothing changes for a program that sets nothing**: no `Accept-Encoding` is sent, no body is
decoded and no response is compressed. An idle connection of the event-driven server is the
size it was (448 bytes on x86-64); a connection of the blocking server, which holds over
36 KiB of buffers, and a request of the event-driven client are each one pointer larger.

### Added

- **Compressed responses, when a handler asks.** `proven_http_exchange_compress` (the
  server of `http_server.h`) and `proven_http_stream_compress` (the event-driven server),
  called before a response begins. The response then carries `Vary: Accept-Encoding` and,
  when the request's `Accept-Encoding` allows gzip, is sent as `Content-Encoding: gzip` -
  a body sent in one piece with its compressed `Content-Length`, a body written in pieces
  chunked. It is sent as it is for status 204, 206 and 304, when the handler's headers name
  a `Content-Encoding` or `Content-Range` of their own, when a body sent in one piece is
  under 256 bytes or does not get smaller, and when memory for the compressor cannot be had.
  There is no setting that compresses every response: a response that mixes a secret with
  text the client chose must not be compressed (BREACH), and only its handler knows.
- `compress_level` and `compress_window_bits` in both server configurations (zero: level 6,
  a 32 KiB window). The window sets what a streamed response holds while it is written:
  about 11 KiB at 9 bits, 325 KiB at 15.
- **Compressed bodies decoded, when a client asks.** `decompress` in
  `proven_http_client_config_t` and `proven_http_event_client_config_t`: the client sends
  `Accept-Encoding: gzip` (unless the request has its own, or a `Range`) and decodes a body
  that arrives as `gzip` or `deflate` on its way to the caller. The blocking client decodes
  into the caller's buffer a read at a time, and `proven_http_client_read_all`'s limit counts
  decoded bytes; the event-driven client delivers decoded pieces of at most 16 KiB and
  `max_body_bytes` counts decoded bytes too. The headers are left as the server sent them.
  A stream that is cut short, fails its checksum or is followed by other bytes is
  `PROVEN_ERR_INVALID_FORMAT`; several gzip members are read as one body; `deflate` is read
  as zlib or as raw DEFLATE, whichever its first two bytes say. A 206 and any other coding
  are delivered as sent.
- `http.h`: `proven_http_coding_t`, `proven_http_content_coding` (what `Content-Encoding`
  names) and `proven_http_accepts_coding` (whether an `Accept-Encoding` allows a coding,
  with weights and `*`). Pure; available in a freestanding build.
- Manual chapter 16, section 6, "Over HTTP", with two compiled examples; the registered test
  `test_unit_http_coding`, whose bodies were made by zlib.

### Changed

- With compression asked for, `proven_http_exchange_begin` and `proven_http_stream_begin`
  send the body chunked whatever length was given; the length is still what must be written.
  What is written may wait inside the compressor until more is written or the response ends.

### Fixed

- **The event-driven client over TLS could end a paused request with `PROVEN_ERR_RESET`**
  when the server had already sent everything and closed. On systems that report a hang-up
  whether or not reading was asked for (Windows), the client read the socket again, found
  its end, and took that for a connection cut under TLS - though the TLS close had already
  been received. Present since the client was added in 0.21.0; found by this release's test,
  where a compressed body is small enough for the server to finish while the client is still
  paused.
- Manual chapter 12 still said the library had no DEFLATE, which stopped being true in 0.24.0.

### Not included

- Compressed request bodies; `br` and `zstd`; a call that pushes out what a streamed
  response has written so far; `permessage-deflate` for WebSocket.

## [0.25.0] - 2026-10-11

A MINOR release that goes back over the legacy TLS set of 0.23.0 and removes most of what
that release listed as its costs and gaps. Nothing changes for a configuration that sets no
`legacy` bit, except that an idle connection is 24 bytes smaller than in 0.24.0.

### Added

- Two more CBC suites behind `PROVEN_TLS_LEGACY_CBC`: `ECDHE-ECDSA-AES256-SHA384` and
  `ECDHE-RSA-AES256-SHA384`, with the constant-time record check done for HMAC-SHA384's
  block size too.
- **Sessions in TLS 1.0 and 1.1.** A ticket is issued and resumed in those versions as in
  1.2, always in the version the session was made in. (0.23.0 kept no session from them.)

### Changed

- **CBC records are decrypted with the processor's AES instructions on x86-64**: receiving
  goes from about 6 MiB/s to about 100 MiB/s on the development machine. Elsewhere the
  portable constant-time cipher is used, as before.
- A finite-field Diffie-Hellman handshake needs about 16 KiB of stack instead of 20. Its cost
  is about 7 ms a side on the development machine; the 13 ms that 0.23.0's manual gave was
  measured on a loaded machine and was wrong.
- **An idle TLS connection no longer pays for the legacy set**: the pointer added in 0.23.0
  now fits in what was padding, and a connection holds 1,022 bytes - 16 fewer than in 0.22.0.
- A client's stored session (`proven_tls_session_t`) from an earlier version of the library
  is treated as empty: its layout gained a field.

### Security

- The two places in the legacy set where the time taken must not depend on a secret -
  opening a CBC record and recovering an RSA premaster - were **measured** on the development
  machine, which 0.23.0 said had not been done. No difference between kinds of failure was
  found; the manual (chapter 14, section 10) says how it was measured and what such a
  measurement cannot show.

## [0.24.0] - 2026-10-10

A MINOR release: compression. `deflate.h` reads and writes DEFLATE, bare or wrapped as zlib or
gzip - the first part of what `Content-Encoding: gzip` and WebSocket's `permessage-deflate`
need; neither is wired into the HTTP or WebSocket code yet.

### Added

- `deflate.h`, freestanding-available:
  - Decompression: `proven_inflate_create`, `proven_inflate`, `proven_inflate_reset`,
    `proven_inflate_destroy`, and for a whole buffer `proven_inflate_all`. It writes only into
    the space it is given - the caller decides how much a stream may expand to - and refuses
    what zlib refuses.
  - Compression: `proven_deflate_create`, `proven_deflate`, `proven_deflate_reset`,
    `proven_deflate_destroy`, `proven_deflate_all`, `proven_deflate_bound`. Levels 1 to 9 (and
    -1 to store only), windows of 512 bytes to 32 KiB, and three flush modes, of which the
    sync flush is what `permessage-deflate` is made of.
  - Three framings for both: `PROVEN_DEFLATE_RAW`, `PROVEN_DEFLATE_ZLIB`, `PROVEN_DEFLATE_GZIP`.
- Manual chapter 16, "Compression", with what it costs: on the development machine the
  default level compresses text to the size zlib does (within 0.1%) at about 16 MiB/s and
  decompresses at about 84 MiB/s - roughly half and a third of zlib's speed.
- Test `test_unit_deflate`, with streams made by zlib and hand-built streams carrying zlib's
  verdict; examples `ex_16_gzip` and `ex_16_stream`.

## [0.23.0] - 2026-10-10

A MINOR release: the legacy parts of TLS - CBC cipher suites, key exchange by RSA and by
finite-field Diffie-Hellman, TLS 1.0 and 1.1 - for programs that must reach a peer with
nothing better. **Every one is off unless a configuration names it**, and a configuration that
names none behaves exactly as in 0.22.0.

These are the parts of TLS with the worst history, implemented new and without an external
audit. Manual chapter 14 has a section for them that says, for each setting, what it exposes
you to and what was and was not checked. Read it before setting any of them; if you control
the other end, update that instead.

### Added

- `proven_tls_options_t.legacy`, a set of bits, zero by default:
  - `PROVEN_TLS_LEGACY_CBC`: AES-CBC suites with HMAC-SHA1 or HMAC-SHA256. `encrypt_then_mac`
    (RFC 7366) is offered and used whenever the peer has it. Without it a record is opened
    with no branch or memory index that depends on a decrypted byte (the Lucky Thirteen
    countermeasure), and its decryption is the portable constant-time AES in every build -
    about 6 MiB/s to receive on the development machine.
  - `PROVEN_TLS_LEGACY_RSA_KEY_EXCHANGE`: key exchange by RSA encryption. No forward secrecy.
    On a server the premaster is recovered under masks, with a random one substituted for
    anything malformed and no alert or branch to tell which (RFC 5246 section 7.4.7.1).
  - `PROVEN_TLS_LEGACY_DHE`: `DHE-RSA` suites. A client accepts a group only if it is one of
    six known safe primes (RFC 7919 and RFC 3526, 2048 to 4096 bits) and refuses everything
    else with `insufficient_security`; a server offers the 2048-bit group of RFC 7919.
  - `PROVEN_TLS_LEGACY_NO_EXTENDED_MASTER_SECRET`: go on with a peer that lacks RFC 7627. On
    such a connection no ticket is issued or accepted and no client certificate is shown or
    asked for.
- `PROVEN_TLS_VERSION_1_1` and `PROVEN_TLS_VERSION_1_0` for `min_version` (and
  `max_version`), which also need the CBC bit. TLS 1.0 sends application data as one byte and
  then the rest. An Ed25519 key cannot serve these versions; no session is kept from them.
- Nineteen cipher suites in all, offered and chosen after every non-legacy suite. The manual
  lists them.
- Manual chapter 14, section 10: "The legacy set: what each setting exposes you to".
- Test `test_unit_tls_legacy` (the pieces, against known answers); a legacy section in
  `test_unit_tls`.

### Changed

- An idle TLS connection holds eight bytes more (a pointer used only by CBC suites).
- `proven_tls_config_create` accepts `min_version` and `max_version` from TLS 1.0, and
  returns `PROVEN_ERR_INVALID_ARG` for a minimum below 1.2 without `PROVEN_TLS_LEGACY_CBC`
  and for an unknown `legacy` bit.
- A client lists every version it allows in its hello, not only 1.3 and 1.2.

### Fixed

- Nothing in released code: two defects in this release's own new code were found by its
  tests before release (a 1.3-only server refusing 1.3 clients after the version check was
  widened; an RSA premaster carrying the wrong version when the client's newest version was
  below 1.2).

## [0.22.0] - 2026-10-10

A MINOR release: TLS 1.2, cut down to the part of it that is still defensible. Until now a
peer that spoke nothing newer than 1.2 could not be reached at all.

**This changes what a default configuration does.** A client that used to fail against a
TLS 1.2 server with `PROVEN_ERR_PROTOCOL` now connects, and a server now accepts TLS 1.2
clients. When both sides can speak 1.3 they still do. To keep the old behaviour exactly, set
`min_version = PROVEN_TLS_VERSION_1_3` in the options.

The standing caution applies: a new implementation with no external audit; manual chapter 14
says what was checked and what could not be.

### Added

- **TLS 1.2, both roles.** Six cipher suites - `ECDHE-ECDSA` and `ECDHE-RSA`, each with
  AES-128-GCM, AES-256-GCM and ChaCha20-Poly1305 - over X25519 or P-256, with this side's key
  being P-256, Ed25519 or RSA. Server name indication, ALPN, client certificates, and session
  tickets (RFC 5077).
- **What is deliberately absent from it:** CBC cipher suites, RSA and finite-field
  Diffie-Hellman key exchange, renegotiation, compression, SHA-1 and MD5 in handshake
  signatures, session IDs, and everything older than 1.2. A peer that needs one of those is
  refused. The extended master secret (RFC 7627) is required of every 1.2 peer.
- `proven_tls_options_t` gains `min_version` and `max_version`, with
  `PROVEN_TLS_VERSION_1_2` and `PROVEN_TLS_VERSION_1_3`; zero means the default, 1.2 to 1.3.
  An unknown version, or a minimum above the maximum, is `PROVEN_ERR_INVALID_ARG` when the
  configuration is created.
- `proven_tls_version`: the version a connection agreed on.
- Downgrade protection as RFC 8446 section 4.1.3 describes: a server that answers 1.2 though
  it could speak 1.3 marks its random value, and a client that offered 1.3 and sees the mark
  ends the handshake with `illegal_parameter`. A client hello carrying the fallback signal of
  RFC 7507 below the server's best version is refused with `inappropriate_fallback`.
- A request to renegotiate is declined with the warning `no_renegotiation` and the connection
  carries on; after sixteen such requests in a row it is ended.
- Manual chapter 14 says which part of TLS 1.2 this is and why, what is weaker about a
  resumed 1.2 connection (no fresh key exchange), and how to refuse 1.2.
- Test `test_unit_tls12_keys` (the PRF against its two published vectors, the key block and
  records against known answers); a TLS 1.2 section in `test_unit_tls`.

### Changed

- A default client or server now agrees to TLS 1.2 as well as 1.3 (see above).
- `proven_tls_key_update` returns `PROVEN_ERR_UNSUPPORTED` on a TLS 1.2 connection, which has
  no such message. `proven_tls_write` returns `PROVEN_ERR_OVERFLOW` on a TLS 1.2 connection
  that has sent 2^31 records.
- A server that requires a client certificate and gets none tells a TLS 1.2 client
  `handshake_failure`; a TLS 1.3 client is told `certificate_required`, as before. The error
  on this side is `PROVEN_ERR_UNTRUSTED` in both.
- A client whose key is Ed25519 presents no certificate on a TLS 1.2 connection.

### Fixed

- `test_unit_tls_net` judged "a silent client holds up nobody" by a stopwatch (1.5 s), which
  thread checking on an overloaded machine could exceed. It now checks the thing itself: the
  answer has arrived and the silent client's connection is still open.

## [0.21.0] - 2026-10-10

A MINOR release: a server - or a client - may now present an RSA certificate. Until now this
side of a TLS connection needed a P-256 or Ed25519 key, and a site whose only certificate is
RSA could not use the library's TLS.

The standing caution applies with more force here than anywhere: this is a new implementation
of the operation where a mistake costs the key, it has had no external audit, and manual
chapter 14 says exactly what was checked and what could not be.

### Added

- **RSA keys for this side of a TLS connection.** `proven_tls_config_create` accepts an RSA
  private key of 2048 to 4096 bits, as PKCS #8 (`PRIVATE KEY`) or PKCS #1 (`RSA PRIVATE KEY`),
  for a server's certificate or a client's. The handshake is signed with RSASSA-PSS over
  SHA-256 (`rsa_pss_rsae_sha256`, the scheme TLS 1.3 requires every peer to accept). No
  function is new: the same options, one more kind of key.
- What the signing is: the private operation modulo the two primes (CRT) with a constant-time,
  fixed-window exponentiation; the input blinded, with a pair that changes after every
  signature; and the result verified with the public key before it is released, so that a
  fault in one half cannot hand out the key's factors. The key is tried once - a signature
  made and checked - when the configuration is created.
- **What it costs**, in manual chapter 14, section 9: about 9 ms for one signature with a
  2048-bit key on the development machine, 27 ms with 3072 bits, 55 ms with 4096 - a server
  with a 2048-bit RSA key completes about a hundred new connections a second per core, against
  five hundred with P-256. And about 20 KiB of stack while signing.
- Test `test_unit_crypto_rsa`; an RSA section in `test_unit_tls`. The tests make their RSA keys
  when they start: no key is stored in the tree.

### Changed

- `proven_tls_config_create` no longer answers `PROVEN_ERR_UNSUPPORTED` for an RSA key. An RSA
  key it will not use - outside 2048 to 4096 bits, malformed, or unable to sign - is
  `PROVEN_ERR_INVALID_FORMAT`. `PROVEN_ERR_UNSUPPORTED` remains for other kinds of key (P-384)
  and for encrypted key files.

### Fixed

- `test_unit_loop` judged "no timer fires before its time" by how long the test's own thread
  had slept, and failed once on a loaded 32-bit Windows machine where that thread was kept
  waiting longer than the timer. It now compares the time each timer fired with the time it
  was due. The loop itself was not at fault and is unchanged.
- `test_unit_tls_net` allowed 300 ms for an HTTPS request made while another client's
  handshake was pending, which thread checking under load could exceed; the bound is now
  1.5 s inside a 2 s head timeout.

## [0.20.0] - 2026-10-10

A MINOR release: the event-driven server across several processor cores, and the first
measurements of what the loop of 0.18.0 carries. One function is new; the rest is what was
measured and written down.

### Added

- `proven_http_event_server_adopt`: give an event-driven server a connection that was accepted
  elsewhere. With it several loops, each on a thread with a server of its own, share one
  listening port - a thread accepts and deals connections out by posting to the loops. Manual
  chapter 15, section 13, with a program the build compiles and runs, and the three rules that
  make it correct (adopt on the server's loop thread; the connection carried in memory of its
  own; taken apart acceptor first). Test `test_unit_http_event_loops`.
- **Measurements**, in manual chapter 15, section 14 - one run of a load program that is not
  part of the test suite, on one Linux machine over loopback, with a handler that answers two
  bytes. One loop held 100,000 connections with none lost, at about 480 bytes each of the
  server's resident memory (the kernel's own share was about 7.5 KiB per connection for both
  ends). Ten active connections were served as fast among 50,000 idle ones as among 1,000.
  With 1% active: 184,000 requests a second at 10,000 held, 171,000 at 50,000, 155,000 at
  100,000. Four client processes against one, two and four loops: 167,000, 337,000 and 514,000
  requests a second. The blocking server held the same 100,000 and answered slightly faster,
  at 39 KiB allocated per connection. **On Windows**, where the loop waits with `WSAPoll`, the
  median round trip was 1 ms at 1,000 held connections, 18 ms at 5,000 and 66 ms at 10,000,
  with both ends on one machine: there it is for hundreds to a few thousand connections.

### Changed

- `proven_http_event_server_stop_listening` now also makes the server refuse
  `proven_http_event_server_adopt`, until it is told to listen again.
- Timers further away than one turn of the loop's wheel (16.4 s) - which the server's 30 s and
  60 s defaults are - are now covered by a test with a clock the test moves. No defect was
  found; nothing in the loop's behaviour changed.

## [0.19.0] - 2026-10-10

A MINOR release: the two other things that sit on the event loop of 0.18.0 - WebSocket
connections that cost no thread, and an HTTP client with any number of requests in flight on
one thread. As in 0.18.0, what a connection holds is measured and stated; how many a loop
carries is not yet.

### Added

- `ws_event.h`, WebSocket on the event-driven server (hosted-only): a connection that costs no
  thread. `proven_ws_event_accept` turns a request into a WebSocket inside `on_request` - the
  HTTP exchange ends there, with `on_done(PROVEN_OK)` - configured by
  `proven_ws_event_config_t` with `on_message` (pieces as they arrive, never assembled),
  `on_writable` and `on_closed` (exactly once, with the close code and the reason).
  `proven_ws_stream_send` and `proven_ws_stream_send_piece` take a frame whole or refuse it
  with `PROVEN_ERR_AGAIN`; also `proven_ws_stream_ping`, `_close`, `_abort`, `_pause`,
  `_resume`, `_set_user`, `_user`, `_peer`, `_buffered`. Pings are answered, a silent client
  is pinged and then dropped, and a close is timed out. An idle plain WebSocket connection
  holds 928 bytes of heap measured on x86-64 Linux; the test fails above 1 KiB.
- `http_event_client.h`, an HTTP/1.1 client on a loop (hosted-only): any number of requests in
  flight on one thread. `proven_http_event_client_create`, `_destroy`, `_requests`, `_start`;
  callbacks `on_response`, `on_body`, `on_writable`, `on_done` (exactly once for every request
  started, never inside `start`); a request body from memory or written with
  `proven_http_event_request_write` (which may take fewer bytes than offered) and `_end`;
  `proven_http_event_request_abort`, `_pause`, `_resume`, `_set_user`, `_user`. `https` through
  a `proven_tls_config_t`, and refused without one. **Deliberately narrow:** one connection per
  request, closed afterwards; no redirects, challenges, cookies or proxies; and no name
  resolution - a request is given the address to connect to, and manual chapter 15 shows the
  pattern for a name (resolve on a job, post back, start).
- `net.h`: `proven_net_connect_start` and `proven_net_connect_finish`, a connect in two halves
  for a program that waits for many sockets together.
- Manual chapter 15: sections 11 (WebSocket on the loop) and 12 (the event-driven client), with
  two more programs the build compiles and runs. Tests `test_unit_ws_event` and
  `test_unit_http_event_client`. 33 aliases.

### Changed

- `loop.h`: timers that come due in the same round of the loop now fire in the order of their
  times. Before, when the loop had been kept from looking for more than one tick - by a long
  callback, say - those due together fired latest first. Nothing documented an order; the
  order is now tested.
- An idle plain connection of the event-driven server holds 448 bytes of heap, 8 more than in
  0.18.0 (one pointer, for the protocol a connection may be handed to). The 512-byte bound the
  test enforces is unchanged.

**Still not in this release:** any measurement of load; more than one loop; a WebSocket client
on the loop.

## [0.18.0] - 2026-10-10

A MINOR release: an event loop, and an HTTP server on it in which no call waits. It is the
first step toward serving very many connections from one thread; this release states what a
connection holds and makes no claim yet about how many a loop carries.

### Added

- `loop.h`, an event loop (hosted-only). `proven_loop_create`, `_destroy`, `_run`, `_poll`,
  `_stop`; socket readiness with caller-owned registrations (`proven_loop_io_add`, `_io_set`,
  `_io_remove`, `_io_count`); timers that fire once, held by the caller and constant-time to
  set, cancel and fire, with a 16 ms tick (`proven_loop_timer_set`, `_timer_cancel`,
  `_timer_is_set`); `proven_loop_post`, safe from any thread, for work done elsewhere to come
  back; and a 64 KiB scratch buffer shared by all callbacks (`proven_loop_scratch`), plus
  `proven_loop_allocator`.
- `http_event.h`, an HTTP/1.1 server on a loop in which no call waits (hosted-only).
  `proven_http_event_server_create`, `_listen`, `_destroy`, `_connections`, `_stop_listening`,
  configured by `proven_http_event_server_config_t` with four callbacks (`on_request`,
  `on_body`, `on_writable`, `on_done`). A response is sent whole
  (`proven_http_stream_respond`) or in pieces (`proven_http_stream_begin`, `_write`, `_end`),
  at once or at any later time on the loop's thread; `proven_http_stream_write` takes only
  what fits under `max_buffered_output` and `on_writable` says when to continue. Also
  `proven_http_stream_abort`, `_pause`, `_resume`, `_set_user`, `_user`, `_peer`, `_buffered`
  and `PROVEN_HTTP_EVENT_LENGTH_UNKNOWN`. It speaks TLS when given a `proven_tls_config_t`.
  An idle plain connection holds its struct and no buffer: 440 bytes of heap measured on
  x86-64 Linux, and the test fails above 512.
- Manual chapter 15, "The event loop and the event-driven server", in English and Korean,
  with two programs the build compiles and runs. Tests `test_unit_loop` and
  `test_unit_http_event`. 41 aliases.

**Not in this release:** any measurement of how many connections or requests a loop carries;
more than one loop; WebSocket on the event-driven server; an event-driven client. The blocking
server and client are unchanged.

### Fixed

- Manual chapter 14 said a TLS handshake costs a verifying client "somewhat more" than the
  server's 2 ms. Measured, it is about 5 ms. The sentence now says so.
- `tests/test_unit_tls_vectors.h` did not compile under clang with warnings as errors
  (`-Wstring-concatenation` on a string split over two lines in an array). The generated
  strings are now parenthesised; their values are unchanged.

## [0.17.0] - 2026-10-10

A MINOR release: TLS 1.3, client and server. HTTPS and `wss` work through the HTTP client and
server with one setting each.

**This is a new TLS implementation with no external audit.** It is tested against RFC 8448's
example handshakes, against OpenSSL and GnuTLS in both roles, and against adversarial vectors
for the primitives; manual chapter 14 says exactly what was and was not done. A program whose
users depend on TLS against a capable adversary should terminate it in something audited.

### Added

- `tls.h`. A configuration (`proven_tls_config_create`, `_destroy`) built from
  `proven_tls_options_t`: trust anchors, verification by chain or by public-key pin, this
  side's certificate and key (P-256 or Ed25519; PKCS #8 or `EC PRIVATE KEY`), client
  authentication, ALPN, and the random source and clock (the operating system's by default).
  Every option error is reported when the config is made.
- The engine, with no I/O and in the freestanding profile: `proven_tls_client_create`,
  `proven_tls_server_create`, `proven_tls_conn_destroy`, `proven_tls_feed`,
  `proven_tls_pending_output`, `proven_tls_output_sent`, `proven_tls_is_established`,
  `proven_tls_read`, `proven_tls_write`, `proven_tls_close`, `proven_tls_key_update`, and the
  queries `proven_tls_cipher_suite`, `_alpn`, `_resumed`, `_peer_key_sha256`,
  `_peer_certificate`, `_peer_fault`, `_server_name`, `_alert_received`, `_alert_sent`.
- Hosted: `proven_tls_transport_client` and `proven_tls_transport_server` (the engine over a
  `proven_transport_t`, as a transport), `proven_tls_transport_conn`, and
  `proven_tls_http_wrap`, a `proven_http_tls_wrap_fn` for the HTTP client.
- `proven_http_server_config_t` has a `tls` field: with a TLS configuration every connection
  is HTTPS, the handshake driven by the server's loop without waiting on any connection. A
  WebSocket accepted on such a server is `wss`.
- TLS 1.3 (RFC 8446): `TLS_AES_128_GCM_SHA256`, `TLS_AES_256_GCM_SHA384`,
  `TLS_CHACHA20_POLY1305_SHA256` (ChaCha20 preferred where the processor has no AES
  instructions); X25519 and P-256, with HelloRetryRequest; ECDSA P-256 and Ed25519 for this
  side's key, and ECDSA P-384 and RSA-PSS verified for a peer's; ALPN, server name,
  `record_size_limit`, key update, the middlebox-compatibility messages; session resumption
  with stateless tickets under a rotating key (`proven_tls_session_t` on the client); client
  certificates; public-key pins. No 0-RTT.
- `proven_tls_self_signed`: an Ed25519 key and a self-signed certificate for given names and a
  given period, as PEM - an identity for a server you run yourself, with a pin or as the
  peer's own anchor.
- `PROVEN_CERT_FAULT_PIN_MISMATCH` in `proven_cert_fault_t`.
- Manual chapter 14, "TLS", with two compiled examples in both languages.

### Changed

- `PROVEN_ERR_PROTOCOL` is now returned (by the TLS unit); `proven_http_client_send` passes
  on whatever `tls_wrap` returns, which with `proven_tls_http_wrap` includes
  `PROVEN_ERR_EXPIRED`, `PROVEN_ERR_NOT_YET_VALID`, `PROVEN_ERR_NAME_MISMATCH` and
  `PROVEN_ERR_PROTOCOL`.
- `proven_http_server_config_t` gained a field at its end. Code that zero-initialises the
  struct, as the manual says to, is unaffected.
- Manual chapters 9, 11, 12 and 13 no longer say that TLS is absent.

### Not in this release

- TLS 1.2 and earlier; RSA keys for this side's certificate; 0-RTT; revocation checking;
  choosing a certificate by server name; tickets shared between processes.

## [0.16.0] - 2026-10-10

A MINOR release: X.509 certificates, and - not public - the cryptographic primitives the TLS
unit will be built on. There is still no TLS: nothing in this version opens an encrypted
connection.

### Added

- `cert.h`: `proven_cert_parse` (a strict DER reader for the fields validation needs),
  `proven_cert_alt_name_next`, `proven_cert_matches_host` (subjectAltName only; a wildcard is
  one whole left-most label; IP literals match IP entries), `proven_cert_key_sha256` (a
  public-key pin), `proven_pem_next`, a store of trust anchors (`proven_cert_store_create`,
  `_destroy`, `_add_der`, `_add_pem`, `_add_system`, `_count`) and `proven_cert_verify`: path
  building from a peer's certificates to an anchor with signatures, validity at a time the
  caller supplies, CA and path-length rules, name constraints for DNS names and IP addresses,
  extended key usage and critical extensions checked, then the host name. The precise reason
  for a refusal is reported as a `proven_cert_fault_t`. Accepted signatures: RSA PKCS #1 v1.5
  and PSS (2048 to 8192 bits), ECDSA over P-256 and P-384, Ed25519, each with SHA-256, SHA-384
  or SHA-512. Not checked: revocation, Certificate Transparency, certificate policies.
  Everything but `proven_cert_store_add_system` is in the freestanding profile.
- `proven_cert_store_add_system` reads the operating system's roots: the `ROOT` system store
  on Windows; elsewhere the file named by `SSL_CERT_FILE`, then the usual bundle locations.
  On Windows that store holds only the roots the machine has needed so far (the test VM had
  30); the call reads what is installed and does not make Windows fetch more.
- Four error codes: `PROVEN_ERR_EXPIRED`, `PROVEN_ERR_NOT_YET_VALID`,
  `PROVEN_ERR_NAME_MISMATCH` and `PROVEN_ERR_PROTOCOL`. `PROVEN_ERR_LAST` is now
  `PROVEN_ERR_PROTOCOL`. `proven_cert_verify` returns the first three and
  `PROVEN_ERR_UNTRUSTED`; nothing returns `PROVEN_ERR_PROTOCOL` yet - it is added with the
  others so that the set changes once.
- Manual chapter 13, "Certificates and trust", with a compiled example in both languages.
- Internal, not public API: ChaCha20-Poly1305; AES-GCM, bitsliced in portable C and on AES-NI
  with PCLMULQDQ or the ARMv8 cryptography extension where the processor has them, chosen at
  run time; constant-time multi-precision arithmetic; P-256 and P-384 (ECDH, ECDSA signing with
  RFC 6979 nonces, verification); X25519; Ed25519; RSA signature verification. There is no
  table-driven AES in any configuration.

### Changed

- Windows builds link `crypt32` in addition to `bcrypt` and `ws2_32`, for the system
  certificate store. A program that links the library by hand must add `-lcrypt32`.
- The manual's description of `PROVEN_ERR_UNTRUSTED` no longer says nothing returns it.

## [0.15.0] - 2026-10-10

A MINOR release: the SHA-2 digests, HMAC and HKDF that TLS will be built from, public because
programs need them for their own purposes. One new public header and additions to two;
nothing public is removed or changed.

### Added

- **`proven/hash.h`: SHA-512 and SHA-384** (FIPS 180-4). `proven_sha512`, `proven_sha384`, and
  `_init` / `_update` / `_final` for each, with `PROVEN_SHA512_SIZE` and `PROVEN_SHA384_SIZE`.
- **`proven/hmac.h`: HMAC and HKDF** (RFC 2104, RFC 5869) over SHA-256, SHA-384 and SHA-512.
  `proven_hmac`, `proven_hmac_init`, `_update`, `_final`, `proven_hmac_size`; `proven_hkdf`,
  `proven_hkdf_extract`, `proven_hkdf_expand`. The HMAC state is wiped by `_final`; HKDF
  refuses more than 255 blocks rather than truncating. Not for passwords: both are fast.
- **`proven/memory.h`:** `proven_mem_equal_ct`, a comparison whose time does not depend on where
  two ranges differ - for checking a MAC or a token - and `proven_mem_wipe`, a clear the
  compiler may not remove.
- All of it is pure computation and part of the freestanding profile.
- A section of manual chapter 4, "Authentication and key derivation", with a compiled example,
  in both editions; one test against the vectors of FIPS 180-4, RFC 4231 and RFC 5869.
- `xcv_` aliases for the above, and for `PROVEN_SHA256_SIZE` and `proven_sha256_t`, which had
  none.

## [0.14.0] - 2026-10-10

A MINOR release: readiness that does not slow down as connections are added, and the HTTP
server moved onto it. One addition to a public header; nothing public is removed or changed.

### Added

- **`proven/net.h`: a selector.** `proven_net_selector_create`, `_create_poll`, `_destroy`,
  `_kind`, `_count`, `_add`, `_modify`, `_remove`, `_wait`. A socket is registered once and a
  wait reports only the sockets that are ready - `epoll` on Linux, `kqueue` on the BSDs and
  macOS (written from the manual pages; not compiled or run by this project). Elsewhere,
  Windows included, the same interface is kept over `poll` / `WSAPoll`, behaves identically,
  and still examines every socket on every wait; `proven_net_selector_kind` says which a
  program has. Level-triggered, like `proven_net_poll`.

### Changed

- **The HTTP server's loop waits on a selector and keeps its timeouts on a timer wheel.** A
  round of the loop now costs in proportion to the connections with something to do, not to
  the connections open. Measured on Linux with one busy keep-alive connection and N idle ones:
  a request round trip took about 20 microseconds with 20,000 idle connections, as with none;
  v0.13.0 took about 0.4 ms with 1,000 idle, 3.4 ms with 5,000 and 10 ms with 20,000. No API
  changed. Two limits are unchanged: a connection holds its buffers from the moment it is
  accepted (about 38 KiB of address space with the defaults, about 11 KiB resident while
  idle), and a request occupies a thread while its handler runs.
- Timeouts of the HTTP server are kept to about a sixtieth of a second: a connection may
  outlive its limit by that much, and does not fall short of it.
- `max_connections` no longer sizes any allocation made when the server is created.

## [0.13.0] - 2026-10-09

A MINOR release: WebSocket (RFC 6455), as a codec and as connections, and the hand-over from
HTTP that it needs. Two new public headers and additions to two; nothing public is removed or
changed, and no error code is added.

As with the HTTP drivers, **there is no TLS**: a `ws://` connection can be read and altered on
the network path, and `wss://` is `PROVEN_ERR_UNSUPPORTED` without a `tls_wrap`.

### Added

- **`proven/ws.h`: the WebSocket codec.** Pure - no socket, no allocation, no random source -
  and part of the freestanding profile. The handshake: `proven_ws_make_key`,
  `proven_ws_accept_key`, `proven_ws_check_request`, `proven_ws_request_offers`,
  `proven_ws_check_response`. Frames: `proven_ws_frame_parse`, `proven_ws_frame_write`,
  `proven_ws_mask`. Closing: `proven_ws_close_write`, `proven_ws_close_parse`,
  `proven_ws_close_code_is_valid`, `proven_ws_close_code_for`. And `proven_ws_decoder_init` /
  `proven_ws_decoder_feed`, which turns a byte stream in arbitrary pieces into message pieces,
  pings, pongs and a close, without copying or holding a message, and refuses what RFC 6455
  tells a receiver to refuse: wrong masking for the direction, reserved bits, undefined
  opcodes, lengths not in shortest form, long or fragmented control frames, misplaced
  continuations, text that is not UTF-8 (checked across fragments), close codes that may not
  be sent, and messages past a limit - each with the error that names its close code.
- **`proven/ws_conn.h`: WebSocket connections.** `proven_ws_conn_connect` (through an HTTP
  client, so its proxy, timeouts and `tls_wrap` apply), `proven_ws_conn_accept` (inside an
  HTTP handler), `proven_ws_conn_open` (over any transport); `_send_text`, `_send_binary`,
  `_send_part`, `_ping`, `_receive`, `_close`, `_destroy`, `_protocol`, `_close_code`,
  `_close_reason`, `_pong_count`. Receive returns whole messages up to `max_message_bytes`,
  answers pings and counts pongs on the way; a violation by the peer ends the connection with
  the close code that says which; close is a handshake with a deadline. A connection is for
  one thread at a time, and receiving waits on one connection: a WebSocket costs a thread.
  No extension is offered or accepted - `permessage-deflate` included.
- **`proven/http_server.h`:** `proven_http_exchange_upgrade` answers `101 Switching Protocols`
  and takes the connection out of the server as a transport that owns it, with the bytes
  already received after the request head.
- **`proven/http_client.h`:** the `upgrade` field of a request asks for a protocol change, and
  `proven_http_client_upgrade` takes the connection of a `101` response out of the client in
  the same way.
- Manual chapter 12, "WebSocket", a section on changing protocol in chapter 11, and three
  compiled examples, in both editions. Sixty-three `xcv_` aliases.
- Two tests: `test_unit_ws` (the codec against the examples of RFC 6455 and its receiver
  rules, with every stream decoded whole, split at every byte and a byte at a time) and
  `test_unit_ws_conn` (connections in both handler models, a raw client and a scripted server
  that break the rules).

## [0.12.0] - 2026-10-09

A MINOR release: an HTTP/1.1 client and server, and the pieces around a message that they
need. Five new public headers and additions to three; nothing public is removed or changed,
and no error code is added.

**Neither the client nor the server has TLS.** The server speaks plain HTTP only, and the
client refuses an `https` URL with `PROVEN_ERR_UNSUPPORTED` rather than fetching it in the
clear. What they send can be read and altered on the network path.

### Added

- **`proven/http_server.h`: an HTTP/1.1 server.** One handler function and a loop:
  `proven_http_server_create`, `_listen` (up to four addresses), `_run`, `_poll`, `_stop`,
  `_destroy`, `_connection_count`. Inside a handler: `proven_http_exchange_request`, `_peer`,
  `_read`, `_respond`, `_begin`, `_write`, `_end`. Keep-alive, pipelined requests, chunked
  bodies in both directions, `Expect: 100-continue`, `HEAD`, HTTP/1.0 and the `Date` header
  are the server's business. Requests that are malformed, ambiguous, oversized or slow are
  answered `400`, `408`, `413`, `431`, `501` or `505` before any handler runs. Every wait has
  a limit (`head_timeout_ms`, `body_timeout_ms`, `write_timeout_ms`, `idle_timeout_ms`), every
  size has one (`max_head_bytes`, `max_headers`, `max_body_bytes`, `max_connections`), and
  none can be turned off. Handlers run on the loop's thread, or - with `jobs` set - on a job
  system's workers, where a full queue is answered `503`. A connection being closed is first
  shut down for writing and read from for up to a second, so that the reset a socket with
  unread input sends cannot destroy the response just written. Readiness is
  `proven_net_poll`. No router, no static files, no sessions.
- **`proven/http_client.h`: an HTTP/1.1 client.** `proven_http_client_create`, `_destroy`,
  `_send`, `_get`, `_read`, `_read_all`, `_finish`. The response body is read by the caller in
  pieces; a body cut short is `PROVEN_ERR_RESET`, never an end of file. Redirects are followed
  up to a limit with the method rules of RFC 9110, never from `https` to `http`, and without
  carrying `Authorization`, `Cookie` or `Proxy-Authorization` to another origin. A `401` with
  a Digest or Basic challenge is answered once from configured credentials, and not after a
  cross-origin redirect. Cookies through a jar; connections kept and reused, with one replay
  when a kept connection is dead; interim responses passed over, up to eight; request bodies
  from memory or, chunked, from a `proven_reader_t`; HTTP proxies (absolute-form and `CONNECT`) and SOCKS5 with the host sent
  as a name. A zeroed configuration follows no redirect, keeps no connection and sends no
  credentials. `tls_wrap` is the seam where an encrypted transport attaches; the library does
  not supply one.
- **`proven/http_auth.h`: authentication values.** `proven_http_basic_auth`,
  `proven_http_auth_offers`, `proven_http_digest_challenge_parse` and
  `proven_http_digest_auth` - Digest with MD5, MD5-sess, SHA-256 and SHA-256-sess and
  `qop=auth`, reproducing the worked examples of RFC 7616 and RFC 2617.
- **`proven/http_cookie.h`: a cookie jar.** `proven_http_cookie_jar_init`, `_destroy`,
  `_clear`, `_count`, `_store`, `_header`. `Path`, `Max-Age`, `Expires` and `Secure` per
  RFC 6265. The jar is host-only: without a public suffix list a `Domain` attribute cannot be
  honoured safely, so it is checked and then set aside, and a cookie goes back only to the
  host that set it.
- **`proven/sse.h`: server-sent events.** `proven_sse_init`, `proven_sse_feed`,
  `proven_sse_last_id`: a parser for `text/event-stream` that takes the stream in whatever
  pieces it arrives, in memory the caller supplies.
- **`proven/http.h`: ranges and multipart bodies.** `proven_http_write_range`,
  `proven_http_range_parse` (one byte range in its three spellings, with the unsatisfiable,
  unsupported and malformed cases told apart), `proven_http_write_content_range`,
  `proven_http_content_range_parse`; `proven_http_multipart_boundary` (from sixteen random
  bytes the caller supplies), `proven_http_multipart_write_content_type`, `_write_part`,
  `_write_part_end`, `_write_end`.
- **`proven/url.h`:** `proven_url_resolve` (a reference against a base, RFC 3986 section 5.2)
  and `proven_url_form_append` (one `name=value` pair of a form body).
- **`proven/net.h`:** `proven_net_pair` (two connections joined to each other) and
  `proven_net_waker_t` with `proven_net_waker_open`, `_wake`, `_drain`, `_handle`, `_close` -
  a way to interrupt `proven_net_poll` from another thread.
- The three new text headers and the additions to `url.h` and `http.h` are part of the
  freestanding profile; `http_client.h` and `http_server.h` are hosted-only and are left out
  by `PROVEN_NO_NET`.
- Manual chapter 11, "An HTTP Client and Server", new sections in chapters 9 and 10, and five
  compiled examples, in both editions. Seventy-four `xcv_` aliases.
- Five tests: `test_unit_http_helpers`, `test_unit_http_cookie`, `test_unit_sse`,
  `test_unit_http_server` (both handler models) and `test_unit_http_client` (against the
  library's server and against scripted proxy, SOCKS5 and misbehaving peers).

## [0.11.0] - 2026-10-09

A MINOR release: two new public headers. Nothing public is removed or changed, and no error
code is added.

### Added

- **`proven/url.h`: URLs.** `proven_url_parse` splits an absolute URL into views of what was
  written - nothing is decoded and nothing is repaired; `proven_url_split_target` does the same
  for an HTTP request target. `proven_url_percent_decode` and `proven_url_form_decode`,
  `proven_url_encode_component`, `_encode_path` and `_form_encode`, a query iterator, and
  default ports. Text that is not an absolute RFC 3986 URL with an authority is
  `PROVEN_ERR_INVALID_FORMAT`.
- **`proven_url_path_resolve`: a request path that cannot leave its root.** Decodes once, then
  resolves `.` and `..`; a climb above the root is `PROVEN_ERR_PERMISSION`. An encoded slash, a
  backslash, a NUL or other control character, and text that is not UTF-8 once decoded (which
  catches overlong encodings) are `PROVEN_ERR_INVALID_FORMAT`. It handles path syntax; symbolic
  links and Windows device names are still the caller's to check where the file is opened.
- **`proven/http.h`: an HTTP/1.1 message codec.** The third step of the networking work
  (RFC-0010). A codec, not a client or a server: it parses bytes you have and writes into
  memory you supply.
  - `proven_http_parse_request` and `proven_http_parse_response`: views into the buffer, a
    caller-supplied header array, `PROVEN_ERR_NEED_MORE` for any valid prefix, and a head limit
    that is enforced while the head is still incomplete.
  - Strict by design, because parser disagreement is what request smuggling is made of: bare
    LF or CR line endings, whitespace before a header's colon, obsolete line folding,
    duplicate or non-numeric `Content-Length`, `Transfer-Encoding` together with
    `Content-Length`, and any transfer coding but a single `chunked` are refused.
  - `proven_http_request_framing` and `proven_http_response_framing` decide how the body is
    delimited; `proven_http_body_init`, `_feed`, `_end` and `_received` decode it with no copy
    and a caller-stated size limit, chunked bodies included.
  - Writers that append to a buffer: request and status lines, headers, chunk framing. A
    header name that is not a token, or a value, target or reason containing CR, LF or another
    control character, is `PROVEN_ERR_INVALID_ARG` and nothing is written - response splitting
    cannot be expressed.
  - `proven_http_date_format` and `proven_http_date_parse` (the three forms RFC 9110 requires a
    recipient to read). A valid date later than `proven_time_t` can hold - April 2262 - is
    `PROVEN_ERR_OVERFLOW`, so `Expires` in the year 9999 can be told from a malformed date.
  - Header lookup, token search, method and reason-phrase tables, keep-alive.
- Both headers are pure text handling with no I/O: they are part of the freestanding profile
  (so the cross matrix compiles them for Cortex-M, RISC-V and wasm32) and are **not** removed by
  `PROVEN_NO_NET`.
- **Manual chapter 10, "URLs and HTTP messages"**, in both editions, with three compiled
  examples.
- Tests for what v0.10.0 left untested: `PROVEN_NO_NET` is now a gate
  (`test_portability_compile_nonet`); name resolution through the system resolver; and, on
  POSIX, descriptor exhaustion answering `PROVEN_ERR_BUSY`.
- **What this is not:** an HTTP client or server - nothing here opens a connection. HTTP/2,
  content codings (`gzip`), cookies, authentication, multipart bodies and relative URLs are not
  handled, and trailers after a chunked body are checked and skipped.

## [0.10.0] - 2026-10-09

A MINOR release: a new public header, five new error codes and a new clock call. Nothing public
is removed. **`PROVEN_ERR_LAST` moves**, and an exhaustive `switch` over `proven_err_t` needs
five new cases - the one source-level change a consumer can meet.

### Added

- **`proven/net.h`: sockets.** TCP, UDP and Unix-domain stream sockets on POSIX and Windows,
  behind a new platform unit (`platform/proven_sys_net.c`); hosted only. The second step of the
  networking work (RFC-0010).
  - Every call that can wait takes a deadline - an absolute reading of the monotonic clock, so
    one deadline bounds a whole exchange. `PROVEN_NET_NO_DEADLINE` and `PROVEN_NET_DONT_WAIT`
    are the two ends. A deadline that passes is `PROVEN_ERR_TIMEOUT` and leaves the socket
    usable.
  - Addresses are values: `proven_net_addr_ipv4`, `_ipv6`, `_loopback`, `_any`, `_unix`,
    `_parse`, `_format`, `_eq`. The parser takes literals only and refuses the IPv4 shorthands
    and leading zeros that `inet_aton` accepts; IPv6 is printed in the canonical form of RFC
    5952. `proven_net_resolve` asks the system resolver, and says in its documentation that it
    blocks with no deadline.
  - Streams: `proven_net_listen` (reports the address it bound), `_accept`, `_connect`, `_read`,
    `_write`, `_write_all` (reports how far it got when it fails), `_shutdown_write`, `_close`,
    and the address and `TCP_NODELAY` accessors. End of input is `PROVEN_ERR_EOF`, never a
    zero-byte success.
  - Datagrams: `proven_net_udp_open`, `_send_to`, `_recv_from`, `_addr`, `_close`. A datagram
    larger than the buffer is `PROVEN_ERR_OUT_OF_BOUNDS` with the bytes that were kept.
  - Readiness: `proven_net_poll` for up to 64 sockets and `proven_net_poll_with` for any number,
    with caller-supplied scratch memory. `poll` on POSIX, `WSAPoll` on Windows.
  - `proven_transport_t`: a connection as an interface (read, write, shutdown, close, each with
    a deadline), with `proven_reader_t` and `proven_writer_t` adapters so the line reader and
    `proven_fprint` work over a socket. This is the seam TLS will attach to; there is no TLS in
    this release, and a connection is not encrypted.
  - `PROVEN_NO_NET` leaves the header and both sources out of a hosted build.
- **Five error codes**, appended after `PROVEN_ERR_EXISTS`: `PROVEN_ERR_TIMEOUT`,
  `PROVEN_ERR_REFUSED`, `PROVEN_ERR_RESET`, `PROVEN_ERR_UNREACHABLE` and `PROVEN_ERR_UNTRUSTED`.
  `PROVEN_ERR_LAST` is now `PROVEN_ERR_UNTRUSTED`. Nothing returns `PROVEN_ERR_UNTRUSTED` yet: it
  is reserved for certificate verification and added now so that the enum grows once. **A
  `switch` over `proven_err_t` with no `default` must add the five cases.**
- **`proven_time_monotonic_now`**: nanoseconds on a clock that is never set and never goes
  backwards (`CLOCK_MONOTONIC`; `QueryPerformanceCounter` on Windows). Durations, timeouts and
  deadlines are measured with it. In a freestanding build it returns 0, as `proven_time_now`
  does.
- **Manual chapter 9, "Networking"**, in both editions, with five compiled examples; the
  Windows link line gains `-lws2_32`.

### Changed

- The manual's time section and its example measured a duration with the wall clock while
  explaining why that is wrong. They now use `proven_time_monotonic_now`; `proven_time_now` is
  described as what it is, the wall clock.
- `alias_xcv.h` and the alias index are sorted throughout (65 lines were out of order), and
  the index states the real totals: 660 aliases.
- README: networking is no longer listed as outside the platform boundary. Sockets are in;
  HTTP, WebSocket and TLS are not yet.
- **Windows:** a link of the library now needs `ws2_32` in addition to `bcrypt`. Unix-domain
  sockets need Windows 10 version 1803 or later, and a refused loopback connection is reported
  after about two seconds there, at once on POSIX.

## [0.9.0] - 2026-10-09

A MINOR release: a new public header and a new cross target. Nothing public is removed or
changed, and no error code is added. The first step of the networking work (RFC-0010): the two
digests a WebSocket handshake and old checksum formats need, and the freestanding subset
building for wasm32.

### Added

- **`proven/hash_legacy.h`: SHA-1 and MD5** - `proven_sha1`, `proven_sha1_init` / `_update` /
  `_final`, `proven_sha1_to_hex`, and the same five for `proven_md5`, with `xcv_` aliases. Both
  digests are broken against an adversary and are here only for formats that name them: the
  WebSocket accept key (RFC 6455) is now `proven_sha1` followed by `proven_base64_encode`. They
  are written from FIPS 180-4 and RFC 1321, checked against those documents' vectors and against
  `sha1sum` / `md5sum` at the padding and block boundaries, and are available in freestanding
  builds. The umbrella header includes the new header. Fingerprinting content is still
  `proven_sha256`.
- **`freestanding-wasm32` in `./nob cross`.** Clang compiles every freestanding source for
  wasm32 and `wasm-ld` links them with no C runtime; an undefined symbol fails the link. The
  target is skipped, and reported as skipped, where Clang lacks the wasm32 target or `wasm-ld` is
  missing. It is compiled and linked, not executed, by the matrix.
- **What wasm32 is and is not.** It is the freestanding subset only: no sockets, no filesystem,
  no threads. A wasm32 link needs `__multi3` from compiler-rt's builtins in addition to
  `memcpy`, `memmove`, `memset` and `memcmp`; the cross matrix's link program supplies it because
  a build host need not have those builtins installed.

### Fixed

- **The freestanding profile no longer needs C library headers.** `float_decimal.c` and
  `float_format.c` included `<string.h>` and `proven_sys_math.c` included `<math.h>` in
  freestanding builds. The Cortex-M and RISC-V toolchains ship those headers, so the cross
  matrix passed; a toolchain without them (bare Clang for wasm32) could not compile the three
  files. They now declare the memory functions they call and use the compiler's `isfinite`
  builtin. Hosted builds are unchanged. The freestanding manual said the compile check catches
  a hosted header in a portable file; that was true only where the toolchain lacks the header,
  and the manual now says so.

## [0.8.0] - 2026-10-08

A MINOR release: nothing public removed or added. Behaviour change: the two refusals 0.7.0 left
as `PROVEN_ERR_IO` are named with existing codes. No error code is added, so `PROVEN_ERR_LAST`
does not move.

### Changed

- **A directory that is not empty is `PROVEN_ERR_INVALID_STATE`** from `proven_fs_rmdir` and
  from `proven_fs_remove` (it was `PROVEN_ERR_IO`). Nothing failed: the directory has to be
  emptied first, which is what that code has always meant - fix the order of the calls.
- **A hard link or a rename across file systems is `PROVEN_ERR_UNSUPPORTED`** from
  `proven_fs_link` and `proven_fs_rename` (it was `PROVEN_ERR_IO`). Neither can cross, and
  `proven_fs_rename` never falls back to a copy; the caller copies and removes. Run on Linux
  between two file systems; the Windows mapping (`ERROR_NOT_SAME_DEVICE`) has not been run, for
  want of a second volume on the test machine.
- **`proven_fs_mkdir_all` is verified with absolute paths**: a POSIX absolute path and the root;
  on Windows 11 a drive root, an extended-length `\\?\` path and a UNC path. 0.7.0 had run it
  with relative paths only. No code change was needed.

### Fixed

- README: the `[[nodiscard]]` count is the current one (221 in the public headers).

## [0.7.0] - 2026-10-08

A MINOR release: nothing public removed, one function added. Behaviour change: six filesystem
calls that answered `PROVEN_ERR_IO` for every failure now name the ones a caller can act on. Code
that compared one of these cases against `PROVEN_ERR_IO` must compare against the new code;
`proven_is_ok` checks are unaffected. No error code is added, so `PROVEN_ERR_LAST` does not move.

### Added

- **`proven_fs_mkdir_all(scratch, path)`: a directory and every missing directory above it.**
  A level that is already a directory is not an error, so the call can be repeated and two
  callers can race to create one path. A level that exists and is not a directory stops it with
  `PROVEN_ERR_EXISTS`; the empty path is `PROVEN_ERR_INVALID_ARG`. Directories created before a
  failure stay. Alias `xcv_fs_mkdir_all`.

### Changed

- **`proven_fs_mkdir`, `proven_fs_rmdir`, `proven_fs_chmod`, `proven_fs_link`, `proven_fs_lock`
  and `proven_fs_rename` say which refusal they met.** Each took a yes-or-no answer from the
  platform layer, so a second `proven_fs_mkdir` of one path was `PROVEN_ERR_IO`, the same code
  as a failing disk, and a caller creating the directories of a path had to stat after every
  failure (reported by a downstream project). Now:
  - `proven_fs_mkdir`: `PROVEN_ERR_EXISTS` when the name is taken (by a directory or anything
    else), `PROVEN_ERR_NOT_FOUND` when the parent is missing, `PROVEN_ERR_PERMISSION` when the
    parent refuses it.
  - `proven_fs_rmdir`: `PROVEN_ERR_NOT_FOUND`, `PROVEN_ERR_PERMISSION`, `PROVEN_ERR_BUSY`. A
    directory that is not empty stays `PROVEN_ERR_IO`: no code names that case.
  - `proven_fs_chmod`: `PROVEN_ERR_NOT_FOUND`, `PROVEN_ERR_PERMISSION`.
  - `proven_fs_link`: `PROVEN_ERR_EXISTS` when the new name is taken, `PROVEN_ERR_NOT_FOUND`,
    `PROVEN_ERR_PERMISSION`. A link across file systems stays `PROVEN_ERR_IO`.
  - `proven_fs_lock` with `wait == false`: `PROVEN_ERR_BUSY` when another holder has a
    conflicting lock.
  - `proven_fs_rename`: `PROVEN_ERR_NOT_FOUND` when the source, or the destination's directory,
    is not there (it already reported `PROVEN_ERR_PERMISSION` and `PROVEN_ERR_BUSY`).

  Regression: `tests/test_regression_fs_refusal_codes`, run on Linux and on Windows 11 (x86-64
  and i686) with relative paths; drive-root and UNC paths were not exercised there.

## [0.6.0] - 2026-10-01

A MINOR release: nothing public removed. It carries the whole-library review (RFC-0009): defects
fixed, four security changes, faster CRC-32, SHA-256, directory listing and stream readers, map
iteration, in-place array editing, job groups, and a build that links its tests in parallel.
Behaviour changes, each where the old behaviour was wrong or unsafe: an exclusive create over an
existing name is `PROVEN_ERR_EXISTS` instead of `PROVEN_ERR_IO`; environment values and directory
entry names that are not valid text are `PROVEN_ERR_INVALID_ENCODING` on POSIX too (they were
returned as raw bytes; Windows substituted U+FFFD); `proven_map_hash` values for default
integer-key maps change and now differ per process; and `proven_reader_buffered_t` gains a field.

### Added

- **`PROVEN_ERR_EXISTS`: an exclusive create found the name already there** (RFC-0009 X-009).
  `proven_fs_open` with `PROVEN_FS_CREATE_NEW` over an existing name returned `PROVEN_ERR_IO`,
  the same code as every unclassified failure, so a caller could not tell "choose another name"
  from "the disk failed". It now returns the new code, on POSIX (`EEXIST`) and Windows
  (`ERROR_FILE_EXISTS`). `PROVEN_ERR_LAST` moves to it; alias `XCV_ERR_EXISTS`. Code that
  compared that case against `PROVEN_ERR_IO` must compare against `PROVEN_ERR_EXISTS`.
- **`proven_fs_is_staging_name(name)`**: true for a name with the shape of the temp file an
  atomic or durable write leaves behind when killed mid-write (today's and the old one), for a
  cleanup job. The library itself never removes one it did not just create (RFC-0009 D-001).
- **`proven_random_u64_checked(&out)`: one strong word, and `false` when there is none**
  (RFC-0009 S-002). `proven_random_u64` returns 0 when the entropy source fails - on a bare-metal
  target with no source that is every call - and its documentation offered it for tokens. A
  token of 0 is a predictable secret nothing reports. The checked form is for secrets; the
  unchecked one stays, now documented as not for them. Alias `xcv_random_u64_checked`.
- **`proven_fs_read_all_bounded(alloc, path, max_bytes)`: a whole-file read with a ceiling**
  (RFC-0009 S-003). `proven_fs_read_all` reads until the source ends, so a path naming
  `/dev/zero`, an endless FIFO, or a far larger file than expected grows the buffer until the
  allocator refuses. The bounded form returns `PROVEN_ERR_OUT_OF_BOUNDS` and no buffer past
  `max_bytes`: before allocating when the reported size says so, and as the extra byte arrives
  when the size says nothing. The unbounded functions now say they are for trusted paths. Alias
  `xcv_fs_read_all_bounded`.
- **A map can be walked: `proven_map_iter_init` / `proven_map_iter_next`, and `proven_map_len`**
  (RFC-0009 X-001). Before, a program could not list what it stored, serialise a map, or release
  what its values own without keeping a second list of keys. The walk is in bucket order; removing
  entries (including the current one) and updating values are allowed during it; a new key or a
  reserve that rehashes the map makes the next step `PROVEN_ERR_INVALID_STATE` instead of skipping
  or repeating entries. Aliases `xcv_map_iter_t`, `xcv_map_iter_init`, `xcv_map_iter_next`,
  `xcv_map_len`.
- **Arrays can be edited in place: `proven_array_clear`, `_truncate`, `_insert`, `_remove_at`,
  `_swap_remove` and `_extend`** (RFC-0009 X-002) - the operations callers wrote by hand on top
  of `get_mut` and `len`. Each changes nothing when it fails; `insert` and `extend` accept
  elements taken from the array itself (a source that only partly overlaps it is refused), and
  `extend` reallocates at most once. Aliases `xcv_array_*`.
- **Jobs: `proven_job_submit_ex` says why a submit was refused, and job groups can be waited on**
  (RFC-0009 X-003). `proven_job_submit` returns `false` both for a full queue and for a closed
  system, which call for opposite responses; `_ex` returns `PROVEN_ERR_AGAIN` or
  `PROVEN_ERR_INVALID_STATE`. `proven_job_group_t` counts submitted jobs
  (`proven_job_group_init`, `_submit`, `_pending`); `proven_job_group_wait` returns when all have
  run, running queued jobs itself while it waits, with what they wrote visible afterwards.
  Aliases `xcv_job_submit_ex`, `xcv_job_group_*`.

### Changed

- **SHA-256 is about 25% faster** (RFC-0009 P-107): `proven_sha256_update` compresses whole
  64-byte blocks straight from the input instead of copying every byte into its block buffer
  first. Measured on 4 MiB: 4.7 ns per byte, from 6.2. Digests are unchanged.
- **`./nob build -keep-going` runs every test and lists the failures** (RFC-0009 X-006, first part).
  A run stopped at the first failing test, so one failure hid every other. With the flag, each
  test still runs once and the run ends with a summary and exit status 1.
- **`./nob <mode> -jobs N` runs tests in parallel on POSIX** (RFC-0009 X-006). Tests created
  fixtures under fixed names in the working directory, so they could only run one at a time. With
  the flag each runs in a directory of its own that links to the repository's top level, its output
  is printed whole in registry order, and stress and benchmark tests still run alone. On the
  16-CPU host a cached `./nob asan` takes 8.9 s instead of 16.9, a cached `./nob build` 7.1 s
  instead of 10.1. The default stays one test at a time.
- **A clean `./nob build` takes 14 s instead of 36 on a 16-CPU host** (RFC-0009 P-108). The test
  executables were compiled and linked one at a time - 20 of the 31 seconds a clean build spent
  outside the tests themselves. They are now linked in parallel, up to one per CPU, and then run
  one at a time in registry order as before, with a link failure still reported under the test's
  name. Running the tests in parallel needs per-test scratch files first and is not done.
- **The seven `*_internal` / `*_impl` functions in public headers are marked MACRO SUPPORT and are
  not a stable interface** (RFC-0009 X-004): `proven_u8str_fmt_internal`, `proven_scan_fmt_internal`,
  `proven_scan_fmt_internal_view`, `proven_fmt_to_writer_impl`, `proven_sysio_scanner_scan_impl`,
  `proven_sysio_print_impl`, `proven_sysio_scan_chunk_impl`. Their signatures may change in a MINOR
  release; call the macros. A source-contract test keeps the list closed.
- **`proven_u16_reader_read` with a small destination no longer revalidates everything it holds**
  (RFC-0009 P-103). Each call decoded and validated the whole staged area - up to 512 units - to
  hand out `cap` of them: 261 ns per unit at `cap` 2. It now examines `cap + 1` units: 12 ns per
  unit at `cap` 2, 2.3 at 64 (from 9.6). The text delivered and the error that ends it are the
  same for every `cap`.
- **`proven_reader_read_line` searches each byte once** (RFC-0009 P-104). It searched from the
  start of the pending line, one byte at a time, after every refill, so a long line arriving in
  small pieces cost time quadratic in its length: 4.8 us per byte for a 16,000-byte line read a
  byte at a time. It now remembers how far it has searched and uses the platform `memchr`: 21-25 ns
  per byte for that case, and 0.27 ns per byte from 1.33 for 80-byte lines read from a file.
  `proven_reader_buffered_t` gains a field, `scanned`, set by `proven_reader_buffered`.
- **Listing a directory on POSIX costs one metadata call per entry, or none** (RFC-0009 P-102).
  `proven_fs_dir_next` (and so `proven_fs_list` and the walk) asked for every entry's type twice,
  following and not following symlinks. `readdir`'s `d_type` already says what most entries are:
  a directory or a special file now needs no call, a regular file one (for its size), and only a
  symlink or a filesystem that leaves `d_type` unknown takes both. Measured over 50,000 files:
  3.5 us per entry, from 5.9. What is reported is unchanged.
- **CRC-32 is about 6x faster on long inputs** (RFC-0009 P-101): slicing-by-8, eight bytes per
  step with independent table lookups. Measured on 1 MiB: 0.36 ns per byte, from 2.30. Output is
  unchanged (checked against the single-table path at every length and offset, and against
  zlib). It costs 7 KiB more read-only data; a build with `-DPROVEN_CRC32_SMALL=1` keeps the
  single 1 KiB table.
- **Integer map keys are hashed with the per-process secret in a default map** (RFC-0009 S-001).
  They used a public bit-mix finaliser whatever the map was created with, and its inverse is
  public, so anyone choosing the keys - user ids, record numbers from a request - could put any
  number of them in one bucket and make the map quadratic. A default (`proven_map_create`)
  integer-key map now uses SipHash-1-3 of the key under the same secret as string keys;
  `proven_map_create_trusted` keeps the finaliser. Measured cost on a default map: about 7 ns
  more per lookup on a 1K-key table, 15-20 ns per insert. `proven_map_hash` values for default
  integer-key maps change (and differ per process); trusted maps are unchanged.
- **Text from the platform is strict, like all other text** (RFC-0009 D-003). An environment value
  or a directory entry name that is not valid text - bytes that are not UTF-8 on POSIX, a lone
  surrogate on Windows - is now `PROVEN_ERR_INVALID_ENCODING`. Before, POSIX returned the raw
  bytes as `PROVEN_OK` and Windows silently substituted U+FFFD, which in a listing named a
  different file, or none. `proven_fs_dir_next` and `proven_fs_walk_next` report such an entry
  once (empty `name`, other fields filled in) and go on; `proven_fs_list` refuses the whole
  listing rather than leave a file out.

- **The library's source list is one manifest, `build_sources.inc`, with a freestanding attribute
  per source** (RFC-0009 X-005). It was a literal array in `nob.c`, and the hosted-only sources
  were listed twice more - for the native freestanding build and for the cross matrix - with
  nothing checking the copies agreed. Both now read the manifest; a source-contract test refuses a
  hand-kept list in `nob.c`.

### Fixed

- **`./nob build` failed in an unpacked release archive.** It runs `scripts/project-check.sh`,
  whose checks read the git repository, and the archive has none - so a build from any release
  ZIP stopped at that step. Outside a git checkout the step is now skipped with a
  `[PROVEN][PROJECT_CHECK][SKIP] reason=not-a-git-checkout` line. The archive also gains
  `build_sources.inc`, which `nob.c` now includes.
- **`./nob build` could run a test linked against a library object from the previous build.**
  A test relinked when a library object was newer than the executable, compared by whole-second
  modification time; an object rebuilt in the same second as the previous link compared equal,
  and the old binary ran. The objects' contents now go into each test link's state hash (and
  into the hash recorded after the link, so a cached build still relinks nothing).
- **The view-taking macros say how to pass a compound literal** (RFC-0009 X-008).
  `PROVEN_ARG((proven_u8str_view_t){ p, n })` and the same in `proven_scan_fmt`, the print and
  `append_fmt` macros and the `PROVEN_MAP_*_U8_*` wrappers do not compile - the preprocessor splits
  the literal at its comma - and the error names an internal function. The headers and manual
  chapter 1 (EN/KO) now say to pass a variable, a `PROVEN_LIT`, or the literal in parentheses; a
  test pins the parenthesised form.
- **`proven_random_set_source` is no longer a data race when called while other threads draw**
  (RFC-0009 S-004). The hook was two plain globals, so a late install was undefined behaviour and
  a draw could pair one source's function with the other's context. The pair is now published
  under a sequence count; a draw always sees a function with its own context. Installing once at
  startup is still the advice.
- **Eight leftover staging files no longer block every later atomic write of a path**
  (RFC-0009 D-001). `proven_fs_write_file_atomic` and `_durable` staged into the fixed names
  `<path>.pvtmp00` .. `07` and gave up after them, so eight writers killed mid-write - or anyone
  who could write the directory - made the path unwritable through the library for good, with
  `PROVEN_ERR_IO`. The suffix is now 13 random characters (64 bits from the entropy source), only
  a name collision is retried, any other failure is returned at once with its own code, and
  sixteen collisions in a row are `PROVEN_ERR_EXISTS`. Confidentiality was never affected: the
  staging file is created exclusively, so a planted name was refused, not written through.
- **An environment variable set to the empty string read as `PROVEN_ERR_IO` on Windows**
  (RFC-0009 D-002). `GetEnvironmentVariableW` returns 0 both for failure and for "stored 0
  characters"; `GetLastError` now tells them apart, so the value is an empty string as on POSIX.
  A value that grows between the sizing call and the read is re-sized instead of failing.
- **`fs.h`: `proven_fs_copy` states its contract, and `proven_fs_write_file`'s `[[nodiscard]]`
  sits on its declaration again** (RFC-0009 X-007). The copy's whole documentation was one line;
  it now says the copy is not staged (a failure leaves `dest` partly written), that symbolic
  links are followed at both ends, that `dest` takes the source's permission bits, and that the
  read-only rule covers it. The attribute had been separated from its declaration by a long
  block comment.

## [0.5.0] - 2026-10-01

A MINOR release: nothing public removed, no behaviour changed. Three additions requested by
Pnakotic (B-044): one-character UTF-8 decoding, hexadecimal scanning, and a stated ceiling on the
error-code space. The repository now carries only the library, its tests, the manual and the
public documents; design records, benchmark archives and process notes are kept outside it, and
the public history was rewritten to match.

### Added

- **One-character UTF-8 decoding: `proven_utf8_decode_next(s, pos)`.** For code that walks text a
  character at a time (requested by Pnakotic, which carried a stand-in). Same strict rules as the
  rest of `utf.h`; the returned `len` is always the step to take - the character, the maximal
  subpart of malformed input (where Unicode says to resynchronise), or the bytes left when the
  text ends mid-character (`NEED_MORE`). Nothing is substituted. Freestanding-available.
- **Hexadecimal scanning: `proven_scan_u64_hex`, `proven_scan_i64_hex`, and `{:x}` / `{:X}` in a
  scan format** for any integer argument, mirroring the formatter's spec (requested by Pnakotic for
  `0041..005A`-style ranges). `0x` is taken only before a digit, as `strtoul` takes it; overflow,
  cursor restore and the stream signal behave as for decimal, including a `0x` that arrives before
  its digits. Before, every format placeholder had to be `{}`.
- **The error-code space is a promise: `PROVEN_ERR_RESERVED_END` (0x1000) and `PROVEN_ERR_LAST`.**
  proven will never define a code at or above 0x1000, so a program can carry `proven_err_t` values
  unchanged in a wider type and number its own codes from there (requested by Pnakotic).
  `PROVEN_ERR_LAST` names today's highest code; a build-time assertion holds the ceiling and a
  source contract keeps the macro on the enum's real last value. Aliases `XCV_ERR_LAST`,
  `XCV_ERR_RESERVED_END`, and the missing `XCV_ERR_INVALID_FORMAT`.

### Changed

- **The repository history was rewritten to drop the design records, benchmark archives, process
  notes and private verification scripts** that earlier commits carried under `docs/` and
  `scripts/`. Every commit hash changed, and every tag was moved to its rewritten commit with the
  same library sources; a checkout that pinned an old hash should re-pin by tag. Public documents
  cite the moved records by label only (`RFC-0007`, `B-043`).

### Fixed

- **Chapter 1 listed `proven_err_t` without `PROVEN_ERR_NEED_MORE`,** in both the enum listing and
  the meaning table (English and Korean). Both now carry it.

## [0.4.0] - 2026-09-30

A MINOR release: nothing public removed. The whole test suite now runs natively on Windows
(`./nob build -no-run`, a mingw-w64 build for x86-64 and i686), and its first run found six
Windows defects, all fixed - an empty directory could not be removed, pread/pwrite moved the file
position, positioned calls on a pipe were not refused, and the end of a pipe read as an I/O error
(B-035). Float parsing is faster than glibc at every length measured (B-043), and 32-bit targets
use the Eisel-Lemire fast path (B-042). MSVC and clang-cl are stated as not supported. Behaviour
changes only where it was wrong: `proven_fs_remove` on an empty directory on Windows, and the
Windows pipe and position cases above.

### Added

- **The full test suite runs on Windows (B-035).** `./nob build -no-run` builds every test
  executable and runs none; the build driver asks the compiler for its target, so a mingw-w64
  cross compiler produces static `.exe` tests (with `-lbcrypt`, without `-ldl`).
  `win11kd-full-suite.sh` and `win11kd-run-suite.ps1` build both word sizes and
  run them natively, reporting PASS / FAIL / SKIP / TIMEOUT per test. First run on the Windows 11
  test VM found the six defects below. Three tests that skipped on Windows now run there
  (`test_unit_sysio_streams`, `test_regression_scanner_short_read`,
  `test_regression_scanner_float_split`). x86-64 and i686 each pass 214 with 0 failures; 7
  fixtures whose subject is POSIX skip.

### Changed

- **Float parsing is faster than glibc at every length measured (B-043).** Three changes, each
  exact: a direct Eisel-Lemire layer (Lemire 2021) proves most results from a 64x128-bit product
  with a truncated power of five, where the staged layer validated every candidate with big-
  integer arithmetic; a significand past 19 digits is bounded by its first 19 digits and the same
  plus one, instead of going to the exact path; and one pass reads the digits, where a digit-by-
  digit builder kept pending-zero bookkeeping. `test_bench_float_host`, x86-64, against glibc
  `strtod`: `%.6g` 83 -> 81 ns (0.58x), ~16 digits 186 -> 145 ns (0.72x), `%.17g` 224 -> 152 ns
  (0.75x, was 1.13x), 25 digits ~640 -> 197 ns (0.86x, a new corpus). Results are unchanged:
  every row is checked against `strtod` in the same run, and 60 million generated inputs - random
  significands and exponents, `%.15g`-`%.40g` of random doubles, integers above 2^53, subnormal
  and overflow edges - matched `strtod` bit for bit, with and without 128-bit integers. The
  cached powers come from `scripts/generate_float_decimal_tables.py`, which checks its exponent
  estimate against exact integer arithmetic.
- **The Eisel-Lemire float-parsing fast path is used on 32-bit targets too (B-042).** It was
  compiled only where the compiler has `unsigned __int128`, although the code needs none - it
  goes through the portable 64x64 multiply. Without it a 32-bit target sent every decimal past
  the Clinger path to the exact big-integer path. Measured with 128-bit integers disabled on
  x86-64 (`test_bench_float_host`, release): 16-digit parsing 287 -> 183 ns, 17-digit 473 -> 222 ns;
  the results are checked against the host `strtod` in the same run, and the Windows i686 run
  passes the differential corpora and expects the fast path in `test_unit_float_parse_api`.
- **MSVC and clang-cl are not supported (owner decision; possibly later).** Their C23 support is
  incomplete. The manual used to say recent MSVC worked, which was never verified; it now names
  what is: GCC 13+, Clang 16+, and on Windows mingw-w64 GCC (x86-64 and i686).

### Fixed

- **Windows: `proven_fs_remove` deletes an empty directory,** as POSIX `remove()` does. It called
  `DeleteFileW` only, which refuses a directory, and reported PERMISSION.
- **Windows: `proven_fs_pread` and `proven_fs_pwrite` no longer move the file position.** A
  positioned `ReadFile`/`WriteFile` on a synchronous handle leaves the pointer after the bytes;
  the position is now restored.
- **Windows: positioned calls on a pipe are UNSUPPORTED.** `proven_fs_seek`, `pread` and `pwrite`
  used `SetFilePointerEx` / an OVERLAPPED offset on a pipe, which Windows does not support, and
  `proven_sysio_scan_chunk` therefore accepted a pipe it must refuse. The handle type is now
  checked first (`FILE_TYPE_DISK`), matching POSIX `ESPIPE`.
- **Windows: the end of a pipe is EOF.** `ReadFile` reports a closed writer as `ERROR_BROKEN_PIPE`,
  which came back as `PROVEN_ERR_IO` - so `producer | program` ended in an error. Both read paths
  now map it to `PROVEN_ERR_EOF`, as `read(2)` returning 0 does.
- **Tests and examples that assumed POSIX or a 64-bit target.** Permission checks compare with the
  mode read back after `chmod` (Windows keeps only the owner-write bit); the durable-write example
  accepts `sync_dir`'s documented UNSUPPORTED on Windows; `test_unit_u128_mul` and
  `test_unit_float_bigint_divmod` have references without `__int128`; a float comparison
  uses a stored `double`, not a literal that x87 evaluates in long double; a fixture no longer
  needs a `build/` directory.
- **`scripts/release.sh` builds a release's PDFs with one date.** The site is built at the release
  commit and again by `--publish` at the site commit; both now take the date of the commit that
  last set the version, so the uploaded PDFs equal the committed ones without a re-publish.

## [0.3.0] - 2026-09-29

A MINOR release: nothing public removed, one build profile added, and one profile's behaviour
changed on purpose. `./nob release` now defines `NDEBUG`, so pool and map misuse checks are out
of release builds (pool teardown was quadratic with them), and the new `./nob hardened` keeps them
in an optimised build (B-036). `find_last` makes the forward search's choices, and its quadratic
tail is gone (B-024). The freestanding runtime contract is stated and link-proven (B-034). `./nob
cross` reports every target and cannot skip the mandatory ones (B-035). Benchmarks share one row
format and back the published numbers (B-037, B-038). The build rebuilds exactly what a header
change touched, and `./nob clean` removes the selected build root safely (B-036). English public
text is ASCII, and a gate keeps it that way.

### Added

- **One benchmark row format, and the benchmarks behind the published numbers (B-037, B-038).**
  `tests/proven_bench.h`: warmup, five samples on a monotonic clock, median, spread, raw samples,
  checksum, compiler and profile on one line; every registered benchmark uses it. New
  `tests/test_bench_float_host.c` (the float-vs-glibc comparison, now checked in, with accuracy
  asserted in the same run) and `tests/test_bench_job.c` (idle CPU for 1-32 workers, idle / burst
  / saturated wake latency, throughput). Raw results and a claim-to-row map in
  the maintainers' benchmark records, with the job system's latency budget.

### Changed

- **The build rebuilds exactly what a change touched (B-036).** Objects and test executables are
  built with compiler dependency files (`-MMD`); the cache key is the exact compile or link command
  plus the contents of every file the dependency file names. Editing `include/proven/job.h` now
  recompiles `job.c` alone (1 of 36 objects; the tests relink because they link every object), and
  editing `manual/examples/example.h` relinks the 92 examples that include it and nothing else -
  before, any header edit rebuilt everything. A missing dependency file means a rebuild, never a
  stale cache hit. The test cache hash is now taken from the exact link command (it used to be a
  hand-kept copy that differed from it), and `-ldl` is linked only into the test that interposes
  libc with `dlsym(RTLD_NEXT, ...)` instead of every POSIX test (B-035). The first build after
  updating rebuilds everything once.
- **`./nob clean` removes the selected build root, safely (B-036).** It honours `-build-root` and
  `PROVEN_BUILD_ROOT` instead of always running `rm -rf build` / `rmdir /s /q build` through the
  shell, deletes without following symlinks or junctions, refuses `.`, `/`, any `..` component
  and unusual characters, and removes a root other than the default `build` only when it carries
  the `.proven-build-root` marker nob now writes into every build root it creates. Compatibility
  note: a custom build root created by an older `nob` has no marker, so `clean` refuses it once
  with a hint; remove it by hand or build into it again first. As for building, a root with a
  drive letter or backslashes (`C:\...`) is refused; on Windows use a relative root. The Windows
  deletion path is compiled with mingw-w64 (x86-64, i686) but not yet run on Windows.
- **The job system's wake-latency budget states its condition (B-041).** The Windows idle-wake p99
  of ~8.9 ms was traced with `b041-wake-probe.c`: a bare OS semaphore shows the same tail
  whenever CPUs are scarce (the 2-vCPU VM; Linux pinned to 2 CPUs), and neither shows it on a
  quiet 16-CPU host. The job system adds ~1 us at the median. No library change; the budget in
  the job budget in the maintainers' benchmark records now says it assumes free CPUs, and `test_bench_job` prints the
  host's logical CPU count.
- **`./nob release` defines `NDEBUG`; new `./nob hardened` keeps the checks (B-036).**
  Compatibility note: a release build no longer traps a pool double free or a foreign pointer, or
  the map's key-overlap misuse - those checks are for debug and hardened builds. They made pool
  teardown quadratic: 20,000 frees took 59.6 ms with the check, 0.05 ms without
  (`b036-pool-teardown-benchmark.c`). Build with `hardened` (`-O2 -DNDEBUG
  -DPROVEN_HARDENED=1`) to keep them in an optimised build, and use `alloc_check.h` in tests.
  Every build now logs its safety profile.
- **Published float speed claims follow the checked-in benchmark.** Re-measured: parsing is
  faster than glibc on short numbers, level at ~16 digits, ~1.1x slower at 17; shortest formatting
  ~3.6x faster than `%.17g`; `%f`/`%e` faster at every magnitude measured - the June claim that
  they were 3-5x slower at extreme magnitudes did not reproduce. README (both), the float doc and
  `primitives-benchmark.md` updated.
- **English public text is ASCII, and stays so (B-036).** README.md, TEST.md, CHANGELOG.md, the
  English manual and examples, and all C sources and build files were normalised (em dashes,
  section signs, arrows and the like; 48 files), with the Markdown anchors of changed headings
  updated. `scripts/ascii_policy.py check`, run by `project-check`, fails on any new non-ASCII byte
  in that scope; Hangul is exempt, and the Korean mirrors are out of scope.
- **`./nob cross` reports every target and cannot skip the ones a release needs (B-035).** Each
  target ends PASS, FAIL or SKIP with a reason, a failure no longer stops the other targets, and a
  summary is printed. Skipping `native-gcc-hosted`, `native-clang-hosted`, `windows-x86_64-winapi`
  or `windows-i686-winapi` fails the run; before, a run that skipped nine of eleven targets
  finished green.
- **The freestanding runtime contract is explicit and linked (B-034).** A freestanding build needs
  `memcpy`, `memmove`, `memset`, `memcmp` and the compiler support library, nothing else - stated
  in the freestanding guide and proven by a new `./nob cross` stage that links every freestanding
  object with a program supplying only those four (`-nostdlib -nostartfiles -static -lgcc`) for
  Cortex-M4 and RISC-V. `float_format.c` no longer calls `strlen`, which was the one dependency
  outside that set.
- **`proven_u8str_view_find_last` makes the forward search's choices (B-024).** The same entropy
  sample; an anchored backward scan over a new portable `proven_sys_mem_rchr` on ordinary input;
  backward Shift-Or (<= 64 bytes) or a new reverse Two-Way (> 64) on low-entropy input. Measured
  with `b024-find-last-benchmark.c`: about 5x faster on ordinary text for 2-64 byte needles
  (0.30 -> 0.055 ns/byte), and the long-needle quadratic tail is gone (a 256-byte needle on a dense
  run: 1,994 -> 0.002 ns/byte). Long needles on ordinary text are slower (0.022 -> 0.055), the price
  of a portable backward scan. Results unchanged: the oracle agrees on 120,000 cases.


### Fixed

- **`tests/test_regression_fs_perms_and_types` builds with clang.** It passed `_Atomic int`
  objects to the GCC `__atomic_*_n` builtins, which clang rejects; it now uses `<stdatomic.h>`
  `atomic_load_explicit` / `atomic_store_explicit`. The full hosted suite passes under clang.
## [0.2.0] - 2026-09-28

A MINOR release: new public API, nothing removed. UTF-16 text gets a way in and out and UTF-8
shows correctly on a Windows console (B-039); the view vocabulary - split, trim, affixes,
find_last, contains, ordering (RFC-0005, B-018 to B-022); an allocator wrapper that catches the
wrong allocator at the call (B-040); Windows symlinks and the 4 GiB entropy boundary measured and
fixed (B-033); reproducible manual PDFs. Existing behaviour changes only where it was wrong: on a
Windows console, for Windows symlinks, and in `proven_time_u16_fmt` with non-ASCII locales.

### Added

- **`utf.h`: strict UTF-8 <-> UTF-16 transcoding.** Measuring (`proven_utf8_to_utf16_size`,
  `proven_utf16_to_utf8_size`), fixed-capacity all-or-nothing (`proven_utf8_to_utf16`,
  `proven_utf16_to_utf8`), partial for text read in pieces (`proven_utf8_to_utf16_partial`,
  `proven_utf16_to_utf8_partial`, reporting `proven_utf_step_t`), and growable all-or-nothing
  (`proven_utf8_append_to_u16str`, `proven_utf16_append_to_u8str`). Malformed input is always
  `PROVEN_ERR_INVALID_ENCODING` - overlongs, encoded surrogates, values above U+10FFFF, stray
  continuations, unpaired surrogates - and nothing is repaired. Input cut mid-character is
  `PROVEN_ERR_NEED_MORE` in the partial forms, malformed in the whole forms.
- **u16 text through the formatter.** `proven_arg_u16`, and `PROVEN_ARG` on a
  `proven_u16str_view_t`, render UTF-8 into every formatter sink: `proven_println`,
  `proven_eprintln`, `proven_fprintln` into any writer, `proven_u8str_append_fmt*`. Width counts
  UTF-8 bytes as for a u8 view; an unpaired surrogate fails the format.
- **u16 text through writers and readers** (`stream.h`). `proven_writer_write_u16` writes UTF-8,
  UTF-16LE or UTF-16BE (`proven_text_encoding_t`), validated before anything is written;
  `proven_writer_write_bom` writes a byte order mark only on request. `proven_u16_reader_t`
  (`proven_u16_reader_init`, `_read_line`, `_read`) decodes any of the three encodings from any
  reader into a caller-owned buffer of code units, with `PROVEN_TEXT_AUTO` choosing by BOM,
  carrying a character split across reads, and keeping the byte line reader's newline, full-buffer
  and last-line rules.
- **sysio u16 line input**: `proven_sysio_u16_lines_open`, `proven_sysio_stdin_u16_lines`,
  `proven_sysio_read_u16_line`, with `proven_sysio_u16_lines_t`. `proven_result_u16str_view_t` in
  `u16str.h`.
- **PAL**: `proven_sys_io_is_console`, `proven_sys_io_console_write_u16`,
  `proven_sys_io_console_read_u16` (Windows; POSIX answers "not a console" / unsupported).
- Manual: chapter 3 "Converting between UTF-8 and UTF-16", chapter 5 "UTF-16 text in and out,
  and the Windows console", both editions, with runnable examples `ex_03_utf` and `ex_05_u16_io`.
- `b039-console-check.c` and `build-b039-check.sh`: a native Windows check that
  makes its own console in code page 949 and verifies output by reading the screen buffer back
  and input by injecting key events.

- **`alloc_check.h`: an allocator that knows its own blocks (B-040).** `proven_alloc_check_wrap`
  puts a checker in front of any allocator and records the blocks it hands out in caller-supplied
  memory; a foreign free, a double free, a realloc of a foreign block or with the wrong old size or
  alignment, and an allocation past the record are refused with `proven_panic` at the call, and the
  refused pointer never reaches the inner allocator. `proven_alloc_checked` wraps only where
  `PROVEN_ALLOC_CHECK` is defined (before the first proven header, e.g. `-D`) and is otherwise the
  identity - it is a testing and debugging tool, and the lookup is linear. `proven_alloc_check_owns`,
  `proven_alloc_check_live` (a leak check). Tests `test_unit_alloc_check`, `test_unit_alloc_check_on`;
  manual chapter 2 section 7 with `ex_02_alloc_check`, both editions.
- **The view vocabulary (RFC-0005; B-018 to B-022).** In `u8str.h`, all pure and non-allocating,
  ill-formed views treated as empty, every empty result `{NULL, 0}`:
  `proven_u8str_view_split` / `_split_next` with `proven_u8str_view_split_t` (n separators yield
  n + 1 fields; an empty separator yields the input once; the iterator is copyable);
  `proven_u8str_view_trim`, `_trim_start`, `_trim_end` (exactly six ASCII whitespace bytes);
  `proven_u8str_view_remove_prefix` / `_remove_suffix` (unchanged when absent);
  `proven_u8str_view_find_last` (last start position, overlaps counted; size for an empty needle;
  byte scan / backward Shift-Or / repeated forward search by needle length) and
  `proven_u8str_view_contains`; `proven_u8str_view_cmp` / `_cmp_ptr` (bytewise unsigned, prefix
  first, sign only); `proven_u8str_view_is_well_formed`. Tests `test_unit_u8str_view_cmp`,
  `test_unit_u8str_view_ops`, `test_unit_u8str_split`, `test_regression_split_empty_sep`,
  `test_differential_find_last_oracle` (60,000 cases; planted defects caught). Manual chapter 3
  section 1 in both editions with `ex_03_view_ops`. The RFC-0004 benchmark now measures the
  shipped iterator: 18.1 ns/field against 16.5 for a correct hand-rolled loop (median of three).

### Changed

- **On a Windows console, sysio writes and reads UTF-16.** `proven_print`/`proven_eprint`, the
  stdout/stderr writers, the stdin reader, `proven_sysio_*_buffered`, the u8 and u16 line
  readers and `proven_sysio_scanner_t` detect a console once (`GetConsoleMode`) and use
  `WriteConsoleW`/`ReadConsoleW`, converting at the edge. Before, UTF-8 was handed to the
  console with `WriteFile` and shown in the console's code page - mojibake under 949 unless
  `chcp 65001` had been run - and console input came back in that code page. The console's code
  page is not changed. Malformed UTF-8 sent to a console is refused after the valid part; a
  character split across buffered flushes is carried in the state struct; Ctrl+Z at the start of
  a console line is end of input. Files, pipes and redirected streams stay byte-exact; POSIX is
  unchanged. `proven_writer_from_file` on a console handle stays byte-exact, as documented.
- **The allocator pairing of owned strings is now stated as a warning** (B-023, owner decision
  2026-09-28): `u8str.h`/`u16str.h` and manual chapter 3 say that the string does not remember its
  allocator and nothing checks it, with a counter-example. No field was added; an allocator-side
  ownership check is proposed as B-040.
- `proven_sysio_std_t` gains `console` and `carry` (`proven_sysio_carry_t`);
  `proven_sysio_scanner_t` gains the same two fields. Layout change for code that declares them.

- **The manual PDFs are reproducible.** `scripts/build-site.sh` sets `SOURCE_DATE_EPOCH` from the
  commit being built (a caller's own value wins), so the same commit gives byte-identical PDFs -
  two full builds matched by SHA-256 for both editions; before, they matched only in size.
  `scripts/release.sh` now compares an existing release asset with the built one by SHA-256
  (GitHub's asset digest, or the downloaded asset), not by size.

### Fixed

- **Code review of the unreleased work (2026-09-28), ten findings:**
  - A buffered writer's automatic drain flushed the inner writer, and on a Windows console that
    flush ended the text: valid UTF-8 split at a buffer boundary came back INVALID_ENCODING with
    bytes lost. Drains no longer flush the inner writer, and the console writer's flush keeps an
    open character for the next write. Reproduced on the Win11 VM before (FAIL) and fixed after
    (win64/win32 18/18).
  - A non-NULL empty view passed through `remove_prefix`, `remove_suffix` and `split` as `{p, 0}`;
    every empty result is now `{NULL, 0}` as documented.
  - The Windows symlink kind is decided from a path normalised before any `\\?\` prefix.
    Defensive: the long-path case the review predicted did not fail on Windows 11 before the fix.
  - `proven_u16_reader_t` stages 1 KiB with a cursor: about one source read per KiB instead of
    one per 64 bytes.
  - `utf.h`'s append functions grow once and convert in place (no chunk copy, no rollback).
  - One overlap rule (`proven_range_overlaps`) for u16 input in `utf.h` and the formatter; the
    formatter used to accept a view running into its output from below.
  - One padding rule (`spec_padding`) for plain, custom and UTF-16 fields.
  - `build-b033-check.sh` prints its report and cleans up when the check fails; `release.sh`
    never deletes an asset because a digest download failed.
  - New comments are ASCII.
- **Windows symlinks (B-033).** `proven_fs_symlink` created a link to a directory as a file
  link, which cannot be listed or entered, and made every relative target absolute against the
  current directory (`sub/rel -> t` pointed at `./t`), because the target went through the
  helper that calls `GetFullPathNameW`. The target is now stored as written (with `/` as `\`),
  the directory flag follows the target as the link resolves it, older Windows without
  `ALLOW_UNPRIVILEGED_CREATE` is retried, and failures are `PROVEN_ERR_PERMISSION` or
  `PROVEN_ERR_NOT_FOUND` where they can be told apart (POSIX too), not always `PROVEN_ERR_IO`.
  Measured on the Win11 VM before (7 of 12 failed) and after (win64 12/12, win32 11/11) with
  `b033-windows-check.c`, which also filled a 4 GiB + 4 KiB entropy request across the
  32-bit count boundary.
- **`proven_time_u16_fmt` widened each UTF-8 byte into a code unit.** A caller-supplied locale
  with non-ASCII names produced three meaningless units per Hangul syllable; it now transcodes.
  Reproduced red first in `tests/test_unit_time_fmt_u16_parity`.

### Verification

- New tests: `test_unit_utf` (every scalar value; UTF-8 validity against an independent
  formulation over every 1-3 byte input; planted defects caught), `test_unit_stream_u16`,
  `test_unit_sysio_console` (a fake console at every split offset and read size). Debug build:
  209 executables. Windows 11 VM, 2026-09-27: `b039-check-win64.exe` and `-win32.exe` 17/17
  each - console output under code page 949, injected console input, pipes and files. `./nob
  cross` on arch-dev: all 11 targets. Not measured: console input typed through an IME by a
  person; a legacy (pre-Windows 10) console host.

## [0.1.1] - 2026-09-21

A PATCH release: the tutorial gains three lessons, and the hand build the manual prints works
on GCC 14 with glibc. No public API changes.

### Added

- **Tutorial lessons 7-9** (`manual/manual-t-tutorial.md` and the Korean edition): memory freed
  all at once (`proven_arena_reset` in a per-round loop, and `PROVEN_ERR_NOMEM` when the arena
  is too small), a container that keeps its allocator (`PROVEN_ARRAY_*` growing past its
  starting capacity), and failures from outside the program (a whole-file write and read, then
  `PROVEN_ERR_NOT_FOUND` for the removed file). Lesson 5 already pointed at lesson 7 for the
  arena reset; it now exists. Each lesson is a runnable program in both example trees
  (`tut_07_arena`, `tut_08_containers`, `tut_09_files`), so the full run is 84 manual examples
  and 202 executables.

### Fixed

- **The hand build the manual prints now compiles on GCC 14 with glibc.** The tutorial and
  Chapter 0 give `cc -std=c23 -Iinclude your_program.c src/proven/*.c platform/*.c` with no
  `-D` flags. Under a strict `-std`, glibc hides the POSIX declarations the PAL uses
  (`pread`, `pwrite`, `ftruncate`, `clock_gettime`, `nanosleep`, `O_CLOEXEC`), and GCC 14
  treats an implicit declaration as an error, so `proven_sys_io.c`, `proven_sys_random.c`
  and `proven_sys_time.c` failed. Nothing here noticed because `nob.c` passes
  `-D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L` itself. Every PAL source now requests them
  before its first include, as `proven_sys_fs.c` already did; `-D` flags given on the
  command line still win. `tests/test_portability_source_contracts` checks all eight.

## [0.1.0] - 2026-09-11

The RFC-0008 release: six security and boundary defects fixed, a rule for protected
destinations, errors a caller can act on, and native Windows verified on 64 and 32 bit.
MINOR, not PATCH, because behaviour changes: an atomic write, copy or rename over a
read-only destination is now refused, and several failures that were `PROVEN_ERR_IO` now
name themselves. `v0.0.1` was set on 2026-09-04 and tagged only now, at its own commit; it
was never published as a GitHub release.

### Changed

- **Windows: an atomic write replaces a file someone is reading, as on POSIX** (RFC-0008
  Decision 2, option (b), the owner's choice). The rename now tries the POSIX-semantics
  rename first (`SetFileInformationByHandle` with `FileRenameInfoEx`,
  REPLACE_IF_EXISTS | POSIX_SEMANTICS, Windows 10 1809+): a reader that allowed delete
  sharing - which `proven_fs_open` does - no longer blocks the write, and its open handle
  keeps the old bytes. Where Windows or the volume answers "unsupported" (older Windows,
  FAT/exFAT, many network shares) it falls back to `MoveFileExW`, and there the write is
  refused with `PROVEN_ERR_BUSY` as before. A reader that did NOT allow delete sharing
  blocks it on every Windows: BUSY. Verified on the Windows 11 VM, x86-64 and i686, plus a
  test build that forces the fallback: 41 checks each, none failed. On FAT32 and exFAT
  disks attached to the VM the POSIX rename answers `ERROR_INVALID_PARAMETER`, the
  fallback runs, and all three builds pass there too (nine runs in all). The same holds on
  a Windows SMB network drive (a share on the VM mapped back to it): INVALID_PARAMETER,
  fallback, 41 checks each for all three builds. Pre-1809 Windows and a Samba server were
  not available to run on.

### Fixed

- **Windows: a replacement blocked by a file in use now says BUSY, not PERMISSION.** Found by
  the first run on the Windows 11 test VM (2026-09-11): `MoveFileExW` answers
  `ERROR_ACCESS_DENIED` both for a read-only destination and for one another process holds
  open - with any sharing mode, delete sharing included - and never a sharing violation. The
  platform layer mapped that straight to "denied", so an atomic write over a file someone was
  merely reading told the caller the file was protected. The Windows rename now asks the file
  after a refusal (read-only attribute, then an open for DELETE) and answers
  `PROVEN_ERR_BUSY` for the in-use case. The branch that expected a sharing violation from
  `MoveFileExW` never fired; it is kept but documented as such.
- **Windows: a failed path conversion in rename no longer reports success.** The allocation
  failure path returned `false`, which is 0, which is `PROVEN_SYS_FS_RENAME_OK`.
- Verified on the VM, **x86-64 and i686**, gcc 16.2 mingw static builds: 38 checks each, none
  failed. 32-bit Windows is now confirmed rather than explained.
- **The job-system deadlock fix now has a Windows run.** `tests/test_regression_job_permit_starvation`
  was proven on the POSIX semaphore path only; built statically for x86-64 and i686 and run on
  the Windows 11 test VM (the `CreateSemaphoreW` path), it passes on both.

### Security

- **A staging file is now created private, not narrowed afterwards** (RFC-0008 H-002).
  Replacing a 0600 file with `proven_fs_write_file_atomic` or `proven_fs_write_file_durable`
  wrote the new contents into a `.pvtmpNN` sibling that was *created* with `0666 & ~umask`
  and narrowed a moment later. A `chmod` does not reach a descriptor another local user
  opened during that moment: that descriptor stays open, stays readable, and then reads the
  private payload. The staging file is now created owner-only by the creating call itself,
  and the target's mode is applied through the open handle rather than by re-resolving the
  staging name. A new destination of `proven_fs_copy` is created the same way. The process
  umask is not touched - it is shared mutable state.
- **A failed metadata lookup no longer reads as "no such file"** (RFC-0008 H-002).
  `internal_write_file_atomic` treated any `stat` failure as a missing target and carried
  on with default permissions. It now stops before creating anything unless the target is
  genuinely absent. The platform layer gained `proven_sys_fs_stat_checked`, which
  distinguishes the two; the public `proven_fs_stat` is unchanged and still answers
  `PROVEN_ERR_IO` for both.

- **Encoding sizes are computed with checked arithmetic** (RFC-0008 H-001).
  `proven_hex_encoded_size`, `proven_base64_encoded_size` and `proven_base64_decoded_size`
  multiplied and added in `proven_size_t` and wrapped at the top of the range - all three
  answered 0 for the inputs where they should have said "that does not fit", and 0 passes
  every capacity check there is. The encoders repeated the same arithmetic internally, so
  fixing the helpers alone would not have protected them: a wrapped `need` passed
  `need > out_cap` and the loop then wrote past the caller's buffer.

- **A failed atomic write no longer leaves its staging file behind on Windows** (RFC-0008
  H-005 follow-up, found by the first native run on 2026-09-10). The staging file carries
  the target's mode; when that target is read-only, the mode is the READONLY attribute, and
  Windows will not delete a read-only file - so the cleanup after a refused replacement
  failed silently and the debris stayed. Owner-write is now held back until the payload is
  written (it is not a read permission, so nothing about confidentiality changes), the exact
  target mode goes on before the rename that publishes the file, and the cleanup path
  restores write permission before removing. Found by running the code, not by reading it, and
  confirmed by a second native run on the same machine: 31 checks, none failed.

- **Windows: an atomic write can replace a file that already exists** (RFC-0008 H-005,
  first recorded as RFC-0007 C-001). `proven_sys_fs_rename` used `MoveFileW`, which fails
  outright when the destination exists - and both whole-file atomic writes rename a staging
  file over their target, so on Windows the first write to a name succeeded and every write
  after it failed. Now `MoveFileExW` with `MOVEFILE_REPLACE_EXISTING`, without
  `MOVEFILE_COPY_ALLOWED` (a cross-volume copy-and-delete is not atomic) and without
  deleting the destination first (that opens an interval in which the name does not exist).
  Implemented and cross-compiled for both Windows targets; **not run natively**, so the
  behaviour against a read-only destination, ACLs, sharing modes and symlinks has no result.
- **Windows: every requested entropy byte is actually requested** (RFC-0008 H-006, first
  recorded as RFC-0007 V-003). `proven_sys_random_bytes` cast its `size_t` length once to
  the `ULONG` that `BCryptGenRandom` takes. On 64-bit Windows a length above `ULONG_MAX`
  narrowed silently - a request for exactly 2^32 bytes asked the OS for **zero** - and the
  success of that short request was returned as success for the whole buffer, so a caller
  read bytes nothing had written as fresh entropy. The request is now made in chunks the
  backend accepts, the pointer advances only after the OS reports success, and a failed
  chunk fails the whole call; there is no fallback to a PRNG. Failure may leave a filled
  prefix, which the boolean API cannot report, so a caller must discard the whole buffer.
  Implemented and cross-compiled; **not run natively**.

- **A protected destination is refused, by every whole-file replacement** (RFC-0008
  follow-up; the owner's decision, 2026-09-10). `proven_fs_write_file`,
  `proven_fs_write_file_atomic`, `proven_fs_write_file_durable` and `proven_fs_copy` now
  return `PROVEN_ERR_PERMISSION` when the destination's owner-write bit is clear, and leave
  the file exactly as it was. That bit is where both platforms record "do not write this
  file": mode `0200` on POSIX, the READONLY attribute on Windows.

  It had been three answers to one question on ONE platform, measured: `write_file` refused
  (it opens the destination for writing), `write_file_atomic` succeeded (`rename` asks the
  DIRECTORY for permission, so the file's mode was never consulted), and `copy` succeeded
  **and left a 0444 file as 0664** - a protection the caller had set, gone, with nothing
  saying so. The Windows/POSIX divergence RFC-0008 recorded was the fourth face of the same
  unresolved question, not a portability wart.

  **This is a behaviour change.** Code that replaced a read-only file through
  `write_file_atomic`, `write_file_durable` or `copy` now gets `PROVEN_ERR_PERMISSION`; the
  caller lifts the mark first, which is one line and visible. In particular the backup loop
  in `tests/test_regression_fs_perms_and_types` - copying a read-only source onto the same
  destination twice - now fails on the second run. That behaviour was deliberately added
  once, and is deliberately reversed here: the failure it produced then was
  `PROVEN_ERR_IO`, which a caller cannot act on, and the cure was stripping the
  destination's protection without saying so. It is not a security boundary: the mode is
  read before the work and acted on after it, and anyone who can `chmod` can lift the mark.

### Changed

- **`proven_fs_rename` obeys the protected-destination rule, and `proven_fs_remove` does
  not.** An audit of every public door against a `0444` file found two that did not follow
  the rule the rest do. `proven_fs_rename` replaced the protected file outright - contents
  and mode both - and it is what the atomic write is built on, so a caller refused by
  `proven_fs_write_file_atomic` got the result from `proven_fs_rename` instead. It refuses
  now. `proven_fs_remove` still deletes: a name is removed from a directory, and POSIX has
  never let the file's own mode have a say in that; refusing there would break ordinary
  cleanup of read-only files for a rule about writing. Windows does refuse it, and that
  difference is now reported as `PROVEN_ERR_PERMISSION` instead of hidden behind an I/O
  error. `tests/test_contract_protected_destination` checks every door one by one, so a
  door added to the public API without one is a build failure rather than a discovery.

- **`proven_fs_open`, `proven_fs_rename` and `proven_fs_remove` say WHICH failure it was.**
  `PROVEN_ERR_NOT_FOUND` when the name is not there, `PROVEN_ERR_PERMISSION` when the caller
  may not, `PROVEN_ERR_BUSY` when something else holds it; everything else stays
  `PROVEN_ERR_IO`. They used to answer `PROVEN_ERR_IO` for all of it, and one code for
  "ask the user", "retry" and "give up" is a code a caller cannot act on. The platform layer
  gained `proven_sys_fs_open_checked` and `proven_sys_fs_rename_checked` to carry the
  distinction, and `proven_sys_fs_remove_checked` with them; the boolean wrappers remain.

### Fixed

- **A durable write syncs the directory the file is actually in** (RFC-0008 H-003).
  `internal_parent_dir` treated `/` and `\` as separators on every platform. On POSIX a
  backslash is an ordinary character in a filename, so a durable write to `d/a\b` - one
  file called `a\b` inside `d` - tried to sync `d/a`. When that name does not exist the
  call returned an I/O error *after* the rename had already published the new contents;
  when it happened to be a directory, the wrong directory was synced and the call reported
  a durability it had not achieved. The separator rule is now the platform's own, and the
  same rule measures the basename the staging name is derived from - a long name full of
  backslashes used to be measured as a short one, so the staging name was never trimmed to
  fit. `proven_fs_is_absolute` is unchanged: it classifies a path that may have come from
  elsewhere rather than resolving one here, which is a different question.

- **The job queue no longer compares positions with a signed subtraction** (RFC-0008 H-004).
  `proven_job_submit` and `proven_job_execute_one` computed
  `(proven_ptrdiff_t)seq - (proven_ptrdiff_t)pos`. The queue's counters run forward for
  ever and wrap; only their distance is small. At the sign boundary those two casts can
  produce `PTRDIFF_MAX` and `PTRDIFF_MIN`, and subtracting them is signed overflow -
  undefined behaviour, reached by a legitimately full queue with no concurrency involved.
  The distance is now taken in the unsigned counter type, where wrapping is defined and is
  the modular arithmetic the algorithm wants, through one shared helper used by both sides.
  Memory ordering, admission, wake permits and drain behaviour are untouched.

### Changed

- **A job queue capacity at or past half the counter range is refused** (RFC-0008 H-004).
  `proven_job_system_init` answers `PROVEN_ERR_INVALID_ARG` before it allocates anything.
  Past that limit "ahead" and "behind" stop being distinguishable, so it is a correctness
  condition rather than a resource one. No reachable capacity is affected.
- **The encoded-size helpers answer `PROVEN_SIZE_MAX` for a size that cannot be
  represented** (RFC-0008 H-001). They return a size and have nowhere to put an error. A
  valid hex output is always even and a valid padded Base64 output is always a multiple of
  four, so neither can be `PROVEN_SIZE_MAX` by accident; zero was not usable as the
  sentinel because zero is the honest answer for empty input. `proven_base64_decoded_size`
  needs no sentinel - its largest value fits - and now reaches it without wrapping on the
  way. The encoders make the same judgement independently and answer the new
  `PROVEN_ERR_OVERFLOW`, which is a different answer from `PROVEN_ERR_OUT_OF_BOUNDS`: the
  size does not exist, rather than the buffer being smaller than it. Nothing is read or
  written on either refusal.
- Unchanged on purpose: a brand-new atomic target still gets `0666 & ~umask`. Restrictive
  creation carries an existing target's mode across; it is not a new default-permissions
  policy, which would be an owner decision.
- `tests/test_docs_version_sync` skips an `## [Unreleased]` section when it looks for the
  newest released entry. The gate and the maintainers' operations notes had been asking for
  opposite things.

## [0.0.1] - 2026-09-04

### Changed

- **Semantic versioning, from v0.0.1.** Releases were numbered by date
  (`v26.09.04a`); they are now `MAJOR.MINOR.PATCH`, and the numbering restarts at
  v0.0.1 with the library as it is today. `include/proven/version.h` gains
  `PROVEN_VERSION_MAJOR`, `PROVEN_VERSION_MINOR` and `PROVEN_VERSION_PATCH`, and
  `PROVEN_VERSION_ENCODE(major, minor, patch)` for `#if` comparisons;
  `PROVEN_VERSION_NUM` is now that encoding of the three numbers, and
  `PROVEN_VERSION_SUFFIX` is gone. The `xcv_` alias layer follows.
- **Breaking for one kind of caller:** a comparison such as
  `#if PROVEN_VERSION_NUM >= 260720` is wrong on every release from here on,
  because the number restarted. Rewrite it as
  `#if PROVEN_VERSION_NUM >= PROVEN_VERSION_ENCODE(0, 0, 1)`.
- The version gate (`test_docs_version_sync`) now also checks that the string
  agrees with the three numbers, and reads the changelog's `[x.y.z]` heading;
  `scripts/release.sh` takes the release notes from that heading. The rules in
  `CHECKLIST.md`, `AGENTS.md`, `CONTEXT.md`, `DOCUMENTING.md` and `TEST.md`
  say the same.

## [2026-09-04] - proven_c_lib-v26.09.04a

### Changed

- **The manual's front page is the contents and the copyright, nothing else.**
  Each edition's index used to be the spine - intent, build model, global
  contracts, the ownership matrix, behaviour classes, header map, platform
  support - with the table of contents underneath. Now, like the book, the
  index is the full contents (every chapter and every section) followed by the
  copyright, and the up-arrow button in every chapter lands there. The spine moved
  into Chapter 0 as section 6-section 15, after the plain-language sections that always
  referred to it as "the formal versions"; appendices B, C and D sit side by
  side. Chapter 0's glossary, libc map and closing section renumber to 13, 15
  and 16, and every link to the old anchors follows. Chapter 0 joins the
  code-block gate in `nob.c` so the five blocks that moved stay checked.
- **`docs/index.html`, the landing page above both editions, carries the full
  contents of both** - every chapter and every section, linked into the
  edition - instead of two bare language links. `scripts/site_root.py` writes
  it from the contents each edition's build leaves behind; the link checker
  follows its links and the web-font subset includes its characters.

## [2026-09-03] - proven_c_lib-v26.09.03a

### Added

- **A tutorial track for readers who have just finished one C book.**
  `manual/manual-t-tutorial.md` and `manual-ko/manual-t-tutorial-ko.md` teach the
  library in six short programs, each introducing exactly one idea - printing,
  views, errors, results, allocators - and ending with the Chapter 0 greeting
  program read line by line. Chapter 0 shows that program on its first page and
  it carries five new ideas at once; the tutorial hands them over one at a time.
  All six are real programs the build compiles and runs.
- **`scripts/check-example-parity.py`** - the two example trees may differ in
  their comments and in nothing else. It strips comments and string bodies and
  compares what is left, and `scripts/project-check.sh` runs it.

### Changed

- **The manual's examples are now two trees, one per language.**
  `manual/examples/en/` is quoted by the English chapters and `manual/examples/ko/`
  by the Korean ones, so a reader of the Korean manual is not made to read English
  comments to follow the code the Korean prose is explaining. **All 39 programs are
  translated**: roughly 1,400 lines of comments, with the code identical in both
  trees - `scripts/check-example-parity.py` proves that mechanically, and
  `./nob build` compiles and runs both trees (78 example executables where there
  were 33).
- **The web edition carries its table of contents in one place.** The per-chapter
  left sidebar is gone; the index page now lists every chapter *and* every section
  within it. Jumping about inside a chapter is what the panel at the top is for.
- `tests/test_docs_manual_examples.c` reads the chapter list from the manual
  directories instead of a hand-written array. Six examples had become invisible to
  it because a chapter added later was never added to that array.
- The same gate's quoted-example cap was 64 and silently dropped everything past it;
  it is now 512 and overflowing fails the test. A cap that truncates in silence turns
  a gate into decoration.

### Fixed

- `.gitattributes` marks `*.pdf` and `*.zip` binary. Regenerating the site made
  `git diff --check` - and therefore `scripts/project-check.sh` - fail on the
  published PDFs.

## [2026-09-02] - proven_c_lib-v26.09.03a

### Fixed

- **The job system deadlocked under load, and `proven_job_system_destroy`
  never returned.** A permit on the workers' semaphore meant "take exactly one
  job", which is sound only if a woken worker can always find the job its permit
  announced - and it cannot. The queue hands out its slots in order, so a
  producer that has claimed slot *n* and not yet published it hides slot *n+1*
  from every consumer. The worker woken for *n+1* reads an empty queue, spends
  the permit, and parks; slot *n* is published a moment later with no permit
  left to announce it.

  Lose enough of those and the queue stops draining. Because it never empties,
  no worker reaches its exit test either, so `close` and `destroy` wait on
  threads that will never finish. Measured under parallel load, the stress
  harness hung in **18 runs out of 40**.

  A permit now means "there may be work", and a woken worker **drains** the
  queue instead of taking one job from it, so a spent permit cannot strand the
  jobs behind it. A departing worker also posts one permit before it leaves, so
  shutdown needs one permit to reach every worker rather than exactly one each.
  The drain is what fixes the deadlock: with the baton alone the harness still
  hung in 18 runs out of 80; with the drain, 400 runs out of 400 passed.

### Added

- **`tests/test_regression_job_permit_starvation`** - six rounds of 24
  producers against a four-slot queue, each closing and destroying the system.
  A watchdog turns a hang into a reported failure naming the round, because a
  deadlock has no wrong answer to assert on: the process simply stops. Verified
  to fail against the pre-fix source, five deadlocks in five runs, where the
  existing stress harness needed heavy background load to hang at all.

## [2026-09-02] - proven_c_lib-v26.09.02a

### Added

- **Every public function is now shown in working code.** 86 of the 279 public
  functions had a reference-table row and no line of code anywhere that used
  them. Eleven new example programs cover them, in chapters 1 through 5 and 8:
  memory views with checked and unchecked slicing, the arena `_or_panic` calls
  and an allocator wrapper built on the arena traits, fixed-capacity string
  edits, UTF-16 assembly for a system call, container sizing with unsorted
  search and a streaming CRC-32, the crash-safe file-replacement recipe
  (`sync` -> `rename` -> `sync_dir`) with the record-level and link calls, readers
  and writers with the standard streams, memory-mapped durability, the
  randomness sources behind the `proven_rng_t` trait, wide-integer scanning with
  locale-free float parsing, and the argument constructors by name. All are
  compiled and executed by the build.

- **Gate G10 (`tests/test_docs_manual_usage`)**: every public function must
  appear in a runnable example or a compiled ```c block. A macro wrapper counts
  for the function it expands to; a `_Generic` dispatch table does not, and a
  ```text block does not, because it is not compiled.

- **Gate G11 (`tests/test_docs_manual_ko`)**: the Korean edition must mirror the
  English one - same chapters, same worked examples - and every English term a
  Korean chapter uses must be paired at least once with its Korean word. The
  translation had no gate at all and had fallen eleven examples behind.

- **The web and PDF editions** (`scripts/build-site.sh`): the Markdown manual is
  converted to Typst, then to one HTML page per chapter and one PDF per
  language, into `docs/en/` and `docs/ko/`. The Markdown stays the source of
  truth; the generated tree is output. `scripts/check-site-links.py` fails the
  build when a cross-reference or heading anchor does not resolve.

- **`scripts/sync-manual-examples.py`**: re-copies every quoted example body into
  the chapters that quote it, in both editions, so the verbatim requirement is
  met by running a script rather than by careful copying.

### Changed

- **The glossary now covers the whole vocabulary** (chapter 0, appendix B, both
  editions): 18 entries became 62, including every abbreviation the manual uses
  - API, EOF, BMP, CSPRNG, ASan/UBSan/TSan - and the terms the new examples
  introduce, such as durability, advisory lock, copy-on-write, open addressing,
  tombstone, rehash, back-pressure, locale, entropy and shortest round trip.

- **The Korean chapters pair each English term with its Korean word** the first
  time they use it - 할당자(allocator) - and say so in the glossary's opening.

## [2026-07-23] - proven_c_lib-v26.07.23d

### Changed

- **Idle job workers park instead of continuously polling.** The thread PAL now
  provides an opaque counting semaphore: a POSIX mutex/condition-variable
  implementation and a Windows kernel-semaphore implementation. A successful
  submission publishes its queue slot before posting one retained permit, so a
  wake cannot disappear when every worker is between an empty check and its
  wait. The bounded queue still uses atomic sequence counters, but the POSIX
  wake post may briefly acquire the semaphore mutex; documentation no longer
  describes the complete submit operation as nonblocking.

- **Job close has an explicit wake and admission protocol.** The first closer
  stops admission, waits for submitters that already entered to finish, and
  posts one final permit per worker. `close` may race with submitters; callers
  must still join every producer before `destroy` can free the system.
  Caller-driven `proven_job_execute_one` may leave a stale permit after stealing
  a queued job, which workers now treat as an empty recheck rather than work.

### Added

- Job unit coverage now starts work after workers are already parked, closes an
  entirely idle system, and deterministically exercises stale permits left by
  an external consumer. The stress test also closes while four producer threads
  are active and checks that every accepted job drains exactly once.

### Performance

- A five-run local process-CPU probe with eight workers idle for 250 ms measured
  a mean of 2000.081 ms for the former yield loop and 0.032 ms for parked
  workers. This establishes the idle-CPU mechanism on the measured POSIX host;
  the 1/2/8/32-worker matrix, wake-latency distribution, and native Windows
  runtime evidence remain tracked in RFC-0007 and B-038.

## [2026-07-23] - proven_c_lib-v26.07.23c

A whole-library correctness, portability, build, and performance audit. Confirmed defects that
could be fixed and verified locally are closed here; target-specific and measured follow-up work
is specified in RFC-0007 rather than being changed without its required platform or benchmark.

### Fixed

- **Concurrent decimal parsing no longer writes process-global path counters.** The internal
  Clinger/Eisel-Lemire/fallback metrics object was non-atomic mutable global state, so otherwise
  read-only parser calls raced in C and contended on one cache line. Production conversion now
  collects no counters. Tests use an explicit caller-owned observation sink, and a focused
  eight-thread TSAN regression covers the Clinger, staged, subnormal, and exact-fallback paths.

- **One-chunk sysio scanning no longer returns a view into its dead stack buffer.**
  `proven_sysio_scan_chunk_impl` used a local 4 KiB input array but accepted
  `proven_u8str_view_t` output, whose pointer escaped after return. It now refuses that argument
  with `PROVEN_ERR_UNSUPPORTED` before reading and leaves both the destination and cursor intact;
  the caller-owned buffered scanner remains the API for borrowed string results.

- **The test-catalog documentation gate compiles without POSIX `dirent.h`.** It now enumerates
  `tests/` through the library's portable filesystem iterator, so registering the gate no longer
  breaks the documented MSVC build at preprocessing.

- **Five more header changes can no longer reuse stale objects or executables.** The build
  dependency manifest now includes the float tables, the internal memory-range helper, both test
  framework headers, and the manual-example helper. The build and gate consume one preprocessed
  manifest with a compile-time inclusion sentinel. The gate checks both directions: every header
  in the declared roots is listed and every listed path exists. Every build profile validates
  declared inputs before checking outputs, and source/header contents are part of cache keys, so
  a missing path or a same-timestamp edit cannot produce a cached false green.

- **The ignore policy no longer hides arbitrary dotfiles or enumerates credential-like names.**
  Local private material now uses the workspace directory conventions plus `.env`, avoiding
  broad patterns that could silently hide legitimate source or configuration.

### Changed

- **The test catalog now enforces the numbers and memberships it prints.** The build driver and
  gate compile the same preprocessed registry manifest, so comments and disabled source text
  cannot masquerade as active tests. The gate rejects duplicates, requires every regression to
  remain in the hosted suite, compares the documented regression list one-to-one, and requires
  every test source to belong to the hosted, freestanding, benchmark, or explicit cross-only
  registry. The current suite is 111 hosted tests plus 22 runnable examples (133 executables),
  with a 29-test regression subset and 121 test sources. The freestanding cross smoke is resolved
  by its stable path rather than by a fragile registry index.

- **Public path examples are repository-relative.** Build-root examples now use
  `build-out/proven_c_lib`, and the repository policy check rejects Unix home-directory paths
  without relying on one machine's user name.

- **RFC-0006 is an implementation record rather than a stale proposal.** It carries the measured
  first-pass manual result and links its post-implementation gate findings to RFC-0007.

### Added

- **RFC-0007 - whole-library audit and hardening.** It separates source-proved defects,
  verification gaps, and performance hypotheses, then assigns each a regression or measurement,
  compatibility risk, and exit condition before implementation.

## [2026-07-23] - proven_c_lib-v26.07.23b

A full source-to-documentation audit, and the fixes it produced. Two were real build defects; the
rest were documents asserting things about the code that had stopped being true. The library's
behaviour is unchanged - no function was added, removed, or altered.

### Fixed

- **`nob.c` built and ran three tests twice.** `test_contract_map_hardening`,
  `test_contract_pool_misuse` and `test_contract_float_module_layout` each appeared twice in
  `all_tests[]`. Duplicated work, and a duplicated entry is a place a later edit changes one copy.

- **Editing seven headers triggered no rebuild.** `config.h`, `encode.h`, `hash.h`, `panic.h`,
  `random.h`, `stream.h` and `platform/proven_sys_random.h` were missing from the `headers[]`
  dependency list, so a change to any of them left every dependent object stale. This is the worst
  kind of build bug: it produces a binary that does not match the source and says nothing.

- **Eight cross-file manual links pointed at an anchor that does not exist.** The heading
  "4.2 Caller-owned state - no destroy, do not copy" contains an em dash, which GitHub renders as a
  *double* hyphen in the slug. Four English and four Korean links used the single-hyphen form. The
  Korean ones were doubly wrong, aiming an English slug at a Korean heading.

### Changed

- **The alias index (Appendix A) is regenerated and now complete.** It listed 440 rows and claimed
  "416 aliases"; the header defines 501. Sixty-one `xcv_` names - the whole of `hash`, `encode`,
  `stream`, most of `fs`, and the random generators - had no row. The gate that was cited as
  preventing this compares the alias header with the public headers and never reads the appendix,
  which is exactly why the appendix drifted. Both language versions now carry all 501 rows and say
  where the number comes from.

- **`TEST.md` describes the suite that actually runs.** It claimed 118 tests, a 27-test regression
  subset and 2 benchmarks; the real numbers are 110 registered tests plus 22 runnable manual
  examples, a 28-test subset and 3 benchmarks. Six of the eight per-class counts were wrong and the
  classes did not sum to the total. Ten registered tests had no catalog entry at all and now have
  one.

- **`bench-float` no longer claims to be float-only.** It has been running `test_bench_primitives`
  - hashes, encoders and generators - for as long as that test has existed.

- **The freestanding guide lists the three float sources it compiles** (`float_decimal.c`,
  `float_parse.c`, `float_format.c`), and the module table now has rows for `float_parse.h` and
  `float_format.h`. A reader could not previously tell whether `proven_strtod` works on bare metal.
  It does; the freestanding build only drops float *formatting*, and does not set `errno`.

- **`proven_println`'s one allocation is documented.** A line that does not fit the 512-byte stack
  buffer falls back to the heap for that call rather than being refused. Chapter 0's contract table
  said only functions taking an allocator can allocate, and chapter 5's measured table showed a bare
  `0` under `malloc()`. Both now state the bound.

- **The Korean mirror carries the nine sections it was missing** - five in `manual-ko.md`, including
  the reading-order table and the parts/prerequisites map, and four "why" sections in chapter 8.

### Added

- **`tests/test_docs_test_catalog` - a gate for the test catalog.** Every test registered in
  `nob.c` must have a `TEST.md` entry, and the catalog must be one-to-one with `tests/test_*.c`.
  `TEST.md` claimed its counts were checked against `nob.c`; nothing checked them, and they had
  drifted in both directions. The claim is now true.

## [2026-07-23] - proven_c_lib-v26.07.23a

Operating-convention cleanup. No library code changed; `src/` and `include/` are identical
to v26.07.20g apart from the version constants. The change is to the project's own process
docs, which had accumulated redundancy and one stale claim.

### Changed

- **The release checklist and the G7 gate description now name `README-ko.md` explicitly.**
  `CHECKLIST.md` and `DOCUMENTING.md` still said to sync "`README.md` (both language
  halves)" - wording left over from when the README was one bilingual file. The README has
  since been split into `README.md` (English) and `README-ko.md` (Korean), and the actual
  gate (`test_docs_version_sync`) already checks them separately; only the prose lagged. It
  now matches the gate. The maintainers' operations notes likewise name both READMEs in its
  document-update rules.

- **The resume-packet model is consolidated.** The maintainers' operations notes and
  `scripts/check-docs.py` now describe a single local queue (`BACKLOGS.md`) and a resume
  packet that lives in `CONTEXT.md`, replacing the previous split across separate handoff
  and backlog files.

### Removed

- **Stale reference to a retired local file** in the maintainers' backlog (it named a second
  gitignored queue that no longer exists).

## [2026-07-20] - proven_c_lib-v26.07.20g

The provenance section answers the fair objection - "every example is contrived" - instead of
dodging it. No library code changed; `src/` and `include/` are identical to v26.07.20f apart from
the version constants.

### Added

- **An honest section on why the runnable examples look artificial**, because they have to. A
  compiler only exploits provenance when it can *see* where a pointer came from, and that
  visibility is exactly what a small example has and a realistic one hides behind a `malloc` or a
  function call. Every realistic idiom that reconstructs pointers by arithmetic - tagged pointers,
  XOR linked lists, a `refcount` header reached through `data[-1]`, a `uintptr_t` round trip - was
  compiled at `-O2`/`-O3` and **all produced the correct answer**, because the model WG14 chose
  (PNVI-ae-udi, exposed addresses) was designed to keep those idioms working. The dangerous part is
  that "mostly works": the rule is still in force and only waits for enough visibility.

- **A latent example that looks like production code**, not a puzzle: a `checksum(head, 64 + 192)`
  with an off-by-count loop that walks a pointer derived from `head[]` past its end. Compiled on the
  build machine, it prints `448` at `-O0` (reads out of bounds into adjacent memory) and `64` at
  `-O2` (the compiler knows the pointer came from a 64-element array and silently drops 192 of the
  256 iterations - no warning). Neither is the sum the author intended, and the two disagree by
  optimisation level alone. This is the shape a real provenance bug ships in: not a reproducible
  crash, but a correct-looking function with an expiry date set by the toolchain - and the argument
  for keeping bounds *with* the data, where "process both buffers as one" cannot be written by
  accident.

Mirrored in `README-ko.md` in 합니다체.

## [2026-07-20] - proven_c_lib-v26.07.20f

The provenance section now opens with the shock instead of the definition. No library code changed
-- `src/` and `include/` are identical to v26.07.20e apart from the version constants.

### Changed

- **The first provenance example is now a runnable program that prints its own contradiction.** The
  previous lead - `int *p = a + 4;` with a comment - asked the reader to take the point on faith and
  invited the reaction "so what?". It is replaced by a complete program whose `-O2` output is
  `*p = 11, *q = 2`: two pointers holding a bit-for-bit identical address (checked with `memcmp`),
  where dereferencing one gives `11` and the other gives `2`. **One address, two values**,
  deterministically, every run - because the compiler tracks that `p` came from `x` and keeps `y` in
  a register. Verified on the build machine (GCC 14.2), stable across `-O2` and `-O3`.

- **The section leads with that program and the "two rules" contrast references back to it**, rather
  than showing the same provenance bug twice. The strict-aliasing example and the
  `-fno-strict-aliasing` distinguishing table are unchanged.

- The README is honest that GCC *warns* about the `&x + 1` store in the lead example - and
  miscompiles it anyway, which is more unsettling than a silent one, not less.

Mirrored in `README-ko.md` in 합니다체.

## [2026-07-20] - proven_c_lib-v26.07.20e

The provenance section is corrected and made honest. No library code changed - `src/` and
`include/` are identical to v26.07.20d apart from the version constants.

### Fixed

- **The provenance example in the README was wrong, and it was pointed out.** It showed
  `int *p = a + 4;` and claimed `*p` is undefined "because provenance". Forming a one-past-the-end
  pointer is explicitly *legal*; `*p` being undefined is just an out-of-bounds read and demonstrates
  nothing about provenance. The example now says what is actually true: `p` and `b` can hold the
  same address and still not be the same pointer, because `p` remembers it came from `a`, and using
  `p` to reach `b` is what the compiler assumes cannot happen.

### Added

- **A reproducible provenance miscompilation, verified on the build machine.** Two `int *`
  pointers, no type punning, only the origin differs: at `-O1` a write through `&x + 1` reaches
  `y`; at `-O2` the same write, to a bit-for-bit identical address, does *not* - the compiler keeps
  `y` in a register because `p` came from `x`. Every number in the README was produced by compiling
  and running the example (GCC 14.2), not asserted.

- **Provenance and strict aliasing, separated and contrasted.** They are two distinct rules - one
  asks *what type* is at an address, the other *which object* a pointer may reach - and the README
  now proves it: `-fno-strict-aliasing` fixes a strict-aliasing miscompilation and does **nothing**
  for the provenance one. Both bugs are shown, with the exact compiler output and the flag that
  distinguishes them. The strict-aliasing example is also placed in
  [manual chapter 0 section 2](manual/manual-00-start-here.md) as the motivation for `proven_byte_t`.

- **An honest limit.** The library does **not** claim strict-provenance purity, and the README says
  why: the intrusive list's `container_of` - `(type *)((proven_byte_t *)ptr - offsetof(...))` --
  recovers a whole struct from a pointer to one of its members, an idiom the strictest readings of
  the object model have never comfortably blessed and that is nonetheless everywhere real C lives,
  the Linux kernel included. So the library defends the settled, agreed-upon undefined behaviour and
  treats the unsettled frontier - where a dominant technique sits at odds with the strict model - as
  exactly that. Provenance is the direction it leans, not a finished guarantee.

## [2026-07-20] - proven_c_lib-v26.07.20d

The README explains what the library is *for*. No library code changed - `src/` and `include/`
are identical to v26.07.20c apart from the version constants.

### Changed

- **`README.md` and `README-ko.md` rewritten for a reader who has just finished one C book.**
  343 -> 567 lines. The previous README opened with a feature list; this one opens with the
  problems a beginner has already hit - `strcpy` not knowing the destination size, `malloc`'s
  ignorable `NULL`, `printf("%d", 3.0)` compiling - and works outward from there.

- **The name is explained, and it is not what it looks like.** `proven` comes from **provenance**,
  not from *prove*. The new section explains provenance as C's memory model uses it - a pointer
  carries the identity of the storage it came from, so two pointers can hold the same value and
  still not be interchangeable - with a worked example and the WG14 Technical Specification
  ([N2577](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n2577.pdf) ->
  [N3005](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n3005.pdf), PNVI-ae-udi), stated
  accurately as a TS pending publication rather than as part of C23.

  It also records why the library exists at all: the author met strict aliasing and provenance
  late, found that C's rules about memory are considerably stricter than the mental model he had
  been carrying, and concluded - **precisely because he does not hold those rules reliably while
  writing ordinary code** - that they belong in a library and in conventions visible in every
  signature rather than in a programmer's attention. That `proven` also happens to mean *tested*
  is a coincidence of two unrelated Latin roots, and the accident describes the project better
  than the intention did.

- **"C is not portable assembly" is argued rather than asserted.** Effective types and strict
  aliasing (memory in C's model *has a type*; assembly has no such concept), provenance, and the
  fact that undefined behaviour means the standard imposes no requirement at all - not "whatever
  the machine does". The summary the section lands on: C is permissive about what you can write
  and strict about what it promises, and the "portable assembly" view conflates the two.

- **Where systems languages are going**, because this library is C's version of the same answers:
  the length-beside-pointer table from Pascal's length prefix through C++17 `string_view`, Rust's
  `&str`, and Zig's slices; why owned and borrowed must be *different types*; the allocator as a
  parameter, with heap/arena/pool compared; and what C99, C11 and C23 already provide. Links to
  Luca Sas's ACCU 2021 talk and Andre Weissflog's *Modern C for C++ Peeps*.

- **What the library is for**, in three parts: replacing the tired parts of the standard library
  from the bottom up **without excluding it**, being pleasant for a person and safe for a person
  working with an AI (because every important fact is local to the call), and testing in public
  whether modern C actually holds up.

### Fixed

- **`README-ko.md` now uses one register throughout.** It had been mixed - the new material in
  평서체, the older half inconsistent within single sections. It is 합니다체 end to end, with the
  first-person origin story kept personal rather than bureaucratic. Verified: every code fence
  identical to the English modulo Korean comments, and zero 평서체 endings outside code.
- **Appendix A's Korean mirror** was the one reference chapter still in 경어체; it now matches
  chapters 1-8, and gained the "this is a lookup table, not reading material" opener the English
  side already had.

## [2026-07-20] - proven_c_lib-v26.07.20c

The manual becomes a book. No library code changed - `src/` and `include/` are identical to
v26.07.20b apart from the version constants.

### Added

- **Chapter 0, the on-ramp that did not exist.** Until now the manual's first page was a table of
  fixed-width type aliases and the first runnable program was 126 lines into chapter 1. A reader
  who had finished one introductory C book had nowhere to start, and no glossary for the words the
  manual used as if they were ordinary C - `view` appeared 288 times, `arena` 115, `trait` 29,
  `provenance` 26, none defined at first use.

  `manual/manual-00-start-here.md` states who the manual is for, argues why the library exists
  from five C bugs the reader has already met - `strcpy` not knowing the destination size,
  `malloc`'s ignorable `NULL`, `printf` believing the format string, `char *` meaning four
  different ownerships, `qsort`'s untypecheckable comparator - and says what each answer **costs**.
  It ships a compiled hello-world, the build model, the five contracts that recur on every page, a
  glossary, and a libc -> `proven` map.

- **A declared reading order.** The chapter order was the header dependency graph and nothing said
  so. `manual.md` now declares six parts with prerequisites and an outcome for each, every chapter
  names what you should have read first, chapter 7 is relabelled Appendix A (a lookup table, not
  reading material), and chapters 3 and 8 state which half of the text material they are.

- **Four new runnable examples** - `ex_00_hello`, `ex_04_list`, `ex_04_ring`, `ex_05_time` - each
  compiled and run by the build like the existing eighteen.

### Changed

- **Every chapter now leads with why the thing exists.** Measured against the manual's own standard
  - `test_docs_manual_depth`'s 150 words of prose outside tables, headings and fences - sections
  meeting it went from **30 of 88 to 67 of 98**. Chapter 1, the entry point, went from 0 of 9 to 6
  of 9.

  Chapter 1 opens on the error model rather than type tables. Chapter 2 opens on the heap - the
  obvious case - and shows the allocator trait fourth, once you have used three allocators.
  Chapter 3 opens on the 1972 decision to end a string with a zero byte. The dynamic array opens on
  the two bugs in the resize line everyone writes by hand. Memory mapping, which had **one word**
  of prose, now explains that its failure modes are signals rather than return values.

- **The hardest material moved out of the second chapter.** Pointer provenance, CAS, ABA, hazard
  pointers and epoch reclamation are now chapter 6 section 3, where the rest of the concurrency subject
  is, instead of arriving after six sections of ordinary allocator use.

- **The depth gate's register grew from 7 sections to 26**, so most of the new writing is enforced
  rather than merely applied.

- **The Korean mirror reflects the current English throughout**, chapter 0 included - it never had
  one. 8,310 -> 9,913 lines. Chapter 0 is deliberately written in 경어체 while the reference
  chapters keep 평서체, and says so in the text.

### Fixed

- **A code block that had never been compiled by anything.** An indented ```c fence inside a bullet
  list opens a block whose indented closer the extractor cannot see, so it hit end-of-search and
  `break` - silently skipping that block *and every block after it in the chapter*. In chapter 2 it
  was the last section, so nothing followed and nothing showed. `nob.c` now fails on an
  unterminated block instead of breaking out of the loop.
- **The chapter 1 version excerpt had drifted** and only one of its three lines was checked:
  the manual said `PROVEN_VERSION_NUM 260713` and `SUFFIX "m"` while `version.h` said `260720` and
  `"b"`. All three lines are gated now. A partly-checked quotation is worse than an unchecked one,
  because it looks verified.
- **Eleven broken internal anchors**, found by auditing every `](#...)` in all 21 manual files.
  Two were introduced by renumbering chapter 6; seven were English anchors under Korean headings in
  the Korean chapter 4; two were pre-existing, including one where an em dash in a heading produces
  a double hyphen in the slug. Zero remain.

### Note

Design work only. RFC-0006 is the plan this executed, and
B-025 ... B-032 in the maintainers' backlog record what each phase set out to do.

## [2026-07-20] - proven_c_lib-v26.07.20b

The repository's non-C checks are part of the build now, and the one thing they had ever
reported turned out to be noise.

### Fixed

- **`scripts/project-check.sh` runs from `./nob`, before anything is compiled, and a failure
  fails the build.** It had been failing continuously since 2026-07-12 - through six releases,
  v26.07.13g to v26.07.13m - and nobody found out, because it was not part of any command anyone
  ran. This is the same lesson the documentation gates were built on, arriving from the other
  direction: the gates work because the build runs them, and a check the build does not run is a
  check that stops being true without telling anyone.

  Four details, each one a defect found while wiring it:

  - **Early, not late.** Placed after the tests, a documentation failure surfaces through
    `test_portability_nob_std_probe` - which invokes this driver as a subprocess and reports
    *"build driver completes with the fallback compiler standard"*. True, useless, and three
    steps from the cause. Verified in both directions: a planted violation now stops the build
    with **zero tests run** and names the offending file.
  - **Skipped for `regression` and cross runs**, so the check does not run twice per build (the
    probe above invokes `./nob regression`), and because a cross matrix links no hosted tests.
  - **Skipped loudly, never silently.** No script, no POSIX shell, or no `python3` each log a
    SKIP with the reason rather than passing quietly.
  - **Logged under `[PROVEN][PROJECT_CHECK]`.** `[PROVEN][CHECK]` already belongs to the test
    framework's assertions (`tests/proven_test.h:29`), and two things writing the same tag makes
    both unreadable.

- **The privacy scan's only finding was a false positive, and the example was wrong, not the
  scan.** `manual/examples/ex_03_u8str.c` built a throwaway path under the host's storage-pool
  mount prefix while demonstrating string editing. That prefix is a real private location on the
  machine this library is developed on - it is where the development container's own root
  overlay lives - so the scan was right to reject it and the example had no reason to use it.
  Changed to `/srv/etc/fstab` in the example, the chapter that quotes it, and the Korean mirror.

  This entry deliberately does not reproduce the old path. The first draft of it did, and **the
  new gate failed the build on the changelog** - which is the gate working, one commit after it
  was installed.

  The pattern was **not** narrowed to make the message go away. Weakening a privacy scan to
  silence a collision is how the real leak ships six months later; the example path was
  arbitrary and the lesson it teaches - inserting a prefix - is unchanged.

### Note

No library code changed. `src/` and `include/` are identical to v26.07.20a apart from the
version constants; the diff is `nob.c`, one example program, and two manual chapters.

## [2026-07-20] - proven_c_lib-v26.07.20a

A design release. No library code changed - `src/` and `include/` are identical to v26.07.13m
apart from the version constants. What shipped is two RFCs, the work that produced them, and two
harnesses that make them checkable rather than merely readable.

### Added

- **RFC-0004 - the view vocabulary, and the splitter every caller writes wrong.** Read Luca Sas's
  *Modern C and What We Can Learn From It* (ACCU 2021) against this library. The useful result was
  mostly negative: the talk argues for the owning/non-owning string split, values over
  out-parameters, allocator-as-parameter, a typed formatter extension point and a freestanding
  posture - and this library already does all of it, in several places more thoroughly than the
  talk proposes. The gap it exposes is narrow and entirely on the **non-owning** side. Of the nine
  view operations the talk shows, this library has three.

  The centre of it is splitting, and the finding is not that splitting is slow here. It is that
  there is no splitter, so every caller writes one, and **the loop a competent person writes first
  is wrong on six of six inputs** - including `"a,b,c"`, which silently loses `c`. The measured
  alternative people actually reach for, one owned string per field, costs 3.4x the time and **one
  malloc per field**: a million allocations to read 6.8 MB.

- **RFC-0005 - implementing the view vocabulary.** Exact declarations, every boundary as a table,
  the algorithms with their real complexity, the six files a public symbol costs in this
  repository, and a commit order. Writing it invalidated four things the design document stated
  confidently, and each correction is recorded rather than quietly patched:

  - `proven_u8str_view_find` returns `start_offset` for an empty needle, not `NOT_FOUND`, so
    RFC-0004's sketched iterator advances by zero bytes and **hangs**.
  - The forward search is **not** "shift-or for short needles, Two-Way for long ones" - that is
    its entropy-triggered fallback. The default path is a rarest-byte anchored `memchr` scan,
    `O(n*m)` in the worst case. The reverse-search design no longer rests on a worst-case
    guarantee the library does not actually make.
  - `_cmp` cannot inherit NULL-safety from a platform function three layers down: `{NULL, 5}` is
    representable and would compare five bytes against a NULL pointer.
  - The first draft's commit plan put the failing test before the header, which does not compile
    and violates the test-first rule it cited.

- **Two harnesses, so the documents can be checked instead of believed.** Neither is built by
  `./nob`; both compile against the library directly and the command is in the file.

  - `rfc-0004-benchmark.c` reproduces every number in RFC-0004 section 2 - the six-of-six wrong
    table, ns/field and allocation counts for four splitting strategies, and the
    empty-versus-invalid view demonstration. RFC-0003's measurements were never committed and are
    now unreproducible; this is the correction.
  - `rfc-0005-spec-check.c` **executes RFC-0005's specification** against its own tables: all
    thirteen rows and all three properties, plus 200,000 randomised cases. This is how a hole was
    found before it shipped - an ill-formed `{NULL,5}` source was yielded as a five-byte field
    over a NULL pointer, with eleven of twelve rows green.

- **B-018 ... B-024 in the maintainers' backlog**, each with an exit condition reconciled against RFC-0005.

### Fixed

- **RFC-0004's two descriptions of the substring search**, corrected in place with a pointer to
  the evidence rather than silently rewritten.
- **Three backlog exit conditions named APIs the design had already rejected**, which made them
  unclosable - and B-022's original wording would have led a contributor to ship the exact naming
  trap RFC-0005 exists to avoid.
- **A coverage claim that was not itself checked.** `rfc-0005-spec-check.c` claimed to run "every
  row" and "the two properties" while skipping the NULL-argument row and two of the three
  properties. It now checks them, and prints how much it exercised (380,883 fields, 86,325 forked
  iterators) so a vacuous pass is visible. An unchecked coverage claim is the same defect as an
  unchecked specification, one level up.
- Both `malloc` calls in the benchmark harness report failure instead of segfaulting in `memcpy`.

### Note

Nothing in RFC-0005 is implemented. The `n` separators -> `n + 1` fields contract cannot be
revisited once callers depend on it, so it is the decision to settle before code.

## [2026-07-15] - proven_c_lib-v26.07.13m

### Added

- **The documentation rules are gates now, and the manual's claims are assertions.** You cannot
  test-drive prose - but almost nothing that has gone wrong in this manual was a matter of taste.
  It was a claim that had stopped being true, a symbol that no longer existed, a number that
  disagreed with itself, a section that was listed instead of explained. Each of those is a
  *proposition*, and a proposition can be checked by the build. Five new gates, each one
  motivated by a failure that already happened:

  - **A function the manual documents must exist.** `proven_sysio_flush` was deleted and the
    manual went on declaring it as public API, in the present tense. **`proven_pool_free` never
    existed at all** - the real symbol is a static `proven_pool_free_trait`, and freeing a pool
    slot goes through the allocator trait - and the manual described it as a callable function for
    as long as the manual has existed. Fixed, and guarded. A reader who follows the manual and
    gets a *linker* error stops believing the rest of it.
  - **Every public function must be named in the manual** (the streaming directory API went
    undocumented for months).
  - **The version string must agree with itself** across `version.h`, the README's two halves,
    TEST.md, the manual headings, chapter 1's excerpt and the CHANGELOG's newest entry.
    `CHECKLIST.md` always required it; nothing checked, and `version.h` once sat five releases
    behind the CHANGELOG.
  - **Every module section must be documented to depth** - real prose, a reference table, the
    structures the caller declares, a runnable example, and **at least one counter-example**. The
    five modules added this cycle each had an intent paragraph and a table and *not one had a
    counter-example*; they passed every check that existed and were still half-written. The gate
    found two more gaps the moment it existed (the tree walk's entry struct, and its
    borrowed-view trap), both now filled.
  - **Every factual claim must be true** - the oracle. Twenty assertions drawn straight from
    sentences the chapters state as fact: the CRC check value the interoperability promise rests
    on, the standard digest, chunk-independence, base64url's missing padding, a refused call
    writing *nothing*, an unseeded generator being inert, a line that exactly fills the buffer
    being returned while a longer one is refused.

  The rule that makes it work, and the useful half of the idea: **when you write a sentence a
  reader could act on, write the assertion for it.** If you cannot state the assertion, the
  sentence is too vague to be in the manual.

- **`DOCUMENTING.md`** - the process (survey -> plan -> edit -> verify) and the gate table, with
  the failure that motivated each gate. `CHECKLIST.md` points at it.

### Fixed

- **`proven_pool_free`, a function the manual documented and which does not exist.** Freeing a
  pool slot goes through the allocator trait (`proven_pool_as_allocator`), like every other
  allocator.
- The tree walk's `proven_fs_walk_entry_t` was never listed, and its borrowed-`path` trap - every
  entry aliases one reused buffer - had no counter-example.

## [2026-07-15] - proven_c_lib-v26.07.13l

A documentation release. The library grew five modules this cycle and the manual had kept up
only in the sense that it *mentioned* them; this brings them to the depth of the chapters
around them, and finishes the job.

### Changed

- **The ownership matrix has a second class.** It used to be a list of things you must destroy,
  and the sixteen public structs added this cycle destroy nothing - they are a different kind of
  object, and it needed a name: **caller-owned state**. You declare one, hand its address to a
  constructor, and use the handle you get back. The rule owning objects do not have is now
  stated where a reader meets it before they hit it: *a caller-owned state object must not be
  copied or moved once a handle has been made from it - the handle holds a pointer into the
  struct.* All sixteen are tabulated with what constructs them and their individual sharp edge
  (copying a seeded generator clones the keystream: two "independent" tokens become one token).

- **The new modules got their depth.** Hashing, encoding, randomness, streams and the standard
  streams each gained the three things the older chapters have and they lacked: the structures
  the caller holds, an API reference table, and - the gap that mattered most - **counter-examples**.
  The older chapters teach as much through their `Wrong:` blocks as through their prose. Now
  these do too: a keyed hash with a fixed key; CRC-32 used to decide two things are "the same"
  where someone gains by fooling you; a session token from the *reproducible* generator; a
  ChaCha seed taken from the clock; an ignored seeding bool; `% 6`; a buffered writer never
  flushed; a line view kept past the next read; the state struct copied, which is the
  use-after-free an audit reproduced.

- **README** showcases the two capabilities that previously only had a name in the module list:
  hashes/tokens/encoding (with the by-use-case table that is the point of those modules), and
  streams - reading stdin a line at a time, and printing without a syscall per line. Both
  language halves; both snippets compiled against the library before being pasted.

### Added

- **`proven_fs_dir_open` / `_next` / `_close` is documented at last** - a whole API that had no
  section. It is the answer to a real problem (`proven_fs_list` reads the entire directory before
  you see any of it and allocates a string per name: 50,000 entries cost 189 ms, +4.2 MB and
  50,008 allocations), and a reader who never learns it exists reaches for the wrong call on a
  mail spool.
- The last eleven functions nothing had ever documented. **Every public function in
  `include/proven/` is now named somewhere in `manual/`.**

## [2026-07-15] - proven_c_lib-v26.07.13k

### Added

- **`encode.h` - hex and Base64, by use case (RFC 4648).** Once you can hash a thing and draw a
  random token, you need to write those bytes somewhere that only holds text - a URL, a header,
  a log line. The library had no general encoding; the only bytes-to-text it owned was SHA-256's
  own `to_hex`. Now: `proven_hex_encode`/`_decode` (lowercase, what sha256sum and git print);
  `proven_base64_encode` (standard `+/`, `=`-padded, for HTTP/MIME/JSON);
  `proven_base64url_encode` (`-_`, no padding, for URLs and filenames); and
  `proven_base64_decode`, which accepts BOTH alphabets and padded-or-not. The two ways these are
  usually got wrong are refused: a decode validates its whole input before writing a byte
  (a stray character, bad length, bad padding, or embedded whitespace is
  `PROVEN_ERR_INVALID_ENCODING` with nothing committed - never a read past the end or a silently
  short result), and the output size is a function you call, not a number you remember (a short
  buffer is `PROVEN_ERR_OUT_OF_BOUNDS`, never a truncated prefix). Pure computation, available
  freestanding. Checked against RFC 4648's own vectors and differentially against Python and zlib.

- **A primitive throughput benchmark** (`tests/test_bench_primitives`, run through
  `./nob bench-float`), and the doc it produced, `primitives-benchmark.md`. It times the
  hashes, encoders, and generators over a fixed buffer, folding each output into a checksum so
  the work cannot be optimised away and a drift surfaces as a correctness failure.

### Changed

- **CRC-32 is ~4.2x faster.** The benchmark put it at ~104 MB/s - four times slower than FNV -
  because it was the textbook bitwise form (eight shift-and-xor iterations per byte, no table).
  Replaced with the standard 256-entry reflected table, turning eight iterations into one lookup:
  ~104 -> ~432 MB/s, for 1 KiB of `.rodata`. Byte-identical output: the table's `"123456789" ->
  0xcbf43926` check value is verified against it, and it still matches `zlib.crc32`.

### Fixed (found by the standing adversarial audit of the new encode module)

- **`proven_base64_decoded_size` under-reported for unpadded input.** It returned `(n/4)*3`,
  which floors away the 1-2 bytes an unpadded tail carries - so a caller who sized a buffer with
  the documented function could not decode the library's own `proven_base64url_encode` output
  (`OUT_OF_BOUNDS` on valid input; the audit hit it 3.3M times in 5M fuzzed inputs). Fixed to
  `((n+3)/4)*3`. Not a memory bug - the decoder checked the true length internally - a broken
  size contract.
- **The decoders lacked the `{out == NULL, out_cap > 0}` guard the encoders have**, so that shape
  stored through NULL (SEGV). Both now return `PROVEN_ERR_INVALID_ARG`, matching the encoders.

## [2026-07-15] - proven_c_lib-v26.07.13j

Two regressions the standing audit found in the previous release's own fixes - the place the
process says the next bugs are (TESTING.md section 5.2) - plus a sweep of long-standing doc debt.

### Fixed

- **A stream byte was stranded after a line too long for the buffer.** The read-line lookahead
  added last release stashes one byte when a line overruns; a following raw `proven_reader_read`
  then got a spurious `PROVEN_ERR_EOF` while that peeked byte sat unread, because
  `reader_buffered_fill` reported "did the source hand over bytes" rather than "is there
  anything to read". A read-to-EOF loop never came back for it, so the byte was silently lost.
  Fill now reports whether the buffer became non-empty; a re-inserted peek is progress too.
  Confirmed clean over 2,000,000 rounds of read_line/raw-read interleaving vs a reference.

- **The ChaCha seed scrub compiled to nothing.** `seed_from_entropy` cleared its 32-byte seed
  with a plain loop, under a comment saying not to leave key material on the stack - but nothing
  reads the seed afterward, so the stores were dead and the optimiser removed them (at -O1
  entirely). The raw OS entropy persisted in the frame. Replaced with a `secure_zero` that
  writes through a volatile pointer (an observable side effect the optimiser must keep, and
  freestanding-safe, unlike `explicit_bzero`/`memset_s`). Verified in the -O2 disassembly.

- **Documentation debt, swept.** The manual still *declared* `proven_sysio_flush` - deleted a
  release ago - as public API, and described it in the present tense. "`proven` exposes no
  fsync" was still asserted in the manual and an example, false since v26.07.12g. The
  `proven_rng_t` trait's obligation (a degenerate hand-written source makes `proven_rng_below`
  spin) was undocumented. And nothing said why sysio has both a line reader and a token scanner.
  All fixed, and TEST.md gained the suite descriptions for tests that had been counted but not
  catalogued.

### Added

- **A coverage sweep of the public functions no test had ever called** (`proven_fs_symlink`, the
  bounds-checked mem slices, the formatter's caller-scratch path, the mutable map/array lookups,
  `linear_search`, `proven_u16str_create_from_view`, and the standard-stream bridges left
  uncovered). No defect surfaced; the surface is no longer unexercised.

## [2026-07-14] - proven_c_lib-v26.07.13i

### Added

- **The entropy source is a thing you can install.** `random.h` could get entropy from an
  operating system and from nowhere else. That is fine until the target has no operating system
  - which is precisely the target the ChaCha generator was added for. The bare-metal story
  stopped one step short of being usable: the generator ran anywhere, and there was no way to
  seed it, because `proven_random_bytes` was compiled out of a freestanding build entirely.

  Entropy is the one thing a program cannot compute for itself, so it is now a hook rather than
  a hard-coded call. `proven_random_set_source(fn, ctx)` installs it:

  - **Hosted:** the OS CSPRNG is already installed. You call nothing.
  - **Bare metal:** a board *has* real entropy - an on-chip TRNG, a ring oscillator, an ADC's
    noise floor - and the library cannot know where. Hand it over once at startup, and
    `proven_random_bytes` and `proven_chacha_rng_seed_from_entropy` work unchanged: a few hundred
    bytes of hardware entropy become an endless cryptographic stream that needs nothing further.

  With no source installed, `proven_random_bytes` returns **false**. It does not fall back to a
  clock-seeded PRNG, because that looks like success and is a security hole nothing reports.

  There is deliberately **no built-in `RDRAND` / `RNDR` backend**: on a hosted target the OS
  already mixes the CPU's instruction into its own pool, so calling it directly buys nothing and
  costs you that mixing - and a raw hardware instruction used as the sole source is the
  arrangement people have argued about for a decade. It is four lines behind this hook, and then
  the choice is visibly yours.

### Fixed

- **`getentropy` was documented and never called.** The header claimed the OS backend was
  "`getrandom` on Linux, `getentropy` on the BSDs and macOS, `BCryptGenRandom` on Windows". The
  BSDs and macOS quietly fell through to `/dev/urandom` - which works, but is not what the
  documentation said, and needs a file descriptor that an fd-exhausted process cannot open,
  which is not a moment at which a key derivation should start failing. `getentropy` is now
  actually called there, in 256-byte chunks, with `/dev/urandom` kept as the last resort for
  systems that have neither call.

### Changed

- **`proven_chacha_rng_seed_from_os` is renamed `proven_chacha_rng_seed_from_entropy`.** On a
  board there is no "OS" to seed from, and the old name said there was. The call is otherwise
  unchanged. (Breaking, one release after it was introduced; the library is pre-1.0 and says so.)

## [2026-07-14] - proven_c_lib-v26.07.13h

Two modules that each offered one answer to a question that has several.

### Added

- **Randomness, by use case - a reproducible generator, a cryptographic one, and the OS.**
  `random.h` offered exactly one thing, the OS CSPRNG, and said in its own header that this was
  deliberate: a fast PRNG and a secure one are different tools, and shipping one under a name
  that suggests the other is how insecure tokens get written. The reasoning was right; the
  conclusion - offer neither - was wrong. A caller who needs a reproducible sequence does not
  stop needing one. They write `rand()`, or a hand-rolled LCG, and end up with something worse
  than what the library declined to give them. And a bare-metal target, which has no OS CSPRNG
  at all, was left with nothing.

  The module is now organised by use case, the way `hash.h` is:

  - `proven_xoshiro256ss_t` - fast and **reproducible**, for simulations, tests, games. The
    same seed replays the same run, which is what makes a failing test debuggable. Explicitly
    not secret-grade, and named so it cannot be mistaken for one. Seeded through SplitMix64, so
    seed 0 - or 1, or 2, which is what callers actually pass - lands on a well-distributed state
    instead of the all-zero state xoshiro can never leave.
  - `proven_chacha_rng_t` - cryptographic, and pure arithmetic: it needs no OS once seeded,
    which makes it the answer on a bare-metal target and the fast answer for bulk random data
    on a hosted one (no syscall per draw). Verified byte for byte against the standard's
    keystream, over six random keys and streams of 140 blocks, using OpenSSL as the oracle --
    which was itself first checked against RFC 8439's own vector.
  - `proven_rng_below` / `_range` / `_f64` / `_shuffle` - unbiased, over any source.
    `x % n` is biased whenever `n` does not divide 2^64, and everyone writes it anyway; these
    use Lemire's multiply-and-reject and an unbiased Fisher-Yates.

  The trait, `proven_rng_t`, is **infallible** by design. That is not a simplification - it is
  where the failure went: asking an operating system for entropy can fail, so that failure is
  confined to seeding, checked once, and every draw downstream is total.

  The generators are pure computation, so **`random.h` now works freestanding**; only the OS
  entropy source stays hosted. A board with no OS gets ChaCha20 seeded from its own hardware
  entropy - not a clock-seeded PRNG pretending to be a CSPRNG.

- **The standard streams are writers and readers.** `stream.h` had writers, readers, buffered
  writers and a line reader; `sysio.h` had stdin, stdout and stderr; the two had never been
  introduced. The cost was concrete: **there was no way to read stdin a line at a time** - the
  most common thing a program does with it - and the formatter could not be aimed at a standard
  stream at all, so every `proven_print` was its own write syscall.

  `proven_sysio_stdin_lines` + `proven_sysio_read_line` read stdin a line at a time;
  `proven_sysio_stdout_buffered` puts stdout behind a buffered writer, so a thousand small
  prints cost one syscall instead of a thousand, and `proven_fprintln` can finally be aimed at a
  standard stream; `proven_sysio_stdout_writer` / `_stderr_writer` / `_stdin_reader` are the
  unbuffered bridge. Nothing re-implements what `stream.c` already does - a second buffered
  reader would be a second place for the same bug.

  Buffering stays opt-in, and nothing registers an `atexit` handler to flush behind your back.
  The direct calls remain unbuffered: what they write is on its way out before they return.

### Fixed (found by the standing adversarial audit of both new modules)

The maths came back clean - ChaCha20 byte-identical to OpenSSL over 12 random keys and 10 KB
streams, xoshiro identical to the upstream reference over 2.56M outputs, Lemire's accept/reject
exact over 1M cases, the portable 64x64->128 fallback exact over 8M pairs, every chi-square
inside 2 sigma. The defects were all in the *failure* paths, and every one handed the caller bytes
that looked fine.

- **A ChaCha generator that was never usable handed back plausible bytes.** Three defects, two
  of them one bug: `proven_chacha_rng_next(NULL)` read an uninitialised local and returned this
  frame's stack as randomness (it was the only entry point in the module without a NULL guard);
  a never-seeded, stack-declared generator has `used == 0`, which the fill path read as "a full
  block of fresh keystream is ready" and copied its own uninitialised `block[]` out; and a
  generator whose `seed_from_os` *failed* was left zeroed - which produces an all-zero first
  block, so the claim "you get zeros, not plausible garbage" was true for exactly 64 bytes, and
  then the counter advanced and block 1 was a normal-looking, **fixed, publicly derivable**
  keystream. `used` alone could not encode usability, because a zero-initialised struct is the
  shape of "never seeded". The generator now carries an explicit seeded marker: unseeded or
  failed, it is inert - invalid trait, `next()` of 0, `fill()` of zeros.

- **`proven_reader_read_line` refused a line that fit.** It documented "a line LONGER than the
  buffer is `PROVEN_ERR_OUT_OF_BOUNDS`" and enforced something stricter - it rejected any line
  that *filled* the buffer. It had to, because it answered "too long" before attempting a fill,
  and a fill cannot tell "buffer full" from "source ended". But a full buffer means one of three
  things and only one is an error: the next byte is the newline that ends the line; the source
  has ended and what is held IS the final line; or the line really is too long. The middle case
  was data loss, and not exotic - **a 4-byte file with no trailing newline, read through a
  4-byte buffer, came back `OUT_OF_BOUNDS` with its entire contents unreachable.** One byte of
  lookahead tells the three apart, so the documented rule is now the enforced one.

- **`proven_sysio_out_t` / `_lines_t` contained a pointer to themselves**, so copying one
  dangled (ASan: heap-use-after-free). `proven_sysio_read_line` takes its state *by pointer* --
  the shape that says "relocatable" - so it now re-binds the inner reader on every call, making
  the implied contract true. The writer states cannot do that, and the header now says plainly
  that they must not be copied or moved once a writer has been made from one.

### Removed

- **`proven_sysio_flush` is deleted, and the delete is the point.** It claimed to flush a buffer
  that did not exist: a no-op on POSIX, a *disk sync* on Windows, and its own header told callers
  not to use it. Flushing a buffered writer's bytes to the OS is `proven_writer_flush`; pushing
  the OS's bytes to the disk is `proven_fs_sync`. They are different operations and now say so.
  Nothing in the library depended on it.

### Fixed

- **The README claimed `proven` exposes no fsync.** It has since v26.07.12g
  (`proven_fs_sync`, `proven_fs_write_file_durable`). Corrected in both language halves.

## [2026-07-13] - proven_c_lib-v26.07.13g

The time formatter's two encodings were quietly disagreeing, found and closed by the standing
adversarial audit, which otherwise came back clean across every remaining module.

### Fixed

- **`proven_time_u16_fmt` silently dropped fill/align/width specs the u8 formatter honoured.**
  The two time formatters are documented as one formatter differing only in output encoding
  ("specifiers matching `fmt.h`"), but the u16 path hand-rolled a parser that recognised only
  zero-fill `:0>N`: `{month:>4}` came back as `"3"` instead of `"   3"`, `{Weekday:>12}` was
  left unpadded, `{Month:*^10}` ignored its spec entirely. A silently discarded spec that emits
  the wrong-width string is exactly the quiet wrong answer this library refuses. The u16
  formatter now renders through the u8 path (which delegates each field to the `fmt.h` spec
  engine) and widens the result to code units, so the whole `{}` grammar is honoured for numeric
  and named fields alike and the two encodings can never again disagree. The duplicate
  hand-rolled `proven_sys_time_format_int_u16` PAL function (both the `wsprintfW` and the manual
  POSIX variant) is deleted. Pinned by `tests/test_unit_time_fmt_u16_parity`, which drives a
  broad spec matrix through both formatters and asserts byte equality.

- **A negative year under zero-fill padded one column too wide in the u16 formatter.** `{year:0>4}`
  of -44 rendered as `"-044"` through the u8 path (the sign counts toward the field width, as in
  printf's `%04d`) but `"-0044"` through the u16 path. Subsumed by the parity fix above, and kept
  pinned by `tests/test_regression_time_fmt_neg_year`.

### Changed

- **Documentation: the `hash` and `random` modules are now surfaced in `README.md`** (both language
  halves): the module index lists them, the intro sentence names hashing and OS randomness, and the
  "what it is not" section no longer claims "no cryptographic hashing" - it now scopes the real
  non-goals (signatures, key exchange, KDFs, authenticated encryption, TLS) around the hash/CSPRNG
  primitives that do exist. The `stream` module is listed too.
- **`ring.h` and `pool.h` gained contract notes** raised as non-defect observations by the audit:
  the raw `proven_ring_create` does not check `elem_size % align` (the `PROVEN_RING_INIT` macro
  always threads consistent values), and pool blocks must be freed exactly once and only through
  the owning pool (a double-free is trapped only in debug / `PROVEN_HARDENED` builds).

## [2026-07-13] - proven_c_lib-v26.07.13f

### Added

- **`{:e}` - scientific float formatting, completing the printf trio.** `{:f}` gives fixed and
  `{:g}` gives shortest, but neither is `%e`: `{:f}` never shows an exponent and `{:g}` uses one
  only when it is shorter, so there was no way to ask for "always scientific, N digits after the
  point" - the form you want for an aligned column of magnitudes or to match existing `%e`
  output. `{:e}` / `{:.Ne}` now render exactly what printf does: mantissa, a signed
  two-digit-minimum exponent, correctly rounded (half-to-even), at any magnitude including the
  smallest subnormal. The correctly-rounded scientific core was already there (the default form
  uses it at the extremes); this exposes it as `PROVEN_FLOAT_FORMAT_MODE_SCIENTIFIC`. Written
  test-first against printf's own output, and checked differentially against `%.Ne` over 200,000
  random doubles at every precision (0 mismatches).

### Fixed

- **Zero-fill on a float put the zeros before the sign.** `{:08.2f}` on -3.14 produced
  `000-3.14` and `{:+08.2f}` on 3.14 produced `000+3.14` - not numbers a reader or a numeric
  column can parse. The integer path already placed zero-fill between the sign and the digits
  (the `0000+42` fix); the float path never did, and rendered the whole string and padded it,
  sign included. Pre-existing, and made obvious by `{:e}`, which makes signed scientific columns
  common. The sign is lifted out and the zeros placed after it now, matching printf: `-0003.14`,
  `+0003.14`, `-03.14e+00`.

## [2026-07-13] - proven_c_lib-v26.07.13e

Two defects found while exercising the modules together rather than one at a time - a
fmt -> file -> scanner -> float round-trip over 20,000 lines, and a fresh audit of the
string modules.

### Fixed

- **A float split across the buffered scanner's refill boundary was scanned wrong** - in two
  invisible ways. If the boundary fell on the exponent, "-3.0448...e" parsed as a valid float
  (the mantissa) and silently dropped the "e-222" that had not arrived: a truncated value
  committed as a success. If it fell on the sign, "-" alone is a parse FAILURE, and the
  scanner dropped the byte and desynced every later scan instead of asking for the rest. An
  integer that runs out mid-token already said "need more"; a float could not, because unlike
  an integer it can look complete, or look like garbage, when it is merely unfinished.
  proven_scan_f64 now flags needs_more both when a valid float might still grow (it ran to the
  buffer end, or stopped at a splittable exponent) and when a failed parse left only a float
  PREFIX - genuine garbage like "abc" is still the error it is, and does not wedge the scanner
  waiting for it to become a number. Found by the round-trip; pinned by
  tests/test_regression_scanner_float_split, which drives the split to every byte of the token.

- **proven_u16str_append_grow sealed its 2-byte terminator at the byte index, not the unit
  index.** internal.len is a byte count, so `[len]` writes the NUL at unit `2*len` instead of
  `len`. Latent under the doubling growth policy - the stray zero lands in unused slack and the
  following append re-seals the real terminator - but an out-of-bounds heap write the instant
  growth becomes exact-fit. Found by the u16str audit's poisoned-allocator repro; the invariant
  is pinned in tests/test_regression_v26_07.

## [2026-07-13] - proven_c_lib-v26.07.13a

An adversarial audit of the modules that had never had one - the scanner and the float
engine, the containers, and the platform layer. Everything below was **reproduced** before
it was fixed, and every fix has a regression test that was checked to fail against the
unfixed source.

The theme, again: **code that is correct for the input it was tested with and silently
wrong for the input it will actually meet.**

### Fixed (third audit round: the fixes from the second round)

Pointing the audit at the code the previous audit had just produced found three regressions
in it. That is the point of B-011, made twice in one day.

- **Copying a read-only file worked once and failed forever after.** Carrying the source's
  mode meant a 0400 destination - and `open(O_WRONLY)` on a 0400 file fails, so the *second*
  copy could not even open it, returned `PROVEN_ERR_IO`, and left the destination holding its
  old contents. An unwritable destination is made writable first (we are about to overwrite it
  anyway), the payload is written under 0600, and the real mode goes on at the end - so the
  contents are still never exposed under a wider mode than the original's.

- **The buffered writer remembered an inner *error* but not an inner *stall*.** A sink that
  takes nothing and reports no error - every wedged sink looks like this - made
  `proven_writer_write` return `PROVEN_ERR_IO` while leaving the writer thinking it was
  healthy, so it went on accepting writes: the receiver got `ABC`, a 27-byte hole, and `XYZ`,
  with the second write reporting success. The flush path had always treated `{OK, 0}` as a
  failure; the write path did not, and the two disagreed.

- **A symlink to a regular file was `PROVEN_FS_TYPE_OTHER` in a listing and
  `PROVEN_FS_TYPE_FILE` from `stat`.** The walk stat'd with `AT_SYMLINK_NOFOLLOW`. Two answers
  to the same question is worse than either answer, and a caller filtering a listing on
  `type == FILE` skipped files it could open and read. The walk follows now, exactly as `stat`
  does; a *dangling* link fails the follow and is still `OTHER`, which is honest - it cannot be
  opened at all.

- **`proven_writer_from_u8str` had no flush**, so a render that ran out of memory halfway left
  the string holding a valid, NUL-terminated *prefix* of the output - and `proven_writer_flush`
  answered `PROVEN_OK` on it. Found by asking whether every writer implementation keeps the same
  contract, which is the same question that found the pool refusing to free a block.

### Fixed (second audit round: the new code, the allocators, the filesystem)

- **`close()` failures were thrown away** - and `close()` is the last chance a filesystem
  has to say a write did not land. On NFS, CIFS and quota-enforcing filesystems it is the
  *only* chance: the bytes were buffered, `write()` said yes, and the refusal surfaces
  there or nowhere. `proven_fs_write_file` returned `PROVEN_OK` for a file the filesystem
  had just refused, and `write_file_atomic` went on to `rename()` the temp over the target,
  **publishing content the disk had rejected**. Reproduced with an `LD_PRELOAD` that fails
  `close()`. `proven_fs_close` now returns `proven_err_t` and is `[[nodiscard]]`; the write
  paths check it, and a failed close aborts the rename and removes the temp.

- **An atomic write exposed its contents under a wider mode.** The temp was chmod'd to the
  target's mode at the *end*, so the entire new contents of a 0600 file sat in a
  world-readable temp for as long as the write took. A watcher thread stat'ing the temp
  during a 64 MiB rewrite saw `0644`. The mode goes on before the first byte does.

- **`proven_fs_copy` widened permissions.** Copying a 0600 file produced a 0644 one - `cp`
  does not do that. The source's mode is carried across, and set before the contents go in.

- **A symlink, a FIFO, a socket or a device was reported as `PROVEN_FS_TYPE_FILE`**, which
  tells a caller it may open it and read bytes out of it. A dangling symlink cannot even be
  opened; a FIFO blocks forever on a writer that never comes. They are `PROVEN_FS_TYPE_OTHER`.

- **`proven_mmap_sync` on a PRIVATE mapping returned `PROVEN_OK` and persisted nothing.**
  A copy-on-write mapping has nothing to write back. It is `PROVEN_ERR_UNSUPPORTED`.

- **The scanner's rollback wrapped `cursor` and `length` to ~2^64** - a defect introduced by
  the pipe fix earlier the same day, and the worst kind: the whitespace refill moved the
  cursor *before* the fill that compacts the buffer, so the reported shift exceeded the
  snapshot the rollback subtracts it from. Both indices wrapped by the same amount, so every
  guard still compared true, and the next scan read `buffer[SIZE_MAX-15]`. ASan called it a
  heap-buffer-overflow; on a pipe it silently discarded the buffered bytes instead. The
  whitespace is now stepped over *before* the snapshot, where there is nothing to roll back
  to yet.

- **`{:f}` refused any double above ~1e121** with `PROVEN_ERR_INVALID_FORMAT` - a *bad format
  string* - because the fixed form was rendered into a 128-byte scratch. The number was fine;
  the scratch was not, and no output buffer the caller supplied could help. `{:.60f}` on
  1e308 (370 characters) now renders whole.

- **The buffered reader dropped the bytes of an EOF that carried them.** A reader may return
  `{PROVEN_ERR_EOF, N}` with N nonzero - the library's own `read_all` does - and the last N
  bytes of a file are still bytes. The final line of a file vanished whenever the source
  reported its end and its last bytes in the same breath.

- **The pool refused every `realloc`, including "free it" and "make it smaller".** Every call
  was `PROVEN_ERR_INVALID_ARG` - which a trait-generic caller reads as *"you passed me
  garbage"* and goes hunting for a bug in its own code. A pool genuinely cannot grow a block,
  and that is `PROVEN_ERR_UNSUPPORTED` now ("not my job"); `realloc(ptr, 0)` frees and returns
  NULL like every other allocator, and a shrink within the item size is the no-op it obviously
  is. A size the pool does not serve is `UNSUPPORTED` for the same reason.

- **The allocator trait meant different things per allocator**: `alloc(0)` was `NOMEM` on the
  heap (a lie - nothing was out of memory) and `PROVEN_OK` with a live pointer on the arena;
  `realloc(ptr, 0)` returned NULL on the heap and a non-NULL pointer on the arena, though the
  trait documents NULL; and a pure *shrink* of a non-tail arena block failed with `NOMEM` on a
  full arena, which is an absurd answer to "please use less". All three now answer identically,
  pinned by `tests/test_contract_allocator_trait`, which runs the same code against both.

- `fmt.h` claimed `PROVEN_ARG('Z')` prints `Z`. It cannot: `'Z'` has type `int` in C. A `char`
  *variable* does print as a character; the note now says which is which.

### Fixed

- **The "correctly rounded" float parser was not correctly rounded.** The exact
  big-integer fallback - the tier whose entire job is to decide, bit for bit, which way a
  decimal sitting on a rounding boundary goes - built `5^q` for `56 <= q <= 350` by taking
  the *Eisel-Lemire* table entry and shifting it left. That entry is a 128-bit mantissa
  **rounded** to 128 bits, and `5^q` is odd, so the shift can never be exact (`q=55`: the
  table says `...078124`, the truth is `...078125`). The exactness tier was comparing against a
  corrupted power of five. Every exact halfway value in that exponent window broke the tie
  in a fixed direction instead of to even, and any value within ~1e-38 of a boundary came
  out one ULP wrong - with `PROVEN_OK`. A differential run against glibc found **2,923**
  of them. `scan.h` and manual chapter 8 both promise ties-to-even, bit-identical to a
  correct `strtod`; for any input with 20+ significant digits in that range, that promise
  was false. Above the exact table, `5^q` is now multiplied, not looked up.

- **The buffered scanner could not read a pipe** - the one thing it exists for. `read()`
  on a pipe returns whatever has arrived so far; `scanner_fill` treated *any* short read as
  end-of-input and **latched** it. So a token straddling the boundary was committed
  **truncated** (a writer sending `"123"`, a pause, then `"456 789\n"` produced the integer
  **123**, reported as a successful scan), and every later scan returned `PROVEN_ERR_EOF`
  while the rest of the stream sat unread in the pipe forever. Only a zero-byte read is an
  end of input now - which is what `read()` itself has always meant by it. Regular files hid
  the bug completely: a file read is short only at real EOF.

- **A failed read was reported as a clean end of input** (scanner). `proven_sys_io_read_once`
  reports a failed `read()` as `{PROVEN_ERR_IO, 0}`, and the end-of-input test accepted any
  zero-byte result - so every `EBADF`, `EIO` and `ECONNRESET` became a tidy EOF. A stream
  that broke halfway through was indistinguishable from one that finished.

- **A map with churn grew forever.** `remove()` cannot free a bucket - an open-addressed
  table needs the tombstone - so `used` only ever rises, and the rehash it triggers doubled
  the capacity **unconditionally**, even when the live count had not moved. That is every
  cache, every session table, every work queue. Measured: 100 live entries, two million
  operations, capacity **1,048,576**, **33 MB** held. Not a leak - every byte reachable,
  every byte freed at destroy - which is precisely why no leak checker ever mentioned it.
  The rehash now grows only when the *live* set needs the room, and otherwise reclaims
  tombstones at the same capacity (same walk, same cost). The 33 MB is now 8 KB.

- **`proven_u8str_append_grow` of an empty view left the string unterminated.** The grow
  allocated the block, then delegated to `append`, which returns early on an empty view --
  before sealing the NUL. `as_cstr()` is documented as always terminated, and it read
  straight off the end of a fresh heap block (ASan confirms). `proven_u16str_append_grow`
  had the identical bug. The seal now happens where the block is allocated, as `reserve()`
  has always done.

- **The sort handed the comparator a misaligned element.** `insertion_sort` held the moving
  element in a `proven_byte_t[128]` - alignment **1** - and passed its address to the
  caller's comparator, which reads it as the element type. For any over-aligned element that
  is a misaligned typed access: UB, flagged by UBSan at every optimisation level, and a fault
  on a strict-alignment target. It never crashed on x86, which is why it survived. The scratch
  is over-aligned now, and elements aligned more strictly than the scratch take the swap path,
  which only ever shows the comparator real array elements.

- **A fixed-buffer writer that had overflowed reported success on flush**, because it had no
  flush function at all - `proven_writer_flush` returned `PROVEN_OK` for it. "Render, render,
  render, check the flush" is what every caller does, and it was told a buffer that had refused
  half the output was fine. It reports the overflow now, and a later chunk that *would* fit is
  refused as well: writing it would land it after the hole.

- **A buffered writer that had failed reported success on the next flush.** The failing
  write emptied nothing into the buffer, so `flush` found nothing to fail on and answered
  `PROVEN_OK` - and "write, write, write, check the flush", which is how almost everyone
  uses a buffered writer, reported success on a stream missing every byte. Reproduced
  against `/dev/full`. The writer is sticky now: once it has lost bytes, every later write
  and flush returns the original error.

- **The panic handler was a data race** (TSan). It is read on the `*_or_panic` allocator
  paths, which run on every thread, and written by `proven_set_panic_handler`, which a
  program may call while those threads are running. It is atomic now.

### Changed

- **The scan engine can say "I ran out of input" (`proven_scan_t::needs_more`).** On a
  complete view, "the input ran out" and "the input is wrong" are the same fact, so the
  engine reported both as a malformed input - and the buffered scanner on top of it had no
  way to tell them apart. Over a stream they are *opposite* facts: a pipe that delivered
  `-` and then, 150 ms later, `12` produced `PROVEN_ERR_INVALID_ARG`, and `key=` against a
  pipe that had so far sent `ke` produced `PROVEN_ERR_NOT_FOUND`. Both are now refilled and
  retried. A wrong byte that is actually present is still an error - the scanner does not
  wait for input that cannot fix it.

- **`5^q` is built 27 exponents at a time.** The exact fallback multiplied by 5 once per
  unit of exponent below 64, and ran exponentiation-by-squaring over full big integers above
  it. `5^27` is the largest power of five that fits in a `u64`, so `5^350` now costs thirteen
  single-limb multiplies. It matters because the (now correct) exact tier is the only way to
  build `5^q`: the hard-input parse went 3,117 ns -> **1,945 ns**, i.e. correctness cost about
  6% over the old *wrong* answer rather than 70%.

- **`proven_u8str_append_fmt` renders each argument once, not twice.** The allocation-free
  fixed-capacity path measured the whole output and then formatted it all over again - for a
  double, that is the correctly-rounded decimal engine run twice with the first answer thrown
  away. It writes as it goes now and restores the original length if it fails, so "atomic"
  still means what it said. Measured: an int/string/int line **254 ns -> 155 ns**; a double
  **545 ns -> 277 ns**. Pinned by `tests/test_contract_fmt_atomic`, because atomicity now rests
  on a rollback rather than on never having written.

- **Interior pointers are documented as perishable.** `proven_array_get(_mut)`,
  `proven_map_get(_mut)` and `proven_u8str_as_view` return pointers into the container's
  storage that the next growing operation frees. The headers now say so; all three were
  demonstrably a use-after-free waiting to happen.

- **`platform/proven_sys_time.h` no longer calls the wall clock "monotonic".** It reads
  `CLOCK_REALTIME` (Windows: `GetSystemTimeAsFileTime`) and always has. Code measuring an
  interval by subtracting two of these can get a negative duration; the header was telling
  it that could not happen.

### Added

- **`map` is HashDoS-resistant by default (B-015).** `map` hashed untrusted string keys with
  non-keyed FNV-1a, so an attacker who controls the keys could compute collisions offline and
  flood one bucket - turning the map's O(1) into O(n^2) on demand. It now hashes string keys
  with **keyed SipHash-2-4 under a per-process secret** drawn once from the OS CSPRNG, exactly
  the switch Python, Rust and the Linux kernel made for their built-in tables. `proven_map_create`
  gives you this safe default; `proven_map_create_trusted` opts into fast FNV for keys your own
  program chooses. `proven_map_hash` exposes the function a map actually uses, so the choice is
  observable (and useful for inspecting distribution). Integer keys are unaffected; on a
  freestanding target, which has no CSPRNG and no attacker model, string keys fall back to FNV.
  The per-process key is seeded exactly once even under a 64-thread race (verified under TSan);
  a map created in one process hashes a given key differently from the same map in another,
  which is the unpredictability the defence rests on.

- **`proven/random.h` - cryptographically strong OS randomness.** `proven_random_bytes` fills a
  buffer from the OS CSPRNG (getrandom / getentropy / BCryptGenRandom), returning false where
  there is none rather than handing back weak bytes. No user-visible PRNG: a fast reproducible
  generator and a secure one are different tools, and offering one under the other's name is how
  insecure tokens ship. It is what seeds map's keyed hash, and what any caller needing a key, a
  token, or a nonce should use.

- **`proven/hash.h` - hashing, organised by use case.** lowent's case study needed a
  content-addressing digest, found proven had no hash of any kind, and hand-wrote BLAKE3-256
  - "exactly the kind of code that should not be hand-rolled". There is no single "hash", so
  the module gives one primitive per job and names the job: `proven_hash_bytes` (FNV-1a) for
  your own table on trusted input; `proven_hash_keyed` (SipHash-2-4) for a table on *untrusted*
  input, where a non-keyed hash lets an attacker collide every key into one bucket;
  `proven_crc32` (IEEE, gzip/zlib/PNG-compatible, streaming) for detecting *corruption*; and
  `proven_sha256` (FIPS 180-4, streaming, with a git/sha256sum-style hex) for *fingerprinting*
  content safely against a forged match. Every one is byte-exact and endianness-independent,
  all are royalty-free, all are implemented from their specifications rather than copied, and
  each is checked against its standard's own known-answer vectors (`tests/test_unit_hash`) and
  differentially against Python's hashlib/zlib and an independent SipHash over every length to
  300. The second feature written test-first (`TESTING.md` section 5.1).

- **`proven_fs_walk`** - recursive, pre-order directory iteration that **cannot loop and cannot
  escape**. The manual had been telling callers to guard against symlink cycles themselves ever
  since the walk learned to follow links; this is the guard. It never descends *through* a
  symlink (the symlinked directory is still reported - it exists - it is simply not entered),
  which buys both guarantees at once: a link to an ancestor cannot loop it, and a link anywhere
  else cannot walk it out of the tree you asked about. It also carries the `(dev, ino)` of every
  directory on the current path, for the loops a symlink is not needed for. A directory it cannot
  read is **reported** - `proven_fs_walk_next` returns that directory's error with the entry
  naming it, and the walk goes on - because a tree walker that silently skips an unreadable
  subtree is how a backup misses files and reports success. Memory is bounded by **depth**, not
  breadth: one handle and one `(dev, ino)` per level, plus a single reused path buffer.

  This is the first feature written under the test-first rule (`TESTING.md` section 5.1): the
  contract and a failing test in one commit, the implementation in the next, and then the
  standing adversarial audit (section 5.2). Between them they caught, before and after it shipped: the
  first draft of the contract ("follow, but stop at a cycle") quietly walking all of `/tmp`; a
  300-level tree silently truncated at 256 and reported as a clean end-of-walk; a `readdir()`
  failure reporting the whole path instead of the directory name and a depth one too high; and
  a **TOCTOU escape** - a directory swapped for a symlink between being listed and being
  entered was followed out of the tree, until the descent was made fd-relative and
  `O_NOFOLLOW`. Every one is pinned by a regression test verified to fail against the code
  before its fix.

- `tests/test_regression_float_exact_pow5`, `tests/test_regression_scanner_short_read`,
  `tests/test_regression_map_churn`, `tests/test_contract_sort_alignment`,
  `tests/test_contract_fmt_atomic`, and an empty-view NUL-seal section in
  `tests/test_regression_v26_07`.

## [2026-07-12] - proven_c_lib-v26.07.12i

Closes B-005, B-009 and B-010.

### Added

- **The format spec grammar grew the things it was missing.** It supported exactly
  four: fill, align, width, and lowercase `x`. Now:

  ```text
  {:[[fill]align][sign][#][0][width][.precision][type]}
  ```

  - **Float precision**: `{:.3}`, `{:.0}`, `{:f}` (fixed), `{:g}` (shortest
    round-trip). This is the one that mattered. Every float came out with **exactly six
    decimals, forever**, so a float column could not be aligned - 12.5 rendered nine
    characters wide and 100.0 rendered ten, and the column broke. The exact engine could
    always do precision; the `{}` grammar simply could not reach it.
  - **Bases and case**: `{:x}` `{:X}` `{:o}` `{:b}`, with `#` for the `0x` / `0X` /
    `0o` / `0b` prefix. A conventional uppercase hex dump was impossible before.
  - **Sign**: `{:+}` and `{: }`. Zero-padding goes *between* the sign and the digits -
    `{:+08}` on 42 is `+0000042`, never `0000+42`.
  - **`char` and `bool` arguments.** `PROVEN_ARG('Z')` printed `90`; there was no way
    to emit a single character at all. A `bool` renders `true` / `false`.

- **`PROVEN_ARG_OF(&obj, render)`** - the formatter is no longer a closed set. `PROVEN_ARG`
  is built on `_Generic`, which cannot be taught a type it was not told about at compile
  time, so a user struct could not reach `{}` at all: you pre-rendered it into a scratch
  string (an allocation and a copy per value, in the logging path, which is the one path
  that must keep working when allocation is what has failed) or you printed the fields one
  at a time and gave up on aligning the column.

  A renderer takes a sink, not a buffer, so it composes - it may call the formatter again.
  And the formatter runs it **twice**, once against a counting sink, which is what lets
  `{:>20}` align a user type exactly as it aligns an int with nothing allocated. A renderer
  whose two passes disagree is an error rather than a silently misaligned field, and a spec
  the library cannot interpret for your type (`{:x}`, `{:.2}`, `{:+}`) is refused rather
  than guessed at. Closes B-010.

- **`proven_fs_dir_open` / `_next` / `_close`** - streaming directory iteration.
  `proven_fs_list` reads the whole directory before the caller sees any of it. Measured
  on 20,000 entries: 80 ms and **+1,664 KB** resident, nothing visible until the last
  one. The iterator: 64 ms and **+0 KB**. The entry name is borrowed from the
  iterator's storage, which is what lets a huge directory be walked without an
  allocation per entry.

- `tests/test_unit_fmt_spec`, `tests/test_regression_stream_partial_write`, and
  directory-iteration coverage in `tests/test_unit_fs_position_and_sync`.

### Changed

- **A writer's `write_fn` now returns how many bytes the sink took**
  (`proven_result_size_t`), not just success or failure, and `proven_writer_write_partial`
  exposes that count to callers. The old trait said "consume the whole chunk or fail",
  which is a promise a pipe, a socket, or a filling disk cannot keep - so no correct sink
  could be written against it. `proven_writer_write` still means all-or-nothing; it loops.

- **The PAL directory walk reports failure.** `proven_sys_fs_dir_step` returns 1 / 0 / -1
  (entry / end / failure) in place of a bool, because `readdir()` returns NULL for both
  "the directory ended" and "the read failed", and errno is the only thing that tells
  them apart.

### Fixed

- **The buffered writer duplicated bytes on a partial write.** A sink that accepted
  4096 of 6000 bytes and then failed left the whole buffer in place, and the next flush
  re-sent it from the start: the receiver got **10,096 bytes, with the first 4096
  twice**, and no way to detect it. The flush now advances past the bytes the sink
  acknowledged and keeps only the unsent tail. Losing data is bad; silently doubling it
  is worse.

- **A failed read looked like a clean end of file.** The buffered reader had nowhere to
  put an error, so a source that broke mid-file set `eof` and the caller saw a complete,
  successfully-read file. It carries the error now. A file truncated by a disk error and
  a file that simply ended are not the same fact.

- **`{:f}` did not force the fixed form.** It set the SIMPLE policy and the dispatcher
  then ignored it, switching to scientific above 1e18 and below 1e-4 anyway - so `{:f}`
  on `1e20` rendered `1.000000e+20`, and `{}` and `{:f}` were byte-identical for every
  input in the language. The exact fixed-point engine was there the whole time; nothing
  called it.

- **A failed directory read was reported as end-of-directory.** `proven_fs_dir_next`
  mapped a NULL `readdir()` to `PROVEN_ERR_EOF` whether the directory had ended or the
  disk had failed, so a listing cut short by an I/O error was indistinguishable from a
  complete one. That is how a backup silently skips files. It is `PROVEN_ERR_IO` now,
  and `proven_fs_list` propagates it instead of returning half a directory.

- **The float engine silently rewrote precision 0 to 6.** `{:.0}` on 3.7 gave
  `3.700000`. "No decimals" is what `%.0f` means everywhere, and answering it with six
  is the same disease as accepting a spec and then ignoring it: the caller asked for
  something, got something else, and was told it worked.

- **A wide zero-fill was silently truncated.** The first version of the new integer
  renderer assembled the padded number in a fixed 128-byte buffer, so `{:#0200x}` - a
  legal request, since the parser allows a width up to 10000 - produced **127
  characters and returned PROVEN_OK**. The padding is now emitted through the same path
  that already knows how to write N of something without holding N of it.

## [2026-07-12] - proven_c_lib-v26.07.12h

Steps 4-6 of RFC-0003: the keystone. Closes B-007 and B-008.

### Added

- **`proven_writer_t` and `proven_reader_t`** (`include/proven/stream.h`). There was no
  stream abstraction at all. The formatter's only sink was a `proven_u8str_t`; a file
  was a `proven_file_t`; the two scanners read two other things again. Four types, four
  function families, no common interface - so you could not write one
  `serialize(sink, value)` that worked over both memory and a file, and you could not
  format into a file at all.

  Both are small vtables passed by value, modelled on `proven_allocator_t`, with sinks
  over a file, an owned string, and a fixed caller buffer; sources over a file and over
  bytes you already have; and buffered adapters for each.

  **Buffering uses memory you supply**, exactly like `proven_arena_create`. There is no
  hidden global buffer - which means there is no destructor to flush it for you, and
  you must flush before it goes out of scope. In exchange, the logging path never
  allocates, and a program logging its way out of an out-of-memory condition can still
  log.

- **`proven_fmt_to_writer_impl`, `proven_fprint`, `proven_fprintln`** - format straight
  into a writer, through a stack scratch buffer. No allocation.

- **`proven_reader_read_line`.** Reading a file line by line was impossible: the only
  route was loading the whole file and splitting by hand. Two contracts are pinned by
  tests because a naive implementation gets them wrong: the **final line with no
  trailing newline is still returned** (dropping it is how the last record of a file
  goes missing), and a **line too long for the buffer is an error, not a truncated
  line** (a truncated line handed back as if it were whole is a corruption the caller
  cannot detect).

- `tests/test_unit_stream`, and `manual/examples/ex_05_stream.c` - one serializer
  writing into a string, a fixed buffer and a file, then reading it back line by line.
  Compiled and run by the build.

### Fixed

- **`proven_print` no longer allocates.** It built a fresh heap `proven_u8str_t` for
  *every* call: ten thousand log lines meant ten thousand mallocs and ten thousand
  frees, on the logging path - the one place an allocation is least welcome. It now
  formats into a stack buffer and only reaches for the heap if the line will not fit.

  Measured, 10,000 lines: `malloc()` **10,000 -> 0**. A buffered writer over 8 KiB of
  caller memory takes it further: `write()` **10,000 -> 24**, `malloc()` **0**.

  `proven_print` remains one syscall per line by design. Buffering it would require
  hidden global state, which this library does not have; a caller who wants the 24
  builds a buffered writer and says so.

### Changed

- `stream.h` is hosted-only - it sits on `fs`. The freestanding build excludes it.

## [2026-07-12] - proven_c_lib-v26.07.12g

Steps 1-3 of RFC-0003. Subtraction first, then the two things
the library simply could not do.

### Removed

- **The hand-written syscall assembly.** `platform/proven_sys_io.c` implemented read,
  write and seek in inline assembly, one raw-syscall path per architecture: x86_64,
  i386, aarch64, plus an opt-in ARM32 path. It bought nothing - `proven_sys_fs.c` in
  the same library already called libc's `open`, `read`, `write` and `close`, so libc
  was always linked and always doing file I/O.

  What it cost was real. Three of the four paths could not be verified on a machine
  without the cross-toolchains, which is most machines. And because the console path
  issued raw `syscall` instructions, **standard tracing tooling was blind to every one
  of this library's console writes** - an LD_PRELOAD interposer counted zero of
  `proven_println`'s ten thousand. It now counts all of them.

  Removing it changed no behaviour: forcing every branch into the POSIX fallback passed
  12 of 12 I/O tests byte-identically before the change was made.
  `tests/test_portability_source_contracts` now *forbids* the assembly rather than
  requiring it.

### Added

- **`proven_fs_seek`, `proven_fs_tell`, `proven_fs_truncate`, `proven_fs_pread`,
  `proven_fs_pwrite`.** None of these existed. Truncating a file meant reading all of
  it and rewriting the part you kept - an O(n) copy for an O(1) operation.

  A handle that cannot seek - a pipe, a FIFO, a terminal - returns
  `PROVEN_ERR_UNSUPPORTED`, **not** `PROVEN_ERR_IO`. Not being seekable is a property
  of the thing, not a failure of the call, and code that adapts to it has to be able to
  tell them apart.

  `pread` and `pwrite` do not move the file position. That is the whole point: two
  readers sharing a handle cannot race on a cursor that neither of them moves.

- **`proven_fs_sync`, `proven_fs_sync_dir`, `proven_fs_write_file_durable`.** The
  library imported no `fsync` and no `fdatasync` - a caller who wanted their bytes on
  the disk could not ask **at any price**.

  `write_file_durable` does the three steps in the only order that works: fsync the
  temp file, rename it over the target, then fsync the directory. Atomicity and
  durability are different promises, and conflating them is how data gets lost:
  `write_file_atomic` guarantees a reader never sees a half-written file, and says
  nothing about a power cut. Syncing the file but not the *directory* leaves a window
  in which the bytes are safe and the name that points at them is not - which is
  exactly the corruption an atomic write exists to prevent.

  It is slow, and it is meant to be. It waits for the storage device, twice.

- `tests/test_unit_fs_position_and_sync` - covers all of it, including the contracts
  that are easy to get wrong: a FIFO seek is `UNSUPPORTED`, `pread`/`pwrite`/`truncate`
  leave the position alone, growing a file zero-fills, and a durable rewrite still
  preserves the target's permissions and leaves no temp debris.

### Fixed

- `proven_sysio_flush` no longer calls `FlushFileBuffers` on Windows. It did nothing on
  POSIX and forced a full disk sync on Windows: one API, two meanings, neither of them
  what "flush" promised. It now does nothing everywhere, and durability is its own
  explicit call that a caller pays for knowingly.

## [2026-07-12] - proven_c_lib-v26.07.12f

Two audits went looking for weakness in the formatter and the I/O layer. They found
several things that were quietly wrong - fixed here - and one thing that is missing,
which is now designed rather than patched: see RFC-0003.

### Fixed

- **`{:08}` was accepted and silently wrong.** The `0` was eaten as the first digit of
  the width, so `{:08}` on 42 produced `"      42"` - space-padded, eight wide, no
  error - and `{:08x}` produced `"      2a"`. That is the spelling every C, Python and
  Rust programmer reaches for. A near-miss that is accepted and quietly does the wrong
  thing is worse than one that is rejected. A leading zero now means zero-fill; an
  explicit fill still wins.
- **A format spec the argument could not honour was ignored.** `{:x}` on a double
  printed `3.500000`; on a string it printed the string. The request was parsed and
  dropped on the floor, and the call reported success. It is now
  `PROVEN_ERR_INVALID_FORMAT`.
- **`proven_sysio_flush`'s documentation was a lie.** It claimed to flush an internal
  buffer to the OS. There is no buffer: on POSIX it is a single `ret` instruction, and
  on Windows it is `FlushFileBuffers` - a full disk sync. One API, two meanings,
  neither of them the promised one. The header now says exactly that, and says not to
  use it.
- **`proven_arg_f64`'s documentation was wrong twice.** It is not round-half-up (it is
  correctly rounded, ties-to-even, matching `printf("%.6f")`), and the form is not
  always fixed-point (`5e-7` renders as `5.000000e-07`, not `0.000000`).
- Six more false claims found while making the manual's code compile: the pool's
  `item_align` is an upper bound, not an exact match; the panic fallback is `while(1)`
  on non-GCC compilers; the buffered scanner *does* refill and retry rather than
  failing on a token that reaches the end of the buffer; `proven_fs_stat_t.created_at`
  is always 0; `PROVEN_FS_TYPE_OTHER` is never produced; and `src/proven/time.c` *is*
  compiled in freestanding builds (only the clock backend is absent).

### Added

- **RFC-0003** - the design for what is missing, with the
  measurements behind it. The short version: **there is no stream abstraction.** No
  `proven_writer_t`, no `proven_reader_t`. The formatter's only sink is
  `proven_u8str_t`, so you cannot format into a file; there is no line reader, so you
  cannot read a file line by line without loading all of it; and `proven_println`
  issues **10,000 `write()` syscalls and 10,000 mallocs for 10,000 lines** (stdio: 47
  syscalls, 0). The logging path allocates - the one place an allocation is least
  welcome. Seven backlog items (B-004 ... B-010) and a ten-step plan, ordered so that
  each step is useful on its own.
- `tests/test_regression_fmt_spec_silently_wrong` - pins both silent formatter
  defects. Verified to fail against the pre-fix source.
- **The build now compiles every code block in the manual.** `nob` extracts each `c`
  block, wraps it in a function body, and syntax-checks it. A chapter whose code stops
  compiling stops the build.

### Changed

- **Every code block in the manual is now real.** Of ~190 fenced `c` blocks, four could
  be compiled before this cycle. Every one is now either a compiled-and-run program
  from `manual/examples/`, a fragment the build syntax-checks, or a `text` fence for
  the things that are not runnable code (signature listings, struct listings,
  deliberate counter-examples). Closes B-002.

## [2026-07-12] - proven_c_lib-v26.07.12e

### Added

- **Manual chapter 8, sections 7-13** - the scanner half of the chapter, which had
  never been written. The chapter listed thirteen sections and ended at a bare
  `## 7. Scanner data model` heading. Closes **B-001**.

  It was written against *measured* behaviour, not against the header, and that is
  how the surprising parts came to be documented at all:

  - `proven_scan_i64("0x10")` is the integer **zero**, cursor at 1. The integer
    scanners are decimal only - no hex, no octal, no base prefix.
  - `"1e309"` is `PROVEN_ERR_OVERFLOW`, but `"1e-400"` is `PROVEN_OK` with the value
    `0.0`. The asymmetry is deliberate: underflow to zero *is* the correctly rounded
    answer, while overflow has no correct finite answer at all.
  - `proven_scan_u64("-1")` is rejected rather than wrapping to a huge unsigned
    value - which is how a bounds check gets defeated.
  - **The structural scanner is not transactional.** When a literal fails to match,
    the placeholders *before* the mismatch have already been written through: the
    call returns `PROVEN_ERR_NOT_FOUND` and your destination holds a value anyway.
    On failure, treat every destination as clobbered.
  - Trailing input is **not** an error. The scanner matches what you asked for and
    stops; it does not police what you did not ask about.

- `manual/examples/ex_08_scan_recovery.c` - provokes every scan error code on
  purpose, including the non-transactional failure. Compiled and run by the build.
- `tests/test_docs_manual_ch08_contracts` - asserts each of the 18 behaviours
  chapter 8 states as fact. Prose is where a contract goes to drift; this one
  cannot. A false claim fails the build and names itself.

## [2026-07-12] - proven_c_lib-v26.07.12d

The manual's examples are now programs, the tests are named for what they check,
and the testing policy says out loud how this project actually develops.

### Added

- `manual/examples/` - eleven complete programs, one per topic the manual teaches.
  The build driver compiles and **runs** every one of them, under every sanitizer
  mode. They are written the way a caller writes code: explicit allocator, real
  error handling, a destroy for everything owned.
- `tests/test_docs_manual_examples` - requires every example the manual prints to
  be one of those programs, quoted verbatim; fails the build if a chapter and its
  example disagree, if a chapter quotes an example that does not exist, or if an
  example exists that no chapter shows.
- `TESTING.md` - the testing policy: the naming scheme, what each test class
  is *for*, the rules a new test must satisfy, and an honest account of how this
  project develops. It records plainly that this is not TDD: every commit that
  adds a test also changes source in the same commit, and there is not one where a
  failing test lands first.
- the maintainers' backlog - a **tracked** backlog. The repository had `BACKLOGS.md` and
  `TODO.md`, but both are gitignored: a private queue nobody else can read and no
  commit can reference. Known work that lives on one machine is not tracked work.

### Changed

- **Tests are renamed for what they check.** `test_phase1` ... `test_phase22` encoded
  the order they were written in, which is the one fact about a test nobody needs.
  Every test is now `test_<class>_<subject>`, where the class is one of `unit`,
  `contract`, `regression`, `differential`, `portability`, `stress`, `docs`,
  `bench`. 75 files renamed.
- **The test catalog has no numbers.** It ran `1..50` with `7a`, `30a`, `30b`,
  `30c`, `40a` wedged in wherever something new arrived - and five of its entries
  described files deleted months earlier. The filename is the identifier now, and
  the catalog is grouped by class.

### Fixed

- manual chapter 3 listed `proven_u8str_t` without its `borrowed` field, and told
  readers to use `internal.size` for the length. There is no `size` member -
  `proven_buf_t` is `ptr` / `len` / `cap` - so code following the manual did not
  compile.
- manual chapter 5 never said how end-of-file is reported. `proven_fs_read`
  returns `PROVEN_ERR_EOF`, not a zero-byte success, so the obvious read loop
  (`if (r.value == 0) break;`) never takes that branch and treats the end of the
  file as an I/O failure. The chapter now says so, and the worked example shows the
  correct shape.
- manual chapter 5's `proven_fs_stat_t` listing claimed a symlink file type.
  `proven_fs_type_t` has only `_FILE`, `_DIR` and `_OTHER`.

### Known

Two items are registered in the maintainers' backlog rather than rushed:

- **B-001** - manual chapter 8 ends mid-chapter at a bare `## 7. Scanner data
  model` heading. Sections 7-13 are in the table of contents and absent from the
  document: roughly half the chapter, and the half covering the scanner.
- **B-002** - of the manual's ~190 fenced code blocks, four could be compiled
  before this release. Eleven are now real programs; the rest are still sketches
  that reference imaginary helpers. They are being converted chapter by chapter,
  with the mechanism already in place to keep each finished chapter finished.

## [2026-07-12] - proven_c_lib-v26.07.12c

A documentation-currency release, plus the API-surface gap that the sweep turned up.

### Added

- 25 missing `xcv_*` aliases. `include/proven/alias_xcv.h` claims to cover the
  public API and did not: three functions added in v26.07.12b had no alias, and
  22 more had been missing for months - among them `proven_fs_write_all`,
  `proven_panic`, `proven_strtod`, `proven_pool_destroy` and the `sysio` scanner
  entry points. An alias layer that covers most of the API is worse than none:
  the caller finds the gaps one compile error at a time, at whichever call site
  happens to need the one function nobody aliased. The layer now covers all 203
  public functions.
- `tests/test_alias_completeness` - parses the public headers and the alias
  header and fails the build if any public function has no alias. `test_alias_smoke`
  could never have caught this: it hand-picks a subset of aliases and only checks
  that they compile, so it cannot notice one that is absent. This is the only way
  a list like that stays true.
- Two tests that existed on disk but were never registered in `nob.c` -
  `tests/test_float_format_shortest_roundtrip` and `tests/test_float_parse_benchmark` -
  are registered and now actually run. Both pass.

### Fixed

- `proven_array_sort`'s header comment still described it as "a robust quicksort".
  It is an introsort, and the two properties that matter to a caller - the
  O(n log n) guarantee, and duplicate keys being the fast case rather than the
  quadratic one - were documented nowhere a caller would look.
- The allocator's alignment-class contract was undocumented. v26.07.12b made the
  heap allocator route `align <= alignof(max_align_t)` through malloc/realloc (so
  growth can happen in place) and over-aligned requests through the aligned
  family. A block must therefore be reallocated and freed with the alignment it
  was allocated with - a real obligation on callers that existed only as a comment
  in a `.c` file. Now stated in `allocator.h`, `platform/proven_sys_mem.h`, and
  manual chapter 2.
- `docs/float-correctness-and-performance.md` still said the parser used
  `long double` to seed its exponent estimate. It has not since v26.07.12b; the
  whole engine is integer-only now, formatter and parser alike.
- `proven_fs_stat`'s `perms` field is documented as carrying only the nine
  permission bits, and the manual now says why that changed: it used to hand back
  the raw `st_mode`, whose file-type bits `proven_fs_chmod` rejects, so the
  obvious round-trip failed for every real file.
- `TEST.md` claimed 48 hosted tests (there are 75), documented five test files
  that were deleted months ago, and never mentioned five that exist. It now
  matches the tests on disk and the registry in `nob.c`.
- `manual/manual-07-alias-xcv-index.md` was missing 37 aliases and 340 of its 379
  rows had the wrong line number. Regenerated from the header, and the line-number
  column is gone: it was wrong after every alias inserted above it, which is worse
  than not having the column.
- `manual/manual-01-foundation.md` showed a stale `PROVEN_VERSION_NUM` and suffix.
- `CHECKLIST.md` told the maintainer to sync the version string in `SPEC.md` and
  `docs-site/index.html`, neither of which exists, and its "Active Task" was work
  finished several releases ago.
- References to `docs/internal/` now say plainly that it is maintainer-local and
  not part of the published repository, instead of reading as a path the reader
  could follow.

### Changed

- README states where the platform boundary stops - the PAL covers memory,
  filesystem, time, mmap, environment, console I/O and threads, and does *not*
  cover process control, terminal control, or networking - and names the
  deliberate non-goals (hashing, path manipulation, argument parsing, logging).
  A boundary you have to discover by running into it is a worse boundary than one
  that is written down.
- README documents the whole-file I/O added in v26.07.12b and the sort's
  guarantees, in both language halves; the Korean quick start now matches the
  English one.

## [2026-07-12] - proven_c_lib-v26.07.12b

### Fixed

- `proven_array_sort` was quadratic on duplicate keys. The Lomuto partition used
  a strict `cmp(x, pivot) < 0` test, so every element *equal* to the pivot went
  into the right partition; on a low-cardinality key - a status column, an enum,
  a bucket id - the split collapsed to 1/(n-1). Sorting 100,000 identical
  `int32` keys took **10.6 seconds**. A caller sorting data an attacker can shape
  had a denial of service, not merely a slow path. Replaced with an introsort:
  a Bentley-McIlroy three-way partition (so an equal run is final and never
  recursed into, and every element is compared exactly once), an insertion-sort
  cutoff, and a heapsort fallback past a depth of `2*log2(n)` - which is what
  makes the O(n log n) bound a guarantee rather than a hope, since
  median-of-three alone can still be driven quadratic.
- A `proven_job_system` worker could exit leaving an accepted job unrun. A
  submitter that passed `begin_submit` before the close can have claimed its slot
  with the enqueue CAS without yet publishing `cell->sequence`, which to a
  dequeuer is indistinguishable from an empty queue. The last worker could
  therefore exit, the submitter then publish, and `proven_job_submit` return true
  for a job nobody would ever run - while `proven_job_system_destroy`, documented
  to block until the queue is exhausted, returned. A worker now leaves only once
  no submitter is in flight *and* the queue is still empty when re-checked.
- `proven_fs_read_all` allocated twice the file size for every regular file: the
  buffer was seeded to the exact reported size, so the read loop filled it and
  then had to grow before it could issue the read that would observe EOF. Peak
  memory was 3x the file. EOF is now confirmed with a one-byte probe, and the
  buffer grows only if the source really does outrun its reported size.
- `proven_fs_read_all_u8str` started from a one-byte buffer for any source that
  reports no size: the chunk fallback tested the capacity, which is never 0 once
  a terminator byte is reserved. Reading `/proc/self/status` took 12 reallocs.
- `proven_fs_write_file_atomic` widened permissions. The temp sibling is created
  with `0666 & ~umask` and `rename` carries its mode onto the target, so
  atomically rewriting a `0600` key file republished it as `0644`. The target's
  mode is now copied onto the temp before the rename.
- `proven_fs_write_file_atomic` failed on legal long filenames: a 250-character
  basename - which `proven_fs_write_file` accepts - made the temp sibling exceed
  `NAME_MAX`. The copied stem is now trimmed to leave room for the suffix.
- `proven_fs_stat` put the raw `st_mode` into `perms`, a field typed
  `proven_fs_perms_t`. `st_mode` also carries the file-type bits, and
  `proven_fs_chmod` rejects any bit outside the nine it supports - so
  `chmod(path, stat(path).perms)`, the obvious use of the field, returned
  `PROVEN_ERR_INVALID_ARG` for every real file. `perms` is now masked to the low
  nine bits.

### Changed

- The decimal parser's exponent-bounds estimate no longer uses `long double`,
  the one type in C whose width differs across the targets this library builds
  for (80-bit on x86, 128-bit on aarch64, plain 64-bit on armhf and MSVC). The
  estimate happened to come out identical on all of them - verified over the
  entire input range it can see - so nothing was ever wrong, but a
  correctness-critical path had no business depending on it, and on a soft-float
  target it pulled in libgcc routines for no reason. Replaced with an integer
  fixed-point computation, bit-identical to the exact `floor(k * log2(10))` for
  every k in range, and verified to produce byte-identical parse results over
  3,000,000 randomized decimal inputs.
- `proven_fmt` appends literal text in runs instead of one character at a time.
  Each literal character used to cost a checked add, an out-of-line one-byte
  move and a NUL reseal - twice, since the format string is walked once to
  measure and once to write. A 101-character literal went from 1322 ns to 166 ns;
  a four-argument log line from 998 ns to 307 ns.
- `proven_map_set` no longer probes the same chain twice. It validated the map,
  then `set_with_scratch` validated it again, then walked the probe chain looking
  for an existing key, then called `map_insert_no_grow` - which walks the same
  chain and already overwrites a key it finds. The probe is now taken only when
  the map is about to grow, where it still saves an unnecessary rehash. 500k
  int inserts: 215.5 ns -> 190.2 ns per op.
- Sorting wide elements is faster: `swap_elements` takes a bulk-copy branch above
  16 bytes instead of swapping a byte at a time. 100k 48-byte structs:
  59.2 ms -> 16.2 ms.

## [2026-07-12] - proven_c_lib-v26.07.12a

### Fixed

- `proven_fs_read_all` silently returned an empty buffer for any source whose
  size cannot be measured up front. `proven_sys_fs_size` reports 0 for anything
  that is not a regular file, and `read_all` used that 0 as its buffer size, so
  reading a FIFO, a character device, or a `/proc` entry succeeded with zero
  bytes and dropped the contents. `proven_fs_size("/proc/self/status")` is
  `0`/`PROVEN_OK`, so a 1516-byte file read as empty. `read_all` now reads to
  EOF and uses the reported size only to seed the initial capacity: a regular
  file is still one allocation and one pass, an unmeasurable source is read
  correctly, and a regular file that grows mid-read is no longer truncated.
- Stack buffer overflow formatting a `proven_datetime_t` with a negative year.
  `year` is `proven_i32`, but it was cast to `unsigned long long` before
  conversion, so `-1` became `18446744073709551615` - twenty digits plus a NUL
  into a twenty-byte scratch buffer (ASan: stack-buffer-overflow in `itoa_raw`).
  The year now renders with its sign, and the scratch holds any 64-bit value.
- `proven_sysio_scanner_scan_impl` corrupted the stream when it rolled back a
  failed scan. `scanner_fill` compacts the buffer, but the rollback restored the
  cursor and length captured *before* that compaction, so the restored indices
  described different bytes: one byte was dropped from the front of the stream
  and one byte - already returned to the file by the rewind - was read twice.
  The rollback now accounts for how far the buffer moved. On a non-seekable
  input, where the rewind cannot succeed, the bytes already read are kept
  buffered instead of being discarded.
- `proven_u8str_reserve` and the growth path of the formatter left `ptr[len]`
  uninitialized. Both allocate, and allocators do not return zeroed memory, so
  reserving on a zero-initialized string - or formatting something that produces
  no output - broke the NUL seal that `proven_u8str_as_cstr` is documented to
  rely on, and `proven_u8str_is_valid` rejected the result. Both paths now seal
  the terminator.
- `proven_pool_init` published `bin_cap` before allocating the bin behind it, so
  a failed init left a pool claiming slots it did not have. The free trait tests
  `bin_len < bin_cap` and then writes `bin[bin_len]`, which with `bin == NULL` is
  a null write. `bin_cap` is now set only after the bin exists.
- Unchecked `count * size` arithmetic in `proven_sysio_scanner_scan_impl`, a
  public entry point that takes `args_count` from the caller. It is now routed
  through `PROVEN_CKD_MUL` like every other size computation in the library.

### Added

- `proven_fs_read_all_u8str`: the whole-file read most callers actually want,
  returning a NUL-terminated owned `proven_u8str_t` so `proven_u8str_as_view` and
  `proven_u8str_as_cstr` work on the result without a second copy. The terminator
  slot is reserved up front, so it costs no extra allocation over `read_all`.
- `proven_fs_write_file`: one-call create-or-truncate whole-file write, the half
  of the API that was missing next to `read_all`.
- `proven_fs_write_file_atomic`: writes through a sibling temp file and renames
  it over the target, so a concurrent reader never observes a half-written file.
  Atomic with respect to readers, not durable across power loss - proven exposes
  no fsync, and the header says so.
- `[[nodiscard]]` on `proven_sysio_scanner_scan_impl` and
  `proven_sysio_scan_chunk_impl`. `proven_sysio_print_impl` is deliberately left
  unannotated: `proven_print` expands to it and is used as `printf` is.

### Changed

- `proven_sys_mem_realloc` can now grow a block in place. Every allocation used
  to go through `posix_memalign` / `_aligned_malloc`, which cannot be handed to
  `realloc()`, so growth always paid a full copy. Requests at or below
  `alignof(max_align_t)` - every string, buffer, and byte array in the library --
  now come from `malloc` and grow through `realloc`, which for large blocks
  remaps pages instead of copying them. Over-aligned requests keep the aligned
  path. Windows keeps every block on the aligned family (`free` and
  `_aligned_free` are not interchangeable, and the free trait is not told the
  alignment) and uses `_aligned_realloc`. Failure atomicity is unchanged.
  Measured, with every byte of the buffer written: growing a buffer to 256 MiB by
  doubling went from 0.69s to 0.32s (2.1x); 200k small allocations with six
  reallocs each went from 0.05s to 0.035s (1.4x).

## [2026-06-24] - proven_c_lib-v26.06.24b

### Fixed

- Build break on older GCC under the `-std=c2x` fallback: `src/proven/job.c`
  used `alignof` without `<stdalign.h>`. `alignof` is a first-class keyword only
  in C23; under the documented `-std=c2x` fallback (and C11/C17) it is a macro
  that `<stdalign.h>` provides. On a compiler new enough to keyword-ify `alignof`
  under c2x (e.g. GCC 14) it built anyway, which is why builds on newer toolchains
  did not catch it; on an older GCC the c2x fallback failed to compile at
  `job.c:111`, taking down the whole hosted build. Reported by an external tester
  whose default GCC fell back to c2x (their clang regression / ASan / UBSan /
  freestanding runs passed).
- Fix is centralized: `<stdalign.h>` is now included from `include/proven/types.h`,
  the foundation header every translation unit pulls in, so all `alignof`/`alignas`
  users are covered regardless of their own include list. This also closes the same
  latent gap in `fmt.c`, `pool.c`, and `sysio.c` (which previously relied on
  transitive includes). Verified: `alignof` via `proven/types.h` compiles even
  under `-std=c11` (where it is not a keyword); full gcc build, `strict-error`, and
  `freestanding` gates pass.

## [2026-06-24] - proven_c_lib-v26.06.24a

### Changed

- Documentation release (no library code changes). Brought the manuals and README
  current with v26.06.22a and added deep-dive sections to the chapters:
  - `manual/manual-04`: how the hash map works internally (bucket layout,
    FNV-1a / bit-mix hashing, linear probing, tombstones, the 3/4 load factor and
    rehash, the three key modes, and the `set_with_scratch` alias case).
  - `manual/manual-06`: the job system's concurrency model (atomic MPMC ring,
    lifecycle state machine, memory-visibility via the destroy/join sync point) and
    the stackless-coroutine expansion with the "locals do not survive a yield" rule.
  - `manual/manual-02`: how the pool's recycle bin works, with misuse cases.
  - `manual/manual-08`: an "Inside the engine" section for the float parse tiers
    (Clinger / Eisel-Lemire / exact big-integer) and the two formatters (Grisu3 +
    Dragon4 shortest, exact integer `%f`/`%e`).
  - `manual/manual-03`: the `proven_u8str_t` internal layout (`proven_buf_t internal`
    + `borrowed`) with a borrowed-string counter-example.
  - `manual/manual-05`: `proven_fs_stat_t` now documents `uid`/`gid`.
  - `manual/manual.md`: corrected the arena ownership row (caller-backed bump
    pointer, not an owner); header map adds `config.h`, `float_parse.h`,
    `float_format.h`, `float_config.h`.
- Moved the internal-only docs (`docs/internal/`: benchmarks, RFC drafts, overhaul
  plans) out of the repository into the private workspace and gitignored the path.

## [2026-06-22] - proven_c_lib-v26.06.22a

### Added

- `proven_fs_stat` now exposes file ownership: `proven_fs_stat_t` gains
  `unsigned long long uid` and `gid`, populated from `st_uid` / `st_gid` on
  POSIX and set to `0` on Windows (which has no POSIX ownership). The sys-level
  `proven_sys_fs_stat_t` carries the same two fields. Resolves the prov_text_editor
  enhancement request (REPORT.md, 2026-06-19) that blocked the file browser's
  owner/group columns. Verified in `tests/test_phase14_fs_advanced.c` (uid/gid
  equal `getuid()`/`getgid()` for a just-created file on POSIX).

## [2026-06-21] - proven_c_lib-v26.06.21a

### Fixed

- `map.c`: silenced a `-Wunused-parameter` warning on the `map` argument of
  `map_key_is_valid`. Its only use is the hardened overlap check, which is
  compiled out on `-DNDEBUG` non-hardened builds, so downstream release builds
  (`-Wall -Wextra -DNDEBUG`) saw the warning. Added `(void)map;`. Reported via
  `REPORT.md`.

### Changed

- Synced the version string to `proven_c_lib-v26.06.21a` across
  `include/proven/version.h`, `README.md`, `TEST.md`, and the `manual/`
  chapters. Also corrected the `manual-01` version-macro example, whose
  `STRING`/`NUM`/`SUFFIX` lines had drifted out of sync with each other.

## [2026-06-18] - proven_c_lib-v26.06.18b

### Added

- `proven_mem_move(dst, dst_cap, src_view)` (`memory.h`): a bounded,
  overlap-safe byte move with the same guards as `proven_mem_copy` (overflow ->
  `PROVEN_ERR_OUT_OF_BOUNDS` without writing, null with size -> `INVALID_ARG`,
  zero size -> no-op). Lets downstream code drop libc `memmove` for overlapping
  array-element shifts. XCV alias `xcv_mem_move`.

## [2026-06-18] - proven_c_lib-v26.06.18a

### Added

- `proven_u8str_borrow(buf, cap)` and `proven_u8str_reset(str)` (`u8str.h`):
  wrap caller-owned memory as a fixed-capacity string and truncate-to-empty for
  reuse. A new `borrowed` flag on `proven_u8str_t` defaults to owned, so a
  zero-initialized handle keeps its existing semantics. The fixed-capacity
  operations and `proven_u8str_append_fmt` work on a borrowed string; the
  growing operations (`reserve`, `*_grow`, `append_byte`, `append_fmt_grow`)
  still succeed while the data fits but return `PROVEN_ERR_OUT_OF_BOUNDS`
  instead of reallocating caller memory, and `proven_u8str_destroy` is a no-op
  for a borrowed string. This lets allocator-free and per-frame call sites use
  the proven string system / formatter without heap allocation. Requested by a
  downstream project (`REPORT.md`, 2026-06-18).
- `proven_mem_copy(dst, dst_cap, src_view)` (`memory.h`): a bounded byte copy
  that rejects overflow without writing, treats a zero-size source as a no-op,
  and rejects null pointers.
- XCV aliases `xcv_u8str_borrow`, `xcv_u8str_reset`, `xcv_mem_copy`.

### Changed

- `proven_u8str_t` gains a trailing `bool borrowed` field. `proven_buf_t`
  layout is unchanged. No public API consumes `sizeof(proven_u8str_t)` by
  contract; source compatibility holds after a recompile.

### Fixed

- `proven_diy_fp_normalize` (`float_decimal.c`) left-shifted a 64-bit value by
  the type width when the significand was zero (`clz` returns 64), which is
  undefined behavior surfaced by UBSan. Guard the zero case to mirror the
  previously-masked result (significand stays 0) without the UB; no change on
  any non-zero input, so formatter output is unchanged.

## [2026-06-17] - proven_c_lib-v26.06.17a

### Fixed

- Made `src/proven/float_decimal.c` compile on hosted targets without 128-bit
  integers (e.g. 32-bit ARM / `linux-armhf-hosted`). The Eisel-Lemire fast path
  is `__int128`-only, but its guard boundaries were inconsistent: helper calls
  sat outside the guard while definitions sat inside (and vice versa), so the
  cross matrix's new Windows link smoke exposed it via `arm-linux-gnueabihf-gcc`
  failures (implicit declarations, used-but-undefined, and unused-function
  `-Werror`). Moved the int128-free `proven_float_pack_binary64_candidate` out
  of the guard, added `#else` stubs for the two Eisel-Lemire entry helpers so
  the unconditional dispatcher links and reports "unsupported" (falling back to
  the scalar exact path, which already had a non-int128 multiply), and marked
  the Eisel-Lemire-only helpers `[[maybe_unused]]`. No behavior change on
  targets with `__int128` (x86-64 output is unchanged). `./nob cross` now passes
  every target, including both Windows link smokes.

## [2026-06-16] - proven_c_lib-v26.06.16x

### Fixed

- Made the panic handler link on Windows / PE-COFF (mingw-w64). The previous
  weakly-linked `proven_panic_handler` default linked on ELF but not on PE: a
  weak function definition in a separate object did not satisfy references,
  producing `undefined reference to proven_panic_handler` on every Windows link
  (the cross matrix is compile-only, so this was latent). Reported in
  `REPORT.md`.

### Added

- Cross matrix link smoke for the Windows targets (`./nob cross`): the
  `windows-*` targets now link the full proven object set into an executable
  (`tests/test_cross_link_smoke.c`) instead of compiling only, so link-time
  symbol-resolution differences from ELF (such as the PE/COFF weak-symbol issue
  above) are caught instead of slipping through.

### Changed

- Replaced the weak-symbol panic override with a portable registration model:
  the library now raises panics via `proven_panic()` and installs handlers via
  `proven_set_panic_handler(proven_panic_handler_t)` (pass `NULL` to restore the
  trapping default). **Breaking:** defining a strong `proven_panic_handler` no
  longer overrides the handler; call `proven_set_panic_handler()` instead.
  Updated call sites (`pool.c`, `arena.h`), the override tests, and the panic
  documentation in `manual/` and `TEST.md`.
- Bumped the version to `proven_c_lib-v26.06.16x` and synced the version string
  across `include/proven/version.h`, `README.md`, `TEST.md`, and `manual/`.

## [2026-06-16] - proven_c_lib-v26.06.16w

### Changed

- Bumped the version to `proven_c_lib-v26.06.16w`, releasing the editor-oriented `proven_u8str` work: the growing in-place edit variants and the multi-algorithm substring search. Synced the version string across `include/proven/version.h`, `README.md`, `TEST.md`, and the `manual/` chapters.

### Added

- Added growing variants of the in-place string edits: `proven_u8str_insert_grow` and `proven_u8str_replace_at_grow` (plus `xcv_` aliases). They have the same semantics as `proven_u8str_insert` / `proven_u8str_replace_at` but grow the buffer (doubling capacity) when the edit does not fit instead of returning `PROVEN_ERR_OUT_OF_BOUNDS`, so callers (for example a text editor making mid-buffer edits) no longer have to `reserve` manually before every insert. On allocation failure the string is left unchanged. New unit coverage in `tests/test_phase7_u8str_mut`.
- Added `proven_sys_mem_chr` to the platform memory layer: the system `memchr` when hosted, a freestanding-safe SWAR (word-at-a-time) scan otherwise. Verified against `memchr` over 2,000,000 randomized cases.

### Changed

- Rewrote `proven_u8str_view_find` from a naive O(n*m) byte loop to a multi-algorithm search that is self-contained (does not rely exclusively on `memchr`) and behaves identically under freestanding. The fast path samples the haystack, anchors on the rarest needle byte, scans with `proven_sys_mem_chr`, and verifies - fast on real text because a typical needle has a rare or absent byte. When the sample shows a low-entropy haystack (small effective alphabet: DNA, binary, long runs), it falls back to a linear, alphabet-independent algorithm: **Shift-Or / bitap** for needles up to 64 bytes, and **Two-Way (Crochemore-Perrin)** for longer needles. The long-needle fallback is compile-time selectable via `PROVEN_U8STR_FIND_LONG` (1 = Two-Way default, 2 = memchr-adaptive); Two-Way was chosen by benchmark (0.97x vs glibc `memmem` on a long-needle/long-verify input where memchr-adaptive is 3.1x). On realistic text the search is 4-30x faster than glibc `memmem`; single-byte search equals `memchr`; low-entropy cases stay at or below `memmem`. Validated for first-match equivalence against host `memmem` over 3,000,000 cases per alphabet (2/4/26 symbols, needles 0-139 bytes) for the dispatch and each forced algorithm, with zero mismatches; ASan/UBSan clean. Benchmark: `docs/internal/benchmarks/20260616-152810-u8str-find-multi-algorithm.md`.

## [2026-06-16] - proven_c_lib-v26.06.16v

### Changed

- Bumped the version to `proven_c_lib-v26.06.16v` (`PROVEN_VERSION_NUM` 260616), releasing the exact/fast floating-point parser and formatter work, the exhaustive and large-scale validation, and the documentation overhaul. Synced the version string across `include/proven/version.h`, `README.md`, `TEST.md`, and the `manual/` chapters.
- Documentation reorganization and refresh. Moved the dated benchmark reports and the design proposals/RFC audits under `docs/internal/` (with a `docs/internal/README.md` describing the folder), since they are development records rather than user docs; `docs/float-correctness-and-performance.md` remains the user-facing summary. Updated the floating-point section of `manual/manual-08-fmt-scan.md` to describe the current exact, correctly-rounded (round-half-to-even) formatter and three-tier parser with worked examples (the old text still described an approximate six-digit/round-half-up formatter). Rewrote the relevant parts of `README.md` (both language halves) to add a "correct, fast number conversion" section with example code and objective validation/benchmark numbers, list the `float_parse`/`float_format` modules, and fix the documentation index, which pointed at files that are not part of the published repository (`SPEC.md`, `AGENTS.md`, `MEMORY.md`).

- Replaced the shortest float formatter. First with a single-pass exact algorithm (Burger-Dybvig / Dragon4, round-to-nearest-ties-to-even) for binary64 and binary32, then with a Grisu3 fast path (64-bit diy_fp + a generated cached-power table) that falls back to the exact path only when it cannot prove the result is shortest. Net result is about 670x faster than the original round-trip-search formatter (59,018 -> 88 ns/call on a mixed corpus) and uniform across magnitudes, with the same correctly-rounded minimal output (validated round-trip and minimality over ~3M doubles and ~5M floats).

### Removed

- Removed the obsolete hand-maintained shortest literal table (`proven_float_shortest_literal_f64`/`_f32` and their tables) now that the shortest formatter computes every value directly, along with the structural tests that pinned the old staged round-trip-search backend.
- Removed the dead round-trip-search fixed-precision machinery in `float_format.c` (`proven_float_format_roundtrip_search_fixed`, `candidate_exact`, `candidate_roundtrips`, `roundtrips_f64`/`_f32`, `adjust_fixed_neighbor`, `build_scientific_ld`, `normalize_scientific_ld`). It was reachable only through the `RYU` policy in `FIXED` mode, which no caller or test used; that combination now routes to the same exact integer path as the other policies. This removes the formatter's last `long double` use, so `float_format.c` is now entirely integer-based. Behavior of the exercised paths is unchanged (re-validated against host `snprintf` over ~3M doubles at precisions 1..18, zero mismatches).

### Fixed

- Canonicalized shortest float output for values just below a power of ten. The digit generators (both Grisu3 and Dragon4) could leave a spurious leading zero with the decimal exponent one too high - e.g. `9.995442674871462e-265` was emitted as `0.9995442674871462e-264` - which round-tripped correctly but was non-canonical and inflated the reported significant-digit count by one. `proven_float_shortest_digits`/`_f32` now strip leading zeros and lower the decimal exponent. Found by a 2.56-billion-value `binary64` differential check against host `strtod` (93 affected values, all near a power of ten); the value, round-trip property, and minimal length are unchanged. The exhaustive `binary32` sweep was unaffected (it had no such cases) and still passes.
- Made fixed-precision float formatting (`%f`/`%e` via `proven_float_format_f64_policy` and the `{}` formatter) exact and correctly rounded. The previous path used `double`/`long double` arithmetic capped at 18 fractional digits and produced wrong digits for high precision, values at or above 2^64, subnormals, and boundary cases; a differential check against host `snprintf` went from roughly 20% mismatches to zero across 4,000,000 value/precision pairs. The new path is integer-only (no long double), correctly rounds to nearest-even, and supports arbitrary precision up to the big-integer capacity.
- Fixed an out-of-bounds read in `proven_float_bigint_cmp_shift_left` when the shift was a multiple of 64: the low zero-padding limbs were not compared and the index underflowed. This helper is shared with the decimal parser's exact comparison; the parser's differential fuzz remains at zero mismatches after the fix.
- Corrected the shortest float formatter to emit the true minimal round-tripping form. The shortest search now generates candidates with the exact digit engine and no longer consults the hand-maintained literal table, several of whose entries were non-minimal (for example the largest subnormal and `FLT_MIN`).

### Added

- Added `docs/float-correctness-and-performance.md`, a self-contained reference describing the parsing/formatting algorithms (three-tier Clinger / Eisel-Lemire / exact-fallback parser; Grisu3 + Dragon4 shortest; exact big-integer `%f`/`%e`), the validation methodology, and the performance comparison against the host C library. Backed by an **exhaustive** sweep of all 4,278,190,080 finite `binary32` values (shortest round-trip + minimality via host `strtof`, parser bit-exact vs host `strtod`) and a **2,560,000,000-value** randomized `binary64` differential sweep against host `strtod`, both with **zero** failures, plus a host-comparison benchmark. Dated raw outputs live under `docs/internal/benchmarks/` (`*-f32-exhaustive-validation.md`, `*-float-vs-host-benchmark.md`). The benchmark shows the library is faster than glibc at parsing typical numbers, shortest formatting (~4-5x), and `%f`/`%e` at normal magnitudes, while staying bit-identical to `strtod`/`snprintf`.
- Added a big-integer division helper (`proven_float_bigint_divmod`, Knuth Algorithm D on base-2^32 limbs, no `__int128`, freestanding-safe) with a limb-array entry point `proven_float_bigint_divmod_u64` and a unit test (`tests/test_float_bigint_divmod`). It is a validated reusable primitive; a measured experiment showed that using it to compute the exact-fallback float result is slower than the existing estimate-seeded search, so the parser keeps the search and the division is not on the parse hot path.
- Made the exact-fallback big-integer capacity configurable through `PROVEN_FLOAT_BIGINT_LIMBS` (in `include/proven/float_config.h`, default 160). Lowering it shrinks the exact-fallback and division stack footprint for embedded targets (for example `-DPROVEN_FLOAT_BIGINT_LIMBS=48` cuts the division frame from ~10.5 KB to ~3.3 KB and the converter from ~6.7 KB to ~2.2 KB). The kept-significand cap is derived from the capacity, so reduced builds still parse correctly up to that many significant digits and stay within one ULP beyond it; the Clinger and Eisel-Lemire fast paths never use the big integer. The build driver now also forwards `-cflags` to test compilation so such config macros stay consistent between library objects and tests.

### Changed

- Made the float parser treat a dangling exponent marker the way `strtod` does. A trailing `e`, `e+`, or `e-` that is not followed by exponent digits (for example `1e`, `1e+`, `1.5eZ`) is no longer rejected; the parser keeps the mantissa parsed so far and stops at the `e`. This affects `proven_parse_double_ascii`, `proven_strtod`, and `proven_scan_f64`, which share the ASCII token scanner.

### Fixed

- Removed the hard limit that rejected decimal inputs with more significant digits than the exact-fallback bigint could hold (about 3080 digits), which previously returned `0` and consumed nothing. The exact significand is now capped at a fixed number of kept digits (800, above the 767-digit worst case for binary64 rounding); digits past the cap shift `exp10` and set a sticky flag that breaks an exact-equal comparison upward, so arbitrarily long inputs parse correctly in bounded time. Validated against host `strtod` with a 300,000-case fuzz over 700-3099 digit mantissas and targeted midpoint sticky tie-break cases.
- Corrected `significant_digits` in the decimal metadata so it no longer counts trailing zeros that are already folded into `exp10`. The inflated count biased the magnitude estimate and the derived binary-exponent search bounds high, which could place the true result outside the exact-search range and yield a power-of-two result for some long-mantissa inputs (for example `12345678901234567890` and `109.31074080952665007690591502623020`). A 5,000,000-case randomized differential check against host `strtod` now reports zero mismatches.

### Changed

- Seeded the exact-fallback binary search from a cheap reconstructed double estimate, narrowing the search to a verified window around it before falling back to the full exponent-bracket range. The window is only adopted after a two-point bracket check, so the rounded result is unchanged while the `fallback` and `boundary_tie` benchmark groups drop by roughly one half.

### Removed

- Removed four unused static float helpers (`proven_float_bigint_add`, `proven_float_compare_mantissa_to_scaled`, `proven_float_compare_decimal_to_bits_legacy`, `proven_float_compare_decimal_to_midpoint_legacy`) left over from the decimal-to-binary64 rewrite; they were dead code and tripped the `-Werror` strict and freestanding builds.

### Changed

- Reverted the staged positive-exponent scalar helper experiment after benchmark runs showed it regressed the path corpus, restoring the prior baseline for `staged_scientific`, `fallback`, and `boundary_tie`.
- Optimized the legacy negative-exponent exact compare path to build a cached pow5 factor once before comparing, which shaved a little more off `fallback` and `boundary_tie`.
- Kept the cached pow5 factor reuse on the legacy negative-exponent compare path after the follow-up compare-path tweak showed mixed results; the retained change avoids repeated `5` multiplication while leaving the public parser behavior unchanged.
- Added an equal-exponent fast path in the adjacent-midpoint helper so the exact boundary compare can skip two generic shifts when both sides already share the same exponent.
- Reworked the hot `proven_float_bigint_mul_u64_factor()` carry step to use a plain low-limb add-and-carry extraction, which remains the retained optimization in the latest benchmarked state after the latest path benchmark run.

### Added

- Added `proven_parse_f64_ascii()` and `proven_strtod()` as public float-parse entry points over the shared decimal-to-binary64 backend.
- Added internal float-parse path counters so tests can distinguish Clinger hits, staged Eisel-Lemire hits, and exact bigint fallback hits.
- Added `THIRD_PARTY_NOTICES.md` to record the clean-room status of the decimal-to-binary64 parser rewrite.
- Added `scripts/generate_float_decimal_tables.py` and a generated cached-`5^q` header so the current fast path no longer depends on hand-maintained power tables.
- Added an opt-in `bench-float` build-driver command plus a dated `2026-06-13-float-parse-benchmark.md` report comparing `proven_parse_double_ascii`, `proven_strtod`, and host `strtod` on a representative decimal corpus.
- Added a dated `2026-06-13-float-parse-path-matrix.md` guide that breaks the float parse workload into Clinger, staged cached-power, exact fallback, wrapper, and host-reference paths.
- Added a dated `2026-06-13-float-parse-path-benchmark.md` report that splits the float parse workload into short-exact, staged-scientific, fallback, and boundary-tie corpora.
- Added a timestamped `2026-06-12-194411-float-parse-path-benchmark.md` report capturing a fresh path benchmark run against host `strtod`.
- Added a timestamped `2026-06-12-192443-float-parse-path-benchmark.md` report capturing the updated path benchmark after the fast-path significand handling fix.
- Adjusted fast-path significand preparation so the staged Eisel-Lemire validation can keep its representative scientific inputs on the staged path without regressing the Clinger-only case.
- Reduced exact-fallback comparison cost by caching the shared `5^q` state across fallback midpoint checks, which cuts the fallback-heavy and boundary-tie benchmark groups materially without changing the public parser API.
- Deferred exact-bigint construction until the parser actually falls back, and switched staged Eisel-Lemire validation to the lightweight mantissa/exponent representation, which pulled the `staged_scientific` benchmark back into the sub-microsecond band.
- Reused generated cached `5^q` tables when preparing exact-compare state, which removed a large repeated-multiply cost from the remaining exact and staged validation paths.
- Reverted a pow5-state-hoist experiment after benchmark runs showed slower `boundary_tie` corpora, restoring the prior wrapper-owned validation state path.
- Collapsed the decimal metadata build into a single input scan instead of scanning the same token twice before fallback or staged validation.
- Replaced the cached-factor bigint multiply loop with a single schoolbook pass, which cut the remaining fallback and boundary-tie exact-compare cost substantially without changing parse results.
- Built adjacent-float midpoints directly from raw mantissa/exponent words instead of through two bigint shifts and an add, which trimmed the remaining boundary-tie validation cost.
- Specialized the common 1-limb cached-factor multiply case, which shaved more time off the remaining fallback-heavy and boundary-tie paths.
- Fixed exact-compare state prep so negative exponents cache the reciprocal pow5 factor again instead of dropping to the legacy multiply loop, which restored the intended cached-factor path in the fallback-heavy cases.
- Fixed `proven_float_bigint_copy_mul_factor()` so the 1-limb fast path copies the source into the working product before multiplying, keeping the negative-exponent exact path correct.
- Added a fused 1-limb copy-multiply loop so the negative-exponent exact path no longer does a separate copy pass before multiplying small cached factors.
- Simplified the fused 1-limb copy-multiply loop to a single carry scan, then benchmarked a direct 128-bit variant and reverted it after it regressed `fallback` and `boundary_tie`; the single carry scan remains the retained baseline.
- Verified the retained fused 1-limb copy-multiply loop on the path benchmark: `short_exact` and `staged_scientific` improved again, while the slower groups stayed at the retained baseline after the reverted experiment.
- Specialized the negative-exponent exact compare path for 1-limb rhs operands, which lowered `fallback` and `boundary_tie` again while keeping `short_exact` and `staged_scientific` near the same band.
- Re-ran the path benchmark on that compare-site specialization and kept the improvement: `fallback` and `boundary_tie` stayed materially faster while the short/staged corpora stayed close to the prior run.
- Applied the same 1-limb rhs specialization to staged validation, which nudged `staged_scientific` down while keeping the fallback-heavy corpora improved.
- Folded the 1-limb rhs multiply into a shared helper used by both the staged and exact negative-exponent compare sites, which kept the benchmark gains while reducing duplicated path logic.
- Added a 2-limb copy-multiply specialization for the negative-exponent exact compare path, which trimmed the fallback-heavy and boundary-tie benchmark groups again.
- Added a tiny-limb cached-factor multiply path for the remaining exact-comparison cases, which kept the fallback path moving while preserving corpus agreement.
- Avoided full 160-limb bigint zeroing when preparing hot compare operands, which materially reduced the cost of the remaining exact fallback and boundary-tie paths.
- Narrowed bigint copies to the live limb prefix instead of copying the full 160-limb backing store, which cut more memory traffic from the remaining exact compare path.
- Removed the last full-buffer zeroing from `proven_float_bigint_mul_factor()` by clearing only the live output prefix, which kept the remaining exact compare work moving down.
- Switched cached pow5 setup and the hot exact-compare bigint constructors to skip unnecessary full-buffer zeroing, which simplified the preparation path without changing parse results.
- Removed the extra bigint copy from the exact compare shift path so only the shifted operand is materialized in the common fallback and boundary-tie validation cases.
- Specialized hot bigint copies so 1- and 2-limb operands use direct assignments instead of a generic limb loop, which pulled the exact fallback and boundary-tie paths down again.
- Kept the hot bigint copy fast path specialized through four limbs and collapsed copy-plus-factor multiplication into one helper, which shaved more time off the exact compare-heavy benchmark groups.
- Re-ran the path benchmark after the copy-plus-factor helper change and confirmed the exact-compare-heavy corpora still match host `strtod`; a later small-rhs shortcut was reverted after it regressed `fallback` and `boundary_tie`, restoring the better numbers.
- Split the exact shifted-compare loop to handle the lowest shifted limb separately from the main walk, which shaved another small amount of work off the fallback-heavy corpora without changing results.
- Turned the remaining lower zero-prefix check in the exact shifted-compare loop into a branchless accumulation, which cut a little more overhead out of the fallback-heavy corpora.
- Removed an unnecessary full-biginteger zeroing from decimal token setup, which cut a large amount of common-path overhead out of the short-exact, staged, fallback, and boundary corpora.
- Delayed the legacy exact-compare RHS copy until the compare actually needs it, which removed another avoidable copy from the positive-exponent compare cases.
- Replaced the bigint limb-shift loop with `memmove`/`memset` in the exact compare path, which shaved more time off the fallback-heavy and boundary-tie corpora.
- Unrolled the common 1- and 2-limb shift case in the bigint exact-compare path, which cut another slice of overhead out of the fallback-heavy and boundary-tie corpora.
- Compared shifted bigints directly without materializing a shifted copy in the exact compare path, which removed another avoidable pass from the fallback-heavy and boundary-tie corpora.
- Rewrote the direct shift-compare loop to compute shifted limbs inline instead of routing through a per-limb helper, which shaved more time off `fallback` while keeping checksum agreement intact.
- Split the shifted-biginteger compare loop into separate shift and no-shift regions, which cut a little more branch noise out of the fallback-heavy path without changing results.
- Reworked `proven_strtod()` to reuse the parser's nonzero-digit metadata instead of rescanning the parsed token for underflow bookkeeping, which trimmed wrapper overhead without changing parse results.
- Switched the hosted `proven_strtod()` input-length scan to `strlen()`, which shaved a little more off the wrapper path in the hosted benchmark run.
- Reused the parser's sign flag for overflow fallback selection instead of re-reading the first token byte, which cleaned up the rare overflow path without changing parse results.
- Split the exact compare loop's top shifted limb into a separate check before the main walk, which removed a small amount of work from the fallback-heavy corpora without changing rounding.
- Removed unused exponent accumulation from token validation, which drops one redundant scan over exponent digits before the parser reaches the exact backend.
- Removed a dead zero-case branch from the decimal builder, which keeps the zero path simple without changing parser behavior.
- Skipped full 160-limb zeroing when rebuilding the exact significand, which cuts unnecessary memory traffic from the fallback path.
- Restored the safe direct shifted-compare helper after a copy-eliding simplification caused a `1e100` benchmark mismatch, keeping the benchmark corpus aligned with host `strtod`.
- Switched bigint zeroing and prefix clearing to `memset` and skipped unnecessary full-buffer zeroing in bigint constructors, which kept the fallback-heavy exact path moving without changing the parser API.
- Reverted a regressing midpoint-fast-path experiment in the exact compare helper after benchmark runs showed slower `fallback` and `boundary_tie` corpora.
- Restored the small-compare helper's cached-power overflow checks after the midpoint experiment, which improved the fallback-heavy and boundary-tie corpora again while keeping the benchmark corpus checksum-stable.

### Fixed

- `proven_sysio_scanner_deinit()` now clears the full scanner state after releasing the buffer.
- `proven_map_is_valid()` now checks the public `internal.size` against the bucket layout.
- `proven_fs_open()` now rejects unsupported mode bits before reaching the PAL layer.
- `proven_fs_open()` now rejects truncation requests that do not carry write intent.
- `proven_fs_lock()` now rejects unsupported lock modes instead of treating them as unlock.
- `proven_fs_chmod()` now rejects unsupported permission bits before reaching the PAL layer.
- `proven_float_format_f64_policy()` now rejects out-of-range fixed-mode precision values with `INVALID_ARG`.
- `proven_float_format_f64_policy()` now keeps tiny finite subnormals on the shortest formatting path instead of falling back to `UNSUPPORTED`.
- `proven_scan_f64()` now routes decimal parsing through a shared exact backend that tokenizes ASCII input once, compares candidate midpoints with bigint arithmetic, and preserves correct rounding at normal, subnormal, and overflow boundaries without host `strtod`.
- The staged `proven_float_try_eisel_lemire()` layer now handles a conservative exact negative-exponent subset in addition to the generated-`5^q` positive-exponent subset.
- The staged `proven_float_try_eisel_lemire()` layer now also uses `__uint128_t` to round a bounded negative-exponent ratio subset for normal-range candidates.
- The staged `proven_float_try_eisel_lemire()` layer now accepts wide-shift normal-range negative exponent ratios such as `1e-27` instead of forcing them into the bigint fallback.
- The staged `proven_float_try_eisel_lemire()` layer now validates candidate bits against exact midpoint comparisons before accepting them, which lets tie-to-even zero-exponent integers such as `9007199254740993` stay on the staged fast path without reintroducing one-ULP regressions.
- The staged `proven_float_try_eisel_lemire()` layer now uses a generated `u128` power-of-5 table for wider exact positive-exponent subsets such as `1e40` before falling back to the bigint path.
- The staged `proven_float_try_eisel_lemire()` layer now also uses the generated `u128` power-of-5 table for wider negative-exponent ratio subsets such as `1e-30` before falling back to the bigint path.
- The staged `proven_float_try_eisel_lemire()` layer now lets the `u256` negative-ratio scaler keep deeper wide-shift cases such as `1e-40` on the staged fast path before exact fallback.
- The staged `proven_float_try_eisel_lemire()` layer now uses a generated reciprocal `5^-q` cache for wider negative-exponent candidates such as `1e-100` before falling back to the exact bigint path.
- The staged `proven_float_try_eisel_lemire()` layer now uses a generated scaled `5^q` cache for wider positive-exponent candidates such as `1e100` before falling back to the exact bigint path.
- The widened staged `proven_float_try_eisel_lemire()` paths now share common cached-power candidate finalization so positive, negative, and subnormal candidates all pass through the same exact midpoint validator.
- The widened staged `proven_float_try_eisel_lemire()` paths now also share one cached-power `u64 x u128 -> u256` product helper for both positive scaled-`5^q` and negative reciprocal-`5^-q` candidate assembly.
- The widened staged `proven_float_try_eisel_lemire()` paths now round wide products into a shared `53-bit significand + unbiased exponent` packing step, which keeps representative subnormals such as `5e-324` on the staged fast path while leaving below-half true-min cases on exact fallback.
- The staged `proven_float_try_eisel_lemire()` entry logic now routes positive exponents through one generated power-of-5 product path and negative exponents through one bounded denominator-or-reciprocal normalization path instead of keeping separate exact-cancellation branches.
- Negative exponents now try the generated reciprocal cached-power candidate path first across the whole staged band, using the older small-`q` denominator normalization only when the reciprocal candidate remains uncertain.
- The staged `proven_float_try_eisel_lemire()` layer now builds explicit candidate plans for positive products, negative reciprocals, and denominator fallbacks, then executes them through one shared plan-dispatch seam.
- The staged `proven_float_try_eisel_lemire()` layer now feeds both positive `5^q` products and negative reciprocal `5^-q` candidates through one signed cached-power product-plan builder before considering the narrow negative denominator fallback.
- The staged `proven_float_try_eisel_lemire()` layer now drops the separate negative denominator-normalization family; uncertain negative cached-power candidates defer directly to the exact bigint fallback.
- Internal staged-path metrics now expose shared cached-power product-plan hits so tests can verify the staged representative corpus stays on that single success family.
- Added an explicit `rfc-0001` audit corpus that pins the public parser against the named RFC cases for basics, specials, 2^53 ties-even boundaries, true-min midpoint below/exact/above, very long significands, huge exponents, and malformed/endptr behavior.
- `proven_scan_f64()` now uses an exact cached-`5^q` positive-exponent fast path ahead of the bigint fallback for a broader range of large finite decimal integers.
- `proven_u8str_view_slice()` now allows empty slices at the end of a view.
- `proven_float_format_*_policy()` now rejects invalid policy enums before mode-specific dispatch.
- `proven_sysio_scan_chunk_impl()` now accepts exact 4096-byte chunk fits instead of treating them as truncation.
- `proven_u8str_fmt_internal()` now rejects unknown argument types instead of silently dropping them.

### Changed

- Tightened repository documentation rules and clarified how local-only notes
  differ from public release notes.

## [2026-06-02]

### Changed

- Removed local-only project state files from public Git history and restored
  them locally as ignored files.
- Updated local handoff documents so the next session resumes from the
  post-float-backend state.

### Fixed

- Added `.gitignore` entries for the restored local-only project files.

## [2026-06-01]

### Changed

- Closed the staged float backend work.
- Extended float boundary and shortest-literal coverage.

### Fixed

- Corrected the float scan underflow edge.
- Fixed scientific exponent padding and shortest-float candidate selection.

[0.0.1]: https://github.com/rubidus-api/proven_c_lib/releases/tag/v0.0.1
