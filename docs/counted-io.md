# Counted I/O and formatting

Rebuild the library and its callers together. Replace the old include paths and
source lists. The public header names below are relative to the installed
include directory. Separate installations must use separate destinations.

| Module | Include | Source | Required modules |
| --- | --- | --- | --- |
| base | include | src/proven, platform | - |
| io | io/include | io/src | base |
| fmt | fmt/include | fmt/src | base |
| float | float/include | float/src | base |
| crypto | crypto/include | crypto/src, crypto/platform | base |
| proc | proc/include | proc/src, proc/platform | base |

The optional console and writer formatting adapters use io and fmt. The
optional decimal field and localized number adapters use fmt and float.
Networking uses io. Locale uses fmt and selects float for decimal operations.
Time arithmetic and environment lookup live in base. Time formatting is in
`<proven/time_fmt.h>`. Include `<proven/io_fmt.h>` for the full writer and
scanner macros. The new console calls use `<proven/console.h>`.

## First program

```c
#include <proven/console.h>

int main(void) {
    proven_byte_t input[64], output[96], storage[32];
    proven_console_t io = proven_console(input, sizeof input, output, sizeof output);
    proven_u8str_t name = proven_u8str_borrow(storage, sizeof storage);
    proven_u32 age;

    if (proven_printf(&io, "Name and age? ")) return 1;
    if (proven_scanln(&io, "{} {}", &name, &age)) return 1;
    if (proven_printf(&io, "Hello, {}! You are {}.\n", proven_u8str_as_view(&name), age)) return 1;
    return 0;
}
```

Save the program as hello.c and run these commands from the source root on Linux.

```sh
sh scripts/build-modules.sh build/hello-sdk base io fmt
cc -std=c23 -Ibuild/hello-sdk/include hello.c -Lbuild/hello-sdk/lib \
  -lproven_io -lproven_fmt -lproven_base -lm -pthread -o build/hello
printf 'Mina 27\n' | build/hello
```

The first call submits the prompt and flushes. A complete record must fit the
output buffer. A format error submits no bytes. A transport error is sticky.
Check `io.accepted` for the byte count accepted by the immediate writer on that
call. The count does not establish delivery to the peer. Keep a started console
at a stable address. The application closes its own handles.

A name of 32 bytes fits. A longer name or a malformed age leaves both results
unchanged. Change the declaration to `proven_u8str_view_t name;` and print
`name` directly to borrow the input until the next input attempt. Keep destination
storage separate from both buffers. Neither form appends a zero.

## Choosing a path

- For a sequential device include `<proven/byte_io.h>`. A single attempt returns
  both progress and the reason for stopping. Count the accepted prefix even on
  error. The synchronous wrapper rejects an impossible count or a stalled sink.
  On initialized buffer state use `proven_buffered_write` or `proven_buffered_read`
  to avoid an indirect call when the buffer can serve the request.
  Flush buffered output explicitly. For files, check sync when durability matters,
  and always check close. Buffered and fixed-memory adapters are in `<proven/stream.h>`.
- For decimal integers include `<proven/integer.h>`. Use `proven_put_u32` or
  `proven_put_i32` with the entire destination and a written count. Use
  `proven_get_u32` or `proven_get_i32` on a complete token. Define
  `PROVEN_INTEGER_NO_DIV` when compiling put_int.c for division-free output.
- For counted patterns use `<proven/format.h>`. Start a cursor with
  `proven_fmt_begin`, supply typed fields and publish only the successful
  `proven_fmt_finish` view. Use a borrowed list with `proven_format_args` for
  indexed fields such as `{1}:{0}:{1:x}`. The first index is zero.
  Automatic fields consume exactly one value each. Double braces quote a brace.
  Width counts bytes. A custom renderer writes one field and reports its sign or
  base prefix. Its input must outlive the call. It controls its own recursion.
- For input use `<proven/record.h>` and a mutable list of `PROVEN_DEST` descriptors.
  `proven_parse_args` validates the whole record before committing. Checking for
  overlapping destinations takes quadratic time in the number of fields. For a custom
  type, parse into a temporary structure, validate it, then assign it once.
- Console convenience macros accept literal patterns and up to eight typed
  values or destinations. Use a char cast on character literals and
  `PROVEN_LIT("text")` on text values. For larger lists or runtime views use
  `proven_console_print` and `proven_console_scan` directly.

For a smaller build install just base and the modules in use. Add float to use
decimal fields. The full formatter has separate fixed, growth and decimal
objects. Use identical options for every translation unit. For source builds
see build_sources.inc and the selection logic in scripts/build-modules.sh.
Use `FREESTANDING=1` for the freestanding subset. Link only the archives needed
by the application, placing dependencies after their users.
