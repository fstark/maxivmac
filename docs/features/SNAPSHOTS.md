# Snapshots

Save the whole Mac at one moment, and go back to it later.

**Status:** goals and main design, nothing is implemented. Points marked *(proposed)*
were not discussed yet.

---

## 1. Goals

1. **Save and load a snapshot** from the Control overlay, next to Reboot.
2. **The same from the debugger,** with two commands, so scripts can use it.
3. **A snapshot is a file.** It survives quitting the emulator.

### Rules

- **What is inside the Mac goes back in time, the outside world doesn't.**
- **One machine:** a snapshot records the model, memory size and ROM, and loads on nothing else.
- **One version:** it loads only in the version of maxivmac that saved it. This keeps the
  format trivial. A format that lasts can come later, if we want one.

### Not now

- **Shared folders.** They are real files on the host, and don't go back. There is no obvious
  good answer. *(proposed)* At first, refuse to save while the Mac has a shared file open.
- **`checkpoint`** stays as it is. It copies the whole process, so it can't be saved to a
  file, and it needs `--headless`.

---

## 2. What has to be saved

| Part | How |
|---|---|
| **Memory, screen memory** | Large blocks, copied. This is nearly all of the size |
| **Devices, processor, timers** | Their state, see section 3 |
| **Disks** | The current COW file is frozen, and a new one starts on top. See [COW.md](COW.md) |

### What isn't

| | After a load |
|---|---|
| **Network connections** | Cut: the network starts afresh, so programs get a clear error |
| **Links to the host:** sockets, sound output, open files | Untouched |
| **The clock** | It goes back too. A setting in the `.mac` file will say whether to follow the host's clock, at boot and after a load |

### How big is it?

Measured on the compiled code, December 2026:

- **Devices:** 54 global variables, and members of a few classes, in about 15 files. Around
  3 KB, of which 2 KB is the sound buffer. No emulated chip uses strings or vectors.
- **Processor:** about 500 bytes, without its instruction table, which never changes.

The data is simple. The work is deciding, for each variable, whether it is part of the Mac.

---

## 3. State in the code

**A device declares its state, and the system saves it.** There is no save or restore code
per device, and so no list of fields to forget to update.

- A state is a **struct of plain data**, copied whole: no strings, vectors or pointers.
- Before saving, the system tells the object, so that it can **bring its state up to date**.
  For example, it turns a pointer into an offset.
- After loading, the system tells it again, so that it can do **the opposite**.

Most objects need neither call.

```cpp
class Stateful
{
public:
	virtual ~Stateful() = default;
	virtual const char *name() const = 0;
	virtual std::span<std::byte> stateBytes() = 0;
	virtual void beforeSave() {}
	virtual void afterLoad() {}
};

template <class State, class Base = Stateful> class WithState : public Base
{
	static_assert(std::is_trivially_copyable_v<State>, "a state is plain data");

public:
	std::span<std::byte> stateBytes() final { return std::as_writable_bytes(std::span(&state_, 1)); }

protected:
	State state_{};
};
```

`Device` becomes a `Stateful`, and a device names its state:

```cpp
class RTCDevice : public WithState<RTCState, Device> { … };
```

The processor is not a `Device`, but can use `WithState` directly.

*(proposed)* This shape: an ordinary interface, so that the system can go through a list of
objects, and one small template that does the copying. It was tried in a small program, not
in the emulator.

### Rules for the two calls

- **`beforeSave()` changes nothing for the Mac.** A Mac that was saved must run on exactly as
  if it had not been.
- **All states are copied before the first `afterLoad()`,** because some objects need the
  state of others: the memory map depends on several devices.
- **Text or lists,** if ever needed, go in a fixed-size array in the state.

### Places that need thought

| Where | Why |
|---|---|
| Processor | Keeps pointers into memory: saved as offsets |
| Memory map | Made of pointers. Not saved, but rebuilt after a load |
| Timers and wires | Each mixes values, which are state, with functions to call, which aren't |
| Screen | The window must follow if the snapshot has another size or depth |
| Keys, mouse, dates | About 35 shared variables, to sort one by one: the Mac's or the host's? |

Keys not yet delivered and network packets not yet received are dropped.

---

## 4. Forgetting nothing

A forgotten variable is the real danger: the Mac comes back, looks fine, and fails later.

| Mistake | What finds it |
|---|---|
| A string or vector in a state | The compiler |
| State outside a state struct | A test that lists the variables of the compiled files. Each one is in a state, or on a list of exceptions with the reason. Anything else fails |
| A pointer in a state, or a wrong decision | The replay test |

**The replay test:** save, run on, and note the result. Load the snapshot in a new emulator,
run just as far, and compare. The goldens already rely on runs being identical. Comparing
state by state says which object is wrong.

Two limits to know about:

- The first test sees variables outside a class. A member of a device left out of its state is
  only found by the replay test.
- Structs can have unused bytes between fields. They must not count as a difference.

---

## 5. The file

*(proposed)* A header (version of maxivmac, model, memory size, ROM), then one block per
object: name, size, bytes. Memory is one of the blocks. Disks are not inside: the header names
the frozen COW file of each. The files go in a `snapshots` folder in the user's data folder.

A snapshot is saved between two instructions. If anything doesn't match when loading, the
running Mac is left as it is, and the message says why.

---

## 6. Order

Steps 1 to 4 need nothing else, and are useful without snapshots:

1. `Stateful` and `WithState`, with the clock as first user, and the test that lists variables.
2. One device per commit. The goldens must not change. Reset can then be `state_ = {}`, which
   helps with the incomplete Restart (DEV-1).
3. Processor, timers, wires, memory map, and the shared variables.
4. The replay test, without disk changes.
5. Disks, once the [COW files](COW.md) exist.
6. The file, the Control overlay and the debugger commands.

**From now on:** new devices, such as [SCSI](SCSI.md) and [network adapters](ETHERNET.md), keep
their whole state in one plain struct.

---

## 7. Open questions

- **How many snapshots?** One that is replaced each time, or several with a name or a date?
- **Loading from another Mac:** should the launcher be able to start a Mac from a snapshot?
- **The word itself:** it already names the launcher's icon pictures
  (`src/launcher/snapshots.h`) and the steps of a golden (`state_recorder.hpp`). The code will
  need distinct names.
