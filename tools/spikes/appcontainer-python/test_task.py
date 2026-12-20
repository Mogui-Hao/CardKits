# SPDX-License-Identifier: MIT
# Spike 2 task: run inside AppContainer via python.exe.
# argv: <out_dir> <font_path>
import ctypes
import json
import os
import socket
import sys
import time
import traceback
from pathlib import Path

OUT = Path(sys.argv[1])
FONT = sys.argv[2] if len(sys.argv) > 2 else r'C:\Windows\Fonts\arial.ttf'
result = {
    'python': sys.version,
    'executable': sys.executable,
    'cwd': os.getcwd(),
    'checks': {},
}

def expect(name, expected_success, fn):
    """Return True if the observed outcome matches expected_success (operation succeeded vs raised)."""
    try:
        value = fn()
        ok = True
        detail = str(value)[:300]
        print(f'[check] {name}: operation SUCCEEDED; expected_success={expected_success}; value={detail}', flush=True)
    except Exception as e:
        ok = False
        detail = f'{type(e).__name__}: {e}'
        print(f'[check] {name}: EXCEPTION; expected_success={expected_success}; {detail}', flush=True)
    satisfied = (ok == expected_success)
    result['checks'][name] = {'operation_succeeded': ok, 'expected_success': expected_success, 'satisfied': satisfied, 'detail': detail}
    return satisfied

print('=== spike2 python child ===', flush=True)
print('sys.version:', sys.version, flush=True)
print('sys.executable:', sys.executable, flush=True)
print('cwd:', os.getcwd(), flush=True)
print('pid:', os.getpid(), flush=True)
print('PYTHONDONTWRITEBYTECODE=', os.environ.get('PYTHONDONTWRITEBYTECODE'), 'PYTHONNOUSERSITE=', os.environ.get('PYTHONNOUSERSITE'), flush=True)

write_out_ok = expect('write_out_dir', True, lambda: (OUT / 'probe.txt').write_text('ok', encoding='utf-8') and 'ok')

USER_HOME = Path(os.environ['USERPROFILE'])
escaped_path = USER_HOME / 'AppData' / 'Local' / 'Temp' / 'cardkit-spike2-escape.txt'
def attempt_escape_write():
    escaped_path.write_text('escaped', encoding='utf-8')
    return str(escaped_path)
blocked_escape = expect('write_user_temp_expected_denied', False, attempt_escape_write)

home_probe = USER_HOME / 'NTUSER.DAT'
def read_home():
    return home_probe.read_bytes()[:4]
blocked_home = expect('read_user_profile_expected_denied', False, read_home)

def try_network():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(2.0)
    try:
        s.connect(('1.1.1.1', 443))
        return 'connected'
    finally:
        s.close()
blocked_network = expect('network_expected_denied', False, try_network)

# --- Window creation probe (this is an OBSERVATION, not a pass criterion). ---
user32 = ctypes.WinDLL('user32', use_last_error=True)
user32.CreateWindowExW.argtypes = [ctypes.c_uint32, ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
user32.CreateWindowExW.restype = ctypes.c_void_p
user32.DestroyWindow.argtypes = [ctypes.c_void_p]
user32.IsWindow.argtypes = [ctypes.c_void_p]
user32.IsWindowVisible.argtypes = [ctypes.c_void_p]
user32.ShowWindow.argtypes = [ctypes.c_void_p, ctypes.c_int]
class RECT(ctypes.Structure):
    _fields_ = [('left', ctypes.c_long), ('top', ctypes.c_long), ('right', ctypes.c_long), ('bottom', ctypes.c_long)]
user32.GetWindowRect.argtypes = [ctypes.c_void_p, ctypes.POINTER(RECT)]
window_info = {'create_succeeded': False, 'error': None}
hwnd = None
try:
    hwnd = user32.CreateWindowExW(0, 'STATIC', 'CardKitSpike2Window', 0x90000000, 200, 200, 260, 120, None, None, None, None)
    err = ctypes.get_last_error()
    window_info.update({'create_succeeded': bool(hwnd), 'hwnd': int(hwnd) if hwnd else 0, 'last_error': err, 'error_text': ctypes.FormatError(err)})
    print('[window] CreateWindowExW hwnd=', hwnd, 'last_error=', err, ctypes.FormatError(err), flush=True)
    if hwnd:
        window_info['is_window'] = bool(user32.IsWindow(ctypes.c_void_p(hwnd)))
        prev = user32.ShowWindow(ctypes.c_void_p(hwnd), 4)  # SW_SHOWNOACTIVATE
        print('[window] ShowWindow returned=', prev, 'last_error=', ctypes.get_last_error(), flush=True)
        window_info['is_visible_after_show'] = bool(user32.IsWindowVisible(ctypes.c_void_p(hwnd)))
        rc = RECT(); ok = user32.GetWindowRect(ctypes.c_void_p(hwnd), ctypes.byref(rc))
        window_info['rect'] = [rc.left, rc.top, rc.right, rc.bottom] if ok else None
        print('[window] is_visible_after_show=', window_info['is_visible_after_show'], 'rect=', window_info.get('rect'), flush=True)
        time.sleep(2.0)  # give Host's FindWindow poll a chance to confirm cross-process visibility
        user32.DestroyWindow(ctypes.c_void_p(hwnd))
        hwnd = None
except Exception as e:
    window_info['error'] = f'{type(e).__name__}: {e}'
    print('[window] exception:', window_info['error'], flush=True)
result['window_creation_observation'] = window_info

pil_ok = False
font_ok = False
try:
    import PIL
    from PIL import Image, ImageDraw, ImageFont
    result['pillow'] = {'version': PIL.__version__, 'path': PIL.__file__}
    print('Pillow version:', PIL.__version__, 'at', PIL.__file__, flush=True)
    try:
        font = ImageFont.truetype(FONT, 30)
        font_ok = True
        print('Font loaded OK:', FONT, flush=True)
    except Exception as e:
        print('Font load FAILED:', type(e).__name__, e, flush=True)
        result['font_error'] = f'{type(e).__name__}: {e}'
        font = ImageFont.load_default()
    img = Image.new('RGBA', (420, 200), (30, 30, 46, 255))
    draw = ImageDraw.Draw(img)
    draw.rounded_rectangle((10, 10, 410, 190), radius=20, fill=(37, 99, 235, 255), outline=(147, 197, 253, 255), width=2)
    draw.text((26, 30), 'CardKit Spike 2', font=font, fill=(255, 255, 255, 255))
    draw.text((26, 86), 'Pillow in AppContainer', font=font, fill=(219, 234, 254, 255))
    png = OUT / 'pillow.png'
    img.save(png)
    result['pillow'].update({'saved': str(png), 'bytes': png.stat().st_size, 'size': list(img.size)})
    pil_ok = png.exists() and png.stat().st_size > 0
    print('Pillow saved:', png, 'bytes=', png.stat().st_size, 'font_ok=', font_ok, flush=True)
except Exception as e:
    print('Pillow FAILED:', type(e).__name__, e, flush=True)
    traceback.print_exc()
    result['pillow_error'] = f'{type(e).__name__}: {e}'

essentials = {
    'write_out_ok': write_out_ok,
    'pil_saved': pil_ok,
    'font_loaded': font_ok,
    'escape_write_blocked': blocked_escape,
    'user_home_read_blocked': blocked_home,
    'network_blocked': blocked_network,
}
result['essentials'] = essentials
result['all_ok'] = all(essentials.values())
try:
    (OUT / 'result.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')
except Exception as e:
    print('result.json write failed:', repr(e), flush=True)
print('essentials:', json.dumps(essentials), flush=True)
print('window_creation_observation:', json.dumps(window_info), flush=True)
print('SPIKE2 RESULT:', 'PASS' if result['all_ok'] else 'FAIL', flush=True)
sys.exit(0 if result['all_ok'] else 1)
