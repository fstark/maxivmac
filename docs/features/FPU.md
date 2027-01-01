# FPU

The Mac II has an MC68881. Our emulation is in `src/cpu/fpu_emdev.h` (instructions, exceptions, frames),
`src/cpu/fpu_arith.h` (rounding, special numbers), `src/cpu/fpu_math.h` (the library that calculates) and
`src/cpu/packed_decimal.h`.

It follows Motorola's *MC68881/MC68882 Floating-Point Coprocessor User's Manual*. The page numbers below are those of the
manual, which is in [maxivmac-docs](https://github.com/fstark/maxivmac-docs/blob/master/hardware/mc68881/README.md) with its text and an index.

## Where we differ

- **`FMOVE` of a control register and `FMOVEM` report a pending exception.** The manual says that they
  don't (4-68, 4-72), but Apple's MacTest Pro only passes if reading the FPSR does. WinUAE does the
  same.
- **`FATANH` of 1 is +infinity, and of -1 is -infinity.** The manual has them the other way around
  (4-20, 6-13). Mathematics and Motorola's own code for the 68040 agree with us.
- **On a 68030, it is a 68882:** `FSAVE` writes its frames, of 60 bytes when idle. Nothing else differs.
- **No busy frame.** A real FPU can be interrupted by `FSAVE` in the middle of an instruction. Ours has
  always finished it, so it never writes such a frame, and refuses to load one. A step of MacTest
  Pro's FPU test needs it.
- **The functions (`FSIN`, `FLOGN`...)** are right to about 50 bits, not to the last one, and their
  last bits are not those of a real 68881.
