# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a self-contained script fixture, independent of commercial archives."""
import sys
from pathlib import Path

from archives import write_archive


def build(output):
    prefix='bf1942/levels/matrix/'
    files={
        'bf1942/game/init.con':'rem fixture',
        'objects/custom/trainer.con':"""ObjectTemplate.create SimpleObject lower
ObjectTemplate.create SimpleObject upper
ObjectTemplate.create SimpleObject mirror
ObjectTemplate.create Bundle carrier
ObjectTemplate.addTemplate lower
ObjectTemplate.setPosition 1/2/3
ObjectTemplate.addTemplate upper
ObjectTemplate.setPosition 4/5/6
ObjectTemplate.setActiveTemplate 0
ObjectTemplate.setActiveTemplate 9
ObjectTemplate.setPosition 8/9/10
ObjectTemplate.setPosition broken 0
ObjectTemplate.setPosition 11/12/13 1
ObjectTemplate.setRotation 31/9/-4 1
ObjectTemplate.addTemplate mirror
ObjectTemplate.setPosition invalid 2
ObjectTemplate.setPosition 9/8/7 2
ObjectTemplate.create PlayerControlObject first
ObjectTemplate.addTemplate carrier
ObjectTemplate.setPosition 1/0/2
ObjectTemplate.setRotation 90/0/0
ObjectTemplate.create PlayerControlObject second
ObjectTemplate.addTemplate carrier
ObjectTemplate.setPosition 0/3/1
ObjectTemplate.create SimpleObject Marker
ObjectTemplate.addTemplate carrier
ObjectTemplate.setPosition 4/5/1
ObjectTemplate.create PlayerControlObject Third
ObjectTemplate.addTemplate mirror
ObjectTemplate.setPosition 100/0/0
""",
        'objects/extra.pack/unit.con':"""ObjectTemplate.create PlayerControlObject chosen
ObjectTemplate.addTemplate lower
var v_mode
game.gameMode -> v_mode
if v_mode == GMSingle
    ObjectTemplate.setPosition 1/0/0
else
    ObjectTemplate.setPosition 2/0/0
endIf
include ../parts/pivot
run ../parts/position 22/23/24
if v_missing == true
    ObjectTemplate.addTemplate missing_first
    if 1
        ObjectTemplate.addTemplate missing_second
    endIf
else
    ObjectTemplate.addTemplate missing_third
endIf
ObjectTemplate.addTemplate upper
ObjectTemplate.setPosition 6/7/8
""",
        'objects/parts/pivot.inc':"""ObjectTemplate.addTemplate mirror
ObjectTemplate.setRotation -5.004/-5.384-/0.473
""",
        'objects/parts/position.inc': 'rem Not independently mounted',
        'objects/parts/position.con':"""if v_noarg == 1
    ObjectTemplate.setPosition v_arg1
endIf
""",
        prefix+'init.con':"""ObjectTemplate.create PlayerControlObject Third
ObjectTemplate.addTemplate lower
ObjectTemplate.setPosition 5/4/3
""",
        prefix+'staticobjects.con':"""Object.create Marker
Object.absolutePosition 33/44/55
Object.rotation 0/0/0
""",
        prefix+'conquest.con':"""Game.setNumberOfTickets 1 100
Game.setNumberOfTickets 2 100
Game.setTicketLostPerMin 1 0
Game.setTicketLostPerMin 2 0
run GroupSetup
run Declarations
if v_arg1 == host
    run Common
    run Extra/Other v_arg1
endIf
""",
        prefix+'groupsetup.con':"""SpawnPointManager.group 3
SpawnPointManager.groupTeam 2
ObjectTemplate.create SpawnPoint ServiceGate
ObjectTemplate.setSpawnId 1
ObjectTemplate.setGroup 3
Object.create ServiceGate
Object.absolutePosition 30/0/40
""",
        prefix+'declarations.con':"""ObjectTemplate.create ObjectSpawner Bay1
ObjectTemplate.setObjectTemplate 0 first
ObjectTemplate.create ObjectSpawner Bay2
ObjectTemplate.setObjectTemplate 0 second
ObjectTemplate.create ObjectSpawner Bay3
ObjectTemplate.setObjectTemplate 0 chosen
ObjectTemplate.create ObjectSpawner Bay4
ObjectTemplate.setObjectTemplate 0 third
""",
        prefix+'common.con':"""if v_arg1 == host
    Object.create Bay1
    Object.absolutePosition 10/20/30
    Object.create Bay2
    Object.absolutePosition 40/50/60
endIf
""",
        prefix+'extra/other.con':"""if v_arg1 == host
    Object.create Bay3
    Object.absolutePosition 70/80/90
    include last
endIf
""",
        prefix+'extra/last.inc':"""Object.create Bay4
Object.absolutePosition 100/110/120
""",
        prefix+'conquest/objectspawns.con':"""rem Deliberately uncalled. Must not shadow the actual script.
Object.create invalid_bay
"""}
    write_archive(output,files)


if __name__=='__main__':
    build(Path(sys.argv[1]))
