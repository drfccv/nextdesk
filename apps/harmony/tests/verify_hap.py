#!/usr/bin/env python3
"""Check the packaged app, rather than only the files in the source project."""
import argparse
import json
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import zipfile

APP = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('hap', nargs='?', type=Path)
parser.add_argument('--mobile', action='store_true')
parser.add_argument('--abi', choices=['arm64-v8a', 'x86_64', 'all'], default='arm64-v8a')
parser.add_argument('--bundle-name', default=json.loads((APP / 'AppScope/app.json5').read_text())['app']['bundleName'])
parser.add_argument('--desktop-permissions', action='store_true')
parser.add_argument('--host-permissions', action='store_true')
parser.add_argument('--cursor-position-permission', action='store_true')
args = parser.parse_args()
if not args.mobile and args.abi != 'arm64-v8a':
    parser.error('--abi other than arm64-v8a requires --mobile')
if args.hap is None:
    project = 'mobile-project' if args.mobile else 'slint-poc/desktop-project'
    args.hap = APP / '.native' / project / 'entry/build/default/outputs/default/entry-default-unsigned.hap'
sdk = Path(os.environ.get('DEVECO_SDK_HOME', '/Applications/DevEco-Studio.app/Contents/sdk'))
native = sdk / 'default/openharmony/native'
readelf = native / 'llvm/bin/llvm-readelf'
abi_info = {'arm64-v8a': ('aarch64', 183), 'x86_64': ('x86_64', 62)}
abis = tuple(abi_info) if args.abi == 'all' else (args.abi,)


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def png_size(data):
    require(data[:8] == b'\x89PNG\r\n\x1a\n' and data[12:16] == b'IHDR', 'Invalid launcher icon PNG')
    return struct.unpack('>II', data[16:24])


def verify_launcher_icon(hap, manifest):
    icon = '$media:app_icon_layers'
    require(manifest['app']['icon'] == icon and all(ability['icon'] == icon for ability in manifest['module']['abilities']),
            'Application and ability must use the layered launcher icon')
    media = 'resources/base/media/'
    layers = json.loads(hap.read(media + 'app_icon_layers.json'))['layered-image']
    require(set(layers) == {'background', 'foreground'} and layers['background'] != layers['foreground'],
            'Invalid launcher icon layer references')
    sizes = set()
    for layer in layers:
        name = f'app_icon_{layer}.png'
        source = APP / 'AppScope' / media / name
        require(png_size(source.read_bytes()) == (1024, 1024), f'Launcher {layer} source must be 1024 x 1024')
        sizes.add(png_size(hap.read(media + name)))
    # DevEco's resource compiler can resample launcher icon layers to 512 x 512 in the HAP.
    require(len(sizes) == 1 and sizes <= {(512, 512), (1024, 1024)}, 'Invalid packaged launcher icon layer sizes')


with zipfile.ZipFile(args.hap) as hap, tempfile.TemporaryDirectory(prefix='crossdesk-hap-') as temporary:
    require(hap.testzip() is None, 'Corrupt HAP archive')
    manifest = json.loads(hap.read('module.json'))
    expected_app = args.bundle_name
    require(manifest['app']['bundleName'] == expected_app, 'Unexpected bundle name')
    require(set(manifest['module']['deviceTypes']) == ({'phone', 'tablet'} if args.mobile else {'2in1'}), 'Unexpected device types')
    permissions = {item['name'] for item in manifest['module'].get('requestPermissions', [])}
    if args.mobile:
        verify_launcher_icon(hap, manifest)
        require(permissions == {'ohos.permission.INTERNET', 'ohos.permission.KEEP_BACKGROUND_RUNNING'}, 'Mobile must not declare screen capture or input-injection permissions')
        require(all('dataTransfer' in a.get('backgroundModes', []) for a in manifest['module']['abilities']), 'Missing mobile background mode')
    else:
        expected_permissions = {'ohos.permission.INTERNET', 'ohos.permission.FILE_ACCESS_PERSIST',
                                'ohos.permission.PREPARE_APP_TERMINATE'}
        for enabled, names in [
            (args.desktop_permissions, ['ohos.permission.HOOK_KEY_EVENT', 'ohos.permission.READ_PASTEBOARD']),
            (args.host_permissions, ['ohos.permission.CUSTOM_SCREEN_RECORDING', 'ohos.permission.CONTROL_DEVICE']),
            (args.cursor_position_permission, ['ohos.permission.INPUT_MONITORING'])]:
            if enabled:
                expected_permissions.update(names)
        require(permissions == expected_permissions, 'Desktop permissions do not match the selected build options')
        require(all(not a.get('backgroundModes') for a in manifest['module']['abilities']),
                'Desktop must not inherit mobile background modes')
    arkts = hap.read('ets/modules.abc')
    require(len(arkts) > 0, 'Missing compiled ArkTS')
    if args.mobile:
        require(b'pages/Mobile' in arkts and b'pages/Index' not in arkts and b'NativeSession' not in arkts,
                'Mobile package must contain only the mobile entry and controller')
        prefix = 'resources/rawfile/'
        require(prefix + 'THIRD_PARTY_NOTICES.txt' not in hap.namelist(), 'Redundant aggregate license file')
        for name in ['PRIVACY.md', 'LICENSE', 'OPEN_SOURCE_NOTICE.txt', 'SourceMetadata.json']:
            require(len(hap.read(prefix + name)) > 0, 'Missing mobile document: ' + name)
        privacy = hap.read(prefix + 'PRIVACY.md').decode('utf-8')
        require(privacy.startswith('# NextDesk Privacy Policy') and privacy.count('mailto:drfccv@foxmail.com') == 2,
                'Invalid NextDesk privacy branding or contact')
        license_notice = hap.read(prefix + 'OPEN_SOURCE_NOTICE.txt').decode('utf-8')
        require(all(text in license_notice for text in ['https://github.com/kunkundi/crossdesk',
                                                        'Copyright (c) 2026 JUNKUN DI',
                                                        'Corresponding Source', 'drfccv@foxmail.com']),
                'Incomplete NextDesk upstream attribution or source notice')
        require(b'version.crossdesk.cn' not in arkts, 'Mobile still contains version check endpoint')
        catalog = json.loads(hap.read(prefix + 'ThirdPartyLicenses.json'))
        require({'minirtc', 'openh264', 'dav1d', 'openfec', 'ohos-llvm'} <= {c['id'] for c in catalog['components']}, 'Incomplete legal catalog')
        app_license = next(c for c in catalog['components'] if c['id'] == 'crossdesk')
        modification_notice = hap.read(prefix + app_license['documents'][0]['asset']).decode('utf-8')
        require(all(text in modification_notice for text in ['modified build of CrossDesk', 'Modification date:', 'GPL-3.0-only']),
                'Missing dated modification notice')
        for component in catalog['components']:
            for document in component['documents']:
                require(hashlib.sha256(hap.read(prefix + document['asset'])).hexdigest() == document['sha256'], 'License content mismatch')
        metadata = json.loads(hap.read(prefix + 'SourceMetadata.json'))
        for document in metadata['buildDocuments']:
            require(len(hap.read(prefix + document['asset'])) > 0, 'Missing offline build document')
    else:
        require(b'pages/Index' in arkts and b'pages/Mobile' not in arkts and b'NativeSession' not in arkts,
                'Desktop must contain only the shared Slint entry')
    require('resources/rawfile/crossdesk-icons.ttf' not in hap.namelist(),
            'Unused ArkUI desktop icon font must not be packaged')
    libraries = [name for name in hap.namelist() if name.endswith('.so')]
    expected_libraries = ({'libcrossdesk.so', 'libcrossdesk_harmony_core.so', 'libc++_shared.so'} if args.mobile
                          else {'libslint_desktop.so', 'libslint_cpp.so', 'libc++_shared.so'})
    expected_paths = {f'libs/{abi}/{name}' for abi in abis for name in expected_libraries}
    require(set(libraries) == expected_paths and len(libraries) == len(expected_paths),
            'Unexpected library ABI, missing native library or stale library from a retired entry')
    for name in libraries:
        abi = name.split('/')[1]
        architecture, elf_machine = abi_info[abi]
        system_libraries = native / 'sysroot/usr/lib' / f'{architecture}-linux-ohos'
        data = hap.read(name)
        require(data[:6] == b'\x7fELF\x02\x01', f'{name}: expected ELF64 little endian')
        require(int.from_bytes(data[18:20], 'little') == elf_machine, f'{name}: expected {abi}')
        require(int.from_bytes(data[16:18], 'little') == 3, f'{name}: expected shared object')
        path = Path(temporary) / Path(name).name
        path.write_bytes(data)
        dynamic = subprocess.check_output([readelf, '-d', path], text=True)
        for dependency in re.findall(r'\(NEEDED\).*?\[(.*?)\]', dynamic):
            # An absolute dependency could exist on this build machine and
            # still be impossible to resolve inside the device's app sandbox.
            require(dependency and '/' not in dependency and '\\' not in dependency,
                    f'{name}: runtime dependency must be a library name, not a path: {dependency}')
            require(dependency in expected_libraries or (system_libraries / dependency).is_file(),
                    f'{name}: dependency is neither packaged nor in the HarmonyOS SDK: {dependency}')
            if args.mobile:
                require(dependency not in {'libnative_avscreen_capture.so', 'libohinput.so', 'libnative_image.so'},
                        f'{name}: unexpected PC capture/input dependency: {dependency}')
        if args.mobile and path.name == 'libcrossdesk_harmony_core.so':
            symbols = subprocess.check_output([readelf, '--dyn-syms', '--demangle', '--wide', path], text=True)
            for api in ['Command(', 'Poll(', 'Shutdown(', 'Capture::', 'Input::']:
                require('crossdesk::harmony::' + api not in symbols, 'Mobile core exports PC API: ' + api)
            for api in ['MobileCommand(', 'MobilePoll(', 'MobileShutdown(']:
                require('crossdesk::harmony::' + api in symbols, 'Missing mobile bridge API: ' + api)
        if not args.mobile and path.name == 'libslint_desktop.so':
            symbols = subprocess.check_output([readelf, '--dyn-syms', '--demangle', '--wide', path], text=True)
            for api in ['Renderer::', 'MobileCommand(', 'MobilePoll(']:
                require('crossdesk::harmony::' + api not in symbols, 'Desktop bundles unused mobile API: ' + api)
        sonames = re.findall(r'\(SONAME\).*?\[(.*?)\]', dynamic)
        require(sonames == [path.name], f'{name}: expected SONAME {path.name}, got {sonames}')
        for search_path in re.findall(r'\((?:RUNPATH|RPATH)\).*?\[(.*?)\]', dynamic):
            require(all(not item.startswith('/') for item in search_path.split(':')),
                    f'{name}: absolute runtime search path: {search_path}')
    print(f'HAP verified: {args.hap}')
    print(f'{"phone / tablet controller only" if args.mobile else "2in1 shared Slint desktop"}, compiled ArkTS, {len(libraries)} libraries ({", ".join(abis)}), resolved dependencies')
