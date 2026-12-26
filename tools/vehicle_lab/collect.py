# SPDX-License-Identifier: GPL-3.0-or-later
"""Export the active Android vehicle registry for local, reproducible map creation."""
import argparse
from pathlib import Path
import re
import shlex
import subprocess

from catalogue import LEVELS, providers


def run(device, *args, **kw):
    return subprocess.run(['adb', '-s', device, *map(str,args)], check=True, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=600, **kw).stdout


def safe(value):
    if not re.fullmatch(r'[A-Za-z0-9_ .()+-]+',value) or '..' in value:
        raise ValueError('Unexpected identifier: '+value)
    return value


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('game',nargs='+')
    parser.add_argument('--device',required=True,help='Explicit adb emulator serial')
    parser.add_argument('--root',required=True,help='Device QA directory containing Mods')
    parser.add_argument('--probe',required=True,help='Absolute path to component_test in the emulator')
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--mods',type=Path,default=Path(__file__).resolve().parents[3]/'Mods')
    args=parser.parse_args()
    if not re.fullmatch(r'emulator-\d+',args.device):
        raise ValueError('Use an isolated Android emulator with a QA copy of the input archives')
    for path in (args.root,args.probe):
        if not path.startswith('/data/local/tmp/') or '..' in path:
            raise ValueError('Use a diagnostic directory inside /data/local/tmp')
    probe=shlex.quote(args.probe)
    root=shlex.quote(args.root)
    directory=args.output
    projected=directory/'projected'
    if projected.exists():
        raise FileExistsError('Use a fresh output path to avoid mixing archive revisions')
    projected.mkdir(parents=True)
    cache=run(args.device,'shell','mktemp -d /data/local/tmp/ob42-collect.XXXXXXXX').decode().strip()
    if not re.fullmatch('/data/local/tmp/ob42-collect[.][a-zA-Z0-9]+',cache):
        raise ValueError('Could not allocate probe directory')

    def capture(game, level, options):
        command=f'{options} {probe} {root} {shlex.quote(game)} {shlex.quote(level)}'
        try:
            data=run(args.device,'shell',command)
        except subprocess.CalledProcessError as error:
            print(error.stdout.decode('utf8','replace')[-1000:])
            raise
        result=data.replace(b'\r',b'')
        if re.search(rb'^(?:GRAPH_ERROR|BELT_ERROR|FAIL) ',result,re.M):
            raise ValueError(f'Declaration or binding failed in {game}/{level}')
        return result

    def store(data,game,name):
        stem='projected-'+game+'-'+name+'-cq'
        (projected/(stem+'.log')).write_bytes(data)
        for suffix in ['nodes','tsv']:
            run(args.device,'pull',cache+'/'+suffix,projected/(stem+'.'+suffix))

    try:
        for game in args.game:
            safe(game)
            listing=capture(game,'list','OB42_MAP_LIST=1').decode('utf8','strict')
            levels=[safe(line[6:]) for line in listing.splitlines()
                    if line.startswith('LEVEL ') and not line[6:].lower().startswith('test_')]
            if not levels:
                raise ValueError(f'No base map found for {game}')
            stack=providers(args.mods,game)
            if not all(any((base/LEVELS/(key+'.rfa')).exists() for base in stack) for key in levels):
                raise ValueError(f'Mounted map set differs from the local archives in {game}')
            flags=(f'OB42_PARK_PROJECT={cache}/tsv OB42_RENDER_BINDINGS={cache}/nodes '
                   'OB42_PARK_SAMPLES=1 OB42_VALIDATE_VIEWS=1 OB42_BELT_SCAN=1')
            basis=[]
            for number,level in enumerate(levels,1):
                for side in ('conquest','single'):
                    folder=directory/side
                    folder.mkdir(exist_ok=True)
                    opts=flags+' OB42_MAP_CHECK=1 OB42_LEVEL_AUDIT=1'
                    if side=='conquest':
                        opts+=' OB42_CONQUEST_ONLY=1'
                    data=capture(game,level,opts)
                    (folder/f'{side}-{game}-{level}-probe.log').write_bytes(data)
                    if side=='conquest' and b'NO_VEHICLE_MODE' not in data:
                        if re.search(rb'^GRAPH ',data,re.M):
                            store(data,game,level)
                        else:
                            basis.append(level)
                print(f'{game}  {number}/{len(levels)}  {level}',flush=True)
            if not basis:
                raise ValueError('No unmodified base catalogue available for '+game)
            first=min(basis,key=lambda level:(level.lower()!='bocage',level.lower()))
            data=capture(game,first,flags+' OB42_CONQUEST_ONLY=1 OB42_INCLUDE_GLOBALS=1 '
                         'OB42_GRAPH_RANGE=0 OB42_GRAPH_COUNT=99999')
            if b'GRAPHS ' not in data:
                raise ValueError('Missing global catalogue for '+game)
            store(data,game,first)
    finally:
        # Remove only the two diagnostic files in our own mktemp directory.
        run(args.device,'shell',f'rm -f {cache}/tsv {cache}/nodes && rmdir {cache}')


if __name__=='__main__':
    main()
