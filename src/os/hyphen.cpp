#include "hyphen.h"

#include <ctype.h>
#include <string.h>

namespace os::hyphen {

namespace {

struct Pattern {
    const char *key;     // letters, '.' at the word's edges
    const char *digits;  // one per gap, key length + 1
};

#include "hyphen_en.inc"

constexpr int kCount = sizeof kPatterns / sizeof kPatterns[0];
constexpr int kLeftMin = 2, kRightMin = 3;

// The pattern whose letters are exactly s[0..n), or nullptr.
const Pattern *find(const char *s, int n) {
    int lo = 0, hi = kCount - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const char *k = kPatterns[mid].key;
        int c = strncmp(k, s, n);
        if (c == 0) c = k[n] ? 1 : 0;  // longer key sorts after
        if (c == 0) return &kPatterns[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

bool fromException(const char *lower, int len, bool *ok) {
    for (const char *e : kExceptions) {
        int i = 0, j = 0;
        bool hy[kMaxWord] = {};
        for (; e[j] && i < len; j++) {
            if (e[j] == '-') {
                if (i > 0) hy[i - 1] = true;
            } else if (e[j] == lower[i]) {
                i++;
            } else {
                break;
            }
        }
        if (i == len && !e[j]) {
            memcpy(ok, hy, len);
            return true;
        }
    }
    return false;
}

}  // namespace

bool points(const char *word, int len, bool *ok) {
    if (len < kLeftMin + kRightMin || len > kMaxWord) return false;
    char w[kMaxWord + 3];
    w[0] = '.';
    for (int i = 0; i < len; i++) {
        if (!isalpha((unsigned char)word[i])) return false;
        w[i + 1] = tolower((unsigned char)word[i]);
    }
    w[len + 1] = '.';
    const int n = len + 2;
    memset(ok, 0, len);
    if (fromException(w + 1, len, ok)) return true;
    uint8_t v[kMaxWord + 3] = {};  // v[g]: the value of the gap before w[g]
    for (int i = 0; i < n; i++) {
        for (int k = 1; k <= kMaxPattern && i + k <= n; k++) {
            const Pattern *p = find(w + i, k);
            if (!p) continue;
            for (int g = 0; g <= k; g++) {
                const uint8_t d = p->digits[g] - '0';
                if (d > v[i + g]) v[i + g] = d;
            }
        }
    }
    // The gap after letter m (word index) is the gap before w[m + 2].
    for (int m = kLeftMin - 1; m < len - kRightMin; m++) ok[m] = v[m + 2] & 1;
    return true;
}

}  // namespace os::hyphen
