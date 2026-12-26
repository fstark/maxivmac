# Network adapters

What we want from Ethernet and the other ways to put an emulated Mac on a network.

**Status:** goals only. SLIP and our Ethernet driver exist; the rest is not implemented.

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

Today the two are tied together: each adapter is built directly on libslirp.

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

- **The network** works like a switch: it passes each frame to whoever it is for. SLIP has
  no Ethernet frames, so its adapter adds and removes that part, as it does today.
- **Whole frames** go through it, not only internet traffic. That is what keeps AppleTalk
  possible: libslirp ignores it, but another Mac wouldn't.
- **Several Macs** would need the same switch, but between several emulators.

---

## 4. What has to change

| | Today | Goal |
|---|---|---|
| Several adapters | Possible on the command line, but each creates its own private network | One network for all |
| Hardware address | A constant, the same in every emulator (`ethernet.cpp`) | One per adapter |
| Forwarded ports | Each adapter opens them all, so the second one fails | Opened once. The rule names the Mac's address, so it says which adapter to use |
| `.mac` file | SLIP only, through `serial-a` | Every adapter, and forwarded ports |
| Option name | `--slip-redir`, also used by our driver | A name that isn't about SLIP |

The first adapter must keep the address `10.0.2.15`: MacTCP is already set to it on
existing disks.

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

- Does libslirp work with several addresses on its side of the network? The design counts
  on it, and it has to be tested first.
- Does the DaynaPORT driver work on a Mac II? The fork has no SCSI there.

---

## 6. Order

1. Separate the network from the adapters: one network, one address per adapter, forwarded
   ports opened once. This doesn't depend on anything else.
2. All of it in the `.mac` file, once the format allows it.
3. The SCSI card, after the SCSI bus.
