# Network adapters

What we want from Ethernet and the other ways to put an emulated Mac on a network.

**Status:** SLIP, our Ethernet driver and a SCSI card work, alone or together, on one network, from
the command line or a [`.mac` file](MODEL.md#mac-file-format).

Related: [NETWORKING.md](NETWORKING.md) is about SLIP, and
[macsrc/ethernet/ETHERNET.md](../../macsrc/ethernet/ETHERNET.md) about our driver.

---

## 1. Two separate questions

**What does the Mac see?** An adapter:

| Adapter | Macs | For | Against |
|---|---|---|---|
| **SLIP**, on a serial port | All that run MacTCP | No extension of ours in the Mac | About 15 KB/s, internet protocols only |
| **Our driver** (`.ENET0`) | Tested on the Plus and Mac II | Fast, simple to install | Exists only in maxivmac, no AppleTalk |
| **[SCSI card](#2-the-scsi-card)** (DaynaPORT) | Those with [SCSI](SCSI.md) | Dayna's own driver, AppleTalk, and the disk also works on a real Mac with that card | Needs Dayna's software |

**What is it plugged into?** A network:

| Network | State |
|---|---|
| **Internet access**, through libslirp | Works |
| **Other emulated Macs** | Later |
| **The host's real network** | Later, if ever. It often needs administrator rights |

```sh
maxivmac --ethernet --serial-a=slip --net-redir=tcp:8080:10.0.2.15:80 disk.hfs
```

| Address | What |
|---|---|
| `10.0.2.15`, then `.16`, `.17` | The adapters. The Mac chooses, in MacTCP, so this is only a habit. But with SLIP, a forwarded port doesn't find another address until the Mac has sent something |
| `10.0.2.2` | The host, and the gateway to the internet |
| `10.0.2.3` | The name server |

The adapters count in this order: SCSI cards by ID, our driver, the modem port, the printer port.
`--net-redir` works with all of them: the address in it says which one.

---

## 2. The SCSI card

A DaynaPORT SCSI/Link, at any SCSI ID from 0 to 6:

```sh
maxivmac --model=MacSE --scsi4=daynaport system.hfs daynaport-7.7.1.dsk
```

It needs a Plus, SE, SE FDHD, Classic or Mac II, and a build with libslirp to reach the internet.

1. **Install the driver:** open *Installer* on Dayna's disk, and click *Install*. It finds the card,
   and adds AppleTalk 58 too. Restart.
2. **MacTCP:** in its control panel, choose **Ethernet Built-In**, not *EtherTalk*, which looks for
   a gateway inside AppleTalk. Then the address `10.0.2.15`, the mask `255.255.255.0`, and the
   gateway `10.0.2.2`. Restart.
3. **AppleTalk,** only if you need it: make it *Active* in the Chooser, then choose *EtherTalk* in
   the *Network* control panel. MacTCP doesn't need it. No other Mac is on the network yet.

### Tested

With driver 1.2.5 and MacTCP 2.0.6: a ping of `10.0.2.2`, then 1 to 4 MB each way over TCP, each
byte compared. The speeds are at 1x:

| Mac | Systems | To the Mac | From the Mac |
|---|---|---|---|
| Plus | 6.0.8, 7.0.1 | 53 KB/s | 51 KB/s |
| SE | 6.0.8, 7.0.1 | 59 KB/s | 51 KB/s |
| Mac II | 6.0.8, 7.0.1, 7.5.3 | 105 KB/s | 87 KB/s |

The same with the Mac started from a SCSI hard disk, and a CD-ROM drive on the bus. At 16x, all the
bytes are right too.

### What goes wrong

| When | What happens | Why |
|---|---|---|
| Plus or SE, 6.0.8, EtherTalk chosen | "Address error" at each restart | A bug of Dayna's driver: it reads through a global that isn't set yet while the Mac starts. [A real SE](https://tinkerdifferent.com/threads/bluescsi-v2-daynaport-wifi.2857/page-8) with the same software crashes at each start too. 7.0.1 is fine |
| Plus or SE, 6.0.8, MacTCP already loaded | "Could not switch to EtherTalk" | There isn't enough memory for both. 7.0.1 is fine |

A new System 6 on a Plus has one more trap, in MacTCP itself: see
[NETWORKING.md](NETWORKING.md#what-goes-wrong).

### Two adapters in one Mac

MacTCP uses one at a time, the one chosen in its control panel:

| Adapters | What MacTCP shows |
|---|---|
| The card and SLIP | Two icons |
| The card and our driver | One *Ethernet Built-In*: ours |
| Two cards | One *Ethernet Built-In*: the card with the highest ID |

### The delay

The card has no interrupt: the driver asks it for frames every 4 to 10 ms. MacTCP misses an answer
that comes too early, so each frame waits in the card. How late an answer must be read, from
thousands of pings of MacTCP Ping:

| Mac | Some are lost up to | None lost from |
|---|---|---|
| Mac II | 1.5 ms | 2.6 ms |
| Plus | 9.2 ms | 10 ms |
| SE | 10.2 ms | 10.5 ms |

It is `DaynaPort::kDelay`, 12 ms of the Mac's CPU time. The speeds are the same with 10 or 15 ms.

The other two adapters need a delay for the same reason. Answers lost in 1000 pings:

| Mac | Our driver, 1 to 2 ms | 2 to 3 ms | 3 to 4 ms | 5 to 6 ms (now) | SLIP, up to 1 tick | 1 to 2 ticks (now) |
|---|---|---|---|---|---|---|
| Mac II | 1 | 0 | 0 | 0 | 44 | 0 |
| Plus | 110 | 2 | 0 | 0 | 124 | 0 |
| SE | 105 | 0 | 0 | 0 | | |

The longer delays don't slow transfers down. A page in Netscape 2.01, on a Mac II with 7.1: 20 KB/s
with our driver (19 before) and 1.4 KB/s with SLIP (the same before). With our driver, Netscape is
the limit: it gets 16 KB/s through the DaynaPORT, and 3 KB/s when it has text to lay out.

---

## 3. Goals

1. **Any number of adapters.** A `.mac` file lists them, as it lists disks. Like a real Mac
   with a card and a modem, one Mac can have several, each with its own address.
2. **Adapters are plugged into a network.** There is one for now: internet access.
3. **Forwarded ports belong to the network,** not to an adapter.
4. **SLIP and our driver stay** as they are for the Mac. We don't extend our driver: it
   replaces a piece of the Mac instead of emulating one.

### Not now, but still possible

- **Several Macs on one network,** for file sharing and games.
- **AppleTalk.** Two ways exist: over Ethernet, which the SCSI card can do, or over the
  serial port (LocalTalk). We removed the old LocalTalk code; it is still in git.

### Out of scope

- **A NuBus card.** It would be the faithful choice for a Mac II, but takes much more work,
  and the SCSI card covers that Mac too.

---

## 4. How it fits together

```
SLIP (serial port)    our driver    SCSI card
          \               |            /
                    the network
         passes Ethernet frames, opens forwarded ports
                         |
                      libslirp
```

- **The network** works like a switch: it passes each frame to the adapter it is for, and a
  broadcast to all the others. SLIP has no Ethernet frames, so its adapter adds and removes that
  part.
- **libslirp is the gateway:** it gets the broadcasts too, and what is for no adapter.
- **Whole frames** go through it, not only internet traffic. That is what keeps AppleTalk
  possible: libslirp ignores it, but another Mac wouldn't.
- **Each adapter has its own hardware address,** given by the network when it is plugged in. The
  first has always the same, so that nothing changes for existing disks.
- **Time:** the network adds no delay. MacTCP misses an answer that comes at once, so each adapter
  that needs a delay has its own.
- **Several Macs** would need the same switch, but between several emulators.

| File in `src/devices/` | Role |
|---|---|
| `network.{h,cpp}` | The switch, `Network`, and what an adapter implements, `NetworkAdapter`. It doesn't know libslirp |
| `slirp_net.{h,cpp}` | libslirp, as the gateway |
| `serial_slirp.{h,cpp}` | SLIP |
| `ethernet.{h,cpp}` | The host side of our driver |
| `scsi_daynaport.{h,cpp}` | The SCSI card. It is also a [SCSI device](SCSI.md#the-network-card) |

libslirp accepts any number of addresses on its network, tested with version 4.9: two adapters can
use the same port at the same time, and a forwarded port can lead to an address it has never seen.

---

## 5. What is left

| | Today | Goal |
|---|---|---|
| Hardware address | One per adapter, but the same ones in every emulator | Different in every emulator, for several Macs on one network |

---

## 6. Good to know

- **The Mac can reach the host.** From the Mac, `10.0.2.2` is the host's own `127.0.0.1`, so
  programs in the Mac can use services meant to be private to the host.
- **Snapshots:** open connections can't be saved. Going back to a snapshot should cut them
  all, by starting the network afresh, so that programs get a clear error.
- **The fork** has `ethhub`, a program that links several emulators. See
  [INTEL.md](../INTEL.md#ethernet).

---

## 7. Order

1. One network, one address per adapter, forwarded ports opened once: done.
2. The SCSI card: done.
3. All of it in the `.mac` file: done.
