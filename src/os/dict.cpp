#include "dict.h"

#include <SD.h>

#include <algorithm>
#include <cstring>

#include "storage.h"

namespace os::dict {

namespace {

// U+00C0..U+017F folded, the same table as tools/make_dict.py.
const char *const kFold[] = {
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",   // C0
    "d", "n", "o", "o", "o", "o", "o", "×", "o", "u", "u", "u", "u", "y", "th", "ss",  // D0
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",   // E0
    "d", "n", "o", "o", "o", "o", "o", "÷", "o", "u", "u", "u", "u", "y", "th", "y",   // F0
    "a", "a", "a", "a", "a", "a", "c", "c", "c", "c", "c", "c", "c", "c", "d", "d",    // 100
    "d", "d", "e", "e", "e", "e", "e", "e", "e", "e", "e", "e", "g", "g", "g", "g",    // 110
    "g", "g", "g", "g", "h", "h", "h", "h", "i", "i", "i", "i", "i", "i", "i", "i",    // 120
    "i", "i", "ij", "ij", "j", "j", "k", "k", "k", "l", "l", "l", "l", "l", "l", "l",  // 130
    "l", "l", "l", "n", "n", "n", "n", "n", "n", "'n", "n", "n", "o", "o", "o", "o",  // 140
    "o", "o", "oe", "oe", "r", "r", "r", "r", "r", "r", "s", "s", "s", "s", "s", "s", // 150
    "s", "s", "t", "t", "t", "t", "t", "t", "u", "u", "u", "u", "u", "u", "u", "u",    // 160
    "u", "u", "u", "u", "w", "w", "y", "y", "y", "z", "z", "z", "z", "z", "z", "s",    // 170
};
static_assert(sizeof kFold / sizeof kFold[0] == 0x180 - 0xC0, "fold table");

uint32_t decode(const char *s, size_t n, size_t &i) {
    const uint8_t c = s[i++];
    if (c < 0x80) return c;
    const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = c & (0x3F >> more);
    for (int k = 0; k < more && i < n; k++) cp = (cp << 6) | (s[i++] & 0x3F);
    return cp;
}

// ---------------------------------------------------------------- files

// One direction: its index in PSRAM (the first key of every block of
// records), and the block last read from the .dict file.
struct Dict {
    explicit Dict(const char *n) : name(n) {}
    const char *name;  // "nl-en"
    bool loaded = false, ok = false;
    char *idx = nullptr;
    std::vector<const char *> keys;
    std::vector<uint32_t> offsets;
    uint32_t size = 0;  // of the .dict file
    File file;          // open during a lookup
    int cached = -1;    // the block in buf
    char *buf = nullptr;
    uint32_t bufLen = 0, bufCap = 0;
};
Dict dicts[] = {Dict("nl-en"), Dict("en-nl")};

String pathOf(const Dict &d, const char *ext) { return String(kDir) + "/" + d.name + ext; }

bool load(Dict &d) {
    if (d.loaded) return d.ok;
    if (!storage::sdAvailable()) return false;  // tried again next time
    d.loaded = true;
    File f = SD.exists(pathOf(d, ".idx")) ? SD.open(pathOf(d, ".idx")) : File();
    if (!f) return false;
    const size_t n = f.size();
    d.idx = (char *)ps_malloc(n + 1);
    const bool read = d.idx && f.read((uint8_t *)d.idx, n) == n;
    f.close();
    if (!read) return false;
    d.idx[n] = 0;
    if (strncmp(d.idx, "TDDICT 1\t", 9) != 0) return false;
    char *p = strchr(d.idx, '\n');
    while (p && *++p) {  // "key\toffset\n"
        char *tab = strchr(p, '\t'), *end = strchr(p, '\n');
        if (!tab || !end || tab > end) break;
        *tab = *end = 0;
        d.keys.push_back(p);
        d.offsets.push_back(strtoul(tab + 1, nullptr, 10));
        p = end;
    }
    File data = SD.exists(pathOf(d, ".dict")) ? SD.open(pathOf(d, ".dict")) : File();
    if (data) d.size = data.size();
    data.close();
    d.ok = !d.keys.empty() && d.size > 0;
    Serial.printf("dict: %s %s, %u blocks\n", d.name, d.ok ? "ready" : "unusable", (unsigned)d.keys.size());
    return d.ok;
}

bool readBlock(Dict &d, int i) {
    if (d.cached == i) return true;
    const uint32_t from = d.offsets[i];
    const uint32_t to = i + 1 < (int)d.offsets.size() ? d.offsets[i + 1] : d.size;
    if (to <= from || !d.file) return false;
    const uint32_t len = to - from;
    if (len + 1 > d.bufCap) {
        char *b = (char *)ps_realloc(d.buf, len + 1);
        if (!b) return false;
        d.buf = b;
        d.bufCap = len + 1;
    }
    if (!d.file.seek(from) || d.file.read((uint8_t *)d.buf, len) != len) {
        d.cached = -1;
        return false;
    }
    d.buf[len] = 0;
    d.bufLen = len;
    d.cached = i;
    return true;
}

// The record for `key`: its base words (comma separated) and its body.
bool find(Dict &d, const String &key, String &lemmas, String &body) {
    if (!d.ok || key.isEmpty()) return false;
    const auto it = std::upper_bound(d.keys.begin(), d.keys.end(), key.c_str(),
                                     [](const char *a, const char *b) { return strcmp(a, b) < 0; });
    if (it == d.keys.begin() || !readBlock(d, it - d.keys.begin() - 1)) return false;
    const char *p = d.buf, *end = d.buf + d.bufLen;
    while (p < end) {
        const char *nl = (const char *)memchr(p, '\n', end - p);
        if (!nl) nl = end;
        const char *t1 = (const char *)memchr(p, '\t', nl - p);
        const char *t2 = t1 ? (const char *)memchr(t1 + 1, '\t', nl - t1 - 1) : nullptr;
        if (t2 && (size_t)(t1 - p) == key.length() && memcmp(p, key.c_str(), key.length()) == 0) {
            lemmas = String(t1 + 1).substring(0, t2 - t1 - 1);
            body = String(t2 + 1).substring(0, nl - t2 - 1);
            return true;
        }
        p = nl + 1;
    }
    return false;
}

// "Hlopen (verb)\x1fTwalk — stappen, gaan\x1f..." into entries.
void parseBody(const String &body, std::vector<Entry> &out) {
    int from = 0;
    while (from < (int)body.length()) {
        int to = body.indexOf('\x1f', from);
        if (to < 0) to = body.length();
        const String line = body.substring(from + 1, to);
        if (body[from] == 'H' || out.empty()) out.push_back({body[from] == 'H' ? line : String(""), {}});
        if (body[from] == 'T') out.back().senses.push_back(line);
        from = to + 1;
    }
}

// The entries for `key` and for the base words its record names (liep ->
// lopen), added to `out` unless already there. `shown`: keys already used.
bool collect(Dict &d, const String &key, std::vector<String> &shown, std::vector<Entry> &out) {
    if (std::find(shown.begin(), shown.end(), key) != shown.end()) return false;
    String lemmas, body;
    if (!find(d, key, lemmas, body)) return false;
    shown.push_back(key);
    const size_t before = out.size();
    parseBody(body, out);
    for (int from = 0; from < (int)lemmas.length();) {
        int to = lemmas.indexOf(',', from);
        if (to < 0) to = lemmas.length();
        const String lemma = lemmas.substring(from, to);
        String l, b;
        if (std::find(shown.begin(), shown.end(), lemma) == shown.end() && find(d, lemma, l, b)) {
            shown.push_back(lemma);
            parseBody(b, out);
        }
        from = to + 1;
    }
    return out.size() > before;
}

// Entries without a part of speech come from the other direction only
// (WikDict's weaker translations): mooie -> "clean".
bool weak(const std::vector<Entry> &entries) {
    for (const Entry &e : entries)
        if (e.head.indexOf('(') >= 0) return false;
    return true;
}

// ---------------------------------------------------------------- word forms

// Candidates: base forms a word may be, most likely first. Only the
// letters matter here (keys are folded: lower case, no accents).
struct Cands {
    std::vector<String> v;
    void add(const String &s) {
        if (s.length() >= 2 && std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
    }
};

bool vowel(char c) { return c && strchr("aeiou", c); }
bool consonant(char c) { return c >= 'a' && c <= 'z' && !vowel(c); }
// `s` ends with `e`, with at least two letters before it.
bool ends(const String &s, const char *e) { return s.length() >= strlen(e) + 2 && s.endsWith(e); }
String cut(const String &s, int n) { return s.substring(0, s.length() - n); }

// Dutch: a stem that lost an ending starting with a vowel (-en, -e, -er):
// katten -> kat, huizen -> huis, brieven -> brief, bomen -> boom, lezen -> lees.
void nlSpelling(const String &s, Cands &c) {
    const int n = s.length();
    if (n < 2) {
        c.add(s);
        return;
    }
    if (s[n - 1] == s[n - 2] && consonant(s[n - 1])) c.add(cut(s, 1));  // a short vowel: katten
    String t = s;
    if (s[n - 1] == 'z') t = cut(s, 1) + "s";
    if (s[n - 1] == 'v') t = cut(s, 1) + "f";
    // One vowel before one consonant was long (an open syllable): spelt
    // double in the base word, so that comes first (bomen -> boom, not bom).
    const String *both[] = {&t, &s};
    for (const String *x : both) {
        const int m = x->length();
        if (m >= 2 && consonant((*x)[m - 1]) && vowel((*x)[m - 2]) && (*x)[m - 2] != 'i' &&
            (m < 3 || !vowel((*x)[m - 3])))
            c.add(x->substring(0, m - 1) + (*x)[m - 2] + (*x)[m - 1]);
    }
    c.add(t);
    c.add(s);
}

// Dutch: infinitives for a verb stem: werk -> werken, loop -> lopen,
// geef -> geven, lees -> lezen, zit -> zitten, ga -> gaan, doe -> doen.
void nlInfinitives(const String &stem, Cands &c) {
    const int n = stem.length();
    if (n < 2) return;
    const char last = stem[n - 1];
    c.add(stem + "en");
    String b = stem;  // a double vowel before one consonant is single in the infinitive
    if (n >= 3 && consonant(last) && stem[n - 2] == stem[n - 3] && vowel(stem[n - 2])) b = stem.substring(0, n - 2) + last;
    String v = b;  // f and s are voiced: v and z
    if (last == 'f') v = cut(b, 1) + "v";
    if (last == 's') v = cut(b, 1) + "z";
    c.add(b + "en");
    c.add(v + "en");
    if (consonant(last) && vowel(stem[n - 2]) && (n < 3 || !vowel(stem[n - 3]))) c.add(stem + last + "en");
    if (vowel(last)) {
        c.add(stem + "n");
        c.add(stem + last + "n");
    }
}

void dutch(const String &w, Cands &c, int depth = 0) {
    const int n = w.length();
    // Nouns and adjectives.
    if (ends(w, "'s")) c.add(cut(w, 2));            // auto's
    if (ends(w, "s")) c.add(cut(w, 1));             // tafels
    if (ends(w, "eren")) c.add(cut(w, 4));          // kinderen
    if (ends(w, "en")) nlSpelling(cut(w, 2), c);    // huizen, katten
    if (ends(w, "e")) nlSpelling(cut(w, 1), c);     // mooie, grote
    if (ends(w, "ste")) c.add(cut(w, 3));           // mooiste
    if (ends(w, "st")) c.add(cut(w, 2));            // mooist
    if (ends(w, "er")) nlSpelling(cut(w, 2), c);    // groter
    if (ends(w, "ers")) nlSpelling(cut(w, 3), c);   // groters
    for (const char *e : {"etjes", "etje", "pjes", "pje", "jes", "je"})
        if (ends(w, e)) c.add(cut(w, strlen(e)));    // bloemetje, boompje, huisje
    for (const char *e : {"tjes", "tje"}) {
        if (!ends(w, e)) continue;
        const String r = cut(w, strlen(e));         // stoeltje, autootje
        c.add(r);
        if (r.length() >= 3 && r[r.length() - 1] == r[r.length() - 2] && vowel(r[r.length() - 1])) c.add(cut(r, 1));
    }
    for (const char *e : {"kjes", "kje"})
        if (ends(w, e)) c.add(cut(w, strlen(e)) + "g");  // koninkje -> koning
    // Verbs: the stem, then infinitives from it.
    std::vector<String> stems = {w};
    if (ends(w, "t")) stems.push_back(cut(w, 1));                    // loopt, werkt
    for (const char *e : {"ten", "den", "te", "de"})
        if (ends(w, e)) stems.push_back(cut(w, strlen(e)));         // werkte(n), woonde(n)
    if (n >= 5 && w.startsWith("ge")) {
        if (w.endsWith("t") || w.endsWith("d")) stems.push_back(w.substring(2, n - 1));  // gewerkt, gewoond
        if (w.endsWith("en")) c.add(w.substring(2));                // gelopen
    }
    for (const String &s : stems) {
        if (&s != &stems[0]) c.add(s);
        nlInfinitives(s, c);
    }
    // A participle with a prefix before its ge-: opgelopen -> oplopen.
    for (int p = 2; depth == 0 && p + 4 <= n; p++) {
        if (w[p] != 'g' || w[p + 1] != 'e') continue;
        const String without = w.substring(0, p) + w.substring(p + 2);
        c.add(without);
        dutch(without, c, 1);
    }
}

// English: walked -> walk, loved -> love, stopped -> stop, cities -> city.
void englishStem(const String &s, Cands &c) {
    c.add(s);
    const int n = s.length();
    if (n >= 3 && s[n - 1] == s[n - 2] && consonant(s[n - 1])) c.add(cut(s, 1));
}

void english(const String &w, Cands &c) {
    if (ends(w, "'s")) c.add(cut(w, 2));
    if (ends(w, "s'")) c.add(cut(w, 2));
    if (ends(w, "ies")) c.add(cut(w, 3) + "y");
    if (ends(w, "ves")) {
        c.add(cut(w, 3) + "f");
        c.add(cut(w, 3) + "fe");
    }
    if (ends(w, "es")) c.add(cut(w, 2));
    if (ends(w, "s")) c.add(cut(w, 1));
    if (ends(w, "ied")) c.add(cut(w, 3) + "y");
    if (ends(w, "ed")) {
        englishStem(cut(w, 2), c);
        c.add(cut(w, 1));
    }
    if (ends(w, "ing")) {
        englishStem(cut(w, 3), c);
        c.add(cut(w, 3) + "e");
    }
    if (ends(w, "iest")) c.add(cut(w, 4) + "y");
    if (ends(w, "ier")) c.add(cut(w, 3) + "y");
    if (ends(w, "est")) {
        englishStem(cut(w, 3), c);
        c.add(cut(w, 2));
    }
    if (ends(w, "er")) {
        englishStem(cut(w, 2), c);
        c.add(cut(w, 1));
    }
    if (ends(w, "ily")) c.add(cut(w, 3) + "y");
    if (ends(w, "ly")) c.add(cut(w, 2));
}

// ---------------------------------------------------------------- words

bool apostrophe(uint32_t cp) { return cp == '\'' || cp == 0x2019 || cp == 0x2018; }
bool letter(uint32_t cp) {
    return (cp < 0x80 && isalnum(cp)) || (cp >= 0xC0 && cp < 0x2000 && cp != 0xD7 && cp != 0xF7);
}

// Without the punctuation around it ("„Huis," -> "Huis"); an apostrophe
// starting it is kept ('s avonds).
String trim(const String &w) {
    const char *s = w.c_str();
    const size_t n = w.length();
    size_t a = 0, b = 0;  // the bytes kept: [a, b)
    bool started = false;
    for (size_t i = 0; i < n;) {
        const size_t at = i;
        const uint32_t cp = decode(s, n, i);
        if (letter(cp)) {
            if (!started) a = at;
            started = true;
            b = i;
        } else if (!started && apostrophe(cp) && i < n) {
            size_t j = i;
            if (letter(decode(s, n, j))) {
                a = at;
                started = true;
            }
        }
    }
    return started ? w.substring(a, b) : String("");
}

}  // namespace

String fold(const String &w) {
    String out;
    out.reserve(w.length());
    const char *s = w.c_str();
    const size_t n = w.length();
    for (size_t i = 0; i < n;) {
        const size_t at = i;
        const uint32_t cp = decode(s, n, i);
        if (cp < 0x80) out += (char)(cp >= 'A' && cp <= 'Z' ? cp + 32 : cp);
        else if (cp >= 0xC0 && cp < 0x180) out += kFold[cp - 0xC0];
        else if (cp == 0x2018 || cp == 0x2019) out += '\'';
        else
            for (size_t k = at; k < i; k++) out += s[k];
    }
    return out;
}

bool available() {
    if (!storage::sdAvailable()) return false;
    for (Dict &d : dicts)
        if (load(d)) return true;
    return false;
}

Result lookup(const String &word, const String &part, const String &bookLanguage) {
    Result r;
    String lang = bookLanguage;
    lang.toLowerCase();
    const bool englishFirst = lang.startsWith("en");
    Dict *order[2] = {&dicts[englishFirst ? 1 : 0], &dicts[englishFirst ? 0 : 1]};
    for (Dict *d : order)
        if (load(*d)) d->file = SD.open(pathOf(*d, ".dict"));

    // The word as written, without a starting apostrophe, then the part pressed.
    std::vector<String> keys;
    for (const String &w : {word, part}) {
        String k = fold(trim(w));
        while (k.length() && k[0] == '\'') {
            if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
            k = k.substring(1);
        }
        if (k.length() && std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
    }

    // The word as written, in either dictionary; then its base forms (by
    // rule) in that dictionary, or in either if it wasn't there as written.
    constexpr int kMaxRecords = 3;
    Dict *hit = nullptr;
    std::vector<String> shown;
    std::vector<Entry> exact, bases;
    for (const String &k : keys)
        for (Dict *d : order)
            if (!hit && d->ok && collect(*d, k, shown, exact)) hit = d;
    for (const String &k : keys) {
        for (Dict *d : order) {
            if (!d->ok || (hit && d != hit) || (int)shown.size() >= kMaxRecords) continue;
            Cands c;
            if (d->name[0] == 'n') dutch(k, c);
            else english(k, c);
            for (const String &cand : c.v) {
                if ((int)shown.size() >= kMaxRecords) break;
                // A word found as written gets only shorter base words (de -> not Deen).
                if (cand == k || (!exact.empty() && !weak(exact) && cand.length() >= k.length())) continue;
                if (collect(*d, cand, shown, bases)) hit = d;
            }
        }
    }
    if (hit) {
        r.found = true;
        r.from = String(hit->name).substring(0, 2);
        r.to = String(hit->name).substring(3);
        const bool basesFirst = exact.empty() || (weak(exact) && !bases.empty());
        r.entries = basesFirst ? bases : exact;
        for (const Entry &e : basesFirst ? exact : bases) r.entries.push_back(e);
    }
    for (Dict *d : order) {
        if (d->file) d->file.close();
        d->cached = -1;  // the file may change while the card is out
    }
    return r;
}

}  // namespace os::dict
