# TDReader

E-book reader firmware for the LilyGO **T-Deck Pro** (4G variant). It starts straight into your
library of EPUB and TXT books on the SD card.

- Three text sizes, chapter list, go to any %, your place saved on every page
- Dutch <> English dictionary: hold a word
- Notes
- SD card over Wi-Fi: add books from a browser
- Light sleep and deep sleep

## Getting started

1. Put `.epub` or `.txt` files in a `Books` folder on a FAT32 formated SD card.
2. Tap a book. The first time, it takes a few seconds to prepare.

## Using it

**Turning pages:** swipe, tap the left or right third, or use Space and Backspace.
The side button (BOOT) goes to the next page.
Press M for text size, chapters and go to. Tap outside the menu, or press Sym + Backspace, to close it.

**Dictionary:** hold a word on the page to look it up, Dutch to English or English to Dutch (the
book's language goes first). Both halves of a word broken over two lines are looked up as one, and
forms like *liep*, *huizen* or *walked* find *lopen*, *huis* and *walk*. Long entries page: tap the
box, swipe on it, or press Space and Backspace. Tap outside it, or press Sym + Backspace, to close it.
Explanations are in English; words without one show just the translation.

**Save** in the dictionary box (or S) adds the word and its first translation to the note *Words* and
closes the box. The note has one word per line with a tab between the two: to get them into Anki,
copy `/Notes/Words.txt` from the SD card (or over Wi-Fi) and import it as tab separated. A note holds
16 KB, many hundreds of words; after that a second one, *Words 2*, is started.

**Notes** are text files in `/Notes`, named after their first line. They save when you go back; hold one to rename or delete it.

**Settings:** Wi-Fi, SD card over Wi-Fi, keyboard light, sleep times, battery info and touch calibration. 

For SD card over Wi-Fi, open `http://tdeck.local` and sign in as `tdeck` with the
password shown on the device.

**Keys:** everything works from the keyboard too, touch can be off. See [KEYBOARD.md](KEYBOARD.md); on the device, Shift + Shift shows the keys.

**Side button (BOOT):**

| | Press | Hold |
| --- | --- | --- |
| On a book page | Next page | Sleep |
| Anywhere else (library, menus, Notes, Settings) | Sleep | Power menu (Sleep / Restart / Power off) |

## Power

After a minute idle the device shows a lock screen and the CPU sleeps until a key or BOOT
(the lock time can be changed in Settings). 
10 minutes after locking it goes into deep sleep, and a key restarts it into the library. 
With the lock set to *Never*, it goes into deep sleep after 30 minutes idle. On USB it stays awake.

While you read, the CPU naps between key presses; the page stays on screen. 
It doesn't nap while the keyboard light is on.

Wi-Fi runs only while Settings is open or SD card over Wi-Fi is on. 
The touch chip is off while touch is switched off and while asleep. 
LoRa, GPS and the 4G modem are always off.

## Dictionary

The dictionary isn't part of the firmware: you make it once on a computer and put it on the SD card.

```bash
python3 tools/make_dict.py
```

The script downloads the Dutch-English and English-Dutch files from
[WikDict](https://www.wikdict.com) (about 25 MB, once) and writes a `Dict` folder (about 12 MB).
Copy that folder to the root of the SD card. It needs only Python 3.

The data comes from [Wiktionary](https://www.wiktionary.org), via WikDict, under
[CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). The files the script makes are
yours to use; if you share them, credit Wiktionary and WikDict and keep that licence.

### On a CrossPoint or CrossDesk reader

The same dictionary works on e-readers with [CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader)
or [CrossDesk](https://github.com/DumbledoreCalrissian/crossdesk-reader), such as the BOOX Picco:

```bash
python3 tools/make_dict.py --stardict
```

1. Copy the `dictionaries` folder (about 32 MB) to the root of the reader's SD card.
2. Choose `nl-en` or `en-nl` in Settings > Reader > Dictionary. It uses one at a time.

## Books

Each book is converted once to plain text and cached in `/Books/.cache`, with chapters from the EPUB's table of contents or from "Chapter" lines in TXT files. Pages are laid out with the font's real character widths. 

The font is Noto Serif (Latin, Latin-1, Latin Extended-A). No PDF, no DRM,
files up to 24 MB.
