#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check FH Test Armour T072 against its installed StandardMesh geometry.

This is a regression fixture, never linked into the app. Run on an existing
Android lab data root, or replay the emitted BMP pairs and survey log. The
expected coverage is computed from local assets without reference screenshots.
"""
import argparse
import csv
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys

import numpy as np

PROJECT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PROJECT / "tools/vehicle_lab"))
from archives import Archive


def require(condition, message):
    if not condition:
        raise ValueError(message)


def triangles(blob):
    """Decode the rendered LOD of the two unscaled, solid fixture meshes."""
    at = 0

    def take(fmt='I'):
        nonlocal at
        fields = struct.unpack_from('<' + fmt, blob, at)
        at += struct.calcsize('<' + fmt)
        return fields[0] if len(fields) == 1 else fields

    version = take()
    require(version in (9, 10), 'Unexpected StandardMesh version')
    at += 28 + (version == 10)
    for _ in range(take()):
        size = take()
        at += size
    levels, parts = take('2I')
    require(levels > 0 and parts > 0, 'Empty geometry')
    headers = []
    for _ in range(parts):
        length = take()
        at += length + 12
        primitive, _, stride, nv, ni, _ = take('6I')
        require(primitive in (4, 5) and stride in (32, 40), 'Unsupported primitive')
        headers.append((primitive, stride, nv, ni))
    for primitive, stride, nv, ni in headers:
        coords = np.frombuffer(blob, '<f4', stride // 4 * nv, at).reshape(nv, -1)[:, :3]
        at += nv * stride
        ix = np.frombuffer(blob, '<u2', ni, at)
        at += ni * 2
        if primitive == 4:
            yield coords[ix.reshape(-1, 3)].astype(float)
        else:
            faces = np.lib.stride_tricks.sliding_window_view(ix, 3).copy()
            faces[1::2] = faces[1::2, ::-1]
            yield coords[faces].astype(float)


def projected_meshes(mods):
    # The body and visible child are co-located at the camera's parent.
    # The three transforms move together for the entire test trajectory.
    archives = mods / 'FH' / 'Archives'
    objects = Archive(archives / 'objects.rfa')
    path = 'objects/vehicles/land/panzerii/'
    script = objects.text(path + 'objects.con')
    eye = re.search(r'(?im)^ObjectTemplate\.addTemplate\s+Panzer_IIGunnerCamera\s+'
                    r'ObjectTemplate\.setPosition\s+(\S+)', script)
    require(eye, 'Different vehicle attachment in this FH release')
    offset = np.array(list(map(float, eye[1].split('/'))))
    geometry = objects.text(path + 'geometries.con')
    bank = Archive(archives / 'standardmesh.rfa')
    result = []
    for symbol in ('P2_gun_base', 'P2_gun'):
        match = re.search(r'(?im)^GeometryTemplate\.create\s+StandardMesh\s+' + symbol +
                          r'\s+GeometryTemplate\.file\s+(\S+)', geometry)
        require(match, 'Different geometry in this FH release')
        blob = bank.read('standardmesh/' + match[1].lower() + '.sm')
        result.extend(t - offset for t in triangles(blob))
    return np.concatenate(result)


def project(mesh, width, height, fov):
    # Independent CPU clipping and pixel-centre coverage. Both FH parts are
    # opaque and use clockwise front faces. Keep the reference independent
    # of the mobile depth mapping and of any observed panel depth.
    scale = .5 * height / np.tan(.5 * fov)
    mask = np.zeros((height, width), bool)
    near = .1
    for triangle in mesh:
        a, b, c = triangle
        if np.dot(np.cross(b-a, c-a), a) >= 0:
            continue
        points = []
        for a, b in zip(triangle, np.roll(triangle, -1, axis=0)):
            if a[2] >= near:
                points.append(a)
            if (a[2] >= near) != (b[2] >= near):
                points.append(a + (b-a) * ((near-a[2]) / (b[2]-a[2])))
        if len(points) < 3:
            continue
        points = np.array(points)
        xy = points[:, :2] / points[:, 2:] * [scale, -scale] + [width/2, height/2]
        x0, y0 = np.maximum(0, np.floor(xy.min(0)).astype(int))
        x1, y1 = np.minimum([width, height], np.ceil(xy.max(0)).astype(int))
        if x0 >= x1 or y0 >= y1:
            continue
        x = np.arange(x0, x1) + .5
        y = np.arange(y0, y1)[:, None] + .5
        inside = np.ones((y1-y0, x1-x0), bool)
        for a, b in zip(xy, np.roll(xy, -1, axis=0)):
            inside &= (b[0]-a[0])*(y-a[1]) >= (b[1]-a[1])*(x-a[0])
        mask[y0:y1, x0:x1] |= inside
    return mask


def read_frame(file):
    data = file.read_bytes()
    width, height = struct.unpack_from('<II', data, 18)
    require(data[:2] == b'BM' and len(data) == 54 + width*height*4, str(file))
    return np.frombuffer(data, 'u1', offset=54).reshape(height, width, 4)[::-1, :, :3]


def check(folder, log, mods, steps, report):
    records = log.splitlines()
    require(not any(l.startswith(('FAIL ', 'BLOCKED ')) for l in records), 'Survey failed')
    count = [l for l in records if l.startswith('SURVEY ')]
    require(len(count) == 1 and 'missing=0' in count[0].split(), 'Missing completion record')
    fovs = {l.split()[1]: float(l.split()[5]) for l in records if l.startswith('VIEW T072-1-')}
    names = [l.split()[1] for l in records if l.startswith('CONTRAST T072-1-')]
    expected = ['T072-1-in'] + ['T072-1-sweep' + chr(97+i//26) + chr(97+i%26) for i in range(steps)]
    require(names == expected, 'Incomplete motion sequence')
    require(all('changed=0' in l.split() for l in records if l.startswith('CONTRAST T072-1-')),
            'Rendering the same frame twice changed its content')
    mesh = projected_meshes(mods)
    rows = []
    for name in names:
        im = read_frame(folder / (name + '.bmp'))
        background = read_frame(folder / (name + 'ref.bmp'))
        h, w = im.shape[:2]
        require(im.shape == background.shape, name)
        if not rows:
            # Interior of the unobstructed opening, away from the frame.
            roi = (slice(round(h*.385), round(h*.615)),
                   slice(round(w/2-h*.59), round(w/2+h*.59)))
            reference = project(mesh, w, h, fovs[name])[roi]
            edge = np.lib.stride_tricks.sliding_window_view(np.pad(reference, 1, mode='edge'), (3, 3))
            boundary = edge.any(axis=(-2,-1)) != edge.all(axis=(-2,-1))
            require(reference[:, 0].any() and reference[:, -1].any(), 'Missing reference geometry')
        mask = np.abs(im[roi].astype('i2') - background[roi]).max(2) > 1
        if not rows:
            initial = mask
        error = mask ^ reference
        interior = int((error & ~boundary).sum())
        drift = int((mask ^ initial).sum())
        rows.append((name, w, h, int(reference.sum()), int(mask.sum()), int(error.sum()), interior, drift))
    with report.open('w', newline='', encoding='utf-8-sig') as output:
        writer = csv.writer(output)
        writer.writerow('frame width height expected observed edge_and_interior interior changed'.split())
        writer.writerows(rows)
    for name, _, _, _, _, total_error, interior, drift in rows:
        require(interior == 0, name + ' clipped or displaced visible geometry')
        require(total_error <= int(boundary.sum()) * .02, name + ' excessive edge deviations')
        require(drift == 0, name + ' attached silhouette moved against its aperture')
    print('PASS', len(rows), 'frames,', len(mesh), 'source triangles,',
          max(r[5] for r in rows), 'maximum raster edge differences')


def capture(args):
    # Descriptor 3 carries the BMPs. Diagnostic text is kept separate so a
    # short write or GPU error cannot be mistaken for a valid exposure.
    folder = args.output
    folder.mkdir(parents=True, exist_ok=True)
    command = ['env', 'OB42_VIEW_SURVEY=T072', 'OB42_WORLD_ONLY=1',
               'OB42_CHECK_EYE=1', 'OB42_VIEW_SMOKE=1', 'OB42_VIEW_CONTRAST=1',
               'OB42_VIEW_PATH=' + str(args.steps)]
    profiles = {'phone': 'OB42_PHONE_QA=1', 'classic': 'OB42_CLASSIC_QA=1',
                'wide': 'OB42_WIDE_QA=1'}
    if args.profile in profiles:
        command.append(profiles[args.profile])
    command += [args.binary, args.root, 'FH', 'Test_Armour', 'allied', '0', 'park']
    adb = ['adb', '-s', args.device, 'exec-out']
    log_path = shlex.quote(args.root.rstrip('/') + '/window_projection.log')
    script = (shlex.join(command) + ' 3>&1 >' + log_path + ' 2>&1; '
              'rc=$?; printf "STATUS %s\\n" "$rc"')
    names = set()
    with subprocess.Popen(adb + [script], stdout=subprocess.PIPE) as proc:
        try:
            while True:
                message = proc.stdout.readline(256)
                if message.startswith(b'STATUS '):
                    status = message.strip()
                    break
                m = re.fullmatch(rb'(T072-1-[a-z]+) (\d+)\r?\n', message)
                require(m is not None, 'Invalid data header ' + repr(message))
                size = int(m[2])
                require(m[1] not in names and 54 < size < 32 << 20, 'Unexpected frame')
                data = proc.stdout.read(size)
                require(len(data) == size and data[:2] == b'BM', 'Short readback')
                (folder / (m[1].decode() + '.bmp')).write_bytes(data)
                names.add(m[1])
            rc = proc.wait(timeout=15)
        except BaseException:
            proc.terminate()
            raise
    raw = subprocess.check_output(adb + ['cat ' + log_path])
    (folder / 'capture.log').write_bytes(raw)
    require(rc == 0 and status == b'STATUS 0', 'Capture failed. See capture.log')
    require(len(names) == 2 * (1+args.steps), 'Missing render pairs')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--output', type=Path, required=True, help='Host folder for the BMPs, log and CSV')
    ap.add_argument('--mods', type=Path, default=PROJECT.parent / 'Mods')
    ap.add_argument('--steps', type=int, default=120)
    ap.add_argument('--profile', choices=('phone', 'wide', 'classic', '16x9'), default='phone')
    ap.add_argument('--device', help='ADB serial of the test emulator')
    ap.add_argument('--binary', help='Absolute Android path of mod_test')
    ap.add_argument('--root', help='Writable lab data directory with matching Training and Mods')
    ap.add_argument('--replay', type=Path, help='Read a saved survey log and use existing BMPs')
    args = ap.parse_args()
    if not 1 <= args.steps <= 676:
        ap.error('--steps must be in [1, 676]')
    if not args.replay:
        if not args.device or not args.root or not args.binary:
            ap.error('Supply --device, --binary and --root, or use --replay')
        capture(args)
    log = args.replay or args.output / 'capture.log'
    check(args.output, log.read_text(encoding='utf-8', errors='replace'),
          args.mods, args.steps, args.output / 'projection.csv')


if __name__ == '__main__':
    main()