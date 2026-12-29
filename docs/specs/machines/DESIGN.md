# Machines: design and plan

How [MACHINES.md](../MACHINES.md) is built. The spec says what the user gets, this file says how the code does it.

---

## 1. Files and folders

| What | Where |
|---|---|
| The user's machines | `<UserDataDir>/macs/*.mac/` |
| Templates | `<data>/templates/*.mac/`. In a development build, `bld/<preset>/templates`, made by CMake: the disks there, shared by all, are links to `extras/disks` |
| Development machines | `<data>/macs/*.mac`, plain files. Not installed |
| What runs now | `<UserDataDir>/running/` |

`dist/macs/*.mac` become folders, `dist/templates/<name>.mac/machine.json`, without their disks in git: the install step and the
build put them inside.

**A disk that comes with maxivmac is never written.** `DiskImage::open()` uses discard mode for every disk inside the
templates folder, or inside an installed `data/`, whatever started the Mac. This replaces the copy made at the first
start (`ResolveMacDisk`), which is removed. The copies that the first alpha made become machines of the user.

## 2. Code

| File | Contents |
|---|---|
| `config/mac_file` | Reads a machine: a folder or a plain file. `MacFileEntry` gets `folder`, `isTemplate`, drives, SCSI devices, network |
| `config/mac_file_write` | Writes one. It starts from the JSON on disk, changes only what differs, and keeps the fields it doesn't know |
| `config/machine_folder` | Where machines are. Create, duplicate, rename, move to the Trash |
| `launcher/machine_lock` | The lock of a running Mac |
| `launcher/running_macs` | Starting one, asking it to show itself or its panel |
| `launcher/machine_text` | How a machine is described: memory, screen, capacities, when it was last used |
| `launcher/machine_edit` | The rules of the panel, without any drawing: models, memory sizes, monitors, free SCSI IDs, what one choice forces |
| `platform/desk_ui` | What the launcher and the panel share: fonts, colors, buttons, popups |
| `platform/launcher_view` | Shelves and card |
| `platform/machine_panel` | The desk |

Everything but the last three can be tested without a window.

### Machines as folders

- `ParseMacFile(path)` takes a folder or a file. `filePath` is still what identifies the machine: the folder, or the file.
- In a folder, the name is that of the folder, and a `name` field gets a warning.
- `ResolveMacPath()` gets the folder: relative paths start there.
- `icon.png` and the System version that the Mac reported (`state.json`) are in the folder. For a template or a plain file,
  they stay in the user's data folder, keyed by path, as today.
- **Copying a machine** first adds the changes that a crash left for its own disks (`CowFile::recover`), and keeps them locked.
  Then it copies to a name that isn't scanned, and renames. The changes are also added before renaming or deleting. All three
  are refused while the Mac is on, or if another one uses a disk of the folder.
- **A plain file** is duplicated as a folder, with its relative paths made absolute.

### Several Macs

- **The lock** is a file in `running/`, named after a hash of the machine's full path, with an exclusive lock (`HostFile`).
  It contains the process ID. It is released if the process dies, so nothing has to be cleaned up.
- **No lock** for a template, or with `--discard-disks`: several can run at once.
- **Starting:** `SDL_CreateProcess` on our own executable, in the background, with the machine's path and
  `--report-to=FILE`. The child writes to FILE that it runs, with its process ID, or why it can't. Questions about disks still open a
  box.
- **Asking:** the launcher makes a file, `<process ID>.show` or `.edit`. The Mac looks for it a few times a second, deletes it,
  and raises its window or opens its panel. On macOS and Windows, the launcher first gives up the foreground to it.
- **Its own app on macOS:** in the installed app, the Macs run from `maxivmac.app/Contents/Helpers/Macintosh.app`, a copy of the
  executable with another identifier. Otherwise, macOS would take a running Mac for maxivmac: opening maxivmac or
  double-clicking a machine would only bring that Mac to the front.
- **Double-click:** `cmake/Info.plist.in` declares `.mac` folders as packages. macOS sends the path to the launcher as a dropped file, and
  the launcher starts it. A `.mac` folder is never mounted as a shared folder.
- **The Dock icon** is the machine's picture, from `SDL_SetWindowIcon`. It needs a small rasterizer for `MachinePicture`.

### Keep this Mac

The overlay of a template has the button. It works at the click, so nothing is lost if maxivmac crashes later:

1. The template is copied, as with Make it mine.
2. The COW file of each open disk moves to the disk of the copy: its header gets the new image, with an exclusive lock, and
   flush mode last, as when "Keep changes" is turned on.
3. The process takes the lock of the new machine, and goes on as an ordinary one.

It is refused after a checkpoint, like "Keep changes".

### Format

- `keepChanges: false` puts the disk in a list that `DiskImage::open()` checks, by path, so it survives a restart of the Mac.
  Choosing "Keep changes" in the overlay takes it off the list.
- `scsi` and `network` become the strings of `--scsiN` and `--net-redir` in `LaunchConfig`, so there is one way to attach a device.
  An ID given on the command line wins.
- `host` is a port, or `"0.0.0.0:8080"` to open it to the whole network. `"protocol": "udp"` is optional.

### User interface

- **Font:** Inter (OFL), Regular and SemiBold, in `data/fonts`. ImGui 1.91 needs a fixed list of sizes, baked at the scale of the display.
- **Drawing:** ImGui draw lists over one window of 900×664. The Macs are drawn by our own code, from the sizes of
  [the drawings](panel.png), with the shapes of `MachinePicture` for the shelf.
- **Every thing you can click** goes through one function that knows its rectangle and its name. It draws the highlight, and lets a
  script click by name.
- **`--ui-script=FILE`** drives the launcher without showing it: `click NAME`, `type TEXT`, `key NAME`, `shot PNG`, `wait MS`. It is for tests and
  for the pictures in the docs.
- **The panel of a running Mac** is a second window of its process, with its own ImGui context. Events go to one window or the
  other, by their window ID, and closing the Mac's window ends the Mac even if the panel is open.

## 3. Order of work

**All done.**

Each step is a branch on top of the one before, with its tests and docs.

1. Folders and templates, and their disks
2. Processes: lock, start, show, errors, Dock icon, Keep this Mac
3. `keepChanges`, `scsi`, `network`, and writing the file
4. The launcher
5. The memory sizes that each model accepts, then the panel, from the launcher
6. The panel in a running Mac

Steps 3 and 4 change places compared with the spec: the card shows the SCSI devices, and Duplicate needs to write files.
