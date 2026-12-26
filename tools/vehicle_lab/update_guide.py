#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Add paged maps to an existing self-contained Vehicle-Guide.html."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

from archives import Archive
from catalogue import LEVELS
from guide import url
from park_album import records


def load_guide(file):
    markup = Path(file).read_text('utf8')
    start = markup.index('const DATA=')+len('const DATA=')
    split = markup.index(';\nconst CHARTS=', start)
    end = markup.index(';\nconst el=', split)
    return json.loads(markup[start:split]), json.loads(markup[split+len(';\nconst CHARTS='):end])


def overview(archive, section, batch, ffmpeg):
    directory = f'bf1942/levels/{section.lower()}/'
    prefix = f'openbf42/pages/{batch}/' if batch else ''
    path = directory+prefix+'textures/ingamemap.dds'
    if path not in archive.files:
        path = directory+'textures/ingamemap.dds'
    with tempfile.TemporaryDirectory(prefix='openbf42-map-') as tmp:
        source = Path(tmp)/'map.dds'
        source.write_bytes(archive.read(path))
        args = [ffmpeg,'-nostdin','-loglevel','error','-threads','2','-i',str(source),
                '-vf','scale=384:384','-frames:v','1','-c:v','libwebp','-q:v','82',
                '-f','webp','pipe:1']
        return url(subprocess.run(args,stdout=subprocess.PIPE,check=True,
                                  creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0)).stdout)


def photos(files, ffmpeg):
    with tempfile.TemporaryDirectory(prefix='openbf42-plates-') as tmp:
        dest = Path(tmp)
        args = [ffmpeg,'-nostdin','-loglevel','error','-y','-threads','2',
                '-f','image2pipe','-c:v','bmp','-framerate','1','-i','pipe:0',
                '-vf','scale=768:432:flags=lanczos','-c:v','libwebp','-q:v','80',
                '-compression_level','4','-threads','2','-f','image2',str(dest/'%05d.webp')]
        with subprocess.Popen(args,stdin=subprocess.PIPE,
                              creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0)) as proc:
            try:
                for f in files:
                    data = f.read_bytes()
                    if data[:2]!=b'BM' or int.from_bytes(data[2:6],'little')!=len(data):
                        raise ValueError('Invalid Android capture '+str(f))
                    proc.stdin.write(data)
            finally:
                proc.stdin.close()
            if proc.wait(timeout=240)!=0:
                raise RuntimeError('Preview conversion failed for '+files[0].name)
        return [url((dest/f'{i:05d}.webp').read_bytes()) for i in range(1,len(files)+1)]


def update(base, training, index, pictures, output, game='FHSW', roster=None,
           ffmpeg=None, cache=None, jobs=3, draft=False):
    if not ffmpeg:
        import imageio_ffmpeg
        ffmpeg = imageio_ffmpeg.get_ffmpeg_exe()
    previous, maps = load_guide(base)
    rows = [v for v in previous if v['g']!=game]
    charts = {k:v for k,v in maps.items() if not k.startswith(game+'/')}
    seats = json.loads(roster.read_text('utf8')) if roster else {}
    if cache:
        cache.mkdir(parents=True,exist_ok=True)
    layers = list(records(index))
    counts = Counter(section for section,_,_,_ in layers)
    archives = {k:Archive(training/game/LEVELS/(k+'.rfa'))for k in counts}
    if any(a.path.stem!=key for key,a in archives.items()):
        raise ValueError('Missing training field')
    for section, bank in archives.items():
        key = f'bf1942/levels/{section.lower()}/openbf42/directory.tsv'
        manifest = [line.split('\t') for line in bank.text(key).splitlines()[1:]]
        layout = [v for name,_,_,group in layers if name==section for v in group]
        if len(layout)!=len(manifest):
            raise ValueError('Directory count differs from layout')
        for v,entry in zip(layout,manifest):
            if [v['id'],v['label']]!=entry[:2] or int(entry[3])!=v['page']:
                raise ValueError('Mismatched directory for '+v['id'])
    def encode(batch):
        section,stem,page,items = batch
        chart = game+'/'+section+('#'+str(page) if page else '')
        files = [pictures/stem/(v['id']+'.bmp') for v in items]
        if draft and not all(f.is_file() for f in files):
            return None
        images = None
        if cache:
            props = [(x.name,x.stat().st_size,x.stat().st_mtime_ns)for x in files]
            digest = hashlib.sha256(json.dumps(props).encode()+Path(__file__).read_bytes()).hexdigest()
            path = cache/(stem+'-'+digest+'.json')
            if path.exists():
                images = json.loads(path.read_text('ascii'))
        if images is None:
            images = photos(files,ffmpeg)
            if cache:
                path.write_text(json.dumps(images,separators=(',',':')),encoding='ascii')
        if len(images)!=len(items):
            raise ValueError('Wrong image count')
        entries = []
        for v,image in zip(items,images):
            token = v['id']
            row = dict(g=game,m=section,id=token,name=v['label'],s=v['map'],
                       path=v['source'],x=v['x'],y=v['y'],z=v['z'],parts=v['nodes'],
                       air=bool(v.get('air_start')),img=image,chart=chart,
                       batch=page,pages=counts[section],mode=v.get('branch',v.get('scenario','sp' if v.get('single') else '')))
            if roster:
                positions = seats[token]['positions']
                row['seats'] = sorted({p[0] for p in positions})
                row['observe'] = sorted({p[0] for p in positions if 'next' in p[4]})
            entries.append(row)
        return entries,chart,overview(archives[section],section,page,ffmpeg)
    with ThreadPoolExecutor(jobs) as executor:
        for result in executor.map(encode,layers):
            if result:
                extras,code,picture = result
                rows.extend(extras)
                charts[code] = picture
    unique = {(r['g'],r['m'],r['id']) for r in rows}
    if len(unique)!=len(rows):
        raise ValueError('Duplicate mod/field/bay identifier')
    if not draft and sum(r['g']==game for r in rows)!=sum(len(v)for *_,v in layers):
        raise ValueError('Incomplete coverage')
    if not all(r.get('chart',r['g']+'/'+r['m']) in charts for r in rows):
        raise ValueError('Missing tactical map')
    def js(data):
        return json.dumps(data,ensure_ascii=False,separators=(',',':')).replace('<',r'\u003c')
    html = Path(__file__).with_name('guide.html').read_text('utf8')
    output.parent.mkdir(exist_ok=True,parents=True)
    # A separate output file permits full validation before replacing a guide.
    if output.resolve()==base.resolve():
        raise ValueError('Choose a separate output to keep the previous guide available')
    with output.open('w',encoding='utf8',newline='\n') as writer:
        head,tail=html.split('__RECORDS__')
        writer.write(head)
        writer.write(js(rows))
        writer.write(tail.replace('__CHARTS__',js(charts)))
    print('Guide',len(rows),'bays',len(charts),'charts',output.stat().st_size,'bytes',flush=True)


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    for field in ('base','training','index','pictures','output'):
        parser.add_argument(field,type=Path)
    parser.add_argument('--roster',type=Path)
    parser.add_argument('--game',default='FHSW')
    parser.add_argument('--ffmpeg')
    parser.add_argument('--cache',type=Path)
    parser.add_argument('--jobs',type=int,default=3)
    update(**vars(parser.parse_args()))
