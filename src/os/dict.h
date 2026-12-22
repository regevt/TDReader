// Dictionary: Dutch -> English and English -> Dutch, from /Dict on the SD
// card. The files are made on a computer with tools/make_dict.py (data from
// Wiktionary, via WikDict, CC BY-SA 4.0); the script describes the format.
//
// A word is looked up as written (capitals and accents ignored), then, if
// that fails, with its endings taken off by rule (huizen -> huis, werkte ->
// werken, walked -> walk). Irregular forms (liep -> lopen) are in the files.
#pragma once

#include <Arduino.h>

#include <vector>

namespace os::dict {

constexpr const char *kDir = "/Dict";
constexpr const char *kCredit = "Wiktionary, via WikDict (CC BY-SA 4.0)";

struct Entry {
    String head;                  // "lopen (verb)"
    std::vector<String> senses;   // "walk — stappen, gaan"
};

struct Result {
    bool found = false;
    String from, to;  // "nl", "en": the dictionary it was found in
    std::vector<Entry> entries;
};

// Is there a dictionary on the card?
bool available();

// Looks up `word` (as on the page: punctuation around it is ignored). With
// `part` (one piece of a hyphenated word, the one pressed) that is tried
// when the whole word isn't found. `bookLanguage` ("nl", "en-GB", "" for
// unknown) picks the dictionary tried first.
Result lookup(const String &word, const String &part, const String &bookLanguage);

// The key a word is filed under: lower case, accents off ("Één" -> "een").
String fold(const String &word);

}  // namespace os::dict
