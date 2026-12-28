# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import zipfile
from build import ROOT, OUT, TOOLS, NDK, PLATFORM, run


def media(src, dest):
    dest.mkdir(parents=True, exist_ok=True)
    ffmpeg = shutil.which('ffmpeg')
    if not ffmpeg:
        try:
            from imageio_ffmpeg import get_ffmpeg_exe
        except ModuleNotFoundError:
            sys.exit('Install FFmpeg or run python -m pip install imageio-ffmpeg.')
        ffmpeg = get_ffmpeg_exe()

    def convert(name, target, *options):
        f = dest / target
        if f.is_file() and f.stat().st_mtime > name.stat().st_mtime:
            return
        run(ffmpeg, '-loglevel', 'error', '-y', '-i', name, *options, f)

    convert(src/'Mods/bf1942/Movies/background.bik', 'background.yuv',
            '-an', '-s', '320x180', '-r', '25', '-pix_fmt', 'yuv420p', '-f', 'rawvideo')
    convert(src/'Movies/Intro.bik', 'intro.mp4', '-c:v', 'libx264', '-preset', 'fast',
            '-pix_fmt', 'yuv420p', '-crf', '19', '-c:a', 'aac', '-b:a', '160k')
    for path in (src/'Mods/bf1942/Music').glob('*.bik'):
        convert(path, path.stem.lower()+'.m4a', '-vn', '-c:a', 'aac', '-b:a', '160k')


def find_keytool():
    home = os.environ.get('JAVA_HOME')
    if home and (Path(home)/'bin/keytool.exe').is_file():
        return Path(home)/'bin/keytool.exe'
    tool = shutil.which('keytool')
    if tool:
        return tool
    # Oracle's Windows launcher can expose java and javac without keytool.
    if shutil.which('java'):
        settings = subprocess.run(['java', '-XshowSettings:properties', '-version'],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  text=True, errors='replace')
        for line in settings.stdout.splitlines():
            name, _, value = line.partition('=')
            if name.strip() == 'java.home':
                tool = Path(value.strip())/'bin/keytool.exe'
                if tool.is_file():
                    return tool
    sys.exit('Cannot find keytool. Set JAVA_HOME to your JDK 17 or 21 installation folder.')


def game_files(game):
    mod = game / 'Mods/bf1942'
    files = [mod/'init.con', mod/'lexiconAll.dat', mod/'Settings/VideoDefault.con']
    settings = [mod/'Settings'/p for p in ('ServerSettings.con', 'Default.con', 'GeneralOptions.con', 'Sound.con')]
    required = [game/'Movies/Intro.bik', mod/'Movies/background.bik', *files, *settings]
    missing = [p.relative_to(game).as_posix() for p in required if not p.is_file()]
    archives = sorted((mod/'Archives').rglob('*.rfa'))
    if not archives:
        missing.append('Mods/bf1942/Archives/*.rfa')
    if missing:
        sys.exit('Select the folder containing Movies and Mods. Missing files in ' + str(game)
                 + '\n  ' + '\n  '.join(missing))
    files += archives
    for folder in ('Default', 'Profiles/Default'):
        files += sorted((mod/'Settings'/folder).rglob('*.con'))
    return files + settings


def content(game, bundle=None):
    # Only data needed by the original menus and local matches. Do not copy
    # Windows binaries, keys, writable player profiles or server passwords.
    game = game.resolve()
    files = game_files(game)
    converted = OUT/'media'
    media(game, converted)
    bundle = bundle or OUT/'content.zip'
    index = []
    with zipfile.ZipFile(bundle,'w',compression=zipfile.ZIP_STORED) as z:
        for f in files+sorted(converted.glob('*')):
            path = ('Media/'+f.name) if f.parent==converted else f.relative_to(game).as_posix()
            name = 'assets/Game/'+path
            if f.suffix.lower()=='.con':
                data = f.read_bytes()
                data = re.sub(rb'(?im)^game\.(server\w*password|serverip|setserverwelcomemessage)\s[^\r\n]*', b'', data)
                data = re.sub(rb'(?im)^PlayerName=[^\r\n]*', b'PlayerName=Player', data)
                z.writestr(name,data)
            else:
                z.write(f, name, compress_type=zipfile.ZIP_DEFLATED if f.suffix=='.yuv' else zipfile.ZIP_STORED, compresslevel=1)
            info = z.getinfo(name)
            index.append(f'{info.CRC} {info.file_size} {path}\n')
        z.writestr('assets/index.txt',''.join(index))
    print('Prepared',len(index),'local game files')


def add_runtime(z, abis):
    # Build a resource table with the upstream project's icon.
    res = OUT/'res'
    (res/'drawable-nodpi').mkdir(parents=True,exist_ok=True)
    shutil.copyfile(ROOT.parent/'resources/OpenBF42.png',res/'drawable-nodpi/icon.png')
    run(TOOLS/'aapt2.exe','compile','--dir',res,'-o',OUT/'res.zip')
    run(TOOLS/'aapt2.exe','link','-I',PLATFORM,'--manifest',ROOT/'AndroidManifest.xml',
        '-o',OUT/'resources.apk',OUT/'res.zip')
    classes = OUT/'classes'
    classes.mkdir(exist_ok=True)
    for old in (classes/'org/openbf42/mobile').glob('*.class'):
        old.unlink()
    run('javac','-encoding','UTF-8','--release','11','-cp',PLATFORM,'-d',classes,*sorted(ROOT.glob('*.java')))
    run('java','-cp',TOOLS/'lib/d8.jar','com.android.tools.r8.D8','--min-api','26',
        '--lib',PLATFORM,'--output',OUT,*sorted(classes.rglob('*.class')))
    with zipfile.ZipFile(OUT/'resources.apk') as r:
        for name in r.namelist():
            z.writestr(name,r.read(name))
    z.write(OUT/'classes.dex','classes.dex')
    strip = NDK/'toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe'
    for abi in abis:
        for lib in ['libopenbf42.so','libopenbf42_fhsw.so']:
            dest = OUT/abi/('stripped-'+lib)
            run(strip,'--strip-unneeded','-o',dest,OUT/abi/lib)
            z.write(dest,'lib/'+abi+'/'+lib,compress_type=zipfile.ZIP_DEFLATED,compresslevel=1)
    for file in ['LICENSE','THIRD_PARTY.md']:
        z.write(ROOT.parent/file,'assets/'+file)
    for file in ['COPYING.LGPLv2.1','NOTICE.txt']:
        z.write(ROOT.parent/'vendor/front_movie'/file,'assets/FFmpeg/'+file)
    z.write(ROOT/'build_bink.sh','assets/FFmpeg/build_bink.sh')


def add_training(z):
    # Optional locally generated parks have their own manifest. Reusing
    # the stock content cache never brings back parks from an older build.
    training = []
    for path in sorted((OUT/'Training').glob('*/Archives/bf1942/levels/*.rfa')):
        relative = path.relative_to(OUT).as_posix()
        name = 'assets/Game/'+relative
        z.write(path,name,compress_type=zipfile.ZIP_DEFLATED,compresslevel=6)
        info = z.getinfo(name)
        training.append(f'{info.CRC} {info.file_size} {relative}\n')
    z.writestr('assets/training.txt',''.join(training))


def empty_game(z):
    # Use explicit ZIP directories so they survive extraction without marker files.
    folders = set()
    for leaf in ('Media', 'Movies', 'Mods/bf1942/Archives/bf1942/levels', 'Training',
                 'Mods/bf1942/Settings/Default/Controls',
                 'Mods/bf1942/Settings/Profiles/Default/Controls'):
        directory = PurePosixPath(leaf)
        folders.update([directory, *directory.parents])
    for directory in sorted(folders):
        z.writestr(str(PurePosixPath('assets/Game')/directory)+'/', b'')
    z.writestr('assets/index.txt', b'')
    z.writestr('assets/training.txt', b'')


def align(unsigned, destination):
    run(TOOLS/'zipalign.exe','-f','-P','16','4',unsigned,destination)


def package(game, abis, refresh, unsigned_base=False):
    OUT.mkdir(exist_ok=True, parents=True)
    if unsigned_base:
        # This path must never read content.zip, converted media, parks or a keystore.
        unsigned = OUT/'base-unaligned.apk'
        with zipfile.ZipFile(unsigned, 'w') as z:
            empty_game(z)
            add_runtime(z, abis)
        apk = OUT/'OpenBF42-Android-base-unsigned.apk'
        align(unsigned, apk)
        print(apk, apk.stat().st_size, 'bytes')
        return
    if refresh or not (OUT/'content.zip').exists():
        content(game)
    unsigned = OUT/'unsigned.apk'
    shutil.copyfile(OUT/'content.zip', unsigned)
    with zipfile.ZipFile(unsigned, 'a') as z:
        add_training(z)
        add_runtime(z, abis)
    sign_local(unsigned)


def complete_base(base, game):
    if not base.is_file() or not zipfile.is_zipfile(base):
        sys.exit('Select the unsigned OpenBF42 base APK from GitHub Releases.')
    if not (TOOLS/'zipalign.exe').is_file() or not (TOOLS/'lib/apksigner.jar').is_file():
        sys.exit('Install Android SDK Build Tools 35.0.0 and set ANDROID_HOME to your Android SDK folder.')
    if not shutil.which('java'):
        sys.exit('Install JDK 17 or 21 and add its bin folder to PATH.')
    OUT.mkdir(exist_ok=True, parents=True)
    unsigned = OUT/'personal-unaligned.apk'
    if base.resolve() in {p.resolve() for p in (unsigned, OUT/'aligned.apk', OUT/'OpenBF42-Android.apk')}:
        sys.exit('Move the input APK outside the local build outputs.')
    with zipfile.ZipFile(base) as source:
        names = set(source.namelist())
        indexes = {'assets/index.txt', 'assets/training.txt'}
        required = indexes | {'AndroidManifest.xml', 'classes.dex', 'resources.arsc', 'assets/Game/'}
        if (not required <= names or len(names) != len(source.infolist())
                or not any(n.startswith('lib/') and n.endswith('/libopenbf42.so') for n in names)
                or any(source.getinfo(n).file_size for n in indexes)
                or any(n.startswith('META-INF/') or (n.startswith('assets/Game/') and not n.endswith('/'))
                       for n in names)):
            sys.exit('Use the original unsigned OpenBF42 base APK.')
        content(game, unsigned)
        with zipfile.ZipFile(unsigned, 'a') as z:
            add_training(z)
            for entry in source.infolist():
                if not entry.is_dir() and entry.filename not in indexes:
                    z.writestr(entry, source.read(entry))
    sign_local(unsigned)


def sign_local(unsigned, apk=None):
    aligned = OUT/'aligned.apk'
    align(unsigned, aligned)
    keystore = Path.home()/'.android/debug.keystore'
    if not keystore.is_file():
        keystore.parent.mkdir(exist_ok=True)
        run(find_keytool(),'-genkeypair','-keystore',keystore,'-storepass','android','-alias','androiddebugkey',
            '-keypass','android','-dname','CN=Android Debug','-keyalg','RSA','-validity','10000')
    apk = apk or OUT / 'OpenBF42-Android.apk'
    signer = ['java','-jar',TOOLS/'lib/apksigner.jar']
    run(*signer,'sign','--ks',keystore,'--ks-key-alias','androiddebugkey',
        '--ks-pass','pass:android','--key-pass','pass:android','--v4-signing-enabled','false','--out',apk,aligned)
    run(*signer,'verify','--verbose',apk)
    print(apk, apk.stat().st_size, 'bytes')


if __name__ == '__main__':
    OUT.mkdir(exist_ok=True,parents=True)
    content(ROOT.parent.parent)
