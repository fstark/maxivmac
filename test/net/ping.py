#!/usr/bin/env python3
"""Pings the host with Apple's MacTCP, through each network adapter.

Usage: test/net/ping.py [--emu FILE] [--only TEXT] [--jobs N] [--keep]
  --emu   the emulator (default: bld/macos/maxivmac)
  --only  only the setups whose name contains TEXT, such as slip or MacII
  --jobs  how many Macs at a time (default: 3)
  --keep  keep the disks, scripts, logs and screenshots

Each setup starts from a clean System.  The program copies MacTCP to it, configures the
network in the Mac as a user would, restarts, and runs MacTCP Ping.

Needs hfsutils, and the disks of https://github.com/fstark/maxivmac-disks, looked for in
$MAXIVMAC_DISKS, or ~/Development/maxivmac-disks.  Without them the test is skipped: it ends
with the code 77.  From an idea of Matthew Deaves (test/net in matthewdeaves/maxivmac).
"""
import argparse, os, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DISKS = Path(os.environ.get('MAXIVMAC_DISKS') or Path.home() / 'Development/maxivmac-disks')
NETWORK = DISKS / 'tools/network.dsk'
DAYNA = DISKS / 'tools/daynaport-7.7.1.dsk'
DRIVER = ROOT / 'macsrc/ethernet/maxivmac Ethernet.bin'
SKIPPED = 77

START = 'wait text "Trash"\nwait for 20s\n'
RESTART = 'guest menu "Special" "Restart"\n' + START

# Dayna's own installer, from its floppy
INSTALL_DAYNA = '''
guest click icon "DaynaPORT" double
wait for 8s
guest click icon "Installer" double
wait text "Continue"
wait for 8s
guest key Return
wait text "Easy Install"
wait for 10s
guest key Return
%s
wait text "successful"
wait for 5s
guest click button "Restart"
''' + START

# Closing MacTCP's panel after a change crashes a 68000 when AppleTalk is inactive, as in a new
# System 6: MacTCP reads through ABusVars ($2D8), which is still -1
ACTIVATE_APPLETALK = '''
guest drag 20 10 50 108 20
wait for 12s
guest click button "Active"
wait for 5s
guest click button "Continue"
wait for 6s
guest key cmd-W
wait for 6s
'''

# From the startup disk: a restart ejects the floppies
PING = '''
%s
wait for 12s
guest type "10.0.2.2"
wait for 3s
# In real time: the host may take longer to answer than a Mac without a speed limit waits
set unthrottled off
guest key Return
wait text "out/in"
set unthrottled on
wait for 2s
guest screenshot "ping.png"
guest screen
'''


# The network goes on after a sleep.  The Mac asks first, as AppleTalk is active.
SLEEP = '''
guest key cmd-Q
wait for 10s
guest menu "Special" "Sleep"
wait for 5s
guest click button "Sleep"
wait for 5s
print pc
guest key x
wait for 15s
'''
ASLEEP = '$009046BE '


class System6:
    """The Control Panel: all positions are on the 512x342 screen of a compact Mac"""
    disk = '6.0.8.hfs'
    folders = {'control panel': ':System Folder:', 'extension': ':System Folder:', 'application': ':'}
    open_mactcp = 'guest drag 20 10 50 124\nwait for 12s\nguest click text "MacTCP"\nwait for 10s\n'
    close_mactcp = 'guest click 107 42\nwait for 10s\n'
    adapter, more, address = (343, 71), (295, 281), (322, 214)
    dialog = (0, 0)
    open_item = 'guest click icon "Macintosh" double\nwait for 8s\nguest click icon "{}" double'
    prepare = ACTIVATE_APPLETALK
    slip_heap = 384 * 1024  # MacTCP can't load InterSLIP in the 256 KB that 6.0.8 gives itself
    during_install = after_dayna = ''


class System7:
    """The control panel in its own window: positions on the 640x480 screen of a Mac II"""
    disk = '7.1.hfs'
    folders = {'control panel': ':System Folder:Control Panels:', 'extension': ':System Folder:Extensions:',
               'application': ':'}
    # The Finder needs 9 seconds to show the control panels.  Until then, it ignores Command-O.
    open_mactcp = ('guest click icon "Macintosh" double\nwait for 6s\n'
                   'guest click icon "System Folder" double\nwait for 6s\n'
                   # The first time, the Finder loads all their icons, and ignores the keyboard meanwhile
                   'guest click icon "Control Panels" double\nwait for 12s\n'
                   'guest type "mact"\nwait for 5s\nguest key cmd-O\nwait text "2.0.6"\nwait for 6s\n')
    close_mactcp = 'guest click 114 51\nwait for 10s\n'
    adapter, more, address = (259, 80), (222, 294), (230, 222)
    # By its name: the Finder ignores some double-clicks after a restart
    open_item = ('guest click icon "Macintosh" double\nwait for 8s\n'
                 'guest type "{}"\nwait for 3s\nguest key cmd-O')
    dialog = (64, 69)  # where "More..." opens, compared to System 6
    prepare = ''
    slip_heap = None  # it grows by itself
    during_install = 'wait text "automatically quit"\nwait for 5s\nguest key Return\n'
    after_dayna = ''


class PowerBook7(System7):
    """A 68000 with System 7: MacTCP crashes there too when AppleTalk is inactive"""
    prepare = after_dayna = '''
guest drag 20 10 50 108 20
wait for 12s
guest click button "Active on restart"
wait for 6s
guest key Return
wait for 4s
guest key cmd-W
wait for 6s
guest menu "Special" "Restart"
''' + START


class System7SmallScreen(System7):
    """On the 512x342 screen of an SE/30, which is that of the Plus"""
    dialog = (0, 0)


def configure(system):
    """MacTCP: the second adapter it lists (the first is LocalTalk), and the addresses by hand"""
    def at(x, y):
        return f'{x + system.dialog[0]} {y + system.dialog[1]}'
    return f'''
{system.open_mactcp}
guest click {system.adapter[0]} {system.adapter[1]}
wait for 3s
guest screenshot "adapter.png"
guest click {system.more[0]} {system.more[1]}
wait for 6s
guest click button "Manually"
wait for 2s
# The mask, 255.255.255.0: a slider, which misses a move that is too long
guest mousedown {at(276, 103)}
guest mousemove {at(336, 103)}
wait for 1s
guest mousemove {at(391, 103)}
wait for 1s
guest mouseup
wait for 2s
guest click {at(106, 244)} double
wait for 2s
guest type "10.0.2.2"
wait for 4s
# MacTCP refuses a name server without a domain
guest click {at(256, 276)}
wait for 1s
guest type "example.net"
wait for 5s
guest key tab
guest type "10.0.2.3"
wait for 5s
guest click {at(427, 276)}
wait for 2s
guest screenshot "more.png"
guest click button "OK"
wait for 4s
guest click {system.address[0]} {system.address[1]} double
wait for 2s
guest type "10.0.2.15"
wait for 5s
guest screenshot "address.png"
{system.close_mactcp}
'''


def choose_slip(system):
    """MacTCP: InterSLIP, which gives it the addresses"""
    return f'''
{system.open_mactcp}
guest click {system.adapter[0]} {system.adapter[1]}
wait for 3s
guest screenshot "adapter.png"
{system.close_mactcp}
'''


CONNECT_SLIP = '''
%s
wait for 15s
guest screenshot "slip1.png"
guest menu "File" "New"
wait for 5s
guest type "maxivmac"
guest key Return
wait for 5s
guest click text "maxivmac" double
wait for 8s
guest type "10.0.2.15"
wait for 2s
guest key tab
guest type "10.0.2.3"
wait for 2s
guest screenshot "slip2.png"
guest click button "OK"
wait for 4s
set unthrottled off
guest click button "Connect"
wait for 5s
set unthrottled on
guest screenshot "slip3.png"
guest key cmd-Q
wait for 8s
'''

# The serial chip has no power in a sleep, and InterSLIP doesn't know
RECONNECT_SLIP = '''
%s
wait for 12s
set unthrottled off
guest click button "Disconnect"
wait for 3s
guest click button "Connect"
wait for 5s
set unthrottled on
guest key cmd-Q
wait for 8s
'''


class Setup:
    def __init__(self, link, model, system, options, files, script, floppies, system_heap=None):
        self.name = f'{link}-{model}-{system.disk[:-4]}'
        # With its 2 MB and 7.1, an LC has too little memory for Dayna's installer
        memory = ['--ram=4M'] if model == 'LC' else []
        self.model, self.system, self.options = model, system, options + memory
        self.files, self.script, self.floppies = files, script, floppies
        self.system_heap = system_heap


def setups():
    for model, system in (('MacPlus', System6), ('LC', System7), ('PB100', PowerBook7), ('MacII', System7), ('IIx', System7),
                          ('SE30', System7SmallScreen)):
        ping_host = PING % system.open_item.format('MacTCP Ping')
        again = SLEEP + ping_host if model == 'PB100' else ''
        slip_again = again and SLEEP + RECONNECT_SLIP % system.open_item.format('InterSLIP Setup') + ping_host
        yield Setup('ethernet', model, system, ['--ethernet'], {'maxivmac Ethernet': 'extension'},
                    START + system.prepare + configure(system) + RESTART + ping_host + again, [])
        yield Setup('daynaport', model, system, ['--scsi4=daynaport'], {},
                    START + INSTALL_DAYNA % system.during_install + system.after_dayna + configure(system)
                    + RESTART + ping_host + again, [DAYNA])
        yield Setup('slip', model, system, ['--serial-a=slip'],
                    {'InterSLIP': 'extension', 'InterSLIP Setup': 'application'},
                    START + system.prepare + choose_slip(system) + RESTART
                    + CONNECT_SLIP % system.open_item.format('InterSLIP Setup')
                    + ping_host + slip_again, [], system.slip_heap)


def make_disk(setup, folder):
    """A copy of the clean System, with MacTCP and what the adapter needs"""
    disk = folder / 'disk.hfs'
    shutil.copyfile(ROOT / 'extras/disks' / setup.system.disk, disk)
    env = dict(os.environ, HOME=str(folder))  # for these processes only: hfsutils keeps its state there

    def run(*command):
        subprocess.run(command, cwd=folder, env=env, check=True, stdout=subprocess.DEVNULL)
    run('hmount', shutil.copyfile(NETWORK, folder / NETWORK.name))
    for name in ('MacTCP', 'MacTCP Ping', 'InterSLIP 1.0.2d2:InterSLIP', 'InterSLIP 1.0.2d2:InterSLIP Setup'):
        run('hcopy', '-m', ':' + name, name.split(':')[-1] + '.bin')
    run('humount')
    shutil.copyfile(DRIVER, folder / DRIVER.name)
    run('hmount', disk)
    for name, kind in {'MacTCP': 'control panel', 'MacTCP Ping': 'application', **setup.files}.items():
        run('hcopy', '-m', name + '.bin', setup.system.folders[kind] + name)
    run('humount')
    if setup.system_heap:
        with open(disk, 'r+b') as file:
            file.seek(0x86)  # bbSysHeapSize, in the boot blocks
            file.write(setup.system_heap.to_bytes(4, 'big'))
    return disk


def ping(setup, emulator, work):
    """What went wrong, or None"""
    folder = work / setup.name
    folder.mkdir()
    disks = [make_disk(setup, folder)]
    for floppy in setup.floppies:
        disks.append(shutil.copyfile(floppy, folder / floppy.name))
    script = folder / 'ping.dbg'
    script.write_text('set default-timeout 300s\n' + setup.script + 'exit 0\n')
    result = subprocess.run(
        [emulator, f'--userdir={folder}/user', f'--datadir={ROOT}/data', '--headless', '--silent', '--unthrottled',
         f'--model={setup.model}', *setup.options, '--diag=net,slip', '--time-limit=300', f'--dbg-script={script}', *disks],
        cwd=folder, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log = result.stdout.decode('utf-8', 'replace')
    (folder / 'log.txt').write_text(log)
    if result.returncode:
        errors = [line for line in log.splitlines() if line.startswith(('Error', 'FAIL', 'TIMEOUT', 'GUEST FATAL'))]
        return ' '.join(errors) or f'the emulator ended with the code {result.returncode}'
    pings = setup.script.count('wait text "out/in"')
    if log.count('= 5/5/0/0') != pings:
        return 'the host did not answer all 5 pings' + ', before and after a sleep' * (pings > 1)
    if pings > 1 and ASLEEP not in log:
        return "the Mac didn't sleep"
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--emu', type=Path, default=ROOT / 'bld/macos/maxivmac')
    parser.add_argument('--only', default='')
    parser.add_argument('--jobs', type=int, default=3)
    parser.add_argument('--keep', action='store_true')
    options = parser.parse_args()
    missing = [str(path) for path in (NETWORK, DAYNA) if not path.exists()]
    missing += [tool for tool in ('hmount', 'hcopy', 'humount') if not shutil.which(tool)]
    if missing:
        print('SKIPPED, nothing was tested: needs ' + ', '.join(missing))
        return SKIPPED
    emulator = options.emu.resolve()
    if not emulator.exists():
        sys.exit(f'{emulator} not found')
    chosen = [setup for setup in setups() if options.only in setup.name]
    if not chosen:
        sys.exit(f'no setup is called {options.only}')

    work = Path(tempfile.mkdtemp(prefix='maxivmac-ping.'))
    failed = 0

    def one(setup):
        start = time.time()
        try:
            problem = ping(setup, emulator, work)
        except (OSError, subprocess.CalledProcessError) as error:
            problem = str(error)
        print(f'{setup.name:26} {"FAIL: " + problem if problem else "ok"}  ({time.time() - start:.0f} s)', flush=True)
        return problem is not None
    try:
        with ThreadPoolExecutor(options.jobs) as pool:
            failed = sum(pool.map(one, chosen))
    finally:
        if options.keep or failed:
            print(f'Kept in {work}')
        else:
            shutil.rmtree(work)
    print(f'{len(chosen) - failed} of {len(chosen)} reached the host')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
