#!/usr/bin/env python3
"""Static and binary audit gates of acuens/press (./build.sh audit). Standard library only
(PyYAML, where installed, also parses the workflows).

    audit.py --source . [--deps DIR]       layout; the public headers; the stand-alone PDF boundary
                                           (its three sources include nothing of the engine and
                                           name none of its symbols); no third-party library and no
                                           C++; no platform header outside the platform files; no
                                           <math.h> and no libm call anywhere; no _GNU_SOURCE; no
                                           third_party: deps.lock pins acuens/ui to a commit, and
                                           with --deps the tree in use matches it file for file;
                                           the compiler flags and the gates; Bash 3.2 rules; LF
    audit.py --workflows .github/workflows YAML syntax line by line; started only by hand; pinned
                                           actions; runners; artifacts kept a day; the release
                                           notes standard; three CLIs, three studios, the source
                                           tarball, SHA256SUMS.txt, acuens-release.json, SLSA v4.2.2
    audit.py --privacy . [--deny-list F]   personal paths, tokens, keys and e-mail addresses in files,
                                           names, git objects and commits; commit identity; remote
                                           URLs (allowed, but no password, token or local path); modes
    audit.py --binaries build --os OS ...  sizes, linked libraries, hardening, glibc symbol versions,
                                           the macOS deployment target and signature; the library's
                                           symbols (apress_ only, no main)
    audit.py --png DIR                     the studio's two snapshots
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import zlib

checks = 0


def check(cond, msg):
    global checks
    checks += 1
    if not cond:
        print(f"audit: FAIL: {msg}", file=sys.stderr)
        sys.exit(1)


def read(root, path):
    with open(os.path.join(root, path), encoding="utf-8") as f:
        return f.read()


def code_only(text):
    """C source without comments and string literals"""
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    text = re.sub(r"'(?:[^'\\\n]|\\.)'", "' '", text)
    return re.sub(r'"(?:[^"\\\n]|\\.)*"', '""', text)


# ---------------------------------------------------------------- source

LAYOUT = ["include/apress_pdf.h", "include/acuens_press.h", "src/apress_internal.h", "src/apress_core.h", "src/apress_deflate.c",
          "src/apress_ttf_subset.c", "src/apress_pdf.c", "src/apress_parse.c", "src/apress_math.c", "src/apress_chart.c",
          "src/apress_flow.c", "src/apress_render.c", "src/apress_epub.c", "src/apress_os.c", "src/apress_cli.c", "src/apress_studio.c",
          "examples/showcase.md", "examples/design.md", "examples/editorial.md", "examples/print-css.md", "examples/print-css.css",
          "src/apress_css.c", "test/test_r5.h", "test/test_r6.h", "test/test_r7.h", "test/test_epub.h", "test/test_press.c", "test/test_font.h", "examples/print-css-rings.png",
          "test/pdf_seam_test.c", "test/embed_test.c", "test/pdf_audit.py", "test/epub_audit.py", "test/audit.py", "deps.lock", "build.sh", "CHANGELOG.md",
          "docs/ARCHITECTURE.md", "README.md", "README_CN.md", "AGENTS.md", "skills/acuens-press/SKILL.md", ".github/workflows/ci.yml",
          ".github/workflows/release.yml", "LICENSE", ".gitignore", ".gitattributes"]
# the PDF boundary: these build and link alone; they may use apress_core.h and apress_pdf.h only
BOUNDARY = ["src/apress_pdf.c", "src/apress_ttf_subset.c", "src/apress_deflate.c"]
# the engine's own names: none of them may appear in the boundary
ENGINE_NAMES = re.compile(r"\b(?:apress_doc|apress_options|apress_sink|apress_(?:parse|layout|math|chart|svg|text|measure|font_for|"
                          r"iv_\w+|pb_\w+|os_\w+|alloc|warn|theme_get|label|image_load|block|inline|box|frame|page|item)\b|aui_\w+|"
                          r"acuens_press\.h|apress_internal\.h|acuens_ui\.h)")
LOCK_KEYS = ("repo", "version", "tag", "commit", "url", "tarball_sha256")
UI_FILES = ["LICENSE", "include/acuens_ui.h", "src/aui_cmd.c", "src/aui_cursor.c", "src/aui_internal.h", "src/aui_plat_mac.m",
            "src/aui_plat_win.c", "src/aui_plat_x11.c", "src/aui_rast.c", "src/aui_svg.c", "src/aui_ttf.c", "src/aui_ui.c"]
FOREIGN = re.compile(r"#\s*(?:include|import)\s*[<\"](?:zlib|png|jpeglib|ft2build|freetype|hb[.-]|harfbuzz|cairo|mupdf|fitz|qpdf|"
                     r"poppler|podofo|hpdf|libharu|stb_|iostream|vector|string>|cmath|cstdio|algorithm)", re.I)
GNU = re.compile(r"#\s*define\s+_GNU_SOURCE|-D\s*_GNU_SOURCE")
LIBM = re.compile(r"(?<![\w.>])(?:sqrt|sqrtf|sin|sinf|cos|cosf|tan|tanf|atan|atan2|atan2f|asin|acos|exp|expf|exp2|log|logf|log2|log10|"
                  r"log10f|pow|powf|fmod|fmodf|floor|floorf|ceil|ceilf|round|roundf|lround|fabs|fabsf|hypot|cbrt|tanh)\s*\(")
STD = {"stddef.h", "stdint.h", "stdlib.h", "string.h", "stdio.h", "stdarg.h"}
ALLOWED = {
    "src/apress_pdf.c": {"windows.h", "time.h"},
    "src/apress_epub.c": {"time.h"},
    "src/apress_os.c": {"windows.h", "psapi.h", "dirent.h", "fcntl.h", "sys/mman.h", "sys/resource.h", "sys/stat.h", "time.h",
                        "unistd.h"},
    "src/apress_cli.c": {"windows.h"},
}


def tracked(root):
    out = subprocess.run(["git", "-C", root, "ls-files", "-z", "--cached", "--others", "--exclude-standard"], capture_output=True).stdout
    return sorted(set(p for p in out.decode().split("\0") if p and os.path.isfile(os.path.join(root, p))))


def parse_lock(text):
    keys, files = {}, {}
    for n, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        t = line.split()
        if t[0] == "file":
            check(len(t) == 3 and re.fullmatch(r"[0-9a-f]{64}", t[1]) is not None and t[2] not in files,
                  f"deps.lock line {n}: file <sha256> <path>, once per path: {line!r}")
            files[t[2]] = t[1]
        else:
            check(len(t) == 2 and t[0] in LOCK_KEYS and t[0] not in keys, f"deps.lock line {n}: <key> <value>, a known key once: {line!r}")
            keys[t[0]] = t[1]
    return keys, files


def audit_deps(root, deps_dir):
    """no copy of another acuens repository; the pin; the tree in use, file for file"""
    check(not os.path.exists(os.path.join(root, "third_party")), "no third_party/: dependencies come through deps.lock")
    for f in tracked(root):
        check(not f.startswith(("third_party/", "build/")), f"{f}: tracked under third_party/ or build/")
    check(re.search(r"^/?build/?$", read(root, ".gitignore"), re.M) is not None, ".gitignore ignores build/ (build/_deps never committed)")
    keys, files = parse_lock(read(root, "deps.lock"))
    for k in LOCK_KEYS:
        check(k in keys, f"deps.lock: {k}")
    check(keys["repo"] == "acuens/ui", f"deps.lock: repo acuens/ui ({keys['repo']})")
    check(keys["version"] == "1.0.0" and keys["tag"] == "v1.0.0", "deps.lock: acuens/ui v1.0.0")
    check(keys["commit"] == "a1ba271fe00fe889698898ac60cf2901be433197", f"deps.lock: commit {keys['commit']}")
    check(keys["url"] == "https://github.com/%s/archive/%s.tar.gz" % (keys["repo"], keys["commit"]),
          f"deps.lock: url {keys['url']}: must be the archive of the pinned commit")
    check(re.search(r"(?i)/(?:main|master|latest|head|heads)\b|refs/", keys["url"]) is None, "deps.lock: url follows no branch")
    check(re.fullmatch(r"[0-9a-f]{64}", keys["tarball_sha256"]) is not None, "deps.lock: tarball_sha256: 64 hex digits")
    check(sorted(files) == sorted(UI_FILES), f"deps.lock: the files {sorted(files)}")
    if deps_dir:
        for f, digest in sorted(files.items()):
            path = os.path.join(deps_dir, f)
            check(os.path.isfile(path), f"{deps_dir}: {f} is missing")
            got = hashlib.sha256(open(path, "rb").read()).hexdigest()
            check(got == digest, f"{deps_dir}/{f}: sha256 {got}, deps.lock says {digest}")
    return keys, files


def includes(text):
    return re.findall(r"#\s*(?:include|import)\s*[<\"]([^>\"]+)[>\"]", text)


def audit_source(root, deps_dir=None):
    for p in LAYOUT:
        check(os.path.isfile(os.path.join(root, p)), f"layout: {p}")
    for h in ("include/apress_pdf.h", "include/acuens_press.h", "src/apress_core.h"):
        t = read(root, h)
        check(includes(t) == ["stddef.h", "stdint.h"], f"{h} includes only stddef.h and stdint.h: {includes(t)}")
        check(re.search(r"windows\.h|HWND|pthread|X11|Cocoa|aui_", t) is None, f"{h}: no platform or UI type")
    check('#define APRESS_VERSION "1.1.0"' in read(root, "include/acuens_press.h"), "APRESS_VERSION 1.1.0")
    check('#define APRESS_PDF_CREATOR "acuens-press 1.0.0"' in read(root, "src/apress_internal.h"), "the PDF's /Creator: the layout's 1.0.0")
    check('#define APRESS_PDF_VERSION "1.0.0"' in read(root, "include/apress_pdf.h"), "APRESS_PDF_VERSION 1.0.0")
    # the boundary
    for p in BOUNDARY:
        t = read(root, p)
        inc = includes(t)
        check(set(inc) <= STD | {"apress_pdf.h", "apress_core.h", "windows.h", "time.h"}, f"{p}: includes {inc}")
        m = ENGINE_NAMES.search(code_only(t))
        check(m is None, f"{p}: the PDF boundary names the engine ({m.group(0) if m else ''})")
    seam = read(root, "test/pdf_seam_test.c")
    check([i for i in includes(seam) if i not in STD] == ["apress_pdf.h", "test_font.h"], "pdf_seam_test.c includes apress_pdf.h alone")
    build = read(root, "build.sh")
    check("PDFKIT=(src/apress_pdf.c src/apress_ttf_subset.c src/apress_deflate.c)" in build, "build.sh: the boundary's three sources")
    check(re.search(r'test/pdf_seam_test\.c "\$\{PDFKIT\[@\]\}"', build) is not None, "build.sh: the seam test links the boundary only")
    embed = read(root, "test/embed_test.c")
    check([i for i in includes(embed) if i not in STD] == ["acuens_press.h"], "embed_test.c includes acuens_press.h alone")
    # every C source
    sources = []
    for d in ("src", "test", "include"):
        for f in sorted(os.listdir(os.path.join(root, d))):
            if f.endswith((".c", ".h", ".m")):
                sources.append(f"{d}/{f}")
    for f in tracked(root):
        check(not f.endswith((".cpp", ".cc", ".cxx", ".hpp", ".hh")), f"{f}: no C++")
    for p in sources:
        t = read(root, p)
        check(FOREIGN.search(t) is None, f"{p}: a third-party header")
        check(GNU.search(t) is None, f"{p}: _GNU_SOURCE")
        check("math.h" not in includes(t), f"{p}: <math.h>")
        m = LIBM.search(code_only(t))
        check(m is None, f"{p}: a libm call ({m.group(0) if m else ''}): use apress_sqrtf and its siblings")
        if p.startswith("src/") and p != "src/apress_studio.c":
            allowed = STD | ALLOWED.get(p, set())
            for inc in re.findall(r"#\s*(?:include|import)\s*<([^>]+)>", t):
                check(inc in allowed, f"{p}: <{inc}> is not on its allow-list")
    st = read(root, "src/apress_studio.c")
    check(set(i for i in includes(st) if i not in STD) == {"acuens_ui.h", "aui_internal.h", "apress_internal.h"}, "the studio's includes")
    keys, files = audit_deps(root, deps_dir)
    for name in ("build.sh", ".github/workflows/ci.yml", ".github/workflows/release.yml"):
        t = read(root, name)
        check(re.search(r"-mavx2|-march=|-mavx\b|-mfma|-ffast-math|-Ofast|(?<![\w-])-Os\b|-Oz\b", t) is None, f"{name}: no -Os, AVX, -march or fast-math")
        check(GNU.search(t) is None, f"{name}: _GNU_SOURCE")
        check(re.search(r"(?<![\w-])-lm\b", t) is None, f"{name}: no -lm")
    check("WARN=(-std=c99 -O2 -Wall -Wextra -Wpedantic -Werror" in build, "build.sh: -std=c99 -O2 -Wall -Wextra -Wpedantic -Werror")
    for gate in ("CLI_MAX=415000", "CLI_MAX_CLANG=435000", "STUDIO_MAX=535000", "STUDIO_MAX_CLANG=565000", "GLIBC_MAX=2.34", "MACOS_MIN=12.0",
                 "BENCH_MS=70", "BENCH_MIB=16", "BENCH_EPUB_MS=25"):
        check(gate in build, f"build.sh: {gate}")
    check("float-cast-overflow" in build and "-fsanitize=address,undefined" in build, "build.sh: ASan + UBSan with float-cast-overflow")
    check(re.search(r'"\$ar"\s+\w*D', build) is None, "build.sh: ar without the D modifier (the BSD ar of macOS refuses it)")
    check(build.startswith("#!/usr/bin/env bash\n"), "build.sh: bash shebang")
    for pat, what in ((r"declare\s+-A|local\s+-A", "associative arrays"), (r"\bmapfile\b|\breadarray\b", "mapfile"),
                      (r"\$\{\w+(,,|\^\^)", "case conversion"), (r"\|&", "|&"), (r"&>>", "&>>"), (r"\bcoproc\b", "coproc"),
                      (r"\$\{\w+\[-\d+\]\}", "negative array index")):
        check(re.search(pat, build) is None, f"build.sh: {what} (Bash 4+)")
    empty = set(re.findall(r"\b(\w+)=\(\)", build))
    for name in sorted(empty):
        for m in re.finditer(r'"\$\{' + name + r'\[@\]\}"', build):
            before = build[max(0, m.start() - len(name) - 8):m.start()]
            check(before.endswith("${" + name + "[@]+"), f"build.sh: {name} can be empty: expand as ${{{name}[@]+\"${{{name}[@]}}\"}}")
    for f in tracked(root):
        if f.endswith((".png", ".pdf", ".ttf")):
            continue
        with open(os.path.join(root, f), "rb") as fh:
            check(b"\r" not in fh.read(), f"{f}: LF line endings")
    print(f"audit source: layout; public headers (stddef.h, stdint.h); the PDF boundary ({', '.join(BOUNDARY)}) includes and names "
          f"nothing of the engine, the seam test includes apress_pdf.h alone; {len(sources)} C sources: no third-party or C++ header, "
          f"no <math.h>, no libm call, no _GNU_SOURCE, platform headers only in the platform files; no third_party: deps.lock pins "
          f"{keys['repo']} {keys['tag']} at {keys['commit'][:12]} ({len(files)} files"
          f"{', the tree in use matches it file for file' if deps_dir else ''}); -std=c99 -O2 -Wall -Wextra -Wpedantic -Werror, no -Os / -march / "
          f"-ffast-math / -lm, the size, glibc, macOS and bench gates; Bash 3.2-safe build.sh; LF ({checks} checks)")


# ---------------------------------------------------------------- workflows

PINS = {
    "actions/checkout": "3d3c42e5aac5ba805825da76410c181273ba90b1",
    "actions/upload-artifact": "cf430e030ddbb5b0abf93d22962f4752f3646cd9",
    "actions/download-artifact": "9000827ccba6bdab643e8b6fd33ac0654aef8333",
    "actions/attest-build-provenance": "4d101475d8b20a2381f78447822ac1eab6504dd8",
}
YAML_KEY = re.compile(r":(?=[ \t]|$)")
YAML_COMMENT = re.compile(r"[ \t]#")
YAML_BLOCK = re.compile(r"[|>](?:[1-9][+-]?|[+-][1-9]?)?(?:[ \t]+#.*)?")
YAML_SAMPLES = [
    ("- name: Benchmark (shared runners, informative)\n  run: a\n", []),
    ("- name: Benchmark (shared runners: informative)\n", [1]),
    ("name: ends with a colon:\n", [1]),
    ("a: 'b: c'\nd: \"e: f\" # g: h\ni: j # k: l\nm: c:d\n", []),
    ("run: |\n  echo a: b\n\n  - x: y: z\nnext: a: b\n", [5]),
    ("- |\n  a: b\n- >-\n  c: d\n", []),
    ("if: !cancelled()\nx: *alias\ny: @z\n", [1, 2, 3]),
    ("a: 'b\nc: [d, e\nf: |x\n", [1, 2, 3]),
    ("needs: [tag, build]\npermissions: {}\next: ''\n", []),
    ("\tname: a\nb: c\t# d\ne: f # g\th\n# i\tj\n", [1, 2]),
    ("on: x\n  workflow_dispatch:\n", [2]),
    ("a: 'b'\n  c: d\ne: [f]\n  g\n", [2, 4]),
    ("a: b\n  c d\n  - e [f] !g\n", []),
    ("a: b\n  c: d\n", [2]),
    ("- e\n  f\n- g\n", []),
]


def yaml_quoted_end(s):
    q, i = s[0], 1
    while i < len(s):
        if q == '"' and s[i] == "\\":
            i += 2
        elif s[i] == q and q == "'" and s[i + 1:i + 2] == "'":
            i += 2
        elif s[i] == q:
            return i + 1
        else:
            i += 1
    return -1


def yaml_plain_error(text):
    if YAML_KEY.search(text):
        return f"': ' or a final ':' inside the unquoted value {text!r}: mapping values are not allowed in this context"
    return None


def yaml_value_error(v):
    v = v.strip(" \t")
    if not v or v[0] == "#":
        return None
    if v[0] in "\"'":
        end = yaml_quoted_end(v)
        if end < 0:
            return "a quoted value that does not close on its line"
        rest = v[end:]
        if rest.strip(" \t") and not re.match(r"[ \t]+#", rest):
            return f"text after the quoted value: {rest.strip()!r}"
        return None
    if v[0] in "|>":
        return None if YAML_BLOCK.fullmatch(v) else f"a bad block scalar header {v!r}"
    text = YAML_COMMENT.split(v, 1)[0].rstrip(" \t")
    if v[0] in "[{":
        close = "]" if v[0] == "[" else "}"
        if not text.endswith(close) or text.count(v[0]) != text.count(close):
            return "a flow collection that does not close on its line"
        return None
    if v[0] in ",]}&*!%@`" or re.match(r"[-?:](?:[ \t]|$)", v):
        return f"the unquoted value {text!r} starts with the indicator {v[0]!r} (quote it)"
    return yaml_plain_error(text)


def yaml_errors(text):
    """the syntax errors a single line can hold, for the YAML the workflows use"""
    errors, block, under = [], None, None
    for n, line in enumerate(text.split("\n"), 1):
        body = line.lstrip(" ")
        col = len(line) - len(body)
        if block is not None:
            if not body.strip(" \t") or col > block:
                continue
            block = None
        m = re.search(r"(?:^|[ \t])#", body)
        if "\t" in body[:m.end() - 1 if m else len(body)]:
            errors.append((n, "a tab outside a comment or block scalar"))
            continue
        if not body or body[0] == "#":
            continue
        if under is not None and col > under[0]:
            err = ("a line indented under a quoted value or flow collection" if under[1] else
                   yaml_plain_error(YAML_COMMENT.split(body, 1)[0].rstrip(" \t")))
            if err:
                errors.append((n, f"{err} (the line goes on with the value above)"))
            continue
        under = None
        dash = -1
        while body == "-" or body.startswith(("- ", "-\t")):
            rest = body[1:].lstrip(" \t")
            dash, col, body = col, col + len(body) - len(rest), rest
        if not body or body[0] == "#":
            continue
        value, owner = body, dash
        if body[0] in "\"'":
            end = yaml_quoted_end(body)
            after = body[end:].lstrip(" \t") if end > 0 else ""
            if YAML_KEY.match(after):
                value, owner = after[1:], col
        elif body[0] not in "[{":
            m = YAML_KEY.search(YAML_COMMENT.split(body, 1)[0])
            if m:
                value, owner = body[m.end():], col
        v = value.strip(" \t")
        err = yaml_value_error(v)
        if err:
            errors.append((n, err))
        elif v[:1] in ("|", ">"):
            block = owner
        elif v and v[0] != "#":
            under = (owner, v[0] in "\"'[{")
    return errors


def audit_workflows(d):
    ci = open(os.path.join(d, "ci.yml"), encoding="utf-8").read()
    rel = open(os.path.join(d, "release.yml"), encoding="utf-8").read()
    try:
        import yaml
    except ImportError:
        yaml = None
    for text, lines in YAML_SAMPLES:
        got = [n for n, _ in yaml_errors(text)]
        check(got == lines, f"the YAML check on {text!r} reports lines {got}, not {lines}")
        if yaml is not None:
            try:
                yaml.safe_load(text)
                rejected = False
            except yaml.YAMLError:
                rejected = True
            check(rejected == bool(lines), f"PyYAML {'rejects' if rejected else 'accepts'} {text!r}")
    for name, y in (("ci.yml", ci), ("release.yml", rel)):
        check("./build.sh deps" in y, f"{name}: a step fetches and checks deps.lock's acuens/ui")
        check("ACUENS_UI_DIR" not in y and "third_party" not in y, f"{name}: no ACUENS_UI_DIR, no third_party")
        errs = yaml_errors(y)
        check(not errs, f"{name}: YAML syntax: " + "; ".join(f"line {n}: {e}" for n, e in errs))
        check("\r" not in y and "\t" not in y, f"{name}: LF, no tabs")
        if yaml is not None:
            try:
                doc = yaml.safe_load(y)
            except yaml.YAMLError as e:
                check(False, f"{name}: PyYAML: {e}")
            check(isinstance(doc, dict) and isinstance(doc.get("jobs"), dict), f"{name}: PyYAML reads a mapping with jobs")
        on = re.search(r"^on:\n((?:[ \t].*\n|\n)*?)^\S", y, re.M)
        check(on is not None, f"{name}: an on: block")
        triggers = re.findall(r"^  (\w[\w-]*):", on.group(1), re.M)
        check(triggers == ["workflow_dispatch"], f"{name}: started only by hand, triggers {triggers}")
        for bad in ("push:", "pull_request", "pull_request_target", "schedule:", "workflow_run", "release:"):
            check(re.search(r"^\s*" + re.escape(bad), y, re.M) is None, f"{name}: {bad}")
        uses = re.findall(r"uses:\s*(\S+)", y)
        check(uses, f"{name}: uses actions")
        for u in uses:
            m = re.fullmatch(r"([\w.-]+/[\w.-]+)@([0-9a-f]{40})", u)
            check(m is not None, f"{name}: {u} not pinned to a commit")
            check(PINS.get(m.group(1)) == m.group(2), f"{name}: {u} is not the agreed commit")
        for m in re.finditer(r"retention-days:\s*(\d+)", y):
            check(m.group(1) == "1", f"{name}: retention-days {m.group(1)}")
        check("persist-credentials: false" in y, f"{name}: checkout without persisted credentials")
        for os_ in ("ubuntu-24.04", "macos-26", "windows-latest"):
            check(os_ in y, f"{name}: runner {os_}")
    check(re.search(r"^permissions:\n  contents: read", ci, re.M) is not None, "ci.yml: contents: read")
    check(re.search(r"all_platforms:\n(?:.*\n)*?\s+default: false", ci) is not None, "ci.yml: all_platforms defaults to false")
    for step in ("./build.sh build", "./build.sh test", "./build.sh bench", "./build.sh audit"):
        check(step in ci, f"ci.yml: {step}")
    check(re.search(r"^permissions: \{\}", rel, re.M) is not None, "release.yml: no default permissions")
    check(re.search(r"dry_run:\n(?:.*\n)*?\s+default: true", rel) is not None, "release.yml: dry_run defaults to true")
    check(re.search(r"tag:\n(?:.*\n)*?\s+required: true", rel) is not None, "release.yml: tag required")
    check(r"^v[0-9]+\.[0-9]+\.[0-9]+$" in rel, "release.yml: the tag is checked")
    check("publish:" in rel and "contents: write" in rel.split("publish:")[1], "a separate publish job")
    check(rel.count("contents: write") == 1, "only publish may write")
    check(f"actions/attest-build-provenance@{PINS['actions/attest-build-provenance']} # v4.2.2" in rel, "SLSA attestation v4.2.2")
    for s in ("Extract release highlights", "CHANGELOG.md", "fetch-depth: 0", "release-changelog", "path: notes",
              "### What's changed", "### Highlights", "**Full Changelog**", "--sort=-v:refname", "changelog-snippet.md"):
        check(s in rel, f"release.yml: release notes standard ({s})")
    for f in ("acuens-press-$TAG-linux-x86_64", "acuens-press-$TAG-macos-arm64", "acuens-press-$TAG-windows-x86_64.exe",
              "acuens-press-studio-$TAG-linux-x86_64", "acuens-press-studio-$TAG-macos-arm64", "acuens-press-studio-$TAG-windows-x86_64.exe",
              "acuens-press-$TAG-source.tar.gz", "SHA256SUMS.txt", "acuens-release.json"):
        check(f in rel, f"release asset {f}")
    for k in ('"name"', '"version"', '"tag"', '"commit"', '"license"', '"homepage"', '"repository"', '"artifacts"'):
        check(k in rel, f"acuens-release.json field {k}")
    print(f"audit workflows: ci.yml and release.yml are valid YAML (checked line by line, the check tried on {len(YAML_SAMPLES)} "
          f"samples first; PyYAML {'parses them too' if yaml else 'is not installed, not used'}), start only by hand, actions pinned "
          "to the agreed commits, ubuntu-24.04 / macos-26 / windows-latest, artifacts kept 1 day; a dry-run release from the tag with a "
          "separate publish job, the release notes standard (CHANGELOG.md section, git log fallback, Full Changelog link), three CLIs, "
          "three studios, the source tarball, SHA256SUMS.txt, acuens-release.json and SLSA attestation v4.2.2")


# ---------------------------------------------------------------- privacy

# Generic leak patterns only: no person, account, repository or machine is named here. Each
# pattern is written so that its own source text does not match it.
LEAKS = [
    ("a Windows or MSYS user directory", re.compile(rb"\b[a-z]:[/\\]+(?:users|home)[/\\]", re.I)),
    ("an MSYS drive path to a user directory", re.compile(rb"/[a-z]/(?:users|home)/", re.I)),
    ("a Unix home directory", re.compile(rb"/(?:home|users)/[a-z0-9._-]+/", re.I)),
    ("a GitHub token", re.compile(rb"github_pat_[A-Za-z0-9_]{20,}|\bgh[pousr]_[A-Za-z0-9]{30,}")),
    ("a private key", re.compile(rb"-----BEGIN [A-Z ]*PRIVATE KEY-----")),
]
EMAIL = re.compile(rb"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}")
EMAIL_OK = re.compile(rb"[0-9]+\+[a-z0-9-]+@users\.noreply\.github\.com|noreply@github\.com")
EXECUTABLE = {"build.sh", "test/audit.py", "test/pdf_audit.py"}


def leaks(data, deny):
    found = [what for what, rx in LEAKS if rx.search(data)]
    for m in EMAIL.finditer(data):
        if not EMAIL_OK.fullmatch(m.group(0)):
            found.append("an e-mail address other than a GitHub noreply address")
            break
    if deny is not None and deny.search(data):
        found.append(f"a word of the deny list ({deny.search(data).group(0).decode(errors='replace')})")
    return found


# a remote: a network address (https, ssh, git, or user@host:path); its URL must hold no password,
# token, personal directory or word of the deny list. Samples written so that this file's own
# text matches none of the patterns.
REMOTE_OK = re.compile(r"(?:https?|ssh|git)://\S+|[\w.-]+@[\w.-]+:\S+")
REMOTE_SAMPLES = [
    ("https://github.com/acuens/press.git", False),
    ("git" "@github.com:acuens/press.git", False),
    ("ssh://git" "@github.com/acuens/press.git", False),
    ("https://x-access-token:" + "ghp_" + "a" * 36 + "@github.com/acuens/press.git", True),
    ("https://" + "ghp_" + "b" * 36 + "@github.com/acuens/press.git", True),
    ("https://someone:secret" "@example.com/press.git", True),
    ("/ho" "me/someone/press.git", True),
    ("C:" "/Use" "rs/someone/press", True),
    ("file:///srv/git/press.git", True),
    ("../press", True),
]


def remote_problems(url, deny=None):
    found = [what for what, rx in LEAKS if rx.search(url.encode())]
    if re.search(r"://[^/@\s:]*:[^/@\s]*@", url):
        found.append("a password or token in the URL")
    if not REMOTE_OK.fullmatch(url):
        found.append("a local path")
    if deny is not None and deny.search(url.encode()):
        found.append("a word of the deny list")
    return found


def audit_privacy(root, identity_required=True, deny_file=None):
    identity = "Acuens <367625276+acuens@users.noreply.github.com>"
    web_flow = "GitHub <noreply@github.com>"
    deny = None
    words = []
    if deny_file:
        words = [w.strip() for w in open(deny_file, encoding="utf-8").read().splitlines() if w.strip() and not w.startswith("#")]
        check(words, "the deny list has words")
        deny = re.compile(rb"(?i)(?<![A-Za-z0-9])(?:" + b"|".join(re.escape(w.encode()) for w in words) + rb")(?![A-Za-z0-9])")
    files = tracked(root)
    check(files, "git lists the files")
    for f in files:
        found = leaks(open(os.path.join(root, f), "rb").read(), deny) + leaks(f.encode(), deny)
        check(not found, f"{f} contains {', '.join(found)}")
    raw = subprocess.run(["git", "-C", root, "cat-file", "--batch-all-objects", "--batch"], capture_output=True).stdout
    nobj, p = 0, 0
    while p < len(raw):
        nl = raw.index(b"\n", p)
        sha, kind, size = raw[p:nl].split()
        body = raw[nl + 1:nl + 1 + int(size)]
        p = nl + 1 + int(size) + 1
        nobj += 1
        found = leaks(body, deny)
        check(not found, f"git object {sha[:12].decode()} ({kind.decode()}) contains {', '.join(found)}")
    commits = 0
    log = subprocess.run(["git", "-C", root, "log", "--all", "--format=%an <%ae>%x00%cn <%ce>%x00%B%x01"], capture_output=True, text=True,
                         encoding="utf-8")
    if log.returncode == 0:
        for entry in filter(None, (e.strip() for e in log.stdout.split("\x01"))):
            author, committer, body = entry.split("\x00", 2)
            commits += 1
            if identity_required:
                check(author == identity and committer in (identity, web_flow), f"commit identity {author} / {committer}")
            found = leaks(body.encode(), deny)
            check(not found, f"a commit message contains {', '.join(found)}")
    # remotes are allowed (actions/checkout makes origin); their URLs must be clean
    for url, bad in REMOTE_SAMPLES:
        check(bool(remote_problems(url)) == bad, f"the remote check {'refuses' if bad else 'takes'} sample {REMOTE_SAMPLES.index((url, bad))}")
    out = subprocess.run(["git", "-C", root, "remote", "-v"], capture_output=True, text=True).stdout.splitlines()
    urls = sorted(set(t[1] for t in (line.split() for line in out) if len(t) >= 2))
    for url in urls:
        found = remote_problems(url, deny)
        check(not found, f"the remote {re.sub(r'//[^/@]*@', '//***@', url)} has {', '.join(found)}")
    modes = subprocess.run(["git", "-C", root, "ls-files", "-s"], capture_output=True, text=True).stdout
    for line in modes.splitlines():
        mode, _, _, path = line.split(None, 3)
        if path in EXECUTABLE:
            check(mode == "100755", f"{path} is executable in git (mode {mode})")
        else:
            check(mode == "100644", f"{path} is not executable in git (mode {mode})")
    print(f"audit privacy: {len(files)} files, {nobj} git objects and {commits} commits: 0 personal directory paths, tokens, "
          f"private keys or non-noreply e-mail addresses" + (f"; every commit by {identity}" if commits and identity_required else "") +
          (f"; none of the {len(words)} words of the deny list" if deny is not None else "") +
          (f"; {len(urls)} remote URL(s), clean" if urls else "; no remote") +
          f" (the remote check tried on {len(REMOTE_SAMPLES)} samples first); file modes")


# ---------------------------------------------------------------- binaries

def run(*cmd):
    p = subprocess.run(list(cmd), capture_output=True, text=True)
    return p.returncode, p.stdout.replace("\r", "")


def find_tool(*names):
    import shutil
    for n in names:
        if n and shutil.which(n):
            return n
    return None


def audit_binaries(d, osname, cli_max, studio_max, glibc_max, macos_min):
    ext = ".exe" if osname == "windows" else ""
    cli, studio, lib = os.path.join(d, "acuens-press" + ext), os.path.join(d, "acuens-press-studio" + ext), os.path.join(d, "libacuens_press.a")
    report = []
    for path, limit, kind in ((cli, cli_max, "cli"), (studio, studio_max, "studio")):
        size = os.path.getsize(path)
        check(size <= limit, f"{path}: {size} bytes, limit {limit}")
        if osname == "windows":
            od = find_tool("objdump", "llvm-objdump")
            check(od, "objdump")
            _, pe = run(od, "-p", path)
            dlls = sorted(set(m.lower() for m in re.findall(r"DLL Name: (\S+)", pe)))
            allowed = {"kernel32.dll"} | ({"user32.dll", "gdi32.dll", "imm32.dll", "shell32.dll", "dwmapi.dll"} if kind == "studio" else set())
            bad = [x for x in dlls if x not in allowed and not re.fullmatch(r"api-ms-win-crt-[a-z0-9-]+\.dll|ucrtbase\.dll", x)]
            check(dlls and not bad, f"{path}: imports {bad} (allowed: {sorted(allowed)} and the UCRT)")
            check(not any(re.search(r"libgcc|libwinpthread|msvcrt\.dll|libstdc", x) for x in dlls), f"{path}: no libgcc / libwinpthread / msvcrt")
            check("HIGH_ENTROPY_VA" in pe and "DYNAMIC_BASE" in pe and "NX_COMPAT" in pe, f"{path}: ASLR and DEP")
            report.append(f"{os.path.basename(path)} {size} B, imports {' '.join(x for x in dlls if not x.startswith('api-ms'))} + UCRT")
        elif osname == "linux":
            re_ = find_tool("readelf", "llvm-readelf")
            check(re_, "readelf")
            _, hdr = run(re_, "-hW", path)
            _, dyn = run(re_, "-dW", path)
            _, seg = run(re_, "-lW", path)
            _, syms = run(re_, "--dyn-syms", "-W", path)
            libs = re.findall(r"\(NEEDED\).*\[(.*)\]", dyn)
            check(libs == ["libc.so.6"], f"{path}: links {libs} (allowed: libc.so.6 alone, no libm)")
            check("Type:" in hdr and "DYN" in hdr and re.search(r"FLAGS_1.*PIE", dyn), f"{path}: PIE")
            check("GNU_RELRO" in seg and re.search(r"BIND_NOW|FLAGS_1.*NOW", dyn), f"{path}: RELRO and BIND_NOW")
            stack = [l for l in seg.splitlines() if "GNU_STACK" in l]
            check(stack and "RWE" not in stack[0], f"{path}: a non-executable stack")
            check("__stack_chk_fail" in syms, f"{path}: stack protector")
            vers = sorted(set(re.findall(r"GLIBC_(\d+(?:\.\d+)+)", syms)), key=lambda v: tuple(int(x) for x in v.split(".")))
            newest = vers[-1] if vers else "0"
            check(tuple(int(x) for x in newest.split(".")) <= tuple(int(x) for x in glibc_max.split(".")),
                  f"{path}: needs GLIBC_{newest}, newer than GLIBC_{glibc_max}")
            check("X11" not in dyn and "libz" not in dyn, f"{path}: no libX11 or libz linked")
            report.append(f"{os.path.basename(path)} {size} B, NEEDED {' '.join(libs)}, GLIBC <= {newest}, PIE RELRO BIND_NOW NX SSP")
        else:
            _, ot = run("otool", "-L", path)
            libs = [l.split()[0] for l in ot.splitlines()[1:] if l.strip()]
            if kind == "cli":
                bad = [x for x in libs if x != "/usr/lib/libSystem.B.dylib"]
            else:
                bad = [x for x in libs if not re.fullmatch(r"/System/Library/Frameworks/\w+\.framework/Versions/[A-Z]/\w+|"
                                                          r"/usr/lib/libSystem\.B\.dylib|/usr/lib/libobjc\.A\.dylib", x)]
            check(not bad, f"{path}: links {bad}")
            _, lc = run("otool", "-l", path)
            minos = re.search(r"\bminos (\S+)", lc)
            check(minos and minos.group(1) == macos_min, f"{path}: deployment target {minos.group(1) if minos else '?'} (want {macos_min})")
            rc, _ = run("codesign", "--verify", "--strict", path)
            check(rc == 0, f"{path}: a valid ad-hoc signature")
            report.append(f"{os.path.basename(path)} {size} B, links {' '.join(os.path.basename(x) for x in libs)}, macOS {macos_min}")
    # the library: every global symbol apress_, no main
    nm = find_tool("nm", "llvm-nm")
    check(nm, "nm")
    _, out = run(nm, "-g", "--defined-only", lib)
    syms = []
    for line in out.splitlines():
        t = line.split()
        if len(t) == 3 and t[1] in "TDRBCSVW":
            syms.append(t[2].lstrip("_") if osname == "macos" else t[2])
    check(syms, f"{lib}: symbols")
    bad = [s for s in syms if not s.startswith("apress_")]
    check(not bad, f"{lib}: global symbols without the apress_ prefix: {bad[:8]}")
    check("main" not in syms and "wmain" not in syms, f"{lib}: no main")
    report.append(f"libacuens_press.a {os.path.getsize(lib)} B, {len(syms)} global symbols, all apress_, no main")
    print(f"audit binaries ({osname}): " + "; ".join(report))


# ---------------------------------------------------------------- snapshots

def png_rows(path):
    b = open(path, "rb").read()
    check(b[:8] == b"\x89PNG\r\n\x1a\n", f"{path}: PNG signature")
    p, idat, ihdr = 8, b"", None
    while p < len(b):
        n, kind = struct.unpack(">I4s", b[p:p + 8])
        data = b[p + 8:p + 8 + n]
        check(zlib.crc32(kind + data) & 0xFFFFFFFF == struct.unpack(">I", b[p + 8 + n:p + 12 + n])[0], f"{path}: CRC of {kind}")
        if kind == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", data)
        elif kind == b"IDAT":
            idat += data
        p += 12 + n
    w, h, depth, ctype = ihdr[:4]
    check(depth == 8 and ctype in (2, 6) and ihdr[6] == 0, f"{path}: 8-bit RGB(A), not interlaced")
    ch = 3 if ctype == 2 else 4
    raw, stride, rows, prev = zlib.decompress(idat), w * ch, [], bytes(w * ch)
    check(len(raw) == h * (stride + 1), f"{path}: image data size")
    for y in range(h):
        f, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        check(f <= 4, f"{path}: filter {f}")
        for i in range(stride):
            a = line[i - ch] if i >= ch else 0
            up = prev[i]
            c = prev[i - ch] if i >= ch else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + up) & 255
            elif f == 3:
                line[i] = (line[i] + ((a + up) >> 1)) & 255
            elif f == 4:
                pa, pb, pc = abs(up - c), abs(a - c), abs(a + up - 2 * c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else up if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return w, h, ch, rows


def audit_png(d):
    shots = {"studio-light.png": ((0xA8, 0x4C, 0x12), (0xFA, 0xF8, 0xF4), False), "studio-dark.png": ((0xD6, 0x8A, 0x50), (0x0F, 0x11, 0x13), True)}
    sizes, summary = set(), []
    for name, (accent, page, dark) in shots.items():
        w, h, ch, rows = png_rows(os.path.join(d, name))
        sizes.add((w, h))
        s = w / 1280.0
        check(w >= 1280 and abs(h / s - 800) < 1, f"{name}: {w} x {h} is 1280 x 800 at a scale")

        def count(x0, y0, x1, y1, pred, step=2):
            n = 0
            for y in range(int(y0 * s), int(y1 * s), step):
                r = rows[y]
                for x in range(int(x0 * s), int(x1 * s), step):
                    n += pred(r[x * ch:x * ch + 3])
            return n

        def near(c, want, tol):
            return all(abs(c[k] - want[k]) <= tol for k in range(3))

        lum = sum(sum(rows[y][x * ch:x * ch + 3]) for y in range(0, h, 7) for x in range(0, w, 7)) / (3 * ((h + 6) // 7) * ((w + 6) // 7))
        check(lum < 90 if dark else lum > 170, f"{name}: mean luminance {lum:.0f}")
        brand = count(10, 5, 220, 45, lambda c: near(c, accent, 40), 1)
        check(brand >= 30, f"{name}: the accent '/ press' of the brand ({brand} pixels)")
        pages = count(260, 60, 1270, 770, lambda c: near(c, page, 2), 3)
        check(pages > 20000, f"{name}: the book's pages in their theme's colour ({pages} samples)")
        ink = count(260, 60, 1270, 770, lambda c: (sum(c) > 500) if dark else (sum(c) < 250), 2)
        check(ink > 3000, f"{name}: text and figures on the pages ({ink} samples)")
        toc = count(8, 90, 240, 400, lambda c: (sum(c) > 450) if dark else (sum(c) < 300), 1)
        check(toc > 200, f"{name}: the contents on the left ({toc} pixels)")
        summary.append(f"{name} {w}x{h} luminance {lum:.0f}")
    check(len(sizes) == 1, f"one size for both snapshots: {sizes}")
    print(f"audit png: {', '.join(summary)}; valid PNG (CRC, zlib, filters decoded here), the brand, the contents, the pages in "
          f"their theme's colours with text on them")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source")
    ap.add_argument("--deps")
    ap.add_argument("--workflows")
    ap.add_argument("--privacy")
    ap.add_argument("--deny-list")
    ap.add_argument("--any-author", action="store_true")
    ap.add_argument("--png")
    ap.add_argument("--binaries")
    ap.add_argument("--os")
    ap.add_argument("--cli-max", type=int, default=415000)
    ap.add_argument("--studio-max", type=int, default=535000)
    ap.add_argument("--glibc-max", default="2.34")
    ap.add_argument("--macos-min", default="12.0")
    a = ap.parse_args()
    if a.source:
        audit_source(a.source, a.deps)
    if a.workflows:
        audit_workflows(a.workflows)
    if a.privacy:
        audit_privacy(a.privacy, not a.any_author, a.deny_list or os.environ.get("ACUENS_DENY_LIST"))
    if a.binaries:
        audit_binaries(a.binaries, a.os, a.cli_max, a.studio_max, a.glibc_max, a.macos_min)
    if a.png:
        audit_png(a.png)


if __name__ == "__main__":
    main()
