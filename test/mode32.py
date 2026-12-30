#!/usr/bin/env python3
"""Runs the Macs with the ROM of the II FDHD in 32-bit mode, with System 7.1 and MODE32.

Usage: test/mode32.py [--emu FILE] [--only TEXT] [--jobs N] [--keep]
  --emu   the emulator (default: bld/macos/maxivmac)
  --only  only the models whose name contains TEXT, such as SE30
  --jobs  how many Macs at a time (default: 4)
  --keep  keep the disks, scripts, logs and screenshots

MODE32 is installed from its floppy, and 32-bit addressing turned on in the Memory control
panel, as a user would.  Then each Mac:
  - starts with 32 MB, sees them all, restarts and shuts down;
  - starts with 2 MB, where a 24-bit address of the ROM is outside of the memory;
  - runs a program in virtual memory, if it has an MMU (test/scripts/virtual_memory.dbg).

Needs https://github.com/fstark/maxivmac-disks, looked for in $MAXIVMAC_DISKS, or
~/Development/maxivmac-disks.  Without it the test is skipped: it ends with the code 77.
"""
import argparse, os, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DISKS = Path(os.environ.get('MAXIVMAC_DISKS') or Path.home() / 'Development/maxivmac-disks')
MODE32 = DISKS / 'tools/mode32-7.5.dsk'
SYSTEM = ROOT / 'extras/disks/7.1.hfs'
BIG_MEMORY = ROOT / 'macsrc/tests/bigmemory/Big Memory.dsk'
SKIPPED = 77

START = 'wait text "Trash"\nwait for 10s\n'
# The SE/30 has a mechanical switch: the Mac asks to use it, and the emulator doesn't quit
SHUT_DOWN = 'guest menu "Special" "Shut Down"\n'

INSTALL = START + '''
guest click icon "Mode32 V7.5" double
wait for 8s
guest click icon "MODE32 Installer" double
wait for 10s
guest click button "Install"
wait for 15s
guest click button "Do Not Register"
wait for 15s
guest click button "OK"
wait for 15s
guest click button "Restart"
''' + START + '''
guest click icon "Macintosh" double
wait for 6s
guest click icon "System Folder" double
wait for 6s
guest click icon "Control Panels" double
wait for 6s
guest type "Memory"
wait for 1s
guest key cmd-O
wait text "32-Bit"
wait for 6s
guest click 173 143
wait for 3s
guest screenshot panel.png
guest key cmd-W
# The Finder loses a menu chosen too early
wait for 10s
''' + SHUT_DOWN

# $CB2 is 1 in 32-bit mode.  The menu under the apple shows the memory.
LARGE = START + '''
print (0xcb2).b
guest drag 20 10 40 30
wait text "32,768K"
wait for 2s
guest screenshot about.png
guest key cmd-W
wait for 10s
guest menu "Special" "Restart"
''' + START + 'print (0xcb2).b\n' + SHUT_DOWN

SMALL = START + 'print (0xcb2).b\n' + SHUT_DOWN


class Failure(Exception):
    pass


def run_mac(emulator, model, folder, name, script, options, is_off_expected=True):
    """What the emulator wrote.  The script ends when the Mac is off."""
    end = ''
    if is_off_expected:
        end = 'wait text "safe to switch off"\nexit 0\n' if model == 'SE30' else 'wait off\nexit 0\n'
    path = folder / f'{name}.dbg'
    path.write_text('set default-timeout 600s\n' + script + end)
    result = subprocess.run(
        [emulator, f'--userdir={folder}/user', f'--datadir={ROOT}/data', '--headless', '--silent', '--unthrottled',
         f'--model={model}', '--diag=bus', '--time-limit=200', f'--dbg-script={path}', *options],
        cwd=folder, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log = result.stdout.decode('utf-8', 'replace')
    (folder / f'{name}.txt').write_text(log)
    errors = [line for line in log.splitlines() if line.startswith(('Error', 'FAIL', 'TIMEOUT', 'GUEST FATAL'))]
    if is_off_expected and (result.returncode or errors):
        raise Failure(f'{name}: ' + (' '.join(errors) or f'the emulator ended with the code {result.returncode}'))
    return log


def check_32_bits(log, name, starts):
    if log.count('$00000001 (1)') != starts:
        raise Failure(f'{name}: not in 32-bit mode')


def test(model, emulator, work):
    folder = work / model
    folder.mkdir()
    disk = shutil.copyfile(SYSTEM, folder / 'disk.hfs')
    floppy = shutil.copyfile(MODE32, folder / 'mode32.dsk')
    run_mac(emulator, model, folder, 'install', INSTALL, [f'--pram={folder}/pram', '--ram=8M', disk, floppy])

    options = [f'--pram={folder}/pram']
    check_32_bits(run_mac(emulator, model, folder, 'large', LARGE, [*options, '--ram=32M', disk]), 'large', 2)
    check_32_bits(run_mac(emulator, model, folder, 'small', SMALL, [*options, '--ram=2M', disk]), 'small', 1)
    if model == 'MacIIFDHD':
        return
    # Virtual memory needs a SCSI disk
    subprocess.run([emulator.parent / 'imgutil', 'mkdisk', disk, '-o', folder / 'disk.img'], check=True,
                   stdout=subprocess.DEVNULL)
    shutil.copyfile(BIG_MEMORY, folder / 'floppy.dsk')
    script = (ROOT / 'test/scripts/virtual_memory.dbg').read_text().replace('info mmu\n', 'info mmu\nprint (0xcb2).b\n')
    log = run_mac(emulator, model, folder, 'virtual', script, [*options, '--ram=2M', '--scsi0=disk.img'], False)
    check_32_bits(log, 'virtual', 1)
    if 'pages of 4096 bytes' not in log or 'text match "Memory good"' not in log:
        raise Failure('virtual: the program failed')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--emu', type=Path, default=ROOT / 'bld/macos/maxivmac')
    parser.add_argument('--only', default='')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--keep', action='store_true')
    options = parser.parse_args()
    if not MODE32.exists():
        print(f'SKIPPED, nothing was tested: needs {MODE32}')
        return SKIPPED
    emulator = options.emu.resolve()
    if not emulator.exists():
        sys.exit(f'{emulator} not found')
    chosen = [model for model in ('MacIIFDHD', 'IIx', 'IIcx', 'SE30') if options.only in model]
    if not chosen:
        sys.exit(f'no model is called {options.only}')
    work = Path(tempfile.mkdtemp(prefix='maxivmac-mode32.'))
    failed = 0

    def one(model):
        start = time.time()
        problem = None
        try:
            test(model, emulator, work)
        except (Failure, OSError, subprocess.CalledProcessError) as error:
            problem = str(error)
        print(f'{model:12} {"FAIL: " + problem if problem else "ok"}  ({time.time() - start:.0f} s)', flush=True)
        return problem is not None
    try:
        with ThreadPoolExecutor(options.jobs) as pool:
            failed = sum(pool.map(one, chosen))
    finally:
        if options.keep or failed:
            print(f'Kept in {work}')
        else:
            shutil.rmtree(work)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
