# Monitors

The external displays we draw, and how the `screen =` setting picks one.
See [README.md](README.md) for the design and [MACS.md](MACS.md) for the
computers.

Conventions:

- **Key** (e.g. `rgb13`) is our own identifier, and the only one code
  uses. Apple's numbers are for information only, so a wrong one costs
  nothing in code. We still don't make any up: a number that looks
  official gets copied around as if it were real. An unconfirmed number
  stays marked *(unverified)* until someone reads it off a real label.
- **Model No.** lists the 1987-era order number (e.g. M0401). Some
  monitors also have a later number on the rear label (e.g. M1297). Both
  are given where known.
- Dimensions are **H × W × D** in inches, with cm converted from them.
- **Image** is the visible picture area. When a source gives only the dpi,
  it is computed as pixels ÷ dpi and marked *derived*.
- *(unverified)* means only one source, or none, confirms the value.
  Model numbers are the weakest data. Some sites copy part numbers between
  pages.
- Case colour: no source states it for any of these monitors. All are
  assumed platinum *(unverified)*.

---

## Monitors we draw

| Key | Official name | Model No. | Intro | Resolution / colour | CRT / viewable | Image (in) | H × W × D (in) | (cm) | Weight |
|---|---|---|---|---|---|---|---|---|---|
| `hires-mono` | Apple High-Resolution Monochrome Monitor | **M0400** | 1987-03 (shipped 1987-05) | 640×480, mono/grayscale (up to 8-bit gray, depending on the card) | 12" / 11" | 8.4 × 6.3 (measured) | 10 × 12.2 × 14.4 | 25.4 × 31.0 × 36.6 | 7.7 kg |
| `rgb13` | AppleColor High-Resolution RGB Monitor | **M0401** (later label M1297) | 1987-03 | 640×480 colour, Trinitron | 13" / 12.8" | ~9.3 × 7.0 (derived, 69 dpi) | 11 × 13.5 × 16 | 27.9 × 34.3 × 40.6 | 20 kg |
| `portrait` | Macintosh Portrait Display | **M0404** (Rev B: M1030) | 1989-03 | 640×870 grayscale, 80 dpi | 15" / 14.2" | 8.0 × 10.9 | 13.1 × 11.5 × 14.9 | 33.3 × 29.2 × 37.8 | 15.9 kg |
| `twopage` | Macintosh Two-Page Monochrome Display | **M0402** (Rev B: M1025) | 1989-03 | 1152×870 mono, 77 dpi | 21" / 19" | 15.0 × 11.3 | 19.1 × 19.6 × 18.6 | 48.5 × 49.8 × 47.2 | 27 kg |
| `rgb12` | Macintosh 12" RGB Display | **M1296** *(unverified)* | 1990-10 | 512×384 colour, 64 dpi | 12" / 11.5" | 8.0 × 6.0 | 10.2 × 12.2 × 14.4 | 25.9 × 31.0 × 36.6 | 10.9 kg |
| `color16` | Macintosh 16" Color Display | **M1298** (order M1044LL/A) | 1991-10 | 832×624 colour, 70 dpi, Trinitron | 16" (EveryMac: 17") | 11.9 × 8.9 | 16.5 × 16 × 17.6 | 41.9 × 40.6 × 44.7 | 21.3 kg |
| `color21` | Macintosh 21" Color Display | label M3502 *(unverified)*, order M5812 | 1991-10 | 1152×870 colour | 21" / 19" (EveryMac: 18.25") | ~14.6 × 11.0 (derived, 79 dpi) | 18.5 × 19.6 × 20.9 | 47.0 × 49.8 × 53.1 | 36.1 kg |
| `generic` | Generic third-party monitor | — | — | any other size | sized from the resolution (below) | — | — | — | — |

The ones a Mac II owner most often had were `hires-mono` and `rgb13`
(1987). Next came `portrait` and `twopage` (1989, each with its own NuBus
card), then `color16` and `color21` (1991).

Two notes on the source data:

- Apple's spec page gives the 12" RGB's size as "12.2 H × 14.4 W × 10.2 D".
  That is probably transposed. The table uses Low End Mac's order.
- Low End Mac lists M0401 for the 12" RGB. That number belongs to the
  13" AppleColor, so it is likely a copy error.

### Not drawn (for now)

The monitors below are known but not drawn yet. Each duplicates a
resolution that is already covered.

| Name | Model No. | Intro | Resolution | H × W × D (in) | Why not |
|---|---|---|---|---|---|
| Macintosh 12" Monochrome Display | M1050 *(unverified)* | 1990 | 640×480 gray | 10.2 × 12.2 × 14.4 | same resolution as `hires-mono` |
| Macintosh Color Display (14") | M1212 | 1992 | 640×480 colour | 13 × 13.4 × 14 | same resolution as `rgb13`, later era |
| Apple Basic Color Monitor | M9103 or M1595 *(unverified)* | 1993 | 640×480 colour | 12.9 × 14.5 × 15.2 | same |
| Apple Color Plus 14" Display | M1787 *(unverified)* | 1993 | 640×480 colour | 14.2 × 14.2 × 16 | same |
| Performa Display | — | 1992 | 640×480 colour | 12.75 × 13.9 × 14.75 | same |
| AudioVision 14 Display | M2001 *(unverified)* | 1993 | 640×480 colour | 15.2 × 13.4 × 16.6 | same |

---

## Matching rule

The input is the `screen = WxHxD` setting, or the model's default screen.
D is bits per pixel.

| Screen | Monitor |
|---|---|
| 640×480, D = 1 | `hires-mono` |
| 640×480, D > 1 | `rgb13` |
| 512×384 | `rgb12` |
| 640×870 | `portrait` |
| 832×624 | `color16` |
| 1152×870, D = 1 | `twopage` |
| 1152×870, D > 1 | `color21` |
| anything else | `generic` |

1024×768 is a common emulator setting, but no Apple monitor of the
1987–93 era had that fixed resolution. The first was the Multiple Scan 17
in 1994. So 1024×768 gets `generic`.

A built-in screen at its native size is not matched against this table:

| Model | Native screen |
|---|---|
| compact Macs | 512×342 |
| PowerBook 100 | 640×400 |

A compact Mac or the PowerBook with any other size gets the generic
monitor next to it, and its own screen is drawn dark.

---

## Generic monitor

A third-party monitor with no specific model. It is drawn in a cooler grey
than Apple's platinum, with a plain nameplate instead of a logo, so it
reads as "not Apple".

It is sized from the resolution, assuming roughly 72–80 dpi like the
period's Apple monitors:

- image width ≈ W / 76 in, image height ≈ H / 76 in;
- case = image + a bezel of ~1.2 in on the sides and top, and a ~2.5 in
  chin;
- a neck-and-foot stand, unlike the Apple monitors, which sit flat on the
  CPU.

The mockup scales more gently, about W^0.55, so that very large screens
don't dwarf the CPU. Which of the two to keep is an open question in the
README.

---

## Front geometry (to measure)

As for the Macs, this is in mm from the top-left of the front face. The
Apple monitors will be measured from photos of real units (see
[README.md, Photos](README.md#photos)). The generic monitor is ours to
design.

| Key | Screen rect (x, y, w, h mm) | Bezel rect | Badge | Foot / stand (w × h mm) | Label read (Model No.) | Source photo |
|---|---|---|---|---|---|---|
| `hires-mono` | TBD | TBD | TBD | TBD | | |
| `rgb13` | TBD | TBD | TBD | TBD | | |
| `portrait` | TBD | TBD | TBD | TBD | | |
| `twopage` | TBD | TBD | TBD | TBD | | |
| `rgb12` | TBD | TBD | TBD | TBD | | |
| `color16` | TBD | TBD | TBD | TBD | | |
| `color21` | TBD | TBD | TBD | TBD | | |
| `generic` | from resolution | screen + 30 mm sides/top, 65 mm chin | centred nameplate in the chin | neck + foot | — | — |

---

## Sources

- Apple Tech Specs:
  [Hi-Res Mono](https://support.apple.com/en-us/112396),
  [AppleColor RGB](https://support.apple.com/en-us/112395),
  [Portrait](https://support.apple.com/en-us/112401),
  [Two-Page](https://support.apple.com/en-us/112405),
  [12" RGB](https://support.apple.com/en-us/112397),
  [12" Mono](https://support.apple.com/en-us/112404),
  [21" Color](https://support.apple.com/en-us/112399),
  [Macintosh Color Display](https://support.apple.com/en-us/112398),
  [Basic Color](https://support.apple.com/en-us/112394),
  [Color Plus 14](https://support.apple.com/en-us/112393),
  [Performa Display](https://support.apple.com/en-us/112402),
  [AudioVision 14](https://support.apple.com/en-us/112392),
  [Multiple Scan 17](https://support.apple.com/en-us/112389)
- [Mac II announcement, 2 Mar 1987 (Usenet repost)](https://groups.google.com/g/net.sources.mac/c/yYTPsK9AxEM)
- [Computer History Museum: M0400](https://www.computerhistory.org/collections/catalog/102667054)
- Low End Mac:
  [AppleColor 13"](https://lowendmac.com/1987/13-applecolor-high-resolution-monitor/),
  [Hi-Res Mono](https://lowendmac.com/1989/apple-high-resolution-monochrome-monitor/),
  [Portrait](https://lowendmac.com/1989/macintosh-portrait-display/),
  [Two-Page](https://lowendmac.com/1989/macintosh-two-page-monochrome-display/),
  [12" RGB](https://lowendmac.com/1990/macintosh-12-rgb-display/),
  [12" Mono](https://lowendmac.com/1990/macintosh-12-monochrome-display/)
- EveryMac:
  [Hi-Res Mono](https://everymac.com/monitors/apple/classic_monitors/specs/apple_highres_mono.html),
  [16" Color](https://www.everymac.com/monitors/apple/classic_monitors/specs/apple_mac_16_color.html),
  [21" Color](https://www.everymac.com/monitors/apple/classic_monitors/specs/apple_mac_21_color.html)
- [Herb Johnson's Mac monitor list](https://retrotechnology.com/herbs_stuff/macmons.txt) (warns that it "may have errors")
- [Applefritter: M1298](https://applefritter.com/content/macintosh-16-inch-color-display-model-no-m1298)
- [Wikipedia: Apple displays](https://en.wikipedia.org/wiki/Apple_displays)
