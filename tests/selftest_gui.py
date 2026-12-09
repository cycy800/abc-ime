# -*- coding: utf-8 -*-
"""Virtual-desktop GUI self-test for the smart-ABC TSF IME.
Runs in the same Windows session as the target Notepad window:
  1. switch input language by Ctrl+Shift,
  2. type pinyin with real virtual-key events,
  3. read back the Notepad edit content through the clipboard,
  4. write a plain-text report next to this script.
"""
import ctypes
import ctypes.wintypes as wt
import os
import subprocess
import sys
import time

try:
    import uiautomation as auto
except ImportError:
    auto = None

u32 = ctypes.windll.user32
k32 = ctypes.windll.kernel32

# 64-bit ctypes defaults truncate HANDLE/pointer return values to int;
# declare signatures explicitly or clipboard reads crash with access violation.
u32.OpenClipboard.argtypes = [wt.HWND]
u32.OpenClipboard.restype = wt.BOOL
u32.GetClipboardData.argtypes = [wt.UINT]
u32.GetClipboardData.restype = wt.HANDLE
u32.SetClipboardData.argtypes = [wt.UINT, wt.HANDLE]
u32.EmptyClipboard.restype = wt.BOOL
u32.CloseClipboard.restype = wt.BOOL
u32.SendInput.argtypes = [wt.UINT, ctypes.c_void_p, ctypes.c_int]
u32.SendInput.restype = wt.UINT
u32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, ctypes.c_void_p]
u32.SendMessageW.restype = ctypes.c_ssize_t
u32.EnumChildWindows.argtypes = [wt.HWND, ctypes.c_void_p, wt.LPARAM]
u32.EnumChildWindows.restype = wt.BOOL
k32.GlobalAlloc.argtypes = [wt.UINT, ctypes.c_size_t]
k32.GlobalAlloc.restype = wt.HGLOBAL
k32.GlobalLock.argtypes = [wt.HGLOBAL]
k32.GlobalLock.restype = ctypes.c_void_p
k32.GlobalUnlock.argtypes = [wt.HGLOBAL]

VK_SHIFT = 0x10
VK_CONTROL = 0x11
VK_SPACE = 0x20
VK_RETURN = 0x0D
VK_DELETE = 0x2E
VK_A = 0x41
VK_C = 0x43
KEYEVENTF_KEYUP = 0x0002
CF_UNICODETEXT = 13
GMEM_MOVEABLE = 0x0002

RESULT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'selftest_gui_result.txt')
LOG = []


def log(msg):
    LOG.append(str(msg))
    print(msg, flush=True)


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [
        ('wVk', wt.WORD),
        ('wScan', wt.WORD),
        ('dwFlags', wt.DWORD),
        ('time', wt.DWORD),
        ('dwExtraInfo', ctypes.c_void_p),
    ]


class _INPUTUNION(ctypes.Union):
    _fields_ = [('ki', KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [('type', wt.DWORD), ('u', _INPUTUNION)]


def key(vk, up=False):
    """SendInput is the real-keyboard path; keybd_event can leak WM_CHAR to apps."""
    inp = INPUT()
    inp.type = 1
    inp.u.ki.wVk = vk
    inp.u.ki.dwFlags = KEYEVENTF_KEYUP if up else 0
    u32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(inp))
    time.sleep(0.035)


def tap(vk):
    key(vk)
    key(vk, True)


def chord(mod, vk):
    key(mod)
    tap(vk)
    key(mod, True)


def type_ascii(text):
    for ch in text:
        tap(ord(ch.upper()))


def clipboard_set(text):
    u32.OpenClipboard(0)
    u32.EmptyClipboard()
    data = text.encode('utf-16-le') + b'\x00\x00'
    h = k32.GlobalAlloc(GMEM_MOVEABLE, len(data))
    p = k32.GlobalLock(h)
    ctypes.memmove(p, data, len(data))
    k32.GlobalUnlock(h)
    u32.SetClipboardData(CF_UNICODETEXT, h)
    u32.CloseClipboard()


def clipboard_get():
    if not u32.OpenClipboard(0):
        return '<open-clipboard-failed>'
    h = u32.GetClipboardData(CF_UNICODETEXT)
    if not h:
        u32.CloseClipboard()
        return '<no-text>'
    p = k32.GlobalLock(h)
    text = ctypes.wstring_at(p)
    k32.GlobalUnlock(h)
    u32.CloseClipboard()
    return text


def find_notepad():
    found = []
    cb_type = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def cb(hwnd, _):
        if not u32.IsWindowVisible(hwnd):
            return True
        n = u32.GetWindowTextLengthW(hwnd)
        if n == 0:
            return True
        buf = ctypes.create_unicode_buffer(n + 1)
        u32.GetWindowTextW(hwnd, buf, n + 1)
        title = buf.value
        cls = ctypes.create_unicode_buffer(256)
        u32.GetClassNameW(hwnd, cls, 256)
        if 'Notepad' in cls.value or '记事本' in title or 'Notepad' in title:
            found.append((hwnd, title, cls.value))
        return True

    u32.EnumWindows(cb_type(cb), 0)
    return found


def edit_handles(hwnd):
    found = []
    cb_type = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def cb(h, _):
        cls = ctypes.create_unicode_buffer(256)
        u32.GetClassNameW(h, cls, 256)
        if 'Edit' in cls.value or 'Rich' in cls.value:
            found.append((h, cls.value))
        return True

    u32.EnumChildWindows(hwnd, cb_type(cb), 0)
    return found


def read_edit(hwnd):
    parts = []
    for h, _ in edit_handles(hwnd):
        buf = ctypes.create_unicode_buffer(8192)
        u32.SendMessageW(h, 0x000D, 8192, ctypes.cast(buf, ctypes.c_void_p))
        parts.append(buf.value)
    return ''.join(parts)


def write_edit(hwnd, text=''):
    for h, _ in edit_handles(hwnd):
        u32.SendMessageW(h, 0x000C, 0,
                         ctypes.cast(ctypes.c_wchar_p(text), ctypes.c_void_p))


CURRENT_HWND = None


def focus_notepad():
    wins = find_notepad()
    log('notepad windows: %r' % (wins,))
    if not wins:
        subprocess.Popen(['notepad.exe'])
        for _ in range(30):
            time.sleep(0.3)
            wins = find_notepad()
            if wins:
                break
    if not wins:
        log('ERROR: no notepad window')
        return None
    hwnd = wins[0][0]
    u32.ShowWindow(hwnd, 9)
    for _ in range(5):
        u32.SetForegroundWindow(hwnd)
        time.sleep(0.2)
        if u32.GetForegroundWindow() == hwnd:
            break
    log('foreground hwnd=%s got=%s' % (hwnd, u32.GetForegroundWindow()))
    return hwnd


def uia_edit(hwnd):
    # Win11 Notepad exposes RichEditD2DPT as the child HWND, but no UIA
    # EditControl descendant. Bind UIA straight to that child handle.
    eds = edit_handles(hwnd)
    return auto.ControlFromHandle(eds[0][0] if eds else hwnd)


def select_all_copy():
    # Clipboard gets stale when Ctrl+C is swallowed; WM_GETTEXT does not work
    # on Win11 RichEditD2DPT. UIA ValuePattern/TextPattern on the child HWND.
    if auto is None or not CURRENT_HWND:
        return '<no-reader>'
    try:
        edit = uia_edit(CURRENT_HWND)
        try:
            return edit.GetValuePattern().Value
        except Exception:
            return edit.GetTextPattern().DocumentRange.GetText(-1)
    except Exception as exc:
        return '<uia-error:%s>' % exc


def clear_edit():
    cleared = False
    if auto is not None and CURRENT_HWND:
        try:
            uia_edit(CURRENT_HWND).GetValuePattern().SetValue('')
            cleared = True
        except Exception:
            pass
    if not cleared and CURRENT_HWND:
        chord(VK_CONTROL, VK_A)
        tap(VK_DELETE)
    time.sleep(0.1)


def ensure_focus():
    global CURRENT_HWND
    wins = find_notepad()
    if not wins:
        return False
    hwnd = wins[0][0]
    CURRENT_HWND = hwnd
    u32.ShowWindow(hwnd, 9)
    for _ in range(5):
        u32.SetForegroundWindow(hwnd)
        time.sleep(0.15)
        if u32.GetForegroundWindow() == hwnd:
            break
    if u32.GetForegroundWindow() != hwnd:
        log('WARN: SetForegroundWindow failed for %s' % hwnd)
        return False
    u32.SetCursorPos(640, 400)
    u32.mouse_event(0x0002, 0, 0, 0, 0)
    u32.mouse_event(0x0004, 0, 0, 0, 0)
    time.sleep(0.2)
    return True


def probe(lang_switches):
    ensure_focus()
    clear_edit()
    for _ in range(lang_switches):
        key(VK_CONTROL)
        tap(VK_SHIFT)
        key(VK_CONTROL, True)
        time.sleep(0.2)
    type_ascii('nihao')
    time.sleep(0.2)
    tap(VK_SPACE)
    time.sleep(0.3)
    tap(ord('1'))
    time.sleep(0.3)
    return select_all_copy()


def main():
    if not focus_notepad():
        return
    time.sleep(0.5)
    if not ensure_focus():
        log('ERROR: cannot focus notepad at start')
        return
    log('edit controls: %r' % (edit_handles(CURRENT_HWND),))

    # Ctrl+Shift once: the virtual desktop had smart-ABC active after one switch.
    key(VK_CONTROL)
    tap(VK_SHIFT)
    key(VK_CONTROL, True)
    time.sleep(0.4)

    cases = [
        ('nihao', '1', 1, '你好'),
        ('nihao', ' ', 1, '你好'),
        ('womenzai', '1', 2, '我们在'),
        ('d8n3', '1', 1, '电脑'),
    ]
    for code, pick, picks, expect in cases:
        if not ensure_focus():
            log('ERROR: focus lost before %s, skip' % code)
            break
        clear_edit()
        clear_edit()
        type_ascii(code)
        time.sleep(0.25)
        tap(VK_SPACE)
        time.sleep(0.4)
        vk_pick = VK_SPACE if pick == ' ' else ord(pick)
        for _ in range(picks):
            tap(vk_pick)
            time.sleep(0.4)
        out = select_all_copy().replace('\r', '').replace('\n', '')
        log('%s pick=%r x%d => %r (expect %r)' % (code, pick, picks, out, expect))

    with open(RESULT, 'w', encoding='utf-8') as f:
        f.write('\n'.join(LOG) + '\n')
    log('report written: %s' % RESULT)


if __name__ == '__main__':
    main()
