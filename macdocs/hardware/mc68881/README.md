# The FPU: MC68881 and MC68882

- [mc68881.pdf](mc68881.pdf): Motorola's *MC68881/MC68882 Floating-Point Coprocessor User's
  Manual*, first edition, 1987 (396 scanned pages).
- [mc68881.txt](mc68881.txt): its text, to search. One form feed per page.

The Mac II has an MC68881. Our emulation is in `src/cpu/fpu_emdev.h` (instructions,
exceptions, frames), `src/cpu/fpu_arith.h` (rounding, special numbers) and `src/cpu/fpu_math.h`
(the library that calculates).

**Check numbers, tables and bit fields in the PDF.** The text comes from character recognition:
it confuses 0 and O, 1 and l, and figures are mostly lost.

| Section | Line in the text | Page in the PDF |
|---|---|---|
| 2.2 Control register: rounding, exceptions enabled | 1765 | 39 |
| 2.3 Status register: conditions, exceptions | 1897 | 41 |
| 3.3 Packed decimal format | 2457 | 51 |
| 3.6 All formats in detail: zero, infinity, NaN | 2616 | 53 |
| 4.3 Accuracy of the results | 3165 | 62 |
| 4.4 Conditional tests | 3331 | 65 |
| 4.6 Each instruction | 3773 | 72 |
| 4.7 Encoding | 9490 | 177 |
| 6.1 Exceptions of the FPU | 12153 | 219 |
| 6.4 `FSAVE`, `FRESTORE` and their frames | 13643 | 244 |
| 8.5 Execution times | 17813 | 301 |

## Where we differ

- **`FMOVE` of a control register and `FMOVEM` report a pending exception.** The manual says that they
  don't (4-68, 4-72), but Apple's MacTest Pro only passes if reading the FPSR does. WinUAE does the
  same.
- **`FATANH` of 1 is +infinity, and of -1 is -infinity.** The manual has them the other way around
  (4-20, 6-13). Mathematics and Motorola's own code for the 68040 agree with us.
- **No busy frame.** A real FPU can be interrupted by `FSAVE` in the middle of an instruction. Ours has
  always finished it, so it never writes such a frame, and refuses to load one. A step of MacTest
  Pro's FPU test needs it.
- **The functions (`FSIN`, `FLOGN`...)** are right to about 50 bits, not to the last one, and their
  last bits are not those of a real 68881.
