/*
 * test_epub.h - 1.1's tests, included by test_press.c after test_r7.h: the EPUB 3.3 writer (apress_epub.c). The OCF
 * container read back by a walker of its own (local headers, every entry inflated by apress_inflate, its CRC-32), the
 * package, the chapters (a level-1 heading, ::: section, a page break, ::: banner), links across chapters, XML ids, ::: a,
 * footnotes, code, tables, charts and TeX as SVG, the book's SVG made XML, covers, embedded font subsets, privacy,
 * determinism; the fuzzers and the scale test build EPUBs too (test_press.c).
 */

/* ---------------------------------------------------------------- helpers */

typedef struct te_file {
    char name[128];
    char *p;                   /* inflated, NUL after it */
    size_t n;
    int method;
} te_file;
typedef struct te_zip {
    te_file f[600];
    int n;
} te_zip;

static uint32_t te_u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t te_u32(const uint8_t *p) { return te_u16(p) | te_u16(p + 2) << 16; }

static void te_free(te_zip *z) {
    int i;
    for (i = 0; i < z->n; i++) free(z->f[i].p);
    z->n = 0;
}

/* the entries walked by their local headers, each inflated and its CRC-32 checked: their number, -1 when malformed */
static int te_unzip(const uint8_t *z, size_t n, te_zip *o) {
    size_t at = 0;
    te_free(o); /* (what it held before: freed) */
    while (at + 30 <= n && te_u32(z + at) == 0x04034B50u) {
        unsigned method = te_u16(z + at + 8), flags = te_u16(z + at + 6);
        uint32_t crc = te_u32(z + at + 14);
        size_t cs = te_u32(z + at + 18), us = te_u32(z + at + 22), nl = te_u16(z + at + 26), xl = te_u16(z + at + 28), used = 0;
        te_file *f;
        apress_buf b;
        if (o->n >= 600 || nl >= sizeof f->name || (flags & 8) || at + 30 + nl + xl + cs > n) return -1;
        f = &o->f[o->n];
        memcpy(f->name, z + at + 30, nl);
        f->name[nl] = 0;
        f->method = (int)method;
        memset(&b, 0, sizeof b);
        if (method == 0) apress_buf_put(&b, z + at + 30 + nl + xl, cs);
        else if (method != 8 || apress_inflate(z + at + 30 + nl + xl, cs, &b, us, &used)) {
            apress_buf_free(&b);
            return -1;
        }
        if (b.n != us || apress_crc32(0, b.p, b.n) != crc) {
            apress_buf_free(&b);
            return -1;
        }
        apress_buf_byte(&b, 0);
        f->p = (char *)b.p, f->n = us;
        o->n++;
        at += 30 + nl + xl + cs;
    }
    return at + 4 <= n && te_u32(z + at) == 0x02014B50u ? o->n : -1; /* the central directory after the last */
}

static const te_file *te_get(const te_zip *z, const char *name) {
    int i;
    for (i = 0; i < z->n; i++)
        if (!strcmp(z->f[i].name, name)) return &z->f[i];
    return NULL;
}

/* 1 when entry name holds s */
static int te_has(const te_zip *z, const char *name, const char *s) {
    const te_file *f = te_get(z, name);
    return f && f->p && strstr(f->p, s) != NULL;
}

/* the entries whose name starts with prefix */
static int te_count(const te_zip *z, const char *prefix) {
    int i, n = 0;
    for (i = 0; i < z->n; i++) n += !strncmp(z->f[i].name, prefix, strlen(prefix));
    return n;
}

/* the EPUB of a book (opts may be NULL), its entries read back and the engine's own check of it (the same number of entries);
 * its bytes in *raw when asked (free them) */
static int te_epub(apress_doc *d, const apress_epub_opts *eo, te_zip *z, uint8_t **raw, size_t *nraw) {
    uint8_t *p = NULL;
    size_t n = 0;
    char why[300];
    int k, c;
    te_free(z);
    if (!d || apress_build_epub(d, eo, &p, &n)) return -1;
    k = te_unzip(p, n, z);
    c = apress_epub_check(p, n, why, sizeof why);
    CHECK(k > 0 && c == k, "EPUB: the local headers (%d entries) and the central directory (%d: %s) agree", k, c, why);
    if (raw) *raw = p, *nraw = n;
    else free(p);
    return k;
}

/* 1 when s is in the n bytes at p */
static int te_find(const char *p, size_t n, const char *s) {
    size_t k = strlen(s), i;
    for (i = 0; i + k <= n; i++)
        if (!memcmp(p + i, s, k)) return 1;
    return 0;
}

/* 1 when every id, href and src value of the entry is free of CJK and fullwidth punctuation (U+3000 - U+303F, U+FF00 -), of
 * "--" and of a '-' at its end (HF-3) */
static int te_ids_clean(const te_zip *z, const char *name) {
    static const char *const at[3] = {" id=\"", " href=\"", " src=\""};
    const te_file *f = te_get(z, name);
    int k;
    if (!f || !f->p) return 0;
    for (k = 0; k < 3; k++) {
        const char *v = f->p, *e;
        while ((v = strstr(v, at[k])) != NULL) {
            for (v += strlen(at[k]), e = v; *e && *e != '"'; e++) {
                const unsigned char *u = (const unsigned char *)e;
                if ((u[0] == 0xE3 && u[1] == 0x80) || (u[0] == 0xEF && u[1] >= 0xBC) || (e[0] == '-' && (e[1] == '-' || e[1] == '"'))) return 0;
            }
            v = e;
        }
    }
    return 1;
}

static apress_doc *te_open(const char *md) {
    char err[200];
    apress_doc *d = open_md(md, strlen(md), err, sizeof err);
    CHECK(d != NULL, "EPUB: the book opens (%s)", d ? "" : err);
    return d;
}

/* ---------------------------------------------------------------- the container */

static void test_epub_ocf(void) {
    static const char md[] = "---\ntitle: OCF Test\nauthor: Acuens\nlang: en\ndate: 2026-12-15\n---\n\n# One\n\nWords & <more> words \"quoted\".\n";
    static const char *const need[] = {"META-INF/container.xml", "OEBPS/content.opf", "OEBPS/nav.xhtml", "OEBPS/toc.ncx", "OEBPS/styles/book.css",
                                       "OEBPS/text/ch001.xhtml"};
    apress_doc *d = te_open(md);
    te_zip *z = (te_zip *)calloc(1, sizeof *z);
    uint8_t *a = NULL, *b = NULL;
    size_t na = 0, nb = 0;
    int i, k, ok = 1;
    if (!z) return;
    k = te_epub(d, NULL, z, &a, &na);
    CHECK(k >= 7 && a && !memcmp(a, "PK\x03\x04", 4) && te_u16(a + 8) == 0 && te_u16(a + 6) == 0 && te_u16(a + 26) == 8 && te_u16(a + 28) == 0 &&
              !memcmp(a + 30, "mimetype", 8) && !memcmp(a + 38, "application/epub+zip", 20) && te_u32(a + 18) == 20 && te_u32(a + 22) == 20,
          "OCF: entry #0 the mimetype: stored, no flags, no extra field, 20 bytes of application/epub+zip at offset 38");
    CHECK(k > 0 && !strcmp(z->f[0].name, "mimetype") && z->f[0].method == 0, "OCF: the mimetype the first entry, stored");
    for (i = 1; i < k; i++) ok &= z->f[i].method == 8 || (z->f[i].method == 0 && strstr(z->f[i].name, "images/"));
    CHECK(ok, "OCF: every other entry deflated (pictures stored), every one inflated by apress_inflate to its size and CRC-32");
    for (i = 0; i < (int)(sizeof need / sizeof need[0]); i++) CHECK(te_get(z, need[i]) != NULL, "OCF: %s", need[i]);
    CHECK(a && te_u16(a + 6 + 30 + 8 + 20) == 0x0800 && te_u16(a + 12 + 30 + 8 + 20) == 0x5C21 && te_u16(a + 10 + 30 + 8 + 20) == 0,
          "OCF: UTF-8 names (flag 0x0800), the fixed time 2026-01-01 00:00 when deterministic");
    CHECK(te_has(z, "META-INF/container.xml", "full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\""), "OCF: container.xml's rootfile");
    CHECK(te_has(z, "OEBPS/content.opf", "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"pub-id\"") &&
              te_has(z, "OEBPS/content.opf", "<dc:identifier id=\"pub-id\">urn:acuens:press:") && te_has(z, "OEBPS/content.opf", "<dc:title>OCF Test</dc:title>") &&
              te_has(z, "OEBPS/content.opf", "<dc:language>en</dc:language>") && te_has(z, "OEBPS/content.opf", "<dc:date>2026-12-15</dc:date>") &&
              te_has(z, "OEBPS/content.opf", "<meta property=\"dcterms:modified\">2026-01-01T00:00:00Z</meta>") &&
              te_has(z, "OEBPS/content.opf", "properties=\"nav\"") && te_has(z, "OEBPS/content.opf", "<spine toc=\"ncx\">"),
          "OPF: version 3.0, dc:identifier (urn:acuens:press:), title, language, date, dcterms:modified, nav, spine toc=ncx");
    CHECK(te_has(z, "OEBPS/text/ch001.xhtml", "Words &amp; &lt;more&gt; words \"quoted\".") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" xml:lang=\"en\""),
          "XHTML: the text escaped, the document's namespaces and language");
    CHECK(te_has(z, "OEBPS/toc.ncx", "<meta name=\"dtb:uid\" content=\"urn:acuens:press:") && te_has(z, "OEBPS/toc.ncx", "playOrder=\"1\""),
          "NCX: dtb:uid, playOrder");
    k = te_epub(d, NULL, z, &b, &nb);
    CHECK(k > 0 && na == nb && !memcmp(a, b, na), "determinism: two EPUBs of the book, the same bytes");
    free(b);
    b = NULL;
    if (d) { /* a timestamp of its own: its date, everywhere */
        apress_epub_opts eo;
        memset(&eo, 0, sizeof eo);
        eo.identifier = "urn:isbn:9780000000002", eo.publisher = "P & Co", eo.rights = "CC BY 4.0";
        d->opt.timestamp = 1765843200; /* 2025-12-16T00:00:00Z */
        k = te_epub(d, &eo, z, &b, &nb);
        CHECK(k > 0 && te_has(z, "OEBPS/content.opf", "dcterms:modified\">2025-12-16T00:00:00Z<") &&
                  te_has(z, "OEBPS/content.opf", "<dc:identifier id=\"pub-id\">urn:isbn:9780000000002</dc:identifier>") &&
                  te_has(z, "OEBPS/content.opf", "<dc:publisher>P &amp; Co</dc:publisher>") && te_has(z, "OEBPS/content.opf", "<dc:rights>CC BY 4.0</dc:rights>") &&
                  te_has(z, "OEBPS/toc.ncx", "content=\"urn:isbn:9780000000002\"") && b && te_u16(b + 12 + 30 + 8 + 20) == (45u << 9 | 12u << 5 | 16u),
              "a timestamp: dcterms:modified and the ZIP dates; identifier, publisher and rights as given (and dtb:uid)");
        d->opt.timestamp = 0;
    }
    free(a);
    free(b);
    te_free(z);
    apress_close(d);
    /* the frontmatter's metadata and an empty book */
    d = te_open("---\ntitle: Meta\nidentifier: urn:uuid:0f0e0d0c-0b0a-0908-0706-050403020100\npublisher: Acuens\nrights: All rights\n"
                "description: A <short> book\nlang: zh-CN\n---\n\nx\n");
    CHECK(d && apress_warning_count(d) == 0, "frontmatter identifier: publisher: rights: description: no message");
    k = te_epub(d, NULL, z, NULL, NULL);
    CHECK(k > 0 && te_has(z, "OEBPS/content.opf", ">urn:uuid:0f0e0d0c-0b0a-0908-0706-050403020100<") && te_has(z, "OEBPS/content.opf", "<dc:publisher>Acuens<") &&
              te_has(z, "OEBPS/content.opf", "<dc:description>A &lt;short&gt; book<") && te_has(z, "OEBPS/content.opf", "<dc:language>zh-CN<"),
          "the frontmatter's identifier, publisher, rights, description, language");
    te_free(z);
    apress_close(d);
    d = te_open("");
    k = te_epub(d, NULL, z, NULL, NULL);
    CHECK(k > 0 && te_has(z, "OEBPS/content.opf", "<dc:title>Untitled</dc:title>") && te_has(z, "OEBPS/nav.xhtml", "<ol><li><a href=\"text/ch001.xhtml\">Untitled</a>") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<h1>Untitled</h1>"),
          "an empty book: a title (Untitled), one chapter, one entry in the contents: no empty list");
    te_free(z);
    apress_close(d);
    free(z);
    printf("epub ocf: the mimetype first, stored, at 38; every entry inflated and CRC-checked by its local header; the package, the NCX, "
           "deterministic bytes, a timestamp's dates, metadata\n");
}

/* ---------------------------------------------------------------- chapters, links, ids */

static void test_epub_chapters(void) {
    static const char md[] = "---\ntitle: Chapters\n---\n\n# Alpha {#alpha}\n\nSee [later](#sec1-1), [here](#alpha), [gone](#nope), [web](https://example.com) "
                             "and [file](notes.md).\n\n# Beta\n\n## Sub {#sec1-1}\n\nText.\n\n::: section .chap #sec2\n## In a section\n\nWords.\n:::\n\n"
                             "::: section\n:::\n\n\\pagebreak\n\nAfter a break.\n\n::: banner kicker=\"K\"\n# Banner heading\n:::\n\nThe end.\n";
    apress_doc *d = te_open(md);
    te_zip *z = (te_zip *)calloc(1, sizeof *z);
    int k;
    if (!z) return;
    k = te_epub(d, NULL, z, NULL, NULL);
    CHECK(k > 0 && te_count(z, "OEBPS/text/ch") == 5 && d->epub.chapters == 5,
          "chapters: a level-1 heading, ::: section, a page break, ::: banner each starts one; the empty section none (%d)", te_count(z, "OEBPS/text/ch"));
    CHECK(te_has(z, "OEBPS/text/ch001.xhtml", "<h1 id=\"alpha\">Alpha</h1>") && te_has(z, "OEBPS/text/ch002.xhtml", "<h1 id=\"beta\">Beta</h1>") &&
              te_has(z, "OEBPS/text/ch003.xhtml", "<section class=\"chap\" id=\"sec2\">") && te_has(z, "OEBPS/text/ch004.xhtml", "After a break.") &&
              te_has(z, "OEBPS/text/ch005.xhtml", "<header class=\"ap-banner\">") && te_has(z, "OEBPS/text/ch005.xhtml", "The end."),
          "chapters: each block in its chapter, in reading order");
    CHECK(te_has(z, "OEBPS/content.opf", "<itemref idref=\"ch001\"/>\n<itemref idref=\"ch002\"/>\n<itemref idref=\"ch003\"/>\n<itemref idref=\"ch004\"/>\n"
                                         "<itemref idref=\"ch005\"/>"),
          "the spine: ch001 to ch005 in order");
    CHECK(te_has(z, "OEBPS/text/ch001.xhtml", "<a href=\"ch002.xhtml#sec1-1\">later</a>") && te_has(z, "OEBPS/text/ch001.xhtml", "<a href=\"#alpha\">here</a>") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<span>gone</span>") && te_has(z, "OEBPS/text/ch001.xhtml", "<a href=\"https://example.com\">web</a>") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<span>file</span>"),
          "links: #sec1-1 to ch002.xhtml#sec1-1, one of its own chapter #alpha, a missing anchor and a local file as spans, the web as it is");
    CHECK(te_has(z, "OEBPS/nav.xhtml", "<a href=\"text/ch001.xhtml#alpha\">Alpha</a>") && te_has(z, "OEBPS/nav.xhtml", "<a href=\"text/ch002.xhtml#sec1-1\">Sub</a>") &&
              te_has(z, "OEBPS/toc.ncx", "<content src=\"text/ch002.xhtml#sec1-1\"/>") && te_has(z, "OEBPS/nav.xhtml", "epub:type=\"landmarks\"") &&
              te_has(z, "OEBPS/nav.xhtml", "hidden=\"hidden\"") && te_has(z, "OEBPS/nav.xhtml", "epub:type=\"bodymatter\" href=\"text/ch001.xhtml\""),
          "nav.xhtml and toc.ncx: the contents to each heading's chapter and id; landmarks hidden, bodymatter");
    CHECK(te_has(z, "OEBPS/nav.xhtml", "<ol>\n<li><a href=\"text/ch001.xhtml#alpha\">Alpha</a></li>\n<li><a href=\"text/ch002.xhtml#beta\">Beta</a><ol>\n<li>"),
          "nav: nested lists, a level deeper inside its parent's li");
    te_free(z);
    apress_close(d);
    /* XML ids: an NCName first letter, once in a document; ::: a and nested links; a link's own classes and id */
    d = te_open("# T {#123}\n\nTo [it](#123) and [the row](#row).\n\n::: div #dup\nx\n:::\n\n::: div #dup\ny\n:::\n\n## T2 {#ap-x}\n\n"
                "::: a .toc-row href=#123\n[3.1]{.num} with [an inner link](#ap-x) and a note[^f].\n:::\n\n::: div #row href=https://example.com\nwhole\n:::\n\n"
                "[a pill](#123){.pill #me}\n\n[^f]: The note.\n");
    k = te_epub(d, NULL, z, NULL, NULL);
    CHECK(k > 0 && te_has(z, "OEBPS/text/ch001.xhtml", "<h1 id=\"id-123\">T</h1>") && te_has(z, "OEBPS/text/ch001.xhtml", "<a href=\"#id-123\">it</a>"),
          "XML ids: #123 to id-123 (an NCName), its links with it");
    CHECK(te_has(z, "OEBPS/text/ch001.xhtml", "<div id=\"dup\">") && te_has(z, "OEBPS/text/ch001.xhtml", "<div id=\"dup-2\">") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<h2 id=\"id-ap-x\">"),
          "XML ids: a second #dup in the document dup-2; ap- (the writer's own) kept apart: id-ap-x");
    CHECK(te_has(z, "OEBPS/text/ch001.xhtml", "<a class=\"toc-row\" href=\"#id-123\">") && te_has(z, "OEBPS/text/ch001.xhtml", "<span>an inner link</span>") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<sup id=\"fnref-1\">1</sup>"),
          "::: a href=#id: the element the link; a link inside it a span, a footnote reference a plain number: no a inside an a");
    CHECK(te_has(z, "OEBPS/text/ch001.xhtml", "<div id=\"row\">\n<a class=\"ap-blocklink\" href=\"https://example.com\">") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<a class=\"pill\" id=\"me\" href=\"#id-123\">a pill</a>") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<a href=\"#row\">the row</a>"),
          "::: div href=: its content one link; [text](#id){.pill #me}: the a's own class and id");
    te_free(z);
    apress_close(d);
    /* HF-3: Chinese headings' slugs with fullwidth punctuation (为什么？，：, 期权，（入门）、x): ids without it, never "--" nor a '-' at
     * the end; the link to the slug, the contents and the NCX with them */
#define TE_WHY "\xE4\xB8\xBA\xE4\xBB\x80\xE4\xB9\x88"
#define TE_PUN "\xEF\xBC\x9F" "\xEF\xBC\x8C" "\xEF\xBC\x9A"
#define TE_OPT "\xE6\x9C\x9F\xE6\x9D\x83"
#define TE_IN "\xE5\x85\xA5\xE9\x97\xA8"
    d = te_open("# " TE_WHY TE_PUN "\n\n[back](#" TE_WHY TE_PUN ")\n\n## " TE_OPT "\xEF\xBC\x8C" "\xEF\xBC\x88" TE_IN "\xEF\xBC\x89" "\xE3\x80\x81" "x\n\nText.\n");
    k = te_epub(d, NULL, z, NULL, NULL);
    CHECK(k > 0 && te_has(z, "OEBPS/text/ch001.xhtml", "<h1 id=\"id-" TE_WHY "\">" TE_WHY TE_PUN "</h1>") &&
              te_has(z, "OEBPS/text/ch001.xhtml", "<a href=\"#id-" TE_WHY "\">back</a>") && te_has(z, "OEBPS/text/ch001.xhtml", "<h2 id=\"id-" TE_OPT "-" TE_IN "-x\">"),
          "HF-3: # \\u4e3a\\u4ec0\\u4e48\\uff1f\\uff0c\\uff1a to id-\\u4e3a\\u4ec0\\u4e48 (no fullwidth punctuation, no '-' at its end), its link with it; "
          "\\uff0c\\uff08 and \\uff09\\u3001 inside one '-' each");
    CHECK(te_has(z, "OEBPS/nav.xhtml", "<a href=\"text/ch001.xhtml#id-" TE_WHY "\">" TE_WHY TE_PUN "</a>") &&
              te_has(z, "OEBPS/toc.ncx", "<content src=\"text/ch001.xhtml#id-" TE_WHY "\"/>") && te_has(z, "OEBPS/nav.xhtml", "#id-" TE_OPT "-" TE_IN "-x\"") &&
              te_ids_clean(z, "OEBPS/text/ch001.xhtml") && te_ids_clean(z, "OEBPS/nav.xhtml") && te_ids_clean(z, "OEBPS/toc.ncx"),
          "HF-3: nav.xhtml and toc.ncx to the clean ids; no id, href or src with CJK or fullwidth punctuation, \"--\" or a '-' at its end");
#undef TE_WHY
#undef TE_PUN
#undef TE_OPT
#undef TE_IN
    te_free(z);
    apress_close(d);
    free(z);
    printf("epub chapters: heading, section, page break and banner chapters; links across them; NCName ids once per document; ::: a with "
           "no link inside; nav and NCX\n");
}

/* ---------------------------------------------------------------- what the chapters hold */

static void test_epub_content(void) {
    static const char md[] = "---\ntitle: Content\nnumber_headings: true\nequation_numbers: true\n---\n\n# Code and notes\n\nA note[^n] and $x^2$ inline.\n\n"
                             "```c\nint main(void) { return 0; } /* ok */\n```\n\n| L | C | R |\n|:--|:-:|--:|\n| 1 | 2 | 3 |\n\n$$\n\\frac{a}{b}\n$$\n\n"
                             "::: chart\ntype: bar\nx: A, B\nseries \"S\" #A84C12: 1, 2\n:::\n\n"
                             "::: svg viewbox=40 20\n<defs><lineargradient id=\"g\" gradientunits=\"userSpaceOnUse\"><stop offset=\"0\" stop-color=\"accent\"/>"
                             "<stop offset=\"1\" stop-color=\"var(--x)\"/></lineargradient></defs>\n<rect width=\"40\" height=\"20\" fill=\"url(#g)\" onclick=\"x()\"/>"
                             "<use href=\"#g\" fill=\"#64748B\" stroke=\"url('#g')\"/>"
                             "<marker id=\"m\" viewbox=\"0 0 9 9\" viewBox=\"0 0 8 8\" ID=\"x\"/><script>alert(1)</script><text x=\"1\" y=\"9\">a &amp; b &nbsp; &bogus; c<</text><image href=\"http://x/y.png\"/>\n</svg>\n:::\n\n"
                             "::: note\nSay **this**.\n:::\n\n![a missing picture](nowhere.png)\n\n- [x] done\n- [ ] open\n\n"
                             "[^n]: The note's own text.\n";
    apress_doc *d = te_open(md);
    te_zip *z = (te_zip *)calloc(1, sizeof *z);
    const te_file *c;
    int k;
    if (!z) return;
    k = te_epub(d, NULL, z, NULL, NULL);
    c = te_get(z, "OEBPS/text/ch001.xhtml");
    CHECK(k > 0 && c, "content: one chapter");
    if (!c) {
        te_free(z);
        free(z);
        apress_close(d);
        return;
    }
    CHECK(strstr(c->p, "<h1 id=\"code-and-notes\"><span class=\"ap-num\">1</span> Code and notes</h1>") != NULL, "content: number_headings: the contents' number");
    CHECK(strstr(c->p, "<sup><a class=\"ap-fnref\" epub:type=\"noteref\" id=\"fnref-1\" href=\"#fn-1\">1</a></sup>") &&
              strstr(c->p, "<section class=\"ap-footnotes\" epub:type=\"footnotes\">") &&
              strstr(c->p, "<aside class=\"ap-fn\" epub:type=\"footnote\" id=\"fn-1\"><p><a class=\"ap-fnback\" href=\"#fnref-1\">1.</a> The note's own text.</p></aside>"),
          "footnotes: a noteref, the footnote at the chapter's end (epub:type footnote), its link back");
    CHECK(strstr(c->p, "<pre class=\"ap-code\"><code><span class=\"kw\">int</span>") || strstr(c->p, "<span class=\"fn\">int</span>"),
          "code: apress_code_tokens' classes as spans");
    CHECK(strstr(c->p, "<span class=\"cm\">/* ok */</span>") && strstr(c->p, "<thead><tr><th>L</th><th class=\"ap-c\">C</th><th class=\"ap-r\">R</th></tr></thead>"),
          "code comments; a table's head and its columns' alignments");
    CHECK(strstr(c->p, "class=\"ap-math-i\" role=\"img\" width=\"") && strstr(c->p, "aria-label=\"x^2\"") && strstr(c->p, "class=\"ap-math-d\"") &&
              strstr(c->p, "<span class=\"ap-eqno\">(1)</span>") && strstr(c->p, "<div class=\"ap-math\" id=\"eq-1\">") && strstr(c->p, "fill=\"currentColor\""),
          "TeX: $x^2$ an inline svg in ems, $$\\frac{a}{b}$$ a display svg numbered eq-1, in the text's colour");
    CHECK(strstr(c->p, "<figure class=\"ap-chart\"><svg xmlns=\"http://www.w3.org/2000/svg\"") && strstr(c->p, "<rect x=") && strstr(c->p, "<text x="),
          "::: chart: an inline svg of its bars and labels");
    CHECK(strstr(c->p, "<linearGradient id=\"ap-s1-g\" gradientUnits=\"userSpaceOnUse\">") && strstr(c->p, "viewBox=\"0 0 40 20\"") &&
              strstr(c->p, "fill=\"url(#ap-s1-g)\"") && strstr(c->p, "</linearGradient>") && strstr(c->p, "style=\"stop-color:var(--x);\"") &&
              strstr(c->p, "stop-color=\"#") && !strstr(c->p, "onclick") && !strstr(c->p, "alert") && !strstr(c->p, "<image") &&
              strstr(c->p, "a &amp; b &#160; &amp;bogus; c&lt;</text>") && !strstr(c->p, "</svg>\n</svg>") &&
              strstr(c->p, "<marker id=\"ap-s1-m\" viewBox=\"0 0 9 9\"/>") &&
              strstr(c->p, "<use href=\"#ap-s1-g\" fill=\"#64748B\" stroke=\"url('#ap-s1-g')\"/>"),
          "::: svg: viewBox, linearGradient, gradientUnits spelled as SVG; its ids apart (ap-s1-); accent a colour, var() in style; no script, "
          "event, outside picture; & and < escaped, &nbsp; a character reference; a stray </svg> nothing; a name twice in two cases once "
          "(the fuzzer's viewbox and viewBox); href=\"#g\" and url('#g') renamed, a #rrggbb colour not");
    CHECK(te_has(z, "OEBPS/content.opf", "href=\"text/ch001.xhtml\" media-type=\"application/xhtml+xml\" properties=\"svg\""),
          "the package: properties=\"svg\" on the chapter that holds svg");
    CHECK(strstr(c->p, "<aside class=\"ap-callout ap-note\">\n<p class=\"ap-callout-title\">") && strstr(c->p, "<strong>this</strong>") &&
              strstr(c->p, "<p class=\"ap-missing\">a missing picture</p>") && strstr(c->p, "<li class=\"ap-task\"><span class=\"ap-check\">\xE2\x98\x91</span>done"),
          "a callout with its title, a missing picture as its words, task boxes");
    te_free(z);
    apress_close(d);
    /* a chapter without svg has no svg property */
    d = te_open("# A\n\nplain\n\n# B\n\n$y$\n");
    k = te_epub(d, NULL, z, NULL, NULL);
    CHECK(k > 0 && te_has(z, "OEBPS/content.opf", "href=\"text/ch001.xhtml\" media-type=\"application/xhtml+xml\"/>") &&
              te_has(z, "OEBPS/content.opf", "href=\"text/ch002.xhtml\" media-type=\"application/xhtml+xml\" properties=\"svg\"/>"),
          "properties=\"svg\" if and only if the chapter holds an svg element");
    te_free(z);
    apress_close(d);
    free(z);
    printf("epub content: footnotes as EPUB 3 notes, code tokens, aligned tables, TeX and charts as inline SVG, the book's SVG as XML (names, "
           "ids, colours, no script), callouts, tasks, properties=svg exactly\n");
}

/* ---------------------------------------------------------------- covers, fonts, privacy */

static void test_epub_cover_fonts(void) {
    static const char cover[] = "---\ntitle: Covered\n---\n\n::: cover\nbadge: B\nThe cover's own words.\n:::\n\n# First\n\nBody.\n";
    apress_doc *d = te_open(cover);
    te_zip *z = (te_zip *)calloc(1, sizeof *z);
    apress_epub_opts eo;
    uint8_t px[4 * 4 * 4];
    apress_buf png;
    const te_file *f;
    int k, i;
    if (!z) return;
    memset(&eo, 0, sizeof eo);
    k = te_epub(d, NULL, z, NULL, NULL);
    f = te_get(z, "OEBPS/images/cover.png");
    CHECK(k > 0 && f && f->method == 0 && !memcmp(f->p, "\x89PNG", 4) && te_get(z, "OEBPS/text/cover.xhtml") &&
              te_has(z, "OEBPS/content.opf", "properties=\"cover-image\"") && te_has(z, "OEBPS/content.opf", "<meta name=\"cover\" content=\"cover-img\"/>") &&
              te_has(z, "OEBPS/content.opf", "<spine toc=\"ncx\">\n<itemref idref=\"cover\" linear=\"yes\"/>") &&
              !te_has(z, "OEBPS/text/ch001.xhtml", "cover's own words"),
          "::: cover: page 0 drawn as cover.png (stored), cover.xhtml first in the spine, cover-image and meta name=cover; not again in ch001");
    if (f) {
        int w = 0, h = 0;
        uint8_t *dec = apress_png_decode((const uint8_t *)f->p, f->n, &w, &h, (size_t)1 << 24);
        CHECK(dec && w == (int)(d->pw * 2) && h == (int)(d->ph * 2), "the cover drawn at 144 dpi (%d x %d)", w, h);
        free(dec);
    }
    eo.no_cover = 1;
    k = te_epub(d, &eo, z, NULL, NULL);
    CHECK(k > 0 && !te_get(z, "OEBPS/images/cover.png") && !te_get(z, "OEBPS/text/cover.xhtml") && !te_has(z, "OEBPS/content.opf", "cover") &&
              !te_has(z, "OEBPS/text/ch001.xhtml", "cover's own words"),
          "no_cover: no cover picture, no cover.xhtml, nothing named cover");
    te_free(z);
    apress_close(d);
    /* HF-1: an A4 cover dark to its edges at 144 dpi (1190.55 x 1683.78 px): 1190 x 1683 pixels, every one inside the page; the
     * last column and the last row as dark as their neighbours (no fringe of the white canvas) */
    d = te_open("---\ntitle: Dark\npage: A4\n---\n\n::: cover\nbg: #132130\n:::\n\n# One\n\nBody.\n");
    k = te_epub(d, NULL, z, NULL, NULL);
    f = te_get(z, "OEBPS/images/cover.png");
    if (f) {
        int w = 0, h = 0, c, far = 0;
        uint8_t *dec = apress_png_decode((const uint8_t *)f->p, f->n, &w, &h, (size_t)1 << 24);
        for (c = 0; dec && w > 2 && h > 2 && c < 3; c++) {
            int r1 = dec[((size_t)(h / 2) * (size_t)w + (size_t)w - 1) * 4 + c], r2 = dec[((size_t)(h / 2) * (size_t)w + (size_t)w - 2) * 4 + c];
            int b1 = dec[((size_t)(h - 1) * (size_t)w + (size_t)w / 2) * 4 + c], b2 = dec[((size_t)(h - 2) * (size_t)w + (size_t)w / 2) * 4 + c];
            far |= abs(r1 - r2) > 16 || abs(b1 - b2) > 16 || r1 > 64 || b1 > 64;
        }
        CHECK(dec && w == 1190 && h == 1683 && !far, "HF-1: the A4 cover at 144 dpi %d x %d, its last column and row dark like their neighbours (no white fringe)", w, h);
        free(dec);
    } else
        CHECK(0, "HF-1: the dark cover drawn");
    te_free(z);
    apress_close(d);
    /* cover_image: a PNG file, before the drawn cover; a book without a cover: none */
    for (i = 0; i < 64; i++) px[i] = (uint8_t)(i * 4);
    memset(&png, 0, sizeof png);
    apress_os_mkdir("build");
    apress_os_mkdir("build/epub");
    CHECK(!apress_png_encode(px, 4, 4, 16, 1, &png) && !apress_os_write("build/epub/cover.png", png.p, png.n), "cover_image: the picture written");
    apress_buf_free(&png);
    d = te_open("---\ntitle: Pictured\ncover_image: build/epub/cover.png\n---\n\n::: cover\nwords\n:::\n\nBody.\n");
    k = te_epub(d, NULL, z, NULL, NULL);
    f = te_get(z, "OEBPS/images/cover.png");
    if (f) {
        int w = 0, h = 0;
        uint8_t *dec = apress_png_decode((const uint8_t *)f->p, f->n, &w, &h, 100);
        CHECK(dec && w == 4 && h == 4 && !memcmp(dec, px, sizeof px), "cover_image: its pixels as cover.png (before the drawn ::: cover)");
        free(dec);
    } else
        CHECK(0, "cover_image: cover.png");
    te_free(z);
    apress_close(d);
    d = te_open("# Plain\n\nNo cover here.\n");
    k = te_epub(d, NULL, z, NULL, NULL);
    CHECK(k > 0 && !te_get(z, "OEBPS/text/cover.xhtml") && !te_has(z, "OEBPS/content.opf", "cover"), "a book without a cover: none drawn from its text");
    te_free(z);
    /* embed_fonts: a subset of what the book writes, read back */
    memset(&eo, 0, sizeof eo);
    eo.embed_fonts = 1;
    k = te_epub(d, &eo, z, NULL, NULL);
    f = te_get(z, "OEBPS/fonts/f0.ttf");
    CHECK(k > 0 && f && te_has(z, "OEBPS/styles/fonts.css", "@font-face{font-family:\"ap-body\";src:url(\"../fonts/f0.ttf\") format(\"truetype\")}") &&
              te_has(z, "OEBPS/content.opf", "href=\"fonts/f0.ttf\" media-type=\"font/ttf\"") && te_has(z, "OEBPS/text/ch001.xhtml", "styles/fonts.css") &&
              d->epub.nfonts >= 1 && d->epub.fonts[0].glyphs > 1,
          "embed_fonts: OEBPS/fonts/f0.ttf, fonts.css, the manifest, each document's link");
    if (f) {
        apress_ttf *t = apress_ttf_open((const uint8_t *)f->p, f->n, 0);
        const uint8_t *q = (const uint8_t *)f->p;
        int nt = (int)(q[4] << 8 | q[5]), ok = 1, g = 0;
        for (i = 0; i < nt; i++) {
            const uint8_t *r = q + 12 + 16 * i;
            uint32_t sum = (uint32_t)r[4] << 24 | (uint32_t)r[5] << 16 | (uint32_t)r[6] << 8 | r[7], off = (uint32_t)r[8] << 24 | (uint32_t)r[9] << 16 | (uint32_t)r[10] << 8 | r[11],
                     len = (uint32_t)r[12] << 24 | (uint32_t)r[13] << 16 | (uint32_t)r[14] << 8 | r[15];
            if (off + len > f->n) ok = 0;
            else if (memcmp(r, "head", 4)) ok &= apress_ttf_checksum(q + off, len) == sum;
        }
        if (t) g = apress_ttf_get_info(t)->num_glyphs;
        CHECK(t && ok && apress_ttf_glyph(t, 'N') && apress_ttf_glyph(t, 'P') && apress_ttf_glyph(t, 'Z') && !apress_ttf_glyph(t, 0x4E2D) &&
                  g == d->epub.fonts[0].glyphs && g < apress_ttf_get_info(d->fonts[0].ttf)->num_glyphs && apress_ttf_checksum(q, f->n) == 0xB1B0AFBAu,
              "embed_fonts: the subset opens (apress_ttf_open), its tables' checksums and checkSumAdjustment, the book's letters mapped (N, P; "
              "printable ASCII always), an ideograph it never writes not (U+4E2D), %d glyphs of %d",
              g, d->fonts[0].ttf ? apress_ttf_get_info(d->fonts[0].ttf)->num_glyphs : 0);
        apress_ttf_close(t);
    }
    te_free(z);
    apress_close(d);
    /* HF-5: the monospace font's file an @font-face of the sheet too, on words outside the code (排) and in its own content:
     * "版": the one subset of that file holds them both; without such a face it holds the code's alone */
    {
        static const char sheet[] = "@font-face { font-family: 'M'; src: url(\"mono.ttf\"); }\n.lab { font-family: 'M', monospace; }\n"
                                    ".lab::before { content: \"\xE7\x89\x88\"; }\n";
        static const char *const books[2] = {"---\ntitle: Mono\nstyle: build/epub/face.css\n---\n\n```\nx = 1\n```\n\n::: div .lab\n\xE6\x8E\x92 y\n:::\n",
                                             "---\ntitle: Mono\n---\n\n```\nx = 1\n```\n\n::: div .lab\n\xE6\x8E\x92 y\n:::\n"};
        apress_options o;
        char err[200];
        int b;
        CHECK(!apress_os_write("build/epub/mono.ttf", g_font, g_font_size) && !apress_os_write("build/epub/face.css", sheet, sizeof sheet - 1),
              "HF-5: the monospace font's file and the sheet written");
        for (b = 0; b < 2; b++) {
            const char *fam = NULL;
            int fl = 0, slot = -1, w0, w1, it, m0 = 0, m1 = 0, m2 = 0, b2 = 0;
            memset(&o, 0, sizeof o);
            o.font_data = g_font, o.font_size = g_font_size, o.mono_path = "build/epub/mono.ttf", o.no_system_fonts = 1, o.deterministic = 1;
            d = apress_open_memory(books[b], strlen(books[b]), &o, err, sizeof err);
            CHECK(d != NULL, "HF-5: the book opens (%s)", d ? "" : err);
            if (!d) continue;
            k = te_epub(d, &eo, z, NULL, NULL);
            if ((f = te_get(z, "OEBPS/fonts/f1.ttf")) != NULL) {
                apress_ttf *t = apress_ttf_open((const uint8_t *)f->p, f->n, 0);
                if (t) m0 = apress_ttf_glyph(t, 'x') != 0, m1 = apress_ttf_glyph(t, 0x6392) != 0, m2 = apress_ttf_glyph(t, 0x7248) != 0;
                apress_ttf_close(t);
            }
            if ((f = te_get(z, "OEBPS/fonts/f0.ttf")) != NULL) {
                apress_ttf *t = apress_ttf_open((const uint8_t *)f->p, f->n, 0);
                if (t) b2 = apress_ttf_glyph(t, 0x7248) != 0;
                apress_ttf_close(t);
            }
            if (!b)
                CHECK(k > 0 && apress_css_face_at(d, 0, &fam, &fl, &slot, &w0, &w1, &it) >= 0 && slot == 1 && m0 && m1 && m2 && b2 &&
                          te_has(z, "OEBPS/styles/fonts.css", "@font-face{font-family:\"ap-mono\";src:url(\"../fonts/f1.ttf\")") &&
                          te_has(z, "OEBPS/styles/fonts.css", "@font-face{font-family:\"M\";font-weight:") && te_count(z, "OEBPS/fonts/") == 2,
                      "HF-5: an @font-face of the monospace font's file (slot %d): one subset f1.ttf for ap-mono and M, with the code's x, the "
                      "paragraph's \\u6392 (%d) and the sheet's content \\u7248 (%d, in the body's f0.ttf too: %d)",
                      slot, m1, m2, b2);
            else
                CHECK(k > 0 && m0 && !m1 && !m2 && te_count(z, "OEBPS/fonts/") == 2,
                      "HF-5: no @font-face of it: the monospace subset of the code alone (x; not \\u6392)");
            te_free(z);
            apress_close(d);
        }
    }
    free(z);
    printf("epub cover and fonts: ::: cover drawn at 144 dpi (no white fringe), cover_image: first, no_cover, none for a plain book; an "
           "embedded subset read back with its checksums and cmap; the monospace subset whole when an @font-face names its file\n");
}

static void test_epub_privacy(void) {
    char md[600], css[900];
    const char *user = getenv("USERNAME");
    apress_doc *d;
    te_zip *z = (te_zip *)calloc(1, sizeof *z);
    uint8_t px[16 * 4];
    apress_buf png;
    int k, i, leaks = 0;
    if (!z) return;
    if (!user || !*user) user = getenv("USER");
    memset(px, 200, sizeof px);
    memset(&png, 0, sizeof png);
    apress_os_mkdir("build");
    apress_os_mkdir("build/epub");
    CHECK(!apress_png_encode(px, 4, 4, 16, 0, &png) && !apress_os_write("build/epub/bg.png", png.p, png.n), "privacy: a picture written");
    apress_buf_free(&png);
    /* a sheet with @page, a local @font-face (file:///) and a background picture beside it, a book with a picture by its absolute path */
    snprintf(css, sizeof css, "@charset \"utf-8\";\n@import url(\"other.css\");\n@page { margin: 0; }\n@font-face { font-family: F; src: url(\"file:///C:/fonts/f.ttf\"); }\n"
                              "@media screen { .s { color: red; } }\n@media print { .p { color: blue; } }\n"
                              ".bg { background-image: url(\"bg.png\"); } .gone { background: url(missing.png) no-repeat; } .web { background: url(https://x/y.png); }\n");
    CHECK(!apress_os_write("build/epub/sheet.css", css, strlen(css)), "privacy: the sheet written");
    snprintf(md, sizeof md, "---\ntitle: Private\nstyle: build/epub/sheet.css\n---\n\n::: div .bg .p\nGround.\n:::\n\n![bg](build/epub/bg.png)\n");
    d = te_open(md);
    k = te_epub(d, NULL, z, NULL, NULL);
    CHECK(k > 0 && te_has(z, "OEBPS/styles/author.css", ".bg { background-image: url(\"../images/img") &&
              te_has(z, "OEBPS/styles/author.css", ".gone { background: none no-repeat; }") && te_has(z, "OEBPS/styles/author.css", ".web { background: none; }") &&
              te_has(z, "OEBPS/styles/author.css", ".p { color: blue; }") &&
              !te_has(z, "OEBPS/styles/author.css", "@page") && !te_has(z, "OEBPS/styles/author.css", "@font-face") &&
              !te_has(z, "OEBPS/styles/author.css", "@import") && !te_has(z, "OEBPS/styles/author.css", ".s {") && te_count(z, "OEBPS/images/img") >= 1,
          "author.css: @page, @font-face, @import and screen-only rules out, print unwrapped; url() bundled (../images/imgNNN) or none");
    for (i = 0; i < z->n; i++) {
        const char *p = z->f[i].p;
        size_t n = z->f[i].n;
        if (!p || strstr(z->f[i].name, ".png") || strstr(z->f[i].name, ".jpg") || strstr(z->f[i].name, ".ttf")) continue; /* the text entries */
        if (te_find(p, n, "file:") || te_find(p, n, "C:/") || te_find(p, n, "fonts/f.ttf") || te_find(p, n, "build/epub") ||
            (user && strlen(user) >= 3 && te_find(p, n, user)))
            leaks++, printf("  leak in %s\n", z->f[i].name);
    }
    CHECK(leaks == 0, "privacy: no host path, file: URL, user name or the build's folder in any inflated entry (%d)", leaks);
    te_free(z);
    apress_close(d);
    /* HF-6: @media of a feature query kept as written (its own night: no second), print alone unwrapped, a brace in a prelude never
     * copied; a light book's sheets one night mode; the cover's document book.css alone; a dark theme's none. HF-2: url(h), a slice
     * shorter than "http" */
    {
        static const char *const books[3] = {
            "---\ntitle: Night\n---\n\n::: style\n@media (prefers-color-scheme: dark) { .x { color: #fff; } }\n"
            "@media screen and (max-width: 600px) { .w { color: red; } }\n@media print and (min-width: 1px) { .pp { color: blue; } }\n"
            "@media (min-width: 2px) } .bad { color: red; }\n.h { background: url(h) }\n.x { color: #333; }\n:::\n\n::: div .x .w .pp .h\nText.\n:::\n",
            "---\ntitle: Light\n---\n\n::: cover\nbg: #132130\n:::\n\n::: style\n.y { color: #222; }\n:::\n\n# One\n\nText.\n",
            "---\ntitle: Dark\ntheme: dark\n---\n\n::: style\n.y { color: #eee; }\n:::\n\nText.\n"};
        const te_file *a;
        const char *q;
        int b, open_ = 0, close_ = 0, night = 0;
        i = k; /* (the entries checked above, said below) */
        for (b = 0; b < 3; b++) {
            d = te_open(books[b]);
            k = te_epub(d, NULL, z, NULL, NULL);
            a = te_get(z, "OEBPS/styles/author.css");
            for (q = a ? a->p : NULL, open_ = close_ = night = 0; q && *q; q++) open_ += *q == '{', close_ += *q == '}';
            for (q = a ? a->p : NULL; q && (q = strstr(q, "prefers-color-scheme")) != NULL; q++) night++;
            if (b == 0)
                CHECK(k > 0 && a && te_has(z, "OEBPS/styles/author.css", "@media (prefers-color-scheme: dark) {\n.x { color: #fff; }\n}\n") &&
                          te_has(z, "OEBPS/styles/author.css", "@media screen and (max-width: 600px) {\n.w { color: red; }\n}\n") &&
                          te_has(z, "OEBPS/styles/author.css", ".pp { color: blue; }") && !te_has(z, "OEBPS/styles/author.css", "@media print") &&
                          !te_has(z, "OEBPS/styles/author.css", "min-width: 2px") && te_has(z, "OEBPS/styles/author.css", ".h { background: none }") &&
                          night == 1 && open_ == close_,
                      "HF-6: @media (prefers-color-scheme: dark) and screen and (max-width: ...) kept with their rules, print and (...) unwrapped, "
                      "a prelude with a brace left out, no second night mode (%d), braces balanced (%d, %d); HF-2: url(h) none",
                      night, open_, close_);
            else if (b == 1)
                CHECK(k > 0 && a && night == 1 && open_ == close_ &&
                          te_has(z, "OEBPS/styles/author.css", "@media (prefers-color-scheme: dark){html{filter:invert(.91) hue-rotate(180deg);"
                                                               "background:#fff!important}img,picture,video{filter:invert(1) hue-rotate(180deg)}}\n") &&
                          te_has(z, "OEBPS/text/cover.xhtml", "href=\"../styles/book.css\"") && !te_has(z, "OEBPS/text/cover.xhtml", "author.css") &&
                          te_has(z, "OEBPS/text/ch001.xhtml", "href=\"../styles/author.css\""),
                      "HF-6: a light book's sheets without a night of their own: one in author.css; cover.xhtml with book.css alone, the chapters "
                      "with author.css");
            else
                CHECK(k > 0 && a && night == 0, "HF-6: a dark theme: no night mode added");
            te_free(z);
            apress_close(d);
        }
    }
    free(z);
    printf("epub privacy: author.css without @page, @font-face, @import and screen rules, its pictures bundled; no host path, file:, "
           "user name in %d entries; @media of a feature query kept, a light book's night mode, the cover's document apart\n", i);
}
