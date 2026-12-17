#!/usr/bin/env python3
"""The independent EPUB 3.3 checker of acuens/press (1.1): standard library only (zipfile, xml.etree), no code shared with
the C side. It reads an EPUB whole and checks:

  the OCF container: the mimetype the first entry, stored, uncompressed, no extra field, its text at offset 38; every entry's
  CRC-32 (zipfile reads them all); names relative and clean, none twice; META-INF/container.xml and its rootfile;
  every .xml .opf .ncx .xhtml parsed by xml.etree.ElementTree.fromstring;
  the package: version 3.0, the unique identifier's dc:identifier, dc:title, a BCP 47 dc:language, one dcterms:modified
  (CCYY-MM-DDThh:mm:ssZ); the manifest: ids once, every item a file, every file (but the mimetype, the container and the
  package) an item, media types by extension, one properties="nav", properties="svg" exactly where an svg element is,
  one cover-image and the EPUB 2 meta name="cover" to it; the spine: toc="ncx", every itemref an XHTML item, once;
  every XHTML document: html, head, title, body, xml:lang; no id twice, none with CJK or fullwidth punctuation (U+3000 -
  U+303F, U+FF00 - U+FFEF) or a '-' at its end; the cover's document with no sheet of the book (author.css, fonts.css);
  no a inside an a; no block element inside a p;
  img with alt; every href and src (a, img, link, svg references, nav, toc.ncx, CSS url()) a file of the container and every
  #fragment an id of that file; nav.xhtml: nav epub:type="toc" with a list, no empty list; toc.ncx: dtb:uid the identifier,
  playOrder 1, 2 ...; the sheets: no @page, @font-face only in fonts.css; fonts: TrueType tables, their checksums, a cmap;
  pictures: PNG or JPEG as named; no host path, file:/// or user name in any inflated entry.

    epub_audit.py --epub FILE                             audit one EPUB
    epub_audit.py --cli BIN --showcase MD --design MD --editorial MD --stylesheet MD --work DIR
                                                          the four samples as EPUB through the CLI (--json, determinism,
                                                          --embed-fonts, --no-cover, --format, --identifier, --publisher,
                                                          exit codes) and print-css with every class renamed
"""
import argparse
import hashlib
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile

checks = 0


def check(cond, msg):
    global checks
    checks += 1
    if not cond:
        print(f"epub_audit: FAIL: {msg}", file=sys.stderr)
        sys.exit(1)


XH = "{http://www.w3.org/1999/xhtml}"
SVG = "{http://www.w3.org/2000/svg}"
OPF = "{http://www.idpf.org/2007/opf}"
DC = "{http://purl.org/dc/elements/1.1/}"
NCX = "{http://www.daisy.org/z3986/2005/ncx/}"
EPUBT = "{http://www.idpf.org/2007/ops}type"
XLINK = "{http://www.w3.org/1999/xlink}href"
XMLLANG = "{http://www.w3.org/XML/1998/namespace}lang"
BLOCK = {XH + t for t in ("p", "div", "ul", "ol", "li", "table", "section", "aside", "figure", "pre", "blockquote", "h1", "h2", "h3", "h4", "h5", "h6",
                          "nav", "header", "footer", "hr", "dl", "form", "main", "article", "figcaption")}
MEDIA = {".xhtml": "application/xhtml+xml", ".ncx": "application/x-dtbncx+xml", ".css": "text/css", ".png": "image/png", ".jpg": "image/jpeg",
         ".jpeg": "image/jpeg", ".ttf": "font/ttf", ".svg": "image/svg+xml"}


def deny_list(extra=()):
    """what no file may hold: a host path, file:///, the user's name and home (the build's own paths)"""
    pats = [re.compile(rb"file:/{2,3}", re.I), re.compile(rb"(?<![A-Za-z0-9])[A-Za-z]:[\\/](?![\\/])"), re.compile(rb"/home/[A-Za-z]"),
            re.compile(rb"/Users/[A-Za-z]"), re.compile(rb"\\Users\\")]
    words = set()
    for k in ("USERNAME", "USER", "LOGNAME"):
        v = os.environ.get(k, "")
        if len(v) >= 3:
            words.add(v)
    home = os.path.expanduser("~")
    if len(home) > 3:
        words.update({home, home.replace("\\", "/")})
    words.update(e for e in extra if e and len(e) > 3)
    return pats, sorted(words)


def ttf_ok(b, label):
    check(len(b) > 12 and b[:4] in (b"\x00\x01\x00\x00", b"true"), f"{label}: a TrueType font")
    n = struct.unpack(">H", b[4:6])[0]
    tabs = {}
    for i in range(n):
        tag, csum, off, ln = struct.unpack(">4sIII", b[12 + 16 * i:28 + 16 * i])
        check(off + ln <= len(b), f"{label}: table {tag} inside the file")
        tabs[tag] = (csum, off, ln)
        blob = b[off:off + ln] + b"\0" * (-ln % 4)
        if tag == b"head":
            blob = blob[:8] + b"\0\0\0\0" + blob[12:]
        check(sum(struct.unpack(f">{len(blob) // 4}I", blob)) & 0xFFFFFFFF == csum, f"{label}: table {tag} checksum")
    for t in (b"cmap", b"glyf", b"loca", b"head", b"hhea", b"hmtx", b"maxp"):
        check(t in tabs, f"{label}: a {t.decode()} table")
    whole = b + b"\0" * (-len(b) % 4)
    check(sum(struct.unpack(f">{len(whole) // 4}I", whole)) & 0xFFFFFFFF == 0xB1B0AFBA, f"{label}: checkSumAdjustment")
    return struct.unpack(">H", b[tabs[b"maxp"][1] + 4:tabs[b"maxp"][1] + 6])[0]


def resolve(base, href):
    """a relative reference from the entry base: (entry, fragment); None for an address outside"""
    if re.match(r"^[a-z][a-z0-9+.-]*:", href, re.I):
        return None
    path, _, frag = href.partition("#")
    if not path:
        return base, frag
    parts = os.path.dirname(base).split("/") if "/" in base else []
    for p in path.split("/"):
        if p == "..":
            check(parts, f"{base}: {href} climbs out of the container")
            parts.pop()
        elif p not in ("", "."):
            parts.append(p)
    return "/".join(parts), frag


def audit_epub(path, extra_deny=(), quiet=False):
    data = open(path, "rb").read()
    label = os.path.basename(path)
    # the OCF container
    check(data[:4] == b"PK\x03\x04", f"{label}: a ZIP")
    flags, method = struct.unpack("<HH", data[6:10])
    nlen, xlen = struct.unpack("<HH", data[26:30])
    check(data[30:38] == b"mimetype" and nlen == 8 and xlen == 0 and method == 0 and not flags & 8, f"{label}: the mimetype first, stored, no extra field")
    check(data[38:58] == b"application/epub+zip" and struct.unpack("<II", data[18:26]) == (20, 20), f"{label}: application/epub+zip at offset 38")
    z = zipfile.ZipFile(io.BytesIO(data))
    names = z.namelist()
    check(names[0] == "mimetype" and len(set(names)) == len(names), f"{label}: the mimetype first, no name twice")
    files = {}
    for n in names:
        check(not n.startswith("/") and ".." not in n.split("/") and "\\" not in n and ":" not in n and not n.endswith("/"), f"{label}: {n}: a clean name")
        files[n] = z.read(n)  # its CRC-32 checked
    pats, words = deny_list(extra_deny)
    for n, b in files.items():
        for p in pats if n.endswith((".xhtml", ".xml", ".opf", ".ncx", ".css")) else pats[:1]:  # binary entries: file:/// and the words
            m = p.search(b)
            check(m is None, f"{label}: {n}: a host path ({m.group(0)[:40] if m else ''})")
        for w in words:
            check(w.encode("utf-8") not in b and w.lower().encode("utf-8") not in b.lower(), f"{label}: {n}: the user's name or home")
    docs = {}
    for n in names:
        if n.endswith((".xml", ".opf", ".ncx", ".xhtml")):
            try:
                docs[n] = ET.fromstring(files[n])
            except ET.ParseError as e:
                check(False, f"{label}: {n}: not well-formed XML: {e}")
    rf = docs["META-INF/container.xml"].find(".//{urn:oasis:names:tc:opendocument:xmlns:container}rootfile")
    check(rf is not None and rf.get("media-type") == "application/oebps-package+xml", f"{label}: container.xml's rootfile")
    opf_path = rf.get("full-path")
    check(opf_path in docs, f"{label}: the package {opf_path}")
    pkg = docs[opf_path]
    check(pkg.tag == OPF + "package" and pkg.get("version") == "3.0", f"{label}: package version 3.0")
    md = pkg.find(OPF + "metadata")
    uid = [e for e in md.findall(DC + "identifier") if e.get("id") == pkg.get("unique-identifier")]
    check(len(uid) == 1 and (uid[0].text or "").strip(), f"{label}: dc:identifier of the unique-identifier")
    ident = uid[0].text.strip()
    title = md.find(DC + "title")
    check(title is not None and (title.text or "").strip(), f"{label}: dc:title")
    lang = md.find(DC + "language")
    check(lang is not None and re.fullmatch(r"[A-Za-z]{2,3}(-[A-Za-z0-9]{1,8})*", lang.text or ""), f"{label}: dc:language BCP 47 ({lang.text if lang is not None else None})")
    mods = [m for m in md.findall(OPF + "meta") if m.get("property") == "dcterms:modified"]
    check(len(mods) == 1 and re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", mods[0].text or ""), f"{label}: one dcterms:modified")
    for e in md.findall(DC + "date"):
        check(re.fullmatch(r"\d{4}(-\d\d(-\d\d)?)?", e.text or ""), f"{label}: dc:date {e.text}")
    # the manifest
    items, byhref = {}, {}
    for it in pkg.find(OPF + "manifest"):
        i, h, mt = it.get("id"), it.get("href"), it.get("media-type")
        check(i and i not in items and re.fullmatch(r"[A-Za-z_][\w.-]*", i), f"{label}: manifest id {i}: once, an NCName")
        f = resolve(opf_path, h)[0]
        check(f in files, f"{label}: manifest {h}: a file of the container")
        check(MEDIA.get(os.path.splitext(f)[1].lower()) == mt, f"{label}: manifest {h}: media type {mt}")
        items[i] = (f, mt, (it.get("properties") or "").split())
        byhref[f] = i
    listed = set(byhref) | {"mimetype", "META-INF/container.xml", opf_path}
    check(set(files) == listed, f"{label}: every file in the manifest, nothing more ({sorted(set(files) ^ listed)})")
    navs = [i for i, v in items.items() if "nav" in v[2]]
    check(len(navs) == 1 and items[navs[0]][1] == "application/xhtml+xml", f"{label}: one properties=\"nav\"")
    covers = [i for i, v in items.items() if "cover-image" in v[2]]
    check(len(covers) <= 1 and all(items[c][1].startswith("image/") for c in covers), f"{label}: at most one cover-image")
    mc = [m.get("content") for m in md.findall(OPF + "meta") if m.get("name") == "cover"]
    check(mc == covers, f"{label}: meta name=cover names the cover image ({mc}, {covers})")
    # the spine
    spine = pkg.find(OPF + "spine")
    check(items.get(spine.get("toc"), ("", ""))[1] == "application/x-dtbncx+xml", f"{label}: spine toc= the NCX")
    refs = [r.get("idref") for r in spine]
    check(refs and len(set(refs)) == len(refs) and all(items.get(r, ("", ""))[1] == "application/xhtml+xml" for r in refs), f"{label}: the spine's itemrefs")
    chapters = [r for r in refs if os.path.basename(items[r][0]).startswith("ch")]
    check(chapters and all(r in refs for r, v in items.items() if os.path.basename(v[0]).startswith("ch")), f"{label}: every chapter in the spine")
    # the documents
    ids, links, svgs, nlinks = {}, [], 0, 0
    for f, root in docs.items():
        if not f.endswith(".xhtml"):
            continue
        check(root.tag == XH + "html" and root.get(XMLLANG), f"{label}: {f}: html with xml:lang")
        head, body = root.find(XH + "head"), root.find(XH + "body")
        check(head is not None and body is not None and head.find(XH + "title") is not None, f"{label}: {f}: head, title, body")
        seen = set()
        for e in root.iter():
            i = e.get("id")
            if i is not None:
                check(i not in seen, f"{label}: {f}: id {i} twice")
                check(re.fullmatch(r"[A-Za-z_][^\s:]*", i) is not None, f"{label}: {f}: id {i}: an NCName starting with a letter or _")
                check(re.search(r"[\u3000-\u303f\uff00-\uffef]|-$", i) is None, f"{label}: {f}: id {i}: no CJK or fullwidth punctuation, no '-' at its end")
                seen.add(i)
        ids[f] = seen
        if f.endswith("/cover.xhtml"):
            sheets = [ln.get("href") or "" for ln in head.iter(XH + "link")]
            check(not any(h.endswith(("author.css", "fonts.css")) for h in sheets), f"{label}: {f}: the cover's document with book.css alone ({sheets})")
        nsvg = sum(1 for e in root.iter(SVG + "svg"))
        svgs += nsvg
        props = items[byhref[f]][2]
        check((nsvg > 0) == ("svg" in props), f"{label}: {f}: properties=\"svg\" exactly when it holds an svg ({nsvg}, {props})")
        for a in root.iter(XH + "a"):
            check(not any(x is not a for x in a.iter(XH + "a")), f"{label}: {f}: an a inside an a")
        for p in root.iter(XH + "p"):
            check(not any(x.tag in BLOCK for x in p.iter() if x is not p), f"{label}: {f}: a block element inside a p")
        for img in root.iter(XH + "img"):
            check(img.get("alt") is not None and img.get("src"), f"{label}: {f}: img with src and alt")
        for e in root.iter():
            for k in ("href", "src", XLINK):
                v = e.get(k)
                if v is None:
                    continue
                if e.tag.startswith(SVG) and not v.startswith("#"):
                    check(False, f"{label}: {f}: an SVG reference outside the drawing ({v})")
                links.append((f, v))
            st = e.get("style") or ""
            for u in re.findall(r"url\(\s*['\"]?#([^'\")]+)", st) + re.findall(r"url\(\s*['\"]?#([^'\")]+)", " ".join(e.get(a) or "" for a in ("fill", "stroke", "marker-end", "marker-start", "clip-path", "mask", "filter"))):
                links.append((f, "#" + u))
        if f.endswith("nav.xhtml"):
            toc = [n for n in root.iter(XH + "nav") if n.get(EPUBT) == "toc"]
            check(len(toc) == 1 and toc[0].find(XH + "ol") is not None and len(toc[0].find(XH + "ol")) > 0, f"{label}: nav epub:type=toc with entries")
            check(all(len(ol) > 0 for ol in root.iter(XH + "ol")), f"{label}: nav: no empty ol")
    # the NCX
    ncx_f = items[spine.get("toc")][0]
    ncx = docs[ncx_f]
    uidm = [m.get("content") for m in ncx.iter(NCX + "meta") if m.get("name") == "dtb:uid"]
    check(uidm == [ident], f"{label}: toc.ncx dtb:uid is the identifier")
    po = [int(n.get("playOrder")) for n in ncx.iter(NCX + "navPoint")]
    check(po and po == list(range(1, len(po) + 1)), f"{label}: toc.ncx playOrder 1, 2 ...")
    for c in ncx.iter(NCX + "content"):
        links.append((ncx_f, c.get("src")))
    # every reference a file, every fragment an id of it
    for f, v in links:
        r = resolve(f, v)
        if r is None:
            check(re.match(r"^(https?:|mailto:)", v), f"{label}: {f}: {v}: only web and mail addresses leave the book")
            continue
        nlinks += 1
        check(r[0] in files, f"{label}: {f}: {v}: no such file")
        if r[1]:
            check(r[1] in ids.get(r[0], ()), f"{label}: {f}: {v}: no such id in {r[0]}")
    # the style sheets, fonts, pictures
    nimg = nfont = 0
    for f, b in files.items():
        if f.endswith(".css"):
            t = b.decode("utf-8")
            check("@page" not in t, f"{label}: {f}: no @page")
            check("@font-face" not in t or f.endswith("fonts.css"), f"{label}: {f}: @font-face only in fonts.css")
            for u in re.findall(r"url\(\s*['\"]?([^'\")]+)", t):
                r = resolve(f, u.strip())
                check(r is not None and r[0] in files, f"{label}: {f}: url({u}) a file of the container")
        elif f.endswith(".ttf"):
            nfont += 1
            ttf_ok(b, f"{label}: {f}")
        elif f.endswith(".png"):
            nimg += 1
            check(b[:8] == b"\x89PNG\r\n\x1a\n" and b[12:16] == b"IHDR", f"{label}: {f}: a PNG")
        elif f.endswith(".jpg"):
            nimg += 1
            check(b[:2] == b"\xff\xd8", f"{label}: {f}: a JPEG")
    r = {"entries": len(names), "chapters": len(chapters), "svgs": svgs, "links": nlinks, "images": nimg, "fonts": nfont, "ids": sum(len(v) for v in ids.values()),
         "cover": bool(covers), "nav_in_spine": byhref.get(items[navs[0]][0]) in refs, "bytes": len(data), "identifier": ident, "opf": pkg}
    if not quiet:
        print(f"epub_audit {label}: {len(names)} entries, {len(chapters)} chapters, {svgs} svg, {nlinks} internal links and fragments resolved, "
              f"{r['ids']} ids, {nimg} pictures, {nfont} fonts; 0 XML errors, 0 leaks ({checks} checks)")
    return r


# ---------------------------------------------------------------- the CLI end to end

def run(cmd, **kw):
    if os.path.isfile(cmd[0]):
        cmd = [os.path.abspath(cmd[0])] + list(cmd[1:])
    return subprocess.run(cmd, capture_output=True, **kw)


def css_code(css):
    return re.split(r"(url\([^)]*\)|\"[^\"]*\"|'[^']*')", css)


def rename_classes(css, md, names):
    """every class of the sheet renamed (names: old -> new) in the sheet and where the book names classes (as pdf_audit.py)"""
    sub = lambda t: re.sub(r"\.([A-Za-z][\w-]*)", lambda m: "." + names.get(m.group(1), m.group(1)), t)
    words = lambda m: 'class="' + " ".join(names.get(w, w) for w in m.group(1).split()) + '"'
    css = "".join(part if i % 2 else sub(part) for i, part in enumerate(css_code(css)))
    out = []
    for line in md.split("\n"):
        if line.startswith(":::"):
            line = sub(line)
        else:
            line = re.sub(r'class="([^"]*)"', words, re.sub(r"\{[^{}]*\}", lambda m: sub(m.group(0)), line))
        out.append(line)
    return css, "\n".join(out)


def build(binary, md, out, *extra, expect=0):
    p = run([binary, "build", md, "-o", out] + list(extra))
    check(p.returncode == expect, f"build {os.path.basename(md)} -o {os.path.basename(out)} {' '.join(extra)}: exit {p.returncode} "
                                  f"(want {expect}) {p.stderr.decode('utf-8', 'replace')[:300]}")
    return p


def cli_e2e(binary, samples, work):
    binary, work = os.path.abspath(binary), os.path.abspath(work)
    os.makedirs(work, exist_ok=True)
    deny = [os.path.abspath(work), os.path.abspath(os.path.dirname(samples["showcase"]))]
    results, shas = {}, {}
    for name, md in samples.items():
        out = os.path.join(work, f"{name}.epub")
        p = build(binary, md, out, "--deterministic", "--json")
        j = json.loads(p.stdout.decode("utf-8"))
        for k in ("schema", "version", "command", "format", "title", "chapters", "bytes", "parse_ms", "layout_ms", "epub_ms", "build_ms", "deterministic",
                  "warnings", "toc", "fonts", "images", "input", "output"):
            check(k in j, f"{name}: --json has {k}")
        check(j["schema"] == "acuens-press/1" and j["version"] == "1.1.2" and j["command"] == "build" and j["format"] == "epub" and j["fonts"] == [] and
              j["deterministic"] is True, f"{name}: --json: schema, version 1.1.2, format epub, no font embedded")
        data = open(out, "rb").read()
        check(j["bytes"] == len(data), f"{name}: --json bytes")
        r = audit_epub(out, deny)
        check(r["chapters"] == j["chapters"], f"{name}: the chapters --json counts ({j['chapters']}) are the spine's ({r['chapters']})")
        out2 = os.path.join(work, f"{name}-2.epub")
        build(binary, md, out2, "--deterministic")
        check(open(out2, "rb").read() == data, f"{name}: --deterministic: the same bytes twice")
        shas[name] = hashlib.sha256(data).hexdigest()
        results[name] = r
    s = results["showcase"]
    check(s["cover"] and s["nav_in_spine"] and s["svgs"] >= 10 and s["chapters"] >= 6, f"showcase: its cover, the contents in the spine (toc: true), "
          f"math and charts as svg ({s['svgs']}), its chapters ({s['chapters']})")
    check(results["print-css"]["cover"] and results["print-css"]["images"] >= 2, "print-css: the full-bleed first page as the cover, its background picture bundled")
    t = zipfile.ZipFile(os.path.join(work, "print-css.epub")).read("OEBPS/styles/author.css").decode("utf-8")
    check(t.count("prefers-color-scheme") == 1 and t.endswith("@media (prefers-color-scheme: dark){html{filter:invert(.91) hue-rotate(180deg);"
                                                               "background:#fff!important}img,picture,video{filter:invert(1) hue-rotate(180deg)}}\n"),
          "print-css: a light book's sheet without a night of its own: one night mode at the end of author.css")
    # --embed-fonts: subsets with a cmap, fonts.css
    out = os.path.join(work, "showcase-fonts.epub")
    p = build(binary, samples["showcase"], out, "--deterministic", "--embed-fonts", "--json")
    j = json.loads(p.stdout.decode("utf-8"))
    r = audit_epub(out, deny)
    check(r["fonts"] >= 1 and len(j["fonts"]) == r["fonts"] and all(f["glyphs"] > 1 and f["subset_bytes"] < f["original_bytes"] for f in j["fonts"]),
          f"--embed-fonts: {r['fonts']} TrueType subsets (--json {[(f['role'], f['glyphs']) for f in j['fonts']]})")
    z = zipfile.ZipFile(out)
    check("OEBPS/styles/fonts.css" in z.namelist() and b"ap-body" in z.read("OEBPS/styles/fonts.css"), "--embed-fonts: fonts.css")
    shas["showcase-fonts"] = hashlib.sha256(open(out, "rb").read()).hexdigest()
    # --no-cover, the extension in any case, --format, --identifier, --publisher, exit codes
    out = os.path.join(work, "showcase-nocover.EPUB")
    build(binary, samples["showcase"], out, "--deterministic", "--no-cover", "--identifier", "urn:isbn:9780000000002", "--publisher", "Acuens Test Press")
    r = audit_epub(out, deny, quiet=True)
    md_el = r["opf"].find(OPF + "metadata")
    check(not r["cover"] and r["identifier"] == "urn:isbn:9780000000002" and md_el.find(DC + "publisher").text == "Acuens Test Press",
          "--no-cover, --identifier, --publisher (and .EPUB is an EPUB)")
    out = os.path.join(work, "showcase.bin")
    build(binary, samples["showcase"], out, "--format", "epub", "--deterministic")
    check(open(out, "rb").read()[:4] == b"PK\x03\x04", "--format epub: an EPUB whatever the name")
    out = os.path.join(work, "showcase-as.epub")
    build(binary, samples["showcase"], out, "--format", "pdf", "--deterministic")
    check(open(out, "rb").read()[:8] == b"%PDF-1.7", "--format pdf: a PDF whatever the name")
    css = os.path.abspath(os.path.join(os.path.dirname(samples["print-css"]), "print-css.css"))  # (--style: relative to the book)
    build(binary, samples["showcase"], os.path.join(work, "styled.pdf"), "--style", css, "--deterministic")  # a PDF build keeps its options
    build(binary, samples["showcase"], os.path.join(work, "plain.pdf"), "--deterministic")
    check(open(os.path.join(work, "styled.pdf"), "rb").read() != open(os.path.join(work, "plain.pdf"), "rb").read(), "--style: a PDF build reads it")
    build(binary, samples["showcase"], os.path.join(work, "styled.epub"), "--style", css, "--deterministic")
    audit_epub(os.path.join(work, "styled.epub"), deny + [os.path.dirname(css)], quiet=True)
    check("OEBPS/styles/author.css" in zipfile.ZipFile(os.path.join(work, "styled.epub")).namelist(), "--style: the EPUB's author.css")
    build(binary, samples["showcase"], os.path.join(work, "x.epub"), "--format", "mobi", expect=2)
    build(binary, samples["showcase"], os.path.join(work, "x.pdf"), "--embed-fonts", expect=2)
    build(binary, samples["showcase"], os.path.join(work, "x.pdf"), "--no-cover", expect=2)
    h = run([binary, "--help"]).stdout.decode("utf-8", "replace")
    check("--embed-fonts" in h and "--format" in h and "EPUB" in h, "--help names the EPUB options")
    # print-css with every class renamed: the same chapters, links, drawings and pictures
    md = samples["print-css"]
    css_path = os.path.join(os.path.dirname(md), "print-css.css")
    css_src, md_src = open(css_path, encoding="utf-8").read(), open(md, encoding="utf-8").read()
    code = "".join(part for i, part in enumerate(css_code(re.sub(r"/\*.*?\*/", "", css_src, flags=re.S))) if i % 2 == 0)
    classes = sorted(set(re.findall(r"\.([A-Za-z][\w-]*)", code)) - {"css"})
    names = {c: f"q{i}-z" for i, c in enumerate(classes)}
    css2, md2 = rename_classes(css_src, md_src, names)
    d2 = os.path.join(work, "renamed")
    os.makedirs(d2, exist_ok=True)
    open(os.path.join(d2, "print-css.css"), "w", encoding="utf-8", newline="\n").write(css2)
    for u in re.findall(r"url\(\s*['\"]?([^'\")]+)", css_src):
        src = os.path.join(os.path.dirname(md), u.strip())
        if os.path.isfile(src):
            shutil.copyfile(src, os.path.join(d2, os.path.basename(u.strip())))
    open(os.path.join(d2, "print-css.md"), "w", encoding="utf-8", newline="\n").write(md2)
    out = os.path.join(work, "print-css-renamed.epub")
    build(binary, os.path.join(d2, "print-css.md"), out, "--deterministic")
    rr = audit_epub(out, deny + [os.path.abspath(d2)])
    a = results["print-css"]
    for k in ("chapters", "links", "svgs", "images", "ids", "entries", "cover"):
        check(rr[k] == a[k], f"print-css renamed: {k} {rr[k]} as before ({a[k]})")
    # the renamed book's documents are the first's with the class names (and ids from them) mapped back
    za, zb = zipfile.ZipFile(os.path.join(work, "print-css.epub")), zipfile.ZipFile(out)
    back = {v: k for k, v in names.items()}
    for n in za.namelist():
        if n.endswith(".xhtml"):
            t = za.read(n).decode("utf-8")
            u = re.sub(r'class="([^"]*)"', lambda m: 'class="' + " ".join(back.get(w, w) for w in m.group(1).split()) + '"', zb.read(n).decode("utf-8"))
            check(t == u, f"print-css renamed: {n} the same but for the class names")
    print(f"epub_audit cli: 4 samples as EPUB 3.3 (--json, twice the same bytes), --embed-fonts, --no-cover, --format, --identifier, --publisher, "
          f"exit codes; print-css with {len(classes)} classes renamed: the same documents but for the names; " +
          "; ".join(f"{k} {v}" for k, v in shas.items()) + f" ({checks} checks)")


def main():
    for st in (sys.stdout, sys.stderr):
        if hasattr(st, "reconfigure"):
            st.reconfigure(errors="backslashreplace")
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--epub")
    ap.add_argument("--cli")
    ap.add_argument("--showcase")
    ap.add_argument("--design")
    ap.add_argument("--editorial")
    ap.add_argument("--stylesheet")
    ap.add_argument("--work", default="build/epub-audit")
    a = ap.parse_args()
    if a.epub:
        audit_epub(a.epub)
    if a.cli:
        samples = {k: v for k, v in (("showcase", a.showcase), ("design", a.design), ("editorial", a.editorial), ("print-css", a.stylesheet)) if v}
        check(len(samples) == 4, "--cli wants --showcase, --design, --editorial and --stylesheet")
        cli_e2e(a.cli, samples, a.work)
    if not a.epub and not a.cli:
        ap.print_help()
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
