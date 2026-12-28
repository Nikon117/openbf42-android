# SPDX-License-Identifier: GPL-3.0-or-later
"""Build an offline Android client using the SDK, NDK, JDK and Python 3."""
import argparse
import hashlib
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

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


def gameplay_tables():
    # Use single precision at the original sampling boundaries. In particular,
    # the steering curve is rounded to float *before* its six-digit sampling.
    def f32(x):
        return struct.unpack('>f', struct.pack('>f', x))[0]

    def sample(x):
        return f32(float(format(x, '.6g')))

    # Percentile inputs. Steering has fixed endpoints and a sigmoid interior.
    steering = [0.0] + [
        sample(f32(1.02 / (1.0 + math.exp(0.09 * (50 - i))) - 0.01))
        for i in range(1, 100)
    ] + [1.0]
    preparation = [sample((i / 100.0) ** 6) for i in range(101)]
    # Sample the two branches before normalizing by the last value.
    decline = [sample(0.02778 * i if i <= 18 else 1.05 - 10.0 / i) for i in range(101)]
    declining = [v / decline[-1] for v in decline]

    # Recoil weights in hundredths. Return and climb share the negative tail.
    tail = [-1, -3, -5, -7, -10, -13, -16, -20]
    recoil_return = [0, 2, 3, 5, 7, 9, 12, 12, 9, 7, 5, 3, 1] + tail
    recoil_climb = [0] + tail

    # Keep the same canonical fingerprint as the desktop loader. Reject any
    # rounding or layout change before compiling either Android ABI.
    data = struct.pack('>101f101f101f21f9f', *steering, *preparation, *declining,
                       *(v / 100.0 for v in recoil_return + recoil_climb))
    expected = 'f604bb754c2d2799be1e6887d709fe3a801c77681e932058a29fab1b724ce6b1'
    if hashlib.sha256(data).hexdigest() != expected:
        sys.exit('Internal AI and recoil table verification failed.')
    return ',\n'.join('0x%08xU' % value for value in struct.unpack('>333I', data))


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


def choose_package_files(game, apk=None):
    # --base-apk with no value requests the APK picker. A source build
    # passes None and only needs the game directory.
    if game and apk != '':
        return game, Path(apk) if apk else None
    from tkinter import Tk, filedialog
    dialog = Tk()
    dialog.withdraw()
    try:
        if apk == '':
            apk = filedialog.askopenfilename(parent=dialog, title='Select the unsigned OpenBF42 base APK',
                                             filetypes=[('Android package', '*.apk')])
            if not apk:
                sys.exit('Packaging cancelled.')
        if not game:
            game = filedialog.askdirectory(parent=dialog, title='Select the folder containing Movies and Mods',
                                           mustexist=True)
            if not game:
                sys.exit('Packaging cancelled.')
    finally:
        dialog.destroy()
    return Path(game), Path(apk) if apk else None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--game', type=Path, help='Folder containing Movies and Mods for a personal APK')
    parser.add_argument('--abi', choices=ABIS+['both'], default='both')
    parser.add_argument('--jobs', type=int, default=min(os.cpu_count() or 4, 14))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--native-only', action='store_true', help='Build the engine without game files')
    mode.add_argument('--unsigned-base', action='store_true',
                      help='Build the engine with empty game folders and skip APK signing')
    mode.add_argument('--signed-base', action='store_true',
                      help='Sign an empty APK for on-device game file detection')
    mode.add_argument('--base-apk', nargs='?', const='', metavar='APK',
                      help='Package and sign a release APK locally. Pick omitted paths in a dialog.')
    parser.add_argument('--reuse-content', action='store_true',help='Reuse the same local game data for incremental builds')
    args = parser.parse_args()
    empty = args.unsigned_base or args.signed_base
    if args.reuse_content and (empty or args.base_apk is not None):
        parser.error('--reuse-content only applies to local source builds')
    if args.base_apk is not None:
        from package_apk import complete_base
        game, apk = choose_package_files(args.game, args.base_apk)
        complete_base(apk, game)
        return
    game = args.game
    cached = args.reuse_content and (OUT/'content.zip').is_file()
    if not (args.native_only or empty or cached):
        from package_apk import game_files
        if not game and all((ROOT.parent.parent/d).is_dir() for d in ('Movies', 'Mods')):
            game = ROOT.parent.parent
        game, _ = choose_package_files(game)
        game_files(game)  # Fail before compiling if the selected folder is incomplete.
    abis = ABIS if args.abi == 'both' else [args.abi]
    tables = gameplay_tables()
    for abi in abis:
        native(abi, tables, args.jobs)
    if not args.native_only:
        from package_apk import package
        package(game, abis, not args.reuse_content, unsigned_base=empty)
        if args.signed_base:
            from package_apk import sign_local
            sign_local(OUT/'OpenBF42-Android-base-unsigned.apk', OUT/'OpenBF42-Android-base-signed.apk')


if __name__ == '__main__':
    main()


