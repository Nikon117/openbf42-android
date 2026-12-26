# SPDX-License-Identifier: GPL-3.0-or-later
"""Combine device readbacks and the park builder's inventory in one offline catalogue."""
from pathlib import Path
import argparse
import base64
import json
import re
import shutil
import subprocess
import tempfile
import struct

from archives import Archive


def url(data):
    if data[:4] != b'RIFF' or data[8:12] != b'WEBP':
        raise ValueError("Missing WebP data")
    return 'data:image/webp;base64,'+base64.b64encode(data).decode('ascii')


def build(directory, pictures, output, games, encoder):
    view=Path(__file__).with_name('guide.html').read_text('utf-8')
    rows=[]
    charts={}
    flags=getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    with tempfile.TemporaryDirectory(dir=pictures) as work:
        for game in games:
            plans=json.loads((directory/'inventory'/(game+'.json')).read_text('utf8'))
            for name,items in plans.items():
                code=game+'/'+name
                map_file=directory/'Training'/game/'Archives/bf1942/levels'/(name+'.rfa')
                a=Archive(map_file)
                key='bf1942/levels/'+name.lower()+'/textures/ingamemap.dds'
                source=Path(work)/'chart.dds'
                source.write_bytes(a.read(key))
                common=[encoder,'-y','-loglevel','error','-threads','2']
                chart=subprocess.run(common+['-i',str(source),'-vf','scale=384:384','-frames:v','1','-c:v','libwebp',
                                            '-q:v','80','-f','webp','pipe:1'],stdout=subprocess.PIPE,
                                     check=True,creationflags=flags)
                charts[code]=url(chart.stdout)
                root=pictures/('image-'+game+'-'+name)
                with tempfile.TemporaryDirectory(dir=work) as album:
                    # Use a single, bounded encoder process per RFA. The
                    # image stream is rendered by vehicle_test inside Android.
                    proc=subprocess.Popen(common+['-f','image2pipe','-c:v','bmp','-framerate','1','-i','pipe:0',
                        '-vf','scale=768:432:flags=lanczos','-c:v','libwebp','-q:v','80','-compression_level','4',
                        '-threads','2','-f','image2',str(Path(album)/'%04d.webp')],stdin=subprocess.PIPE,creationflags=flags)
                    try:
                        for item in items:
                            if not re.fullmatch('[A-Z][0-9]{3}',item['id']):
                                raise ValueError(item['id'])
                            frame=(root/(item['id']+'.bmp')).read_bytes()
                            if not frame.startswith(b'BM') or len(frame)!=struct.unpack_from('<I',frame,2)[0]:
                                raise ValueError('Invalid screenshot '+item['id'])
                            proc.stdin.write(frame)
                        proc.stdin.close()
                        if proc.wait(timeout=180)!=0:
                            raise RuntimeError('Preview conversion failed')
                    finally:
                        if proc.poll() is None:
                            proc.terminate()
                            proc.wait(timeout=30)
                    if len(list(Path(album).glob('*.webp')))!=len(items):
                        raise ValueError('Preview count mismatch '+code)
                    for number,item in enumerate(items,1):
                        frame=(Path(album)/f'{number:04d}.webp').read_bytes()
                        rows.append(dict(g=game,m=name,id=item['id'],name=item['label'],s=item['map'],
                            path=item['source'],x=item['x'],y=item['y'],z=item['z'],parts=item['nodes'],
                            air=item.get('air_start',False),img=url(frame)))
                    print(code,len(items),len(rows),flush=True)
    js=lambda obj:json.dumps(obj,ensure_ascii=False,separators=(',',':')).replace('<',r'\u003c')
    output.parent.mkdir(parents=True,exist_ok=True)
    view=view.replace('__CHARTS__',js(charts)).replace('__RECORDS__',js(rows))
    output.write_text(view,encoding='utf8',newline='\n')
    print(output,len(rows),len(charts),output.stat().st_size)


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('directory', type=Path)
    parser.add_argument('pictures', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('games',nargs='+')
    parser.add_argument('--ffmpeg',default=shutil.which('ffmpeg'))
    args=parser.parse_args()
    if not args.ffmpeg:
        from imageio_ffmpeg import get_ffmpeg_exe
        args.ffmpeg=get_ffmpeg_exe()
    build(args.directory,args.pictures,args.output,args.games,args.ffmpeg)
