"""
Linux 版のキー配列の試験。設定 (conf/shunti.conf の Layout) を替えて fcitx5 を起動し、キーを送って入力中の文字を確かめる。

  dbus-run-session -- python3 desktop/linux/tests/dbus_layout_test.py      (fcitx5 と shunti IME を入れた Linux で)

- azik (ローマ字に綴りを足す配列): kz → かん
- jis_kana (キーを読み替える配列): A のキー (evdev 30) → ち。物理キーで決まるので、キーコードも送る
"""
import os
import subprocess
import sys
import tempfile
import time

import dbus
import dbus.mainloop.glib
from gi.repository import GLib

PREEDIT = 1 << 1
FORMATTED_PREEDIT = 1 << 4
CLIENT_SIDE_INPUT_PANEL = 1 << 39
# 英字のキーの evdev の番号 (X のキーコードはこれ + 8)
EVDEV = {'q': 16, 'w': 17, 'e': 18, 'r': 19, 't': 20, 'y': 21, 'u': 22, 'i': 23, 'o': 24, 'p': 25,
         'a': 30, 's': 31, 'd': 32, 'f': 33, 'g': 34, 'h': 35, 'j': 36, 'k': 37, 'l': 38,
         'z': 44, 'x': 45, 'c': 46, 'v': 47, 'b': 48, 'n': 49, 'm': 50}

failures = 0


def run(layout, keys, want):
    global failures
    data = tempfile.mkdtemp(prefix='shunti-test-')
    conf = tempfile.mkdtemp(prefix='shunti-conf-')
    os.makedirs(os.path.join(data, 'shunti-ime'))
    os.makedirs(os.path.join(conf, 'fcitx5', 'conf'))
    with open(os.path.join(conf, 'fcitx5', 'conf', 'shunti.conf'), 'w', encoding='utf-8') as f:
        f.write(f'Layout={layout}\nLive=False\n')
    with open(os.path.join(conf, 'fcitx5', 'profile'), 'w', encoding='utf-8') as f:
        f.write('[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=shunti\n\n'
                '[Groups/0/Items/0]\nName=keyboard-us\nLayout=\n\n[Groups/0/Items/1]\nName=shunti\nLayout=\n\n'
                '[GroupOrder]\n0=Default\n')
    env = dict(os.environ, XDG_DATA_HOME=data, XDG_CONFIG_HOME=conf)
    fc = subprocess.Popen(['fcitx5', '--replace', '--disable=wayland,waylandim,xcb,xim,ibusfrontend,fcitx4frontend,clipboard'],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
    try:
        bus = dbus.SessionBus()
        for _ in range(60):
            if bus.name_has_owner('org.fcitx.Fcitx5'):
                break
            time.sleep(0.25)
        time.sleep(1)
        im = dbus.Interface(bus.get_object('org.fcitx.Fcitx5', '/org/freedesktop/portal/inputmethod'), 'org.fcitx.Fcitx.InputMethod1')
        path, _ = im.CreateInputContext([('program', 'shunti-test')])
        ic = dbus.Interface(bus.get_object('org.fcitx.Fcitx5', path), 'org.fcitx.Fcitx.InputContext1')
        ctl = dbus.Interface(bus.get_object('org.fcitx.Fcitx5', '/controller'), 'org.fcitx.Fcitx.Controller1')
        ui = {}

        def on_preedit(preedit, cursor):
            ui['preedit'] = ''.join(str(p[0]) for p in preedit)

        bus.add_signal_receiver(on_preedit, 'UpdateFormattedPreedit', 'org.fcitx.Fcitx.InputContext1', path=path)
        ic.SetCapability(dbus.UInt64(PREEDIT | FORMATTED_PREEDIT | CLIENT_SIDE_INPUT_PANEL))
        ic.FocusIn()
        ctl.SetCurrentIM('shunti')

        def pump(sec):
            end = time.time() + sec
            ctx = GLib.MainContext.default()
            while time.time() < end:
                ctx.iteration(False)
                time.sleep(0.005)

        pump(1)
        for k in keys:
            code = EVDEV[k] + 8
            ic.ProcessKeyEvent(dbus.UInt32(ord(k)), dbus.UInt32(code), dbus.UInt32(0), False, dbus.UInt32(0))
            pump(0.03)
            ic.ProcessKeyEvent(dbus.UInt32(ord(k)), dbus.UInt32(code), dbus.UInt32(0), True, dbus.UInt32(0))
            pump(0.2)
        pump(0.5)
        got = ui.get('preedit', '')
        if got == want:
            print(f'ok   {layout} {"".join(keys)}: {got}')
        else:
            print(f'FAIL {layout} {"".join(keys)}: got [{got}] want [{want}]')
            failures += 1
    finally:
        fc.terminate()
        fc.wait()


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    run('none', list('ka'), 'か')
    run('azik', list('kz'), 'かん')
    run('jis_kana', list('a'), 'ち')
    print('all ok' if failures == 0 else f'{failures} FAIL')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
