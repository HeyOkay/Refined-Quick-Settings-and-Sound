"""Record the live Refined 1.0 desktop. No arguments = read-only preflight."""
import argparse
from contextlib import nullcontext
import ctypes as c
import json
import math
from pathlib import Path
import shutil
import subprocess as sp
import sys
import threading
import time
import winreg

import win32api
import win32gui as gui
from PIL import ImageGrab
from preview_export import export
from preview_volume import speaker

HERE = Path(__file__).resolve().parent
MOD = 'refined-quick-settings-and-sound'
ROOT = r'SOFTWARE\Windhawk\Engine'
SETTINGS = ROOT + '\\Mods\\' + MOD
LOCAL = ROOT + '\\ModsWritable\\' + MOD + '\\LocalStorage'
PAGE = 'Windhawk.Refined.TrayPage.1'
u = c.WinDLL('user32')
u.GetAsyncKeyState.argtypes = [c.c_int]
u.GetAsyncKeyState.restype = c.c_short
u.GetPropW.argtypes = [c.c_void_p, c.c_wchar_p]
u.GetPropW.restype = c.c_void_p
dwm = c.WinDLL('dwmapi')
timer = c.WinDLL('winmm')
now = time.perf_counter
QS, SOUND = 1, 4


def require(test, message):
    if not test:
        raise RuntimeError(message)


def setting(path, key, fallback=None):
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, path) as reg:
            return winreg.QueryValueEx(reg, key)[0]
    except FileNotFoundError:
        return fallback


def order():
    return setting(LOCAL, 'trayButtonOrder', 31245)


def mixer():
    return bool(setting(LOCAL, 'nativeMixerExpanded', 1))


def root_at(pos):
    return gui.GetAncestor(gui.WindowFromPoint(pos), 2)


def desktop():
    for pt in ((2110, 620), (2480, 750), (2310, 1100), (2260, 1350)):
        require(gui.GetClassName(root_at(pt)) in ('Progman', 'WorkerW'),
                'Clear the lower right of the desktop and close all panels first.')


def page():
    w = 0
    while True:
        w = gui.FindWindowEx(0, w, 'ControlCenterWindow', None)
        if not w:
            return 0
        hidden = c.c_int()
        if (gui.IsWindowVisible(w) and
                dwm.DwmGetWindowAttribute(c.c_void_p(w), 14, c.byref(hidden), 4) == 0
                and not hidden.value):
            require(w == gui.GetForegroundWindow() and
                    gui.GetWindowRect(w) == (2080, 0, 2560, 1380),
                    'Control Center lost focus or changed bounds')
            return u.GetPropW(w, PAGE) or -1


def find_dark_tray(strip):
    """Find the paired QS rails and Bluetooth stem at the expected spacing."""
    matches = []
    for left in range(strip.width - 159):
        x = left + 140
        if any(strip.getpixel((x, y)) < 145 for y in (2, 17)):
            continue
        if any(strip.getpixel((x, y)) > 135 for y in (5, 6, 13, 14)):
            continue
        rails = sum(strip.getpixel((x+i, y)) > 140
                    for y in (2,17) for i in range(-5,6))
        stem = max(sum(strip.getpixel((left+i, y)) > 140 for y in range(2,18))
                   for i in (59,60))
        if rails < 18 or stem < 13:
            continue
        if not all(20 < sum(strip.crop((left+i+10,0,left+i+30,20)).histogram()[145:]) < 240
                   for i in (0,40,80,120)):
            continue
        matches.append(left)
    require(matches and max(matches)-min(matches) <= 2,
            'Could not identify all four dark tray icons. Close panels and try again.')
    return round(sum(matches)/len(matches))


def preflight(record):
    if record:
        require(shutil.which('ffmpeg') and shutil.which('ffprobe'), 'Install FFmpeg with FFprobe')
    require((u.GetSystemMetrics(0), u.GetSystemMetrics(1)) == (2560, 1440),
            'Expected the calibrated 2560x1440 primary screen')
    require(not setting(SETTINGS, 'Disabled', 1) and
            setting(SETTINGS + '\\Settings', 'taskbar.separateButtons') and
            setting(SETTINGS + '\\Settings', 'quickSettings.tileRows') == '3' and
            order() == 31245, 'Enable separate icons, three rows and Sound / BT / network / QS')
    require(page() == 0, 'Close Control Center first')
    bar = gui.FindWindow('Shell_TrayWnd', None)
    left = int(sp.check_output(['powershell.exe', '-NoProfile', '-ExecutionPolicy',
                                'Bypass', '-File', str(HERE / 'tray-targets.ps1')]))
    if not left:
        require(all(root_at((x,1410)) == bar for x in range(2120,2430,30)),
                'Taskbar is covered')
        # Inspect only the icon strip in memory. Do not retain desktop pixels.
        strip = ImageGrab.grab((2100,1400,2450,1420)).getchannel('G')
        left = 2100 + find_dark_tray(strip)
    require(2110 <= left <= 2370 and
            all(root_at((left + i, 1410)) == bar for i in (20, 60, 100, 140)),
            'Unexpected taskbar bounds')
    if record:
        desktop()
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Control Panel\Cursors') as key:
        arrow = Path(winreg.QueryValueEx(key, 'Arrow')[0])
    print('Tray', left, 'cursor', arrow.parent.name, arrow.name,
          'module', setting(SETTINGS, 'LibraryFileName'), flush=True)
    return left


class Live:
    """Run the same actions without starting a recorder or opening a journal."""
    proc = None
    rect = (0, 0, 2560, 1440)

    def log(self, kind, **data):
        if kind in ('tray_order', 'page', 'mixer', 'volume'):
            print(kind, data, flush=True)


class Take:
    def __init__(self, path, rect):
        self.path, self.rect = path, rect
        self.proc = None
        self.count = 0

    def log(self, kind, **data):
        self.count += 1
        self.journal.write(json.dumps(dict(seq=self.count, time=now(), action=kind,
                                             **data)) + '\n')
        self.journal.flush()

    def __enter__(self):
        x, y, w, h = self.rect
        self.journal = self.path.with_suffix('.jsonl').open('x')
        self.log('capture', session=self.path.stem, crop=self.rect, fps=60,
                 clock='perf_counter seconds', space='desktop physical px', dpi=120,
                 build=setting(SETTINGS, 'LibraryFileName'))
        src = (f'ddagrab=output_idx=0:framerate=60:draw_mouse=1:video_size={w}x{h}:'
               f'offset_x={x}:offset_y={y},hwdownload,format=bgra')
        self.err = self.path.with_suffix('.log').open('xb')
        args = ['ffmpeg', '-hide_banner', '-loglevel', 'warning', '-n', '-stats_period',
                '0.05', '-progress', 'pipe:1', '-f', 'lavfi', '-i', src, '-an',
                '-c:v', 'libx264rgb', '-preset', 'ultrafast', '-crf', '0',
                '-fps_mode', 'cfr', '-r', '60', '-t', '18', str(self.path)]
        try:
            self.proc = sp.Popen(args, stdin=sp.PIPE, stdout=sp.PIPE, stderr=self.err,
                                 creationflags=sp.CREATE_NO_WINDOW)
            ready = threading.Event()

            def watch():
                for line in self.proc.stdout:
                    if line.startswith(b'frame=') and int(line.split(b'=')[1]) > 0:
                        ready.set()
            self.thread = threading.Thread(target=watch, daemon=True)
            self.thread.start()
            require(ready.wait(4) and self.proc.poll() is None,
                    'No desktop frames. Check the FFmpeg log.')
            self.log('first_frame_reported')
            return self
        except BaseException:
            self.__exit__(*sys.exc_info())
            raise

    def __exit__(self, typ, exc, tb):
        self.log('stop', success=typ is None)
        self.journal.close()
        if self.proc:
            try:
                if self.proc.poll() is None:
                    self.proc.stdin.write(b'q\n')
                    self.proc.stdin.flush()
                self.proc.wait(8)
            except (BrokenPipeError, sp.TimeoutExpired):
                self.proc.kill()
                self.proc.wait()
            if hasattr(self, 'thread'):
                self.thread.join(1)
        self.err.close()
        if typ is None:
            require(self.proc.returncode == 0, 'FFmpeg failed')
            print('Recorded', self.path, flush=True)


class Mouse:
    def __init__(self, left):
        self.origin = self.pos = gui.GetCursorPos()
        self.left = left
        self.held = False
        self.pending_button = 0
        self.take = None

    def check(self):
        if gui.GetCursorPos() != self.pos:
            raise InterruptedError('Pointer moved. Stopping.')
        if any(u.GetAsyncKeyState(k) < 0 for k in (27, 120, 2, 4, 16, 17, 18, 91, 92)):
            raise InterruptedError('Keyboard or mouse input. Stopping.')
        # GetAsyncKeyState can lag the injected edge by a dispatch tick. Once
        # observed, do not allow any further state change during the gesture.
        if (u.GetAsyncKeyState(1) < 0) == self.held:
            self.pending_button = 0
        elif now() >= self.pending_button:
            raise InterruptedError('Left button changed or input was not accepted.')
        if self.take and self.take.proc:
            require(self.take.proc.poll() is None, 'Recording stopped')

    def wait(self, ms):
        end = now() + ms / 1000
        while True:
            self.check()
            delay = end - now()
            if delay <= 0:
                return
            time.sleep(min(.008, delay))

    def park(self, pos):
        self.check()
        win32api.SetCursorPos(pos)
        self.pos = pos
        self.check()

    def move(self, dest, bend=.085, ms=None):
        """Minimum-jerk timing along a shallow curved approach, in physical pixels."""
        x, y = self.pos
        dx, dy = dest[0] - x, dest[1] - y
        d = math.hypot(dx, dy)
        if not d:
            return
        duration = (ms or (145 + 14 * math.sqrt(d) + .21 * d)) / 1000
        bend *= min(1., 38 / max(d * abs(bend), 1))
        start = now()
        self.take.log('drag' if self.held else 'move', origin=self.pos, target=dest,
                      dispatch_started=start)
        while True:
            self.check()
            t = min(1., (now() - start) / duration)
            s = t**3 * (10 + t * (-15 + 6*t))
            arc = bend * 4 * s * (1-s)
            pos = round(x + dx*s - dy*arc), round(y + dy*s + dx*arc)
            if pos != self.pos:
                # Real absolute input is required for Explorer's drag recognizer.
                u.mouse_event(0x8001, (pos[0]*65536 + 32768)//2560,
                              (pos[1]*65536 + 32768)//1440, 0, 0)
                self.pos = pos
            if t >= 1:
                break
            time.sleep(.003)
        self.check()
        self.take.log('arrived', xy=self.pos)

    def press(self, tray, expected):
        self.wait(83)
        require(page() == expected, 'Page changed before click')
        target = gui.FindWindow('Shell_TrayWnd', None) if tray else gui.GetForegroundWindow()
        require(root_at(self.pos) == target, 'Target is covered')
        self.check()
        start = now()
        u.mouse_event(2, 0, 0, 0, 0)
        self.held = True
        self.pending_button = now() + .025
        self.take.log('left_down', xy=self.pos, dispatch_started=start)

    def release(self):
        if self.held:
            start = now()
            u.mouse_event(4, 0, 0, 0, 0)
            self.held = False
            self.pending_button = now() + .025
            if self.take and self.take.proc and not self.take.journal.closed:
                self.take.log('left_up', xy=self.pos, dispatch_started=start)

    def click(self, tray, expected):
        self.press(tray, expected)
        try:
            self.wait(68)
        finally:
            self.release()

    def button(self, i):
        return self.left + 20 + i * 40, 1410

    def settle(self, expected, ms=510):
        self.wait(ms)
        require(page() == expected, 'Unexpected page after click')
        self.take.log('page', value=expected)

    def tray(self):
        # Stay on the same side of the hidden battery slot in the saved order.
        for a, b, source, target in [(0,2,31245,12345), (2,0,12345,31245)]:
            require(order() == source, 'Tray order changed')
            self.move(self.button(a), -.085, 385)
            self.press(True, 0)
            try:
                self.wait(105)
                self.move(self.button(b), .037 if a > b else -.037, 630)
                self.wait(152)
            finally:
                self.release()
            self.wait(345)
            require(order() == target and page() == 0, 'Reorder did not complete')
            self.take.log('tray_order', value=target)
            self.move((self.left+95,1355), -.055, 318)
            self.wait(173)

    def back(self):
        # Detect the real back arrow, since mixer height depends on live app count.
        require(page() == SOUND, 'Expected Sound')
        crop = ImageGrab.grab((2123, 380, 2147, 835)).getchannel('G')
        pix = crop.load()
        for y in range(7, crop.height - 7):
            if (min(pix[x,y] for x in range(6,16)) >= 138 and pix[5,y] <= 136 and
                    all(max(pix[x,y+dy] for x in range(9,15)) > 108 for dy in (-4,4))):
                result = 380+y
                require(result - self.take.rect[1] >= 32,
                        'Panel grew outside the crop. Retry with fewer mixer rows.')
                return result
        raise RuntimeError('No Sound back arrow. Check the theme or panel height.')

    def volume(self):
        require(page() == QS, 'Expected Quick Settings')
        # 125% layout. Check the fill against Core Audio before mouse-down.
        with speaker() as endpoint:
            initial, muted = endpoint.read()
            require(not muted and .04 <= initial <= 1, 'Keep the speaker unmuted and above 3%')

            def at(value):
                return (2176 + round(287 * value), 1316)

            strip = ImageGrab.grab((2176,1315,2464,1318)).convert('RGB')
            ink = strip.getpixel((4,1))
            edge = next((x for x in range(5,288) if
                         max(abs(a-b) for a,b in zip(strip.getpixel((x,1)),ink)) > 44), 288)
            require(max(ink) >= 118 and abs(edge - 287*initial) <= 7,
                    'Could not verify the system volume slider')
            self.move(at(initial), .073)
            require(endpoint.read() == (initial, False), 'Volume changed before the gesture')
            levels = [.15, .72] if initial <= .66 else [.15]
            if initial <= .33:
                levels = [.72]
            self.press(False, QS)
            try:
                self.wait(70)
                for value in [*levels, initial]:
                    require(page() == QS, 'Quick Settings closed during the drag')
                    self.move(at(value), bend=0, ms=490 + abs(at(value)[0]-self.pos[0])*3.6)
                    actual, muted = endpoint.read()
                    self.take.log('volume', value=round(actual*100))
                    require(not muted and abs(actual-value) < .045, 'Volume did not follow the slider')
            finally:
                self.release()
                restored = endpoint.restore(initial)
                print(f'Volume restored to {restored:.0%}',flush=True)
            self.wait(225)

    def quick(self):
        self.move(self.button(3), -.085)
        self.click(True, 0)
        self.wait(150)
        self.move((2445,1351), .045)
        self.settle(QS, 290)
        self.volume()
        self.move((2499,1316), -.08)
        glyph = ImageGrab.grab((2487,1305,2511,1327)).getchannel('G')
        rows = [sum(glyph.getpixel((x,y)) > 130 for x in range(24)) for y in range(22)]
        require(3 <= sum(v >= 9 for v in rows) <= 8 and 38 <= sum(rows) <= 126,
                'Expected Sound shortcut at the end of the slider')
        self.click(False, QS)
        self.settle(SOUND, 595)
        y = self.back()
        self.move((2136,y), -.06)
        require(self.back() == y, 'Sound is resizing')
        self.click(False, SOUND)
        self.settle(QS, 535)
        self.move(self.button(3), -.064)
        self.click(True, QS)
        self.wait(102)
        self.move((self.left+80,1346), .076)
        self.settle(0, 175)

    def sound(self):
        self.move(self.button(0), .075)
        self.click(True, 0)
        self.settle(SOUND, 568)
        original = self.back()
        for i in range(2):
            y = self.back()
            self.move((2228,y+403), .082 if i == 0 else -.092)
            require(self.back() == y, 'Mixer moved')
            label = ImageGrab.grab((2119,y+391,2250,y+415)).getchannel('G')
            require(140 < sum(label.histogram()[146:]) < 1060,
                    'Could not identify the Volume mixer heading')
            self.click(False, SOUND)
            self.wait(120)
            self.move((2188,y+431), -.045, 265)
            self.settle(SOUND, 446)
            new = self.back()
            require(abs(y-new) >= 30, 'Mixer did not resize')
            self.take.log('mixer', expanded=mixer(), header_y=new)
        require(abs(self.back()-original) <= 2, 'Mixer height changed')
        self.move(self.button(0), -.069)
        self.click(True, SOUND)
        self.wait(117)
        self.move((self.left+80,1346), -.072)
        self.settle(0, 150)

    def test(self):
        self.move((self.left+34,1375), -.11, 375)
        self.wait(585)
        self.move((self.left+95,1355), -.08, 430)

    def play(self, scene, folder):
        self.check()
        if folder:
            desktop()
        require(page() == 0 and order() == 31245, 'Reset the tray before recording')
        if scene in ('tray','test'):
            crop = (self.left-8,1320,176,120)
            start = (self.left+95,1355)
        else:
            # Include the 15-pixel margins and the taskbar. Use the taller of the
            # two remembered Sound layouts, including when app rows are visible.
            high = max(setting(LOCAL,'nativeLastHeightExpanded', 64000),
                       setting(LOCAL,'nativeLastHeightCollapsed', 48800))
            height = max(706, 2*math.ceil((high/80 + 92)/2))
            require(not folder or height <= 1110, 'Too many mixer rows for this profile')
            crop = (2080,1440-height,480,height)
            start = (self.left+80,1346)
        self.park(start)
        self.wait(180)
        print(scene, flush=True)
        with (Take(folder/(scene+'.mp4'), crop) if folder else nullcontext(Live())) as take:
            self.take = take
            try:
                self.wait(210)
                getattr(self, scene)()
                self.wait(310)
            finally:
                self.release()
                self.take = None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('scene', choices=['check','test','tray','quick','sound','all'],
                        nargs='?', default='check')
    parser.add_argument('--out',type=Path)
    parser.add_argument('--record', action='store_true', help='Save the takes and export GIF and WebP')
    args = parser.parse_args()
    u.SetThreadDpiAwarenessContext(c.c_void_p(-4))
    left = preflight(args.record)
    if args.scene == 'check':
        return
    scenes = ['tray','quick','sound'] if args.scene == 'all' else [args.scene]
    folder = None
    if args.record:
        folder = args.out or HERE/'local'/time.strftime('%Y%m%d-%H%M%S')
        folder.mkdir(exist_ok=True, parents=True)
        for scene in scenes:
            require(not list(folder.glob(scene+'.*')), 'Use an empty take folder')
    print('Starting in 5 seconds. Move the pointer or press Esc to stop.',flush=True)
    timer.timeBeginPeriod(1)
    try:
        mouse = Mouse(left)
        mouse.wait(5000)
        for scene in scenes:
            mouse.play(scene, folder)
        mouse.park(mouse.origin)
    finally:
        timer.timeEndPeriod(1)
    if folder and args.scene != 'test':
        for scene in scenes:
            export(folder/(scene+'.mp4'))


if __name__ == '__main__':
    main()
