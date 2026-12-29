This is maxivmac, a modernisation of the minivmac mac emulator

It supports emulating vintage macs, form the 128k to the MacII across a variety of platforms.

See [docs/GLOSSARY.md](docs/GLOSSARY.md) for project terminology.

In reference/ there is a branch that contains the original project with some changes suitable for non-regression testing.

Original Apple disks and tools (Systems 1.1 to 7.5.3, floppies, formatting tools) are in the [maxivmac-disks](https://github.com/fstark/maxivmac-disks) repo, normally checked out at `~/Development/maxivmac-disks`. Work on copies. Tests that run in the CI can't depend on it.

Large books and manuals, with their text to search, are in the [maxivmac-docs](https://github.com/fstark/maxivmac-docs) repo, normally checked out at `~/Development/maxivmac-docs`. Add new ones there, not in `macdocs/`.

NEVER USE `git add -A` OR `git add .` — ONLY STAGE THE SPECIFIC FILES YOU CHANGED.
