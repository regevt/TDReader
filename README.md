# TDReader

E-book reader firmware for the LilyGO **T-Deck Pro** (4G variant). It starts straight into your
library of EPUB and TXT books on the SD card.

- Three text sizes, chapter list, go to any %, your place saved on every page
- Notes
- SD card over Wi-Fi: add books from a browser
- Light sleep and deep sleep

## Getting started

1. Put `.epub` or `.txt` files in a `Books` folder on a FAT32 formated SD card.
2. Tap a book. The first time, it takes a few seconds to prepare.

## Using it

**Turning pages:** swipe, tap the left or right third, or use Space/Enter and Backspace.
Tap the middle (or press M) for text size, chapters and go to. Tap outside the menu, or press Enter, to close it.

**Notes** are text files in `/Notes`, named after their first line. They save when you go back; hold one to rename or delete it.

**Settings:** Wi-Fi, SD card over Wi-Fi, keyboard light, sleep times, battery info and touch calibration. 

For SD card over Wi-Fi, open `http://tdeck.local` and sign in as `tdeck` with the
password shown on the device.

**Keys:** Shift, Sym and Alt are sticky. Alt + E/S/F/X are arrows; Shift + Space toggles the keyboard light. **BOOT:** tap to sleep, hold for the power menu.

## Power

After a minute idle the device shows a lock screen and the CPU sleeps until a key or BOOT. 
After 1 hours asleep it goes into deep sleep, and a key restarts it into the library. 
Both times can be changed in Settings. 

Wi-Fi runs only while Settings is open or SD card over Wi-Fi is on; 

LoRa, GPS and the 4G modem are always off.

## Books

Each book is converted once to plain text and cached in `/Books/.cache`, with chapters from the EPUB's table of contents or from "Chapter" lines in TXT files. Pages are laid out with the font's real character widths. 

The font is Noto Serif (Latin, Latin-1, Latin Extended-A). No PDF, no DRM,
files up to 24 MB.

## The display

E-paper looks like paper and holds a page without using power, which is why the battery lasts so
long. Its weakness is speed: the ink needs more than half a second to turn fully black.

This firmware started as an attempt to run the screen at 30 frames per second. That turned out to
be impossible without washed-out text or pushing the panel beyond its safe voltage. So the driver
does the opposite: it redraws only what changed, which keeps typing quick, and gives every page
turn a full refresh, so text stays crisp and no ghost of the previous page is left behind.
