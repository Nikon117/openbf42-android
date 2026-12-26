#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline inspection gallery from real Android vehicle_view_test readbacks."""

import argparse
import base64
from collections import Counter, defaultdict
import csv
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile


def fields(line):
    return dict(x.split('=', 1) for x in line.split() if '=' in x)


def records(index):
    known = set()
    for section in ('Test_Air_Sea', 'Test_Ground', 'Test_Weapons'):
        data = json.loads((index/(section+'.json')).read_text('utf8'))
        for number, bays in enumerate(data):
            stem = section+('_'+str(number) if number else '')
            for row in bays:
                if row['id'] in known or not re.fullmatch('[AWSTGF][0-9]{3,4}',row['id']):
                    raise ValueError('Duplicate or invalid bay '+row['id'])
                known.add(row['id'])
                if row['page'] != number:
                    raise ValueError('Wrong page in '+stem)
            yield section, stem, number, bays


def names(raw):
    return re.sub(r'^(?:sp)?lib\d+_', '', raw)


def load_views(log, images, bays):
    text = log.read_text('utf8',errors='replace')
    if 'FAIL ' in text or not text.strip().splitlines()[-1].startswith('SURVEY entered='):
        raise ValueError('Incomplete survey '+str(log))
    counts = Counter()
    positions = defaultdict(dict)
    control = defaultdict(list)
    for line in text.splitlines():
        a = line.split()
        if not a:
            continue
        if a[0] == 'CAM':
            code, seat = a[1].split('-')
            info = fields(line)
            if seat in positions[code]:
                raise ValueError('Duplicate capture '+a[1])
            positions[code][seat] = [int(seat),names(a[3]),names(a[4]),info['offset'],[]]
            counts['seats'] += 1
        elif a[0]=='CONTROL_ONLY':
            control[a[1]].append(int(a[2]))
            counts['controlOnly'] += 1
    files = sorted(images.glob('*.bmp'))
    for f in files:
        code, seat, k = f.stem.split('-')
        if k not in ('in','chase','front','next'):
            raise ValueError('Unexpected view '+f.stem)
        positions[code][seat][4].append(k)
    counts['images'] = len(files)
    counts['entered'] = len(positions)
    counts['missing'] = 0
    totals = fields(text.strip().splitlines()[-1])
    for key in ('entered','seats','controlOnly','images','missing'):
        if int(totals.get(key,0)) != counts[key]:
            raise ValueError(f'{log.stem} {key} expected {totals.get(key)}, got {counts[key]}')
    if set(positions) != {v['id'] for v in bays}:
        raise ValueError('Coverage mismatch in '+log.stem)
    for seats in positions.values():
        if any('in' not in pos[4] for pos in seats.values()):
            raise ValueError('No first-person image')
    return files, positions, control


def encode(ffmpeg, files, scratch, quality, thumb=False):
    """Transcode the unmodified captures for local display, in page order."""
    if not files:
        raise ValueError('No captures')
    args = [ffmpeg,'-nostdin','-hide_banner','-loglevel','error','-y','-threads','2',
            '-f','image2pipe','-c:v','bmp','-i','pipe:0','-map','0:v:0']
    if thumb:
        args += ['-vf','scale=400:-2:flags=area']
    args += ['-c:v','libwebp','-quality',str(quality),'-compression_level','3',
             '-f','image2','-start_number','0',str(scratch/'%06d.webp')]
    with subprocess.Popen(args,stdin=subprocess.PIPE,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0)) as process:
        try:
            for f in files:
                process.stdin.write(f.read_bytes())
        finally:
            process.stdin.close()
        if process.wait(timeout=180):
            raise RuntimeError('Could not encode '+files[0].name)
    result = {}
    for index, photo in enumerate(files):
        binary = (scratch/('%06d.webp'%index)).read_bytes()
        if binary[:4] != b'RIFF' or binary[8:12] != b'WEBP' or len(binary) < 90:
            raise ValueError('Invalid WebP data for '+photo.name)
        result[photo.stem] = binary
    return result


def export_page(ffmpeg, files, positions, output, stem):
    pages = defaultdict(dict)
    thumbs = []
    folder = files[0].parent
    for code, options in positions.items():
        seat = next((t for t in options.values() if 'front' in t[-1]),next(iter(options.values())))
        view = 'front' if 'front' in seat[-1] else 'in'
        thumbs.append(folder/(f'{code}-{seat[0]}-{view}.bmp'))
    with tempfile.TemporaryDirectory(prefix='openbf42-atlas-') as scratch:
        for label, data in encode(ffmpeg,files,Path(scratch),89).items():
            code, view = label.split('-',1)
            pages[code][view] = base64.b64encode(data).decode('ascii')
        small = encode(ffmpeg,thumbs,Path(scratch),80,True)
    for label, photo in small.items():
        code = label.split('-',1)[0]
        path = output/code[0]
        path.mkdir(exist_ok=True,parents=True)
        (path/(code+'.webp')).write_bytes(photo)
        # Local file pages work without a web server or file:// fetch access.
        body = json.dumps([code,pages[code]],ensure_ascii=True,separators=(',',':'))
        (path/(code+'.js')).write_text('showReadbacks(...'+body+');\n',encoding='ascii')
    return sum(len(v) for v in pages.values())


def matched_views(table, images, bays, staged):
    """Read earlier captures only after exact graph matches have been established.

    The evidence file maps each stable slot to the number that was visible
    during its capture. Never modify the source files or the captured pixels.
    """
    import shutil
    files, positions, control = [], {}, {}
    for bay in bays:
        code = bay['id']
        row = table[code]
        if not row.get('graph') or not re.fullmatch('[0-9a-f]{64}', row['graph']):
            raise ValueError('Missing graph identity for '+code)
        base = (images/row['tag']/row['field']).resolve()
        if not base.is_relative_to(images.resolve()) or not re.fullmatch('[AWSTGF][0-9]{3,4}',row['code']):
            raise ValueError('Invalid capture source')
        seats = positions[code] = {}
        control[code] = row['control']
        for seat in row['positions']:
            if not isinstance(seat[0],int) or 'in' not in seat[4]:
                raise ValueError('Invalid seat record')
            seats[str(seat[0])] = seat
            for mode in seat[4]:
                if mode not in ('in','next','front','chase'):
                    raise ValueError('Unknown camera')
                suffix = '-'+str(seat[0])+'-'+mode+'.bmp'
                src = base/(row['code']+suffix)
                dest = staged/(code+suffix)
                try:
                    dest.hardlink_to(src)
                except OSError:
                    shutil.copyfile(src,dest)
                files.append(dest)
    return files, positions, control


def build(index, logs, images, output, game='FHSW', ffmpeg=None, incomplete=False, cache=None, jobs=2, matches=None):
    from concurrent.futures import ThreadPoolExecutor
    if not re.fullmatch(r'[\w.-]+',game):
        raise ValueError('Unexpected gallery name')
    if ffmpeg is None:
        import imageio_ffmpeg
        ffmpeg = imageio_ffmpeg.get_ffmpeg_exe()
    photos = output/'Maps'/(game+'-Views')
    photos.mkdir(exist_ok=True,parents=True)
    if cache:
        cache.mkdir(exist_ok=True,parents=True)
    table = json.loads(matches.read_text('utf8')) if matches else None
    def one(source):
        with tempfile.TemporaryDirectory(prefix='openbf42-captures-') as work:
            return process(source,Path(work))
    def process(source,work):
        section,stem,number,bays = source
        log = logs/(stem+'.log')
        if table is not None:
            files,positions,control = matched_views(table,images,bays,work)
            reference = json.dumps([table[v['id']] for v in bays],sort_keys=True).encode()
        else:
            if incomplete and not log.is_file():
                return []
            files,positions,control = load_views(log,images/stem,bays)
            reference = log.read_bytes()
        marker = cache/(stem+'.sha256') if cache else None
        h = hashlib.sha256(reference+Path(__file__).read_bytes())
        for f in files:
            stat = f.stat()
            h.update(f'{f.name} {stat.st_size} {stat.st_mtime_ns}\n'.encode('ascii'))
        if not (marker and marker.exists() and marker.read_text()==h.hexdigest() and
                all((photos/k[0]/(k+ext)).is_file() for k in positions for ext in ('.js','.webp'))):
            n = export_page(ffmpeg,files,positions,photos,stem)
            if n != len(files):
                raise ValueError('Incomplete export')
            if marker:
                marker.write_text(h.hexdigest(),encoding='ascii')
            print(stem,len(bays),n,flush=True)
        rows = []
        for v in bays:
            code = v['id']
            mode = v.get('branch',v.get('scenario','sp' if v.get('single') else 'cq')) if v['map'] else ''
            rows.append([code,v['label'],v['map'],mode,section,number,v['nodes'],
                         int(v.get('air_start',False)),list(positions[code].values()),control[code],
                         [v['x'],v['y'],v['z']],v['source'],table[code]['code'] if table else code])
        return rows
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        rows = [r for block in pool.map(one,records(index)) for r in block]
    if not rows:
        raise ValueError('Missing completed surveys')
    data = json.dumps(rows,ensure_ascii=False,separators=(',',':')).replace('<',r'\u003c')
    html = Path(__file__).with_name('park_album.html').read_text('utf8')
    html = html.replace('@@MOD@@',game).replace('@@RECORDS@@',data)
    (output/(game+'.html')).write_text(html,encoding='utf8')
    with (output/'Maps'/(game+'-Bays.csv')).open('w',encoding='utf-8-sig',newline='') as f:
        writer = csv.writer(f)
        writer.writerow('编号 名称 来源地图 模式 测试图 内部批次 组件 座位 相机 只供脚本控制 空中起飞 X Y Z 脚本'.split())
        for row in rows:
            code,label,origin,mode,section,page,nodes,air,seats,ctrl,xyz,script,old_id = row
            writer.writerow([code,label,origin,mode,section,page,nodes,len(seats),
                             ' / '.join(str(s[0])+' '+s[2] for s in seats),
                             ' / '.join(map(str,ctrl)),air,*xyz,script])
    print('Gallery',len(rows),'bays,',sum(len(r[8])for r in rows),'seats,',
          sum(len(v[4])for r in rows for v in r[8]),'captures',flush=True)
    return rows


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    for field in ('index','logs','images','output'):
        parser.add_argument(field,type=Path)
    parser.add_argument('--ffmpeg')
    parser.add_argument('--game',default='FHSW')
    parser.add_argument('--cache',type=Path)
    parser.add_argument('--jobs',type=int,default=2)
    parser.add_argument('--matches',type=Path)
    build(**vars(parser.parse_args()))
