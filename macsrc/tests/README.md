The smoke tests for the maxivmac INIT

First, we take the init from ../init/maxivmac INIT and we inject it into two hfs disks, one 608, one 701. For this, we use the ad2bin tool and the hcopy command.

We then create a file with the build number in shared/BUILD.txt

Then, we launch 4 macs in a row, plus and II with 608 and 701.


We mount a test shared drive and open a file from within, checking that 

## Clipboard

`clipboard.sh [INIT directory]` checks clipboard sync on System 6.0.8, on a Plus and a Mac II (about 30 seconds). Run it after any change to the INIT. The scripts are `clip-apps.dbg` and `clip-images.dbg`.

## Launching

`launch.sh [INIT directory]` checks `guest launch` and `guest exittoshell` on a Plus and a Mac II, with the System 6 Finder, MultiFinder and System 7, from a disk and from a shared drive (about 30 seconds). The script is `launch.dbg`.

## Using the Mac by name

`screen.sh [INIT directory]` opens TeachText from its icon, types, quits and answers the alert with `guest screen`, `guest menu` and `guest click`, without any position, on a Plus and a Mac II with the System 6 Finder, MultiFinder and System 7 (about 40 seconds). `ONLY=system7` runs only the matching Macs. The script is `screen.dbg`.

## The shared drive

`drive.py [--init DIR] [--mac TEXT] [--only NAMES]` does what people do with a shared drive (open, save, copy, rename, trash, aliases, eject, restart, changes on the host) on a Plus and a Mac II with System 6.0.8, 7.0.1, 7.1 and 7.5.3, and checks the files on the host (about 4 minutes). 7.5.3 needs the [maxivmac-disks](https://github.com/fstark/maxivmac-disks) repo in `~/Development`. To add a System, add its disk to `SYSTEMS`.
