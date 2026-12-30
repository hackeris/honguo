#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build our small arm64 macOS application for the DMG integration test."""
import argparse
import os
from pathlib import Path
import plistlib
import subprocess

HERE = Path(__file__).resolve().parent
APP = HERE.parents[3]
PORT = HERE.parents[1]
SDK = Path(os.environ.get('DEVECO_SDK_HOME', '/apps/harmony/sdk'))
LLVM = Path(os.environ.get('OHOS_SDK_NATIVE', SDK / 'default/openharmony/native')) / 'llvm/bin'
OUT = APP / '.generated/idroid/build/guest-appkit'

# Link-time declarations only. Resolve all implementations from the
# installed macOS system at launch. No Apple SDK or host framework needed.
SYMBOLS = {
    '/usr/lib/libSystem.B.dylib': ['dyld_stub_binder', '___stack_chk_fail', '___stack_chk_guard'],
    '/usr/lib/libobjc.A.dylib': [
        '__objc_empty_cache', '_objc_alloc', '_objc_alloc_init', '_objc_autoreleasePoolPop',
        '_objc_autoreleasePoolPush', '_objc_msgSend', '_objc_release',
        '_objc_retainAutoreleasedReturnValue', '_objc_storeStrong', '_objc_unsafeClaimAutoreleasedReturnValue'],
    '/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation': [
        '_OBJC_CLASS_$_NSObject', '_OBJC_METACLASS_$_NSObject', '_OBJC_CLASS_$_NSString'],
    '/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation': [
        '___CFConstantStringClassReference'],
    '/System/Library/Frameworks/AppKit.framework/Versions/C/AppKit': [
        '_OBJC_CLASS_$_NSApplication', '_OBJC_CLASS_$_NSWindow', '_OBJC_CLASS_$_NSAlert',
        '_OBJC_CLASS_$_NSButton', '_OBJC_CLASS_$_NSTextField'],
}


def build(custom_class, literal_strings):
    OUT.mkdir(parents=True, exist_ok=True)
    stubs = []
    for library, names in SYMBOLS.items():
        stub = OUT / (Path(library).name + '.tbd')
        stub.write_text(f"""--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos ]
install-name: '{library}'
exports:
  - targets: [ arm64-macos ]
    symbols: [ {', '.join(names)} ]
...
""", encoding='ascii')
        stubs.append(stub)
    obj = OUT / 'Counter.o'
    flags = ['-DHG_CUSTOM_CLASS'] if custom_class else []
    if literal_strings:
        flags.append('-DHG_LITERAL_STRINGS')
    subprocess.run([LLVM / 'clang', *flags, '-target', 'arm64-apple-macos11', '-fobjc-arc', '-ffreestanding',
                    '-Os', '-Wall', '-Wextra', '-Werror', '-c', HERE / 'Counter.m', '-o', obj], check=True)
    subprocess.run([LLVM / 'ld64.lld', '-arch', 'arm64', '-platform_version', 'macos', '11.0', '11.0',
                    '-adhoc_codesign', '-o', OUT / 'HGCT', obj, *stubs], check=True)
    info = dict(CFBundleExecutable='HGCT', CFBundleName='HGCT', CFBundlePackageType='APPL',
                CFBundleIdentifier='app.hackeris.honguo.counter', CFBundleShortVersionString='1.0',
                CFBundleVersion='1', LSMinimumSystemVersion='11.0', NSHighResolutionCapable=True)
    (OUT / 'Info.plist').write_bytes(plistlib.dumps(info))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--custom-class', action='store_true', help='include an application-defined NSObject subclass')
    parser.add_argument('--literal-strings', action='store_true', help='use ordinary arm64 Objective-C string constants')
    options = parser.parse_args()
    build(**vars(options))
    source = subprocess.check_output(['python3', PORT / 'upstream.py', 'resolve'], text=True).strip()
    subprocess.run(['bash', PORT / 'build-installer.sh', source, '--test'], check=True,
                   env={**os.environ, 'HONGUO_TEST_APPKIT_DIR': str(OUT),
                        'HG_LITERAL_STRINGS': str(int(options.literal_strings)),
                        'HG_CUSTOM_CLASS': str(int(options.custom_class))})
    print(OUT / 'HGCT.dmg')
