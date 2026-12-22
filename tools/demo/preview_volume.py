"""Read and restore the same Windows playback endpoint during a live slider drag."""
import ctypes as c
from contextlib import contextmanager, ExitStack
from uuid import UUID

import pythoncom


def guid(s):
    return (c.c_ubyte * 16).from_buffer_copy(UUID(s).bytes_le)


def call(ptr, slot, types, *args):
    # COM methods use stdcall, including the implicit interface pointer.
    table = c.cast(ptr, c.POINTER(c.POINTER(c.c_void_p)))[0]
    method = c.WINFUNCTYPE(c.c_long, c.c_void_p, *types)(table[slot])
    hr = method(ptr, *args)
    if hr < 0:
        raise OSError(f'Core Audio method {slot} returned 0x{hr & 0xffffffff:08x}')


def release(ptr):
    table = c.cast(ptr, c.POINTER(c.POINTER(c.c_void_p)))[0]
    c.WINFUNCTYPE(c.c_ulong, c.c_void_p)(table[2])(ptr)


class Endpoint:
    def __init__(self, ptr):
        self.ptr = ptr

    def read(self):
        value, muted = c.c_float(), c.c_int()
        call(self.ptr, 9, [c.POINTER(c.c_float)], c.byref(value))
        call(self.ptr, 15, [c.POINTER(c.c_int)], c.byref(muted))
        return value.value, bool(muted.value)

    def restore(self, initial):
        level, muted = self.read()
        if muted:
            raise RuntimeError('Mute changed during the demo. Leaving mute enabled.')
        if abs(level-initial) > .0001:
            call(self.ptr, 7, [c.c_float, c.c_void_p], initial, None)
            level, muted = self.read()
        if muted or abs(level-initial) > .001:
            raise RuntimeError('Windows did not restore the original volume')
        return level


@contextmanager
def speaker():
    with ExitStack() as cleanup:
        pythoncom.CoInitializeEx(pythoncom.COINIT_APARTMENTTHREADED)
        cleanup.callback(pythoncom.CoUninitialize)
        enum, device, endpoint = c.c_void_p(), c.c_void_p(), c.c_void_p()
        clsid = guid('BCDE0395-E52F-467C-8E3D-C4579291692E')
        iid = guid('A95664D2-9614-4F35-A746-DE8DB63617E6')
        c.OleDLL('ole32').CoCreateInstance(c.byref(clsid), None, 1, c.byref(iid), c.byref(enum))
        cleanup.callback(release, enum)
        # eRender, eMultimedia, matching QuickVolume::OpenEndpoint.
        call(enum, 4, [c.c_int, c.c_int, c.c_void_p], 0, 1, c.byref(device))
        cleanup.callback(release, device)
        volume = guid('5CDF2C82-841E-4546-9722-0CF74078229A')
        call(device, 3, [c.c_void_p, c.c_uint, c.c_void_p, c.c_void_p],
             c.byref(volume), 23, None, c.byref(endpoint))
        cleanup.callback(release, endpoint)
        yield Endpoint(endpoint)
