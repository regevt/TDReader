# Keyboard control

Everything on TDReader can be done from the keyboard, with touch switched off, and mostly with
one hand.

## The rule

| Keys | Does |
| --- | --- |
| **Space** | Down / next. Next page while reading. |
| **Backspace** | Up / previous. Previous page while reading. |
| **Enter** | OK, select, toggle. Does nothing while reading. |
| **Sym + Enter** | Save and leave, where Enter itself is needed (the note editor, where Enter is a new line). |
| **Sym + Backspace** | Cancel, back, close. Means *No* in a dialog. |
| **Hold Sym** (2 s) | Keyboard light on / off. |
| **Alt + T** | Touch screen on / off. |
| **Shift + Shift** (both held) | Cheat sheet, on any screen. |

- Space and Backspace wrap around at the ends of a list and repeat while held.
- Shift and Sym are sticky: press one, then the key. Pressing it again cancels it.
  Sym acts when it is released, so holding it for the light never leaves Sym on.
- **Alt** turns arrow mode on and off: E / S / F / X are the arrow keys (up, left, right, down) until
  Alt is pressed again or a letter is typed. Space, Backspace and Enter keep it on, so in a note you
  can move, delete and add lines without leaving it.
- Shift + Space just types a space (it used to toggle the light).

## Side button

The side button (BOOT) works along with the keys:

| Screen | Press | Hold |
| --- | --- | --- |
| A book page | Next page | Sleep (0.8 s) |
| Everywhere else, also with a menu or dialog open over the page | Sleep | Power menu (1.5 s) |

While asleep, pressing it wakes the device; that press does not turn the page.

## Letter shortcuts

Letters work as shortcuts only when no text box is being typed in.

| Screen | Keys |
| --- | --- |
| Reading | **M** menu, **C** chapters, **L** library, **N** notes, **S** settings |
| Library | **N** notes, **S** settings, **D** delete the selected book (and its cache), after a Yes/No |
| Notes list | **N** new note, **R** rename, **D** delete |

Books can't be renamed.

## Dialogs

Every question is **Yes / No**, with **No** selected to start with. Space moves between them, Enter
picks, Sym + Backspace is No. The power menu (Sleep / Restart / Power off) works the same way.

In the note editor, Sym + Backspace asks *Discard changes?* (only if the note changed);
Sym + Enter saves and goes back.

The dictionary dialog (hold a word on the page: touch only for now) pages with Space and
Backspace; **S** saves the word to the *Words* note; Enter or Sym + Backspace closes it.

## Text boxes in a menu

A text box inside a menu (such as *Go to %* in the reading menu) is just another item until you
press Enter on it. Then you type; Enter confirms and Sym + Backspace cancels.

## Dropdowns

Enter opens a dropdown. While it is open, Space and Backspace move through the choices, Enter
picks one and Sym + Backspace closes it unchanged.

## Seeing where you are

- The selected item always has a thick black frame. (Not inverted: e-paper's quick refresh leaves a
  large black area gray, with a ghost where it was.) Long lists turn a page to keep it in view.
- While a modifier is waiting for its key, a small **SYM** or **SHIFT** badge sits in the
  bottom-right corner; **ARROWS** while arrow mode is on.

## Cheat sheet

Shift + Shift shows the keys for the current screen first, then the global keys. Space turns its
page; any other key closes it. The library has a small line at the bottom as a reminder:
*Shift + Shift: keys*.

## Touch

Settings has a **Touch screen** switch, saved across restarts. **Alt + T** switches it from any
screen (a short *Touch on* / *Touch off* message confirms it), so touch can always be switched back
on from the keyboard. While touch is off, the touch chip is held in reset (it stops scanning) and
*Calibrate touch* is hidden.

## Build order

1. Foundation: focus groups per screen, the key rule, highlight, modifier badge, Sym long
   press.
2. Reader: library, reading, menu, chapters.
3. Notes.
4. Settings, Wi-Fi picker, power menu.
5. Cheat sheet, library hint line, Touch switch, testing.
