#!/usr/bin/env python3
"""Package source-backed, offline mobile legal and build documents."""
import hashlib
import argparse
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import shutil
from urllib.parse import urlsplit

APP = Path(__file__).resolve().parents[1]
ROOT = APP.parents[1]
OUTPUT = APP / 'entry/src/main/resources/rawfile'


def git(*args, cwd=ROOT):
    return subprocess.check_output(['git', *args], cwd=cwd, text=True).strip()


def main(output=OUTPUT):
    spec = importlib.util.spec_from_file_location('android_notices', ROOT / 'apps/android/scripts/generate_notices.py')
    android = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(android)
    catalog = json.loads((ROOT / 'apps/ios/CrossDeskMobile/Resources/ThirdPartyLicenses.json').read_text(encoding='utf-8'))
    components = [dict(c) for c in catalog['components'] if c['id'] in android.COMPONENTS | {'crossdesk'}]
    additions = json.loads((ROOT / 'apps/android/licenses/additional-notices.json').read_text(encoding='utf-8'))
    components += [c for c in additions if c['id'] != 'android-ndk']
    native = Path(os.environ.get('DEVECO_SDK_HOME', '/Applications/DevEco-Studio.app/Contents/sdk')) / 'default/openharmony/native'
    components.append({'id': 'ohos-llvm', 'name': 'HarmonyOS LLVM runtime', 'license': 'Apache-2.0 WITH LLVM-exception',
        'version': 'SDK bundled', 'sourceURL': 'https://gitee.com/openharmony/third_party_llvm-project',
        'documents': [{'title': 'LLVM NOTICE', 'text': (native / 'llvm/NOTICE').read_text(encoding='utf-8')}]})
    revision = git('rev-parse', 'HEAD')
    mini = git('rev-parse', 'HEAD', cwd=ROOT / 'deps/submodules/minirtc')
    repository = os.environ.get('NEXTDESK_SOURCE_URL', '').strip().rstrip('/')
    source_archive = os.environ.get('NEXTDESK_CORRESPONDING_SOURCE_URL', '').strip()
    if source_archive:
        url = urlsplit(source_archive)
        if url.scheme != 'https' or not url.hostname or url.username or any(c.isspace() for c in source_archive):
            raise ValueError('NEXTDESK_CORRESPONDING_SOURCE_URL must be a public HTTPS URL')
    source = f'{repository}/tree/{revision}' if repository else ''
    modified = bool(git('status', '--porcelain', '--untracked-files=normal'))
    mini_modified = bool(git('status', '--porcelain', '--untracked-files=normal', cwd=ROOT / 'deps/submodules/minirtc'))
    fork_notice = (ROOT / 'NEXTDESK-NOTICE.txt').read_text(encoding='utf-8')
    source_location = (f'本构建对应源码 / Corresponding Source for this build: {source_archive}\n'
                       if source_archive else
                       '此构建暂未配置对应源码下载地址。\n'
                       'A Corresponding Source download has not been configured for this build.\n')
    notice = (
        '开源软件权利与对应源码 / Open-source rights and Corresponding Source\n\n'
        'NextDesk 基于 CrossDesk 修改构建。上游项目 / Upstream project: https://github.com/kunkundi/crossdesk\n'
        'Copyright (c) 2026 JUNKUN DI\n\n'
        '您可按随包 GNU GPL 第 3 版复制、研究、修改和再分发 NextDesk。MiniRTC 适用随包 GNU LGPL 第 3 版，'
        '您可依其条款修改 MiniRTC，并用修改版重新链接 NextDesk。适用的许可和版权声明可在「关于 NextDesk → 开源组件」离线查阅。\n\n'
        '对应源码涵盖生成本安装包所用的应用、MiniRTC、所需依赖、实际修改，以及构建、重新链接和安装所需的脚本与说明。'
        '鸿蒙调试安装使用您自己的设备调试签名。源码咨询邮件请注明应用版本和构建所用的基础提交。\n\n'
        'You may copy, study, modify and redistribute NextDesk under the included GNU GPL version 3. '
        'The included GNU LGPL version 3 governs MiniRTC and provides for modifying MiniRTC and relinking NextDesk with the modified library. '
        'Applicable licenses and copyright notices are available offline in About NextDesk → Open-source components.\n\n'
        'Corresponding Source covers the application, MiniRTC, required dependencies, actual modifications, '
        'and the scripts and instructions required to build, relink and install this package. '
        'Use your own device debug signing configuration for HarmonyOS debug installation. Include the app version and base revisions in source enquiries.\n\n'
        f'NextDesk: {revision}\nMiniRTC: {mini}\n'
        '源码联系 / Source contact: drfccv@foxmail.com\n'
        + source_location
    )
    output.mkdir(parents=True, exist_ok=True)
    # The catalog points to individual, hash-checked documents. A second full
    # concatenation was unused and duplicated every bundled license.
    (output / 'THIRD_PARTY_NOTICES.txt').unlink(missing_ok=True)
    shutil.rmtree(output / 'about', ignore_errors=True)
    for filename in ['LICENSE', 'PRIVACY.md']:
        (output / filename).write_bytes((ROOT / filename).read_bytes())
    (output / 'OPEN_SOURCE_NOTICE.txt').write_text(notice, encoding='utf-8', newline='\n')
    for component in components:
        if component['id'] == 'crossdesk':
            component['sourceURL'] = source_archive or (source if not modified else '')
            component['documents'] = [{'title': 'NextDesk — Modification and License Notice', 'text': fork_notice}, {'title': 'LICENSE', 'text': (ROOT / 'LICENSE').read_text(encoding='utf-8')}, {'title': 'Open-source rights', 'text': notice}]
        if component['id'] in {'minirtc', 'inih', 'webrtc'}:
            component.update(version=mini, sourceURL=f'https://github.com/drfccv/nextdesk/tree/{mini}' if not mini_modified else '')
        docs = []
        for index, doc in enumerate(component['documents']):
            asset = f"about/licenses/{component['id']}/{index}.txt"
            target = output / asset
            target.parent.mkdir(parents=True, exist_ok=True)
            content = doc['text'].replace('\r\n', '\n').encode('utf-8')
            target.write_bytes(content)
            docs.append({'title': doc['title'], 'asset': asset, 'sha256': hashlib.sha256(content).hexdigest()})
        component['documents'] = docs
    (output / 'ThirdPartyLicenses.json').write_text(json.dumps({'schemaVersion': 1, 'components': components}, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    documents = []
    for i, (title, path) in enumerate([
        ('鸿蒙构建说明', APP / 'README.md'), ('移动端功能对照', APP / 'MOBILE_PARITY.md'),
        ('原生构建配方', APP / 'native/xmake.lua'), ('构建脚本', APP / 'scripts/build.py'),
        ('MiniRTC 构建配方', ROOT / 'deps/submodules/minirtc/xmake.lua'),
        ('OpenSSL 构建配方', ROOT / 'deps/submodules/minirtc/thirdparty/openssl/xmake.lua')]):
        if not path.exists(): continue
        asset = f'about/build/{i}.txt'; target = output / asset; target.parent.mkdir(parents=True, exist_ok=True); target.write_text(path.read_text(encoding='utf-8'), encoding='utf-8')
        documents.append({'title': title, 'asset': asset})
    (output / 'SourceMetadata.json').write_text(json.dumps({'revision': revision, 'miniRTCRevision': mini, 'sourceURL': source,
        'isModified': modified or mini_modified, 'correspondingSourceURL': source_archive, 'buildDocuments': documents}, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=OUTPUT)
    main(parser.parse_args().output)
