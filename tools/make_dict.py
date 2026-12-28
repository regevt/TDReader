#!/usr/bin/env python3
"""Make the Reader's Dutch <-> English dictionary from WikDict.

WikDict (https://www.wikdict.com) publishes translations taken from
Wiktionary as SQLite files. This script downloads the Dutch -> English and
English -> Dutch ones (about 25 MB together, once, into --work) and writes
four files for the SD card:

    Dict/nl-en.dict  Dict/nl-en.idx   Dutch words, English translations
    Dict/en-nl.dict  Dict/en-nl.idx   English words, Dutch translations

    python3 tools/make_dict.py                # into ./Dict (downloads into ./wikdict)
    python3 tools/make_dict.py --out /media/sd/Dict
    python3 tools/make_dict.py --lookup liep  # print what the device would show

Copy the Dict folder to the root of the SD card. Only Python's standard
library is needed.

The data is from Wiktionary, via WikDict, under CC BY-SA 4.0
(https://creativecommons.org/licenses/by-sa/4.0/); the files made here are
an adaptation of it and fall under the same licence. They are made for your
own use: don't publish them without that credit and licence.

The explanations are in English in both files. WikDict explains Dutch words in
Dutch, so for those the English meaning is taken from the en-nl file (the
translation looked up the other way round); without one there, only the
translation is given.

Formats (all text UTF-8; the device reads them in os/dict.cpp):
  .dict  one record per line, sorted by key (bytes):
         key \\t lemmas \\t body
         key     the word folded (fold() below: lower case, no accents)
         lemmas  keys of the base words this is a form of, comma separated
                 (liep -> lopen), from the irregular forms lists below
         body    lines separated by \\x1f: "H<word> (<part of speech>)" starts
                 an entry, "T<translations> — <meaning>" is one sense
  .idx   first line "TDDICT 1\\t<from>\\t<to>\\t<records>\\t<source>"; then the
         first key of every block of kBlock records and the block's byte
         offset in .dict: key \\t offset
Regular word forms (huizen, werkte, walked) are found by the device itself
(endings taken off by rule); only irregular ones are listed here.
"""
import argparse
import os
import re
import sqlite3
import sys
import urllib.request
from collections import defaultdict

URL = "https://download.wikdict.com/dictionaries/sqlite/2/{}.sqlite3"
BLOCK = 32          # records per index entry
MAX_BODY = 1400     # bytes; longer entries are cut (the dialog pages through them)
MAX_SENSES = 8      # lines per entry
MAX_MEANINGS = 2    # nl-en: English explanations per translation

# Folding, the same as dict.cpp: ASCII lower case, U+00C0..U+017F to plain
# letters, curly apostrophes to '. Other characters are kept as they are.
FOLD = ("a a a a a a ae c e e e e i i i i d n o o o o o × o u u u u y th ss "
        "a a a a a a ae c e e e e i i i i d n o o o o o ÷ o u u u u y th y "
        "a a a a a a c c c c c c c c d d d d e e e e e e e e e e g g g g g g g g "
        "h h h h i i i i i i i i i i ij ij j j k k k l l l l l l l l l l "
        "n n n n n n 'n n n o o o o o o oe oe r r r r r r s s s s s s s s "
        "t t t t t t u u u u u u u u u u u u w w y y y z z z z z z s").split()
assert len(FOLD) == 0x180 - 0xC0


def fold(s):
    out = []
    for ch in s:
        cp = ord(ch)
        if "A" <= ch <= "Z":
            out.append(ch.lower())
        elif 0xC0 <= cp < 0x180:
            out.append(FOLD[cp - 0xC0])
        elif cp in (0x2018, 0x2019):
            out.append("'")
        else:
            out.append(ch)
    return "".join(out)


# The book font's characters (tools/make_font.py): others are left out.
def printable(cp):
    return (0x20 <= cp <= 0x7E or 0xA0 <= cp <= 0x17F or 0x2013 <= cp <= 0x2014 or 0x2018 <= cp <= 0x201A
            or 0x201C <= cp <= 0x201E or cp in (0x2022, 0x2026, 0x2039, 0x203A, 0x20AC))


def clean(s):
    s = "".join(ch for ch in (s or "") if printable(ord(ch)))
    return re.sub(r"\s+", " ", s).strip()


# ---------------------------------------------------------------- irregular forms

# Dutch: infinitive, past singular, past plural, past participle, then any
# other irregular forms (present tense).
NL_VERBS = """
bakken bakte bakten gebakken | bederven bedierf bedierven bedorven | bedriegen bedroog bedrogen bedrogen
beginnen begon begonnen begonnen | begrijpen begreep begrepen begrepen | bergen borg borgen geborgen
bevelen beval bevalen bevolen | bewegen bewoog bewogen bewogen | bidden bad baden gebeden
bieden bood boden geboden | bijten beet beten gebeten | binden bond bonden gebonden
blazen blies bliezen geblazen | blijken bleek bleken gebleken | blijven bleef bleven gebleven
blinken blonk blonken geblonken | braden braadde braadden gebraden | breken brak braken gebroken
brengen bracht brachten gebracht | buigen boog bogen gebogen | denken dacht dachten gedacht
doen deed deden gedaan doe doet | dragen droeg droegen gedragen | drijven dreef dreven gedreven
dringen drong drongen gedrongen | drinken dronk dronken gedronken | druipen droop dropen gedropen
duiken dook doken gedoken | dwingen dwong dwongen gedwongen | eten at aten gegeten
fluiten floot floten gefloten | gaan ging gingen gegaan ga gaat | gelden gold golden gegolden
genezen genas genazen genezen | genieten genoot genoten genoten | geven gaf gaven gegeven
gieten goot goten gegoten | glijden gleed gleden gegleden | glimmen glom glommen geglommen
graven groef groeven gegraven | grijpen greep grepen gegrepen | hangen hing hingen gehangen
hebben had hadden gehad heb hebt heeft | heffen hief hieven geheven | helpen hielp hielpen geholpen
heten heette heetten geheten | houden hield hielden gehouden hou houdt | jagen joeg joegen gejaagd
kiezen koos kozen gekozen | kijken keek keken gekeken | klimmen klom klommen geklommen
klinken klonk klonken geklonken | knijpen kneep knepen geknepen | komen kwam kwamen gekomen
kopen kocht kochten gekocht | krijgen kreeg kregen gekregen | krimpen kromp krompen gekrompen
kruipen kroop kropen gekropen | kunnen kon konden gekund kan kunt kun | lachen lachte lachten gelachen
laden laadde laadden geladen | laten liet lieten gelaten | lezen las lazen gelezen
liegen loog logen gelogen | liggen lag lagen gelegen | lijden leed leden geleden
lijken leek leken geleken | lopen liep liepen gelopen | malen maalde maalden gemalen
melken molk molken gemolken | meten mat maten gemeten | mijden meed meden gemeden
moeten moest moesten gemoeten | mogen mocht mochten gemogen mag | nemen nam namen genomen
prijzen prees prezen geprezen | rijden reed reden gereden | rijzen rees rezen gerezen
roepen riep riepen geroepen | ruiken rook roken geroken | scheiden scheidde scheidden gescheiden
schelden schold scholden gescholden | schenden schond schonden geschonden | schenken schonk schonken geschonken
scheppen schiep schiepen geschapen | scheren schoor schoren geschoren | schieten schoot schoten geschoten
schijnen scheen schenen geschenen | schrijden schreed schreden geschreden | schrijven schreef schreven geschreven
schrikken schrok schrokken geschrokken | schuiven schoof schoven geschoven | slaan sloeg sloegen geslagen sla slaat
slapen sliep sliepen geslapen | slijpen sleep slepen geslepen | sluipen sloop slopen geslopen
sluiten sloot sloten gesloten | smelten smolt smolten gesmolten | smijten smeet smeten gesmeten
snijden sneed sneden gesneden | spijten speet speten gespeten | spinnen spon sponnen gesponnen
splijten spleet spleten gespleten | spreken sprak spraken gesproken | springen sprong sprongen gesprongen
spuiten spoot spoten gespoten | staan stond stonden gestaan sta staat | steken stak staken gestoken
stelen stal stalen gestolen | sterven stierf stierven gestorven | stijgen steeg stegen gestegen
stinken stonk stonken gestonken | strijden streed streden gestreden | strijken streek streken gestreken
treden trad traden getreden | treffen trof troffen getroffen | trekken trok trokken getrokken
vallen viel vielen gevallen | vangen ving vingen gevangen | varen voer voeren gevaren
vechten vocht vochten gevochten | vergeten vergat vergaten vergeten | verliezen verloor verloren verloren
verdwijnen verdween verdwenen verdwenen | vinden vond vonden gevonden | vliegen vloog vlogen gevlogen
vragen vroeg vroegen gevraagd | vreten vrat vraten gevreten | vriezen vroor vroren gevroren
wassen waste wasten gewassen | wegen woog wogen gewogen | werpen wierp wierpen geworpen
werven wierf wierven geworven | weten wist wisten geweten weet | wijken week weken geweken
wijzen wees wezen gewezen | willen wilde wilden gewild wil wilt wou | winden wond wonden gewonden
winnen won wonnen gewonnen | worden werd werden geworden word wordt | wrijven wreef wreven gewreven
zeggen zei zeiden gezegd | zenden zond zonden gezonden | zien zag zagen gezien zie ziet
zijn was waren geweest ben bent is | zingen zong zongen gezongen | zinken zonk zonken gezonken
zitten zat zaten gezeten | zoeken zocht zochten gezocht | zuigen zoog zogen gezogen
zullen zou zouden zal zult zul | zwemmen zwom zwommen gezwommen | zweren zwoer zwoeren gezworen
zwijgen zweeg zwegen gezwegen
"""
# Other Dutch words with irregular forms: base, then the forms.
NL_OTHER = """
stad steden | schip schepen | lid leden | smid smeden | ei eieren | koe koeien | vlo vlooien
goed beter best beste | veel meer meest meeste | weinig minder minst minste | graag liever liefst
"""
# Prefixes: be/ver/ont/her/er/ge- verbs have no ge- in the participle
# (verliep, verlopen); separable ones put it after the prefix (opgelopen).
NL_INSEPARABLE = "be ver ont her er ge mis".split()
NL_SEPARABLE = ("aan af bij binnen door in langs los mee na neer om onder op over samen terug toe uit vast "
                "voor voorbij weg").split()

# English: base, then the irregular forms.
EN_FORMS = """
arise arose arisen | awake awoke awoken | be was were been am is are | bear bore borne born
beat beaten | become became | begin began begun | bend bent | bind bound | bite bit bitten
bleed bled | blow blew blown | break broke broken | breed bred | bring brought | build built
burn burnt | buy bought | catch caught | choose chose chosen | cling clung | come came
creep crept | deal dealt | dig dug | do did done does | draw drew drawn | dream dreamt
drink drank drunk | drive drove driven | eat ate eaten | fall fell fallen | feed fed | feel felt
fight fought | find found | flee fled | fling flung | fly flew flown flies | forbid forbade forbidden
forget forgot forgotten | forgive forgave forgiven | freeze froze frozen | get got gotten
give gave given | go went gone goes | grind ground | grow grew grown | hang hung
have had has | hear heard | hide hid hidden | hold held | keep kept | kneel knelt | know knew known
lay laid | lead led | lean leant | leap leapt | learn learnt | leave left | lend lent | lie lay lain
light lit | lose lost | make made | mean meant | meet met | pay paid | ride rode ridden
ring rang rung | rise rose risen | run ran | say said says | see saw seen | seek sought | sell sold
send sent | shake shook shaken | shine shone | shoot shot | show shown | shrink shrank shrunk
sing sang sung | sink sank sunk | sit sat | slay slew slain | sleep slept | slide slid | sling slung
smell smelt | speak spoke spoken | speed sped | spell spelt | spend spent | spill spilt | spin spun
spit spat | spoil spoilt | spring sprang sprung | stand stood | steal stole stolen | stick stuck
sting stung | stink stank stunk | stride strode stridden | strike struck stricken | string strung
strive strove striven | swear swore sworn | sweep swept | swell swollen | swim swam swum | swing swung
take took taken | teach taught | tear tore torn | tell told | think thought | throw threw thrown
tread trod trodden | understand understood | wake woke woken | wear wore worn | weave wove woven
weep wept | win won | wind wound | withdraw withdrew withdrawn | wring wrung | write wrote written
man men | woman women | child children | foot feet | tooth teeth | mouse mice | goose geese
person people | ox oxen | die dice | good better best | bad worse worst | well better best
many more most | much more most | little less least | far further furthest farther farthest
"""


def groups(table):
    return [g.split() for g in table.replace("\n", " | ").split("|") if g.split()]


def irregular_forms(lang, headwords):
    """form key -> set of base keys (only bases the dictionary has)."""
    forms = defaultdict(set)

    def add(base, form):
        b, f = fold(base), fold(form)
        if b in headwords and f != b:
            forms[f].add(b)

    if lang == "en":
        for g in groups(EN_FORMS):
            for f in g[1:]:
                add(g[0], f)
        return forms
    for g in groups(NL_OTHER):
        for f in g[1:]:
            add(g[0], f)
    for g in groups(NL_VERBS):
        inf, rest = g[0], g[1:]
        for f in rest:
            add(inf, f)
        past, participle = rest[:2], rest[2] if len(rest) > 2 else None
        bare = participle[2:] if participle and participle.startswith("ge") else participle
        for p in NL_INSEPARABLE:  # verliep, verlopen
            if p + inf in headwords and not inf.startswith(p):
                for f in past + ([bare] if bare else []):
                    add(p + inf, p + f)
        for p in NL_SEPARABLE:  # opgelopen (the past is split: liep ... op)
            if participle and p + inf in headwords:
                add(p + inf, p + participle)
    return forms


# ---------------------------------------------------------------- records

def part_of_speech(lexentry):
    # "nld/lopen__verb__1", "eng/run__Verb__1"
    m = re.match(r"[^/]*/.*__(\w+?)__\d+$", lexentry or "")
    return m.group(1).lower() if m else ""


def sense_text(sense):
    return clean(re.sub(r"^\s*\d+\.\s*", "", sense or ""))


# WikDict's names for a part of speech, where the two languages differ.
POS = {"adjc": "adjective", "name": "proper_noun", "interj": "interjection", "prep": "preposition",
       "conj": "conjunction", "num": "numeral", "art": "article"}


def read(db_path):
    """Rows of (lexentry, word, meaning, [translations], score, importance), cleaned."""
    con = sqlite3.connect("file:{}?mode=ro".format(db_path), uri=True)
    for lex, rep, sense, trans, score, imp in con.execute(
            "SELECT lexentry, written_rep, sense, trans_list, score, importance FROM translation"):
        rep = clean(rep)
        trans = list(dict.fromkeys(t for t in (clean(t) for t in (trans or "").split("|")) if t))
        if rep and trans:
            yield lex or "", rep, sense_text(sense), trans, score or 0, imp or 0


def english_meanings(en_nl_path):
    """(Dutch word, English translation) -> [(score, part of speech, meaning in English)], best first."""
    out = defaultdict(list)
    for lex, rep, sense, trans, score, _ in read(en_nl_path):
        for t in trans if sense else ():
            out[(t, rep)].append((score, part_of_speech(lex), sense))
    for senses in out.values():
        senses.sort(key=lambda s: -s[0])
    return out


def lines_as_given(rows):
    """One line per set of translations, with their meanings (en-nl: these are in English)."""
    best, senses = {}, defaultdict(list)
    for sense, trans, score in rows:
        t = ", ".join(trans)
        best[t] = max(best.get(t, 0), score)
        if sense and sense not in senses[t]:
            senses[t].append(sense)
    return ["T" + t + (" — " + "; ".join(senses[t]) if senses[t] else "")
            for t in sorted(best, key=lambda t: -best[t])]


def lines_in_english(word, pos, rows, meanings):
    """nl-en gives the meanings in Dutch. Instead, each translation gets the
    English meaning en-nl has for it as a translation of this same word; the
    translations without one share a line."""
    explained, plain = [], []
    done = set()
    for _, trans, _ in sorted(rows, key=lambda r: -r[2]):
        for t in trans:
            if t in done:
                continue
            done.add(t)
            found = [m for _, p, m in meanings.get((word, t), ()) if not pos or not p or p == POS.get(pos, pos)]
            found = list(dict.fromkeys(found))[:MAX_MEANINGS]
            if found:
                explained.append("T" + t + " — " + "; ".join(found))
            else:
                plain.append(t)
    return explained[:MAX_SENSES - 1] + (["T" + ", ".join(plain)] if plain else [])


def build(db_path, en_nl_path=None):
    """Records of one direction; with `en_nl_path` (for nl-en) the meanings are taken from there."""
    meanings = english_meanings(en_nl_path) if en_nl_path else None
    words = defaultdict(list)  # (word, lexentry) -> [(meaning, translations, score)]
    importance = defaultdict(float)
    for lex, rep, sense, trans, score, imp in read(db_path):
        words[(rep, lex)].append((sense, trans, score))
        importance[(rep, lex)] = max(importance[(rep, lex)], imp)
    by_key = defaultdict(list)  # folded key -> [(importance, word, body lines)]
    for (rep, lex), rows in words.items():
        pos = part_of_speech(lex)
        lines = lines_in_english(rep, pos, rows, meanings) if meanings is not None else lines_as_given(rows)
        head = "H" + rep + (" (" + pos + ")" if pos else "")
        by_key[fold(rep)].append((importance[(rep, lex)], rep, [head] + lines[:MAX_SENSES]))
    records = {}
    for key, entries in by_key.items():
        # The word as written first among same-key words (bank before Bank), then the most important.
        entries.sort(key=lambda e: (e[1] != key, -e[0]))
        body, size = [], 0
        for _, _, lines in entries:
            for ln in lines:
                if size + len(ln.encode()) + 1 > MAX_BODY:
                    break
                body.append(ln)
                size += len(ln.encode()) + 1
        records[key] = body
    return records


def write(records, forms, out_dir, name, source):
    keys = sorted(set(records) | set(forms), key=lambda k: k.encode())
    keys = [k for k in keys if k and "\t" not in k and "\n" not in k]
    idx = ["TDDICT 1\t{}\t{}\t{}\t{}".format(name[:2], name[3:], len(keys), source)]
    offset = 0
    with open(os.path.join(out_dir, name + ".dict"), "wb") as d:
        for i, k in enumerate(keys):
            if i % BLOCK == 0:
                idx.append("{}\t{}".format(k, offset))
            lemmas = ",".join(sorted(forms.get(k, ())))
            line = "{}\t{}\t{}\n".format(k, lemmas, "\x1f".join(records.get(k, []))).encode()
            d.write(line)
            offset += len(line)
    with open(os.path.join(out_dir, name + ".idx"), "wb") as f:
        f.write(("\n".join(idx) + "\n").encode())
    return len(keys), offset


def fetch(work, name):
    path = os.path.join(work, name + ".sqlite3")
    if not os.path.exists(path):
        os.makedirs(work, exist_ok=True)
        print("downloading", URL.format(name))
        urllib.request.urlretrieve(URL.format(name), path + ".part")
        os.replace(path + ".part", path)
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", default="Dict", help="output folder (copy it to the SD card's root)")
    ap.add_argument("--work", default="wikdict", help="where the WikDict files are (downloaded if missing)")
    ap.add_argument("--lookup", help="print the record for a word (after building)")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    for name in ("nl-en", "en-nl"):
        path = fetch(args.work, name)
        # Dutch words: explained in English, from the other file.
        records = build(path, fetch(args.work, "en-nl") if name == "nl-en" else None)
        forms = irregular_forms(name[:2], set(records))
        n, size = write(records, forms, args.out, name, "WikDict (Wiktionary), CC BY-SA 4.0")
        print("{}: {} words, {} irregular forms, {:.1f} MB".format(name, n, len(forms), size / 1e6))
        if args.lookup:
            k = fold(args.lookup)
            if k in records or k in forms:
                print("  {} -> {}".format(k, ",".join(sorted(forms.get(k, ()))) or "-"))
                for ln in records.get(k, []):
                    print("   ", ln)


if __name__ == "__main__":
    sys.exit(main())
