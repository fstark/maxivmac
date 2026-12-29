# maxivmac Ethernet

An extension for the emulated Mac that gives MacTCP an Ethernet network. There is
no emulated card: its driver, `.ENET0`, exchanges whole frames with maxivmac.

    MacTCP  ->  .ENET0 (ethernet.s)  ->  registers (src/devices/ethernet.cpp)  ->  libslirp

## Use

1. Copy `maxivmac Ethernet.bin` to the Mac's Extensions folder, for example with
   `hcopy -m "maxivmac Ethernet.bin" ":System Folder:Extensions:"`.
2. Start maxivmac with `--ethernet`. Without it, the extension does nothing.
3. In the MacTCP control panel, choose **Ethernet Built-In** with the address
   10.0.2.15. In **More…**, choose **Manually** and the gateway 10.0.2.2. Restart.

The host is 10.0.2.2 and the name server 10.0.2.3, as with `--serial-a=slip`.
`--net-redir` works too. `--diag=net` shows the frames.

Tested with MacTCP 2.0.6, on the Mac II with 7.0.1 and 7.1 (ping, UDP, Netscape 2.01)
and the Plus with 7.0.1 and 6.0.8 (ping, UDP).

## Build

`./build.py`, with `brew install m68k-elf-binutils`.

## How it works

**Registers.** 32 words after those of the other extensions, at `$60` from the
base: command (`$60`), result (`$62`), p0 (`$64`) and p1 (`$68`). They are apart
because the interrupt can come while the Mac uses the others. The commands are in
`src/devices/ethernet.cpp`.

**Interrupt.** maxivmac asks for a level 3 interrupt as long as frames wait. No
model uses that level, so the driver has the vector (`$6C`) for itself. It gives
each frame to the handler attached to its protocol, which reads it with
ReadPacket and ReadRest: see the Ethernet Driver chapter of Inside Macintosh.

**Addressing mode.** The interrupt goes back to the Mac's normal mode before it
calls a handler. QuickDraw switches a Mac II from 24 to 32-bit addresses while it
draws, and MacTCP's handler address has flags in its top byte: called in that mode,
it crashes. `NetSpeed` doesn't draw and never showed it; Netscape did, in half the runs.

**Delay.** A frame takes 5 to 6 ms to arrive. With no delay, the answer to a ping
comes before the end of the call that sent it, and MacTCP misses it.

## Not like a real card

- Copying a frame costs the Mac nothing here. A real driver uses the processor.
- There is no speed limit, and nothing is lost but what the Mac leaves waiting
  (more than 32 frames).
- All the emulated Macs have the same hardware address.
- Multicast addresses and ERead without a handler are not supported.
