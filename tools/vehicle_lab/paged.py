# SPDX-License-Identifier: GPL-3.0-or-later
"""Three training fields with independently loadable groups of actual spawns."""
from collections import Counter, defaultdict
from pathlib import Path
import argparse
import csv
import json
import math

import build_maps as maps
import catalogue as cat
import field
from archives import write_level

SECTIONS = {'Test_Air_Sea': 'AWS', 'Test_Ground': 'TG', 'Test_Weapons': 'F'}


def chunks(entries, limit, cost):
    group = []
    size = 0
    for item in entries:
        n = item['nodes']
        if group and (len(group) >= limit or size + n > cost):
            yield group
            group = []
            size = 0
        group.append(item)
        size += n
    if group:
        yield group


def batches(items, domains):
    # Keep common versions together. Spread capital ships across the
    # airfield pages instead of loading a harbour full of carrier decks.
    def ordered(kinds):
        group = [v for v in items if v['domain'] in kinds]
        group.sort(key=lambda v: (v.get('order', 99999), not bool(v['samples']),
                                  v['map'], v['label']))
        return group
    if domains == 'AWS':
        air = list(chunks(ordered('A'), 54, 6000))
        sea = list(chunks(ordered('SW'), 20, 5000))
        for i in range(max(len(air), len(sea))):
            yield (air[i] if i < len(air) else []) + (sea[i] if i < len(sea) else [])
    else:
        for kind in domains:
            yield from chunks(ordered(kind), 62 if kind == 'T' else 86, 4800)


def place_group(group):
    # Aircraft never face the vehicle rows. A centre aisle gives the
    # selected player room to exit, even on a fully occupied field.
    counts = Counter()
    for v in group:
        kind=v['domain']
        # Only the test field substitutes for a missing platform or an
        # equipment deployment projectile. Never edit a vehicle template.
        if (kind == 'F' or v.get('held')) and v.get('fixture_floor', v['offset']) > v['offset']+.1:
            v['offset'] = v['fixture_floor']
        rowtype='water' if kind in 'SW' else 'air' if kind=='A' else 'land'
        i=counts[rowtype]
        counts[rowtype]+=1
        if rowtype=='water':
            row,col=divmod(i,5)
            x=5360+col*480
            z=3850+(row//2+1)*560*(-1 if row%2 else 1)
            y=maps.WATER
            yaw=0
        elif rowtype=='air':
            side=i%2
            pair=i//2
            x=3072+(pair//2+1)*110*(1 if pair%2 else -1)
            z=3664 if side else 4032
            y=maps.LAND
            yaw=180 if side else 0
        else:
            # Outsize batteries and rail-mounted equipment need their own
            # strip away from the small bays.
            if v['radius']>28:
                index=counts['wide']
                counts['wide']+=1
                row,col=divmod(index,5)
                x=1610+col*686
                z=2990-row*660
            else:
                row,col=divmod(i,18)
                x=3072+(col//2*74+37)*(1 if col%2 else -1)
                z=3848+(row//2*80+48)*(-1 if row%2 else 1)
            y=maps.LAND
            yaw=180 if row%2 else 0
        v.update(x=x,z=z,y=round(y+v['offset'],4),yaw=yaw)
    maps.catalogue.apply_measurements(group,None,'','')
    # Make sure that no two actual stands overlap. The aerial runways
    # and the water basin are checked independently.
    for i,v in enumerate(group):
        for b in group[:i]:
            if abs(b['y']-v['y'])>200:
                continue
            required=v['radius']+b['radius']
            if math.hypot(b['x']-v['x'],b['z']-v['z'])<required and max(v['radius'],b['radius'])>28:
                raise ValueError(('Overlapping bays',v['label'],b['label'],required))


def paired_services(pads, libraries):
    # A temporary PCO can rely on a co-located depot owned by the building,
    # not by the PCO itself. Use the exact repair filter and require the
    # spawner and depot to share an authored location on that same parent.
    import audit_pose
    result = []
    for donor in sorted({cat.donor_id(v) for v in pads if v['map']}):
        owner, decls, _ = libraries[donor]
        timed = set()
        for pad in pads:
            if cat.donor_id(pad) != donor:
                continue
            fields = {prop: args[0] for _,_,prop,args in decls[cat.O,pad['label']] if args}
            try:
                if (float(fields.get('criticaldamage',0)) > float(fields.get('hitpoints',0)) and
                        float(fields.get('hplostwhilecriticaldamage',0)) > 0):
                    timed.add(pad['label'])
            except ValueError:
                continue  # The game interprets non-literal console fields.
        if not timed:
            continue
        spawn, depots = defaultdict(set), defaultdict(set)
        for (family,key), block in decls.items():
            if family != cat.O:
                continue
            kind = cat.normal(block[0][-1][0])
            for _,_,prop,args in block:
                if kind == 'objectspawner' and prop in ('setobjecttemplate','objecttemplate') and args:
                    target = cat.normal(args[-1])
                    if target in timed:
                        spawn[target].add(key)
                if kind == 'supplydepot' and prop == 'addvehicletype' and len(args)==4:
                    target = cat.normal(args[0])
                    if target in timed and float(args[2])>0:
                        depots[target].add(key)
        parents,_ = audit_pose.project((f,n,c,list(a)) for (family,key),block in decls.items()
                                      if family==cat.O for f,n,c,a in block)
        for pad in pads:
            label = pad['label']
            if cat.donor_id(pad)!=donor or label not in timed:
                continue
            matches = set()
            for children in parents.values():
                mounts = [pose for key,pose,_,_ in children if key in spawn[label]]
                for key,pose,_,_ in children:
                    if key in depots[label] and any((pose==p).all() for p in mounts):
                        matches.add(key)
            if matches:
                pad['services'] = sorted(matches)
                for name in pad['services']:
                    result.append(maps.placement(owner+name,pad['x'],pad['y'],pad['z'],
                                                 pad['yaw'],pad['pitch'],pad.get('roll',0)))
    return ''.join(result)


def origin_name(v):
    level = v['map'] or '-'
    if v.get('single'):
        level += '_'+v.get('branch', v.get('scenario', 'sp')).upper()
    return level


def make_page(game,base,name,pads,libraries,mounted):
    services=paired_services(pads,libraries)
    files=maps.environment(base,name)
    files.update(maps.level_scripts([dict(v, map=origin_name(v)) for v in pads]))
    imports,script=cat.library(libraries,pads,name,mounted)
    files.update(imports)
    if script:
        files['Init.con']+=script+'\n'
    field.boards(pads,files)
    field.mount_stands(pads,files)
    files['StaticObjects.con']+=services
    return files


def build(game, dest, audit, items, libraries, mounted, singles=None, only=None):
    stack=cat.providers(maps.MODS,game)
    base=next(root.name for root in stack if (root/cat.LEVELS/'Bocage.rfa').exists())
    terrain=field.build_field()
    audit.mkdir(exist_ok=True,parents=True)
    for name,domains in SECTIONS.items():
        if only and name not in only:
            continue
        ids=Counter()
        pages=[]
        used=set()
        for inherited,solo,library in [(False,False,libraries),(False,True,singles),
                                       (True,False,libraries),(True,True,singles)]:
            if library is None:
                continue
            for group in batches([v for v in items if bool(v.get('single'))==solo and
                                 bool(v.get('inherited'))==inherited],domains):
                for pad in group:
                    k=pad['domain']
                    ids[k]+=1
                    if ids[k]>2047:
                        raise ValueError('Park code exceeds touch field')
                    pad.update(page=len(pages),id=f'{k}{ids[k]:03d}')
                    if pad['target'] in used:
                        raise ValueError('Duplicate target '+pad['target'])
                    used.add(pad['target'])
                place_group(group)
                pages.append(group)
        if not pages:
            continue
        allrows=[v for group in pages for v in group]
        manifest='id\tlabel\tmap\tpage\tair\n'
        result=dict(terrain)
        for page,pads in enumerate(pages):
            for v in pads:
                origin=origin_name(v)
                manifest+=f"{v['id']}\t{v['label']}\t{origin}\t{page}\t{int(v.get('air_start',False))}\n"
            files=make_page(game,base,name,pads,singles if pads[0].get('single') else libraries,mounted)
            if page:
                files['Textures/IngameMap.dds']=field.dds(field.chart(terrain['Heightmap.raw'],pads))
            prefix=f'OpenBF42/Pages/{page}/' if page else ''
            for path,data in files.items():
                if page and data==result.get(path):
                    continue
                result[prefix+path]=data
        field.signage(name,game,allrows,result)
        result['OpenBF42/Directory.tsv']=manifest
        dst=dest/game/cat.LEVELS/(name+'.rfa')
        write_level(dst,result)
        (audit/(name+'.json')).write_text(json.dumps(pages,ensure_ascii=False,indent=1),encoding='utf8')
        print(name,len(pages),len(allrows),dict(ids),dst.stat().st_size,flush=True)


def layout_items(items, folder):
    """Reuse measured placements without making a saved layout the inventory."""
    indexed = {(v['target'], v['map']): v for v in items}
    if len(indexed) != len(items):
        raise ValueError('Duplicate live template in projected inputs')
    selected = []
    for name, domains in SECTIONS.items():
        path = folder/(name+'.json')
        if not path.is_file():
            continue
        for batch in json.loads(path.read_text(encoding='utf8')):
            for saved in batch:
                key = saved['target'], saved['map']
                row = indexed.pop(key, None)
                if row is None:
                    raise ValueError('Unknown or duplicate layout entry '+str(key))
                if row['domain'] not in domains or any(row.get(k) != saved.get(k) for k in
                        ('nodes','label','domain','entries','cameras','springs','bounds','branch')):
                    raise ValueError('Template changed, remeasure '+str(key))
                # Recompute all model and service references from the active
                # archives. Keep only placement calibration and stable order.
                for k in ('air_clearance','air_start','ground_cover','held','measured','offset',
                          'order','pitch','roll','samples','stand','waterline'):
                    if k in saved:
                        row[k] = saved[k]
                selected.append(row)
    if indexed:
        raise ValueError(f'Layout omits {len(indexed)} templates, including {next(iter(indexed))}')
    return selected


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('mod')
    parser.add_argument('--mods',type=Path,default=maps.MODS)
    parser.add_argument('--projected',type=Path,required=True)
    parser.add_argument('--solo',type=Path)
    parser.add_argument('--placed',type=Path)
    parser.add_argument('--solo-common',type=Path)
    parser.add_argument('--samples',type=Path,nargs='*',default=[])
    parser.add_argument('--dest',type=Path,default=maps.BUILD/'Training')
    parser.add_argument('--audit',type=Path,required=True)
    parser.add_argument('--layout',type=Path)
    args=parser.parse_args()
    maps.MODS=args.mods
    items,_,libraries,mounted=cat.survey(maps.MODS,args.projected,args.samples,args.mod)
    single=None
    if args.solo:
        more,_,single,_=cat.survey(maps.MODS,args.solo,args.samples,args.mod)
        common = {(x['map'],x['label']) for x in items}
        snapshots = {}
        for v in more:
            level = v['map']
            if not level:
                continue
            if (level,v['label']) in common:
                if level not in snapshots:
                    snapshots[level] = tuple(cat.models(folder/f'{folder.name}-{args.mod}-{level}-cq.nodes')
                                             for folder in (args.projected,args.solo))
                regular, solo = snapshots[level]
                # Different sockets or cameras can have the same node count.
                if regular[v['label']][1] == solo[v['label']][1]:
                    continue
            v.update(single=True,target='sp'+v['target'])
            items.append(v)
        single={k:('sp'+v[0],v[1],v[2]) for k,v in single.items()}
    if args.placed:
        import variants
        base = next(f for f in sorted(args.projected.glob('*.nodes'))
                    if any(src.startswith('objects/') for src,_ in cat.models(f).values()))
        report = variants.extend(items,libraries,single,base,args.placed,cat.providers(maps.MODS,args.mod),args.solo_common)
        args.audit.mkdir(exist_ok=True,parents=True)
        with (args.audit/'variants.csv').open('w',encoding='utf8',newline='') as f:
            writer=csv.writer(f)
            writer.writerow(['level','mode','name','resolved','status'])
            writer.writerows(report)
        if any(r[-1]=='unexplained' for r in report):
            raise ValueError('Unresolved level-specific assembly. Check variants.csv')
        coop_only = {f.stem for f in (args.placed/'sp').glob('*.log')
                     if any(line.strip().lower() == 'level_script coop.con'
                            for line in f.read_text('utf8',errors='replace').splitlines())}
        for v in items:
            if v.get('single') and v['map'] in coop_only:
                v['scenario'] = 'coop'
    if args.layout:
        items = layout_items(items, args.layout)
    build(args.mod,args.dest,args.audit,items,libraries,mounted,single)


if __name__=='__main__':
    main()
