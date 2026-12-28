# The instructions of the 68000 family

- [m68000-family.pdf](m68000-family.pdf): Motorola's *M68000 Family Programmer's Reference Manual*
  (M68000PM/AD), 1992 (646 pages).
- [m68000-family.txt](m68000-family.txt): its text, to search. One form feed per page.

**Start here for what an instruction does**, on any model: 68000, 68020, 68030, 68040, the 68881 FPU
and the 68851 MMU. When models differ, the description of the instruction says so. For the way a
processor handles exceptions, memory and time, see its own manual:
[mc68000](../mc68000/README.md), [mc68020](../mc68020/README.md), [mc68030](../mc68030/README.md)
and [mc68881](../mc68881/README.md).

This PDF isn't a scan, so its text is reliable. Figures are still easier to read in the PDF.

| Section | Line in the text | Page in the PDF |
|---|---|---|
| 1.3 Supervisor registers: SR, CACR, MMU | 779 | 19 |
| 2.2 Addressing modes | 2055 | 45 |
| 2.5 The full extension word of the 68020 | 2828 | 63 |
| 3.2 How each instruction sets the condition codes | 4050 | 88 |
| 4 Integer instructions, A to Z | 4853 | 105 |
| 5 Floating-point instructions | 13014 | 303 |
| 6 Supervisor instructions, with the MMU ones | 19463 | 455 |
| 8.2 Opcode map | 23785 | 560 |
| A Which processor has which instruction | 25678 | 597 |
| B.1 Exception vectors | 27222 | 628 |
| B.2 Exception stack frames | 27285 | 630 |
| B.3 FPU stack frames | 27642 | 637 |
