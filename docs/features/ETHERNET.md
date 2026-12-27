# Network adapters

What we want from Ethernet and the other ways to put an emulated Mac on a network.

**Status:** SLIP and our Ethernet driver work, alone or together, on one network. The SCSI card
and the `.mac` file are not done.

Related: [NETWORKING.md](NETWORKING.md) is about SLIP, and
[macsrc/ethernet/ETHERNET.md](../../macsrc/ethernet/ETHERNET.md) about our driver.

---

## 1. Two separate questions

**What does the Mac see?** An adapter:

| Adapter | Macs | For | Against |
|---|---|---|---|
| **SLIP**, on a serial port | All that run MacTCP | No extension of ours in the Mac | About 15 KB/s, internet protocols only |
| **Our driver** (`.ENET0`) | Tested on the Plus and Mac II | Fast, simple to install | Exists only in maxivmac, no AppleTalk |
| **SCSI card** (DaynaPORT), later | Those with SCSI | Dayna's own driver, AppleTalk, and the disk also works on a real Mac with that card | Needs [SCSI](SCSI.md), and Dayna's software |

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

The adapters count in this order: our driver, the modem port, the printer port. `--net-redir`
works with all of them: the address in it says which one.

---

## 2. Goals

1. **Any number of adapters.** A `.mac` file lists them, as it lists disks. Like a real Mac
   with a card and a modem, one Mac can have several, each with its own address.
2. **Adapters are plugged into a network.** There is one for now: internet access.
3. **Forwarded ports belong to the network,** not to an adapter.
4. **SLIP and our driver stay** as they are for the Mac. We don't extend our driver: it
   replaces a piece of the Mac instead of emulating one.
5. **The SCSI card** comes once the SCSI bus is there.

### Not now, but still possible

- **Several Macs on one network,** for file sharing and games.
- **AppleTalk.** Two ways exist: over Ethernet, which would come with the SCSI card, or over
  the serial port (LocalTalk). We removed the old LocalTalk code; it is still in git.

### Out of scope

- **A NuBus card.** It would be the faithful choice for a Mac II, but takes much more work,
  and the SCSI card should cover that Mac too.

---

## 3. How it fits together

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

libslirp accepts any number of addresses on its network, tested with version 4.9: two adapters can
use the same port at the same time, and a forwarded port can lead to an address it has never seen.

---

## 4. What is left

| | Today | Goal |
|---|---|---|
| `.mac` file | SLIP only, through `serial-a` | Every adapter, and forwarded ports |
| Hardware address | One per adapter, but the same ones in every emulator | Different in every emulator, for several Macs on one network |

The syntax in the `.mac` file waits for a more structured format, like the settings of disks
([COW.md](COW.md)) and SCSI devices ([SCSI.md](SCSI.md)).

---

## 5. Good to know

- **The Mac can reach the host.** From the Mac, `10.0.2.2` is the host's own `127.0.0.1`, so
  programs in the Mac can use services meant to be private to the host.
- **Snapshots:** open connections can't be saved. Going back to a snapshot should cut them
  all, by starting the network afresh, so that programs get a clear error.
- **The fork** has a DaynaPORT, written for the SCSI bus we plan to take, and `ethhub`, a
  program that links several emulators. See [INTEL.md](../INTEL.md#ethernet).

### Open questions

- Does the DaynaPORT driver work on a Mac II? The fork has no SCSI there.

---

## 6. Order

1. One network, one address per adapter, forwarded ports opened once: done.
2. All of it in the `.mac` file, once the format allows it.
3. The SCSI card, after the SCSI bus.
