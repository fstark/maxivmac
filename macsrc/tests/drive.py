#!/usr/bin/env python3
"""Everyday use of a shared drive, on a Plus and a Mac II with each System.

Usage: macsrc/tests/drive.py [--init DIR] [--mac TEXT] [--only NAME[,NAME...]] [--keep]
  --init  directory of the INIT (default: macsrc/init)
  --mac   only the Macs whose name contains TEXT, such as MacII or 701
  --only  only these tests

Takes about 4 minutes.  Needs hfsutils, bld/macos/maxivmac and bld/macos/ad2bin.
Each Mac boots once, then goes back to a checkpoint before each test.  Tests check
the files on the host, or the text on the Mac's screen.  A System whose
disk is missing is skipped: 7.5.3 is in the maxivmac-disks repo.
"""
import argparse, os, re, shutil, subprocess, sys, tempfile, threading, time
from pathlib import Path

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent.parent
DISKS = Path.home() / 'Development/maxivmac-disks'
EMU = ROOT / 'bld/macos/maxivmac'
INIT = 'maxivmac INIT'
BINARY = bytes(range(256)) * 20
ACCENTS = 'café crème END\n'
LONG = 'Minutes of the planning meeting, '

# System: disk, volume, folder of the INIT, text editor
SYSTEMS = {
    '608': (TESTS / '608.hfs', 'Macintosh', ':System Folder:', 'TeachText'),
    '701': (TESTS / '701.hfs', 'Macintosh', ':System Folder:', 'TeachText'),
    '710': (ROOT / 'extras/disks/7.1.hfs', 'Macintosh', ':System Folder:Extensions:', 'TeachText'),
    '753': (DISKS / '7.5.3.hfs', 'Macintosh', ':System Folder:Extensions:', 'SimpleText'),
}


class Failed(Exception):
    pass


def need(condition, message):
    if not condition:
        raise Failed(message)


def make_disk(system, init_dir, work):
    """A copy of the disk with the INIT, and the text editor as host files"""
    disk, _, folder, app = SYSTEMS[system]
    files = work / ('files-' + system)
    files.mkdir()
    out = work / (system + '.hfs')
    subprocess.run(['cp', '-c', disk, out], check=True)
    for name in (INIT, '._' + INIT):
        shutil.copy(init_dir / name, files)
    env = dict(os.environ, HOME=str(files))  # for these processes only: hfsutils keeps its state there

    def run(*args, check=True):
        subprocess.run(args, cwd=files, env=env, check=check, stdout=subprocess.DEVNULL,
                       stderr=None if check else subprocess.DEVNULL)
    run(ROOT / 'bld/macos/ad2bin', INIT)
    run('hmount', out)
    run('hdel', folder + INIT, check=False)
    run('hcopy', '-m', INIT + '.bin', folder + INIT)
    run('humount')
    return out


class Mac:
    def __init__(self, model, system, part, disk, work):
        self.model, self.system, self.name = model, system, f'{model}-{system}'
        _, self.volume, _, self.app = SYSTEMS[system]
        self.dir = work / f'{self.name}-{part}'
        self.shared = self.dir / 'shared'
        self.shared.mkdir(parents=True)
        self.fill()
        subprocess.run(['cp', '-c', disk, self.dir / 'disk.hfs'], check=True)
        self.log = open(self.dir / 'log.txt', 'w')
        self.socket = work / f's{part}{model[3:]}{system}'
        self.results = {}

    # Host side
    def fill(self):
        """Put the files back as they were when the Mac started"""
        for p in self.shared.iterdir():
            if p.name.lstrip('._') in ('Desktop', 'Desktop DB', 'Desktop DF'):
                continue
            shutil.rmtree(p) if p.is_dir() else p.unlink()
        (self.shared / 'Folder A/Inner').mkdir(parents=True)
        for name, data in {'readme.txt': b'Read me line one\nline two\n', 'accents.txt': ACCENTS.encode(),
                           'data.bin': BINARY, 'Folder A/a.txt': b'in a\n',
                           'Folder A/dos.txt': 'one 😀\r\ntwo\r\n'.encode(),
                           'Folder A/Inner/deep.txt': b'deep\n',
                           f'Folder A/Inner/{LONG}May.txt': b'text of May\n',
                           f'Folder A/Inner/{LONG}June.txt': b'text of June\n'}.items():
            (self.shared / name).write_bytes(data)

    def files(self):
        return sorted(str(p.relative_to(self.shared)) for p in self.shared.rglob('*') if not p.name.startswith('._'))

    # Mac side
    def boot(self):
        script = 'set default-timeout 1500s\n' + self.starting()
        if self.system == '710':  # a new disk: the Finder learns about TeachText when it shows it
            script += f'guest click icon "{self.volume}" double\nwait for 60s\nguest key cmd-W\nwait for 30s\n'
        script += 'guest click icon "shared" double\nwait for 120s\ncheckpoint "drive"\n'
        (self.dir / 'boot.dbg').write_text(script)
        ram = [] if self.system != '753' else ['--ram=4M' if self.model == 'MacPlus' else '--ram=8M']
        self.process = subprocess.Popen(
            [EMU, f'--userdir={self.dir}/user', '--headless', '--silent', f'--datadir={ROOT}/data',
             f'--model={self.model}', *ram, '--time-limit=240', f'--shared={self.shared}', f'--debugserver={self.socket}',
             f'--dbg-script={self.dir}/boot.dbg', self.dir / 'disk.hfs'],
            stdin=subprocess.DEVNULL, stdout=open(self.dir / 'emulator.txt', 'w'), stderr=subprocess.STDOUT)
        while not self.socket.exists():
            need(self.process.poll() is None, 'the emulator ended')
            time.sleep(0.05)
        self.do('wait script')

    def starting(self):
        """Commands to wait until the Mac shows its desktop"""
        if self.name == 'MacPlus-753':  # its extensions complain about a 68000
            return ('wait text "Continue"\nwait for 60s\nguest key Return\n'
                    'wait text "QuickTime"\nwait for 100s\nguest key Return\nwait text "shared"\nwait for 90s\n')
        if self.system == '753':  # a new disk: the Finder first makes its desktop file, for minutes
            return 'wait text "shared"\nwait for 90s\n'
        return 'wait text "Special"\nwait for 90s\n'

    def do(self, commands):
        r = subprocess.run([EMU, 'debug', f'--socket={self.socket}', commands], capture_output=True)
        text = (r.stdout + r.stderr).decode('utf-8', 'replace')
        self.log.write(f'>>> {commands}\n{text}\n')
        errors = [l for l in text.splitlines() if 'Error:' in l]
        need(r.returncode == 0, f'{commands[:50]}...: {errors[-1] if errors else "no answer"}')
        return text

    def screen(self):
        return self.do('guest screen')

    def see(self, text):
        screen = self.screen()
        alerts = re.findall(r'"([^"]*(?:rror|could|cannot|can’t|unable)[^"]*)"', screen)
        need(text in screen, f'"{text}" is not on the screen; {alerts}')

    def select(self, icon):
        self.do(f'guest click icon "{icon}"; wait for 30s')

    def drag(self, icon, to, wait=60):
        where = {n: (int(x), int(y)) for x, y, n in re.findall(r'\((-?\d+),(-?\d+)\) "(.*?)"', self.screen())}
        need(icon in where and to in where, f'"{icon}" or "{to}" is not on the screen')
        (x, y), (u, v) = where[icon], where[to]
        self.do(f'guest drag {x} {y - 20} {u} {v - 20}; wait for {wait}s')

    def run(self, tests):
        try:
            self.boot()
            for test in tests:
                self.fill()
                self.do('restore "drive"; wait for 5s')
                try:
                    self.results[test.__name__] = test(self) or 'ok'
                except Failed as e:
                    self.results[test.__name__] = f'FAIL {e}'
                self.do(f'guest screenshot "{self.dir}/{test.__name__}.png"')
        except (Failed, OSError) as e:
            for test in tests:
                self.results.setdefault(test.__name__, f'FAIL {e}')
        finally:
            if self.process.poll() is None:
                subprocess.run([EMU, 'debug', f'--socket={self.socket}', 'exit 0'], capture_output=True)
            try:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()


# ── In the Finder ────────────────────────────────────────

def folders(m):
    m.do('guest click icon "Folder A" double; wait for 60s; guest click icon "Inner" double; wait for 60s')
    m.see('deep.txt')

def size(m):
    (m.shared / 'big').write_bytes(bytes(3000000))
    m.do('wait for 100s')
    need(re.search('"(2,944K|2.8 MB) in disk"', m.screen()),
         f'shows {re.findall(".*in disk.*", m.screen())}')

def new_folder(m):
    m.do('guest menu "File" "New Folder"; wait for 40s; guest type "Made here"; guest key Return; wait for 40s')
    need((m.shared / 'Made here').is_dir(), 'no folder on the host')

def duplicate(m):
    m.select('data.bin')
    m.do('guest menu "File" "Duplicate"; wait for 100s')
    copy = m.shared / ('Copy of data.bin' if m.system == '608' else 'data.bin copy')
    m.see('data.bin')
    need(copy.exists() and copy.read_bytes() == BINARY, 'no copy, or a wrong one')

def duplicate_text(m):
    m.select('accents.txt')
    m.do('guest menu "File" "Duplicate"; wait for 100s')
    copy = m.shared / ('Copy of accents.txt' if m.system == '608' else 'accents.txt copy')
    need(copy.exists(), 'no copy')
    need(copy.read_bytes() == ACCENTS.encode(), f'the copy holds {copy.read_bytes()}')

def rename(m):
    m.select('data.bin')
    m.do(('' if m.system == '608' else 'guest key Return; wait for 40s; ')
         + 'guest type "other name"; guest key Return; wait for 40s')
    need('other name' in m.files() and 'data.bin' not in m.files(), 'not renamed')

def move(m):
    m.drag('data.bin', 'Folder A')
    need('Folder A/data.bin' in m.files() and 'data.bin' not in m.files(), 'not moved')

def trash(m):
    m.drag('data.bin', 'Trash')
    m.do('guest menu "Special" "Empty Trash%s"; wait for 60s' % ('' if m.system == '608' else '…'))
    if m.system != '608':
        m.do('guest key Return; wait for 60s')
    need(not any('data.bin' in f for f in m.files()), 'not deleted')

def copy_to_disk(m):
    m.drag('data.bin', m.volume, 100)
    need('couldn’t' not in m.screen(), 'the Finder reports an error')

def comment(m):
    m.select('readme.txt')
    m.do('guest menu "File" "Get Info"; wait for 60s; guest type "my note"; wait for 20s; guest key cmd-W; '
         'wait for 40s; guest menu "File" "Get Info"; wait for 60s')
    m.see('my note')

def eject(m):
    m.drag('shared', 'Trash', 300)
    need('"shared"' not in m.screen(), 'still on the desktop')

def restart(m):
    m.do('guest menu "Special" "Restart"')
    m.do(m.starting().replace('\n', '; ').strip('; '))
    m.see('"shared"')
    m.do('guest click icon "shared" double; wait for 60s')
    m.see('readme.txt')

def restart_ejected(m):
    """Like a hard disk, an ejected drive is back after a restart"""
    eject(m)
    m.do('guest menu "Special" "Restart"')
    m.do(m.starting().replace('\n', '; ').strip('; '))
    m.see('"shared"')

def host_unmount(m):
    m.do('guest drive unmount 0; wait for 200s')  # the Finder is in no hurry
    need('"shared"' not in m.screen(), 'still on the desktop')
    other = m.dir / 'other'
    other.mkdir()
    (other / 'elsewhere.txt').write_text('x')
    m.do(f'guest drive mount {other}; wait for 100s; guest click icon "other" double; wait for 60s')
    m.see('elsewhere.txt')

def host_changes(m):
    """The open window follows, and so does a folder opened later"""
    (m.shared / 'fresh.txt').write_text('x')
    (m.shared / 'data.bin').unlink()
    (m.shared / 'Folder A/a.txt').unlink()
    m.do('wait for 100s')
    m.see('fresh.txt')
    need('"data.bin"' not in m.screen(), 'a deleted file is still in the window')
    m.do('guest click icon "Folder A" double; wait for 60s')
    m.see('dos.txt')
    need('"a.txt"' not in m.screen(), 'a deleted file is still in the folder')

def rename_folder(m):
    m.do('guest click icon "Folder A" double; wait for 60s; guest click icon "Inner" double; wait for 60s; '
         'guest key cmd-W; wait for 30s; guest key cmd-W; wait for 30s')
    if m.system == '608':
        m.do('guest click 110 106; wait for 30s')  # its name isn't drawn again when the window closes
    else:
        m.select('Folder A')
        m.do('guest key Return; wait for 40s')
    m.do('guest type "Folder B"; guest key Return; wait for 40s; '
         'guest click icon "Folder B" double; wait for 60s; guest click icon "Inner" double; wait for 60s')
    m.see('deep.txt')

def alias(m):
    if m.system == '608':
        return '-'
    m.select('readme.txt')
    m.do('guest menu "File" "Make Alias"; wait for 60s')
    need('readme.txt alias' in m.files(), 'none made')
    m.do('guest click 200 215; wait for 20s; guest click icon "readme.txt alias" double; wait for 100s')
    m.see('Read me line one')


# ── In applications ──────────────────────────────────────

def open_document(m):
    m.do('guest click icon "readme.txt" double; wait for 100s')
    m.see('Read me line one')

def open_dialog(m):
    m.do(f'guest launch "{m.volume}:{m.app}"; wait for 120s; guest key cmd-W; wait for 30s; guest key cmd-O; wait for 80s')
    if m.system != '608':
        m.do('guest click button "Desktop"; wait for 60s; guest type "shared"; wait for 30s; guest key Return; wait for 60s')
    elif 'readme.txt' not in m.screen():
        m.do('guest click button "Drive"; wait for 60s')
    m.do('guest type "readme.txt"; wait for 30s; guest key Return; wait for 80s')
    m.see('Read me line one')

def save(m):
    m.do('guest click icon "accents.txt" double; wait for 100s; guest type "X"; wait for 10s; '
         'guest key cmd-S; wait for 60s')
    need((m.shared / 'accents.txt').read_bytes() == ('X' + ACCENTS).encode(), 'the host file is wrong')

def save_protected(m):
    """The host file can't be written: the Mac must say so"""
    file = m.shared / 'accents.txt'
    file.chmod(0o444)
    m.do('guest click icon "accents.txt" double; wait for 100s; guest type "X"; wait for 10s')
    if m.app == 'SimpleText':  # it knows when it opens the file
        need(re.search('"Save" .*disabled', m.do('guest menu "File"')), 'Save is enabled')
        return
    m.do('guest key cmd-S; wait for 60s')
    need(file.read_bytes() == ACCENTS.encode(), 'the host file changed')
    need(re.search('locked|cannot|can’t|could not|couldn’t|error', m.screen()), 'no alert')

def save_dos(m):
    """Line endings stay; a character the Mac doesn't have is saved as it shows"""
    m.do('guest click icon "Folder A" double; wait for 60s; guest click icon "dos.txt" double; wait for 100s; '
         'guest type "X"; wait for 10s; guest key cmd-S; wait for 60s')
    data = (m.shared / 'Folder A/dos.txt').read_bytes()
    need(data == b'Xone ?\r\ntwo\r\n', f'the host file holds {data}')

def long_names(m):
    m.do('guest click icon "Folder A" double; wait for 60s; guest click icon "Inner" double; wait for 60s')
    screen = m.screen()  # the window may cut one of the names
    names = re.findall(r'"(Minutes of the plannin#[0-9A-F]{4}\.txt)"', screen)
    need(names and '"3 items"' in screen, f'shows {names}')
    m.do(f'guest click icon "{names[0]}" double; wait for 100s; guest type "X"; wait for 10s; '
         'guest key cmd-S; wait for 60s')
    inner = m.shared / 'Folder A/Inner'
    texts = sorted((inner / f'{LONG}{month}.txt').read_bytes() for month in ('May', 'June'))
    need(texts in ([b'Xtext of June\n', b'text of May\n'], [b'Xtext of May\n', b'text of June\n']), f'{texts}')

def save_as(m):
    m.do('guest click icon "accents.txt" double; wait for 100s; guest menu "File" "Save As…"; wait for 60s; '
         'guest type "report"; wait for 10s; guest key Return; wait for 80s')
    need((m.shared / 'report').exists(), 'no file on the host')
    need((m.shared / 'report').read_bytes() == ACCENTS.encode(), 'the host file is wrong')


ALL = [folders, size, new_folder, duplicate, duplicate_text, rename, move, trash, copy_to_disk, comment, eject, restart,
       restart_ejected, host_unmount, host_changes, rename_folder, alias,
       open_document, open_dialog, save, save_protected, save_dos, long_names, save_as]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--init', type=Path, default=TESTS.parent / 'init')
    parser.add_argument('--mac', default='')
    parser.add_argument('--only', default='')
    parser.add_argument('--keep', action='store_true')
    args = parser.parse_args()
    tests = [t for t in ALL if not args.only or t.__name__ in args.only.split(',')]
    need(tests, 'no such test')

    work = Path(tempfile.mkdtemp(prefix='mxv-', dir='/tmp'))  # short: it holds the sockets
    try:
        names = [(m, s) for m in ('MacPlus', 'MacII') for s in SYSTEMS
                 if args.mac in f'{m}-{s}' and SYSTEMS[s][0].exists()]
        need(names, 'no such Mac')
        disks = {s: make_disk(s, args.init.resolve(), work) for s in {s for _, s in names}}
        # Two emulators for each Mac, with half of the tests each
        parts = [p for p in (tests[::2], tests[1::2]) if p]
        macs = [(Mac(m, s, i, disks[s], work), p) for m, s in names for i, p in enumerate(parts)]
        threads = [threading.Thread(target=mac.run, args=(p,)) for mac, p in macs]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        print(f'{"":14}' + ''.join(f'{m}-{s:<6}' for m, s in names))
        notes = []
        for test in tests:
            row = {mac.name: mac.results[test.__name__] for mac, p in macs if test in p}
            print(f'{test.__name__:14}' + ''.join(f'{r[:4]:{len(m) + 7}}' for (m, s) in names for r in [row[f"{m}-{s}"]]))
            notes += [f'{test.__name__}, {n}: {r[5:]}' for n, r in row.items() if r.startswith('FAIL')]
        print('\n'.join([''] + notes))
        return 1 if notes else 0
    finally:
        if args.keep:
            print('Work directory:', work)
        else:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Failed as e:
        sys.exit(f'Error: {e}')
