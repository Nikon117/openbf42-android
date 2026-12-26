# SPDX-License-Identifier: GPL-3.0-or-later
"""Include level-specific assemblies whose *root* comes from common data."""
from collections import Counter
import hashlib
from pathlib import Path
import re

import catalogue as cat


def fingerprint(nodes, declarations):
    """A selected numbered leaf is not a separate authored mount.

    Only compare a different numeric suffix as equivalent when the exact
    parent and slot explicitly use setRandomGeometries, and the resulting
    leaf carries no mesh or other physical, visible, or seat differences.
    """
    digest = hashlib.sha256()
    slots = {}
    for n in nodes:
        fields = list(n)
        if n[4:6] == ['-', '-'] and n[1] != '-1' and n[3][-1:].isdigit():
            parent = nodes[int(n[1])][3]
            if parent not in slots:
                variants = {}
                children = []
                index = -1
                for _, _, op, args in declarations.get((cat.O, parent), ()):
                    if op == 'addtemplate' and len(args) == 1:
                        index = len(children)
                        children.append(cat.normal(args[0]))
                    elif op == 'setactivetemplate' and len(args) == 1 and args[0].isdigit():
                        index = int(args[0])
                    elif op == 'setrandomgeometries' and args and args[0].isdigit():
                        at = int(args[1]) if len(args) == 2 and args[1].isdigit() else index
                        if 0 <= at < len(children):
                            variants[at] = (children[at], int(args[0]))
                slots[parent] = variants
            token = int(n[n.index('|') + 1])
            if token in slots[parent]:
                stem, number = slots[parent][token]
                suffix = n[3][len(stem):]
                if n[3].startswith(stem) and suffix.isdigit() and 1 <= int(suffix) <= number:
                    fields[3] = stem
        digest.update(('\t'.join(fields) + '\n').encode('utf8'))
    return digest.digest()


def extend(items, libraries, singles, common, placed, stack, single_common=None):
    """Append distinct spawned variants from separate mode projections.

    The scene captures contain resolved models beside the actual dispatched
    commands. Project only explicitly redefined or extended paths. A change
    to an instrument, mantle, radar, crew or gun can leave a root untouched.
    """
    from collections import ChainMap
    global_models = cat.models(common)
    shared = cat.definitions(cat.script_rows(common.with_suffix('.tsv'), ''))
    parents = cat.inherited_edges(shared)
    # Conditional sections of common scripts are evaluated separately for
    # solo and Conquest. Store only different command blocks in the solo
    # overlay. The playable field still runs a single no-bot round.
    alternate = {}
    if single_common:
        source = cat.definitions(cat.script_rows(single_common.with_suffix('.tsv'), ''))
        for key, block in source.items():
            old = shared.get(key)
            if old is None or len(block) != len(old) or any(a[2:] != b[2:] for a,b in zip(block, old)):
                alternate[key] = block
        del source
    single_defs = ChainMap(alternate, shared)
    single_parents = cat.inherited_edges(single_defs) if alternate else parents
    base = {v['label']: v for v in items if not v['map']}
    declared = {(v['map'], v['label'], bool(v.get('single'))) for v in items}
    original = {}
    report = []
    # Additional team and co-op captures use separate definitions even
    # when the map and root have already been seen in single player.
    for single, mode, library in [(False, 'cq', libraries), (True, 'sp', singles),
                                  (True, 'coop', singles), (True, 'axis', singles)]:
        if library is None:
            continue
        common_for_mode = single_defs if single else shared
        links = single_parents if single else parents
        seq = len(library)
        extra = mode in ('coop', 'axis')
        if mode == 'sp' and alternate:
            for _, local, _ in library.values():
                for key, block in alternate.items():
                    if key not in local or local[key] == shared.get(key):
                        local[key] = block
                cat.propagate(local, common_for_mode, links)
        for file in sorted((Path(placed) / mode).glob('*.nodes')):
            level = file.stem
            donor = mode+'@'+level if extra else level
            variants = []
            for key, (source, nodes) in cat.models(file).items():
                if key not in base or source.startswith('bf1942/levels/'):
                    continue
                if (donor, key, single) in declared or nodes == global_models[key][1]:
                    continue
                variants.append((key, nodes))
            if not variants:
                continue
            if donor in library:
                prefix, local, available = library[donor]
            else:
                seq += 1
                prefix = ('sp' if single else '') + f'lib{seq:02d}_'
                local = cat.level_definitions(file.with_suffix('.tsv'), level, common_for_mode, links)
                if single and alternate:
                    for ref, block in alternate.items():
                        local.setdefault(ref, block)
                    cat.propagate(local, common_for_mode, links)
                available = cat.local_files(stack, level)
                library[donor] = (prefix, local, available)
            for key, nodes in variants:
                if key not in original:
                    original[key] = {fingerprint(global_models[key][1], shared): base[key]['target']}
                signature = fingerprint(nodes, ChainMap(local, shared))
                if signature in original[key]:
                    report.append((level, mode, key, original[key][signature], 'shared'))
                    continue
                if (cat.O, key) not in local:
                    report.append((level, mode, key, '', 'unexplained'))
                    continue
                v = dict(base[key])
                counts = Counter(n[2] for n in nodes)
                bounds = cat.bounds(nodes)
                if bounds is None or not counts['entrypoint'] or not counts['camera']:
                    report.append((level, mode, key, '', 'no active position'))
                    continue
                low, high = bounds
                size = max(abs(low[0]), abs(low[2]), abs(high[0]), abs(high[2]))
                v.update(target=prefix+key, map=level, single=single, inherited=True,
                         nodes=len(nodes), entries=counts['entrypoint'], cameras=counts['camera'],
                         springs=counts['spring'], bounds=[low.tolist(), high.tolist()],
                         radius=max(6, int(size)+2), samples=1)
                v.pop('order', None)
                v.pop('fixture_floor', None)
                floor = cat.fixture_floor(nodes, v['domain'])
                if floor is not None:
                    v['fixture_floor'] = floor
                if extra:
                    v['branch'] = mode
                items.append(v)
                declared.add((donor, key, single))
                report.append((level, mode, key, v['target'], 'distinct'))
                original[key][signature] = v['target']
    return report
