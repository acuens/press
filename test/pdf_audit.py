#!/usr/bin/env python3
"""The independent PDF 1.7 checker of acuens/press: standard library only, no code shared with
the C side. It reads a PDF with its own tokenizer and object parser and checks it whole:

  the header; startxref; %%EOF as the file's last line (ISO 32000-1 7.5.5); the classic
  cross-reference table, every in-use offset pointing at its "N 0 obj" line and every object
  parsed; the trailer (/Root, /Info, /ID); the page tree walked whole (every /Parent, every /Count,
  every page at one depth: flat up to 64 pages, nodes of at most 64 kids beyond); every stream's /Length and every /FlateDecode stream inflated by Python's zlib;
  images (sizes of the decoded samples, soft masks, JPEG markers); ExtGState alphas; every
  font: Type0 / Identity-H over CIDFontType2 / CIDToGIDMap Identity, its FontFile2 parsed as a
  TrueType program (each table's checksum, checkSumAdjustment, maxp / hhea / hmtx / loca /
  glyf consistent, composite components inside the subset, /W equal to the hmtx advances), its
  ToUnicode CMap; the text of every page decoded through the ToUnicode maps; outlines (titles,
  destinations, counts) and link annotations; the text objects drawn in 2 Tr (synthetic bold) counted.

    pdf_audit.py --pdf FILE [--expect TXT] [--margin PT]   audit one PDF; every line of TXT must
                                                          be found in its text
    pdf_audit.py --seam BIN [--font TTF]                  run test/pdf_seam_test (twice, the same
                                                          bytes) and audit what it writes
    pdf_audit.py --cli BIN --showcase MD --work DIR       the CLI end to end (see cli_e2e); --design MD (R3)
                                                          and --editorial MD (R4), --stylesheet MD (R5) too
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import zlib

checks = 0


def check(cond, msg):
    global checks
    checks += 1
    if not cond:
        print(f"pdf_audit: FAIL: {msg}", file=sys.stderr)
        sys.exit(1)


# ---------------------------------------------------------------- the object parser

WS = b" \t\r\n\x0c\x00"
DELIM = b"()<>[]{}/%"


class Ref:
    __slots__ = ("num", "gen")

    def __init__(self, num, gen):
        self.num, self.gen = num, gen

    def __repr__(self):
        return f"{self.num} {self.gen} R"


class Name(str):
    pass


class Stream:
    def __init__(self, d, raw):
        self.dict, self.raw = d, raw


class Op(str):
    pass


def skip_ws(b, p):
    n = len(b)
    while p < n:
        c = b[p]
        if c in WS:
            p += 1
        elif c == 0x25:  # % comment
            while p < n and b[p] not in b"\r\n":
                p += 1
        else:
            break
    return p


NUM = re.compile(rb"[+-]?(?:\d+\.?\d*|\.\d+)")


def parse_literal(b, p):
    """p at '(': the string and the position after ')'"""
    out, depth, p = bytearray(), 1, p + 1
    esc = {ord("n"): 10, ord("r"): 13, ord("t"): 9, ord("b"): 8, ord("f"): 12, ord("("): 40, ord(")"): 41, ord("\\"): 92}
    while p < len(b):
        c = b[p]
        if c == 0x5C:
            p += 1
            c = b[p]
            if c in esc:
                out.append(esc[c])
                p += 1
            elif 0x30 <= c <= 0x37:
                k = 0
                v = 0
                while k < 3 and p < len(b) and 0x30 <= b[p] <= 0x37:
                    v = v * 8 + b[p] - 0x30
                    p += 1
                    k += 1
                out.append(v & 255)
            elif c in b"\r\n":
                p += 1
                if c == 13 and p < len(b) and b[p] == 10:
                    p += 1
            else:
                out.append(c)
                p += 1
            continue
        if c == 0x28:
            depth += 1
        elif c == 0x29:
            depth -= 1
            if depth == 0:
                return bytes(out), p + 1
        out.append(c)
        p += 1
    raise ValueError("unterminated string")


def parse_value(b, p):
    p = skip_ws(b, p)
    c = b[p:p + 1]
    if c == b"/":
        q = p + 1
        while q < len(b) and b[q] not in WS and b[q] not in DELIM:
            q += 1
        raw = b[p + 1:q]
        name = re.sub(rb"#([0-9A-Fa-f]{2})", lambda m: bytes([int(m.group(1), 16)]), raw)
        return Name(name.decode("latin-1")), q
    if c == b"<":
        if b[p:p + 2] == b"<<":
            d, p = {}, p + 2
            while True:
                p = skip_ws(b, p)
                if b[p:p + 2] == b">>":
                    p += 2
                    break
                k, p = parse_value(b, p)
                if not isinstance(k, Name):
                    raise ValueError(f"a dictionary key that is not a name at {p}")
                v, p = parse_value(b, p)
                d[str(k)] = v
            return d, p
        q = b.index(b">", p)
        h = re.sub(rb"\s", b"", b[p + 1:q])
        if len(h) % 2:
            h += b"0"
        return bytes.fromhex(h.decode()), q + 1
    if c == b"(":
        return parse_literal(b, p)
    if c == b"[":
        arr, p = [], p + 1
        while True:
            p = skip_ws(b, p)
            if b[p:p + 1] == b"]":
                return arr, p + 1
            v, p = parse_value(b, p)
            arr.append(v)
    m = NUM.match(b, p)
    if m:
        s = m.group(0)
        q = m.end()
        if b"." not in s:
            # an indirect reference: N G R
            m2 = re.compile(rb"\s+(\d+)\s+R(?![A-Za-z])").match(b, q)
            if m2:
                return Ref(int(s), int(m2.group(1))), m2.end()
            return int(s), q
        return float(s), q
    q = p
    while q < len(b) and b[q] not in WS and b[q] not in DELIM:
        q += 1
    word = b[p:q]
    if word == b"true":
        return True, q
    if word == b"false":
        return False, q
    if word == b"null":
        return None, q
    if not word:
        raise ValueError(f"unexpected byte {b[p:p + 1]!r} at {p}")
    return Op(word.decode("latin-1")), q


class PDF:
    def __init__(self, data):
        self.data = data
        self.objs = {}
        self.offsets = {}
        check(data.startswith(b"%PDF-1.7\n"), "the header is %PDF-1.7")
        check(len(data) > 16 and all(c >= 128 for c in data[10:14]), "a binary comment line follows the header")
        # ISO 32000-1 7.5.5: the last line is %%EOF (two percent signs), after startxref and its offset
        tail = data.rstrip(b" \t\r\n")
        check(tail.endswith(b"%%EOF") and tail[-6:-5] in (b"\n", b"\r"), f"the file ends with %%EOF, not {tail[-6:]!r}")
        check(re.search(rb"\nstartxref\r?\n\d+\r?\n%%EOF\r?\n?\Z", data) is not None, "startxref, its offset and %%EOF: the file's last lines")
        sx = data.rindex(b"startxref")
        xref = int(data[sx + 9:].split()[0])
        check(data[xref:xref + 5] == b"xref\n", f"startxref {xref} points at the xref keyword")
        p = xref + 5
        first, count = (int(x) for x in data[p:data.index(b"\n", p)].split())
        p = data.index(b"\n", p) + 1
        check(first == 0, "one xref section starting at object 0")
        for i in range(count):
            e = data[p + 20 * i:p + 20 * (i + 1)]
            check(len(e) == 20 and e[10:11] == b" " and e[16:17] == b" " and e[18:20] in (b" \n", b"\r\n", b" \r"),
                  f"xref entry {i} is 20 bytes")
            off, gen, kind = int(e[:10]), int(e[11:16]), e[17:18]
            if i == 0:
                check(kind == b"f" and gen == 65535, "entry 0 is the free list head")
                continue
            check(kind == b"n", f"object {i} is in use")
            want = b"%d %d obj" % (i, gen)
            check(data[off:off + len(want)] == want, f"xref offset {off} of object {i} points at '{want.decode()}'")
            self.offsets[i] = off
        p += 20 * count
        check(data[p:p + 7] == b"trailer", "the trailer follows the table")
        self.trailer, _ = parse_value(data, p + 7)
        check(self.trailer.get("Size") == count, f"/Size {self.trailer.get('Size')} is the table's {count} entries")
        for i, off in self.offsets.items():
            self.objs[i] = self.parse_obj(i, off)
        self.count = count

    def parse_obj(self, i, off):
        b = self.data
        p = b.index(b"obj", off) + 3
        v, p = parse_value(b, p)
        p = skip_ws(b, p)
        if b[p:p + 6] == b"stream":
            p += 6
            if b[p:p + 2] == b"\r\n":
                p += 2
            elif b[p:p + 1] == b"\n":
                p += 1
            else:
                check(False, f"object {i}: stream keyword followed by an end of line")
            length = v.get("Length")
            if isinstance(length, Ref):
                lo = self.offsets.get(length.num)
                check(lo is not None, f"object {i}: its /Length object exists")
                length, _ = parse_value(b, b.index(b"obj", lo) + 3)
            check(isinstance(length, int) and length >= 0 and p + length <= len(b), f"object {i}: a valid /Length")
            raw = b[p:p + length]
            q = skip_ws(b, p + length)
            check(b[q:q + 9] == b"endstream", f"object {i}: endstream right after /Length {length} bytes")
            q = skip_ws(b, q + 9)
            check(b[q:q + 6] == b"endobj", f"object {i}: endobj")
            return Stream(v, raw)
        check(b[p:p + 6] == b"endobj", f"object {i}: endobj after the value")
        return v

    def get(self, v):
        while isinstance(v, Ref):
            check(v.num in self.objs, f"reference {v} resolves")
            v = self.objs[v.num]
        return v

    def decoded(self, s):
        f = s.dict.get("Filter")
        if f is None:
            return s.raw
        if isinstance(f, list):
            check(len(f) == 1, "one filter")
            f = f[0]
        if f == "FlateDecode":
            try:
                return zlib.decompress(s.raw)
            except zlib.error as e:
                check(False, f"a FlateDecode stream inflates: {e}")
        check(f == "DCTDecode", f"filter {f}")
        return s.raw


# ---------------------------------------------------------------- TrueType

def ttf_check(prog, w_array, label):
    """the embedded subset: tables, checksums, glyphs; returns its glyph count"""
    def u16(o):
        return struct.unpack(">H", prog[o:o + 2])[0]

    def s16(o):
        return struct.unpack(">h", prog[o:o + 2])[0]

    def u32(o):
        return struct.unpack(">I", prog[o:o + 4])[0]

    def csum(blob):
        blob = blob + b"\0" * (-len(blob) % 4)
        return sum(struct.unpack(">%dI" % (len(blob) // 4), blob)) & 0xFFFFFFFF

    check(u32(0) == 0x00010000, f"{label}: a TrueType program (sfnt 1.0)")
    n = u16(4)
    sr = 1
    while sr * 2 <= n:
        sr *= 2
    check(u16(6) == sr * 16 and u16(10) == n * 16 - sr * 16, f"{label}: searchRange / rangeShift")
    tabs, prev = {}, b""
    for i in range(n):
        tag, cs, off, ln = struct.unpack(">4sIII", prog[12 + 16 * i:28 + 16 * i])
        check(tag > prev, f"{label}: tables sorted by tag ({tag})")
        prev = tag
        check(off % 4 == 0 and off + ln <= len(prog), f"{label}: table {tag} inside the program and aligned")
        blob = prog[off:off + ln]
        if tag == b"head":
            blob = blob[:8] + b"\0\0\0\0" + blob[12:]
        check(csum(blob) == cs, f"{label}: checksum of table {tag.decode()}")
        tabs[tag.decode()] = (off, ln)
    check(csum(prog) == 0xB1B0AFBA, f"{label}: checkSumAdjustment makes the whole program sum to 0xB1B0AFBA")
    for t in ("head", "hhea", "maxp", "hmtx", "loca", "glyf"):
        check(t in tabs, f"{label}: table {t}")
    head = tabs["head"][0]
    upem = u16(head + 18)
    long_loca = s16(head + 50)
    ng = u16(tabs["maxp"][0] + 4)
    nhm = u16(tabs["hhea"][0] + 34)
    check(1 <= nhm <= ng, f"{label}: numberOfHMetrics {nhm} of {ng} glyphs")
    check(tabs["hmtx"][1] >= 4 * nhm + 2 * (ng - nhm), f"{label}: hmtx covers every glyph")
    lo = tabs["loca"][0]
    loc = [u32(lo + 4 * i) if long_loca else 2 * u16(lo + 2 * i) for i in range(ng + 1)]
    glen = tabs["glyf"][1]
    check(all(loc[i] <= loc[i + 1] for i in range(ng)) and loc[ng] <= glen, f"{label}: loca ascending inside glyf")
    go = tabs["glyf"][0]
    composites = 0
    for g in range(ng):
        a, z = loc[g], loc[g + 1]
        if z == a:
            continue
        check(z - a >= 10, f"{label}: glyph {g} has a header")
        if s16(go + a) < 0:
            composites += 1
            p = go + a + 10
            while True:
                flags, comp = u16(p), u16(p + 2)
                check(comp < ng, f"{label}: composite glyph {g} uses component {comp} of the subset")
                p += 4 + (4 if flags & 1 else 2) + (2 if flags & 8 else 4 if flags & 0x40 else 8 if flags & 0x80 else 0)
                if not flags & 0x20:
                    break
    hm = tabs["hmtx"][0]
    if w_array is not None:
        check(len(w_array) == ng, f"{label}: /W has {len(w_array)} widths for {ng} glyphs")
        for g in range(ng):
            adv = u16(hm + 4 * (g if g < nhm else nhm - 1))
            check(abs(w_array[g] - adv * 1000.0 / upem) < 0.01, f"{label}: /W of glyph {g} equals its hmtx advance")
    return ng, composites


# ---------------------------------------------------------------- CMaps and text

def parse_tounicode(data):
    m = {}
    for blk in re.findall(rb"beginbfchar(.*?)endbfchar", data, re.S):
        for src, dst in re.findall(rb"<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>", blk):
            m[int(src, 16)] = bytes.fromhex(dst.decode()).decode("utf-16-be")
    for blk in re.findall(rb"beginbfrange(.*?)endbfrange", data, re.S):
        for lo, hi, dst in re.findall(rb"<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>", blk):
            base = int(dst, 16)
            for k, c in enumerate(range(int(lo, 16), int(hi, 16) + 1)):
                m[c] = chr(base + k)
    return m


def content_ops(data):
    """(operands, operator) of a content stream"""
    p, ops, args = 0, [], []
    n = len(data)
    while True:
        p = skip_ws(data, p)
        if p >= n:
            break
        if data[p:p + 2] == b"BI":
            check(False, "inline images are not used")
        v, p = parse_value(data, p)
        if isinstance(v, Op):
            ops.append((args, str(v)))
            args = []
        else:
            args.append(v)
    check(not args, "no operands left at the end of a content stream")
    return ops


class Font:
    def __init__(self, pdf, d, name):
        self.name = name
        check(d.get("Type") == "Font" and d.get("Subtype") == "Type0", f"font {name}: Type0")
        check(d.get("Encoding") == "Identity-H", f"font {name}: Identity-H")
        desc = pdf.get(d["DescendantFonts"][0])
        check(desc.get("Subtype") == "CIDFontType2" and desc.get("CIDToGIDMap") == "Identity", f"font {name}: CIDFontType2, Identity")
        si = desc["CIDSystemInfo"]
        check(si.get("Registry") == b"Adobe" and si.get("Ordering") == b"Identity", f"font {name}: Adobe-Identity")
        w = desc.get("W")
        check(isinstance(w, list) and len(w) == 2 and w[0] == 0 and isinstance(w[1], list), f"font {name}: /W [0 [...]]")
        self.widths = [float(x) for x in w[1]]
        fd = pdf.get(desc["FontDescriptor"])
        check(fd.get("Type") == "FontDescriptor", f"font {name}: FontDescriptor")
        base = str(d["BaseFont"])
        check(re.fullmatch(r"[A-Z]{6}\+[A-Za-z0-9_-]+", base) is not None and fd.get("FontName") == base == desc.get("BaseFont"),
              f"font {name}: subset tag in BaseFont {base}")
        ff = pdf.get(fd["FontFile2"])
        prog = pdf.decoded(ff)
        check(ff.dict.get("Length1") == len(prog), f"font {name}: /Length1 is the program's size")
        self.glyphs, self.composites = ttf_check(prog, self.widths, f"font {name} ({base})")
        self.base = base
        self.subset_bytes = len(prog)
        self.embedded_bytes = len(ff.raw)
        tu = pdf.get(d["ToUnicode"])
        self.cmap = parse_tounicode(pdf.decoded(tu))
        check(self.cmap, f"font {name}: a ToUnicode map")
        check(all(0 < g < self.glyphs for g in self.cmap), f"font {name}: ToUnicode maps glyphs of the subset")

    def decode(self, s):
        out = []
        check(len(s) % 2 == 0, f"font {self.name}: two-byte codes")
        for i in range(0, len(s), 2):
            g = s[i] << 8 | s[i + 1]
            check(0 < g < self.glyphs, f"font {self.name}: glyph {g} is in the subset")
            out.append(self.cmap.get(g, "�"))
        return "".join(out)


def audit_pdf(path, margin=50.0, quiet=False):
    data = open(path, "rb").read()
    pdf = PDF(data)
    root = pdf.get(pdf.trailer["Root"])
    info = pdf.get(pdf.trailer["Info"])
    check(root.get("Type") == "Catalog", "the catalog")
    ids = pdf.trailer.get("ID")
    check(isinstance(ids, list) and len(ids) == 2 and all(isinstance(x, bytes) and len(x) == 16 for x in ids), "/ID: two 16-byte strings")
    check(isinstance(info.get("Producer"), bytes) and info["Producer"].startswith(b"acuens/press"), "/Producer")
    tree_ref = root["Pages"]
    tree = pdf.get(tree_ref)
    check(tree.get("Type") == "Pages", "the page tree")
    pages, page_nums, depths, nodes = [], {}, set(), [0]

    def walk_tree(ref, node, depth, seen):
        """the pages under a /Pages node, in order: each kid's /Parent its node, each node's /Count its pages"""
        kids = node.get("Kids")
        check(isinstance(kids, list) and kids and len(kids) <= 64,
              f"page tree node {ref.num}: /Kids of at most 64 ({len(kids) if isinstance(kids, list) else kids})")
        total = 0
        for k in kids:
            check(isinstance(k, Ref) and k.num not in seen, "the page tree: references, no cycle")
            seen.add(k.num)
            kid = pdf.get(k)
            check(isinstance(kid.get("Parent"), Ref) and kid["Parent"].num == ref.num, f"the /Parent of object {k.num} is its node {ref.num}")
            if kid.get("Type") == "Pages":
                nodes[0] += 1
                total += walk_tree(k, kid, depth + 1, seen)
            else:
                check(kid.get("Type") == "Page" and isinstance(kid.get("MediaBox"), list), "a page with a MediaBox")
                page_nums[k.num] = len(pages)
                pages.append(kid)
                depths.add(depth)
                total += 1
        check(node.get("Count") == total, f"/Count {node.get('Count')} of page tree node {ref.num}: the {total} pages under it")
        return total

    walk_tree(tree_ref, tree, 1, {tree_ref.num})
    check(tree["Count"] == len(pages) > 0, f"/Count {tree['Count']} pages")
    check(len(depths) == 1, f"the page tree balanced: every page at one depth ({sorted(depths)})")
    if len(pages) <= 64:
        check(nodes[0] == 0, "up to 64 pages: flat under the root")
    else:
        check(nodes[0] > 0 and len(tree["Kids"]) <= 64, f"{len(pages)} pages: nodes of at most 64 kids under the root ({nodes[0]} nodes)")
    # every stream
    nflate = 0
    for i, o in pdf.objs.items():
        if isinstance(o, Stream):
            dec = pdf.decoded(o)
            if o.dict.get("Filter") == "FlateDecode":
                nflate += 1
            if o.dict.get("Subtype") == "Image":
                w, h = o.dict["Width"], o.dict["Height"]
                cs = o.dict.get("ColorSpace")
                if o.dict.get("Filter") == "DCTDecode":
                    check(dec[:2] == b"\xff\xd8", f"image {i}: JPEG data")
                else:
                    ch = {"DeviceRGB": 3, "DeviceGray": 1, "DeviceCMYK": 4}[cs]
                    check(len(dec) == w * h * ch, f"image {i}: {w} x {h} x {ch} samples")
                if "SMask" in o.dict:
                    sm = pdf.get(o.dict["SMask"])
                    check(sm.dict["Width"] == w and sm.dict["Height"] == h and sm.dict["ColorSpace"] == "DeviceGray", f"image {i}: its soft mask")
    # fonts and text
    fonts, text_pages, links, glyph_runs, shadings, shaded, tr = {}, [], 0, 0, {}, 0, {}
    radials, forms, masks = 0, {}, 0
    for n, pg in enumerate(pages):
        res = pdf.get(pg["Resources"])
        fres = pdf.get(res.get("Font", {}))
        gsres = pdf.get(res.get("ExtGState", {}))
        xres = pdf.get(res.get("XObject", {}))
        shres = pdf.get(res.get("Shading", {}))
        for sname, sref in shres.items():
            if sref.num in shadings:
                continue
            sd = pdf.get(sref)
            fn = pdf.get(sd.get("Function", {}))
            co = sd.get("Coords", [])
            st, cs = sd.get("ShadingType"), sd.get("ColorSpace")
            # R6: radial shadings (/ShadingType 3: two circles, radii >= 0), and gray ones (a soft mask's alphas)
            check(((st == 2 and len(co) == 4) or (st == 3 and len(co) == 6 and float(co[2]) >= 0 and float(co[5]) >= 0)) and
                  cs in ("DeviceRGB", "DeviceGray") and all(isinstance(v, (int, float)) for v in co),
                  f"shading {sname}: axial (/ShadingType 2, four /Coords) or radial (3, six), DeviceRGB or DeviceGray")
            subs = [pdf.get(x) for x in fn.get("Functions", [])] if fn.get("FunctionType") == 3 else [fn]
            if fn.get("FunctionType") == 3:  # R5: stops of their own, a stitching function over exponential ones
                bounds = fn.get("Bounds", [])
                check(fn.get("Domain") == [0, 1] and len(subs) >= 2 and len(bounds) == len(subs) - 1 and
                      all(0 < float(b) < 1 for b in bounds) and all(float(a) < float(b) for a, b in zip(bounds, bounds[1:])) and
                      fn.get("Encode") == [0, 1] * len(subs), f"shading {sname}: a stitching function (/Bounds rising inside 0 - 1, /Encode)")
            ncomp = 3 if cs == "DeviceRGB" else 1
            for sub in subs:
                check(sub.get("FunctionType") == 2 and sub.get("Domain") == [0, 1] and sub.get("N") == 1 and
                      all(len(sub.get(k, [])) == ncomp and all(0 <= float(v) <= 1 for v in sub[k]) for k in ("C0", "C1")),
                      f"shading {sname}: an exponential function from /C0 to /C1 ({cs}, 0 - 1)")
            check(sd.get("Extend") == [True, True], f"shading {sname}: /Extend [true true]")
            shadings[sref.num] = sd
            radials += st == 3
        for xname, xref in xres.items():  # R6: form XObjects (COLR version 1 glyphs, soft masks): their own content audited once
            if xref.num in forms:
                continue
            xo = pdf.get(xref)
            if xo.dict.get("Subtype") != "Form":
                continue
            forms[xref.num] = xo
            check(len(xo.dict.get("BBox", [])) == 4 and "Group" in xo.dict, f"form {xname}: a /BBox and a transparency /Group")
            fd = 0
            for args, op in content_ops(pdf.decoded(xo)):
                fd += op == "q"
                fd -= op == "Q"
                check(fd >= 0, f"form {xname}: Q without q")
                if op == "sh":
                    check(args[0] in shres, f"form {xname}: shading {args[0]} in the resources")
                    shaded += 1
                elif op == "gs":
                    check(args[0] in gsres, f"form {xname}: ExtGState {args[0]} in the resources")
                elif op in ("BT", "Tj", "TJ", "Tr"):
                    check(False, f"form {xname}: no text in a colour glyph's form (no stroke, no 2 Tr)")
            check(fd == 0, f"form {xname}: q / Q balanced")
        for fname, fref in fres.items():
            if fref.num not in fonts:
                fonts[fref.num] = Font(pdf, pdf.get(fref), fname)
        for gname, g in gsres.items():
            g = pdf.get(g)
            check(0 <= g.get("ca", 1) <= 1 and 0 <= g.get("CA", 1) <= 1, f"ExtGState {gname}")
            if "SMask" in g:  # R6: a gradient's alphas: a luminosity soft mask of a gray shading
                sm = pdf.get(g["SMask"])
                grp = pdf.get(sm.get("G"))
                check(sm.get("S") == "Luminosity" and isinstance(grp, Stream) and grp.dict.get("Subtype") == "Form" and
                      pdf.get(grp.dict.get("Group", {})).get("CS") == "DeviceGray", f"ExtGState {gname}: a luminosity soft mask (a DeviceGray group)")
                masks += 1
        contents = pdf.get(pg["Contents"])
        check(isinstance(contents, Stream), f"page {n + 1}: one content stream")
        ph = float(pg["MediaBox"][3])
        runs, cur, x, y, depth = [], None, 0.0, 0.0, 0
        in_text = False
        for args, op in content_ops(pdf.decoded(contents)):
            if op == "q":
                depth += 1
            elif op == "Q":
                depth -= 1
                check(depth >= 0, f"page {n + 1}: Q without q")
            elif op == "BT":
                check(not in_text, f"page {n + 1}: BT inside BT")
                in_text = True
            elif op == "ET":
                check(in_text, f"page {n + 1}: ET without BT")
                in_text = False
            elif op == "Tf":
                check(args[0] in fres, f"page {n + 1}: font {args[0]} in the resources")
                cur = fonts[fres[args[0]].num]
            elif op == "Tm":
                x, y = float(args[4]), float(args[5])
            elif op in ("Tj", "TJ"):
                check(in_text and cur is not None, f"page {n + 1}: text shown inside BT with a font")
                parts = args[0] if op == "TJ" else [args[0]]
                check(any(isinstance(v, bytes) and v for v in parts), f"page {n + 1}: a text operator shows at least one glyph (no [] TJ)")
                s = "".join(cur.decode(v) for v in parts if isinstance(v, bytes))
                runs.append((x, ph - y, s))
                glyph_runs += 1
            elif op == "gs":
                check(args[0] in gsres, f"page {n + 1}: ExtGState {args[0]} in the resources")
            elif op == "Tr":
                check(len(args) == 1 and args[0] in (0, 2), f"page {n + 1}: text rendering mode 0 or 2 ({args})")
                tr[args[0]] = tr.get(args[0], 0) + 1
            elif op == "Do":
                check(args[0] in xres, f"page {n + 1}: XObject {args[0]} in the resources")
            elif op == "sh":
                check(args[0] in shres and depth > 0 and not in_text, f"page {n + 1}: shading {args[0]} in the resources, inside q / Q")
                shaded += 1
        check(depth == 0 and not in_text, f"page {n + 1}: q / Q and BT / ET balanced")
        body = "".join(s for (rx, ry, s) in runs if margin <= ry <= ph - margin)
        whole = "".join(s for (_, _, s) in runs)
        text_pages.append((body, whole, runs))
        for a in pg.get("Annots", []):
            a = pdf.get(a)
            check(a.get("Subtype") == "Link" and len(a.get("Rect", [])) == 4, f"page {n + 1}: a link annotation")
            if "Dest" in a:
                check(isinstance(a["Dest"][0], Ref) and a["Dest"][0].num in page_nums, f"page {n + 1}: a link to a page")
            else:
                check(a["A"]["S"] == "URI" and isinstance(a["A"]["URI"], bytes), f"page {n + 1}: a URI link")
            links += 1
    # outlines
    outlines = []
    if "Outlines" in root:
        top = pdf.get(root["Outlines"])

        def walk(node_ref, parent_ref, level, seen):
            total = 0
            r = node_ref
            prev = None
            while r is not None:
                check(r.num not in seen, "outlines without cycles")
                seen.add(r.num)
                o = pdf.get(r)
                title = o["Title"]
                check(title[:2] == b"\xfe\xff", "outline titles in UTF-16BE")
                check(o["Parent"].num == parent_ref.num, "an outline's /Parent")
                if prev is not None:
                    check(o.get("Prev") is not None and o["Prev"].num == prev.num, "an outline's /Prev")
                dest = o["Dest"]
                check(dest[0].num in page_nums, "an outline goes to a page")
                outlines.append((level, title[2:].decode("utf-16-be"), page_nums[dest[0].num]))
                total += 1
                if "First" in o:
                    c = walk(o["First"], r, level + 1, seen)
                    check(o.get("Count") == c, "an outline's /Count")
                    total += c
                prev = r
                r = o.get("Next")
            return total

        cnt = walk(top["First"], root["Outlines"], 1, set())
        check(top.get("Count") == cnt, "/Outlines /Count")
    if not quiet:
        fs = "; ".join(f"{f.base} {f.glyphs} glyphs ({f.composites} composite), {f.subset_bytes} B -> {f.embedded_bytes} B embedded"
                       for f in fonts.values())
        print(f"pdf_audit: {os.path.basename(path)}: {len(data)} B, {len(pages)} pages, {pdf.count - 1} objects (xref offsets exact), "
              f"{nflate} Flate streams inflated, {glyph_runs} text runs decoded, {len(outlines)} outlines, {links} links, "
              f"{len(shadings) - radials} axial and {radials} radial shadings ({shaded} painted), {masks} soft masks, {len(forms)} forms, "
              f"{tr.get(2, 0)} synthetic-bold switches (2 Tr), %%EOF; page tree: "
              f"{nodes[0]} nodes under the root, every page at depth {min(depths)}; fonts: {fs}")
    return {"pages": pages, "text": text_pages, "fonts": list(fonts.values()), "outlines": outlines, "links": links,
            "info": info, "root": root, "bytes": len(data), "shadings": len(shadings), "shaded": shaded, "tr2": tr.get(2, 0),
            "radials": radials, "masks": masks, "forms": len(forms),
            "tr": sum(tr.values()), "nodes": nodes[0], "depth": min(depths)}


def squash(s):
    return re.sub(r"\s+", "", s)


def expect_lines(result, lines, label):
    whole = squash("".join(w for (_, w, _) in result["text"]))
    found = 0
    for ln in lines:
        t = squash(ln)
        if not t:
            continue
        check(t in whole, f"{label}: the text {ln!r} is recovered from the ToUnicode maps")
        found += 1
    return found


# ---------------------------------------------------------------- the seam test

def run(cmd, **kw):
    if os.path.isfile(cmd[0]):
        cmd = [os.path.abspath(cmd[0])] + list(cmd[1:])
    return subprocess.run(cmd, capture_output=True, **kw)


def seam(binary, font, work):
    os.makedirs(work, exist_ok=True)
    outs = []
    for k in range(2):
        out = os.path.join(work, f"seam-{k}.pdf")
        cmd = [binary, out] + ([font] if font else []) + ["--deterministic"]
        p = run(cmd)
        sys.stdout.write(p.stdout.decode("utf-8", "replace"))
        check(p.returncode == 0, f"pdf_seam_test exits 0 ({p.stderr.decode('utf-8', 'replace').strip()})")
        outs.append(out)
    a, b = (open(o, "rb").read() for o in outs)
    check(a == b, "two deterministic runs of the seam test write the same bytes")
    r = audit_pdf(outs[0], margin=0)
    lines = open(outs[0] + ".txt", encoding="utf-8").read().splitlines()
    n = expect_lines(r, lines, "seam")
    check(len(r["pages"]) == 3 and r["links"] == 2 and len(r["outlines"]) == 4, "seam: 3 pages, 2 links, 4 outlines")
    check(any(f.composites > 0 for f in r["fonts"]), "seam: a composite glyph and its components in a subset")
    check(r["outlines"][0][1] == "第一页 Page one" and r["outlines"][1] == (2, "图形 Shapes", 0), "seam: outline titles and levels")
    print(f"pdf_audit seam: {n} lines of Chinese and English text recovered 100 %; deterministic SHA-256 "
          f"{hashlib.sha256(a).hexdigest()[:16]}; {checks} checks")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pdf")
    ap.add_argument("--expect")
    ap.add_argument("--margin", type=float, default=50.0)
    ap.add_argument("--seam")
    ap.add_argument("--font")
    ap.add_argument("--cli")
    ap.add_argument("--showcase")
    ap.add_argument("--design")
    ap.add_argument("--editorial")
    ap.add_argument("--stylesheet")
    ap.add_argument("--work", default="build/pdf-audit")
    ap.add_argument("--print-font")
    a = ap.parse_args()
    if a.print_font:
        print_font(a.print_font)
        return
    if a.pdf:
        r = audit_pdf(a.pdf, a.margin)
        if a.expect:
            n = expect_lines(r, open(a.expect, encoding="utf-8").read().splitlines(), a.pdf)
            print(f"pdf_audit: {n} expected lines recovered")
    if a.seam:
        seam(a.seam, a.font, a.work)
    if a.cli:
        cli_e2e(a.cli, a.showcase, a.work)
        if a.design:
            design_e2e(a.cli, a.design, a.work)
        if a.editorial:
            editorial_e2e(a.cli, a.editorial, a.work)
        if a.stylesheet:
            stylesheet_e2e(a.cli, a.stylesheet, a.work)


# ---------------------------------------------------------------- the CLI end to end

def png_info(path):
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
    ch = {2: 3, 6: 4}[ctype]
    check(len(zlib.decompress(idat)) == h * (w * ch + 1), f"{path}: image data")
    return w, h


def md_fragments(text):
    """the text a reader sees in a Markdown+ book, as fragments that must each be in the PDF: prose
    paragraphs, headings, list items, quotes, table cells and code lines, markup removed, math,
    footnote marks and links' targets dropped (fragments split there)"""
    lines = text.replace("\r", "").split("\n")
    out, i, fence, div_raw, math = [], 0, None, 0, False
    if lines and lines[0].strip() == "---":
        i = 1
        while i < len(lines) and lines[i].strip() != "---":
            i += 1
        i += 1
    for ln in lines[i:]:
        s = ln.strip()
        if fence:
            if s.startswith(fence):
                fence = None
            elif s:
                out.append(s)
            continue
        if s.startswith("```"):
            fence = "```"
            continue
        if div_raw:
            if s == ":::":
                div_raw = 0
            continue
        if math:
            if s.endswith("$$"):
                math = False
            continue
        if s.startswith("$$") and not (len(s) > 3 and s.endswith("$$")):
            math = True
            continue
        if re.match(r":::\s*(chart|svg|cover)\b", s):
            div_raw = 1
            continue
        if s.startswith(":::") or s.startswith("$$") or s.endswith("$$") or not s or s.startswith("[^") or s == "---" \
                or s.startswith("---pagebreak") or s == "{{toc}}" or re.fullmatch(r"\|?[\s:|-]+\|?", s):
            continue
        s = re.sub(r"^#+\s*", "", s)
        s = re.sub(r"\s*\{#[^}]*\}$", "", s)
        s = re.sub(r"^(>\s*)+", "", s)
        s = re.sub(r"^([-*+]|\d+[.)])\s+(\[[ xX]\]\s+)?", "", s)
        cells = [c for c in s.strip("|").split("|")] if s.startswith("|") or s.endswith("|") else [s]
        for c in cells:
            c = re.sub(r"\$[^$]+\$", "\x00", c)            # math: its glyphs come in another order
            c = re.sub(r"\[\^[^\]]+\]", "\x00", c)          # a footnote mark
            c = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", c)  # links: their text
            c = re.sub(r"<(https?://[^>]+)>", r"\1", c)
            c = re.sub(r"\\(.)", r"\1", c)
            for mark in ("**", "==", "~~", "`"):
                c = c.replace(mark, "")
            c = re.sub(r"(?<![\w*])\*(?!\s)|(?<!\s)\*(?![\w*])", "", c)
            for frag in c.split("\x00"):
                frag = frag.strip()
                if len(squash(frag)) >= 2:
                    out.append(frag)
    return out


def recovered(result, frags, label):
    whole = squash("".join(w for (_, w, _) in result["text"]))
    cjk = latin = 0
    for f in frags:
        t = squash(f)
        check(t in whole, f"{label}: the text {f!r} is recovered through ToUnicode")
        cjk += sum(1 for ch in t if ord(ch) >= 0x2E80)
        latin += sum(1 for ch in t if ord(ch) < 0x2E80)
    return len(frags), cjk, latin


BILINGUAL = """---
title: 文本还原 Text recovery
---

# 中英混排 Mixed text

中文段落，标点“引号”与（括号）、顿号、分号；问号？感叹号！Latin words between them, then 汉字 again: 第 42 页，PDF 1.7 版本。

The quick brown fox jumps over the lazy dog: **bold**, *italic*, `code span`, ==highlight== and ~~strike~~ all come back as text.

一段很长的中文用来测试自动换行与两端对齐：排版引擎会把多出来的空间平均分到汉字之间，但是复制出来的文字仍然连续完整，不会多出任何空格或者丢失任何一个字。

- 列表项一 List item one
- 列表项二 List item two

| 列 A Column | 列 B |
|--|--|
| 单元格 cell | 数字 3.14 |

> 引用 A quote with 中文 inside.
"""


def cli_e2e(binary, showcase, work):
    binary = os.path.abspath(binary)
    work = os.path.abspath(work)
    os.makedirs(work, exist_ok=True)
    md = os.path.abspath(showcase)
    out = os.path.join(work, "showcase.pdf")
    env = dict(os.environ)
    env.pop("SOURCE_DATE_EPOCH", None)
    # version, help, self-test
    p = run([binary, "--version"])
    check(p.returncode == 0 and p.stdout.decode().strip() == "acuens-press 1.1.0", "--version")
    check(run([binary, "--help"]).returncode == 0, "--help")
    p = run([binary, "--selftest"])
    check(p.returncode == 0, f"--selftest: {p.stdout.decode('utf-8', 'replace')} {p.stderr.decode('utf-8', 'replace')}")
    # a bad command line: exit code 2, every command
    bad = [[], ["bogus"], ["--bogus"], ["build"], ["build", md], ["build", md, "-o"], ["build", md, "-o", out, "--bogus"],
           ["build", md, "-o", out, "--theme", "neon"], ["build", md, "-o", out, "--dpi", "72"], ["render", md],
           ["render", md, "-o", work, "--dpi", "5"], ["render", md, "-o", work, "--bogus"], ["render", md, "-o", work, "--pages", "x"],
           ["render", md, "-o", work, "--json"], ["inspect"], ["inspect", md, "--bogus"], ["inspect", md, "-o", out],
           ["inspect", md, "--deterministic"], ["--bench", "--bogus"], ["--version", "x"], ["--selftest", "x"], ["build", md, md, "-o", out]]
    for args in bad:
        p = run([binary] + args)
        check(p.returncode == 2, f"{args}: exit code {p.returncode}, not 2")
    p = run([binary, "build", os.path.join(work, "no such book.md"), "-o", out])
    check(p.returncode == 1 and b"cannot read" in p.stderr, f"a missing book: exit code {p.returncode}, not 1")
    big = os.path.join(work, "big.md")  # 256 MiB and a byte: a sparse file where the system has them, made in milliseconds
    with open(big, "wb") as f:
        f.seek(256 << 20)
        f.write(b"x")
    p = run([binary, "build", big, "-o", out])
    os.remove(big)
    check(p.returncode == 1 and b"the book is larger than 256 MB" in p.stderr, f"a book over 256 MB: {p.stderr.decode('utf-8', 'replace').strip()}")
    # the showcase, as JSON
    p = run([binary, "build", md, "-o", out, "--deterministic", "--json"], env=env)
    check(p.returncode == 0, f"build the showcase: {p.stderr.decode('utf-8', 'replace')}")
    j = json.loads(p.stdout.decode("utf-8"))
    for k in ("schema", "version", "pages", "bytes", "fonts", "toc", "warnings", "build_ms"):
        check(k in j, f"--json: {k}")
    check(j["schema"] == "acuens-press/1" and j["version"] == "1.1.0", "--json: schema and version")
    check(j["bytes"] == os.path.getsize(out) and j["pages"] >= 8, "--json: bytes and pages")
    check(isinstance(j["build_ms"], (int, float)) and j["build_ms"] >= 0, "--json: build_ms")
    body = j["fonts"][0]
    check(body["role"] == "body" and body["subset_bytes"] > 0 and body["glyphs"] > 1, "--json: the body font and its subset")
    r = audit_pdf(out)
    check(len(r["pages"]) == j["pages"], "the PDF has the pages --json reports")
    check(r["tr2"] > 0, f"font_synthesis unset: the synthetic bold of R1 - R3 kept ({r['tr2']} times 2 Tr)")
    n, cjk, latin = recovered(r, md_fragments(open(md, encoding="utf-8").read()), "showcase")
    print(f"pdf_audit cli: showcase: {n} fragments of text ({cjk} CJK and {latin} Latin characters) recovered 100 %")
    # font subset gate: a 15 MB CJK font embedded under 250 KB
    big = [f for f in j["fonts"] if f["original_bytes"] > 15_000_000]
    for f in big:
        check(f["embedded_bytes"] < 250_000, f"{f['family']}: {f['embedded_bytes']} B embedded, the gate is 250 KB")
        print(f"pdf_audit cli: {f['family']}: {f['original_bytes']} B font -> {f['subset_bytes']} B subset ({f['glyphs']} glyphs), "
              f"{f['embedded_bytes']} B embedded ({100.0 * f['embedded_bytes'] / f['original_bytes']:.2f} %)")
    # outlines and links
    titles = [(e["level"], e["title"]) for e in j["toc"]]
    check([(lv, t) for (lv, t, _) in r["outlines"]] == [(lv, t) for (lv, t) in titles if lv <= 3], "outlines follow the headings")
    check(r["links"] >= len(j["toc"]) + 1, "links: the contents and the URIs")
    # determinism
    out2 = os.path.join(work, "showcase-2.pdf")
    check(run([binary, "build", md, "-o", out2, "--deterministic"], env=env).returncode == 0, "build again")
    a, b = open(out, "rb").read(), open(out2, "rb").read()
    check(a == b, "--deterministic: the same bytes twice")
    env2 = dict(env, SOURCE_DATE_EPOCH="1765670400")
    out3, out4 = os.path.join(work, "showcase-3.pdf"), os.path.join(work, "showcase-4.pdf")
    for o in (out3, out4):
        check(run([binary, "build", md, "-o", o, "--deterministic"], env=env2).returncode == 0, "build with SOURCE_DATE_EPOCH")
    c3 = open(out3, "rb").read()
    check(c3 == open(out4, "rb").read() and b"/CreationDate (D:20251214000000Z)" in c3, "SOURCE_DATE_EPOCH: dated, still the same bytes")
    print(f"pdf_audit cli: --deterministic: SHA-256 {hashlib.sha256(a).hexdigest()} twice; SOURCE_DATE_EPOCH dated and stable")
    # text recovery on a bilingual page of its own
    bil = os.path.join(work, "bilingual.md")
    open(bil, "w", encoding="utf-8").write(BILINGUAL)
    check(run([binary, "build", bil, "-o", bil + ".pdf", "--deterministic"]).returncode == 0, "build the bilingual page")
    rb = audit_pdf(bil + ".pdf", quiet=True)
    n2, cjk2, latin2 = recovered(rb, md_fragments(BILINGUAL), "bilingual")
    print(f"pdf_audit cli: bilingual page: {n2} fragments ({cjk2} CJK, {latin2} Latin characters) recovered 100 %")
    # Chinese paths
    cdir = os.path.join(work, "中文 目录")
    os.makedirs(cdir, exist_ok=True)
    cmd_ = os.path.join(cdir, "样书.md")
    shutil.copyfile(md, cmd_)
    cpdf = os.path.join(cdir, "输出 文件.pdf")
    p = run([binary, "build", cmd_, "-o", cpdf])
    check(p.returncode == 0 and os.path.getsize(cpdf) > 1000, f"a Chinese path: {p.stderr.decode('utf-8', 'replace')}")
    audit_pdf(cpdf, quiet=True)
    pngdir = os.path.join(cdir, "页面")
    p = run([binary, "render", cmd_, "-o", pngdir, "--dpi", "72", "--pages", "1-2"])
    check(p.returncode == 0, "render into a Chinese folder")
    for k in (1, 2):
        w, h = png_info(os.path.join(pngdir, "page-%03d.png" % k))
        check((w, h) == (595, 841), f"page {k} at 72 dpi is 595 x 841, A4 (595.28 x 841.89 pt) rounded down ({w} x {h})")
    print("pdf_audit cli: Chinese file and folder names: build and render (595 x 841 PNG at 72 dpi: every pixel inside the page)")
    # inspect
    p = run([binary, "inspect", md, "--json"])
    check(p.returncode == 0, "inspect --json")
    ji = json.loads(p.stdout.decode("utf-8"))
    check(ji["schema"] == "acuens-press/1" and ji["pages"] == j["pages"] and len(ji["toc"]) == len(j["toc"]), "inspect: pages and contents")
    print(f"pdf_audit cli: {len(bad)} bad command lines exit 2, a missing book exits 1; --json and inspect; {checks} checks PASS")


def png_pixels(path):
    """a PNG's pixels (8-bit RGB or RGBA, its five filters undone): width, height, channels, rows"""
    w, h = png_info(path)
    b = open(path, "rb").read()
    p, idat, ctype = 8, b"", 2
    while p < len(b):
        n, kind = struct.unpack(">I4s", b[p:p + 8])
        if kind == b"IHDR":
            ctype = b[p + 17]
        elif kind == b"IDAT":
            idat += b[p + 8:p + 8 + n]
        p += 12 + n
    ch = {2: 3, 6: 4}[ctype]
    raw, stride, rows, prev, i = zlib.decompress(idat), w * ch, [], bytearray(w * ch), 0
    for _ in range(h):
        f, line = raw[i], bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - ch] if x >= ch else 0
            up = prev[x]
            c = prev[x - ch] if x >= ch else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + up) & 255
            elif f == 3:
                line[x] = (line[x] + ((a + up) >> 1)) & 255
            elif f == 4:
                pa, pb, pc = abs(up - c), abs(a - c), abs(a + up - 2 * c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else up if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return w, h, ch, rows


def design_e2e(binary, md, work):
    """R3: the design system's sample book with the system's fonts: no message of a defect, the axial shadings
    painted, the banner's H1 in the outline, toc_depth, the text recovered, determinism, the cover's gradient in pixels"""
    binary, work, md = os.path.abspath(binary), os.path.abspath(work), os.path.abspath(md)
    os.makedirs(work, exist_ok=True)
    out = os.path.join(work, "design.pdf")
    p = run([binary, "build", md, "-o", out, "--deterministic", "--json"])
    check(p.returncode == 0, f"build the design sample: {p.stderr.decode('utf-8', 'replace')}")
    j = json.loads(p.stdout.decode("utf-8"))
    msgs = [w if isinstance(w, str) else json.dumps(w, ensure_ascii=False) for w in j["warnings"]]
    for m in msgs:
        check(not any(k in m for k in ("U+1D4", "math:", "svg:", "chart:", "cover:", "unknown container", "frontmatter")),
              f"design: no message of a defect: {m}")
    r = audit_pdf(out)
    check(r["shadings"] >= 3 and r["shaded"] >= 3, f"design: native axial shadings painted (cover, banner, card head): {r['shadings']}")
    outl = [(lv, t) for (lv, t, _) in r["outlines"]]
    check((1, "第 1 章 · 期权的本质") in outl, "design: the banner's # title is an H1 of the outline")
    check(not any(t.startswith("1.2.1") for (_, t) in outl) and len(outl) == 4, f"design: toc_depth: 2 ({outl})")
    whole = squash("".join(w for (_, w, _) in r["text"]))
    for frag in ("CHAPTER 01", "期权实战手册：从定价到对冲的完整路线图", "可复现的代码", "Call & Put <payoff>", "Deribit 账户", "US Equity",
                 "Call", "Put", "|S-K|", "a|b", "P&L (USD)", "K=100", "本章你将掌握：", "Acuens Press", "examples/design.md"):
        check(squash(frag) in whole, f"design: the text {frag!r} recovered")
    out2 = os.path.join(work, "design-2.pdf")
    check(run([binary, "build", md, "-o", out2, "--deterministic"]).returncode == 0, "design: build again")
    a = open(out, "rb").read()
    check(a == open(out2, "rb").read(), "design: --deterministic: the same bytes twice")
    pngdir = os.path.join(work, "design-png")
    check(run([binary, "render", md, "-o", pngdir, "--dpi", "36", "--pages", "1"]).returncode == 0, "design: render the cover")
    w, h, ch, rows = png_pixels(os.path.join(pngdir, "page-001.png"))
    tl, br = rows[1][ch:ch + 3], rows[h - 2][(w - 2) * ch:(w - 2) * ch + 3]
    check(all(abs(x - y) <= 4 for x, y in zip(tl, (0x0D, 0x1B, 0x2A))) and all(abs(x - y) <= 4 for x, y in zip(br, (0x10, 0x2A, 0x3A))),
          f"design: the cover's gradient in pixels: #0D1B2A at the top left {tuple(tl)}, #102A3A at the bottom right {tuple(br)}")
    print(f"pdf_audit design: {len(r['pages'])} pages, {r['shadings']} axial shadings painted, outline {len(outl)} entries, "
          f"{len(msgs)} messages, SHA-256 {hashlib.sha256(a).hexdigest()[:16]} twice, the cover's gradient end to end in pixels")


def editorial_e2e(binary, md, work):
    """R4: the editorial sample with the system's fonts: font_synthesis: none (not one 2 Tr), density: compact with font_size,
    line_height and four margins (fewer pages than the same book without them), the contents' page headed "目录", {.notoc}
    out of the outline, %%EOF and a balanced page tree (audit_pdf), determinism, the cover in pixels"""
    binary, work, md = os.path.abspath(binary), os.path.abspath(work), os.path.abspath(md)
    os.makedirs(work, exist_ok=True)
    out = os.path.join(work, "editorial.pdf")
    p = run([binary, "build", md, "-o", out, "--deterministic", "--json"])
    check(p.returncode == 0, f"build the editorial sample: {p.stderr.decode('utf-8', 'replace')}")
    j = json.loads(p.stdout.decode("utf-8"))
    msgs = [w if isinstance(w, str) else json.dumps(w, ensure_ascii=False) for w in j["warnings"]]
    for m in msgs:
        check(not any(k in m for k in ("frontmatter", "font_synthesis", "density", "margin", "font_size", "line_height", "cover:", "svg:",
                                       "unknown container", "math:")), f"editorial: no message of a defect: {m}")
    r = audit_pdf(out)
    check(r["tr"] == 0 and r["tr2"] == 0, f"editorial: font_synthesis: none: not one Tr operator ({r['tr2']} times 2 Tr)")
    outl = [t for (_, t, _) in r["outlines"]]
    check(not any(k in t for t in outl for k in ("notoc", "不入目录", "信任反转")) and len(outl) == len(j["toc"]) == 5,
          f"editorial: {{.notoc}} out of the outline ({outl})")
    # the contents' page: "目录" in its running header, never the preface's title
    toc_page = next((i for i, (_, whole, _) in enumerate(r["text"]) if squash("点击任意章节") in squash(whole)), -1)
    check(toc_page >= 0, "editorial: the contents' subtitle recovered")
    runs = r["text"][toc_page][2]
    head = "".join(s for (x, y, s) in runs if y < 45)
    check("目录" in head and "前言" not in head, f"editorial: the contents' page headed 目录, not the preface ({head!r})")
    whole = squash("".join(w for (_, w, _) in r["text"]))
    for frag in ("图 1-1", "四层架构", "BASH / SHELL", "第 1 章 · 四层零月租", "B 轨 · 已上线"):
        check(squash(frag) in whole, f"editorial: the text {frag!r} recovered")
    check(squash("图 1 图 1-1") not in whole and squash("图 1  图") not in whole, "editorial: a figure's own number, no second one before it")
    # a longer book (its chapter six times over), with the R4 measures and without them: fewer pages
    src = open(md, encoding="utf-8").read()
    a, b = src.index("## 1.1"), src.index("# 附录")
    longer = src[:b] + src[a:b] * 5 + src[b:]
    pages = []
    for name, text in (("long", longer), ("long-plain", "\n".join(l for l in longer.splitlines()
                                                                    if not re.match(r"(density|font_size|line_height|margin):", l)) + "\n")):
        f = os.path.join(work, f"editorial-{name}.md")
        open(f, "w", encoding="utf-8").write(text)
        p = run([binary, "build", f, "-o", f + ".pdf", "--deterministic", "--json"])
        check(p.returncode == 0, f"editorial: build the {name} book")
        pages.append(json.loads(p.stdout.decode("utf-8"))["pages"])
    jp = {"pages": pages[1]}
    check(pages[0] < pages[1], f"editorial: density: compact, font_size, line_height and four margins: {pages[0]} pages against {pages[1]}")
    out2 = os.path.join(work, "editorial-2.pdf")
    check(run([binary, "build", md, "-o", out2, "--deterministic"]).returncode == 0, "editorial: build again")
    a = open(out, "rb").read()
    check(a == open(out2, "rb").read(), "editorial: --deterministic: the same bytes twice")
    pngdir = os.path.join(work, "editorial-png")
    check(run([binary, "render", md, "-o", pngdir, "--dpi", "36", "--pages", "1-2"]).returncode == 0, "editorial: render the cover and the contents")
    w, h, ch, rows = png_pixels(os.path.join(pngdir, "page-001.png"))
    check(w > 0 and h > 0, "editorial: the cover in pixels")
    print(f"pdf_audit editorial: {len(r['pages'])} pages; its chapter six times: {pages[0]} pages, {jp['pages']} without density and the "
          f"measures; 0 of 2 Tr, %%EOF, "
          f"outline {len(outl)} entries ({{.notoc}} left out), the contents headed 目录, {len(msgs)} messages, "
          f"SHA-256 {hashlib.sha256(a).hexdigest()[:16]} twice")


EMOJI = ["\U0001F9ED", "\U0001F4A1", "\U0001F4CA", "\u26A0\uFE0F", "\u270D\uFE0F", "\U0001F535", "\U0001F7E2", "\U0001F4D0"]


def actual_texts(path):
    """the /ActualText of a PDF's spans, in order, and the fill colours set inside them (its contents inflated)"""
    data = open(path, "rb").read()
    texts, colours = [], set()
    for m in re.finditer(rb"stream\r?\n", data):
        e = data.find(b"endstream", m.end())
        try:
            s = zlib.decompress(data[m.end():e])
        except zlib.error:
            continue
        for sp in re.finditer(rb"/Span << /ActualText <FEFF([0-9A-F]*)> >> BDC\n(.*?)EMC\n", s, re.S):
            texts.append(bytes.fromhex(sp.group(1).decode("ascii")).decode("utf-16-be"))
            colours.update(re.findall(rb"([\d.]+ [\d.]+ [\d.]+) rg\n", sp.group(2)))
    return texts, colours


def css_code(css):
    """the parts of a sheet that are selectors and declarations: its strings and url()s (R6: background-image's file
    names, ".png") left out, so that no class is read or renamed in them"""
    return re.split(r"(url\([^)]*\)|\"[^\"]*\"|'[^']*')", css)


def rename_classes(css, md, names):
    """every class of the sheet renamed (names: old -> new) in the sheet and where the book names classes: its ::: lines,
    its {...} attributes and its drawings' class="..." (the text, its code spans included, left as it is)"""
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


def stylesheet_e2e(binary, md, work):
    """R5: the print CSS sample (style: print-css.css) with the system's fonts: the sheet read without one message, its
    gradients as native shadings (R6: radial ones too, and the rest of print CSS in a second chapter), the margin boxes' page
    numbers and the named pages' headers, the colour emoji as layers or (R6) COLR version 1 forms in
    /ActualText spans (Windows: Segoe UI Emoji, 0 missing glyphs), every class renamed to the same bytes, determinism, the
    SHA-256 printed (the same with GCC and Clang)"""
    binary, work, md = os.path.abspath(binary), os.path.abspath(work), os.path.abspath(md)
    os.makedirs(work, exist_ok=True)
    out = os.path.join(work, "print-css.pdf")
    p = run([binary, "build", md, "-o", out, "--deterministic", "--json"])
    check(p.returncode == 0, f"build the print CSS sample: {p.stderr.decode('utf-8', 'replace')}")
    j = json.loads(p.stdout.decode("utf-8"))
    msgs = [w if isinstance(w, str) else json.dumps(w, ensure_ascii=False) for w in j["warnings"]]
    seguiemj = sys.platform == "win32" and os.path.isfile(os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts", "seguiemj.ttf"))
    for m in msgs:
        check(not any(k in m for k in ("css:", "style sheet", "svg:", "frontmatter")), f"print CSS: no message of the sheet or the drawing: {m}")
        check(not (seguiemj and "no font has" in m), f"print CSS: every glyph found, the emoji in Segoe UI Emoji: {m}")
    r = audit_pdf(out)
    check(r["shaded"] >= 6, f"print CSS: the sheet's and the drawing's gradients as native shadings ({r['shaded']})")
    pages = ["".join(s for (_, _, s) in runs) for (_, _, runs) in r["text"]]
    n = len(pages)
    check(n >= 3 and all(squash(f"{i + 1} / {n}") in squash(pages[i]) for i in range(1, n)), f"print CSS: counter(page) / counter(pages) in the footer ({n} pages)")
    check("ACUENS" not in squash(pages[0]) or "PrintCSS" not in squash(pages[0]), "print CSS: the cover's page without margin boxes")
    check(any("第1章·标准CSS" in squash(t) for t in pages[1:]), "print CSS: page: ch1: its named page's header")
    # R6: the second chapter: radial-gradient() (circle, ellipse) and <radialGradient> as radial shadings, its own named page
    check(r["radials"] >= 3, f"print CSS: radial-gradient() and <radialGradient> as radial shadings ({r['radials']})")
    check(any("第2章·完整的印刷CSS" in squash(t) for t in pages[2:]), "print CSS: page: ch2: its named page's header")
    check(any("盖章" in squash(t) and "z-index:10" in squash(t) for t in pages[2:]), "print CSS: the positioned elements' text on the page")
    # R7: the third chapter: its named page, a pass's shadow under a soft mask, contents rows that are links to its anchors
    check(any("第3章·商业排版" in squash(t) for t in pages[3:]), "print CSS: page: ch3: its named page's header")
    raw = open(out, "rb").read()
    links = raw.count(b"/Subtype /Link")
    check(links >= 4 and raw.count(b"/Dest [") >= 4, f"print CSS: ::: a href=#id rows and [text](#ch3){{.back}} as /Link annotations to their anchors ({links})")
    check(r["masks"] >= 1 and b"/S /Luminosity" in raw, "print CSS: the pass's blurred shadow and the fades under soft masks")
    emoji = ""
    if seguiemj:
        texts, colours = actual_texts(out)
        missing = [e for e in EMOJI if e not in texts]
        check(not missing, f"print CSS: the emoji copied back through /ActualText, U+FE0F with them ({missing} missing)")
        # R6: Windows 11's Segoe UI Emoji is COLR version 1: each emoji a form of its paint, radial shadings among them
        check(len(colours) >= 6 or (r["forms"] >= len(EMOJI) and r["radials"] > 0),
              f"print CSS: the emoji in their palette's colours ({len(colours)} rg colours) or as COLR version 1 forms ({r['forms']} forms, "
              f"{r['radials']} radial shadings)")
        emoji = (f", {len(EMOJI)} colour emoji in Segoe UI Emoji ({len(texts)} spans, " +
                 (f"{r['forms']} COLR version 1 forms, {r['radials']} radial shadings, {r['masks']} soft masks)" if r["forms"] else f"{len(colours)} colours)"))
    # every class renamed: the same bytes
    css_path = os.path.join(os.path.dirname(md), "print-css.css")
    css_src, md_src = open(css_path, encoding="utf-8").read(), open(md, encoding="utf-8").read()
    code = "".join(part for i, part in enumerate(css_code(re.sub(r"/\*.*?\*/", "", css_src, flags=re.S))) if i % 2 == 0)
    classes = sorted(set(re.findall(r"\.([A-Za-z][\w-]*)", code)) - {"css"})
    names = {c: f"q{i}-z" for i, c in enumerate(classes)}
    css2, md2 = rename_classes(css_src, md_src, names)
    check(css2 != css_src and md2 != md_src, "print CSS: the classes renamed")
    d2 = os.path.join(work, "renamed")
    os.makedirs(d2, exist_ok=True)
    open(os.path.join(d2, "print-css.css"), "w", encoding="utf-8", newline="\n").write(css2)
    for u in re.findall(r"url\(\s*['\"]?([^'\")]+)", css_src):  # R6: the sheet's pictures beside it (background-image)
        src = os.path.join(os.path.dirname(md), u.strip())
        if os.path.isfile(src):
            shutil.copyfile(src, os.path.join(d2, os.path.basename(u.strip())))
    open(os.path.join(d2, "print-css.md"), "w", encoding="utf-8", newline="\n").write(md2)
    out_r = os.path.join(work, "print-css-renamed.pdf")
    check(run([binary, "build", os.path.join(d2, "print-css.md"), "-o", out_r, "--deterministic"]).returncode == 0, "print CSS: build the renamed book")
    a = open(out, "rb").read()
    check(a == open(out_r, "rb").read(), f"print CSS: {len(classes)} classes renamed ({classes[0]} -> {names[classes[0]]} ...): the same bytes")
    out2 = os.path.join(work, "print-css-2.pdf")
    check(run([binary, "build", md, "-o", out2, "--deterministic"]).returncode == 0, "print CSS: build again")
    check(a == open(out2, "rb").read(), "print CSS: --deterministic: the same bytes twice")
    pngdir = os.path.join(work, "print-css-png")
    check(run([binary, "render", md, "-o", pngdir, "--dpi", "36", "--pages", "1-2"]).returncode == 0, "print CSS: render the cover")
    w, h, ch, rows = png_pixels(os.path.join(pngdir, "page-001.png"))
    check(w > 0 and h > 0, "print CSS: the cover in pixels")
    print(f"pdf_audit print-css: {n} pages, 0 messages of the sheet, {r['shaded']} shadings painted ({r['radials']} radial), the margin boxes and the named pages{emoji}; "
          f"{len(classes)} classes renamed: the same bytes; SHA-256 {hashlib.sha256(a).hexdigest()} twice")


def print_font(binary):
    """the body font the CLI chooses on this system (for the seam test)"""
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        md = os.path.join(d, "f.md")
        open(md, "w").write("x\n")
        p = run([binary, "inspect", md, "--json"])
        if p.returncode == 0:
            fonts = json.loads(p.stdout.decode("utf-8"))["fonts"]
            if fonts and fonts[0]["path"]:
                print(fonts[0]["path"])


if __name__ == "__main__":
    main()
