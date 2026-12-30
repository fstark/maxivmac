# UI — Manual Validation Test Plan

Tests derived from [UI.md](UI.md).  Mark **PASS** / **FAIL** / **SKIP**.

Pre-requisites: build with `cmake --preset macos && cmake --build --preset macos`.
Launch without arguments unless stated otherwise.

---

## A. Launcher

| #   | Test | Expected |
|-----|------|----------|
| A1  | Launch without arguments. | The launcher shows your Macs and the templates on shelves. The Mac used last is selected, and its card is on the right. |
| A2  | Double-click a Mac, or select it and press Return. | It starts in its own window. The launcher stays open, and shows that it is on. |
| A3  | Click **Show** on a Mac that is on. | Its window comes to the front. |
| A4  | Select a Mac with a missing ROM or image. | **Start** is gray, and the card says what is missing. |
| A5  | Launch with `--model Plus`. | Boots directly to windowed state; no launcher. |
| A6  | Launch with the path of a `.mac` folder, or of a plain `.mac` file. | Boots directly; no launcher. |
| A7  | Click **Try it** on a template, change something, close the Mac, and try it again. | The change is gone. |
| A8  | Click **Make it mine** on a template. | A new Mac is on your shelf, and keeps its changes. |
| A9  | **Duplicate** a Mac, then **Manage** the copy and click **Delete**. | It asks first. The copy goes to the Trash. |
| A10 | Close the launcher while a Mac is on, and open it again. | The Mac keeps running, and the launcher shows it as on. |
| A11 | In the Finder, double-click a `.mac` folder. | The Mac starts. |


### Edit panel

| #   | Test | Expected |
|-----|------|----------|
| A12 | **Manage** a Mac II, and move the mouse over the page. | What can be clicked gets a blue outline. |
| A12b | On a Mac II with System 7.5, choose the 16-inch monitor and start it. Then choose Multiple Scan, start it, and change the size in the Mac. | The first can only be 832 × 624. The second changes, and comes back to that size at the next start. |
| A12e | On a Mac II with System 7.1 and Multiple Scan, open Monitors, click **Options…**, choose half the size of your own screen, and restart. | The window takes the new size, in black and white, and the lines are straight. Choose 256 in Monitors: it is still there after another restart. |
| A12c | On a Mac II, click the monitor and choose 512 KB, then Multiple Scan. Click the **i** beside the text under the Mac. | The text says "640 × 480, 256 colors", then "832 × 624, 256 colors". The list goes from thousands of colors to the size of your own screen. The **i** in the list of monitors opens it on top, and a click elsewhere, or Escape, goes back to the monitors. |
| A12d | On a Mac II, choose the 15-inch Portrait, then start 7.1 and open Monitors. | The panel says "640 × 870, 256 grays", and the drawing is gray. In the Mac, everything is gray, even the Apple menu, and the list ends at 256. |
| A13 | Click the Mac, and choose a Macintosh Plus. | The monitor is gone, the memory is 4 MB, and a yellow note says so. |
| A14 | Drop a disk image on the page, then one of a CD on an empty SCSI ID. | The first is in a drive, the second in a CD-ROM drive at that ID. |
| A15 | Click **Cancel**. | The Mac is as before. |
| A16 | **New Mac**, from a template, then **Create**. | The new Mac is on your shelf, and starts. |
| A17 | **Manage** a Mac that is on. | Its window comes to the front, with the panel beside it. The Mac keeps running. |
| A18 | In that panel, add a disk and save. | The disk appears in the Mac. |
| A19 | Click **Saves** on a disk. | It becomes an orange **Forgets**. No popup opens. |
| A20 | Click **Save and start**. | The Mac starts, and the panel stays, with **Show the Mac**. Close the Mac: **Save and start** is back. |
| A21 | Click a shared folder on the launcher's card. | It opens in the Finder. |
| A22 | In the panel, click **Show in Finder**, then **Edit the file**. | The Finder shows the machine. Its file opens in a text editor. |
| A23 | In a Mac II with a SCSI hard disk, but none at ID 0, click **Need to know…**. Then give ID 0 to the disk. | It explains a gray screen. With the disk at ID 0, the button is gone. |
| A24 | In one of your Macs, change the volume in its Sound control panel, and close it. Then click **Battery** in its panel. | It shows that volume. Start the Mac again: it is still there. |
| A25 | Click **Reset to a new Mac's settings**, save, and start it. | The volume is 7 again. |

---

## B. Window — Pixel Perfect Scaling (default)

| #   | Test | Expected |
|-----|------|---------|
| B1  | Boot Mac Plus. Inspect window size. | 1024×684 (2× of 512×342). |
| B2  | Drag window edge. | Snaps to nearest integer multiple (1×, 2×, 3×, …). No black bars. Snaps up as well as down. |
| B3  | Double-click title bar (macOS green zoom button). | **Known issue (B3):** window ends up non-integer-snapped. Mark FAIL until fixed. |
| B4  | Resize below 1× guest resolution. | Window stays at 1×; does not go smaller. |
| B5  | Boot on a small display where 2× doesn't fit. | Initial size is 1×. |

---

## C. Window — Stretched Scaling

| #   | Test | Expected |
|-----|------|----------|
| C1  | Toggle to Stretched (Ctrl+P or overlay button). | Button label flips. Window can now be freely resized. |
| C2  | Drag window freely. | Viewport scales with aspect ratio preserved; black bars appear as needed. |
| C3  | Switch back to Pixel Perfect (Ctrl+P). | Window snaps to nearest integer size. |

---

## D. Zoom

| #   | Test | Expected |
|-----|------|----------|
| D1  | Press Ctrl+Z (or overlay Zoom button). | Window jumps to largest Pixel Perfect multiple that fits the screen, centered. |
| D2  | Press Ctrl+Z again. | Previous window geometry restored. |

---

## E. Fullscreen

| #   | Test | Expected |
|-----|------|----------|
| E1  | Ctrl+F or overlay Fullscreen button. | Window goes fullscreen; no window chrome. |
| E2  | Fullscreen + Pixel Perfect mode. | Guest centered, dark gray (#1A1A1A) borders. |
| E3  | Fullscreen + Stretched mode. | Guest fills display, bars only for aspect correction. |
| E4  | Press Escape in fullscreen. | Key forwarded to guest; does NOT exit fullscreen. |
| E5  | Ctrl+F again. | Returns to windowed at previous size. |

---

## F. Overlay — Activation & Dismissal

| #   | Test | Expected |
|-----|------|----------|
| F1  | Hold Ctrl ≥ 250 ms. | Overlay appears (peek mode). Release Ctrl → overlay dismisses. |
| F2  | Tap Ctrl quickly (< 250 ms). | Overlay stays open (sticky). |
| F3  | Sticky overlay: tap Ctrl again. | Overlay dismisses. |
| F4  | Sticky overlay: press Escape. | Overlay dismisses. |
| F5  | Click Fullscreen or Insert Disk button. | Overlay dismisses. |
| F6  | While overlay open: move/click mouse. | Host cursor visible; no input reaches guest. |

---

## G. Overlay — Panel Layout

| #   | Test | Expected |
|-----|------|----------|
| G1  | Open overlay. | Single flat panel (~400×320), centered, dark background, scrim over viewport. |
| G2  | Primary row: Insert Disk (I), Fullscreen (F), Pixel Perfect/Stretched (M), Zoom (Z). | All visible; buttons show shortcut keys. |
| G3  | Speed row: 1× 2× 4× 8× 16× 32× ∞. | Current speed highlighted. |
| G4  | Screenshot (S), Reboot (R), Power Off. | All visible. |
| G5  | Separator below primary. Advanced controls below: Interrupt, Filter, Stopped, Run in Background, AutoSlow, About. | Always visible without expanding. |

---

## H. Overlay — Controls

| #   | Test | Expected |
|-----|------|----------|
| H1  | Insert Disk → native file dialog. Select .dsk → mounts. | |
| H2  | Insert Disk → cancel dialog. | Nothing happens. |
| H3  | Fullscreen toggle button. | Switches display state. |
| H4  | Scaling Mode toggle. | Switches Pixel Perfect ↔ Stretched. |
| H5  | Speed buttons 1×…∞. | Emulation speed changes; selected button highlighted. |
| H6  | Screenshot. | Guest screen captured as PNG to clipboard. Paste in a host app to verify. |
| H7  | Reboot. | The Mac flushes its disks, then restarts. |
| H8  | Power Off. | The Mac flushes its disks, then the app exits. |
| H9  | Close window (title-bar ×). | The same, with no visible delay and no dialog. After at most 2 seconds if the Mac is frozen. |
| H10 | Interrupt. | NMI sent (if Programmer's Key handler installed, debugger appears). |
| H11 | Filter toggle. | Nearest ↔ Linear. Visible difference on a scaled viewport. |
| H12 | Stopped checkbox. | Emulation pauses. Uncheck → resumes. |
| H13 | Run in Background. | App backgrounded → emulation keeps running. |
| H14 | About section. | Shows version, machine info, GPL v2, GitHub link. |
| H15 | Untick "Keep changes" for a disk, then Cancel. | A box asks, Cancel is the default. It stays ticked. |
| H16 | The same with Discard, change a file, power off, start again. | The change is gone. |
| H17 | Start with `--discard-disks`, tick "Keep changes", change a file, power off, start again. | The change is there. |
| H18 | The same, with a second emulator on that image. | A box says that the image is in use. |

---

## I. Ctrl Shortcuts

All shortcuts work while the overlay is visible (any mode).  In sticky mode, bare keys
(without Ctrl held) also fire the action.

| #   | Shortcut | Expected |
|-----|----------|---------|
| I1  | Ctrl+F | Toggle fullscreen. |
| I2  | Ctrl+P | Toggle scaling mode. |
| I3  | Ctrl+Z | Zoom. |
| I4  | Ctrl+S | Screenshot. |
| I5  | Ctrl+→ | Speed up one step. |
| I6  | Ctrl+← | Speed down one step. |
| I7  | Ctrl+1 … Ctrl+6, Ctrl+9 | Speed 1× … 32×, Max.  At Max the window still responds. |
| I8  | Ctrl+0 | Toggle paused. |
| I9  | Ctrl+I | Insert Disk dialog. |
| I10 | Ctrl+R | Reboot; the disks come back. |
| I11 | Shortcut key does not make overlay sticky. | Overlay dismisses on Ctrl release (hold mode). |
| I12 | Sticky overlay + bare "F" (no Ctrl). | Toggles fullscreen. |
| I13 | Right-click a text field in the guest. | No "a" is typed. |
| I14 | Start with `--overlay-key=right-command`. | Right Command opens the overlay; Ctrl reaches the guest. |

---

## J. Mouse — Windowed

| #   | Test | Expected |
|-----|------|----------|
| J1  | Move mouse inside window. | Host cursor hidden; guest-drawn cursor tracks position. |
| J2  | Move mouse outside window. | Host cursor reappears. |
| J3  | Click-drag inside guest, release button outside window. | Guest receives the mouse-up event. |

---

## K. Mouse — Fullscreen

| #   | Test | Expected |
|-----|------|----------|
| K1  | Move mouse in fullscreen. | Host cursor hidden; guest cursor tracks correctly. |
| K2  | Move mouse to border area. | Guest cursor clamped to nearest screen edge. |

---

## L. Keyboard

| #   | Test | Expected |
|-----|------|----------|
