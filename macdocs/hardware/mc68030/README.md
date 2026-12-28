# The CPU of the IIx, IIcx and SE/30: MC68030

- [mc68030.pdf](mc68030.pdf): Motorola's *MC68030 Enhanced 32-Bit Microprocessor User's Manual*, third
  edition, 1990 (608 scanned pages).
- [mc68030.txt](mc68030.txt): its text, to search. One form feed per page.

We don't emulate it yet: see [issue 16](https://github.com/fstark/maxivmac/issues/16). What it adds to
a 68020 is mostly an MMU (section 9) and a data cache (section 6). It has no `CALLM` and `RTM`.

What each instruction does is in the [manual of the family](../m68000-family/README.md), with the MMU
ones in its section 6.

**Check numbers, tables and bit fields in the PDF.** The text comes from character recognition:
it confuses 0 and O, 1 and l, and figures are mostly lost.

| Section | Line in the text | Page in the PDF |
|---|---|---|
| 1.2 What the 68030 adds | 1296 | 34 |
| 6 Instruction and data caches | 6465 | 139 |
| 6.3 Cache control: CACR, CAAR | 7511 | 158 |
| 8.1 Each exception in detail | 13084 | 269 |
| 8.2 Recovering from a bus error | 14253 | 295 |
| 8.4 Exception stack frames | 14475 | 300 |
| 9.1 MMU: translation tables | 14911 | 308 |
| 9.3 Transparent translation (`TT0`, `TT1`) | 15466 | 318 |
| 9.5 Translation tables in detail | 15653 | 322 |
| 9.6 Differences with the 68851 MMU | 17174 | 353 |
| 9.7 MMU registers | 17206 | 354 |
| 9.8 MMU instructions | 17737 | 365 |
| 11.6 Execution times | 23535 | 488 |
| 12.1 Replacing a 68020 with a 68030 | 25497 | 527 |
| A The whole family compared | 28407 | 581 |
