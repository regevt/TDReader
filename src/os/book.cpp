#include "book.h"

#include <SD.h>
#include <esp32-hal-psram.h>
#include <rom/miniz.h>

#include <algorithm>

namespace os::book {

namespace {

constexpr int kCacheVersion = 5;  // 4: chapter-list targets become headings; 5: language
constexpr uint32_t kMaxSource = 24u << 20;  // bigger EPUB/TXT files are refused
constexpr uint32_t kMaxPart = 4u << 20;     // one file inside an EPUB, unpacked

// ---------------------------------------------------------------- helpers

String baseName(const String &file) {
    const int dot = file.lastIndexOf('.');
    return dot > 0 ? file.substring(0, dot) : file;
}

String lower(String s) {
    s.toLowerCase();
    return s;
}

bool isBook(const String &name) {
    const String l = lower(name);
    return !name.startsWith(".") && (l.endsWith(".epub") || l.endsWith(".txt"));
}

void putUtf8(String &out, uint32_t cp) {
    if (cp < 0x80) {
        out += (char)cp;
    } else if (cp < 0x800) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

// Reads a UTF-8 character; advances i. Invalid bytes come back as 0xFFFD.
uint32_t nextUtf8(const char *s, size_t len, size_t &i) {
    const uint8_t c = s[i++];
    if (c < 0x80) return c;
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
    if (more < 0) return 0xFFFD;
    uint32_t cp = c & (0x3F >> more);
    for (int k = 0; k < more; k++) {
        if (i >= len || ((uint8_t)s[i] & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | ((uint8_t)s[i++] & 0x3F);
    }
    return cp;
}

// UTF-8 if multi-byte characters decode cleanly; a Latin-1/Windows-1252
// file has accented letters that never do. A stray bad byte in a big UTF-8
// file is tolerated.
bool validUtf8(const char *s, size_t len) {
    size_t bad = 0, multi = 0;
    for (size_t i = 0; i < len;) {
        const size_t at = i;
        if (nextUtf8(s, len, i) == 0xFFFD) bad++;
        else if (i - at > 1) multi++;
    }
    return bad == 0 || multi > bad * 20;
}

// Windows-1252 (old TXT files) to Unicode.
uint32_t cp1252(uint8_t c) {
    static const uint16_t k80[32] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                     0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
                                     0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                     0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};
    return c >= 0x80 && c < 0xA0 ? k80[c - 0x80] : c;
}

// Characters to drop or spell out (the book font has Latin and punctuation).
// Returns false to drop; may replace cp or append a spelled-out form.
bool normalize(uint32_t &cp, String &out) {
    switch (cp) {
        case 0xA0: case 0x2002: case 0x2003: case 0x2009: case 0x202F: cp = ' '; return true;
        case 0xAD: case 0x200B: case 0x200C: case 0x200D: case 0xFEFF: return false;
        case 0xFB00: out += "ff"; return false;
        case 0xFB01: out += "fi"; return false;
        case 0xFB02: out += "fl"; return false;
        case 0xFB03: out += "ffi"; return false;
        case 0xFB04: out += "ffl"; return false;
        case 0x2010: case 0x2011: case 0x2012: cp = '-'; return true;
        case 0x2015: cp = 0x2014; return true;
        case 0x201B: cp = 0x2018; return true;
        case 0x201F: cp = 0x201C; return true;
        case 0x2032: cp = '\''; return true;
        case 0x2033: cp = '"'; return true;
        default: return true;
    }
}

// A String of n bytes from p (Arduino's String has no such constructor).
String range(const char *p, size_t n) {
    String out;
    out.reserve(n);
    for (size_t i = 0; i < n && p[i]; i++) out += p[i];
    return out;
}

uint8_t *psAlloc(size_t n) {
    uint8_t *p = (uint8_t *)ps_malloc(n + 1);
    if (p) p[n] = 0;
    return p;
}

// ---------------------------------------------------------------- ZIP

struct ZipEntry {
    String name;
    uint16_t method;
    uint32_t csize, usize, local;
};

bool readAt(File &f, uint32_t ofs, void *buf, size_t n) {
    return f.seek(ofs) && f.read((uint8_t *)buf, n) == n;
}

uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

bool readZipDir(File &f, std::vector<ZipEntry> &out) {
    const uint32_t size = f.size();
    const uint32_t tail = std::min<uint32_t>(size, 65557);
    std::vector<uint8_t> buf(tail);
    if (!readAt(f, size - tail, buf.data(), tail)) return false;
    int eocd = -1;
    for (int i = (int)tail - 22; i >= 0; i--)
        if (le32(&buf[i]) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd < 0) return false;
    const uint16_t count = le16(&buf[eocd + 10]);
    const uint32_t dirSize = le32(&buf[eocd + 12]), dirOfs = le32(&buf[eocd + 16]);
    if (dirOfs + dirSize > size || dirSize > 4u << 20) return false;
    uint8_t *dir = psAlloc(dirSize);
    if (!dir) return false;
    bool ok = readAt(f, dirOfs, dir, dirSize);
    for (uint32_t p = 0, n = 0; ok && n < count && p + 46 <= dirSize; n++) {
        if (le32(dir + p) != 0x02014b50) break;
        const uint16_t nameLen = le16(dir + p + 28), extra = le16(dir + p + 30), comment = le16(dir + p + 32);
        ZipEntry e;
        e.method = le16(dir + p + 10);
        e.csize = le32(dir + p + 20);
        e.usize = le32(dir + p + 24);
        e.local = le32(dir + p + 42);
        e.name = range((const char *)dir + p + 46, nameLen);
        out.push_back(e);
        p += 46 + nameLen + extra + comment;
    }
    free(dir);
    return ok && !out.empty();
}

const ZipEntry *findEntry(const std::vector<ZipEntry> &dir, const String &name) {
    for (const ZipEntry &e : dir)
        if (e.name == name) return &e;
    const String l = lower(name);  // some books get the case wrong
    for (const ZipEntry &e : dir)
        if (lower(e.name) == l) return &e;
    return nullptr;
}

// Unpacks one file into PSRAM (0-terminated); free() it. Null on failure.
char *extract(File &f, const ZipEntry &e, uint32_t &len) {
    if (e.usize > kMaxPart || e.csize > kMaxSource) return nullptr;
    uint8_t hdr[30];
    if (!readAt(f, e.local, hdr, 30) || le32(hdr) != 0x04034b50) return nullptr;
    const uint32_t data = e.local + 30 + le16(hdr + 26) + le16(hdr + 28);
    uint8_t *in = psAlloc(e.csize);
    if (!in) return nullptr;
    if (!readAt(f, data, in, e.csize)) {
        free(in);
        return nullptr;
    }
    if (e.method == 0) {
        len = e.csize;
        return (char *)in;
    }
    uint8_t *out = e.method == 8 ? psAlloc(e.usize) : nullptr;
    // tinfl_decompress_mem_to_mem() keeps its 11 KB state on the stack, more
    // than the loop task has: give it heap memory instead.
    tinfl_decompressor *d = out ? (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor)) : nullptr;
    size_t n = 0;
    tinfl_status st = TINFL_STATUS_FAILED;
    if (d) {
        tinfl_init(d);
        size_t inBytes = e.csize;
        n = e.usize;
        st = tinfl_decompress(d, in, &inBytes, out, out, &n, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        free(d);
    }
    free(in);
    if (st != TINFL_STATUS_DONE) {
        free(out);
        return nullptr;
    }
    out[n] = 0;
    len = n;
    return (char *)out;
}

// ---------------------------------------------------------------- XML bits

// The value of attribute `name` inside one tag's text ("" if missing).
String attr(const String &tag, const char *name) {
    const String key = String(name) + "=";
    int i = 0;
    while ((i = tag.indexOf(key, i)) >= 0) {
        const bool start = i == 0 || isspace((unsigned char)tag[i - 1]);
        i += key.length();
        if (!start || i >= (int)tag.length()) continue;
        const char q = tag[i];
        if (q != '"' && q != '\'') continue;
        const int end = tag.indexOf(q, i + 1);
        return end < 0 ? "" : tag.substring(i + 1, end);
    }
    return "";
}

// Next tag starting with "<name" (followed by space, / or >) from `from`;
// its text in `tag`. Returns the index after it, or -1.
int nextTag(const char *doc, const char *name, int from, String &tag) {
    const size_t n = strlen(name);
    for (const char *p = strstr(doc + from, name); p; p = strstr(p + 1, name)) {
        if (p == doc || p[-1] != '<') continue;
        const char after = p[n];
        if (after != ' ' && after != '>' && after != '/' && after != '\n' && after != '\t' && after != '\r') continue;
        const char *end = strchr(p, '>');
        if (!end) return -1;
        tag = range(p - 1, end - p + 2);
        return end + 1 - doc;
    }
    return -1;
}

// Text up to the next '<' from `from`, entities decoded, trimmed.
String textAt(const char *doc, int from);

String decodeEntity(const char *s, int len) {
    static const struct {
        const char *name;
        uint16_t cp;
    } kNamed[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xA0},
        {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
        {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"sbquo", 0x201A}, {"bdquo", 0x201E}, {"laquo", 0xAB},
        {"raquo", 0xBB}, {"copy", 0xA9}, {"shy", 0xAD}, {"bull", 0x2022}, {"euro", 0x20AC},
        {"times", 0xD7}, {"deg", 0xB0}, {"middot", 0xB7}, {"thinsp", 0x2009}, {"ensp", 0x2002},
        {"emsp", 0x2003}, {"zwnj", 0x200C}, {"zwj", 0x200D}, {"szlig", 0xDF}, {"iexcl", 0xA1},
        {"iquest", 0xBF}, {"para", 0xB6}, {"sect", 0xA7}, {"pound", 0xA3}, {"frac12", 0xBD},
        {"eacute", 0xE9}, {"egrave", 0xE8}, {"ecirc", 0xEA}, {"euml", 0xEB}, {"aacute", 0xE1},
        {"agrave", 0xE0}, {"acirc", 0xE2}, {"auml", 0xE4}, {"aring", 0xE5}, {"oacute", 0xF3},
        {"ograve", 0xF2}, {"ocirc", 0xF4}, {"ouml", 0xF6}, {"oslash", 0xF8}, {"uacute", 0xFA},
        {"ugrave", 0xF9}, {"ucirc", 0xFB}, {"uuml", 0xFC}, {"iacute", 0xED}, {"igrave", 0xEC},
        {"icirc", 0xEE}, {"iuml", 0xEF}, {"ccedil", 0xE7}, {"ntilde", 0xF1}, {"yuml", 0xFF},
        {"Eacute", 0xC9}, {"Egrave", 0xC8}, {"Auml", 0xC4}, {"Ouml", 0xD6}, {"Uuml", 0xDC},
        {"Aring", 0xC5}, {"Ccedil", 0xC7}, {"Oslash", 0xD8},
    };
    String out;
    uint32_t cp = 0;
    if (len > 1 && s[0] == '#') {
        cp = (s[1] == 'x' || s[1] == 'X') ? strtoul(s + 2, nullptr, 16) : strtoul(s + 1, nullptr, 10);
    } else {
        for (const auto &e : kNamed)
            if ((int)strlen(e.name) == len && !strncmp(e.name, s, len)) cp = e.cp;
    }
    if (!cp) return "";
    if (normalize(cp, out)) putUtf8(out, cp);
    return out;
}

String textAt(const char *doc, int from) {
    String out;
    for (const char *p = doc + from; *p && *p != '<'; p++) {
        if (*p == '&') {
            const char *semi = strchr(p, ';');
            if (semi && semi - p < 12) {
                out += decodeEntity(p + 1, semi - p - 1);
                p = semi;
                continue;
            }
        }
        out += isspace((unsigned char)*p) ? ' ' : *p;
    }
    out.trim();
    return out;
}

String urlDecode(const String &s) {
    String out;
    for (size_t i = 0; i < s.length(); i++) {
        if (s[i] == '%' && i + 2 < s.length()) {
            out += (char)strtol(s.substring(i + 1, i + 3).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

String dirOf(const String &path) {
    const int slash = path.lastIndexOf('/');
    return slash < 0 ? "" : path.substring(0, slash + 1);
}

// `rel` relative to directory `dir` ("OEBPS/"), with ../ resolved.
String resolve(const String &dir, const String &rel) {
    String path = rel.startsWith("/") ? rel.substring(1) : dir + urlDecode(rel);
    std::vector<String> parts;
    int start = 0;
    while (start <= (int)path.length()) {
        int slash = path.indexOf('/', start);
        if (slash < 0) slash = path.length();
        const String part = path.substring(start, slash);
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (part.length() && part != ".") {
            parts.push_back(part);
        }
        start = slash + 1;
    }
    String out;
    for (size_t i = 0; i < parts.size(); i++) out += (i ? "/" : "") + parts[i];
    return out;
}

// ---------------------------------------------------------------- HTML to text

// Writes paragraphs to the cache file, counting bytes (chapter offsets).
struct Writer {
    File out;
    uint32_t offset = 0;
    String para;
    bool heading = false;
    // The chapter list points here: the next paragraph is the chapter's
    // title if it is short (many EPUBs set titles as plain paragraphs).
    bool chapterTitle = false;
    static constexpr unsigned kMaxTitle = 100;  // bytes
    void flush() {
        para.trim();
        if (para.length()) {
            if (heading || (chapterTitle && para.length() <= kMaxTitle)) {
                out.write('\x01');
                offset++;
            }
            out.print(para);
            out.write('\n');
            offset += para.length() + 1;
            chapterTitle = false;  // only the first paragraph written after the target
        }
        para = "";
        heading = false;
    }
    void add(const String &s) { para += s; }
    // Offset where the next paragraph will start.
    uint32_t next() {
        flush();
        return offset;
    }
};

bool tagIs(const char *name, size_t n, const char *const *list) {
    for (; *list; list++)
        if (strlen(*list) == n && !strncasecmp(*list, name, n)) return true;
    return false;
}

// Converts one XHTML file. `anchors`: ids to find (the chapter list points
// at them); their offsets come back in `found`.
void htmlToText(const char *doc, Writer &w, const std::vector<String> &anchors, std::vector<uint32_t> &found) {
    static const char *const kBlock[] = {"p", "div", "br", "li", "blockquote", "section", "article", "tr",
                                         "dt", "dd", "pre", "figure", "figcaption", "table", "ul", "ol",
                                         "h1", "h2", "h3", "h4", "h5", "h6", "header", "footer", "aside", nullptr};
    static const char *const kSkip[] = {"head", "script", "style", "svg", "title", nullptr};
    static const char *const kHead[] = {"h1", "h2", "h3", "h4", "h5", "h6", nullptr};
    found.assign(anchors.size(), UINT32_MAX);

    const char *body = strcasestr(doc, "<body");
    const char *p = body ? body : doc;
    bool space = false;  // a space is pending (collapsed whitespace)
    while (*p) {
        if (*p == '<') {
            if (!strncmp(p, "<!--", 4)) {
                const char *end = strstr(p, "-->");
                p = end ? end + 3 : p + strlen(p);
                continue;
            }
            const char *end = strchr(p, '>');
            if (!end) break;
            const bool closing = p[1] == '/';
            const char *name = p + (closing ? 2 : 1);
            size_t n = 0;
            while (name[n] && !isspace((unsigned char)name[n]) && name[n] != '>' && name[n] != '/') n++;
            const char *colon = (const char *)memchr(name, ':', n);  // xhtml:p
            if (colon) {
                n -= colon + 1 - name;
                name = colon + 1;
            }
            if (!closing && tagIs(name, n, kSkip) && end[-1] != '/') {
                // Skip to the matching close tag.
                const String close = "</" + range(name, n);
                const char *c = strcasestr(end, close.c_str());
                p = c ? strchr(c, '>') : nullptr;
                p = p ? p + 1 : end + strlen(end);
                continue;
            }
            if (!anchors.empty() && !closing) {
                const String tag = range(p, end - p + 1);
                const String id = attr(tag, "id");
                for (size_t i = 0; id.length() && i < anchors.size(); i++)
                    if (anchors[i] == id && found[i] == UINT32_MAX) {
                        found[i] = w.next();
                        w.chapterTitle = true;
                    }
            }
            if (tagIs(name, n, kBlock)) {
                w.flush();
                space = false;
                if (!closing && tagIs(name, n, kHead)) w.heading = true;
            } else if (n == 2 && !strncasecmp(name, "hr", 2)) {
                w.flush();
                w.add("*  *  *");
                w.flush();
            } else if (!closing && n == 3 && !strncasecmp(name, "img", 3) && w.para.length()) {
                space = true;
            }
            p = end + 1;
            continue;
        }
        if (isspace((unsigned char)*p)) {
            space = true;
            p++;
            continue;
        }
        if (space && w.para.length()) w.para += ' ';
        space = false;
        if (*p == '&') {
            const char *semi = strchr(p, ';');
            if (semi && semi - p < 12) {
                const String e = decodeEntity(p + 1, semi - p - 1);
                if (e == " ") space = true;
                else w.add(e);
                p = semi + 1;
                continue;
            }
        }
        // A UTF-8 character, normalized.
        size_t i = 0;
        const size_t avail = strnlen(p, 4);
        uint32_t cp = nextUtf8(p, avail, i);
        p += i;
        String extra;
        if (!normalize(cp, extra)) {
            w.para += extra;
            continue;
        }
        if (cp == ' ') {
            space = true;
            continue;
        }
        putUtf8(w.para, cp);
    }
    w.flush();
}

// ---------------------------------------------------------------- cache

void ensureCacheDir() {
    if (!SD.exists(kDir)) SD.mkdir(kDir);
    if (!SD.exists(kCacheDir)) SD.mkdir(kCacheDir);
}

// Opens a file for reading only if it exists (SD.open logs an error otherwise).
File openIfExists(const String &path) { return SD.exists(path) ? SD.open(path) : File(); }

// "<version>\t<source size>\t<title>\t<author>\t<language>"
bool readMeta(const String &file, uint32_t &size, String &title, String *language = nullptr) {
    File f = openIfExists(cachePath(file, "meta"));
    if (!f) return false;
    const String line = f.readStringUntil('\n');
    f.close();
    const int a = line.indexOf('\t'), b = line.indexOf('\t', a + 1), c = line.indexOf('\t', b + 1);
    if (a < 0 || b < 0 || line.substring(0, a).toInt() != kCacheVersion) return false;
    size = line.substring(a + 1, b).toInt();
    title = c < 0 ? line.substring(b + 1) : line.substring(b + 1, c);
    const int d = c < 0 ? -1 : line.indexOf('\t', c + 1);
    if (language) *language = d < 0 ? "" : line.substring(d + 1);
    return true;
}

// A chapter heading in a plain text file ("Chapter 3", "HOOFDSTUK IV", ...).
bool looksLikeHeading(const String &para) {
    if (para.length() > 60 || para.isEmpty()) return false;
    static const char *const kWords[] = {"chapter", "hoofdstuk", "kapitel", "part", "deel", "teil", "book",
                                         "boek", "buch", "prologue", "epilogue", "proloog", "epiloog",
                                         "prolog", "epilog", nullptr};
    const String l = lower(para);
    for (const char *const *w = kWords; *w; w++) {
        const size_t n = strlen(*w);
        if (l.startsWith(*w) && (l.length() == n || l[n] == ' ' || l[n] == '.' || l[n] == ':')) return true;
    }
    return false;
}

}  // namespace

String cachePath(const String &file, const char *ext) { return String(kCacheDir) + "/" + file + "." + ext; }

void remove(const String &file) {
    static const char *const kExts[] = {"txt", "toc", "meta", "pos", "p0", "p1", "p2", "p3",
                                        "p4", "p5", "p6", "p7"};  // page caches as above
    for (const char *ext : kExts) {
        const String p = cachePath(file, ext);
        if (SD.exists(p)) SD.remove(p);
    }
    SD.remove(String(kDir) + "/" + file);
}

// ---------------------------------------------------------------- Converter

struct Converter::Impl {
    String file, title, author, language;
    uint32_t srcSize = 0;
    bool epub = false;
    File src;
    Writer w;
    std::vector<Chapter> toc;
    // EPUB
    std::vector<ZipEntry> dir;
    std::vector<String> spine;  // file names in the zip, reading order
    size_t next = 0;            // next spine item
    struct Target {
        String file, anchor, title;
        int64_t offset = -1;
    };
    std::vector<Target> targets;  // the book's own table of contents
    bool started = false;

    bool open(String &err);
    bool epubStep(String &err);
    bool txtAll(String &err);
    void finish();
};

bool Converter::Impl::open(String &err) {
    epub = lower(file).endsWith(".epub");
    ensureCacheDir();
    w.out = SD.open(cachePath(file, "txt"), FILE_WRITE);
    if (!w.out) {
        err = "Can't write to the SD card.";
        return false;
    }
    title = baseName(file);
    if (!epub) return true;

    if (!readZipDir(src, dir)) {
        err = "Not a valid EPUB file.";
        return false;
    }
    uint32_t len;
    const ZipEntry *ce = findEntry(dir, "META-INF/container.xml");
    char *container = ce ? extract(src, *ce, len) : nullptr;
    String opfPath;
    if (container) {
        String tag;
        if (nextTag(container, "rootfile", 0, tag) >= 0) opfPath = attr(tag, "full-path");
        free(container);
    }
    const ZipEntry *oe = opfPath.length() ? findEntry(dir, opfPath) : nullptr;
    char *opf = oe ? extract(src, *oe, len) : nullptr;
    if (!opf) {
        err = "The EPUB has no contents list (OPF).";
        return false;
    }
    const String opfDir = dirOf(opfPath);
    String tag;
    int at;
    if ((at = nextTag(opf, "dc:title", 0, tag)) >= 0 && textAt(opf, at).length()) title = textAt(opf, at);
    if ((at = nextTag(opf, "dc:creator", 0, tag)) >= 0) author = textAt(opf, at);
    if ((at = nextTag(opf, "dc:language", 0, tag)) >= 0) language = textAt(opf, at);

    struct Item {
        String id, href, type, props;
    };
    std::vector<Item> items;
    for (int i = 0; (i = nextTag(opf, "item", i, tag)) >= 0;)
        items.push_back({attr(tag, "id"), resolve(opfDir, attr(tag, "href")), attr(tag, "media-type"),
                         attr(tag, "properties")});
    String ncxId;
    if (nextTag(opf, "spine", 0, tag) >= 0) ncxId = attr(tag, "toc");
    for (int i = 0; (i = nextTag(opf, "itemref", i, tag)) >= 0;) {
        const String idref = attr(tag, "idref");
        if (attr(tag, "linear") == "no") continue;
        for (const Item &it : items)
            if (it.id == idref) spine.push_back(it.href);
    }
    free(opf);
    if (spine.empty()) {
        err = "The EPUB lists no chapters.";
        return false;
    }

    // Table of contents: EPUB 3 nav document, else EPUB 2 NCX.
    String navPath, ncxPath;
    for (const Item &it : items) {
        if (it.props.indexOf("nav") >= 0) navPath = it.href;
        if (it.id == ncxId || it.type == "application/x-dtbncx+xml") ncxPath = it.href;
    }
    auto addTarget = [&](const String &base, const String &href, const String &label) {
        if (label.isEmpty() || href.isEmpty()) return;
        const int hash = href.indexOf('#');
        Target t;
        t.file = resolve(dirOf(base), hash < 0 ? href : href.substring(0, hash));
        t.anchor = hash < 0 ? "" : href.substring(hash + 1);
        t.title = label;
        targets.push_back(t);
    };
    if (navPath.length()) {
        const ZipEntry *ne = findEntry(dir, navPath);
        char *nav = ne ? extract(src, *ne, len) : nullptr;
        if (nav) {
            const char *toc = strstr(nav, "toc\"");  // epub:type="toc"
            int i = toc ? toc - nav : 0;
            const char *navEnd = strstr(nav + i, "</nav>");
            const int stop = navEnd ? navEnd - nav : (int)len;
            while ((i = nextTag(nav, "a", i, tag)) >= 0 && i < stop) {
                // The label may contain tags (<span>): collect text up to </a>.
                const char *close = strstr(nav + i, "</a>");
                String label;
                for (int j = i; close && j < close - nav;) {
                    if (nav[j] == '<') {
                        const char *gt = strchr(nav + j, '>');
                        j = gt ? gt - nav + 1 : close - nav;
                    } else {
                        label += textAt(nav, j) + " ";
                        while (j < close - nav && nav[j] != '<') j++;
                    }
                }
                label.trim();
                addTarget(navPath, attr(tag, "href"), label);
            }
            free(nav);
        }
    }
    if (targets.empty() && ncxPath.length()) {
        const ZipEntry *ne = findEntry(dir, ncxPath);
        char *ncx = ne ? extract(src, *ne, len) : nullptr;
        if (ncx) {
            for (int i = 0; (i = nextTag(ncx, "text", i, tag)) >= 0;) {
                const String label = textAt(ncx, i);
                String c;
                const int after = nextTag(ncx, "content", i, c);
                if (after < 0) break;
                addTarget(ncxPath, attr(c, "src"), label);
                i = after;
            }
            free(ncx);
        }
    }
    return true;
}

bool Converter::Impl::epubStep(String &err) {
    if (next >= spine.size()) return false;
    const String part = spine[next++];
    const ZipEntry *e = findEntry(dir, part);
    uint32_t len;
    char *doc = e ? extract(src, *e, len) : nullptr;
    if (!doc) return true;  // a missing or odd part: skip it
    std::vector<String> anchors;
    std::vector<size_t> which;
    for (size_t i = 0; i < targets.size(); i++) {
        if (targets[i].file != part || targets[i].offset >= 0) continue;
        if (targets[i].anchor.isEmpty()) {
            targets[i].offset = w.next();
            w.chapterTitle = true;
        } else {
            anchors.push_back(targets[i].anchor);
            which.push_back(i);
        }
    }
    std::vector<uint32_t> found;
    const uint32_t partStart = w.next();
    htmlToText(doc, w, anchors, found);
    for (size_t k = 0; k < which.size(); k++)
        targets[which[k]].offset = found[k] != UINT32_MAX ? found[k] : partStart;
    free(doc);
    return next < spine.size();
}

bool Converter::Impl::txtAll(String &err) {
    const uint32_t n = src.size();
    uint8_t *raw = psAlloc(n);
    if (!raw || src.read(raw, n) != n) {
        free(raw);
        err = "Can't read the file.";
        return false;
    }
    const char *s = (const char *)raw;
    size_t i = 0;
    if (n >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) i = 3;  // BOM
    const bool utf8 = validUtf8(s + i, n - i);
    // Paragraphs: blank-line separated (hard-wrapped lines are joined), or
    // one per line if the file has hardly any blank lines.
    uint32_t lines = 1, blanks = 0;
    for (size_t k = i; k < n; k++) {
        if (s[k] != '\n') continue;
        lines++;
        size_t j = k + 1;
        while (j < n && (s[j] == ' ' || s[j] == '\t' || s[j] == '\r')) j++;
        if (j < n && s[j] == '\n') blanks++;
    }
    const bool blankSeparated = blanks * 20 > lines;
    String line;
    auto endPara = [&]() {
        line.trim();
        if (line.length() && looksLikeHeading(line)) {
            toc.push_back({w.next(), line});
            w.heading = true;
        }
        w.add(line);
        w.flush();
        line = "";
    };
    bool lineBlank = true;
    while (i < n) {
        uint32_t cp = utf8 ? nextUtf8(s, n, i) : cp1252(raw[i++]);
        if (cp == '\r') continue;
        if (cp == '\n') {
            if (!blankSeparated || lineBlank) endPara();
            else line += ' ';
            lineBlank = true;
            continue;
        }
        if (cp == '\t') cp = ' ';
        String extra;
        if (!normalize(cp, extra)) {
            line += extra;
            continue;
        }
        if (cp != ' ') lineBlank = false;
        if (cp == ' ' && (line.isEmpty() || line[line.length() - 1] == ' ')) continue;
        putUtf8(line, cp);
    }
    endPara();
    free(raw);
    return true;
}

void Converter::Impl::finish() {
    w.flush();
    w.out.close();
    if (epub) {
        for (const Target &t : targets)
            if (t.offset >= 0) toc.push_back({(uint32_t)t.offset, t.title});
        std::stable_sort(toc.begin(), toc.end(), [](const Chapter &a, const Chapter &b) { return a.offset < b.offset; });
    }
    File f = SD.open(cachePath(file, "toc"), FILE_WRITE);
    if (f) {
        for (const Chapter &c : toc) {
            String t = c.title;
            t.replace('\t', ' ');
            t.replace('\n', ' ');
            f.printf("%u\t%s\n", (unsigned)c.offset, t.c_str());
        }
        f.close();
    }
    // Page caches of an older conversion no longer fit.
    for (int size = 0; size < 8; size++) {
        const String p = cachePath(file, ("p" + String(size)).c_str());
        if (SD.exists(p)) SD.remove(p);
    }
    f = SD.open(cachePath(file, "meta"), FILE_WRITE);  // last: marks the cache complete
    if (f) {
        title.replace('\t', ' ');
        author.replace('\t', ' ');
        language.replace('\t', ' ');
        language.trim();
        language.toLowerCase();
        f.printf("%d\t%u\t%s\t%s\t%s\n", kCacheVersion, (unsigned)srcSize, title.c_str(), author.c_str(),
                 language.c_str());
        f.close();
    }
}

Converter::Converter(const String &file) {
    File src = SD.open(String(kDir) + "/" + file);
    if (!src) {
        failed = "File not found.";
        return;
    }
    uint32_t size;
    String title;
    if (readMeta(file, size, title) && size == src.size() && SD.exists(cachePath(file, "txt"))) {
        src.close();
        return;  // up to date
    }
    need = true;
    if (src.size() > kMaxSource) {
        failed = "The file is too big.";
        return;
    }
    impl = new Impl;
    impl->file = file;
    impl->src = src;
    impl->srcSize = src.size();
}

Converter::~Converter() {
    if (!impl) return;
    if (impl->w.out) impl->w.out.close();
    if (impl->src) impl->src.close();
    delete impl;
}

bool Converter::step() {
    if (!impl || !failed.isEmpty()) return false;
    if (!impl->started) {
        impl->started = true;
        if (!impl->open(failed)) return false;
        return true;
    }
    const bool more = impl->epub ? impl->epubStep(failed) : impl->txtAll(failed) && false;
    if (!failed.isEmpty()) return false;
    if (more) return true;
    impl->finish();
    impl->src.close();
    return false;
}

float Converter::progress() const {
    if (!impl || !impl->epub || impl->spine.empty()) return 0;
    return (float)impl->next / impl->spine.size();
}

// ---------------------------------------------------------------- loading

Text::~Text() { free(data); }

bool load(const String &file, Text &out) {
    File f = openIfExists(cachePath(file, "txt"));
    if (!f) return false;
    out.len = f.size();
    out.data = (char *)psAlloc(out.len);
    if (!out.data || f.read((uint8_t *)out.data, out.len) != out.len) {
        f.close();
        return false;
    }
    f.close();
    uint32_t size;
    String language;
    if (!readMeta(file, size, out.title, &language)) out.title = baseName(file);
    // No language given (TXT files, some EPUBs): assume English.
    out.english = language.isEmpty() || language.startsWith("en");
    out.language = language;
    out.chapters.clear();
    File t = openIfExists(cachePath(file, "toc"));
    while (t && t.available()) {
        const String line = t.readStringUntil('\n');
        const int tab = line.indexOf('\t');
        if (tab > 0) out.chapters.push_back({(uint32_t)line.substring(0, tab).toInt(), line.substring(tab + 1)});
    }
    if (t) t.close();
    return true;
}

uint32_t savedPosition(const String &file) {
    File f = openIfExists(cachePath(file, "pos"));
    if (!f) return 0;
    const uint32_t p = f.readStringUntil('\n').toInt();
    f.close();
    return p;
}

// The end of the page you are on; its start for a file saved without it.
static uint32_t savedReadTo(const String &file) {
    File f = openIfExists(cachePath(file, "pos"));
    if (!f) return 0;
    const uint32_t start = f.readStringUntil('\n').toInt();
    const uint32_t end = f.readStringUntil('\n').toInt();
    f.close();
    return std::max(start, end);
}

void savePosition(const String &file, uint32_t offset, uint32_t readTo) {
    File f = SD.open(cachePath(file, "pos"), FILE_WRITE);
    if (!f) return;
    f.printf("%u\n%u\n", (unsigned)offset, (unsigned)readTo);
    f.close();
}

// Books opened, most recent first: one file name per line.
String recentPath() { return String(kCacheDir) + "/recent"; }

std::vector<String> recent() {
    std::vector<String> out;
    File f = openIfExists(recentPath());
    while (f && f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.length()) out.push_back(line);
    }
    if (f) f.close();
    return out;
}

void markOpened(const String &file) {
    std::vector<String> list = recent();
    if (!list.empty() && list[0] == file) return;
    list.erase(std::remove(list.begin(), list.end(), file), list.end());
    list.insert(list.begin(), file);
    ensureCacheDir();
    File f = SD.open(recentPath(), FILE_WRITE);
    if (!f) return;
    for (const String &s : list) f.println(s);
    f.close();
}

std::vector<Entry> library() {
    std::vector<Entry> out;
    File d = SD.open(kDir);
    if (!d || !d.isDirectory()) return out;
    for (File f = d.openNextFile(); f; f = d.openNextFile()) {
        if (f.isDirectory()) continue;
        String name = f.name();
        name = name.substring(name.lastIndexOf('/') + 1);
        if (!isBook(name)) continue;
        Entry e{name, baseName(name), -1};
        uint32_t size;
        String title;
        if (readMeta(name, size, title) && size == f.size() && title.length()) e.title = title;
        if (SD.exists(cachePath(name, "pos"))) {
            File t = openIfExists(cachePath(name, "txt"));
            const uint32_t len = t ? t.size() : 0;
            if (t) t.close();
            if (len) e.percent = std::min<uint32_t>(100, (uint64_t)savedReadTo(name) * 100 / len);
        }
        out.push_back(e);
    }
    // Recently opened first, most recent at the top; then the rest by title.
    const std::vector<String> order = recent();
    auto rank = [&](const Entry &e) {
        const auto it = std::find(order.begin(), order.end(), e.file);
        return it == order.end() ? INT32_MAX : (int)(it - order.begin());
    };
    std::sort(out.begin(), out.end(), [&](const Entry &a, const Entry &b) {
        const int ra = rank(a), rb = rank(b);
        if (ra != rb) return ra < rb;
        return strcasecmp(a.title.c_str(), b.title.c_str()) < 0;
    });
    return out;
}

}  // namespace os::book
