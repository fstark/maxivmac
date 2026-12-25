# Clipboard Sync

Copy on the Mac or on the host, and paste on the other side.  Text and
images both work, separately or together, with no user action.

## Setup

The [maxivmac INIT](../../macsrc/init/INIT.md) must be in the guest's
System Folder (in Extensions on System 7).

## What it does

- **Text** is UTF-8 on the host and Mac OS Roman on the guest.  Line ends
  are translated too (LF ↔ CR).
- **Images** are PNG on the host and PICT on the guest.
  - To the host, the INIT draws the PICT twice, on white and on black.
    Pixels that differ are transparent in the PNG.
  - To the guest, transparent areas become white, because a PICT has no
    transparency.
  - The depth follows the main screen: 1-bit on compact Macs and on
    1-bit screens, 32-bit on colour screens.  Colour needs 32-Bit
    QuickDraw (System 7, or its extension on System 6); without it,
    images are 1-bit.
- **Text and image together:** each copy crosses as a whole.  Host
  applications pick the type they prefer.
- **Only the front application is synchronised**, about twice a second,
  and always before it receives an event.

## Limitations

- **Private-scrap apps** (e.g. THINK C) only see host clipboard
  updates after a real MultiFinder context switch (activate Finder and
  back).  The desk scrap is updated immediately, but private-scrap
  apps cache their clipboard internally and only refresh on a genuine
  resume + `convertClipboard` event.  This is authentic Mac behavior.
  Three workarounds were tried and failed: injecting events in the
  jGNEFilter (MultiFinder doesn't deliver `app4Evt` that way), patching
  `WaitNextEvent` (THINK C calls `GetNextEvent`), and `PostEvent` (not
  treated as suspend/resume).  The next step would be to trace how
  MultiFinder itself sends suspend and resume.
- **Images on 1-bit Macs** use a 50% threshold without dithering, so
  photos look poor.
- **Styles and private types stay in the guest.**  Applications in the
  guest still exchange them with each other.
- **Large clipboards** (text over 4 KB, images over 640×480) are
  untested.

## Testing

`macsrc/tests/clipboard.sh` checks the INIT on System 6.0.8, on a Plus and
a Mac II: two applications under MultiFinder, text and image together, and
two images of the same size.  It takes about 30 seconds and is not part of
`ctest`.  Give it another INIT's directory to test that one.

A headless run has no system clipboard.  In a script, `guest clipboard set`
stands in for a copy made on the host, and `guest clipboard` shows what the
guest copied (see [SCRIPTING.md](SCRIPTING.md)).  With `--diag=CLIP`, the
INIT logs each import and export.

Never tested, by hand or by script:

- MacPaint lasso copy: the surroundings should be transparent.
- MacWrite copy with a picture in it.
- A full-screen copy on a colour Mac II.

## Architecture

```
Application ── desk scrap (ScrapCount, $0968)
                   │
maxivmac INIT      │ clip.c, pict.c, called from the jGNEFilter
                   │ register block at extnBlockBase + $20
───────────────────┼──────────────────────────────────────────
extn_clip.cpp      │ commands $100-$10D
extn_clip_pict.cpp │ PICT pixels ↔ PNG (pict_convert.cpp)
                   │
HostPasteboard     │ the current contents, whoever copied them
                   │
SystemClipboard    │ SDL, or NSPasteboard for writing on macOS
```

### Host: `HostPasteboard`

It holds one copy of the clipboard, which every guest query reads.

- **`seq` counts host copies only.**  Contents are compared whole when the
  system reports a change, so our own writes coming back don't count, and
  a new image of the same size does.
- **A guest copy is staged** between `ClipBegin` and `ClipCommit`, then
  written to the system in one go.  Without `ClipBegin` (older INITs),
  each export replaces the clipboard at once.
- **The system clipboard is attached only when there is a window.**
- On macOS, writing goes through `NSPasteboard`: SDL publishes the text
  under the wrong type when there is also an image, and loses the contents
  when the app quits.

### Guest: which application may sync

Under MultiFinder each application has its own scrap and its own
`ScrapCount` (Technical Note #180).  When the user copies, MultiFinder
changes the others' `ScrapCount` at once, but gives them the new contents
only when they come to the front.  Two rules follow:

1. **A background application must not export.**  It could send its old
   scrap over the new copy.
2. **Every application must import a host copy itself.**  A scrap written
   by the INIT is not a user Copy, so MultiFinder does not pass it on.

Nothing tells a filter which application is in front on System 6.  User
input only goes to the front one, so it is the last application that
received a click, a key or an activate event.  If it stops asking for
events for a second, another one takes over.

For each application, keyed by `CurApRefNum` ($0900), the host remembers
the last `seq` it imported and its `ScrapCount` (`ClipKVSet`).  This is
cleared when the guest restarts.  Then, on each sync:

- A host copy this application hasn't seen: import it.  This comes first,
  because `ScrapCount` may have changed for an older copy elsewhere.
- Otherwise, if `ScrapCount` changed: export.

There is no loop: a guest copy doesn't change `seq`, and an import records
the new `ScrapCount`.

### Register block I/O (`machine.cpp`)

A 32-byte register block at `extnBlockBase + $20`, alongside the
legacy 32-byte extension block at `extnBlockBase + $00`.  The ATT
handler dispatches by word offset: 0–15 → legacy path, 16–31 → new
register handler.

| Offset | Size | Name    | Direction | Description                        |
|--------|------|---------|-----------|------------------------------------|
| +$00   | word | command | W         | Function code; write triggers call |
| +$02   | word | result  | R         | Return code (0 = ok)               |
| +$04   | long | p0      | R/W       | Parameter 0                        |
| +$08   | long | p1      | R/W       | Parameter 1                        |
| +$0C   | long | p2      | R/W       | Parameter 2                        |
| +$10   | long | p3      | R/W       | Parameter 3                        |
| +$14   | long | p4      | R/W       | Parameter 4                        |
| +$18   | long | p5      | R/W       | Parameter 5                        |
| +$1C   | long | p6      | R/W       | Parameter 6                        |

The 68k side writes parameters first, then writes the command word to
trigger the call.  After the write returns, the result and output
parameters are available for reading.

Address varies by model:
- Compact Macs (Plus, SE, Classic, etc.): `$F0C020`
- Mac II: `$50F0C020`

### Commands

| Command      | Code  | Parameters                          | Returns                    |
|--------------|-------|-------------------------------------|----------------------------|
| ClipVersion  | $100  | —                                   | p0 = version (4)           |
| ClipExport   | $101  | p0 = buffer addr, p1 = byte count   | result                     |
| ClipImport   | $102  | p0 = buffer addr, p1 = capacity     | p1 = actual byte count     |
| ClipHasData  | $103  | —                                   | p0 = 1 if there is text    |
| ClipGetLen   | $104  | —                                   | p0 = byte count            |
| ClipSeqNo    | $105  | —                                   | p0 = number of host copies, p1 = 1 if the contents were copied in the guest |
| ClipKVSet    | $106  | p0 = key, p1 = value                | result                     |
| ClipKVGet    | $107  | p0 = key                            | p0 = value (0 if unset)    |
| ClipDbgLog   | $108  | p0 = format string addr, p1–p6 args | result                     |
| PictExport   | $109  | p0 = BitMap/PixMap ptr, p1 = pass (0 white, 1 black) | result    |
| PictHasImage | $10A  | —                                   | p0 = has?, p1 = w, p2 = h  |
| PictImport   | $10B  | p0 = buf, p1 = rowBytes, p2 = depth, p3 = w, p4 = h | result     |
| ClipCommit   | $10C  | —                                   | same as ClipSeqNo          |
| ClipBegin    | $10D  | —                                   | result                     |

## 68k calling convention

Four instructions per call:

```asm
; ClipExport: push Mac clipboard to host
;   a0 = pointer to text data
;   d0 = byte count
    move.l  a0, $F0C024       ; p0 = buffer address
    move.l  d0, $F0C028       ; p1 = byte count
    move.w  #$0101, $F0C020   ; command = ClipExport (triggers call)
    move.w  $F0C022, d0       ; read result
```

## Source files

| File | Purpose |
|------|---------|
| `src/core/extn_clip.*` | Text, sequence and key-value commands |
| `src/core/extn_clip_pict.*` | Image commands |
| `src/core/pict_convert.*` | Two-pass alpha, PNG, RGBA ↔ Mac pixels |
| `src/platform/host_pasteboard.*` | `HostPasteboard` |
| `src/platform/system_clipboard.*`, `platform_macos.mm` | System clipboard |
| `src/debugger/cmd_clipboard.cpp` | `guest clipboard` |
| `macsrc/init/clip.c` | Sync logic, text (guest side) |
| `macsrc/init/pict.c` | Images (guest side) |
