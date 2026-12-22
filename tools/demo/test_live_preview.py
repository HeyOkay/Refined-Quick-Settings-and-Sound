"""Offline checks for live-preview.py. Never capture the desktop or send input."""
import importlib.util
from contextlib import nullcontext
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

from PIL import Image

spec = importlib.util.spec_from_file_location('live', Path(__file__).with_name('live-preview.py'))
live = importlib.util.module_from_spec(spec)
spec.loader.exec_module(live)


class Simulation(unittest.TestCase):
    def setUp(self):
        self.cursor = (2295, 1355)
        self.samples, self.clicks = [], []
        self.t, self.panel, self.order = 0., 0, 31245
        self.held = self.interrupt = False
        self.expanded = False
        self.level = .50
        self.endpoint = Mock()
        self.endpoint.read.side_effect = lambda: (self.level,False)
        self.endpoint.restore.side_effect = self.restore
        self.down = None
        self.keys = set()
        self.io = Mock()
        self.io.GetAsyncKeyState.side_effect = lambda k: -1 if k in self.keys or (self.held and k == 1) else 0
        self.io.mouse_event.side_effect = self.dispatch
        self.io.GetPropW.side_effect = lambda *a: self.panel
        self.gui = Mock()
        self.gui.GetCursorPos.side_effect = lambda: self.cursor
        self.gui.FindWindow.return_value = 1
        self.gui.GetForegroundWindow.return_value = 2
        self.gui.FindWindowEx.side_effect = lambda *a: 2 if self.panel else 0
        self.gui.GetWindowRect.return_value = (2080, 0, 2560, 1380)
        self.gui.IsWindowVisible.return_value = True
        dwm = Mock()
        dwm.DwmGetWindowAttribute.return_value = 0
        self.grab = Mock()
        self.grab.grab.side_effect = self.screen
        self.mock = patch.multiple(live, gui=self.gui, u=self.io, dwm=dwm, win32api=Mock(),
                                   root_at=lambda pt: 1 if pt[1] >= 1380 else 2,
                                   ImageGrab=self.grab, now=lambda: self.t, time=Mock(sleep=self.tick),
                                   order=lambda: self.order, mixer=lambda: self.expanded,
                                   speaker=lambda: nullcontext(self.endpoint))
        self.mock.start()
        self.addCleanup(self.mock.stop)
        self.m = live.Mouse(2200)
        self.m.take = Mock(rect=(2080, 644, 480, 796))
        self.m.take.proc.poll.return_value = None

    def restore(self, initial):
        self.level = initial
        return initial

    def tick(self, dt):
        self.t += dt
        if self.interrupt and self.held:
            self.keys.add(27)

    def dispatch(self, flag, x, y, *args):
        if flag == 0x8001:
            self.cursor = x*2560//65536, y*1440//65536
            if self.held and self.panel == 1 and self.down[1] == 1316:
                self.assertEqual(self.cursor[1], 1316)
                self.level = round((self.cursor[0]-2176)/287,2)
            self.samples.append((self.t, *self.cursor))
        elif flag == 2:
            self.held, self.down = True, self.cursor
        elif flag == 4:
            self.held = False
            if self.keys:
                return
            a, b = self.down, self.cursor
            self.clicks.append((a,b))
            if self.panel == 1 and a[1] == 1316 and 2176 <= a[0] <= 2463:
                return
            if a != b:
                parts = list(str(self.order))
                visible = [part for part in parts if part != '4']
                source = parts.index(visible[(a[0]-2200)//40])
                target = parts.index(visible[(b[0]-2200)//40])
                parts.insert(target, parts.pop(source))
                self.order = int(''.join(parts))
            elif a == (2340,1410):
                self.panel = 0 if self.panel else 1
            elif a == (2220,1410):
                self.panel = 0 if self.panel else 4
            elif a == (2499,1316) and self.panel == 1:
                self.panel = 4
            elif a == (2136, self.y()) and self.panel == 4:
                self.panel = 1
            elif a == (2228, self.y()+403) and self.panel == 4:
                self.expanded = not self.expanded
            else:
                self.fail(f'Unexpected target {a}')
        else:
            self.fail(f'Unexpected input {flag}')

    def y(self):
        return 692 if self.expanded else 786

    def screen(self, rect):
        x,y,r,b = rect
        im = Image.new('RGB', (r-x,b-y))
        if x == 2176:
            im.paste('pink', (0,0,round(287*self.level),3))
        elif x == 2123:
            im.paste('white', (6,self.y()-y,17,self.y()-y+1))
            for d in (-4,4):
                im.putpixel((10,self.y()-y+d),(255,255,255))
        elif x == 2487:
            for d in (4,10,16):
                im.paste('white',(2,d,21,d+1))
        elif x == 2119:
            im.paste('white',(6,6,40,14))
        else:
            self.fail(f'Unexpected capture region {rect}')
        return im

    def test_scenes(self):
        for name, count in [('test', 0), ('tray', 2), ('quick', 5), ('sound', 4)]:
            self.clicks.clear()
            before = self.t
            getattr(self.m, name)()
            self.assertEqual(len(self.clicks), count)
            self.assertEqual((self.panel, self.order, self.expanded, self.held),
                             (0, 31245, False, False))
            self.assertLess(self.t - before, 16)

    def test_restore_volume(self):
        self.panel = 1
        for level in (.15,.5,.75):
            self.level = level
            self.m.volume()
            self.assertEqual(self.level,level)
        self.assertEqual(len(self.clicks),3)

    def test_abort_volume(self):
        self.panel = 1
        self.interrupt = True
        with self.assertRaises(InterruptedError):
            self.m.volume()
        self.endpoint.restore.assert_called_once_with(.5)
        self.assertFalse(self.held)

    def test_open_mixer(self):
        self.expanded = True
        self.m.sound()
        self.assertTrue(self.expanded)

    def test_arc(self):
        self.m.move((2495, 1355), bend=.09, ms=600)
        self.assertEqual(self.cursor, (2495,1355))
        self.assertLessEqual(max(abs(y-1355) for t,x,y in self.samples), 18)
        self.assertGreater(max(y for t,x,y in self.samples), 1369)
        self.assertTrue(all(b[1] >= a[1] for a,b in zip(self.samples,self.samples[1:])))
        self.assertAlmostEqual(self.t, .6, delta=.005)

    def test_manual_input(self):
        self.cursor = (2095,1300)
        with self.assertRaises(InterruptedError):
            self.m.tray()
        self.io.mouse_event.assert_not_called()

    def test_abort_while_held(self):
        self.interrupt = True
        with self.assertRaises(InterruptedError):
            self.m.tray()
        self.assertFalse(self.held)
        self.assertFalse(self.m.held)

    def test_wrong_window(self):
        with patch.object(live, 'root_at', return_value=3):
            with self.assertRaisesRegex(RuntimeError,'covered'):
                self.m.quick()
        self.assertFalse(self.clicks)


if __name__ == '__main__':
    unittest.main()
