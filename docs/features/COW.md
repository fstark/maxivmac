# Copy-on-write disks

Design for keeping what the Mac writes apart from its disk images.

**Status:** all the steps of section 8 are done: the library, `src/storage/cow_file.h`, every
disk goes through it, the checksums of Disk Copy images are kept right, discard mode, and
`checkpoint`, and `keepChanges` in the `.mac` file.
Points marked *(proposed)* were not discussed yet; the others are decided.

---

## 1. What it does

While a Mac runs, its disk images are never written. Every change goes to a
separate file, the **COW file**. When the disk is closed, the changes are either
written to the image (**flush**) or thrown away (**discard**).

This applies to every disk, always. There is no direct path to the image to
choose instead, so the code that protects the images is the code that runs every day.

What we get:

- An image is never half-written because the Mac or the emulator crashed.
- A Mac can be shipped so that it always starts the same: kiosks, demos, tests.
- Several emulators can run from one image at the same time, in discard mode.
- A base for snapshots, which need to go back to earlier disk contents.

### Terms

| Term | Meaning |
|---|---|
| **Image** | The disk file on the host |
| **Changes** | What the Mac wrote, kept apart from the image |
| **COW file** | The file that holds the changes of one mounted disk |
| **Original** | What a COW file is based on: an image, or another COW file |
| **Flush** | Write the changes to the image |
| **Discard** | Throw the changes away |
| **Locked disk** | A disk the Mac sees as read-only. Not the same as discard: there, the Mac can write |
| **Snapshot** | The whole Mac at one moment: CPU, memory, devices, disk contents. A separate feature, see section 9 |

### Not in this design

- **Keep:** leaving the image alone but finding the changes again next time. It
  isn't clear what a user should expect after killing the emulator.
- **Snapshots**, and **collapsing** a chain of COW files into one. The format
  allows both.
- **Shared folders.** They are host files, not images.

---

## 2. Flush or discard

The setting is per disk. Flush is the default, and behaves like a normal disk.

It is an attribute of the mounted disk, not another kind of disk. In a `.mac` file, it is
`keepChanges`, beside the `image` of a drive.

On the command line, `--discard-disks` makes every disk of that run discard, those inserted
later and those made by the Mac included. It wins over the `.mac` file.

| Event | Flush | Discard |
|---|---|---|
| The Mac ejects the disk | Flush | Keep the changes: the disk may come back |
| The Mac shuts down | Flush | Discard |
| The Mac restarts | Flush, then mount again | Keep the changes |
| The user closes the window, Mac still running | The Mac flushes its volumes (see below), then flush | Discard |
| The emulator stops in another way, Mac still running | Flush, as if the plug was pulled | Discard |
| The emulator crashes or is killed | Flush at the next mount | Delete at the next start |

**Pulling the plug can break a disk,** and System 6 has a bug that makes it likely. Its Control Panel keeps a copy of the
icons and names on its left side in the System file: the `'clst'` resource, 270 bytes for each control panel. When it opens
for the first time, or after one was added, the copy grows, and so does the System file.

- `UpdateResFile` writes the new content, with the index of the resources at its end. The new length of the file stays in
  memory, as for any open file.
- The Control Panel then calls `FlushVol`, that would write the length to the directory. But it reads the number of the
  volume with `MOVE.W $4E,...` instead of `MOVE.W $4E(A0),...`: from the vectors of the 68000, not from the volume
  (`$4E` is `vcbVRefNum`). `FlushVol` answers -35, no such volume, and nobody looks.
- Quit before Shut Down, and the directory still has the old length. The end of the index is out of reach, and the disk
  shows a "?" on every model. With the right number put in by the debugger, the disk starts again.

Seen with a fresh 6.0.8 disk, on a Plus and a Mac II. All the blocks that the Mac wrote were in the image.

The Control Panel of `extras/disks/6.0.8.hfs`, which we ship, was therefore opened once, before a proper Shut Down. The
bug only comes back when a control panel is added. The tests that need it put the 30 blocks that changed back
(`never_opened` in `test/run_script_tests.sh`). `6.0.8-color.hfs`, a copy with 32-Bit QuickDraw, was opened again on a
640 × 480 screen: the first time, System 6 centers the Control Panel, and saves its position in the System file.

**So closing the window isn't pulling the plug,** nor is Reboot. The emulator first calls `FlushVol` in the Mac, for each volume in a drive
(`src/guest/flush_volumes.h`). Nothing is installed in the Mac for this.

- It waits for an application to call `GetNextEvent` or `WaitNextEvent`, with the File Manager idle. The processor then runs
  our two instructions, from below the stack of the application, instead of that call. The application gets its registers
  back, and sees nothing.
- A PowerBook that sleeps is woken first.
- It copies the numbers of the volumes from the list of the Mac (`VCBQHdr`) before the first call. The list is empty after Shut
  Down, so a Plus that waits to be switched off quits at once.
- A Mac that is frozen, or shows a bomb, doesn't ask for events. The emulator goes on after 2 seconds, without touching its disks:
  its memory can't be trusted. Asking a second time doesn't wait.
- A document that wasn't saved is lost, as before.

It doesn't happen with a signal, `exit` or `guest reset` in a script, or a crash of the Mac.

**Restart:** a Mac ejects all its disks to restart, and `PutBackEjectedDisks()`
puts the hard disks back. An eject alone therefore can't mean "discard".
A discard disk keeps its changes until that Mac is closed, even if the user ejects it and
puts it back. So an ejected one stays open, with its lock.

### Changing it during a run

The mode is a field in the COW file's header, so it can change while the Mac runs. It
applies to everything written since the disk was mounted, or since its last flush. The user
does it with a checkbox in the overlay ([UI.md](UI.md#this-mac-its-disks)), or `guest disk keep` in the
debugger ([SCRIPTING.md](SCRIPTING.md#guest-disk)).

- **Flush to discard:** the header changes first, then the lock on the image becomes a shared
  one. The overlay asks before, as changes made earlier will be lost too.
- **Discard to flush:** needs the exclusive lock, an image we can write to, and that it is still
  the one that was mounted. Then the header changes. It is refused, with the reason, if another
  emulator uses the image, if it can't be written, or if it is a shipped disk.
- **A disk that is locked for the Mac**, because its image can't be written, can't change to
  discard: the Mac learns that when the disk is inserted. Start with `--discard-disks` instead.
- **After a `checkpoint`**, the mode can't change any more: other processes have the same file.

### Images we can't write to

| | Flush | Discard |
|---|---|---|
| The Mac sees | A locked disk, as today | A normal disk |

A SCSI disk is refused in flush mode, because [its driver doesn't ask](SCSI.md#1-today)
whether it is locked. The disc of a [CD-ROM drive](SCSI.md#a-cd-rom) isn't concerned: it is only
read, without a COW file.

### Shipped disks

A disk that comes with maxivmac, in a [template](MODEL.md#machine-folders) or anywhere in an installed `data/`,
is always in discard mode, so several Macs can use it at once. Its changes can't be kept there: turning that
on is refused.

---

## 3. The COW file

One file per mounted disk, with a unique name, in a `cow` folder in the user's data
folder (`UserDataDir()`). It is not beside the image: that folder may be read-only,
and several emulators may use the same image.

```
header    4 KB
table     one 32-bit entry per 4 KB piece of the disk
pieces    the changed pieces, in the order they were first written
```

An entry is 0 if the piece is unchanged, otherwise the number of its place among
the pieces, counted from 1. A 400 MB disk has about 100,000 entries, so a 400 KB
table. The file then grows only with what the Mac changes. A flat table is enough:
it is small, simple, and found with one division.

The header, in little-endian:

| Field | Use |
|---|---|
| Magic, format version | Refuse a file we don't understand |
| ID | Random, 128 bits. COW files based on this one refer to it |
| Mode | Flush or discard |
| State | Open, flushing or done, see section 5 |
| Disk size | In bytes. It never changes, and is also the size of the original |
| Kind of original | Image or COW file |
| Original: path | Where to find it |
| Original: file, date, checksum | For an image. The file is its number on the host, its creation time and its volume, see section 5 |
| Original: ID | For a COW file |
| Checksum of the header | Refuse a damaged one |

### Read and write

- **Read:** if the piece is in the table, read it from the COW file. Otherwise ask
  the original, which may be another COW file and does the same.
- **Write:** the first write to a piece copies the rest of that piece from the
  original, adds the piece at the end of the file, then sets the table entry. Later
  writes to the same piece replace it in place.

The table is also kept in memory. Its entries are written to the file straight away,
after the piece they point to, so killing the emulator loses nothing. A power cut on
the host can still lose or damage recent changes, as today (DEV-13).

If the data folder is full, the Mac gets a write error. At worst, a COW file needs
as much room as the image, plus the table.

---

## 4. Is it still the same original?

Changes applied to the wrong image destroy it. This matters only when a COW file is
used again after the emulator stopped, so only for flush.

- Which file it is on the host, its size and its modification date are recorded when the
  disk is mounted.
- The checksum is computed once, in the background, when the first change is written.
  The image can't change meanwhile: we hold its lock.
- On reuse, it must be the very same file. A user who resets a disk after a crash puts a
  fresh copy at the same place, sometimes with the same date: the old changes must not
  come back. This also refuses an image restored from a backup.
- Then the same size and date are enough. If the date differs, the checksum decides.

*(proposed)* Use MD5, which the project already has (`src/core/md5.h`). We guard
against mistakes, not attacks. Measured on one Mac, with the file already in memory:
0.2 s for 104 MB, 0.8 s for 409 MB.

An original that is a COW file is identified by its ID, not by a checksum. If A is
later collapsed into B, the result keeps B's ID and has the same contents, so what is
based on B stays valid.

---

## 5. Flush

1. If something changed, update the checksums in the header of a Disk Copy 4.2 image (DEV-6).
   They go through the COW file, like any other change, so an interrupted flush that is done
   again ends with the right ones. If there is no room for them, the image isn't touched and
   the changes stay in the COW file.
2. Set the state to *flushing*, and sync the COW file to disk.
3. Write each changed piece to the image. Sync the image, and check for errors.
4. Set the state to *done*, and delete the COW file. If it can't be deleted, its changes
   are not applied again later, over newer ones.

If a flush fails or is interrupted, the COW file is still there and still complete,
so the flush is simply done again, at the next mount. The user gets a message. The changes
can't be discarded any more: they are the only way to complete the image.

**An interrupted flush changes the image**, so its date and checksum no longer match
the header. That is what the *flushing* state is for: in that state, only the size is
checked. The limit is that we can't notice if someone replaces the image by another
one of the same size between the interruption and the next mount.

**If the image is moved to another volume after an interrupted flush**, we can't recognise
it by its file, and mounted it would be half-written. So while the original is missing, an
image that looks like it is refused, and the message says that it may be incomplete. It looks
like it if it has the same size and the first changed piece: a flush writes in the order of the
disk, so that piece is there. On a Mac's disk it usually holds the name and dates of the volume,
so another floppy of the same size is mounted normally, and so is a fresh copy. The limit is a
power cut on the host, which can keep later pieces and lose the first.

**If another program changes the image while the Mac runs**, despite the lock, the flush is
refused and the changes stay in the COW file. The next mount refuses the disk, as below.

### After a crash

When an image is mounted, in either mode, we first look for a COW file left behind for it. So
a disk of an earlier run that kept its changes, and crashed, is completed even if this run
discards its own:

1. Files whose lock is held belong to a running emulator, and are ignored.
2. Discard files are deleted.
3. A flush file for this image is flushed, and then the image is mounted.
4. If the image changed since, nothing is applied and **the disk is not mounted**. The
   message names both files, and the user can discard the changes, see below. Mounting
   anyway would create a second set of changes for the same image.

A flush file is found by the path of its image, or by which file it is on the host, so an
image that was renamed or moved on the same volume is still recognised. Changes are never
applied to a copy, even an identical one: the disk of a user's Mac often starts as a copy of a shipped one.

If the original is gone and an image looks like it (same size, and same date or checksum),
we can't know if it was moved from another volume or is just a copy. The changes are not
applied, the message names both files, and there is no way to apply them anyway. The same goes
for another file at the place of the original. While the original is still there, its copies are
mounted normally.

- **With a window**, the disk is not mounted until the user has answered, see below.
- **Without one, it is mounted as it is**, with a warning, and the changes are kept. Scripts run
  on fresh copies of a disk, and one that was killed must not stop the next. The warning comes
  back at each run until the COW file is deleted. An image that looks half-written is refused.

Not every disk has lasting file numbers. On Linux, FAT and exFAT make them up each time the
disk is mounted, so there we rely on the creation time. Files copied together can have the
same one, so it only confirms an image at its own path: one that was renamed on a USB stick
is not recognised, and is treated as a copy. The same goes for disks without creation times.

**The offer to discard.** In two cases the changes can't be added to the disk, and the window
asks what to do:

- They were left for another file.
- It is the right file, but another program changed it after the crash. What the Mac wrote in
  its last session can't be added any more.

*Discard* deletes the changes and mounts the disk as it is now. *Cancel*, the default, keeps
both files and doesn't mount the disk. The library does it with `discardLeftover()`, which
checks again: if the changes can be used after all, they are kept. Without a window, a disk that
was changed is refused, and the message names the COW file to delete.

**If the image is missing**, its changes are never deleted without asking: they may be the only
copy of someone's work. The window offers to discard them, once per run, when another disk is
mounted. *Cancel* keeps them, for instance if the image is on a drive that isn't connected, and
the question comes back at the next start. The other disk is mounted either way. Without a
window, there is only a message. A file without any changes is deleted.

**If the header of a COW file is damaged**, we can't tell which image it is for. The disk is
mounted, and the file is kept and reported: refusing would block every disk.

The search covers one user on one computer, since that is where the data folder is.

### Every way out must flush

One function in `disk_image.cpp` flushes all disks. A second call finds nothing to do.

| Way out | How it gets there |
|---|---|
| Closing the window, the Mac shuts down | `UnInitDrives()` |
| Scripts, `--verify`, the debugger, `--time-limit` | `std::exit()`, with `std::atexit()` |
| `SIGTERM`, `SIGHUP`, `SIGINT`, or closing the console on Windows | A flag, seen by the main thread, which calls `std::exit()`: `src/util/stop_signal.h` |
| `--time-limit` when the main thread is blocked, for instance at a prompt | The thread that ends the program flushes first. It waits up to 10 s for a disk access to finish |

A second signal ends the program at once, and then the changes are added at the next mount, as
after a crash.

---

## 6. Locks

| | Lock on the image | Effect |
|---|---|---|
| **Flush** | Exclusive, from mount to the end of the flush | Nobody else uses it, as today |
| **Discard** | Shared | Many can use it, nobody can change it |

An image that can't be written has a shared lock in flush mode too, so several emulators can
use it. Its COW file stays empty and is marked *discard*, or the others would take it for
one left behind.

**If the data folder has no locks**, as on some network disks, we can't tell after a crash
whether a COW file is in use. The disk is then refused until the user deletes that file, and
loses its changes. A warning says so when the disk is mounted.

Each emulator also holds an exclusive lock on its own COW files. That is how the
others know they are in use.

On Unix, creating a file and locking it are two steps. In between, another emulator can take
it for an abandoned file and delete it. So once the lock is held, we check that the path still
leads to this file, and take another name if not. A file is deleted before its lock is released.

The locks are advisory: they stop programs that check them, such as hfsutils and us.
On Windows, files are opened with a sharing mode that denies the others, so there no
program can write to the image of a mounted disk.

---

## 7. What changes for users

- **After a crash, the image is out of date** until it is mounted again. Host tools such
  as hfsutils see the disk as it was before the run.
- **Copying an image while the Mac runs** gives the disk as it was at mount, which is
  consistent. Today it can be anything.
- **Quitting takes longer** after large changes, since they are copied to the image.
- **Free space is needed in the data folder**, even if the image is on another volume. If it
  is full, the Mac gets a write error, and the user a message.
- **Images are files.** A device such as `/dev/sdb` can't be mounted any more.

### Speed

Measured in step 2 on one Mac, with a loop of driver calls at Max speed. Total time in
seconds, from the start of the emulator to its end, flush included. The best of five:

| | Before | With COW files |
|---|---|---|
| Start and boot, nothing else | 0.12 | 0.13 |
| Write 51 MB, 512 bytes at a time | 0.62 | 0.63 |
| Read 51 MB, 512 bytes at a time | 0.58 | 0.50 |
| Write 98 MB, 32 KB at a time | 0.15 | 0.31 |
| Read 98 MB, 32 KB at a time | 0.14 | 0.15 |

Large writes are slower because the data is written twice. That is still 300 MB/s, far more
than any of these Macs could use.

---

## 8. In the code

*(proposed)* A library, `src/storage/cow_file.{h,cpp}`, that knows nothing about the
Mac: open, read, write, flush, discard, recover. `disk_image.cpp` uses it for every disk of
the Mac: messages, checkpoints, and the end of the program. Two kinds of disk use that one:

- those of the disk driver, in `disk_io.cpp`: the driver keeps calling `vSonyTransfer()`;
- [SCSI hard disks](SCSI.md), which are never ejected, so they stay until the emulator ends.

In detail:

- **Disk Copy checksums** are in `src/storage/disk_copy.{h,cpp}`, and work on a disk alone:
  flushing after a crash happens before any Mac exists. `flush()` and `recover()` take a
  function to call just before the changes go to the image, so the library still knows nothing
  about image formats. The driver only recognises the format, with the same code.
- **`vSonyEjectDelete()`** deletes the image and its COW file. In discard mode, it only
  forgets the changes.
- **New disks** made by the Mac (`MakeNewDisk`) are ordinary flush disks.

### `checkpoint`

A checkpoint is a forked process ([checkpoint.h](../../src/debugger/checkpoint.h)), and two
processes can't add to the same file. So a checkpoint freezes the COW file of each disk, and
the Mac goes on with a new one that is based on it:

```
image  <-  written before the first checkpoint  <-  after "a"  <-  after "b"
           flushed or discarded at the end          always discarded
```

- **The new file is made at the first write** after the checkpoint, not at the checkpoint. Going
  back is common in tests, and most disks aren't written in between.
- **Going back to a checkpoint:** the process that runs deletes the files made since, then ends.
  The process that kept the checkpoint still has the older ones, and forks again.
- **At the end,** the process that runs deletes all the files but the first of each disk, and
  flushes or discards that one, as without checkpoints. The processes that only keep a
  checkpoint end without touching a disk, so an image is written once.
- **After a crash** of all of them, the first file is flushed at the next mount. The others are
  marked discard, so they are deleted.
- **A disk inserted after a checkpoint** gets a first file too, which stays empty: its image
  never changes. Ejected disks stay open until the end, as going back may need them.
- **Locks** belong to the opened file, which forked processes share. It is released when the last
  one closes it, or by a change of mode, which is refused after a checkpoint.
- **The checksum** is waited for before the fork (`finishChecksum()`): its thread doesn't exist in
  the new process.

What the Mac writes after the first `checkpoint` never goes to the image. What it wrote before
does, at the end.

Measured on one Mac: going back takes 1.3 ms, as when the changes were in memory, and 0.45 ms
more for a disk that was written since.

### Steps

Each step leaves the emulator working:

1. The library, with unit tests. Done.
2. Every disk through it, in flush mode, with recovery, every way out, and Windows locks. The
   window offers to discard changes that can't be added. Done.
3. Disk Copy checksums at flush. Done.
4. Discard: the command-line option, changing the mode during a run, shipped disks
   without a copy. Done, with `keepChanges` in the `.mac` file.
5. `checkpoint` on top of it, without its own changes in memory. Done.

### Tests

- The goldens must not change: the Mac sees the same disks.
- Kill the emulator, start again: the changes are in the image.
- Interrupt a flush at each stage, then redo it. A Disk Copy image ends with the right checksums.
- Change, replace, move or delete the original between two runs.
- Two emulators in discard mode on one image, which stays identical.
- Restart in discard mode keeps the changes.
- Change the mode during a run, both ways, and when it must be refused.
- Data folder full, image not writable.
- Checkpoints: go back twice, past another one, and with disks ejected and inserted in between.
  Kill all the processes, and end in every way.
- Disk speed before and after.

---

## 9. Later: snapshots

A snapshot can freeze the current COW file and start a new one on top, as `checkpoint`
would. Going back means dropping the newer file.
The rest of the feature is described in [SNAPSHOTS.md](SNAPSHOTS.md).

### Flushing under a snapshot

A snapshot holds only the pieces that had changed when it was taken. For the others, it
relies on the image, and a flush changes the image:

| | Image | Snapshot holds | Going back gives |
|---|---|---|---|
| Piece 1 changes, then a snapshot is taken | `1 2 3` | `1'` | `1' 2 3` |
| Piece 2 changes, then a plain flush | `1' 2' 3` | `1'` | `1' 2' 3`: wrong |
| The same, but the old piece 2 is saved first | `1' 2' 3` | `1' 2` | `1' 2 3` |

So before a flush overwrites a piece of the image, it copies the old one into every COW
file based **directly** on that image, unless that file already has its own version. Files
further up read through those, so they stay right too.

- **Who depends on what:** each header names its original, so the headers in the `cow`
  folder give the whole tree, including the snapshots of other Macs.
- **Order:** save the old pieces and sync them, write the image, record its new date and
  checksum in the files based on it, then delete the flushed file. If this is interrupted,
  it can be done again: pieces already saved are not saved twice.
- **Cost:** only the space of the pieces that the flush changes.
- **Limit:** snapshots of another user, or on another computer, can't be found. The image
  no longer matches what they recorded, so they are refused rather than wrong.

*(proposed)* Two more things to solve then:

- **Flushing a COW file based on another** is refused for now: such a file can only be
  discarded. It needs the steps above.
- **The frozen file of a snapshot** looks like one left by a crash, so it would be flushed or
  deleted at the next mount. It needs a mark of its own in the header.

Apart from that mark, the file format doesn't change. This is needed only once snapshots
outlive the emulator: those of `checkpoint` don't.

"Snapshot" already names the pictures on the launcher's icons
(`src/launcher/snapshots.h`). One of the two will need another name.

---

## 10. Prior art

The idea comes from the copy-on-write images in
[ZuluSCSI, PR 690](https://github.com/ZuluSCSI/ZuluSCSI-firmware/pull/690). What differs:

| | ZuluSCSI | Here |
|---|---|---|
| Changes | A file as large as the image | Grows with the changes |
| Map of changes | In memory, lost at power off | In the file, so a crash can be recovered |
| At the end | Always discarded | Flushed or discarded |
