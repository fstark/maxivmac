# The CPU of the 128K to the Classic: MC68000

- [mc68000.pdf](mc68000.pdf): Motorola's *M68000 8-/16-/32-Bit Microprocessors User's Manual*
  (M68000UM/AD), ninth edition, 1993 (216 scanned pages).
- [mc68000.txt](mc68000.txt): its text, to search. One form feed per page.
- [mc68000-1983.pdf](mc68000-1983.pdf) and [mc68000-1983.txt](mc68000-1983.txt): the *MC68000 16-Bit
  Microprocessor* data sheet of April 1983 (100 scanned pages). It describes how the 68000 fetches
  instructions in advance, which the 1993 manual leaves out.

What each instruction does is in the [manual of the family](../m68000-family/README.md).

**Use the times of section 8, not 7.** Section 7 is for processors with an 8-bit bus, such as the
68008, and section 9 for the 68010.

**Check numbers, tables and bit fields in the PDF.** The text comes from character recognition:
it confuses 0 and O, and in the times `4(1/0)` can become `4(110)`, and figures are mostly lost.

| Section | Line in the text | Page in the PDF |
|---|---|---|
| 5.4 Bus error and `HALT` | 3467 | 76 |
| 6.1 User and supervisor modes | 4323 | 94 |
| 6.2 Exceptions: vectors, priorities, frames | 4433 | 97 |
| 6.3 Each exception in detail | 4800 | 104 |
| 6.3.9.1 Bus error, and its stack frame | 5024 | 109 |
| 8 Execution times | 5822 | 126 |
| B 6800 peripherals, such as the VIA | 9191 | 202 |

In the 1983 data sheet:

| Section | Line in the text | Page in the PDF |
|---|---|---|
| 7.1.2 Instruction prefetch | 3761 | 72 |
