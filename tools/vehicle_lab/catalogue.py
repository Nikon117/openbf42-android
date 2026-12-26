# SPDX-License-Identifier: GPL-3.0-or-later
"""Match complete vehicle graphs to real source files and derive test placements."""
import collections
from dataclasses import dataclass
from pathlib import Path
import posixpath
import re

import numpy as np

from archives import Archive

O, G, L = 'objecttemplate', 'geometrytemplate', 'lodselectortemplate'
LEVELS = 'Archives/bf1942/levels'


def normal(key):
    return key.replace('\\', '/').lower()


def models(path):
    data = {}
    for line in path.read_text('utf8', errors='replace').splitlines():
        if line.startswith('ROOT '):
            _, key, source = line.split(' ', 2)
            nodes = []
            data[key] = (source, nodes)
        else:
            before, _, extra = line.partition(' | ')
            fields = before.split()
            if len(fields) not in (22, 28) or int(fields[0]) != len(nodes):
                raise ValueError((path, line))
            nodes.append(fields + ['|'] + extra.split())
    return data


def metadata(path):
    result = {}
    for line in path.read_text('utf8', errors='replace').splitlines():
        if line.startswith('OWNER '):
            fields = line.split()
            result[fields[1]] = {k.lower(): v.lower() for k, v in
                                 (x.split('=', 1) for x in fields[3:] if '=' in x)}
        if line.startswith(('GRAPH_ERROR ', 'BELT_ERROR ', 'FAIL ')):
            raise ValueError((path, line))
    return result


def bounds(nodes):
    """Transform each visible mesh's own bounds, including the authored scale."""
    lo, hi = [], []
    for n in nodes:
        if n[22] == '|' or n[6] != '1':
            continue
        pos = np.array(n[7:10], float)
        basis = np.array(n[10:19], float).reshape((3, 3)).T
        a, b = np.array(n[22:28], float).reshape((2, 3))
        center = pos+basis @ ((a+b)/2)
        extent = np.abs(basis) @ (np.abs(b-a)/2)
        if max(abs(center)) > 450:
            continue  # Off-screen parked visual slots are not airframe or hull bounds.
        lo.append(center-extent)
        hi.append(center+extent)
    if not lo:
        return None
    return np.min(lo, axis=0), np.max(hi, axis=0)


def samples(directory, game):
    result = collections.defaultdict(list)
    for folder in directory:
        prefix = folder.name+'-'+game+'-'
        for file in folder.glob(prefix+'*-probe.log'):
            level = file.name[len(prefix):-len('-probe.log')]
            for line in file.read_text('utf8', errors='replace').splitlines():
                if not line.startswith('PLACEMENT '):
                    continue
                _, name, ground, water, pitch, roll, side, source, held = line.split()
                local = level.lower() if source.startswith('bf1942/levels/') else ''
                result[(local, name)].append(tuple(map(float, [ground, water, pitch, roll, side, held])))
    return result


def script_rows(file, level, *, mode=False):
    """Read dispatched commands, retaining the source of included fragments."""
    with file.open('r', encoding='latin1') as script:
        for line in script:
            path, num, key, *args = line.rstrip('\r\n').split('\t')
            if level:
                prefix = 'bf1942/levels/'+level.lower()+'/'
                if path.startswith(('@level/', '@mode/')):
                    if path.startswith('@mode/') != mode:
                        continue
                    path = path.split('/', 1)[1]
                elif not path.startswith(prefix):
                    continue
                else:
                    phase = path[len(prefix):].split('/')[0] in (
                        'conquest', 'singleplayer', 'coop', 'ctf', 'tdm', 'objectivemode', 'gametypes')
                    if phase != mode:
                        continue
            elif not path.startswith('objects/'):
                continue
            family, _, prop = key.partition('.')
            if family in (O, G, L):
                yield path, int(num), family, prop, tuple(args)


def definitions(rows):
    result = {}
    current = {}
    for path, num, family, prop, args in rows:
        if prop == 'create':
            if len(args) != 2:
                continue
            key = family, normal(args[1])
            current[family] = None
            if key not in result:
                current[family] = result[key] = []
        elif prop == 'active':
            current[family] = result.get((family, normal(args[0]))) if args else None
            continue
        block = current.get(family)
        if block is not None:
            block.append((path, num, prop, args))
    return result


def level_definitions(file, level, shared, parents):
    """Project the declarations both before and after common templates run.

    A mode can reselect an already registered object and append parts. Copy
    shared blocks on first write. Mission spawners can shadow an existing
    vehicle name without replacing that vehicle's definition.
    """
    local = definitions(script_rows(file, level))
    current = {}
    spawners = set()
    for path, num, family, prop, args in script_rows(file, level, mode=True):
        if prop == 'create' and len(args) == 2:
            key = family, normal(args[1])
            current[family] = None
            if family == O and normal(args[0]) == 'objectspawner':
                spawners.add(key)
            if key not in local and key not in shared:
                current[family] = local[key] = []
        elif prop == 'active':
            current[family] = None
            if len(args) == 1:
                key = family, normal(args[0])
                if key in spawners and key in shared:
                    continue
                if key not in local and key in shared:
                    local[key] = list(shared[key])
                current[family] = local.get(key)
            continue
        block = current.get(family)
        if block is not None:
            block.append((path, num, prop, args))
    propagate(local, shared, parents)
    return local


def refs(prop, args):
    if not args or prop in ('create', 'active', 'aitemplate', 'setactivetemplate'):
        return
    if prop in ('geometry', 'setgeometry', 'setteamgeometry'):
        yield len(args)-1, (G, normal(args[-1]))
    elif prop in ('lodselector', 'setlodselector'):
        yield 0, (L, normal(args[0]))
    elif prop.endswith('template') or prop in ('barreleffect', 'effectonspawn', 'setweaponlink', 'weaponlink'):
        yield len(args)-1, (O, normal(args[-1]))
    elif prop == 'addarmoreffect' and len(args) >= 2:
        yield 1, (O, normal(args[1]))


def variant_groups(block):
    """Resolve generated template names without fixing the runtime choice."""
    children = []
    variants = {}
    current = -1
    for row, (_, _, prop, args) in enumerate(block):
        if prop == 'addtemplate' and len(args) == 1:
            current = len(children)
            children.append((row, normal(args[0])))
        elif prop == 'setactivetemplate' and len(args) == 1 and args[0].isdigit():
            at = int(args[0])
            if at < len(children):
                current = at
        elif prop == 'setrandomgeometries' and args and args[0].isdigit():
            at = int(args[1]) if len(args) == 2 and args[1].isdigit() else current
            if 0 <= at < len(children):
                variants[at] = int(args[0])
    for at, count in variants.items():
        row, stem = children[at]
        if count:
            yield row, tuple((O, stem+str(n)) for n in range(1, count+1))


def inherited_edges(blocks):
    parents = collections.defaultdict(set)
    for key, block in blocks.items():
        for _, variants in variant_groups(block):
            for ref in variants:
                parents[ref].add(key)
        for _, _, prop, args in block:
            for _, ref in refs(prop, args):
                parents[ref].add(key)
    return parents


def propagate(local, shared, parents):
    # A level may supply the body under an inherited LOD wrapper. The
    # wrapper must point to the level copy, even if the wrapper itself has
    # no level declaration. Only the affected paths need distinct names.
    queue = list(local)
    while queue:
        for parent in parents.get(queue.pop(), ()):
            if parent not in local:
                local[parent] = shared[parent]
                queue.append(parent)
    # If a level replaces a numbered sibling, the prefix used by the
    # factory must still cover the entire original range of choices.
    for block in list(local.values()):
        for _, variants in variant_groups(block):
            if any(key in local for key in variants):
                for key in variants:
                    if key not in local and key in shared:
                        local[key] = shared[key]


def closure(local, roots):
    output = set()
    pending = [(O, k) for k in roots]
    while pending:
        key = pending.pop()
        if key in output or key not in local:
            continue
        output.add(key)
        for _, variants in variant_groups(local[key]):
            pending.extend(variants)
        for path, num, prop, args in local[key]:
            pending.extend(ref for _, ref in refs(prop, args))
    return output


def quote(word):
    if '"' in word or '\n' in word:
        raise ValueError(f'Unrepresentable argument: {word}')
    return '"'+word+'"' if not word or ' ' in word or '\t' in word else word


def donor_id(row):
    # Two entry scripts for the same level can supply different assemblies.
    # Share the asset directory, but never their mutable template dictionaries.
    return (row['branch']+'@' if row.get('branch') else '')+row['map']


def library(maps, pad_data, level_name, mounted):
    # A patch RFA can change a child but keep its parent's original name.
    # Copy declarations, not binaries or coordinate overrides. Qualify local
    # objects to avoid collisions between donor maps, leaving global references
    # in the active mod's namespace. Sound paths stay relative to their source.
    scripts = {}
    imports = []
    for source, donor in sorted({(donor_id(p), p['map']) for p in pad_data if p['map']}):
        owner, decls, available = maps[source]
        roots = [p['label'] for p in pad_data if donor_id(p) == source]
        for pad in pad_data:
            if donor_id(pad) == source:
                roots.extend(pad.get('services', ()))
        chosen = closure(decls, roots)
        prefix = 'bf1942/levels/'+donor.lower()+'/'
        script_name = 'OpenBF42/'+owner+'objects.con'
        script_parent = 'bf1942/levels/'+level_name.lower()+'/openbf42'
        lines = []
        for family, key in sorted(chosen):
            block = decls[family, key]
            numbered = {at for at, group in variant_groups(block) if any(v in chosen for v in group)}
            for row, (path, num, prop, saved) in enumerate(block):
                args = list(saved)
                if prop == 'create':
                    args[1] = owner+args[1]
                for at, ref in refs(prop, saved):
                    if ref in chosen or row in numbered:
                        args[at] = owner+saved[at]
                # Repair filters refer to the placed name. A long list of
                # supported vehicle classes must not import those vehicles.
                if family == O and prop == 'addvehicletype' and args and (O,normal(args[0])) in chosen:
                    args[0] = owner + args[0]
                if family == O and prop == 'loadsoundscript' and args:
                    dest = posixpath.normpath('/'+posixpath.dirname(path)+'/'+normal(args[0])).lstrip('/')
                    args[0] = posixpath.relpath(dest, script_parent)
                elif family == O and prop.endswith('icon') and args:
                    # Front and HUD picture handles resolve from menu/texture.
                    # Preserve source-scoped icons without copying artwork
                    # or overwriting a similarly named donor's asset.
                    stem = re.sub(r'\.(dds|tga)$', '', normal(args[0]))
                    path = prefix+'menu/texture/'+stem
                    if any(path+ext in available for ext in ('.dds', '.tga')):
                        args[0] = '../../'+prefix+'menu/texture/'+normal(args[0])
                elif family == G and prop == 'file' and args:
                    file = normal(args[0])
                    mesh = file if file.startswith('standardmesh/') else 'standardmesh/'+file
                    mesh += '' if mesh.endswith('.sm') else '.sm'
                    if mesh not in mounted and prefix+mesh in available:
                        args[0] = prefix+mesh
                lines.append(f'{family}.{prop} '+' '.join(quote(x) for x in args))
        if not lines:
            raise ValueError('Empty projection: '+donor)
        scripts[script_name] = '\n'.join(lines)
        imports.append('run '+script_name)
    return scripts, '\n'.join(imports)


def providers(mod_path, game):
    stack = []
    for line in (mod_path/game/'init.con').read_text('latin1').splitlines():
        words = line.split()
        if len(words) == 2 and words[0].lower() == 'game.addmodpath':
            mod = normal(words[1]).strip('"/').split('/')[-1]
            if not re.fullmatch('[a-z0-9_.-]+', mod) or mod in ('.', '..'):
                raise ValueError('Bad mount: '+mod)
            directory = mod_path / mod
            if directory.is_dir():
                stack.append(directory)
    if not stack:
        raise ValueError('No local archives for '+game)
    return stack


def mounted_files(stack):
    files = set()
    for root in stack:
        for name in ('StandardMesh_001', 'StandardMesh', 'TreeMesh'):
            file = root/'Archives'/(name+'.rfa')
            if file.exists():
                files.update(Archive(file).files)
    return files


def local_files(stack, level):
    files = set()
    for root in stack:
        folder = root/LEVELS
        for file in [folder/(level+'.rfa'), *folder.glob(level+'_???.rfa')]:
            if file.exists():
                files.update(Archive(file).files)
    return files



def reference_mount_height(nodes, low, high, observations):
    """Identify an elevated origin on a compact stand with a low seat pivot.

    Ordinary on-ground offsets intentionally exclude upper floors and towers.
    For models extending mostly below their origin, that can drop every valid
    ground reference. Keep heights that place the base within the terrain
    instead of averaging in rooftop placements.
    """
    if not (-2.5 <= low[1] < -.6 and high[1] < .8):
        return None
    if not any(n[2] == 'seatobject' and abs(float(n[8])) < .35 for n in nodes):
        return None
    raised = [y for y, _, pitch, roll, *_ in observations
              if .75 <= y <= -low[1]+.25 and abs(pitch) < 3 and abs(roll) < 3]
    if not raised:
        return None
    return round(float(min(-low[1], np.median(raised))), 4)


def fixture_floor(nodes, domain):
    """Minimum origin height for an independently displayed station.

    Recover the deployment datum only for a co-located entrance and body.
    A distributed gun mount can also have a second, lower deck. Apply the
    clearance to the whole assembly and preserve the relative transforms.
    """
    if domain not in ('F', 'G') or any(n[2] == 'spring' for n in nodes):
        return None
    entries = {tuple(map(float, n[7:10])) for n in nodes if n[2] == 'entrypoint'}
    if not entries:
        return None
    visible = []
    for n in nodes:
        if n[6] != '1' or n[22] == '|' or n[2] == 'effectbundle':
            continue
        mesh = n[4].rsplit('/',1)[-1]
        if any(k in mesh for k in ('bulletcatcher','1p_','_1p.sm','dummy','_thing',
                                   'invis','shell9mm','trigger','projectile')):
            continue
        bb = bounds([n])
        if bb is not None:
            visible.append((n, bb))
    if not visible:
        return None
    low = min(float(bb[0][1]) for _, bb in visible)
    if low >= -.01:
        return None
    if len(visible) == 1 and (0., 0., 0.) in entries:
        node = visible[0][0]
        anchor = tuple(map(float, node[7:10]))
        if (node[2] == 'bundle' and anchor in entries and anchor[1] < -1 and
                abs(low-anchor[1]) < .02):
            return -anchor[1]
    if not any(n[2] == 'firearms' for n in nodes):
        return None
    if not (any(entry[1] < -.5 for entry in entries) or nodes[0][4] == '-'):
        return None
    # Ignore buried foundations, covers and simulated light cones. Require
    # a whole articulated part below the origin, not just its lower edge.
    if any(n[2] == 'rotationalbundle' and bb[1][1] < -.1 and
           np.max(bb[1]-bb[0]) > .2 for n, bb in visible):
        return round(.02-low, 4)
    return None


def survey(mod_path, projected, placements, game):
    stack = providers(mod_path, game)
    mounted = mounted_files(stack)
    observed = samples(placements, game)
    files = sorted(projected.glob(f'{projected.name}-{game}-*-cq.nodes'))
    main = next(f for f in files if any(k.startswith('objects/') for k, _ in models(f).values()))
    base = models(main)
    metadata_main = metadata(main.with_suffix('.log'))
    shared = definitions(script_rows(main.with_suffix('.tsv'), ''))
    parents = inherited_edges(shared)
    attached = {n[3] for _, nodes in base.values() for n in nodes[1:] if n[2] == 'playercontrolobject'}
    other_roles = collections.defaultdict(set)
    # An object used as a projectile or an effect can be a PCO without being
    # an independently operable vehicle. It still participates in the audit.
    for path, num, family, prop, args in script_rows(main.with_suffix('.tsv'), ''):
        if prop in ('projectiletemplate', 'setprojectiletemplate', 'projectile2template') and args:
            other_roles[normal(args[-1])].add('projectile')
    result, inventory, imports = [], [], {}
    for seq, graph_file in enumerate([main]+[f for f in files if f != main]):
        level = '' if graph_file == main else graph_file.name[len(projected.name+'-'+game+'-'):-len('-cq.nodes')]
        owner = f'lib{seq:02d}_' if level else ''
        graph = models(graph_file) if level else base
        meta = metadata(graph_file.with_suffix('.log')) if level else metadata_main
        inside = {n[3] for _, nodes in graph.values() for n in nodes[1:] if n[2] == 'playercontrolobject'}
        if level:
            declarations = level_definitions(graph_file.with_suffix('.tsv'), level, shared, parents)
            imports[level] = (owner, declarations, local_files(stack, level))
        for key, (source, nodes) in graph.items():
            kind = collections.Counter(n[2] for n in nodes)
            props = meta.get(key, {})
            samples_here = observed.get((level.lower(), key), [])
            signature = (level, key, source, len(nodes), kind['entrypoint'], kind['camera'], len(samples_here))
            reason = ''
            if (key in inside or key in attached) and not samples_here:
                reason = 'member'
            elif not kind['entrypoint'] or not kind['camera']:
                reason = 'no-entry'
            elif not samples_here and props.get('hasarmor', '0') != '1' and props.get('hasmobilephysics','0') != '1' and any(
                    other != key and path == source and meta.get(other, {}).get('hasarmor') == '1'
                    for other, (path, _) in graph.items()):
                reason = 'member'
            elif '/effects/' in source and not samples_here:
                reason = 'effect'
            elif 'projectile' in other_roles[key] and not samples_here:
                reason = 'projectile'
            limits = bounds(nodes) if not reason else None
            if not reason and limits is None:
                reason = 'no-body'
            inventory.append((*signature, reason or 'bay'))
            if reason:
                continue
            low, high = limits
            extent = np.maximum(abs(low), abs(high))
            category = props.get('setvehiclecategory', props.get('vehiclecategory', '')).lower()
            vehicle = props.get('setvehicletype', props.get('vehicletype', '')).lower()
            flight = category == 'vcair' or (not category and kind['wing'] >= 2 and '/air/' in source)
            floats = kind['floatingbundle'] > 0
            carrier = category == 'vcsea' and (floats or not kind['spring'])
            on_water = carrier or (flight and floats and not kind['spring'] and kind['wing'] >= 2)
            mobile = props.get('hasmobilephysics', '0') == '1'
            tracked = any('.sm' in n[4] and ('track' in n[4] or 'catpilar' in n[4]) for n in nodes)
            pitch = 0.
            if on_water:
                domain = 'W' if flight else 'S'
                wet = [r[1] for r in samples_here if -2 <= r[1] <= 3 and r[0]-r[1] > 2]
                offset = float(np.median(wet)) if wet else (.55 if flight else .1)
            elif not mobile:
                domain = 'F'
                flat = [r[0] for r in samples_here if -4 < r[0] < .8 and abs(r[2]) < 3 and abs(r[3]) < 3]
                offset = min(.35, max(-4, float(np.median(flat)) if flat else min(.1, -low[1])))+.025
                if tracked and not kind['spring']:
                    belts = bounds([n for n in nodes if n[2] == 'animatedbundle' and n[4] != '-'])
                    if belts is not None:
                        offset = -float(belts[0][1])+.01
            else:
                domain = 'A' if flight else 'T' if tracked else 'G'
                initial = [r for r in samples_here if .1 < r[0] < 7 and abs(r[2]) < 25 and abs(r[3]) < 4]
                floor = -float(low[1])
                if initial and flight:
                    pitch = float(np.median([r[2] for r in initial]))
                    if abs(pitch) < 2:
                        pitch = 0.
                standard = float(np.median([r[0] for r in initial])) if initial else floor
                if flight:
                    offset = max(min(floor, 4.5), min(standard, 5), .75)+.27
                else:
                    offset = max(.23, min(floor, 2.4), min(standard, 2.5))+.12
            result.append(dict(label=key, target=owner+key, map=level, source=source, domain=domain,
                               offset=round(float(offset), 4), pitch=round(pitch, 3), category=category,
                               type=vehicle, mobile=mobile, nodes=len(nodes), entries=kind['entrypoint'],
                               cameras=kind['camera'], springs=kind['spring'], samples=len(samples_here),
                               radius=max(6, int(max(extent[0],extent[2]))+2), bounds=[low.tolist(), high.tolist()]))
            floor = fixture_floor(nodes, domain)
            if floor is not None:
                result[-1]['fixture_floor'] = floor
            if domain == 'F':
                height = reference_mount_height(nodes, low, high, samples_here)
                if height is not None:
                    result[-1]['reference_height'] = height
    return result, inventory, imports, mounted


def distribute(candidates):
    # Keep a complete family together. Very large fleets benefit from a
    # dedicated harbour, with the two ground parks balanced by running gear.
    if len(candidates) > 210:
        sections = {'Test_Airfield': 'AW', 'Test_Armour': 'T',
                    'Test_Ground': 'GF', 'Test_Harbour': 'S'}
    elif len(candidates) > 110:
        sections = {'Test_Air_Sea': 'AWS', 'Test_Ground': 'TGF'}
    else:
        sections = {'Test_Park': 'AWSTGF'}
    groups = {name: [p for p in candidates if p['domain'] in types] for name, types in sections.items()}
    return {k: v for k, v in groups.items() if v}


def layout(pads):
    flight = [v for v in pads if v['domain'] == 'A']
    ground = [v for v in pads if v['domain'] in 'TGF']
    water = [v for v in pads if v['domain'] in 'SW']
    for row in [flight, ground, water]:
        row.sort(key=lambda v: ('ATGFSW'.index(v['domain']), v['label'], v['map']))
    indices = collections.Counter()

    def place(v, x, z, yaw, on_water=False):
        kind = v['domain']
        indices[kind] += 1
        v.update(id=f'{kind}{indices[kind]:03d}', x=int(x), z=int(z), y=round((64 if on_water else 68)+v['offset'], 4), yaw=yaw)

    # Every aeroplane has a clear 3,072 m departure in its own direction.
    for i, v in enumerate(flight):
        side = i % 2
        pair = i//2
        x = 3072+(pair//2+1)*56*(1 if pair % 2 else -1)
        if x < 1100 or x > 4720:
            raise ValueError(f'Too many aircraft: {len(flight)}')
        place(v, x, 3664 if side else 4032, 180 if side else 0)
    # Rows face the outside aisles. The two closest bays face the spawn.
    large = 0
    for i, v in enumerate(ground):
        lo, hi = v['bounds']
        radius = np.hypot(max(-lo[0], hi[0]), max(-lo[2], hi[2]))
        if radius > 16:
            row, col = divmod(large, 6)
            if row >= 2:
                raise ValueError('Oversize inspection bays full')
            place(v, 3728+col*152, 3926 if not row else 3770, 0 if not row else 180)
            large += 1
            continue
        row, col = divmod(i-large, 22)
        x = 3072+(col//2*40+20)*(1 if col % 2 else -1)
        z = 3848+(row//2*38+23)*(-1 if row % 2 else 1)
        if z < 3700 or z > 3996:
            raise ValueError(f'Too many ground vehicles: {len(ground)}')
        place(v, x, z, 180 if row % 2 else 0)
    # A dedicated basin provides clearance for the longest complete carriers.
    for i, v in enumerate(water):
        row, col = divmod(i, 10)
        x = 5160+col*270
        z = 3850+(row//2+1)*422*(-1 if row % 2 else 1)
        if z < 460 or z > 7730:
            raise ValueError(f'Too many ships: {len(water)}')
        place(v, x, z, 0, True)
    return flight+ground+water


def apply_measurements(pads, directory, game, name):
    """Only the map's spawn pose changes. Never rewrite a vehicle or a child.

    A calibration export uses a free, ordinary physics run. Record height and
    pitch, but no horizontal drift or movement that could move a bay. Special
    airframes without load-bearing gear start in flight above the runway.
    """
    observed = {}
    if directory:
        path = directory/(directory.name+'-'+game+'-'+name+'-allied.log')
        for line in path.read_text('utf8', errors='strict').splitlines():
            if not line.startswith('PAD rest '):
                continue
            _, _, key, target, *terms = line.split()
            observed[target] = dict(t.split('=', 1) for t in terms)
    for v in pads:
        if v['domain'] == 'A' and v['springs'] == 0:
            v['air_start'] = True
            v.update(offset=448, y=516, pitch=0)
            continue
        if not directory:
            continue
        row = observed.get(v['target'])
        if row is None or v['domain'] == 'F':
            continue
        x, y, z = map(float, row['xyz'].split('/'))
        pitch = float(row['pitch'])
        roll = float(row['roll'])
        if max(abs(pitch), abs(roll)) > 25 or abs(y-v['y']) > 12:
            continue
        surface = 64 if v['domain'] in 'SW' else 68
        height = y-surface
        if v['domain'] in 'ATG':
            if height < -1.5 or height > 7:
                continue
            height += .045 if v['domain'] != 'A' else .075
        if abs(roll) > 2 or float(row['speed']) > 2:
            roll = 0.
        v.update(y=round(surface+height, 4), offset=round(height, 4),
                 pitch=round(pitch, 3), roll=round(roll, 3), measured=True)



def apply_clearances(pads, directory, game, name):
    """Correct a test placement, never a module. Use only rest samples on
    the same level and reject non-finite, moving or unrelated observations."""
    if not directory:
        return
    path = directory/(directory.name+'-'+game+'-'+name+'-allied.log')
    measured = {}
    poses = {}
    for text in path.read_text('utf8', errors='strict').splitlines():
        words = text.split()
        if text.startswith('GROUND '):
            measured[(words[1], words[2])] = min(float(w.split('=')[1]) for w in words[3:5])
        if text.startswith('PAD rest '):
            poses[(words[2],words[3])] = {k:v for k,v in (term.split('=',1) for term in words[4:])}
    for bay in pads:
        key = bay['id'],bay['target']
        if key not in measured or bay['domain'] in 'SW' or bay.get('air_start'):
            continue
        state = poses[key]
        if float(state['speed'])>.05 or state['destroyed']!='0':
            raise ValueError('Contaminated ground survey: '+str(key))
        gap = measured[key]
        x,y,z = map(float,state['xyz'].split('/'))
        if abs(x-bay['x'])>.01 or abs(z-bay['z'])>.01 or not np.isfinite(gap):
            raise ValueError('Unrelated grounding sample: '+str(key))
        if gap<-.001:
            # The simulation's own collision radius can be smaller than a
            # non-skinned edge. Move only the spawn plane, retaining pitch.
            bay['y'] = round(max(y-gap+.004, bay['y']), 4)
            bay['offset'] = round(bay['y']-68, 4)


def apply_rider_clearances(pads, directory, game, name):
    """Calibrate fixed stations from skinned, visible occupants on the test surface.

    The ground under a platform in the source level can be many metres below
    the mount. A wheel contact is not a proxy for the feet of a standing or
    crouched passenger. Only update a bay from its own named, flat-field sample.
    """
    # Without a live measurement use the placement evidence. A measured
    # result, even zero penetration, takes precedence over the estimate.
    reference = {v['id']: v.pop('reference_height') for v in pads if 'reference_height' in v}
    if not directory:
        for bay in pads:
            if bay['id'] in reference:
                bay['offset'] = reference[bay['id']]
                bay['y'] = round(68 + bay['offset'], 4)
        return
    report = directory / f'{game}-{name}.log'
    if not report.exists() and not any(v['domain'] == 'F' for v in pads):
        return
    objects = {v['id']: v for v in pads}
    heights = {}
    lines = report.read_text('utf8').splitlines()
    completed = [text for text in lines if text.startswith('SURVEY ')]
    if len(completed) != 1 or 'missing=0' not in completed[0] or any(text.startswith('FAIL ') for text in lines):
        raise ValueError(f'Incomplete station calibration in {report}')
    for line in lines:
        if not line.startswith('FLOOR '):
            continue
        _, slot, target, *tail = line.split()
        bay = objects[slot.split('-')[0]]
        if bay['domain'] != 'F':
            continue
        data = dict(x.split('=', 1) for x in tail)
        if target != bay['target']:
            raise ValueError(f'Unrelated seat measurement {slot} {target}')
        if not int(data['flags']) & 8:
            continue  # Only exterior occupant meshes contribute floor limits.
        low, high, base = (float(data[k]) for k in ('low', 'high', 'anchor'))
        if not np.isfinite([low, high, base]).all() or low > high:
            raise ValueError(f'Invalid seated mesh {slot} {target}')
        surveyed = reference.get(bay['id'], bay['offset'])
        if min(abs(base-bay['offset']), abs(base-surveyed)) > .05:
            if low < -.002:
                raise ValueError(f'Station moved during calibration {slot} {target}')
            continue
        if low < -.002 or bay['id'] in reference:
            heights[bay['id']] = max(heights.get(bay['id'], -np.inf), base-low+.006)
    for code, height in heights.items():
        bay = objects[code]
        bay['offset'] = round(height, 4)
        bay['y'] = round(68 + bay['offset'], 4)
        base = bay['offset'] + bay['bounds'][0][1]
        # Wearable flight equipment attaches to the occupant, not to a post.
        if base > .02 and bay['category'] == 'vcland':
            bay['stand'] = round(base, 4)
