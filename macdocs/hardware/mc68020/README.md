# The CPU of the Mac II: MC68020

- [mc68020.pdf](mc68020.pdf): Motorola's *MC68020 32-Bit Microprocessor User's Manual*, 1984
  (452 scanned pages).
- [mc68020.txt](mc68020.txt): its text, to search. One form feed per page.

For the instructions, prefer the [manual of the family](../m68000-family/README.md): it is eight years
more recent, and its text is reliable.

**A time in clock periods isn't exact on a 68020.** It depends on the cache, on alignment and on the
instructions around. The tables give a best case, a case in the cache and a worst case.

**Check numbers, tables and bit fields in the PDF.** The text comes from character recognition:
it confuses 0 and O, 1 and l, and figures are mostly lost.

| Section | Line in the text | Page in the PDF |
|---|---|---|
| 6.2 Exceptions: vectors, priorities, frames | 5746 | 127 |
| 6.3 Each exception in detail | 5970 | 131 |
| 6.4 Recovering from a bus error | 6396 | 139 |
| 6.5 Exception stack frames | 6530 | 142 |
| 7 Instruction cache | 6798 | 148 |
| 8 Coprocessor interface, for the FPU | 6967 | 152 |
| 9 Execution times: how to estimate them | 9025 | 190 |
| 9.2 Execution times: the tables | 9440 | 197 |
| A Condition codes | 11127 | 230 |
| B Each instruction | 11312 | 234 |
| C Opcodes | 18093 | 404 |
| E What the 68020 adds to the 68000 | 20227 | 444 |
