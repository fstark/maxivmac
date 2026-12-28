# The FPU: MC68881 and MC68882

- [mc68881.pdf](mc68881.pdf): Motorola's *MC68881/MC68882 Floating-Point Coprocessor User's
  Manual*, first edition, 1987 (396 scanned pages).
- [mc68881.txt](mc68881.txt): its text, to search. One form feed per page.

The Mac II has an MC68881. Our emulation is in `src/cpu/fpu_emdev.h` and `src/cpu/fpu_math.h`.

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

What we don't have yet, packed decimal and exceptions, is in
[issue 99](https://github.com/fstark/maxivmac/issues/99).
