import argparse
import hashlib
from pathlib import Path
import re
import zipfile


PDN_LIBRARIES = frozenset(f'jni/arm64-v8a/{name}' for name in
                           ('libpdn.so', 'libproot-loader.so', 'libptyjni.so'))


def lightweight(source, target):
    with zipfile.ZipFile(source) as original, zipfile.ZipFile(target, 'w') as output:
        for entry in original.infolist():
            if entry.filename.startswith('jni/') and entry.filename not in PDN_LIBRARIES:
                continue
            output.writestr(entry, original.read(entry.filename))
    with zipfile.ZipFile(target) as archive:
        libraries = {name for name in archive.namelist() if name.startswith('jni/') and not name.endswith('/')}
        if libraries != PDN_LIBRARIES:
            raise ValueError('PDN AAR native library membership mismatch')
        if archive.testzip() is not None:
            raise ValueError('Corrupt PDN AAR')


CHDN_LIBRARIES = {'jni/arm64-v8a/libchdn.so', 'jni/arm64-v8a/libchdnptyjni.so'}


def verify(aar, output, *, chdn=False):
    with zipfile.ZipFile(aar) as archive:
        if len(archive.namelist()) != len(set(archive.namelist())):
            raise ValueError('Duplicate AAR entry')
        if archive.testzip() is not None:
            raise ValueError('Corrupt AAR')
        for name in ('classes.jar', 'AndroidManifest.xml'):
            if not archive.read(name):
                raise ValueError(f'Empty AAR entry: {name}')
        if chdn:
            libraries = {name for name in archive.namelist()
                         if not name.endswith('/') and (name.startswith('jni/') or name.endswith('.so'))}
            if libraries != CHDN_LIBRARIES:
                raise ValueError('CHDN AAR native library membership mismatch')
            rules = archive.read('proguard.txt') if 'proguard.txt' in archive.namelist() else b''
            if not re.search(rb'(?m)^\s*-keepclasseswithmembernames,includedescriptorclasses\s+'
                             rb'class\s+id\.or\.oo\.chdn\.engine\.ChdnPtyNative\s*'
                             rb'\{\s*native\s+<methods>;\s*\}', rules):
                raise ValueError('Missing ChdnPtyNative keep rule')
            binaries = {'libchdn.so': 'chdn'}
            pty = 'libchdnptyjni.so'
        else:
            binaries = {'libpdn.so': 'libpdn.so', 'libproot-loader.so': 'libproot-loader.so'}
            pty = 'libptyjni.so'
        for name, asset in binaries.items():
            if archive.read(f'jni/arm64-v8a/{name}') != (output / asset).read_bytes():
                raise ValueError(f'AAR/native release mismatch: {name}')
        if not archive.read(f'jni/arm64-v8a/{pty}').startswith(b'\x7fELF'):
            raise ValueError('Invalid PTY library')


def package(aar, root, chdn_aar=None):
    version = re.search(r'^#define PDN_VERSION "([0-9.]+)"',
                        (root / 'src/proot/src/cli/proot.h').read_text(), re.M).group(1)
    output = root / 'build/packages'
    names = [f'proot-distro-nolib-v{version}-android-arm64.tar.gz',
             'pdn', 'chdn', 'chroot-distro-nolib', 'proot-loader', 'libpdn.so', 'libproot-loader.so']
    for name in names:
        if not (output / name).is_file():
            raise ValueError(f'Missing release asset: {name}')
    verify(aar, output)
    if chdn_aar is not None:
        verify(chdn_aar, output, chdn=True)
    target = output / f'pdn-engine-{version}.aar'
    lightweight(aar, target)
    names.append(target.name)
    lite = output / f'pdn-engine-lite-{version}.aar'
    lite.write_bytes(target.read_bytes())
    names.append(lite.name)
    if chdn_aar is not None:
        chdn_target = output / f'chdn-engine-{version}.aar'
        chdn_target.write_bytes(chdn_aar.read_bytes())
        names.append(chdn_target.name)
        print(f'Packaged and verified: {chdn_target}')
    (output / 'SHA256SUMS').write_text(''.join(
        f'{hashlib.sha256((output / name).read_bytes()).hexdigest()}  {name}\n'
        for name in names))
    print(f'Packaged and verified: {target}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('aar', type=Path)
    parser.add_argument('--chdn-aar', type=Path)
    args = parser.parse_args()
    package(args.aar, Path(__file__).resolve().parent.parent, args.chdn_aar)
