# Sharing a disk between Macs

How several Macs use the same disk image, each with its own changes, and how one of them can
improve that image.

**Status:** draft, nothing is implemented. Points marked *(proposed)* were not discussed, and
section 10 lists the open questions. The screens and the `.mac` format come later, in their own specs.

---

## 1. Use cases

### 1.1 Each Mac has its own copy of a good disk

I have a carefully prepared System 7.1 disk, with utilities, games and applications. I want to use
it on a Plus and on a Mac II.

- Each Mac behaves as if it had its own copy: it can write anywhere, and the other never sees it.
- Nothing is really copied. Each Mac stores only what it changed.
- What a Mac changed is still there the next time it starts.
- I can throw away the changes of one Mac, and it is back to the good disk.

### 1.2 Improve the good disk

I find a great application, and want it on the good disk.

- I create a Mac on that disk, install the application, and arrange the icons and windows until I am happy.
- I **push**: `7.1.hfs` itself now has the application. It is still one ordinary disk image, which any
  other program can open.
- The other Macs notice nothing, even if they are running. They keep the disk they had, with their
  own changes.

### 1.3 Get the improved disk on the other Macs

My Plus still sees the old disk. I choose one of these:

- **Delete its changes and use the updated disk.** What the Plus changed is worth less than the new disk.
- **Move to the new version.** The Plus starts from the new disk, with its old one beside it,
  read-only. I copy what I want to keep, over several days if needed, then drop the old one.
- **Do nothing.** The Plus works as before, for as long as I want.

A Mac never does this by itself: it says that a new version exists, and the user decides.

### 1.4 A project on top of a disk of tools

I have a disk with everything needed to write programs in C. I start a project on it.

- My work stays in the changes of that Mac. I never want to push it.
- At the end I copy my work out, or make this a **separate disk**: a complete image, which no longer
  depends on the disk of tools.

### 1.5 An ordinary disk

One Mac, one image, and what the Mac writes goes to the image. This is what happens today, and it doesn't
change.

### Not supported

- **Merging.** A Mac has its own changes or the new version, never both. Changes are pieces of a disk,
  not files, so only the user can combine them, by copying files in the Finder.
- **One disk used from two computers**, or by two users of one computer.
- **Changing the size** of a disk.
- **A source on top of another source**, such as "7.1 with tools" that stores only the tools. The files allow
  it, but the user would have a tree of disks to manage. Make "7.1 with tools" a separate disk instead.

---

## 2. Terms

| Term | Meaning |
|---|---|
| **Image** | The disk file on the host, `7.1.hfs` |
| **Piece** | 4 KB of a disk, the unit in which changes are stored |
| **COW file** | A file with some pieces of a disk. The others are found in its parent |
| **Source** | An image that Macs use with their own changes |
| **Version** | The contents of a source at one moment. A push makes a new one |
| **Parent, child** | A COW file is the child of the file it is based on: the image, or another COW file |
| **Push** | Make the changes of one Mac the new version of the source |
| **Undo file** | A COW file that holds the old pieces that a push replaced, so it gives the older version |
| **Map** | A small file for each source: its versions, its files, and the Macs that use it |

---

## 3. The model

The files of a source form a tree:

```
7.1.hfs                      the image: version 2
├── Workshop                 its own changes, on version 2
└── undo file                version 1
    ├── Plus                 its own changes, on version 1
    └── Mac II               its own changes, on version 1
```

| | Read-only COW file | Read-write COW file |
|---|---|---|
| Where | Between the image and the Macs | At the end of a branch |
| Used by | Any number of Macs | One Mac, for one of its disks |
| Holds | What makes a version different from its parent | Everything this Mac changed |

To read a piece, a Mac looks in its own file, then in each parent up to the image. It writes only to
its own file.

A Mac's file says "I am on version 1 of this source", never which file is its parent. Only the
map says which files give version 1, so files can be reorganised without touching those of the Macs.

### The rule behind everything

> **What a Mac sees never changes under it.** Versions are created and forgotten, never changed.

The guest keeps parts of its disk in memory, so changing the disk under it would corrupt it. The files
can be reorganised at any time, as long as every version still gives exactly the same data.

### A source only changes by a push

A Mac can't use a source as an ordinary disk (1.5), or the Finder's own writes would make a new version each
time that Mac closes. We offer the Mac its own changes instead.

### What may be done to the files

1. **A read-only COW file only grows.** A piece can be added if it is the one its parent
   already gives. This is always safe, even for a Mac that doesn't know about it yet.
2. **A read-only COW file is only removed whole.** It is taken out of the map first, and deleted once no
   running Mac can still be reading it.
3. **The image is the only file that is overwritten**, and only a piece that all its children have,
   once every running Mac knows it.

Old data therefore moves in one direction, from the parent to its children. New data goes the other way
only once, into the image, at the end of a push.

The read-write file of a Mac never counts as holding a copy of an old piece. It has its own data there,
and still needs the old piece if its changes are dropped.

---

## 4. Push

Only a Mac that is shut down, and is on the latest version, can push. A Mac on an older version would
undo the improvements made since. It moves to the latest version first.

Workshop pushes, while the Plus and the Mac II run:

| | What happens | Files |
|---|---|---|
| **1** | Workshop's file becomes read-only: **it is version 2, from this moment**. Workshop gets a new, empty file | `7.1.hfs` = v1, `pushed` = v2 |
| **2** | An empty undo file is put between the image and version 1 | `undo` = v1 |
| **3** | The old copy of each pushed piece is added to every other child of the image, and synced to disk | |
| **4** | The map announces that the image will be written. **Wait until every running Mac has refreshed** | |
| **5** | The pushed pieces are written to the image, which is synced | `7.1.hfs` = v2 |
| **6** | The pushed file is taken out of the map. Once every running Mac has refreshed, it is deleted | |

- **For the user, the push is done after step 1.** The rest is housekeeping, which can take its time. If it
  is delayed, only `7.1.hfs` itself is out of date, and the user can see that.
- **A push takes everything** that Mac changed: preferences and high scores too. The user sees the
  list of changed files before confirming *(proposed)*.
- **A Mac that wasn't shut down properly** can't push, as its disk may be incomplete *(proposed)*.
- **No second copy of the disk** is made. An undo file is about as large as what was pushed.
- **Pushing again before the housekeeping is over** is allowed. If the image isn't being written yet, the
  latest version first gets every piece it needs to be directly on the image. Otherwise, the first push is
  finished before the next one is written.

### Forgetting a version

A version is forgotten when no Mac uses it, unless it is the latest. Its file is then:

- removed, if it has no children;
- **collapsed** otherwise: its pieces are added to its children, which then get its parent as their own.

So there is never more than **one file for each old version still in use**. When every Mac is on the
latest version, only the image and the Macs' own files are left.

---

## 5. The other operations

All of them need the Mac to be shut down.

| Operation | What happens | What is lost |
|---|---|---|
| **Drop the changes** | The Mac gets an empty file, on the same version | Its changes |
| **Delete the changes and use the updated disk** | The Mac gets an empty file, on the latest version | Its changes |
| **Move to the new version** | The Mac gets a second, empty file on the latest version, and starts from it. The old disk is mounted too, read-only | Nothing yet |
| … **Finish** | The old file is deleted | Its old changes, except what was copied |
| … **Go back** | The new file is deleted | What was done since the move |
| **Duplicate the Mac** | The new Mac gets a copy of the file, on the same version. From then on, each has its own changes | Nothing |
| **Make it a separate disk** | A complete image is written, and the Mac uses it as an ordinary disk | Nothing, but it gets no new versions |

**Duplicating** copies the changes, not the disk. Two Macs could share them instead, by freezing the file of the
first and giving each a new one on top. That only saves space, and the user would see no difference, so it can
be added later without changing anything here.

Losing changes always needs the user's agreement, with the list of the files concerned *(proposed)*.

---

## 6. Running Macs

### The map

There is one map per source. It is always replaced as a whole, so a crash leaves the old one or the new one.
It holds:

- a **number**, which goes up at each change;
- how to recognise the image: its path, size, date, checksum, and which file it is on the host;
- each version, and the file that gives it;
- each COW file, and its parent;
- **each Mac's file, and the version it is on**;
- the work in progress: whether the image is being written, and which files wait to be deleted.

A lock lets one program at a time change it. A Mac adds itself **before** it reads anything from
the disk, so every running Mac is in the list.

### Refresh

1. About once a second, a running Mac checks the number of the map.
2. If it went up, the Mac reads the map again, and the tables of the files it needs.
3. It switches to them **between two disk accesses**.
4. It confirms, by writing the number of that map in its own file.

"Every running Mac has refreshed" means that each has confirmed the number of the announcement, or a later
one. A Mac is running if it holds the lock on its file, so one that crashed isn't waited for.

| Case | What happens |
|---|---|
| **A Mac doesn't answer**: paused in the debugger, for example | The housekeeping waits. Nothing else is blocked |
| **A Mac starts during a push** | It reads the latest map, so there is nothing to wait for |
| **A `checkpoint` is restored** | That process remembers an old map. It must refresh before its first read |

---

## 7. When something goes wrong

**The housekeeping keeps nothing in memory.** Each step is decided from the files alone, so after a crash
it simply continues. If the image was half-written, every version still reads correctly, because no Mac
gets those pieces from the image. Only another program would see an incomplete image.

| Case | What happens |
|---|---|
| **A Mac crashes** | Its own file is still there, and is used again at the next start |
| **A Mac's folder is on a drive that isn't connected** | The map knows which version it uses, so that version is kept. The user can decide to give it up |
| **A Mac we don't know**, from a folder copied by hand | If its version still exists, it is added to the map. If not, the disk is refused and its changes are kept |
| **Another program changed the image** | The disk is refused for every Mac, and all the changes are kept. They work again if the right image is put back |
| **The image is missing** | The same |
| **No space left** | The housekeeping stops, and continues later. Nothing is lost |

The last risk can't be removed: **every Mac on a source depends on its image.** If the image is deleted
or changed by another program, and there is no backup, the changes of all these Macs are unusable. For a
project that matters, "make it a separate disk" is the real protection, and the UI should say so.

---

## 8. What changes in the code

This builds on [COW.md](../features/COW.md), and keeps its file format: a table and 4 KB pieces.
Today, a COW file can already be based on another one.

| Today | With sources |
|---|---|
| Two modes: flush and discard | A third one: **keep**. The user chooses where changes go: to the disk, to this Mac, or nowhere |
| "Keep" is left out, as it wasn't clear what to expect | This spec answers it |
| COW files are in one folder, and are temporary | A Mac's own changes are in that Mac's folder, and stay. Read-only files and the map are in a folder for each source, in the user's data folder *(proposed)* |
| A COW file left behind is flushed or deleted at the next mount | Not those of a source |
| The original never changes while it is used | The image can be written while Macs run |
| The locks are on the image | The map needs its own lock. On Windows, the image must be opened so that a push can write to it |
| [Flushing under a snapshot](../features/COW.md#flushing-under-a-snapshot) | Replaced by the undo file. A saved snapshot counts as a user of its version |

A Mac that forgets its changes ("nowhere") reads the source like any other, so it is also in the map while
it runs. The same goes for a read-only mount.

**How much do Macs write by themselves?** This is measured on copies of our 100 MB disks: start, do nothing, shut
down. A Mac's own file starts at this size, plus its table (about 100 KB for a 100 MB disk).

| | First start | Second start |
|---|---|---|
| Plus, System 6.0.8 | 16 KB | 4 KB |
| Mac II, System 7.1 | 100 KB | 12 KB |

---

## 9. How we know it works

### Done: a simulation of the logic

Sections 4 and 6 were simulated one small step at a time: Macs that start, stop, write, push, and refresh
late, while the housekeeping can be interrupted between any two steps. After each step, every Mac and every
version must still see the right data.

| | Runs | Failures |
|---|---|---|
| The procedure above | 120,000 | **0** |
| Step 3 left out | 6,000 | 5,402 |
| Step 5 without waiting | 6,000 | 2,402 |
| Step 6 without waiting | 6,000 | 1,227 |
| Waiting for the number before the announcement | 6,000 | 57 |

At the end of each run, the image was the latest version, with one file for each old version in use. Once
all the Macs had taken the latest version, only the image was left.

This says nothing about real files, power cuts, or separate processes.

### To write, before any UI

- **A stress test with real files and processes:** Macs that read and write while others push, all killed at
  random. Every read is checked.
- **Each interruption of a push**, step by step, then continued.
- **A real Mac that runs during a push**, then opens an application it hasn't used yet.
- **Each case of section 7.**
- **All of it on Windows**, because of its file locks.

---

## 10. Open questions

1. **What is the default for a new disk?** *Proposed:* "to this Mac" for the disks we ship, "to the disk" for
   the user's own images.
2. **What if the image is moved** to another drive? *Proposed:* the user shows us where it is, and we accept it if
   its checksum is right.
3. **What if a Mac is deleted?** *Proposed:* it no longer counts, so its version can be forgotten. If it is taken
   back from the Trash after that, its disk is refused.
4. **Can a lost map be rebuilt** from the COW files? Each would have to repeat its own line of the map, and keep it
   up to date. *Proposed:* no, but keep two copies of the current map. An older one could be wrong.
5. **Who does the housekeeping?** *Proposed:* the window that lists the machines, or else the next maxivmac that
   opens the disk.
6. **How to tell two versions apart in the Finder?** During a move, both disks have the same name.
7. **The words.** "Source", "push" and "version" are used here for precision. The UI may need others.
