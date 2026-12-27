# SPDX-License-Identifier: GPL-3.0-or-later
"""Build an offline Android client using the SDK, NDK, JDK and Python 3."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parent
OUT = ROOT.parent / 'build/android'
SDK = Path(os.getenv('ANDROID_HOME') or os.getenv('ANDROID_SDK_ROOT')
           or Path.home()/'AppData/Local/Android/Sdk')
NDK = Path(os.getenv('ANDROID_NDK_HOME', SDK / 'ndk/27.2.12479018'))
CMAKE = SDK / 'cmake/3.22.1/bin'
TOOLS = SDK / 'build-tools/35.0.0'
PLATFORM = SDK / 'platforms/android-35/android.jar'
ABIS = ['arm64-v8a', 'x86_64']


def run(*args, **kwargs):
    subprocess.run([str(a) for a in args], check=True, **kwargs)


def codec_environment(cache, shell, abi):
    # Keep build-host utilities local to the MSYS subprocess. An older
    # checkout may have its own GNU Make in the codec cache.
    env = os.environ.copy()
    bins = [cache/'usr/bin', shell.parent]
    if env.get('OPENBF42_MSYS_BIN'):
        bins.append(Path(env['OPENBF42_MSYS_BIN']).resolve())
    paths = [str(folder) for folder in bins if folder.is_dir()] + [env.get('PATH', '')]
    need = ['make', 'tar', 'awk', 'sed']
    if not (cache/abi/'ffbuild/config.mak').is_file():
        # FFmpeg's cp_if_changed uses cmp. Git for Windows also ships
        # diffutils; use it only if the configured environment lacks cmp.
        need.append('cmp')
        if not shutil.which('cmp', path=os.pathsep.join(paths)):
            git = shutil.which('git')
            roots = [Path(env.get('ProgramFiles', 'C:/Program Files'))/'Git']
            if git:
                roots.insert(0, Path(git).resolve().parent.parent)
            for root in roots:
                if (root/'usr/bin/cmp.exe').is_file():
                    paths.append(str(root/'usr/bin'))
                    break
    env['PATH'] = os.pathsep.join(paths)
    missing = [name for name in need if not shutil.which(name, path=env['PATH'])]
    if missing:
        sys.exit('Missing MSYS2 build tools (' + ', '.join(missing) + '). '
                 'Run pacman -S --needed make diffutils tar gawk sed in MSYS2 '
                 'or set OPENBF42_MSYS_BIN to the directory with the missing tools.')
    return env


def bink(abi, jobs):
    cache = OUT / 'codecs'
    cache.mkdir(parents=True, exist_ok=True)
    name = 'ffmpeg-7.1.5.tar.xz'
    source = cache / name
    digest = 'de668509caf9e35e3cd162473441fdb29538c6d96ed080292b3cf9e6fc5d558f'
    if not source.exists():
        local = Path(os.getenv('OPENBF42_FFMPEG_SOURCE', ROOT / name))
        if local.is_file():
            shutil.copyfile(local, source)
        else:
            temp = cache / (name + '.part')
            run('curl.exe', '-fL', '--retry', '2', '--proto', '=https',
                'https://ffmpeg.org/releases/'+name, '-o', temp)
            temp.replace(source)
    if hashlib.sha256(source.read_bytes()).hexdigest() != digest:
        sys.exit('Invalid FFmpeg source checksum: ' + str(source))
    shell = Path(os.environ.get('MSYS2_ROOT', 'C:/msys64')) / 'usr/bin/bash.exe'
    if not shell.is_file():
        sys.exit('MSYS2 with make is required to build the Bink decoders. Set MSYS2_ROOT.')
    toolchain = NDK / 'toolchains/llvm/prebuilt/windows-x86_64/bin'
    run(shell, '../../../android/build_bink.sh', abi, toolchain, jobs, cwd=cache,
        env=codec_environment(cache, shell, abi))


def read_curve(data, pos):
    # This mirrors x86Curve in src/retail_ai_curves.cpp. Only table data
    # matching the engine's SHA-256 fingerprint is accepted.
    result = []
    for i in range(101):
        if data[pos] == 0xa1:
            pos += 5
        elif data[pos:pos+2] in [b'\x8b\x0d', b'\x8b\x15']:
            pos += 6
        if data[pos:pos+2] == b'\x83\xc4':
            pos += 3
        if data[pos] != 0xc7 or data[pos+1] & 63 > 2 or data[pos+1] >= 192:
            raise ValueError()
        count = (0, 1, 4)[data[pos+1] >> 6]
        pos += 2
        if int.from_bytes(data[pos:pos+count], 'little') != 4*i:
            raise ValueError()
        pos += count
        result.append(struct.unpack_from('<I', data, pos)[0])
        pos += 4
    return result


def verified_tables(game):
    for name in ['BF1942.exe', 'BF1942.org', 'BF1942_w32ded.exe']:
        path = game / name
        if not path.is_file():
            continue
        data = path.read_bytes()
        for start, off in [(0x3a0e4f, 0x5581e8), (0x3a0c2f, 0x5581e8),
                           (0x269bff, 0x3377e8), (0x269adf, 0x3377e8)]:
            try:
                words = sum((read_curve(data, start - delta) for delta in (0, 0x670, 0xcc0)), [])
                words.extend(struct.unpack_from('<30I', data, off))
            except (ValueError, IndexError, struct.error):
                continue
            if hashlib.sha256(struct.pack('>333I', *words)).hexdigest() == 'f604bb754c2d2799be1e6887d709fe3a801c77681e932058a29fab1b724ce6b1':
                print('Verified game tables from', path, flush=True)
                return ',\n'.join('0x%08xU' % word for word in words)
    sys.exit('A supported BF1942 executable is needed to verify the gameplay tables.')


def native(abi, tables, jobs):
    bink(abi, jobs)
    dest = OUT / abi
    dest.mkdir(parents=True, exist_ok=True)
    header = dest / 'retail_words.inc'
    if not header.exists() or header.read_text() != tables:
        header.write_text(tables)
    run(CMAKE/'cmake.exe', '-S', ROOT, '-B', dest, '-G', 'Ninja',
        '-DCMAKE_MAKE_PROGRAM=' + (CMAKE/'ninja.exe').as_posix(),
        '-DCMAKE_TOOLCHAIN_FILE=' + (NDK/'build/cmake/android.toolchain.cmake').as_posix(),
        '-DANDROID_ABI=' + abi, '-DANDROID_PLATFORM=android-26',
        '-DANDROID_STL=c++_static', '-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG')
    run(CMAKE/'ninja.exe', '-C', dest, '-j', jobs, '-k', '12', 'openbf42')


def choose_base_files(apk, game):
    if apk and game:
        return Path(apk), game
    from tkinter import Tk, filedialog
    dialog = Tk()
    dialog.withdraw()
    try:
        if not apk:
            apk = filedialog.askopenfilename(parent=dialog, title='Select the unsigned OpenBF42 base APK',
                                             filetypes=[('Android package', '*.apk')])
        if apk and not game:
            game = filedialog.askdirectory(parent=dialog, title='Select your Battlefield 1942 installation folder',
                                           mustexist=True)
    finally:
        dialog.destroy()
    if not apk or not game:
        sys.exit('Packaging cancelled.')
    return Path(apk), Path(game)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--game', type=Path)
    parser.add_argument('--abi', choices=ABIS+['both'], default='both')
    parser.add_argument('--jobs', type=int, default=min(os.cpu_count() or 4, 14))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--native-only', action='store_true')
    mode.add_argument('--unsigned-base', action='store_true',
                      help='Build the engine with empty game folders and skip APK signing')
    mode.add_argument('--base-apk', nargs='?', const='', metavar='APK',
                      help='Package and sign a release APK locally. Pick omitted paths in a dialog.')
    parser.add_argument('--reuse-content', action='store_true',help='Reuse the same local game data for incremental builds')
    args = parser.parse_args()
    if args.reuse_content and (args.unsigned_base or args.base_apk is not None):
        parser.error('--reuse-content only applies to local source builds')
    if args.base_apk is not None:
        from package_apk import complete_base
        apk, game = choose_base_files(args.base_apk, args.game)
        complete_base(apk, game)
        return
    abis = ABIS if args.abi == 'both' else [args.abi]
    game = args.game or ROOT.parent.parent
    tables = verified_tables(game)
    for abi in abis:
        native(abi, tables, args.jobs)
    if not args.native_only:
        from package_apk import package
        package(game, abis, not args.reuse_content, unsigned_base=args.unsigned_base)


if __name__ == '__main__':
    main()


