# Video memory

The design of the video memory choice. How it works today is in [VIDEO.md](../features/VIDEO.md) and
[LC.md](../features/LC.md).

## The model

- **The monitor gives the sizes.** A Multiple Scan monitor has several.
- **The video memory gives the most colors at each size.**
- **The user chooses both.** The emulator changes neither, whatever the disk, the monitor or the host.

| Mac | Video memory | Default |
|---|---|---|
| II, II FDHD, IIx, IIcx | 512 KB, 1, 2 or 4 MB, on a card | 4 MB |
| LC | 256 or 512 KB, on the board | 256 KB, as it was sold |
| The others | None: the screen is built in | |

A size of screen fits if its pixels fit in the memory, in 2, 4, 16, 256, thousands (16 bits) or millions (32 bits) of
colors. One that doesn't fit in black and white is an error for a fixed monitor, and isn't offered by a Multiple Scan.

**4 MB is the most** because a Mac II in 24-bit mode can't reach more of a card. A IIx or IIcx reaches 1 MB with 256 colors or
fewer: see [VIDEO.md](../features/VIDEO.md#on-a-iix-and-iicx).

## The file

```json
"video": [ { "memory": "1M", "monitor": { "width": 832, "height": 624 } } ]
```

Each item is what a monitor is plugged into, and its monitor. Everything has a default. It is a list so that a second
monitor won't need a new format; today, it must have exactly one item.

- `monitor` has `width` and `height`, or `"multipleScan": true`, or both.
- `colors`, beside `memory`, is what the Mac starts in. It is rarely useful.
- `screen` stays for a Mac with its own screen. For the others, it is the old way to write the monitor: it still works,
  and saving another choice in the panel replaces it. A file can't have both.

## The text about the screen

It says the best that the Mac can do with its monitor: "512 × 384, 256 colors".

- **Multiple Scan has several sizes,** and a larger one has fewer colors. The text gives the largest that still has 256.
- **A small "i" beside it** lists the largest size for each number of colors, for a Multiple Scan only.
- **The size of the host's screen counts,** and half of it: the Mac is offered both. The text can then change with the
  screen that maxivmac runs on.

In the list of monitors, each amount of memory shows what it gives on the monitor that is chosen.

## When the disk or the PRAM remembers more colors

A real card has code in its ROM, PrimaryInit, that corrects the PRAM. Ours has none, so the reset does it. The ROM of an
LC does it itself. The card only lists the modes that fit, so the System falls back when the mode on its disk isn't there.
