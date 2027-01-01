# User Interface

Functional specification of the maxivmac emulator UI (Windowed, Fullscreen, and
Control Overlay states).  For the pre-boot launcher see
[specs/LAUNCHER.md](../specs/LAUNCHER.md), and for its settings [EDIT_PANEL.md](EDIT_PANEL.md).

---

## Application Flow

```
[Launch] → no args / no --model  → [Launcher]  → Start → [Windowed], in its own process
[Launch] → path/to/file.mac      →                             [Windowed]
[Launch] → --model <name>        →                             [Windowed]
[Windowed] ↔ [Fullscreen]   (overlay button or Ctrl+F)
```

---

## Windowed State

- Resizable window (`SDL_WINDOW_RESIZABLE`).
- The entire client area is the emulator viewport; no menu bar chrome.
- On macOS, Cmd+Q and Cmd+W are removed from the system menu so they reach the guest.
- Closing the window (title-bar ×) terminates emulation immediately, no confirmation.
- All keyboard and mouse input goes to the guest except:
  - **Ctrl** (left or right) activates the overlay.  See [Overlay key](#overlay-key)
    to use another key.
  - **Escape** dismisses the overlay when it is visible.

### Scaling Modes

Two modes, toggled via **Ctrl+P** or the overlay Scaling button:

| Mode | Behaviour |
|------|-----------|
| **Pixel Perfect** (default) | Window size constrained to integer multiples of the guest resolution (512×342, 1024×684, …).  Dragging snaps to the **nearest** integer multiple.  Minimum scale is 1×.  No letterbox/pillarbox bars — the viewport always fills the window exactly. |
| **Stretched** | Window freely resizable.  Viewport scales to fill the window, preserving aspect ratio.  Black bars appear as needed. |

Initial window size at boot: 2× the guest resolution if it fits the display, else 1×.

**Zoom** (Ctrl+Z / overlay button): jumps to the largest Pixel Perfect multiple that fits
the current screen, saving and restoring the previous window geometry.  Distinct from
fullscreen.

**Known issue (B3):** the macOS green zoom button maximizes the window without respecting
integer multiples.  The window ends up in a non-snapped size until the next manual resize.

---

## Fullscreen State

- `SDL_SetWindowFullscreen` — no window chrome.
- Previous windowed geometry is saved and restored on exit.
- Same two scaling modes:
  - **Pixel Perfect** — largest integer multiple centered; dark gray borders (#1A1A1A).
  - **Stretched** — fills the display preserving aspect ratio; bars only for aspect
    correction.
- **Escape** is forwarded to the guest and does **not** exit fullscreen.
- Fullscreen is toggled via the overlay or **Ctrl+F**.

---

## Control Overlay

### Activation

Press **Ctrl** (left or right).  Two modes, determined by press duration (250 ms threshold):

| Mode | How to trigger | Behaviour |
|------|---------------|-----------|
| **Tap** (sticky) | Release Ctrl before 250 ms | Overlay stays open; both hands free to click buttons |
| **Hold** (peek) | Keep Ctrl held ≥ 250 ms | Overlay visible while Ctrl is held; releasing dismisses it |

While the overlay is open, the host cursor is visible and no mouse or keyboard events
reach the guest, except the release of a key or button that was already down.

### Dismissal

- Release **Ctrl** (hold/peek mode)
- Press **Ctrl** again (sticky mode)
- Press **Escape**
- Click a state-change button (Fullscreen toggle, Insert Disk)

### Appearance

- Semi-transparent black scrim over the entire viewport.
- Centered panel: 480×360 px, plus a line for each disk, rounded corners (12 px), nearly
  opaque dark background.  It scrolls if the window is too small.
- Brief green flash feedback confirms triggered actions.

### Primary Controls

Always visible in the upper part of the panel.

| Button | Shortcut | Description |
|--------|----------|-------------|
| Insert Disk | I | Opens a native OS file dialog; accepts .dsk .img .hfs .dmg .iso .image .dc42 |
| Fullscreen / Windowed | F | Toggle fullscreen |
| Pixel Perfect / Stretched | P | Toggle scaling mode |
| Zoom | Z | Snap to largest Pixel Perfect multiple, centered |
| Pause, 1× 2× 4× 8× 16× 32× Max | 0, 1–6, 9, ← / → | Speed presets; the current one is highlighted. Max uses as much host time as it can without slowing the display |
| Screenshot | S | Capture guest screen as PNG to the host clipboard (Shift+S: save to a file). Its ▾ menu also offers **Use as launcher icon** (only for a machine started from a `.mac` file) and **Remove launcher icon**; see [machine_icons](../machine_icons/README.md#screen-contents) |
| Reboot | R | Flush the disks of the Mac, then restart it. They stay in their drives |
| Power Off | Q | Flush the disks of the Mac, then quit ([COW.md](COW.md)) |

### Disks…

Shortcut **D**. Shows or hides the drawer of the [drives and the box of disks](DISK_BOX.md), over the bottom of
the screen, for a Mac that comes from a `.mac` file. What **Insert Disk** and a drop bring goes to that box too.

### Manage this Mac

Opens the [edit panel](EDIT_PANEL.md) in a window beside the Mac. While you try a template, the button is
**Keep this Mac** instead: it makes the template one of your Macs, with everything it did so far. A Mac
described by options has neither.

### This Mac: its disks

One line for each disk in a drive, with its name and a **Keep changes** checkbox:

- **On** (the default): what the Mac writes to the disk goes to its image when the disk is
  ejected or the Mac is closed.
- **Off:** it is lost when the Mac is closed, and the image never changes.  A restart keeps it.

It can be changed while the Mac runs, and counts for everything written since the disk was
inserted.  Turning it off therefore asks first, with **Cancel** as the default.  If it can't be
changed, a box gives the reason: another emulator uses the image, the image can't be written, or
the disk comes with maxivmac and is used directly.  See
[COW.md](COW.md#2-flush-or-discard).

With `--discard-disks`, it starts off for every disk.

The Tool Disk is shown as **Locked**, without a checkbox: the Mac never writes to it.  See
[TOOL_DISK.md](TOOL_DISK.md#always-locked).

### Advanced Controls

Always visible below a separator.

| Control | Description |
|---------|-------------|
| Interrupt | Send NMI to the guest CPU |
| Filter: Near / Linear | Toggle GL texture filter for the viewport |
| Stopped | Checkbox — pause emulation |
| Run in Background | Checkbox — keep running when window loses focus |
| AutoSlow | Checkbox — honour guest idle hints |
| About | Version string, machine + System + INIT info, GPL v2, GitHub link |

### Ctrl Shortcuts

Shortcuts fire while the overlay is visible (any mode), **with or without Ctrl held**.
In sticky mode, bare shortcut keys (no Ctrl) work too.

| Shortcut | Action |
|----------|--------|
| Ctrl+F   | Toggle Fullscreen |
| Ctrl+P   | Toggle Scaling Mode |
| Ctrl+Z   | Zoom |
| Ctrl+D   | Show or hide the drawer of disks |
| Ctrl+S   | Screenshot to the clipboard (Shift+S: to a file) |
| Ctrl+→   | Speed up (next preset) |
| Ctrl+←   | Speed down (previous preset) |
| Ctrl+0   | Pause or resume |
| Ctrl+1 to Ctrl+6 | Speed 1× to 32× |
| Ctrl+9   | Max speed |
| Ctrl+I   | Insert Disk |
| Ctrl+T   | Mount the Tool Disk |
| Ctrl+R   | Reboot |
| Ctrl+N   | Interrupt |
| Ctrl+Q   | Power Off |

---

## Mouse Behaviour

Three coordinate spaces: host window → emulator viewport (scaled/offset) → guest screen
(native resolution).  Host positions are mapped through the viewport before reaching the guest.

### Windowed

- Absolute coordinates.
- Host cursor hidden inside the viewport; the guest-drawn cursor is the only visible one.
- Host cursor reappears when the pointer leaves the window or when the overlay opens.

**Known issue:** the host cursor occasionally fails to reappear when leaving the window
(not consistently reproducible).

### Fullscreen

- Same absolute-coordinate path as windowed.
- Host cursor hidden; shown on window focus loss.

### Overlay Open

- Host cursor forced visible.
- No mouse events forwarded to the guest.
- macOS Ctrl+Click → right-click transformation suppressed while overlay is visible.

Clicking overlay buttons while Ctrl is physically held (peek mode) works correctly —
macOS Ctrl+Click is remapped to left-click before ImGui processes it.

### Backgrounded or Stopped

- Host cursor visible.
- No mouse or keyboard input reaches the guest.

---

## Keyboard

| Host key | Context | Action |
|----------|---------|--------|
| Overlay key: Ctrl (L or R) by default | Any | Overlay activation (see above) |
| Ctrl + shortcut key | Overlay visible | Fire shortcut (see table above) |
| Escape | Overlay open | Dismiss overlay |
| Any other key | No overlay | Forwarded to guest |

**Command key:** forwarded to the guest as ⌘.  Cmd+Q and Cmd+W are stripped from the
macOS menu bar so they reach the guest.  Cmd+H, Cmd+Tab, and other OS-reserved combos are
grabbed by macOS below the app level and cannot be forwarded — platform limitation.

### Overlay key

By default both Ctrl keys open the overlay, and the guest never sees them.  A right-click
reaches the guest as a Control-click.  For guest software that needs the Control key, choose
another overlay key with `--overlay-key=` or, in a `.mac` file, `"overlayKey"`:

| Value | Opens the overlay | Sent to the guest as Control |
|-------|-------------------|------------------------------|
| `ctrl` (default) | Left or right Ctrl | Neither |
| `right-ctrl` | Right Ctrl | Left Ctrl |
| `right-option` | Right Option | Both Ctrl keys |
| `right-command` | Right Command | Both Ctrl keys |

The window title shows which key to press.

---

## Known Gaps

| ID | Area | Description |
|----|------|-------------|
| B3 | Windowed | macOS green zoom button bypasses Pixel Perfect snap.  It should snap to the largest multiple that fits the current display, which means catching it before SDL reports it. |
| — | Notifications | User-facing errors (disk insert failure, ROM read error) currently go to stderr only.  The words that pass at the top of the screen are only for [disks](DISK_BOX.md#what-is-said-at-the-top-of-the-screen).  Planned: shown for about 5 s, coloured by severity, stacked in a corner, never taking focus.  Other cases to cover: all 6 drives full, unsupported image format, quitting with disks mounted. |

