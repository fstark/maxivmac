# Launcher

The Launcher is displayed when the application starts with no `--model` argument and no `.mac`
path.  It shows your Macs and the templates, starts them, and stays open while they run.  For the
reasons behind the design, see [MACHINES.md](MACHINES.md).

![The launcher](../features/machines/launcher.png)

---

## Window

900×664, in two parts:

- **The shelves**, on the left: **My Macs**, then **Templates**, in rows of four.  They scroll when
  they don't fit.  **New Mac**, a dashed box, is after your last Mac.
- **The card** of the selected Mac, on the right.

The Mac that you used last is selected.

| Shelf | Where it looks |
|---|---|
| My Macs | `macs/` in the user data folder, and the plain `.mac` files of `data/macs/` |
| Templates | `templates/` in the data folder |

---

## Shelves

Each Mac shows its picture (see [machine_icons](../machine_icons/README.md)), its name, and its
model.  Instead of the model, a green dot and **On** if it is running, or **Can't be read** if there
is a mistake in its file.

---

## Card

| | One of your Macs | Template |
|---|---|---|
| Main button | **Start**, or **Show** if it is on | **Try it** |
| Others | **Manage**, **Duplicate** | **Make it mine** |
| Lines | Screen, disks with their capacity, SCSI devices, shared folders | The same |
| Bottom | When it was last used | What you do in it is forgotten |

- **Manage** opens the [edit panel](../features/EDIT_PANEL.md), and so does **New Mac**. If the Mac is on, its own
  process opens it.
- **Start** is gray if the ROM or an image is missing, and the card says which one.
- If a Mac couldn't start, the card gives the reason.
- **Show in Finder** and **Delete** are in that panel. Delete asks first and moves the folder to the Trash. Images outside
  the folder are never deleted.
- A Mac that is on can't be duplicated or deleted.
- If the file can't be read, **Edit the file** opens it in a text editor, and **Delete** is on the card.

---

## Keyboard and mouse

| Action | Effect |
|---|---|
| Click | Selects a Mac |
| Double-click, or Return | Starts it, or shows it if it is on |
| Arrows | Select the next Mac |

---

## Starting a Mac

Each Mac is a separate process, which gets the options that the Launcher was started with.  You can
start several, and try a template several times at once, but a Mac of yours only runs once.  Closing
the Launcher leaves the Macs running.

---

## Bypassing the Launcher

| Invocation | Behaviour |
|------------|-----------|
| `maxivmac "My Mac.mac"` | Starts this machine, a folder or a plain file |
| `maxivmac --model <name>` | Starts a Mac described by the options |

---

## Tests

`--ui-script=FILE` drives the window without showing it.  The commands are described in
[ui_script.h](../../src/platform/ui_script.h), and `test/run_script_tests.sh` has an example, `launcher`.
In a scripted run, deleted machines go to `trash/` in the user data folder, not to your Trash.
