// English hyphenation (Liang's algorithm with the TeX patterns).
#pragma once

#include <stdint.h>

namespace os::hyphen {

constexpr int kMaxWord = 40;  // longer words are not hyphenated

// `word`: `len` ASCII letters (any case). Sets ok[i] = true where a hyphen
// may go after letter i (at least 2 letters before it and 3 after).
// Returns false (and sets nothing) for words it can't handle.
bool points(const char *word, int len, bool *ok);

}  // namespace os::hyphen
