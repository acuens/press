#!/usr/bin/env bash
# Builds, tests, benchmarks and audits acuens/press (PDF 1.7 and, since 1.1, EPUB 3.3). Linux, macOS,
# Windows (MSYS2 or Git Bash with MinGW-w64). Runs under Bash 3.2 (macOS /bin/bash) to 5.x.
#
#   ./build.sh                  deps, build, test, bench, audit
#   ./build.sh build            build/acuens-press (the CLI), build/acuens-press-studio (the
#                               studio) and build/libacuens_press.a (the engine, no main)
#   ./build.sh test             test_press (Deflate, TrueType, PDF, parser, math, charts, layout,
#                               mutation fuzzing, a hundred pages), and again under ASan + UBSan on
#                               Linux; pdf_seam_test (the PDF writer's three sources alone);
#                               embed_test (the library); the CLI's --selftest; the showcase as PDF
#                               and PNG; test/pdf_audit.py (structure, xref, Flate, font subsets,
#                               text through ToUnicode, outlines, links, determinism, Chinese
#                               paths, exit codes; the design and editorial samples); the
#                               studio's --selftest and --snapshot; the four samples and an
#                               --embed-fonts book as EPUB 3.3 through test/epub_audit.py (OCF,
#                               XML, manifest, links, ids, privacy, determinism, renamed classes)
#   ./build.sh bench            a hundred pages: time and peak memory against the gates, and the
#                               EPUB of the same laid-out book against its own
#   ./build.sh audit [PART]     hard gates; PART: binaries, source, workflows, privacy or all
#   ./build.sh deps             fetch (if needed) and check the pinned dependency only
#   ./build.sh update-deps TAG  pin acuens/ui to its release TAG (vX.Y.Z): rewrites deps.lock
#
# The studio is drawn by acuens/ui, pinned in deps.lock: an immutable commit, its archive and
# each file used, by SHA-256. It comes, in this order, from ACUENS_UI_DIR (a source tree of
# your own: offline work, joint development), from build/_deps/acuens-ui-<version> (checked
# file by file on every use) or from the pinned URL (the archive and every file checked
# before anything is moved into place). Nothing follows a branch: only update-deps moves the
# pin. The CLI and the library need no dependency at all.
#
# Environment (all optional):
#   CC             C compiler. Default: cc (gcc on Windows)
#   PYTHON         Python 3.8+. Default: .venv's python, then python3, then python
#   ACUENS_UI_DIR  an acuens/ui source tree used instead of build/_deps (build.sh audit still
#                  requires its files to match deps.lock)
#   SANITIZE=0     skip the ASan + UBSan tests on Linux
#   FUZZ           mutations of test_press's fuzzer. Default: 6000
#   AUDIT_IDENTITY=0  audit privacy without checking commit authors
set -euo pipefail
cd "$(dirname "$0")"

# the programs' sizes in bytes, at most (1.1: the EPUB 3.3 writer), GCC's and Clang's
CLI_MAX=415000
CLI_MAX_CLANG=435000
STUDIO_MAX=535000
STUDIO_MAX_CLANG=565000
MACOS_MIN=12.0
GLIBC_MAX=2.34
BENCH_MS=70         # a hundred and one pages, the median of five builds, milliseconds
BENCH_MIB=16        # their peak memory, MiB
BENCH_EPUB_MS=25    # 1.1: the EPUB of the same laid-out book (no cover, the reader's fonts), the median, milliseconds
WARN=(-std=c99 -O2 -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -Iinclude -Isrc)
# code generation: no loop unrolling (GCC's -O2 default, also for Clang) and no jump tables; the
# library's objects and the programs on Linux and macOS: sections for --gc-sections / -dead_strip
# (on Windows the programs use link-time optimization instead: see link_flags)
OBJSECT=(-ffunction-sections -fdata-sections -fno-unroll-loops -fno-jump-tables)
SECT=("${OBJSECT[@]}")
# the PDF boundary: these three sources build and link alone (test/pdf_seam_test.c)
PDFKIT=(src/apress_pdf.c src/apress_ttf_subset.c src/apress_deflate.c)
# the engine: the boundary, the publishing modules (1.1: the EPUB writer) and the thin platform layer
ENGINE=("${PDFKIT[@]}" src/apress_parse.c src/apress_math.c src/apress_chart.c src/apress_css.c src/apress_flow.c src/apress_render.c src/apress_epub.c
    src/apress_os.c)
DEPS_LOCK=deps.lock
UI=          # the acuens/ui source tree, once resolved (deps_resolve sets UI_SRC and STUDIO_PLAT too)
# ASan + UBSan; float-cast-overflow named too (clang's "undefined" has it, gcc's does not)
SAN=(-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all)

die() { echo "build.sh: $*" >&2; exit 1; }

case "$(uname -s)" in
    MINGW* | MSYS* | CYGWIN*) OS=windows EXE=.exe ;;
    Darwin) OS=macos EXE='' ;;
    Linux) OS=linux EXE='' ;;
    *) die "unsupported system $(uname -s)" ;;
esac
CLI=build/acuens-press$EXE
STUDIO=build/acuens-press-studio$EXE
LIB=build/libacuens_press.a

case $OS in
    windows)
        STUDIO_LIBS=(-luser32 -lgdi32 -limm32 -lshell32 -ldwmapi)
        # No -fdata-sections for the programs: MinGW ld would write zero-filled variables into
        # .data, and LTO removes what is unused anyway.
        SECT=(-fno-unroll-loops -fno-jump-tables) ;;
    macos) STUDIO_LIBS=(-framework Cocoa) ;;
    linux) STUDIO_LIBS=() ;;
esac

find_python() {
    local c
    for c in "${PYTHON:-}" .venv/bin/python .venv/Scripts/python.exe python3 python; do
        [ -n "$c" ] || continue
        if command -v "$c" >/dev/null 2>&1 && "$c" -c 'import sys; sys.exit(sys.version_info < (3, 8))' >/dev/null 2>&1; then
            echo "$c"
            return 0
        fi
    done
    return 1
}

# ---------------------------------------------------------------- the pinned dependency

# the value of a "key value" line of deps.lock
lock_get() {
    local k v rest
    while read -r k v rest; do
        if [ "$k" = "$1" ] && [ -n "$v" ]; then
            echo "$v"
            return 0
        fi
    done <"$DEPS_LOCK"
    return 1
}

# "sha256 path" for every file line of deps.lock
lock_files() {
    local k sha path rest
    while read -r k sha path rest; do
        if [ "$k" = file ]; then echo "$sha $path"; fi
    done <"$DEPS_LOCK"
}

sha256_of() {
    local py
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d' ' -f1
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | cut -d' ' -f1
    else
        py=$(find_python) || die "no sha256sum, shasum or Python to check $1"
        "$py" -c 'import hashlib, sys; print(hashlib.sha256(open(sys.argv[1], "rb").read()).hexdigest())' "$1"
    fi
}

download() {
    local py
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --retry 3 --retry-delay 2 -o "$2" "$1"
    else
        py=$(find_python) || die "no curl and no Python to download $1"
        "$py" -c 'import sys, urllib.request; urllib.request.urlretrieve(sys.argv[1], sys.argv[2])' "$1" "$2"
    fi
}

# 0 when every file of deps.lock is in directory $1 with its SHA-256; the differences on stderr
deps_check() {
    local dir=$1 sha path got n=0 bad=0
    while read -r sha path; do
        [ -n "$sha" ] || continue
        n=$((n + 1))
        if [ ! -f "$dir/$path" ]; then
            echo "[deps] $dir/$path: missing" >&2
            bad=1
            continue
        fi
        got=$(sha256_of "$dir/$path")
        if [ "$got" != "$sha" ]; then
            echo "[deps] $dir/$path: sha256 $got, deps.lock says $sha" >&2
            bad=1
        fi
    done <<EOF
$(lock_files)
EOF
    [ "$n" -gt 0 ] && [ "$bad" = 0 ]
}

# the pin itself: a commit (40 hex digits) in a URL of that commit, never a branch
lock_sane() {
    local commit url tsha re40='^[0-9a-f]{40}$' re64='^[0-9a-f]{64}$'
    [ -f "$DEPS_LOCK" ] || die "$DEPS_LOCK is missing"
    [ ! -e third_party ] || die "third_party/ is not allowed: dependencies come through deps.lock"
    commit=$(lock_get commit) || die "$DEPS_LOCK: no commit"
    url=$(lock_get url) || die "$DEPS_LOCK: no url"
    tsha=$(lock_get tarball_sha256) || die "$DEPS_LOCK: no tarball_sha256"
    lock_get version >/dev/null || die "$DEPS_LOCK: no version"
    [[ $commit =~ $re40 ]] || die "$DEPS_LOCK: commit $commit is not 40 hex digits"
    [[ $tsha =~ $re64 ]] || die "$DEPS_LOCK: tarball_sha256 $tsha is not 64 hex digits"
    case $url in
        https://*/"$commit".tar.gz) ;;
        *) die "$DEPS_LOCK: url $url is not the archive of commit $commit" ;;
    esac
    [ -n "$(lock_files)" ] || die "$DEPS_LOCK: no file lines"
}

# downloads the pinned archive, checks it and every file, keeps the files of deps.lock only
# and moves them into place in one rename
deps_fetch() {
    local dir=$1 ver url want got tmp sha path n
    ver=$(lock_get version)
    url=$(lock_get url)
    want=$(lock_get tarball_sha256)
    mkdir -p build/_deps
    tmp=build/_deps/.tmp-$$
    rm -rf "$tmp"
    mkdir -p "$tmp/tree" "$tmp/ui"
    echo "[deps] fetching acuens/ui $ver: $url" >&2
    if ! download "$url" "$tmp/archive.tar.gz"; then
        rm -rf "$tmp"
        die "[deps] cannot download $url (offline? set ACUENS_UI_DIR to an acuens/ui $ver source tree)"
    fi
    got=$(sha256_of "$tmp/archive.tar.gz")
    if [ "$got" != "$want" ]; then
        rm -rf "$tmp"
        die "[deps] $url: sha256 $got, deps.lock says $want: refused, nothing kept"
    fi
    if ! tar -xzf "$tmp/archive.tar.gz" -C "$tmp/tree" --strip-components=1; then
        rm -rf "$tmp"
        die "[deps] cannot unpack $url"
    fi
    if ! deps_check "$tmp/tree"; then
        rm -rf "$tmp"
        die "[deps] the files of $url do not match deps.lock: refused, nothing kept"
    fi
    if ! grep -q "#define AUI_VERSION \"$ver\"" "$tmp/tree/include/acuens_ui.h"; then
        rm -rf "$tmp"
        die "[deps] include/acuens_ui.h is not AUI_VERSION $ver"
    fi
    n=0
    while read -r sha path; do
        mkdir -p "$tmp/ui/$(dirname "$path")"
        cp "$tmp/tree/$path" "$tmp/ui/$path"
        n=$((n + 1))
    done <<EOF
$(lock_files)
EOF
    echo "$url $want" >"$tmp/ui/.verified"
    rm -rf "$dir"
    mv "$tmp/ui" "$dir"
    rm -rf "$tmp"
    echo "[deps] acuens/ui $ver: archive and $n files match deps.lock -> $dir" >&2
}

# sets UI to the acuens/ui source tree: ACUENS_UI_DIR, the checked cache, or a download
deps_resolve() {
    local ver dir
    [ -z "$UI" ] || return 0
    lock_sane
    ver=$(lock_get version)
    if [ -n "${ACUENS_UI_DIR:-}" ]; then
        [ -f "$ACUENS_UI_DIR/include/acuens_ui.h" ] || die "ACUENS_UI_DIR=$ACUENS_UI_DIR has no include/acuens_ui.h"
        UI=$ACUENS_UI_DIR
        if deps_check "$UI" 2>/dev/null; then
            echo "[deps] using ACUENS_UI_DIR=$UI (matches deps.lock)" >&2
        else
            echo "[deps] using ACUENS_UI_DIR=$UI (differs from deps.lock: for development only; build.sh audit refuses it)" >&2
        fi
    else
        dir=build/_deps/acuens-ui-$ver
        if [ -f "$dir/.verified" ] && [ -f "$dir/include/acuens_ui.h" ] && deps_check "$dir"; then
            echo "[deps] acuens/ui $ver: $dir, every file checked against deps.lock (no download)" >&2
        else
            if [ -d "$dir" ]; then echo "[deps] $dir does not match deps.lock: fetched again" >&2; fi
            deps_fetch "$dir"
        fi
        UI=$dir
    fi
    UI_SRC=("$UI/src/aui_ttf.c" "$UI/src/aui_cmd.c" "$UI/src/aui_rast.c" "$UI/src/aui_ui.c" "$UI/src/aui_svg.c" "$UI/src/aui_cursor.c")
    case $OS in
        windows) STUDIO_PLAT=("$UI/src/aui_plat_win.c") ;;
        macos) STUDIO_PLAT=("$UI/src/aui_plat_mac.m") ;;
        linux) STUDIO_PLAT=("$UI/src/aui_plat_x11.c") ;;
    esac
}

# the commit a release tag points at (an annotated tag's target)
tag_commit() {
    local repo=$1 tag=$2 out sha ref plain='' peeled='' py
    if command -v git >/dev/null 2>&1; then
        out=$(git ls-remote --tags "https://github.com/$repo.git" "refs/tags/$tag" "refs/tags/$tag^{}") || return 1
        while read -r sha ref; do
            case $ref in
                "refs/tags/$tag^{}") peeled=$sha ;;
                "refs/tags/$tag") plain=$sha ;;
            esac
        done <<EOF
$out
EOF
        if [ -n "$peeled" ]; then echo "$peeled"; else echo "$plain"; fi
    else
        py=$(find_python) || return 1
        "$py" - "$repo" "$tag" <<'PY'
import json, sys, urllib.request
repo, tag = sys.argv[1], sys.argv[2]
def get(url):
    req = urllib.request.Request(url, headers={"Accept": "application/vnd.github+json", "User-Agent": "acuens-press-build"})
    with urllib.request.urlopen(req) as r:
        return json.load(r)
o = get("https://api.github.com/repos/%s/git/ref/tags/%s" % (repo, tag))["object"]
while o["type"] == "tag":
    o = get(o["url"])["object"]
print(o["sha"])
PY
    fi
}

# by hand only: pins acuens/ui to a release tag, its archive and the files deps.lock lists
update_deps() {
    local tag=${1:-} ver repo commit url tmp sha path re40='^[0-9a-f]{40}$'
    [ -n "$tag" ] || die "update-deps: name a release tag, e.g. ./build.sh update-deps v1.0.0"
    case $tag in
        v[0-9]*.[0-9]*.[0-9]*) ;;
        *) die "update-deps: '$tag' is not a release tag vMAJOR.MINOR.PATCH (branches are never pinned)" ;;
    esac
    ver=${tag#v}
    repo=$(lock_get repo) || die "$DEPS_LOCK: no repo"
    commit=$(tag_commit "$repo" "$tag") || die "update-deps: cannot look up $tag in $repo"
    [[ $commit =~ $re40 ]] || die "update-deps: $repo has no tag $tag"
    url=https://github.com/$repo/archive/$commit.tar.gz
    mkdir -p build/_deps
    tmp=build/_deps/.tmp-$$
    rm -rf "$tmp"
    mkdir -p "$tmp/tree"
    download "$url" "$tmp/archive.tar.gz" || { rm -rf "$tmp"; die "update-deps: cannot download $url"; }
    sha=$(sha256_of "$tmp/archive.tar.gz")
    tar -xzf "$tmp/archive.tar.gz" -C "$tmp/tree" --strip-components=1 || { rm -rf "$tmp"; die "update-deps: cannot unpack $url"; }
    if ! grep -q "#define AUI_VERSION \"$ver\"" "$tmp/tree/include/acuens_ui.h"; then
        rm -rf "$tmp"
        die "update-deps: $tag's include/acuens_ui.h is not AUI_VERSION $ver"
    fi
    {
        grep '^#' "$DEPS_LOCK" || true
        echo "repo $repo"
        echo "version $ver"
        echo "tag $tag"
        echo "commit $commit"
        echo "url $url"
        echo "tarball_sha256 $sha"
    } >"$tmp/deps.lock"
    while read -r sha path; do
        [ -n "$path" ] || continue
        [ -f "$tmp/tree/$path" ] || { rm -rf "$tmp"; die "update-deps: $tag has no $path"; }
        echo "file $(sha256_of "$tmp/tree/$path") $path" >>"$tmp/deps.lock"
    done <<EOF
$(lock_files)
EOF
    if cmp -s "$tmp/deps.lock" "$DEPS_LOCK"; then
        echo "update-deps: $repo $tag ($commit): deps.lock unchanged"
    else
        diff "$DEPS_LOCK" "$tmp/deps.lock" || true
        mv "$tmp/deps.lock" "$DEPS_LOCK"
        echo "update-deps: $repo $tag ($commit) pinned in deps.lock; review and commit it"
    fi
    rm -rf "$tmp"
}

# ---------------------------------------------------------------- building

compiler() {
    local cc=${CC:-cc}
    if [ "$OS" = windows ]; then
        cc=${CC:-gcc}
        "$cc" -dumpmachine 2>/dev/null | grep -Eq 'mingw|windows-gnu' ||
            die "on Windows, CC must be a MinGW-w64 gcc or clang (got $("$cc" -dumpmachine 2>&1))"
    fi
    echo "$cc"
}

is_clang() {
    local defs
    # read whole before matching (pipefail); the empty input from the shell, not /dev/null
    defs=$("$1" -dM -E -x c - </dev/null 2>/dev/null || true)
    case $defs in *__clang__*) return 0 ;; *) return 1 ;; esac
}

# the archiver of the compiler: gcc-ar or llvm-ar when there is one, else ar
archiver() {
    local cc=$1 a
    for a in "${AR:-}" "$(dirname "$(command -v "$cc")")/llvm-ar" "$(dirname "$(command -v "$cc")")/ar" llvm-ar ar; do
        [ -n "$a" ] || continue
        if command -v "$a" >/dev/null 2>&1; then
            echo "$a"
            return 0
        fi
    done
    die "no archiver (set AR)"
}

# the hardening of each system; $1: cli or studio
link_flags() {
    local cc=$2
    case $OS in
        linux)
            # No _GNU_SOURCE anywhere: glibc 2.38+ would redirect symbols past GLIBC_2.34. No
            # unwind tables (.eh_frame, as in acuens/ui's build): C without exceptions, a
            # stripped program, no threads, no pthread_exit or cancellation to unwind through.
            # GCC links the engine with link-time optimization as on Windows (one partition,
            # points-to analysis): R5's CSS layer made the studio 432 KB without it, 424 KB with it.
            # Last on the line: compile_studio takes acuens/ui's objects without it. Clang needs a
            # linker plugin for it on Linux: not assumed.
            local f="-fPIE -pie -fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2"
            f="$f -fno-asynchronous-unwind-tables -fno-unwind-tables -Wl,--gc-sections -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack -s"
            if ! is_clang "$cc"; then f="$f -flto -flto-partition=one -fipa-pta"; fi
            echo "$f" ;;
        macos)
            echo "-mmacosx-version-min=$MACOS_MIN" -fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2 "-Wl,-dead_strip" ;;
        windows)
            # static runtime pieces (no libgcc / libwinpthread DLLs), ASLR and DEP; the CLI takes
            # UTF-8 arguments through wmain, the studio is a GUI program. GCC assumes 32-byte
            # aligned stacks for AVX spills (the UI's AVX2 raster), Windows gives 16: unaligned
            # moves. Clang realigns the stack itself.
            # Link-time optimization: MinGW ld's default script keeps every .pdata section
            # (KEEP(*(.pdata*))) and each one refers to its function, so --gc-sections removes no
            # function at all. LTO drops what nothing calls before code is generated. No unwind
            # tables (.pdata / .xdata), as on Linux: C without exceptions or handlers, no
            # setjmp / longjmp, stripped; a fault ends the process either way, only a debugger's
            # or a crash dump's stack walk through the engine is lost (R5: 10 KB less). GCC in one
            # partition (the same code every time, no parallel jobs) with interprocedural
            # points-to analysis; Clang through lld, its LTO linker, the runtime's few unwind
            # entries, its .eh_frame stub and its 16-byte TLS template merged into .rdata (each
            # section is padded to 512 bytes; the loader only reads the template, and the TLS
            # index it writes lives in .bss). Not .tls into .data: .bss would then fill the file.
            # Clang's memset a call, not stores unrolled in place (the same bytes set, 300 B less).
            local f="-static -s -Wl,--gc-sections -Wl,--dynamicbase -Wl,--nxcompat -Wl,--high-entropy-va -flto"
            f="$f -fno-asynchronous-unwind-tables -fno-unwind-tables"
            if is_clang "$cc"; then
                f="$f -fno-builtin-memset -fuse-ld=lld -Wl,-Xlink=-merge:.eh_frame=.rdata -Wl,-Xlink=-merge:.pdata=.rdata -Wl,-Xlink=-merge:.tls=.rdata"
            else
                f="$f -flto-partition=one -fipa-pta"
            fi
            if [ "$1" = cli ]; then f="$f -municode"; else f="$f -mwindows"; fi
            if [ "$1" = studio ] && ! is_clang "$cc"; then f="$f -Wa,-muse-unaligned-vector-move"; fi
            echo "$f" ;;
    esac
}

sign_macos() {
    if [ "$OS" = macos ]; then
        strip "$1"
        codesign --force --sign - "$1" # strip invalidates the ad-hoc signature
    fi
}

build_cli() {
    local cc
    cc=$(compiler)
    mkdir -p build
    # shellcheck disable=SC2046
    "$cc" "${WARN[@]}" "${SECT[@]}" $(link_flags cli "$cc") -o "$CLI" src/apress_cli.c "${ENGINE[@]}"
    sign_macos "$CLI"
    echo "cli: $CLI $(wc -c < "$CLI" | tr -d ' ') bytes ($("$CLI" --version))"
}

build_lib() {
    local cc ar f objs=()
    cc=$(compiler)
    ar=$(archiver "$cc")
    rm -rf build/obj
    mkdir -p build/obj
    for f in "${ENGINE[@]}"; do
        "$cc" "${WARN[@]}" "${OBJSECT[@]}" -c -o "build/obj/$(basename "$f" .c).o" "$f"
        objs+=("build/obj/$(basename "$f" .c).o")
    done
    rm -f "$LIB"
    "$ar" rcs "$LIB" ${objs[@]+"${objs[@]}"}
    echo "lib: $LIB $(wc -c < "$LIB" | tr -d ' ') bytes (${#objs[@]} objects, no main)"
}

# $1: output; $2: hardened (the release flags) or plain (a sanitizer build); the rest: more flags
compile_studio() {
    local cc out=$1 kind=$2 extra=() flags=''
    shift 2
    cc=$(compiler)
    deps_resolve
    mkdir -p build
    if [ "$OS" = macos ]; then extra=(-fobjc-arc); fi
    # acuens/ui's aui_svg.c holds its icons in one 4.6 KB literal: past the 4095 bytes C99 asks
    # every compiler to take (-Wpedantic), taken by all of ours; the engine's sources have none
    extra+=(-Wno-overlength-strings)
    if [ "$kind" = hardened ]; then flags=$(link_flags studio "$cc"); fi
    local ui=("${UI_SRC[@]}" "${STUDIO_PLAT[@]}") f
    if [ "$OS" = linux ] && [ "${flags% -flto *}" != "$flags" ]; then
        # Linux GCC: the engine through link-time optimization, acuens/ui as plain objects with
        # the same warnings and hardening, the way its own build makes them: inlined across the
        # whole program, its X11 cursor's hot spot (written by aui_cursor_raster) looks unset to
        # GCC 14 (-Wmaybe-uninitialized), and a pinned dependency is neither changed nor silenced
        rm -rf build/obj-ui
        mkdir -p build/obj-ui
        ui=()
        for f in "${UI_SRC[@]}" "${STUDIO_PLAT[@]}"; do
            # shellcheck disable=SC2086
            "$cc" "${WARN[@]}" -I"$UI/include" -I"$UI/src" "${SECT[@]}" ${extra[@]+"${extra[@]}"} ${flags% -flto *} -c \
                -o "build/obj-ui/$(basename "$f" .c).o" "$f"
            ui+=("build/obj-ui/$(basename "$f" .c).o")
        done
    fi
    # shellcheck disable=SC2086
    "$cc" "${WARN[@]}" -I"$UI/include" -I"$UI/src" "${SECT[@]}" ${extra[@]+"${extra[@]}"} $flags ${1+"$@"} \
        -o "$out" src/apress_studio.c "${ENGINE[@]}" ${ui[@]+"${ui[@]}"} ${STUDIO_LIBS[@]+"${STUDIO_LIBS[@]}"}
}

build_studio() {
    compile_studio "$STUDIO" hardened
    sign_macos "$STUDIO"
    echo "studio: $STUDIO $(wc -c < "$STUDIO" | tr -d ' ') bytes ($("$STUDIO" --version))"
}

build_all() {
    build_cli
    build_lib
    build_studio
}

# $1: output; the rest: more flags
build_test() {
    local cc out=$1 extra=()
    shift
    cc=$(compiler)
    if [ $# -gt 0 ]; then extra=("$@"); fi
    "$cc" "${WARN[@]}" -Itest ${extra[@]+"${extra[@]}"} -o "$out" test/test_press.c "${ENGINE[@]}"
}

# $1: a -fsanitize= list
sanitizers_work() {
    local cc
    cc=$(compiler)
    mkdir -p build
    echo 'int main(void){return 0;}' > build/san_probe.c
    "$cc" "-fsanitize=$1" -o build/san_probe build/san_probe.c >/dev/null 2>&1 && ./build/san_probe
}

# ---------------------------------------------------------------- the commands

run_tests() {
    local py cc fuzz=${FUZZ:-6000} font
    py=$(find_python) || die "test: needs Python 3.8+ (set PYTHON)"
    cc=$(compiler)
    mkdir -p build
    build_test "build/test_press$EXE"
    "./build/test_press$EXE" --fuzz "$fuzz" --scale-pdf build/scale-1000.pdf --scale-epub build/scale-1000.epub
    if [ "$OS" = linux ] && [ "${SANITIZE:-1}" != 0 ]; then
        sanitizers_work address,undefined,float-cast-overflow || die "test: the compiler cannot build with ASan + UBSan (SANITIZE=0 to skip)"
        build_test build/test_press_asan "${SAN[@]}"
        echo "test_press under ASan + UBSan (float-cast-overflow included):"
        ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 ./build/test_press_asan --fuzz "$fuzz"
    fi
    # the PDF boundary alone: these three sources and the test, nothing else of the engine
    "$cc" "${WARN[@]}" -Itest -o "build/pdf_seam_test$EXE" test/pdf_seam_test.c "${PDFKIT[@]}"
    build_all # never test a stale program
    # the library from the outside: the public header and libacuens_press.a only
    "$cc" -std=c99 -O2 -Wall -Wextra -Wpedantic -Werror -Iinclude -o "build/embed_test$EXE" test/embed_test.c "$LIB"
    "./build/embed_test$EXE" examples/showcase.md
    "$CLI" --selftest
    rm -rf build/showcase
    mkdir -p build/showcase
    "$CLI" build examples/showcase.md -o build/showcase/showcase.pdf --deterministic
    "$CLI" render examples/showcase.md -o build/showcase/png --dpi 110 --pages 1-3
    font=$("$py" -I test/pdf_audit.py --print-font "$CLI" 2>/dev/null || true)
    "$py" -I test/pdf_audit.py --seam "build/pdf_seam_test$EXE" ${font:+--font "$font"} --work build/pdf-audit/seam
    "$py" -I test/pdf_audit.py --pdf build/scale-1000.pdf --margin 0 # a thousand pages, card frames and anchors
    "$py" -I test/epub_audit.py --epub build/scale-1000.epub        # 1.1: their EPUB, a chapter each, links across them
    "$py" -I test/pdf_audit.py --cli "$CLI" --showcase examples/showcase.md --design examples/design.md --editorial examples/editorial.md \
        --stylesheet examples/print-css.md --work build/pdf-audit
    # 1.1: the samples as EPUB 3.3, one with its fonts embedded, the sheets' classes renamed: OCF, XML, package, links, privacy
    "$py" -I test/epub_audit.py --cli "$CLI" --showcase examples/showcase.md --design examples/design.md --editorial examples/editorial.md \
        --stylesheet examples/print-css.md --work build/epub-audit
    "$STUDIO" --selftest examples/showcase.md
    rm -rf build/test-snapshots
    "$STUDIO" --snapshot build/test-snapshots examples/showcase.md
    "$py" -I test/audit.py --png build/test-snapshots
}

bench() {
    [ -x "$CLI" ] || build_cli
    "$CLI" --bench --gate-ms "$BENCH_MS" --gate-mib "$BENCH_MIB" --gate-epub-ms "$BENCH_EPUB_MS"
}

# the programs: size, libraries, hardening, the library's symbols, self-tests
audit_binaries() {
    local py
    py=$(find_python) || die "audit: needs Python 3.8+"
    [ -x "$CLI" ] && [ -x "$STUDIO" ] && [ -f "$LIB" ] || die "audit binaries: build first (./build.sh build)"
    local cm=$CLI_MAX sm=$STUDIO_MAX
    if is_clang "$(compiler)"; then cm=$CLI_MAX_CLANG sm=$STUDIO_MAX_CLANG; fi
    "$py" -I test/audit.py --binaries build --os "$OS" --cli-max "$cm" --studio-max "$sm" \
        --glibc-max "$GLIBC_MAX" --macos-min "$MACOS_MIN"
    "$CLI" --selftest >/dev/null || die "audit binaries: the CLI's --selftest failed"
    "$STUDIO" --selftest examples/showcase.md >/dev/null || die "audit binaries: the studio's --selftest failed"
    echo "audit binaries: CLI and studio self-tests PASS"
}

audit() {
    local py
    py=$(find_python) || die "audit: needs Python 3.8+"
    case ${1:-all} in
        binaries) audit_binaries ;;
        source)
            deps_resolve
            "$py" -I test/audit.py --source . --deps "$UI" ;;
        workflows) "$py" -I test/audit.py --workflows .github/workflows ;;
        privacy)
            if [ "${AUDIT_IDENTITY:-1}" = 0 ]; then "$py" -I test/audit.py --privacy . --any-author
            else "$py" -I test/audit.py --privacy .; fi ;;
        all)
            audit_binaries
            deps_resolve
            "$py" -I test/audit.py --source . --deps "$UI" --workflows .github/workflows
            audit privacy
            echo "audit: all gates PASS" ;;
        *) die "audit: unknown part $1 (binaries, source, workflows, privacy, all)" ;;
    esac
}

case ${1:-all} in
    build) build_all ;;
    cli) build_cli ;;
    lib) build_lib ;;
    studio) build_studio ;;
    test) run_tests ;;
    bench) bench ;;
    audit) audit "${2:-all}" ;;
    deps) deps_resolve ;;
    update-deps) update_deps "${2:-}" ;;
    all) deps_resolve; build_all; run_tests; bench; audit all ;;
    *) die "unknown command $1 (build, cli, lib, studio, test, bench, audit, deps, update-deps)" ;;
esac
