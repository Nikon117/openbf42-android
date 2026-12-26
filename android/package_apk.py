# SPDX-License-Identifier: GPL-3.0-or-later
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import zipfile
from build import ROOT, OUT, TOOLS, NDK, PLATFORM, run


def media(src, dest):
    dest.mkdir(parents=True, exist_ok=True)
    ffmpeg = shutil.which('ffmpeg')
    if not ffmpeg:
        from imageio_ffmpeg import get_ffmpeg_exe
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


def content(game):
    # Only data needed by the original menus and local matches. Do not copy
    # Windows binaries, keys, writable player profiles or server passwords.
    game = game.resolve()
    converted = OUT/'media'
    media(game, converted)
    mod = game / 'Mods/bf1942'
    files = [mod/'init.con', mod/'lexiconAll.dat', mod/'Settings/VideoDefault.con']
    files += sorted((mod/'Archives').rglob('*.rfa'))
    for root in ('Default', 'Profiles/Default'):
        files += sorted((mod/'Settings'/root).rglob('*.con'))
    files += [mod/'Settings'/p for p in ['ServerSettings.con','Default.con','GeneralOptions.con','Sound.con']]
    bundle = OUT/'content.zip'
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


def package(game, abis, refresh):
    OUT.mkdir(exist_ok=True,parents=True)
    if refresh or not (OUT/'content.zip').exists():
        content(game)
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
    unsigned = OUT/'unsigned.apk'
    shutil.copyfile(OUT/'content.zip',unsigned)
    strip = NDK/'toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe'
    with zipfile.ZipFile(unsigned,'a') as z:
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
        with zipfile.ZipFile(OUT/'resources.apk') as r:
            for name in r.namelist():
                z.writestr(name,r.read(name))
        z.write(OUT/'classes.dex','classes.dex')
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
    aligned = OUT/'aligned.apk'
    run(TOOLS/'zipalign.exe','-f','-P','16','4',unsigned,aligned)
    keystore = Path.home()/'.android/debug.keystore'
    if not keystore.is_file():
        keystore.parent.mkdir(exist_ok=True)
        jdk = os.environ.get('JAVA_HOME')
        keytool = Path(jdk)/'bin/keytool.exe' if jdk else 'keytool'
        run(keytool,'-genkeypair','-keystore',keystore,'-storepass','android','-alias','androiddebugkey',
            '-keypass','android','-dname','CN=Android Debug','-keyalg','RSA','-validity','10000')
    apk = OUT / 'OpenBF42-Android.apk'
    signer = ['java','-jar',TOOLS/'lib/apksigner.jar']
    run(*signer,'sign','--ks',keystore,'--ks-key-alias','androiddebugkey',
        '--ks-pass','pass:android','--key-pass','pass:android','--v4-signing-enabled','false','--out',apk,aligned)
    run(*signer,'verify','--verbose',apk)
    print(apk, apk.stat().st_size, 'bytes')


if __name__ == '__main__':
    OUT.mkdir(exist_ok=True,parents=True)
    content(ROOT.parent.parent)
