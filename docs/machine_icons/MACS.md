# Macs

The cases we draw, and which emulated model uses which case by default.
See [README.md](README.md) for the design and [MONITORS.md](MONITORS.md)
for external displays.

Conventions:

- **Model No.** is the regulatory number on the label (e.g. M0001). Order
  numbers (per configuration) are listed only when they help identify a
  machine.
- Dimensions are **H × W × D**, as published (inches) and in cm.
- *(unverified)* means no source confirmed the value. Check before
  relying on it.
- Front-face geometry (where the screen, slots and badge sit on the
  front) is not published anywhere. It has to be measured from front-view
  photos, scaled by the published width. See
  [Front geometry](#front-geometry-to-measure).

---

## Emulated models → default case

| `MacModel` | `.mac` slug | Default case | Other plausible cases (`case =`) |
|---|---|---|---|
| `Twig43` | Twig43 | Twiggy prototype (drawn as 128K) | — |
| `Twiggy` | Twiggy | Twiggy prototype (drawn as 128K) | — |
| `Mac128K` | Mac128K | Macintosh 128K | 512K |
| `Mac512Ke` | Mac512Ke | Macintosh 512Ke | 512K, 128K |
| `Kanji` | MacPlusKanji | Macintosh Plus | Plus (platinum) |
| `Plus` | Plus | Macintosh Plus (beige) | Plus (platinum), 512Ke |
| `SE` | SE | Macintosh SE (dual floppy) | SE (floppy + HD) |
| `SEFDHD` | SEFDHD | Macintosh SE FDHD | SE |
| `Classic` | Classic | Macintosh Classic | — |
| `PB100` | PB100 | PowerBook 100 | — |
| `II` | II | Macintosh II | — |

`Twig43` is the emulator's name for the Twiggy prototype's "4.3T" ROM. It
is not a separate machine.

There used to be an `IIx` model. It was removed because it was a Mac II
under another name: its ROM file was byte-for-byte the Mac II ROM, and it
ran on the 68020 core. A real IIx needs a 68030 and its own ROM, shared
with the IIcx and SE/30.

Only machines we actually emulate get a case. The SE/30 and IIcx (both
68030) are kept under [Not emulated yet](#not-emulated-yet) so the
research isn't lost.

---

## Compact Macs

All have a built-in 9" monochrome CRT at 512×342 and 72 dpi. The visible
image is about 7.11 × 4.75 in (18.1 × 12.1 cm). That is derived from the
pixel count and the dpi, not measured.

| Case | Model No. | Intro | H × W × D (in) | H × W × D (cm) | Weight | Colour | Front floppy slots |
|---|---|---|---|---|---|---|---|
| Macintosh 128K | **M0001** | 1984-01 | 13.6 × 9.6 × 10.9 | 34.5 × 24.4 × 27.7 | 7.5 kg | Beige | 1 × 400K |
| Macintosh 512K | **M0001W** | 1984-09 | same as 128K | same | 7.5 kg | Beige | 1 × 400K |
| Macintosh 512Ke | **M0001E** (M0001D/ED: "Macintosh ED" for education) | 1986-04 | same as 128K | same | 7.5 kg | Beige | 1 × 800K |
| Macintosh Plus | **M0001A** | 1986-01 | same as 128K | same | 7.5 kg | Beige, platinum from 1987-01 | 1 × 800K |
| Macintosh Plus, Kanji ROM | **M0001A**, same as Plus (order M2503); Japanese back-cover ID J030-1246-B *(unverified)* | 1986 | same as Plus | same | — | as Plus | as Plus |
| Twiggy prototype | M0001 label on a surviving unit; not a product | 1983 | presumably 128K *(unverified)* | — | — | Beige *(unverified)* | 1 × 5.25" Twiggy slot |
| Macintosh SE | **M5010** | 1987-03 | 13.6 × 9.69 × 10.9 | 34.5 × 24.6 × 27.7 | 7.7 kg | Platinum | 2 bays, one above the other; on floppy + HD units the upper slot is plugged and has a drive LED |
| Macintosh SE FDHD | **M5011** | 1989-08 | same as SE | same | 7.7 kg | Platinum | 1 × 1.44 MB (+ HD in the other bay) |
| Macintosh Classic | **M0420** (also M1420; which is more common is unverified) | 1990-10 | 13.2 × 9.7 × 11.2 | 33.5 × 24.6 × 28.4 | 7.3 kg | Platinum *(unverified)* | 1 × 1.44 MB |

Notes:

- EveryMac prints 35.5 cm for the Classic's height. That is a typo:
  13.2 in = 33.5 cm. Wikipedia gives 340 × 250 × 280 mm.
- SE order numbers by configuration: M5900 (2 × 800K), M5910 (800K +
  20 MB), M5355 (800K + 40 MB).

---

## Portables

| Case | Model No. | Intro | H × W × D closed (in) | (cm) | Weight | Colour | Screen | Floppy |
|---|---|---|---|---|---|---|---|---|
| PowerBook 100 | **M1506** | 1991-10 | 1.8 × 11.0 × 8.5 | 4.6 × 27.9 × 21.6 | 2.3 kg | Dark grey | 9" monochrome passive-matrix (FSTN), backlit, 640×400 | None inside; external 1.44 MB drive |

A front view of an open laptop shows the lid and a foreshortened
keyboard deck, so the closed dimensions only fix the width. The lid height
when open is 21.6 cm (the closed depth).

---

## Modular Macs (no built-in screen)

| Case | Model No. | Intro | H × W × D (in) | (cm) | Weight | Colour | Front floppy |
|---|---|---|---|---|---|---|---|
| Macintosh II | **M5000** | 1987-03 | 5.5 × 18.7 × 14.4 | 14 × 47.5 × 36.6 | 10.9 kg | Platinum | 2 bays (1 or 2 × 800K) |

Mac II front, from design write-ups:

- A thick horizontal line runs across the front about 1 in below the top.
- The floppy slots sit in a recessed band, as on the SE.
- The bottom of the front is recessed to leave room for the keyboard.
- There is an inlaid rainbow Apple logo and a printed product name.

The exact position of the logo and slots is *(unverified)*. Check photos.

---

## Not emulated yet

All three have a 68030, which maxivmac does not emulate (see
[MACS.md, emulated models](#emulated-models--default-case)). Kept for when
that changes.

| Case | Model No. | Intro | H × W × D (in) | (cm) | Weight | Colour | Front floppy |
|---|---|---|---|---|---|---|---|
| Macintosh SE/30 (compact) | **M5119** | 1989-01 | 13.6 × 9.69 × 10.9 | 34.5 × 24.6 × 27.7 | 8.8 kg | Platinum *(unverified)* | 1 × 1.44 MB |
| Macintosh IIx (modular) | **M5840** | 1988-09 | same as II | same | 10.9 kg | Platinum | 1 or 2 × 1.44 MB |
| Macintosh IIcx (modular) | **M5650** | 1989-03 | 5.5 × 11.9 × 14.4 | 14 × 30.2 × 36.6 | 6.2 kg | Platinum *(unverified)* | 1 × 1.44 MB |
| Macintosh IIci (modular) | **M5780** | 1989-09 | same as IIcx | same | 6.2 kg | Platinum *(unverified)* | 1 × 1.44 MB |

The IIx, IIcx and SE/30 share one ROM. The IIcx can stand upright or lie
flat.

---

## Front geometry (to measure)

For each case we need, in mm from the top-left of the front face:

- the visible screen rectangle (compacts and portable);
- the bezel or recess around it;
- the floppy slots;
- the badge;
- any grooves or lines.

None of this is published. Measure it from straight-on photos, scaling by
the published width. Record the photo's source next to each row.

| Case | Screen rect (x, y, w, h mm) | Bezel rect | Slots | Badge | Source photo |
|---|---|---|---|---|---|
| 128K / 512K / Plus | TBD | TBD | TBD | TBD | |
| SE / SE FDHD | TBD | TBD | TBD | TBD | |
| Classic | TBD | TBD | TBD | TBD | |
| PowerBook 100 (lid) | TBD | TBD | — | TBD | |
| II | — | — | TBD | TBD | |

The [mockup](README.md#mockup) uses rough estimates for these, done by eye.

---

## Sources

- EveryMac specs: [128K](https://everymac.com/systems/apple/mac_classic/specs/mac_128k.html),
  [512K](https://everymac.com/systems/apple/mac_classic/specs/mac_512k.html),
  [512Ke](https://everymac.com/systems/apple/mac_classic/specs/mac_512ke.html),
  [Plus](https://everymac.com/systems/apple/mac_classic/specs/mac_plus.html),
  [SE](https://everymac.com/systems/apple/mac_classic/specs/mac_se.html),
  [SE FDHD](https://everymac.com/systems/apple/mac_classic/specs/mac_se_fdhd.html),
  [SE/30](https://everymac.com/systems/apple/mac_classic/specs/mac_se30.html),
  [Classic](https://everymac.com/systems/apple/mac_classic/specs/mac_classic.html),
  [PowerBook 100](https://everymac.com/systems/apple/powerbook/specs/mac_powerbook100.html),
  [II](https://everymac.com/systems/apple/mac_ii/specs/mac_ii.html),
  [IIx](https://everymac.com/systems/apple/mac_ii/specs/mac_iix.html),
  [IIcx](https://everymac.com/systems/apple/mac_ii/specs/mac_iicx.html),
  [IIci](https://everymac.com/systems/apple/mac_ii/specs/mac_iici.html)
- Wikipedia: [Macintosh Plus](https://en.wikipedia.org/wiki/Macintosh_Plus) (colour change),
  [Macintosh SE](https://en.wikipedia.org/wiki/Macintosh_SE),
  [SE/30](https://en.wikipedia.org/wiki/Macintosh_SE/30),
  [Classic](https://en.wikipedia.org/wiki/Macintosh_Classic),
  [PowerBook 100](https://en.wikipedia.org/wiki/PowerBook_100),
  [IIcx](https://en.wikipedia.org/wiki/Macintosh_IIcx),
  [Snow White design language](https://en.wikipedia.org/wiki/Snow_White_design_language)
- [Apple-History: SE](https://apple-history.com/se)
- [Low End Mac: Mac II](https://lowendmac.com/1987/mac-ii/)
- [Landsnail: Mac II design](https://landsnail.com/apple/local/design/mac2.html)
- Kanji ROM: [Journal du Lapin](https://journaldulapin.com/2025/05/17/the-lost-japanese-rom-of-the-macintosh-plus-which-isnt-lost-anymore),
  [Hackaday](https://hackaday.com/2025/05/17/the-lost-256-kb-japanese-rom-for-the-macintosh-plus-has-been-found)
- Twiggy prototype: [MacRumors](https://www.macrumors.com/2024/10/03/rare-apple-macintosh-prototype-from-1983/)
