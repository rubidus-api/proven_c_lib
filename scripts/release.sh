#!/bin/sh
# Cut a release: run every gate, build the artefacts, and publish them to GitHub.
#
#   scripts/release.sh              build the artefacts into dist/ and stop
#   scripts/release.sh --publish    also create the GitHub release and upload them
#
# The order is deliberate: nothing is built until every gate has passed, because a release
# that ships with a failing gate is how a documentation defect reaches a reader. The gates are
# the same ones the build runs - there is no separate, weaker release standard.
#
# Publishing needs a credential, and this file never names one. Point GH_TOKEN_FILE at it:
#
#   GH_TOKEN_FILE=/path/to/credential scripts/release.sh --publish
#
# There is deliberately no default. A default is a filename, a filename in a public file is a
# map to the credential, and the project's own privacy gate refuses it - correctly.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
publish=no
zip_only=no
[ "${1:-}" = "--publish" ] && publish=yes
# --zip-only: build only the source archive again, from HEAD - after the site commit that also
# carries TEST.md's Windows line, so the archive has that line (and nothing untracked).
[ "${1:-}" = "--zip-only" ] && zip_only=yes

version=$(sed -n 's/^#define PROVEN_VERSION_STRING "\(.*\)"$/\1/p' "$root/include/proven/version.h")
[ -n "$version" ] || { echo "release: cannot read the version" >&2; exit 1; }
tag=${version#proven_c_lib-}          # the tags here are v0.0.1, not proven_c_lib-v0.0.1
repo=rubidus-api/proven_c_lib

echo "release: $version (tag $tag)"

make_zip() {
    # The source archive, matching what earlier releases shipped: the library, its headers, its
    # tests and its manual - not the generated site, and not the build directory. Tracked files
    # only, from HEAD (git archive), so nothing untracked (a __pycache__) gets in.
    stage="$root/build/release/$version"
    rm -rf "$root/build/release"; mkdir -p "$stage"
    git -C "$root" archive HEAD include src platform crypto codec net math locale tests manual manual-ko scripts site \
        nob.c nob.h build_headers.inc build_tests.inc build_sources.inc README.md README-ko.md LICENSE \
        THIRD_PARTY_NOTICES.md CHANGELOG.md TEST.md \
        docs/migrating-to-proven-net.md docs/migrating-to-proven-crypto-and-codec.md | tar -x -C "$stage"
    # Whatever the build reads is in it: a library added to the tree and not to the list above is found here.
    sed -n 's/^PROVEN_BUILD_[A-Z]*("\([^"]*\)".*/\1/p' "$root/build_sources.inc" "$root/build_headers.inc" |
        while read -r f; do [ -f "$stage/$f" ] || { echo "release: the zip would lack $f" >&2; exit 1; }; done || exit 1
    rm -f "$dist/$version.zip"
    # zip where it exists; Python's zipfile where it does not (same archive layout).
    if command -v zip >/dev/null 2>&1; then
        ( cd "$root/build/release" && zip -qr "$dist/$version.zip" "$version" )
    else
        ( cd "$root/build/release" && python3 -m zipfile -c "$dist/$version.zip" "$version" )
    fi
    rm -rf "$root/build/release"
}
if [ "$zip_only" = yes ]; then
    dist="$root/dist"; mkdir -p "$dist"
    make_zip
    ls -la "$dist/$version.zip" | awk '{print "  " $9 "  " $5 " bytes"}'
    exit 0
fi

# ── the gates ──────────────────────────────────────────────────────────────────
# The full suite: every test, every manual example compiled and run, and every documentation
# gate - the version string agreeing with itself among them, so a release cannot be cut with
# the number disagreeing across the files a downstream project reads.
# Each run's output is kept under build/ (which is not tracked): a gate that fails once and
# passes when run again by hand has otherwise left nothing to read.
mkdir -p "$root/build"
( cd "$root" && cc nob.c -o nob && ./nob build ) >"$root/build/release-build.log" 2>&1 || {
    echo "release: ./nob build failed - not releasing (build/release-build.log)" >&2
    grep -n 'FAIL' "$root/build/release-build.log" | head -5 >&2; exit 1; }
echo "release: build and every gate passed"

( cd "$root" && ./nob asan ) >"$root/build/release-asan.log" 2>&1 || {
    echo "release: ./nob asan failed - not releasing (build/release-asan.log)" >&2
    grep -n 'FAIL\|ERROR: AddressSanitizer' "$root/build/release-asan.log" | head -5 >&2; exit 1; }
echo "release: asan passed"

# UBSan under clang as well: gcc's does not report an offset applied to a null pointer, clang's
# does, and both stop the program at a report (nob's -fno-sanitize-recover). Skipped, and said so,
# where there is no clang.
if command -v clang >/dev/null 2>&1; then
    ( cd "$root" && ./nob ubsan -cc clang -build-root build/clang-ubsan ) >"$root/build/release-ubsan-clang.log" 2>&1 || {
        echo "release: ./nob ubsan -cc clang failed - not releasing (build/release-ubsan-clang.log)" >&2
        grep -n 'FAIL\|runtime error' "$root/build/release-ubsan-clang.log" | head -5 >&2; exit 1; }
    echo "release: ubsan (clang) passed"
else
    echo "release: no clang here - ubsan (clang) not run" >&2
fi

# PROVEN_NO_HTTP3 is a documented build option, and nothing else builds it: the whole suite
# built and run with it (-jobs 4: under two minutes on 16 cores, building
# included). Before this gate (v0.100.0
# to v0.112.2) one test did not compile there and another refused its own server.
( cd "$root" && ./nob build -jobs 4 -cflags -DPROVEN_NO_HTTP3 -build-root build/no-http3 ) >"$root/build/release-no-http3.log" 2>&1 || {
    echo "release: the PROVEN_NO_HTTP3 build failed - not releasing (build/release-no-http3.log)" >&2
    grep -n 'error:\|FAIL' "$root/build/release-no-http3.log" | head -5 >&2; exit 1; }
echo "release: PROVEN_NO_HTTP3 build passed"

sh "$root/ops/scripts/project-check.sh" >/dev/null || {
    echo "release: project-check failed (privacy or docs) - not releasing" >&2; exit 1; }
echo "release: project-check passed"

# The site is part of what is released: the PDFs come from it, and its links must resolve
# before the pages that carry them are published.
#
# One date for every build of this release. build-site.sh stamps the PDFs with the date of the
# commit being built, and a release is built twice: at the release commit, whose site output is
# then committed, and again by --publish at that site commit. With HEAD's date the two PDFs
# differed, so the uploaded assets did not match the committed ones (v0.3.0 had to be
# re-published). The commit that last set the version is the same for both builds.
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH=$(git -C "$root" log -1 --format=%ct -- include/proven/version.h 2>/dev/null || true)
    [ -n "$SOURCE_DATE_EPOCH" ] && export SOURCE_DATE_EPOCH
fi
sh "$root/scripts/build-site.sh" >/dev/null || {
    echo "release: the site did not build - not releasing" >&2; exit 1; }
python3 "$root/scripts/check-site-links.py" "$root/docs" >/dev/null || {
    echo "release: the site has broken links - not releasing" >&2; exit 1; }
echo "release: site built, every internal link resolves"

# ── the artefacts ──────────────────────────────────────────────────────────────
dist="$root/dist"
rm -rf "$dist"; mkdir -p "$dist"   # only this release's files: the publisher uploads dist/*
for lang in en ko; do
    cp "$root/docs/$lang/manual.pdf" "$dist/$version-$lang-manual.pdf"
done

make_zip

ls -la "$dist"/$version* | awk '{print "  " $9 "  " $5 " bytes"}'
[ "$publish" = "yes" ] || { echo "release: artefacts in dist/ (pass --publish to upload)"; exit 0; }

# ── publish ────────────────────────────────────────────────────────────────────
tokfile=${GH_TOKEN_FILE:-}
[ -n "$tokfile" ] && [ -f "$tokfile" ] || {
    echo "release: set GH_TOKEN_FILE to the file holding the GitHub token" >&2; exit 1; }
tok=$(tr -d '\n\r ' < "$tokfile")
api() { curl -sS -H "Authorization: token $tok" -H "Accept: application/vnd.github+json" "$@"; }

# The tag is made here rather than by the API, so the release always points at a commit that
# exists locally and has passed the gates above.
if ! git -C "$root" rev-parse "$tag" >/dev/null 2>&1; then
    git -C "$root" tag -a "$tag" -m "$version"
fi
git -C "$root" -c credential.helper="!f(){ echo username=x-access-token; echo \"password=\$(cat '$tokfile')\"; };f" \
    push origin "refs/tags/$tag" >/dev/null 2>&1 || true

notes_file="$root/build/release-notes.md"
python3 - "$root/CHANGELOG.md" "$version" > "$notes_file" <<'PY'
import re, sys
text = open(sys.argv[1], encoding='utf-8').read()
version = sys.argv[2]
# The release notes are the changelog entry for this version - one source, not two. The
# heading is Keep-a-Changelog style, `## [x.y.z] - YYYY-MM-DD`, so it is found by the bare number.
number = version.split('-v')[-1]
m = re.search(r'\n## \[' + re.escape(number) + r'\][^\n]*\n(.*?)(?=\n## \[|\n\[)', text, re.S)
print((m.group(1).strip() if m else 'See CHANGELOG.md.'))
PY

existing=$(api "https://api.github.com/repos/$repo/releases/tags/$tag" | python3 -c "import json,sys; d=json.load(sys.stdin); print(d.get('id') or '')")
if [ -n "$existing" ]; then
    echo "release: the release for $tag already exists (id $existing)"
    rel_id=$existing
else
    rel_id=$(python3 - "$notes_file" "$tag" "$version" <<'PY' | api -X POST "https://api.github.com/repos/$repo/releases" -d @- | python3 -c "import json,sys; d=json.load(sys.stdin); print(d.get('id') or ''); sys.stderr.write(str(d.get('message',''))+'\n')"
import json, sys
notes = open(sys.argv[1], encoding='utf-8').read()
print(json.dumps({"tag_name": sys.argv[2], "name": sys.argv[3], "body": notes,
                  "draft": False, "prerelease": False}))
PY
)
    [ -n "$rel_id" ] || { echo "release: could not create the release" >&2; exit 1; }
    echo "release: created release $rel_id"
fi

# An upload that is refused must say so. The first version of this printed "uploaded" with the
# status code beside it and carried on, so a 422 - the code GitHub returns when an asset of that
# name is already there - read as success. A release that silently kept an older artefact than
# the one just built is exactly the failure the gates above exist to prevent.
upload_failed=0
for f in "$dist/$version-en-manual.pdf" "$dist/$version-ko-manual.pdf" "$dist/$version.zip"; do
    name=$(basename "$f")
    code=$(curl -sS -X POST -H "Authorization: token $tok" \
                -H "Content-Type: application/octet-stream" \
                --data-binary @"$f" \
                "https://uploads.github.com/repos/$repo/releases/$rel_id/assets?name=$name" \
                -o /dev/null -w "%{http_code}")
    case "$code" in
        201) echo "  uploaded $name" ;;
        422)
            # Already present. Same name is not the same bytes, so say which it is rather than
            # assuming: an asset from an earlier build of the same tag has to be replaced.
            # Compared by SHA-256, not size: build-site.sh makes the PDFs reproducible, so the same
            # commit gives the same bytes - and two builds of one source used to differ at the same
            # length, which a size check cannot see. GitHub reports an asset's digest; if it does
            # not, fetch the asset and hash it.
            existing=$(api "https://api.github.com/repos/$repo/releases/$rel_id/assets" |
                python3 -c "import json,sys
name=sys.argv[1]
for a in json.load(sys.stdin):
    if a['name'] == name:
        print(a['id'], a['size'], (a.get('digest') or 'sha256:-').split(':', 1)[1]); break" "$name")
            set -- $existing
            built_sha=$(sha256sum "$f" | cut -d' ' -f1)
            up_sha=${3:--}
            if [ "$up_sha" = "-" ] && [ -n "${1:-}" ]; then
                # -f, and into a file: an error body or an interrupted download must not be
                # hashed as if it were the asset - that would read as "different" and delete a
                # correct asset. A fetch that fails leaves the hash unknown.
                fetched=$(mktemp)
                if curl -fsSL -H "Authorization: token $tok" -H "Accept: application/octet-stream" \
                        "https://api.github.com/repos/$repo/releases/assets/$1" -o "$fetched"; then
                    up_sha=$(sha256sum "$fetched" | cut -d' ' -f1)
                fi
                rm -f "$fetched"
            fi
            if [ "$up_sha" = "-" ]; then
                echo "  FAILED to read the uploaded $name to compare it; leaving it in place" >&2
                upload_failed=1
            elif [ "$up_sha" = "$built_sha" ]; then
                echo "  already present, same SHA-256: $name"
            else
                echo "  replacing $name (uploaded sha256 $(printf '%.12s' "$up_sha"), built $(printf '%.12s' "$built_sha"))"
                api -X DELETE "https://api.github.com/repos/$repo/releases/assets/${1:-0}" >/dev/null
                code=$(curl -sS -X POST -H "Authorization: token $tok" \
                            -H "Content-Type: application/octet-stream" \
                            --data-binary @"$f" \
                            "https://uploads.github.com/repos/$repo/releases/$rel_id/assets?name=$name" \
                            -o /dev/null -w "%{http_code}")
                [ "$code" = "201" ] || { echo "  FAILED to replace $name ($code)" >&2; upload_failed=1; }
            fi
            ;;
        *) echo "  FAILED $name ($code)" >&2; upload_failed=1 ;;
    esac
done
[ "$upload_failed" = "0" ] || { echo "release: an asset did not upload - the release is incomplete" >&2; exit 1; }

echo "release: https://github.com/$repo/releases/tag/$tag"
