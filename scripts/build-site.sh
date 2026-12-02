#!/bin/sh
# Build the published manual: Markdown -> Typst -> HTML pages and one PDF, per language.
#
# The Markdown under manual/ and manual-ko/ is the source of truth - the build compiles its
# code blocks, runs its examples and checks its claims. Nothing here edits it. Everything in
# docs/ is generated, and regenerating is the only way to change it.
#
#   scripts/build-site.sh            build both languages into docs/
#   scripts/build-site.sh en         build one language
#
# Typst is the workspace's shared installation; see usr/docs/typst.md. Korean text needs the
# shared font path, and Typst does NOT fail when a font is missing - it warns and substitutes,
# which is how two editions of a sibling project shipped in the wrong typeface. So the PDF step
# checks that the fonts it asked for were actually found.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
work="$root/build/site"
out="$root/docs"

# The workspace's toolchains sit beside the repository or one level above it.
tc="$root/../usr/toolchains"; [ -d "$tc" ] || tc="$root/../../usr/toolchains"
typst=${TYPST:-typst}
command -v "$typst" >/dev/null 2>&1 || typst="$tc/typst/typst"
[ -x "$typst" ] || { echo "build-site: no typst binary (set TYPST)" >&2; exit 1; }
fonts=${TYPST_FONT_PATHS:-$tc/fonts}
# The bar, the panel and the reading settings are the workspace's document kit's (its docweb.py),
# the same on every published site; DOC_KIT names the kit's tools folder (scripts/site_pages.py).
[ -n "${DOC_KIT:-}" ] && [ -f "$DOC_KIT/docweb.py" ] || { echo "build-site: set DOC_KIT to the document kit's tools folder (it holds docweb.py)" >&2; exit 1; }

[ "$#" -gt 0 ] || [ -f "${DOC_HOME:-}" ] || { echo "build-site: set DOC_HOME to the home page's doc.toml" >&2; exit 1; }

version=$(sed -n 's/^#define PROVEN_VERSION_STRING "\(.*\)"$/\1/p' "$root/include/proven/version.h")
[ -n "$version" ] || { echo "build-site: cannot read the version" >&2; exit 1; }
# The release tag drops the project prefix the version string carries: the tags in this
# repository are v0.0.1, not proven_c_lib-v0.0.1. The PDF link is built from the tag,
# so getting this wrong publishes a download link that 404s.
tag=${version#proven_c_lib-}
# Reproducible PDFs. Typst stamps the document's creation date, so two builds of the same source
# had the same size and different hashes (measured 2026-09-27 on typst 0.15.1), and a release
# asset could only be compared with its source by size. Typst honours SOURCE_DATE_EPOCH; take it
# from the commit being built, so the same commit always gives the same bytes. A caller that sets
# it keeps its own value.
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH=$(git -C "$root" log -1 --format=%ct 2>/dev/null || true)
fi
if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
    export SOURCE_DATE_EPOCH
else
    echo "build-site: no git history and no SOURCE_DATE_EPOCH - the PDFs will not be reproducible" >&2
fi

langs=${*:-"en ko"}

page_name() {   # manual-01-foundation-ko.md -> manual-01-foundation ; manual-ko.md -> index
    n=$(basename "$1" .md)
    n=${n%-ko}
    [ "$n" = "manual" ] && n=index
    printf '%s' "$n"
}

build_lang() {
    lang=$1
    case "$lang" in
        en) src="$root/manual" ;;
        ko) src="$root/manual-ko" ;;
        *) echo "build-site: unknown language: $lang" >&2; exit 2 ;;
    esac

    echo "build-site: $lang"
    rm -rf "$work/$lang"
    mkdir -p "$work/$lang/typ" "$work/$lang/frag" "$out/$lang"

    # 1. Markdown -> Typst, one file per chapter.
    for md in "$src"/*.md; do
        name=$(page_name "$md")
        python3 "$root/scripts/md2typst.py" "$md" "$work/$lang/typ/$name.typ" "$lang"
    done

    # 2. Typst -> an HTML fragment per chapter.
    for typ in "$work/$lang/typ"/*.typ; do
        name=$(basename "$typ" .typ)
        TYPST_FONT_PATHS="$fonts" "$typst" compile --root "$root" \
            --features html --format html \
            "$typ" "$work/$lang/frag/$name.html" 2>"$work/$lang/frag/$name.log" \
            || { echo "build-site: $lang/$name failed to compile to HTML:" >&2
                 cat "$work/$lang/frag/$name.log" >&2; exit 1; }
    done

    # 3. Fragments -> published pages, with anchors, navigation, settings and the search index.
    #    The PDF link points at the release asset, not at a copy in the site: a published PDF
    #    belongs to a version, and a reader who downloads it should get the one they were
    #    reading. The local copy beside the pages is what the release uploads.
    pdf_url="https://github.com/rubidus-api/proven_c_lib/releases/download/$tag/$version-$lang-manual.pdf"
    python3 "$root/scripts/site_pages.py" "$lang" "$work/$lang/frag" "$out/$lang" "$version" "$pdf_url"
    cp -f "$root/site/manual.css" "$out/$lang/manual.css"

    # 4. One PDF per language, from the same Typst files.
    book="$work/$lang/manual.typ"
    {
        printf '#set document(title: "proven_c_lib %s", author: "proven_c_lib")\n' "$version"
        printf '#set page(paper: "a4", margin: (x: 2.2cm, y: 2.2cm), numbering: "1")\n'
        if [ "$lang" = "ko" ]; then
            printf '#set text(font: ("Noto Serif CJK KR", "Noto Serif"), size: 10pt, lang: "ko")\n'
        else
            printf '#set text(font: ("Noto Serif", "Noto Serif CJK KR"), size: 10pt, lang: "en")\n'
        fi
        printf '#show raw: set text(font: "D2Coding", size: 8.5pt)\n'
        printf '#set par(justify: false, leading: 0.72em)\n'
        printf '#show link: set text(fill: rgb("#1f5fa8"))\n'
        printf '#show heading: set block(above: 1.4em, below: 0.7em)\n'
        printf '#outline(depth: 2)\n#pagebreak()\n'
        for name in index manual-t-tutorial manual-00-start-here manual-01-foundation manual-02-allocation \
                    manual-03-strings-text manual-04-containers-algorithms manual-08-fmt-scan \
                    manual-05-hosted-services manual-09-networking manual-10-http manual-11-http-client-server manual-12-websocket manual-13-certificates manual-14-tls manual-15-event-loop manual-16-compression manual-17-http2 manual-18-calendars manual-19-locales manual-06-execution-and-platform \
                    manual-freestanding manual-07-alias-xcv-index; do
            [ -f "$work/$lang/typ/$name.typ" ] || continue
            printf '#include "typ/%s.typ"\n#pagebreak()\n' "$name"
        done
    } > "$book"

    TYPST_FONT_PATHS="$fonts" "$typst" compile --root "$root" "$book" "$out/$lang/manual.pdf" \
        2>"$work/$lang/pdf.log" || { echo "build-site: $lang PDF failed:" >&2; cat "$work/$lang/pdf.log" >&2; exit 1; }

    # The font trap: Typst warns and substitutes rather than failing, so check the warning text.
    if grep -q "unknown font family" "$work/$lang/pdf.log"; then
        echo "build-site: $lang PDF was set in substitute fonts:" >&2
        grep "unknown font family" "$work/$lang/pdf.log" >&2
        exit 1
    fi
    echo "build-site: $lang PDF -> docs/$lang/manual.pdf"
}

for lang in $langs; do
    build_lang "$lang"
done

# The project's home page (index.html in English, ko.html), written by the document kit's home.py
# from the file DOC_HOME names. It stands above the editions, whose own index pages carry the full
# contents and the search. A single-language build leaves it as it is.
: > "$out/.nojekyll"
if [ "$#" -eq 0 ]; then
    python3 "$DOC_KIT/home.py" --config "$DOC_HOME" --root "$root" --out "$out"
fi

# Every link the manual makes between chapters and to its own sections must resolve in the
# generated site. A cross-reference that works in Markdown and 404s on the web is the failure
# this check exists to catch, and it is mechanical, so the build does it.
# The fonts are subset from the characters the generated pages use, so they are built last.
sh "$root/scripts/make-webfonts.sh"

python3 "$root/scripts/check-site-links.py" "$out" || exit 1

echo "build-site: done -> docs/"
