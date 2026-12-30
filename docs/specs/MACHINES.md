# Machines, the launcher and the edit panel

How users see, start, create and change their Macs.

**Status:** built, except what is marked as later. [DESIGN.md](machines/DESIGN.md) says how. Points marked
*(proposed)* were built that way without being discussed. The drawings are the ones made before the code.

What exists is described in [LAUNCHER.md](LAUNCHER.md) and [EDIT_PANEL.md](../features/EDIT_PANEL.md), with
pictures of the real windows.

---

## 1. Principles

1. **You click the thing you want to change.** To change the monitor, click the monitor. The page itself has
   no menus and no checkboxes.
2. **Nobody needs to know the `.mac` file exists,** but it is always one click away.
3. **You are only offered what works.** By default, that is what the real Mac could have.
4. **Nothing is changed or copied behind your back.** If one choice forces another, the panel says so.

---

## 2. A machine is a folder

```
My Mac II.mac/
├── machine.json     what the machine is
├── icon.png         its picture in the launcher
├── pram-II.bin      what its battery keeps, for this model
└── disks/           the disks that belong to it
```

- **The name of the folder is the name of the machine.** Renaming one renames the other.
- **Relative paths start from the folder,** so a machine still works after it is moved.
- **A disk is in the folder, or elsewhere.** One elsewhere is only referred to: it is never copied, and never deleted
  with the machine.
- **On macOS,** the app declares `.mac` folders as packages: the Finder shows one icon, and a double-click starts the
  Mac.
- **A plain `.mac` file** still works, for scripts and development. It is the same JSON, without a folder for the rest.

### Templates

The app comes with one machine to start from for each Mac that maxivmac emulates: 128K, 512K, 512Ke, Plus, SE, SE FDHD,
Classic, II, II FDHD, IIx, IIcx, SE/30 and LC. Each is a folder, and never changes. So templates can share their disks: the app has each System
once, in `templates/disks`.

| | |
|---|---|
| **Try it** | Starts the template. What the Mac writes is kept across a restart, and forgotten when it is closed |
| **Make it mine** | Copies the folder, and the shared disks that it uses. The copy is one of your machines, and keeps everything |

While you try a template, **Keep this Mac** in the overlay makes it yours, with what you did in it. We could also ask
when it is closed, if the Mac wrote more than the few KB that it always writes. That can wait.

So there is no "reset": make the template yours again.

---

## 3. The launcher

![The launcher, with one of the user's Macs selected](machines/launcher.png)

**On the left, the Macs stand on shelves:** yours, then the templates. Each shows its picture, its name and its model.
A template is called like its model, so it shows its System instead.
The first line ends with **New Mac**.

**On the right, a card describes the selected Mac.** It replaces the text under each icon, and the "?" window with the
raw file.

| | One of your Macs | A template |
|---|---|---|
| Main button | **Start**, or **Show** if it is on | **Try it** |
| Others | Manage, Duplicate | Make it mine |
| Below | Screen, disks and SCSI devices with their capacity, shared folders | The same, and a reminder that nothing is kept |

- **When the launcher opens,** the last Mac used is selected, so Return starts it. A double-click starts any Mac.
- **Manage** opens the edit panel, that also has Show in Finder and Delete. Delete moves the folder to the Trash.
- **Duplicate** copies the folder, with the disks inside it.
- **New Mac** asks which template to start from, or an empty machine, then opens the edit panel.
- **A Mac that is on** has a green dot and "On" under its name *(proposed)*. The other screens aren't dark, as
  their pictures are how you recognise your Macs.
- **A Mac that can't start** says why on its card, for example "ROM missing". It can still be edited.

![The launcher, with a template selected](machines/launcher-template.png)

---

## 4. The edit panel

![The edit panel](machines/panel.png)

It is in the same window as the launcher, at the same size. **Manage** moves the Mac from its shelf to the desk, and
what is plugged into it appears around it. **Save** and **Cancel** put it back, and **Save and start**
starts it, but stays, to change it again after a try.

| You click | You can change |
|---|---|
| **The name** | The name |
| **The monitor**, or the text about the screen | The monitor, from a list of real ones. "Another size…" takes any |
| **The Mac**, or the text about it | The model and the memory |
| **A floppy** | Keep what the Mac writes, put it first, show it in the Finder, remove it |
| **Add a floppy** | An image, or a new empty one |
| **A SCSI device** | Its ID, and its own settings. The IDs already taken are grayed out |
| **An empty SCSI ID** | What to add there: a hard disk, a new empty one, a CD-ROM drive, a network card |
| **Need to know**, only when there is something | Nothing: it explains a surprise of this Mac. See [EDIT_PANEL.md](../features/EDIT_PANEL.md#need-to-know) |
| **Network** | One adapter, or none, and the forwarded ports |
| **Shared folders**, **Speed** | The folders, and the speed. The folders need more room than a popup, as there will be more to set for each one: this has to change |

![A monitor, a SCSI device, a change of model, and a disk](machines/panel-states.png)

- **The monitors are those that existed,** in one list: 12, 13, 16, 19 and 21 inches in color, and 12, 15 (Portrait) and 21
  (Two-Page) marked with gray dots. "Another size…" is for the compact Macs.
- **Hovering** highlights what can be clicked.
- **Each monitor has one size,** as a real one, so the Mac can't leave it. A **Multiple Scan** monitor has them all: the Mac
  chooses. System 7.5 remembers it on the disk, and System 7.1 in the PRAM.
- **The colors aren't in the panel:** the Mac chooses them in Monitors, and its disk remembers. The panel says the best that
  the Mac can do with this monitor, such as "640 × 480, 256 colors". The drawing above still shows the old choice.
- **The video memory** is chosen with the monitor, and decides how many colors there can be: see
  [VIDEO_MEMORY.md](VIDEO_MEMORY.md).
- **The drawing follows each change:** the monitor has the right shape, and a Plus has its own screen.
- **Dropping an image** on the Mac puts it in a drive, and on a SCSI ID, makes it a device there. We look inside the
  image to know what it can be.
- **Removing a disk** never deletes its file.
- **"…" ends the name of a button that opens something,** a panel, a popup or a box, before anything is done, as on the
  original Mac. A button that acts at once has none.
- **The battery keeps the settings of the Mac,** its PRAM, without asking, as in a real one. The panel shows those we know,
  and doesn't change them: the Mac's control panels do. **Reset** gives back those of a new Mac. It works on a Mac that
  can't start, because a bad setting would now come back each time. A template starts as new each time.
- **Edit the file** opens `machine.json` in a text editor.

### Disks and SCSI

- **There are 6 floppy drives.** The Mac tries them in order.
- **The panel doesn't say which disk the Mac starts from.** That depends on what is in each partition, on the drivers, and
  on the PRAM. A wrong guess is worse than none.
- **Open: ejected floppies.** A Mac ejects those it can't start from, and all of them when it restarts. What the user
  should see, and get back, needs its own design.
- **The SCSI list is always there,** even without any device: all the IDs, from 6 to 0, as in the Mac's own SCSI tools.
- **Macs without SCSI** don't show it at all.
- **New devices get a free ID:** 6 and down for a hard disk, 3 for a CD-ROM drive, 4 for a network card.
- **One warning is needed.** A Plus can
  [crash at startup](../features/SCSI.md#several-disks-on-a-plus) if the highest ID has a disk without Apple's
  driver.

### Network

One adapter at a time, as MacTCP uses only one. Several are still possible by editing the file.

| Choice | The panel says to install |
|---|---|
| **Off** | |
| **Ethernet** | The maxivmac extension |
| **Ethernet card** | Dayna's driver. The card also appears among the SCSI devices, and removing it there turns the network off |
| **SLIP** | InterSLIP. It uses the modem port |

It also shows the address to type in MacTCP. Forwarded ports are only open to this computer, unless the user chooses
otherwise.

### When one choice forces another

Changing a Mac II with 8 MB into a Plus leaves 4 MB, and no monitor. The panel does it and says so, next to the
model. Cancel brings everything back.

**A file edited by hand may ask for more,** such as a Plus with 3 MB, or a monitor that never existed. **The emulator tries to
run it, and never refuses it because no Mac was like that.** The panel shows it as it is, and only changes what the user
changes. Later, a **padlock** will allow such choices in the panel too.

For the padlock:

- **Don't offer 8 MB in a Plus,** nor in an SE or a Classic. Their ROM is at 4 MB in the address space, so they can never
  use more. A file can ask for it, and the Mac then has 4 MB.
- **More than 8 MB in a Mac II needs help from the System.** Its ROM isn't 32-bit clean: with 17 MB in a II FDHD, System
  7.1 leaves 7 MB for programs. With MODE32 7.5 and 32-bit addressing, nearly all of it is free, up to 128 MB, on 7.1 and
  7.5.3. A tip in **Need to know** says so.

---

## 5. Several Macs at once

**The launcher stays open, and each Mac has its own window.** Each one is a separate process: the launcher starts maxivmac
again, with the path of the machine.

- **Quitting the launcher leaves the Macs running.** When it opens again, it finds them.
- **Each Mac has its own icon in the Dock,** with its own picture.
- **One of your machines is never started twice.** It holds a lock while it is on, which also tells the launcher about
  those started from a terminal.
- **A template can be tried several times at once,** as it never changes.
- **If a Mac can't start,** its card says why.

The launcher only asks three things: start this machine, show it, and is it on? What is behind them can change
without touching the UI, for example if several Macs share one process one day.

### Changing a Mac that is on

The panel is part of the same program, so **a Mac opens its own**, from the overlay. In the launcher, Edit brings that
Mac to the front and opens its panel *(proposed)*.

- **What can change at once does.** At first, that is what the overlay can already do: insert a disk, keep what it
  writes or not, and the speed. SCSI devices and the network can follow.
- **The rest says "at the next start",** such as the model and the memory.
- **What you change in the overlay is only for this run,** as today, unless you save it in the panel *(proposed)*.

---

## 6. What the `.mac` file needs

Done: the whole format is in [MODEL.md](../features/MODEL.md#mac-file-format). These were added:

```json
{
  "drives": [
    { "image": "disks/7.1.hfs" },
    { "image": "/Users/me/Disks/Games.hfs", "keepChanges": false }
  ],
  "scsi": {
    "3": { "type": "cdrom", "image": "/Users/me/Disks/MacTest.iso" },
    "4": { "type": "daynaport" },
    "6": { "type": "disk", "image": "disks/big.img", "keepChanges": true }
  },
  "network": {
    "ethernet": true,
    "forwardedPorts": [ { "host": 8080, "guest": "10.0.2.15:80" } ]
  }
}
```

- **Each fact is in one place.** The network card is only in `scsi`, and SLIP only in `modemPort`.
- **When the panel saves,** it writes only what differs from the defaults, and keeps the fields it doesn't know.

---

## 7. Order

Each step is useful by itself:

1. **Machines as folders,** and templates with their disk inside.
2. **Each Mac in its own process,** with the launcher staying open.
3. **The new launcher:** shelves and card, with Duplicate, Make it mine and Delete. It needs a real font: today's launcher
   uses the default one of ImGui.
4. **The missing fields of the format:** `keepChanges`, `scsi`, `network`.
5. **The edit panel,** first from the launcher, then in a Mac that is on.

Later: changing what the battery keeps, or removing it, the padlock, realistic speed for each disk.

Sharing one disk between several Macs is a separate subject: see [DISKS.md](DISKS.md). Nothing here depends on it.

---

## 8. Open questions

1. **Where are the user's machines?** *Proposed:* in `macs/`, in the user's data folder. One elsewhere can be opened with a
   double-click, but isn't on the shelf.
2. **Which models do we offer?** *Proposed, done:* all those that start. Not the PowerBook 100, which never
   starts. Those whose ROM is missing are gray.
3. **Which memory sizes work for each model?** **Done:** each one was started, and asked how much it has.

   | Model | Sizes |
   |---|---|
   | 512Ke | 512 KB, 1, 2 and 4 MB |
   | Plus, SE, SE FDHD, Classic | 1, 2 and 4 MB. With 8 MB, they see 4 |
   | II | 2 and 8 MB. It has two equal banks, which can't be of 2 MB: with 4 MB, it sees 2. It doesn't start with more than 16 |
   | II FDHD, IIx, IIcx, SE/30 | 2, 8, 32 and 128 MB. Its System uses more than 8 only with 32-bit addressing |
4. **What about the `page` and `active` fields?** **Done:** the shelves replace the pages, and `active` is gone too.
5. **How do we show that a disk forgets its changes?** The drawings say "40 MB, forgets". To be seen with some use.
6. **The plain `.mac` files of `data/macs`,** for development: on which shelf? **None:** they are gone.
