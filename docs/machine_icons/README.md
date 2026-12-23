# Machine icons

Generate the launcher's machine pictures from the `.mac` file, instead of
shipping PNGs from mixed sources that never look consistent.

Status: **design**. Nothing is implemented yet.

| File | Contents |
|---|---|
| [MACS.md](MACS.md) | The Mac cases: model numbers, real sizes, colours, default case per emulated model |
| [MONITORS.md](MONITORS.md) | The Apple monitors we draw, the generic monitor, and the screen-to-monitor matching rule |

## Mockup

[Generated Mac icons mockup](https://claude.ai/artifact/3Pmi6gfJzb7R1Lv419ohHZ),
a design canvas private to its owner, has three boards:

- the launcher with generated icons;
- the screen-to-monitor matching;
- the icons at sizes from 48 to 160 px, in both looks.

It uses rough proportions estimated by eye, not the measurements
collected here.

---

## Decisions so far

- **Front view only**, in three looks:
  - **outline:** black-and-white line art;
  - **shaded:** platinum grey, beige or dark grey, with soft strokes;
  - **shaded with an outline:** the same colours with black strokes.
- **The ROM model picks the default case.** One ROM can match several
  real cases, so a cosmetic `case =` key in the `.mac` file overrides it:
  a beige or platinum Plus, a 512K drawn for a 512Ke, an SE with two
  floppies or with a hard disk. Emulation never reads this key. Only
  machines maxivmac really emulates get a case: no SE/30 or IIcx while
  there is no 68030. Default cases are listed in
  [MACS.md](MACS.md#emulated-models--default-case). Values (any letter
  case): `128K`, `512K`, `Plus`, `Plus-platinum`, `SE`, `SE-HD`,
  `SE-FDHD`, `Classic`, `PB100`, `II`.
- **Badges:** a generic fruit shape on Apple machines, a plain nameplate
  on generic monitors.
- **The screen setting picks the monitor.** Standard Apple resolutions get
  the matching Apple monitor. Anything else gets a generic monitor. See
  [MONITORS.md](MONITORS.md#matching-rule).
- **A compact Mac or the PowerBook with a non-native screen** keeps its
  own case, with the built-in screen dark, and stands next to a generic
  external monitor. Third-party large displays existed for the Plus and
  SE (for example the Radius Full Page Display), so this is believable.
- **No keyboard or mouse**, at least for the card icon.
- **Screen contents are drawn as a separate layer** inside each screen
  rectangle. They are not part of the case drawing.

## Drawing model

The code is in [src/launcher/machine_picture.cpp](../../src/launcher/machine_picture.cpp).
To review every picture at once, `bld/<preset>/machine-pictures sheet.svg [size]`
writes a contact sheet of all cases and monitors in all looks.

Every case and monitor is described in real millimetres:

- the outer front face (W × H);
- the visible screen rectangle, relative to the face's top-left corner;
- the bezel or recess around the screen;
- features: floppy slots, badge, grooves, base lip, monitor foot;
- the colour (beige, platinum, dark grey, generic grey).

To compose an icon:

1. Pick the case, and the monitor if any.
2. Stack them: a modular Mac has its monitor on top, centred; a compact
   Mac stands beside its external monitor, bottoms aligned.
3. Scale the whole group to fit the icon, so real proportions hold
   between, say, a Mac II and a Two-Page Display.
4. Draw each part.
5. Draw the screen contents into the screen rectangle(s).

Outer dimensions come from published specs (MACS.md, MONITORS.md).
The positions on the front face are not published. They must be measured
from straight-on photos ([MACS.md, Front geometry](MACS.md#front-geometry-to-measure)),
and the same is needed for the monitors.

## Photos

We have some real monitors (and may get Macs) to photograph. To make a
photo measurable:

- **Shoot straight on.** Put the camera at the height of the screen's
  centre, perpendicular to the front.
- **Stand back and zoom in.** That flattens the perspective, so the front
  edges stay parallel.
- **Include a reference length.** Lay a ruler or tape across the front, or
  rely on the published outer width.
- **Photograph the rear label too.** It gives the real Model No. and
  revision, which settles the *(unverified)* numbers in
  [MONITORS.md](MONITORS.md).
- **Write down** which unit it is, and the photo's file name, in the
  Front geometry tables.

Keep the photos out of the repo (or in a separate reference folder). Only
the measurements go in these docs.

## Screen contents

In order of preference:

1. **A snapshot** of the guest screen, saved only when the user asks for
   it: Ctrl panel › Screenshot ▾ › **Use as launcher icon** (**Remove
   launcher icon** goes back to the stylised desktop). Nothing is captured
   automatically, for privacy and so icons never change by surprise. It is
   stored in the per-user data directory as
   `snapshots/<.mac name>-<hash of its path>.png`, and is ignored if its
   size no longer matches the machine's screen setting. A compact Mac with
   an external monitor shows it on the external monitor. The launcher
   shrinks it by averaging, so a 1-bit desktop reads as grey.
2. **A stylised desktop:** a disk with "?" when the boot disk is missing;
   otherwise a grey black-and-white desktop, or a colour one when the
   screen has colour. System 6 always gets the black-and-white desktop,
   since it draws one even on a colour screen.

The System version comes from the guest INIT: at each boot from a `.mac`
file, the host records the version the INIT reports in
`learned-systems.txt` in the per-user data directory (`~/Library/Application
Support/maxivmac` on macOS), one line per `.mac` file. Until a machine has
booted once with the INIT, its version is unknown and only the screen depth
decides.

## Open questions

- **Icon size.** 96 px is the plan, 128 the alternative. Card height and
  grid columns change with it (see [specs/LAUNCHER.md](../specs/LAUNCHER.md)).
- **Default look:** outline, shaded, or shaded with an outline.
- **The screen-content hint:** a key in the `.mac` file (name and values),
  learned through the INIT, or both. Where would snapshots be stored?
- **Outline look:** should it force monochrome screen contents?
- **Rendering:** draw with ImDrawList every frame, or render once into a
  texture per entry?
- **Twiggy prototypes:** draw them as a 128K, or as their own case?
