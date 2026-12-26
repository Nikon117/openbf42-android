# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate optional, mod-scoped OpenBF42 vehicle inspection fields from installed data."""
from pathlib import Path
import argparse
import csv
import catalogue
import field as landscape
import json
import re

from archives import Archive, write_level

PROJECT = Path(__file__).resolve().parents[2]
MODS = PROJECT.parent / 'Mods'
BUILD = PROJECT / 'build/android'
LEVEL_DIR = Path('Archives/bf1942/levels')
WORLD = 8192
LAND = 68
WATER = 64
BASE_X, BASE_Z = 3072, 3848


def environment(game, name):
    original = Archive(MODS / 'bf1942' / LEVEL_DIR / 'Bocage.rfa')
    path = 'bf1942/levels/bocage/'
    init = original.text(path+'init.con')
    scripts = init
    donor = MODS / game / LEVEL_DIR / 'Bocage.rfa'
    if donor.exists():
        custom = Archive(donor)
        if path+'init.con' in custom.files:
            scripts = custom.text(path+'init.con')
    team = '\n'.join(s.strip() for s in scripts.splitlines() if s.strip().lower().startswith(
        ('game.setteamskin ', 'game.setkit ', 'texturemanager.alternativepath ')))
    global_settings = '\n'.join(s.strip() for s in init.splitlines() if s.strip().lower().startswith(
        ('renderer.', 'shadow.', 'water.', 'shadermanager.setdefault')))
    global_settings = global_settings.replace('0.6/0.6/0.63', '.18/.32/.39')
    start = f"""{global_settings}
Game.setViewDistance 1350
Game.spawnPlayers 1
{team}
run Init/SkyAndSun
run Init/Terrain
game.setBeforeSpawnCameraPosition 1 {BASE_X}/125/{BASE_Z-70}
game.setBeforeSpawnCameraPosition 2 {BASE_X}/125/{BASE_Z-70}
"""
    terrain = original.text(path+'init/terrain.con').replace('2048', str(WORLD))
    terrain = re.sub('(?i)bocage', name, terrain)
    for prop, value in {'yScale': 1, 'waterLevel': WATER, 'seaFloorLevel': 0, 'lodDistance': 1350, 'materialSize': 1024}.items():
        terrain = re.sub(rf'(?im)^GeometryTemplate\.{prop}\s+\S+', f'GeometryTemplate.{prop} {value}', terrain)
    return {'Init.con': start, 'Init/Terrain.con': terrain,
            'Init/SkyAndSun.con': original.read(path+'init/skyandsun.con'),
            'WaterShader.rs': original.read(path+'watershader.rs'),
            'StaticObjects.con': 'rem Test field'}


def placement(name, x, y, z, yaw=0, pitch=0, roll=0):
    return f'Object.create {name}\nObject.absolutePosition {x}/{y}/{z}\nObject.rotation {yaw}/{pitch}/{roll}\n'


def level_scripts(pads):
    mode = """Game.setNumberOfTickets 1 9999
Game.setNumberOfTickets 2 9999
Game.setTicketLostPerMin 1 0
Game.setTicketLostPerMin 2 0
Game.timeToNextWave 1
run Conquest/SpawnPointManagerSettings
run Conquest/SoldierSpawnTemplates
run Conquest/SoldierSpawns
run Conquest/ObjectSpawnTemplates
run Conquest/ControlPointTemplates
if v_arg1 == host
run Conquest/ObjectSpawns
run Conquest/ControlPoints
endIf
"""
    single = 'game.maxNrOfPlayers 1\nrun Conquest host'
    files = {'Conquest.con': mode, 'GameTypes/Conquest.con': mode,
             'SinglePlayerAllied.con': single, 'SinglePlayerAxis.con': single}
    groups = bases = flags = players = starts = ''
    for side, x in [(1, BASE_X-14), (2, BASE_X+14)]:
        groups += f"""SpawnPointManager.group {side}
SpawnPointManager.groupTeam {side}
SpawnPointManager.groupIcon test1.tga
"""
        bases += f"""ObjectTemplate.create ControlPoint ParkBase{side}
ObjectTemplate.setControlPointName Hangar{side}
ObjectTemplate.radius 8
ObjectTemplate.team {side}
ObjectTemplate.spawnGroupId {side}
ObjectTemplate.objectSpawnerId {side}
ObjectTemplate.areaValue 0
ObjectTemplate.timeToGetControl 9999
ObjectTemplate.timeToLoseControl 9999
ObjectTemplate.unableToChangeTeam 1
"""
        flags += placement('ParkBase'+str(side), x, LAND, BASE_Z-10)
        players += f"""ObjectTemplate.create SpawnPoint ParkStart{side}
ObjectTemplate.setSpawnRotation 0/0/0
ObjectTemplate.setSpawnPositionOffset 0/0/0
ObjectTemplate.setSpawnPreventionDelay 0
ObjectTemplate.setSpawnId {side}
ObjectTemplate.setGroup {side}
"""
        starts += placement('ParkStart'+str(side), x, LAND+.12, BASE_Z)
    objects = placements = ''
    index = 'id\tvehicle\tlabel\tmap\tx\ty\tz\n'
    for v in pads:
        key, target, x, y, z = (v[k] for k in ('id', 'target', 'x', 'y', 'z'))
        # A separately displayed carrier mount still needs the constraint
        # normally supplied by the deck. Its own child spawners are untouched.
        hold = 'ObjectTemplate.holdObject 1\n' if v.get('held') else ''
        objects += f"""ObjectTemplate.create ObjectSpawner Park{key}
ObjectTemplate.setObjectTemplate 0 {target}
{hold}ObjectTemplate.MinSpawnDelay 3
ObjectTemplate.MaxSpawnDelay 3
ObjectTemplate.SpawnDelayAtStart 0
ObjectTemplate.TimeToLive 3600
ObjectTemplate.Distance 14000
ObjectTemplate.Radius 14000
ObjectTemplate.DamageWhenLost 0
ObjectTemplate.MaxNrOfObjectSpawned 1
"""
        placements += placement('Park'+key, x, y, z, v.get('yaw',0), v.get('pitch',0), v.get('roll',0))+'Object.setTeam 0\n'
        index += f"{key}\t{target}\t{v.get('label', target)}\t{v.get('map') or '-'}\t{x}\t{y}\t{z}\n"
    files['OpenBF42/VehiclePark.tsv'] = index
    for file, data in zip(['SpawnPointManagerSettings', 'ControlPointTemplates', 'ControlPoints',
                           'SoldierSpawnTemplates', 'SoldierSpawns', 'ObjectSpawnTemplates', 'ObjectSpawns'],
                          [groups, bases, flags, players, starts, objects, placements]):
        files['Conquest/'+file+'.con'] = data
    return files


def generate(dest, game, name, pads, field, libraries, mounted):
    files = dict(field)
    files.update(environment(game, name))
    files.update(level_scripts(pads))
    landscape.signage(name, game, pads, files)
    imports, script = catalogue.library(libraries, pads, name, mounted)
    files.update(imports)
    if script:
        files['Init.con'] += script+'\n'
    landscape.boards(pads,files)
    landscape.mount_stands(pads,files)
    path = dest/game/LEVEL_DIR/(name+'.rfa')
    write_level(path, files)
    print(game, name, len(pads), path.stat().st_size, flush=True)


def main():
    global MODS
    parser = argparse.ArgumentParser()
    parser.add_argument('game', nargs='+')
    parser.add_argument('--mods', type=Path, default=MODS)
    parser.add_argument('--dest', type=Path, default=BUILD/'Training')
    parser.add_argument('--measurements', type=Path)
    parser.add_argument('--clearances', type=Path)
    parser.add_argument('--rider-clearances', type=Path)
    parser.add_argument('--audit', type=Path, required=True)
    parser.add_argument('--projected', type=Path, required=True)
    parser.add_argument('--samples', type=Path, nargs='*', default=[])
    args = parser.parse_args()
    MODS = args.mods
    field = landscape.build_field()
    args.audit.mkdir(parents=True, exist_ok=True)
    for game in args.game:
        if not re.fullmatch('[A-Za-z0-9._-]+', game) or game in ('.', '..'):
            raise ValueError(game)
        candidates, inventory, libraries, mounted = catalogue.survey(MODS, args.projected, args.samples, game)
        result = {}
        for name, objects in catalogue.distribute(candidates).items():
            pads = catalogue.layout(objects)
            catalogue.apply_measurements(pads, args.measurements, game, name)
            catalogue.apply_clearances(pads, args.clearances, game, name)
            catalogue.apply_rider_clearances(pads, args.rider_clearances, game, name)
            generate(args.dest, game, name, pads, field, libraries, mounted)
            result[name] = pads
        assert 0 < len(result) <= 4 and sum(map(len, result.values())) == len(candidates)
        (args.audit/(game+'.json')).write_text(json.dumps(result, indent=1), encoding='utf8')
        with (args.audit/(game+'.csv')).open('w', encoding='utf-8-sig', newline='') as table:
            writer = csv.writer(table)
            writer.writerow(['map', 'id', 'source', 'nodes', 'entries', 'cameras', 'observed', 'role'])
            writer.writerows(inventory)


if __name__ == '__main__':
    main()
