"""Capture a local Vulkan workload and verify the GPU bytes in an isolated GUI."""
import argparse
import base64
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import uuid

from setuptools._distutils.ccompiler import new_compiler

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
sys.path.insert(0, str(REPO / 'replaylab/mcp_host'))


@contextmanager
def explicit_manifest(path, register):
    # Normally VK_LAYER_PATH suffices. Elevated Windows loaders can ignore it.
    # Never modify any implicit layer or an existing registration.
    if not register:
        yield
        return
    import winreg
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SOFTWARE\Khronos\Vulkan',
                        access=winreg.KEY_READ | winreg.KEY_WRITE) as parent:
        created = False
        try:
            key = winreg.OpenKey(parent, 'ExplicitLayers', access=winreg.KEY_READ | winreg.KEY_WRITE)
        except FileNotFoundError:
            key = winreg.CreateKey(parent, 'ExplicitLayers')
            created = True
        try:
            with key:
                try:
                    winreg.QueryValueEx(key, str(path))
                except FileNotFoundError:
                    pass
                else:
                    raise RuntimeError('Test manifest already registered')
                winreg.SetValueEx(key, str(path), 0, winreg.REG_DWORD, 0)
                try:
                    yield
                finally:
                    winreg.DeleteValue(key, str(path))
        finally:
            if created:
                with winreg.OpenKey(parent, 'ExplicitLayers') as check:
                    empty = winreg.QueryInfoKey(check)[:2] == (0, 0)
                if empty:
                    winreg.DeleteKey(parent, 'ExplicitLayers')


def capture(root, app, register):
    compiler = new_compiler(compiler='msvc')
    objects = compiler.compile([str(HERE / 'capture_vulkan.cpp')], output_dir=str(root),
                               include_dirs=[str(REPO)], extra_postargs=['/EHsc', '/std:c++14', '/MD', '/utf-8'])
    # The branch chooses graphics capture by basename. Run only our own binary.
    exe = root / 'Endfield.exe'
    compiler.link_executable(objects, str(exe.with_suffix('')), target_lang='c++')
    manifest = json.loads((app.parent / 'TinecmaTool.json').read_text(encoding='utf-8-sig'))
    layer = manifest['layer']
    dll = (app.parent / layer['library_path']).resolve(strict=True)
    if dll != app.parent / 'TinecmaTool.dll':
        raise RuntimeError('Unexpected capture layer path')
    layer['library_path'] = str(dll)
    layer['name'] = 'VK_LAYER_Bread_Verification_' + uuid.uuid4().hex
    env = dict(os.environ, VK_LAYER_PATH=str(root), DISABLE_GAMEPP_LAYER='1',
               DISABLE_VULKAN_OBS_CAPTURE='1', DISABLE_VULKAN_TINECMATOOL_CAPTURE_1_44='1')
    for name in layer.pop('enable_environment', {}):
        env.pop(name, None)
    env.update(layer.pop('disable_environment', {}))
    layer.pop('pre_instance_functions', None)
    path = root / 'verification.json'
    path.write_text(json.dumps(manifest), encoding='utf-8')
    with explicit_manifest(path, register):
        subprocess.run([exe, layer['name'], dll], cwd=root, env=env, check=True, timeout=60,
                       creationflags=subprocess.CREATE_NO_WINDOW)
    result, = root.glob('*.rdc')
    return result


def verify(client, rdc):
    opened = client.call('open_capture', {'capture_path': str(rdc)})
    status = client.call('get_capture_status', {})
    session = status['captureSessionId']
    if (not session or opened['captureSessionId'] != session
            or not Path(status['capturePath']).samefile(rdc) or status['api'] != 'GraphicsAPI.Vulkan'):
        raise RuntimeError('Wrong capture or replay API')
    actions = client.call('get_draw_calls', {})['actions']
    # ActionFlags.Clear includes vkCmdFillBuffer. Display names vary by locale.
    event, = (a['eventId'] for a in actions if a['flags'] & 1)
    buf, = (b for b in client.call('get_buffers', {}) if b['length'] == 256)
    data = client.call('get_buffer_data', {
        'event_id': event, 'expected_capture_session_id': session, 'before_action': False,
        'resource_id': buf['id'], 'offset': 0, 'length': 256})
    if (data['captureSessionId'] != session or data['replayEventId'] != event
            or base64.b64decode(data['base64']) != bytes.fromhex('cdab3412') * 64):
        raise RuntimeError('vkCmdFillBuffer replay mismatch')
    return dict(api=status['api'], eventId=event, verifiedBytes=256)


def replay(root, app, rdc):
    for name in ['local', 'config', 'roaming']:
        (root / name).mkdir()
    (root / 'config/UI.config').write_text(json.dumps(dict(
        rdocConfigData=1, Analytics_TotalOptOut=True, CheckUpdate_AllowChecks=False, Tips_HasSeenFirst=True)))
    done = root / 'done'
    env = dict(os.environ, LOCALAPPDATA=str(root / 'local'), APPDATA=str(root / 'roaming'),
               RENDERDOC_CONFIG_DIR=str(root / 'config'), BREAD_TEST_DONE=str(done))
    watch = root / 'finish.py'
    watch.write_text("""import os, sys
from PySide2 import QtCore, QtWidgets
def start():
    def finish():
        if os.path.exists(os.environ['BREAD_TEST_DONE']):
            timer.stop()
            pyrenderdoc.CloseCapture()
            QtCore.QTimer.singleShot(100, QtWidgets.QApplication.instance().closeAllWindows)
            QtCore.QTimer.singleShot(250, QtWidgets.QApplication.instance().quit)
    timer = QtCore.QTimer()
    timer.timeout.connect(finish)
    timer.start(400)
    sys.modules['__main__']._verification_timer = timer
pyrenderdoc.Extensions().GetMiniQtHelper().InvokeOntoUIThread(start)
""", encoding='utf-8')
    proc = subprocess.Popen([app, '--ui-python', watch], cwd=app.parent, env=env,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        instances = root / 'local/ReplayLab/ipc-v2/instances'
        for _ in range(180):
            match = list(instances.glob(str(proc.pid) + '-*'))
            if match:
                break
            if proc.poll() is not None:
                raise RuntimeError('GUI exited before bridge startup')
            time.sleep(0.5)
        else:
            raise TimeoutError('Bread bridge did not start')
        # ipc_client computes its instance root at import time.
        from unittest.mock import patch
        with patch.dict(os.environ, LOCALAPPDATA=env['LOCALAPPDATA']):
            from src.ipc_client import IPCClient
        client = IPCClient(timeout=90, instance_id=match[0].name)
        client.call('ping', {})
        result = verify(client, rdc)
    finally:
        done.touch()
        try:
            proc.wait(timeout=60)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait(timeout=20)
            raise
    if proc.returncode:
        raise RuntimeError('GUI exit code %d' % proc.returncode)
    # The isolated Bread hosts flush console events shortly after the GUI exits.
    time.sleep(3)
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--app', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--temporary-registration', action='store_true',
                        help='Elevated Windows only. Temporarily register a unique explicit test layer in HKLM.')
    args = parser.parse_args()
    app = args.app.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix='bread-vk-') as tmp:
        root = Path(tmp)
        rdc = capture(root, app, args.temporary_registration)
        digest = hashlib.sha256(rdc.read_bytes()).hexdigest()
        result = replay(root, app, rdc)
        if hashlib.sha256(rdc.read_bytes()).hexdigest() != digest:
            raise RuntimeError('Replay modified the capture')
        result.update(captureSha256=digest, captureUnchanged=True, guiExit=0)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(result, indent=2), encoding='utf-8')
        print(json.dumps(result))


if __name__ == '__main__':
    main()
