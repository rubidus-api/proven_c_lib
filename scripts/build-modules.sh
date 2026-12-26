#!/bin/sh
# SPDX-License-Identifier: MIT
# Build a fresh static installation. Usage: sh scripts/build-modules.sh DEST [modules...]
# Example: CC=clang CFLAGS=-Os sh scripts/build-modules.sh build/sdk base fs io fmt float
set -eu
dest=${1:?pass a new installation directory}
shift
if [ -e "$dest" ]; then echo "choose an unused directory" >&2; exit 2; fi
if [ "$#" -eq 0 ]; then set -- base fs io fmt float; fi
modules=" $* "
has() { case "$modules" in *" $1 "*) return 0;; *) return 1;; esac; }
has base || { echo 'base is required' >&2; exit 2; }
for module do
    case "$module" in base|fs|io|fmt|float|crypto) ;; *) echo "unknown module $module" >&2; exit 2;; esac
done
cc=${CC:-cc}
ar=${AR:-ar}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$dest/include/proven" "$dest/lib"
for module do
    prefix="$module/"
    if [ "$module" = base ]; then prefix=; fi
    cp "${prefix}include/"*.h "$dest/include/"
    cp "${prefix}include/proven/"*.h "$dest/include/proven/"
done
if ! has fmt; then rm -f "$dest/include/proven/io_fmt.h" "$dest/include/proven/console.h"; fi
if has fmt && ! has float; then
    for h in fmt scan numfmt; do
        macro=$(printf '%s' "$h" | tr 'a-z' 'A-Z')
        file="$dest/include/proven/$h.h"
        { printf '#ifndef PROVEN_%s_NO_FLOAT\n#define PROVEN_%s_NO_FLOAT 1\n#endif\n' "$macro" "$macro"
          cat "$file"
        } > "$tmp/$h.h"
        mv "$tmp/$h.h" "$file"
    done
fi
sed -n 's/^PROVEN_BUILD_SOURCE("\([^"]*\)", \(PROVEN_SOURCE_[A-Z_]*\)).*/\1 \2/p' build_sources.inc >"$tmp/files"
for module do
    mkdir "$tmp/$module"
    while read -r file mode; do
        case "$file" in
            src/proven/*|platform/*) owner=base ;;
            fs/*) owner=fs ;;
            *) owner=${file%%/*} ;;
        esac
        [ "$owner" = "$module" ] || continue
        case "$file" in
            io/src/io_*|io/src/console_*) has fmt || continue ;;
            fmt/src/fmt_float.c|fmt/src/number_fp_*) has float || continue ;;
        esac
        if [ "${FREESTANDING:-0}" = 1 ] && [ "$mode" = PROVEN_SOURCE_HOSTED_ONLY ]; then continue; fi
        name=$(basename "${file%.[cS]}")
        opts=
        # The .S files are built too, so the C sources may call them, unless CFLAGS says otherwise.
        case "$owner:${CFLAGS:-}" in crypto:*PROVEN_CRYPTO_ASM*) ;; crypto:*) opts=-DPROVEN_CRYPTO_ASM=1 ;; esac
        if ! has float; then opts="$opts -DPROVEN_FMT_NO_FLOAT -DPROVEN_SCAN_NO_FLOAT"; fi
        if [ "${FREESTANDING:-0}" = 1 ]; then opts="$opts -ffreestanding -DPROVEN_FREESTANDING"; fi
        "$cc" -std=c23 -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -I"$dest/include" \
            -Iplatform -Ifs/platform -Icrypto/platform ${CFLAGS:--O2} $opts -c "$file" -o "$tmp/$module/$name.o"
    done <"$tmp/files"
    "$ar" rcs "$dest/lib/libproven_$module.a" "$tmp/$module"/*.o
done
