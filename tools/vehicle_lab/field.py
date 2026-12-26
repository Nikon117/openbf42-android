# SPDX-License-Identifier: GPL-3.0-or-later
"""Procedural coastal proving field. Coordinates are in BF world metres, north is +Z."""
import collections
import io
import math
from pathlib import Path
import struct

import numpy as np
from PIL import Image, ImageDraw, ImageFont

SIZE = 8192
GROUND = 68
WATER = 64
CENTER = 3072
LANDING = 3848
GOLD = (246, 193, 91)
PALE = (234, 236, 213)
GREEN = (141, 193, 151)
SEA = (99, 189, 202)
INK = (25, 40, 39)
TINT = {'A': GOLD, 'W': GOLD, 'S': SEA, 'T': GREEN, 'G': GREEN, 'F': PALE}


def font(size, bold=True, mono=False):
    candidates = (['consolab.ttf', 'DejaVuSansMono-Bold.ttf'] if mono else
                  ['arialbd.ttf', 'DejaVuSans-Bold.ttf'] if bold else ['arial.ttf', 'DejaVuSans.ttf'])
    for path in candidates:
        try:
            return ImageFont.truetype(path, size)
        except OSError:
            pass
    return ImageFont.load_default(size)


def dds(image):
    stream = io.BytesIO()
    image.convert('RGB').save(stream, format='DDS', pixel_format='DXT1')
    return stream.getvalue()


def write(draw, at, text, size, color=PALE, anchor='mm', mono=False):
    draw.text(at, text, font=font(size, mono=mono), fill=color, anchor=anchor)


def build_field():
    # Raw patch samples increase with world Z, unlike a north-up menu chart.
    z, x = np.mgrid[:1024, :1024].astype(np.float32)*8
    west = x-(384+89*np.sin(z/420)+65*np.sin(z/162)+28*np.sin(z/60))
    east = (4820+54*np.sin(z/324)+29*np.sin(z/84))-x
    south = z-(354+87*np.cos(x/473)+52*np.sin(x/99))
    north = 7470+129*np.sin(x/290)+46*np.cos(x/87)-z
    shore = np.minimum.reduce([west,east,south,north])
    relief = np.clip((1300-x)/740,0,1)*np.clip((west-80)/185,0,1)
    relief += np.clip((z-7250)/148,0,1)*.39
    h = np.minimum(GROUND, WATER+shore*.245)
    h += np.clip(shore/135, 0, 1)*relief*(108+68*np.cos(z/308)+34*np.sin(x/78)+
                       33*np.cos(z/104+x/121)+8*np.sin(z/28)*np.sin(x/32))
    h = np.clip(h, 4, 245)
    # Two small headlands give an unmistakable horizon reference during flight.
    for a,b,rx,rz in [(6592,7424,412,260),(6144,332,265,146)]:
        r = np.hypot((x-a)/rx,(z-b)/rz)
        h = np.maximum(h,np.clip(138-72*r+6*np.sin(x/37)*np.sin(z/60),4,160))
    h = np.round(h).astype('uint8')
    assert np.all(h[592//8:7104//8+1,1408//8:4696//8] == GROUND)
    assert np.max(h[672//8:7024//8,5056//8:7808//8]) < WATER
    # A low-frequency colour map for grass and coastal cliffs.
    noise = np.random.default_rng(1942)
    variation = 10*np.sin(x/124)*np.cos(z/211)+7*np.cos(x/54+z/103)+noise.normal(0,3,h.shape)
    color = np.repeat(variation[...,None],3,axis=2) + np.array([114,132,83])
    color[(h>75)&(h<112)] = np.array([81,112,73]) + variation[(h>75)&(h<112)][:,None]
    color[h>=112] = np.array([121,119,99]) + variation[h>=112][:,None]
    color[h>=174] = np.array([165,159,135]) + variation[h>=174][:,None]
    color[h<68] = np.array([191,169,121]) + variation[h<68][:,None]
    color[h<56] = [71,109,115]
    image = Image.fromarray(np.clip(color,0,255).astype('uint8')).resize((4096,4096),Image.Resampling.BILINEAR)
    draw = ImageDraw.Draw(image)
    # Paved aprons and a driving circuit. Surface IDs come from the original
    # terrain material table (3 grass, 12 rock, 15 paved road, 10 sand).
    materials = Image.new('L', (1024,1024),3)
    ground = ImageDraw.Draw(materials)
    def rect(a,b,c,d,color,mat=None):
        draw.rectangle((round(a/2),round(b/2),round(c/2),round(d/2)),fill=color)
        if mat is not None:
            ground.rectangle((a//8,b//8,c//8,d//8),fill=mat)
    def road(path,width):
        for w,c in ((width+10,(155,149,122)),(width,(93,95,89)),(2,GOLD)):
            draw.line([(x//2,z//2) for x,z in path],fill=c,width=w//2,joint='curve')
        ground.line([(x//8,z//8)for x,z in path],fill=15,width=width//8)
    road([(1360,800),(1360,6872),(1568,7184),(3120,7184),(4480,7184),
          (4696,6856),(4696,856),(4472,560),(1616,560),(1360,800)],24)
    for z0 in (2152,5504):
        road([(1360,z0),(1176,z0+124),(1100,z0+256),(995,z0+424),(996,z0+665),
              (1100,z0+798),(1360,z0+842)],16)
    rect(1344,3560,4712,4136,(118,124,114),15)
    rect(1360,3580,4696,4116,(142,145,133),15)
    for x0 in range(1408,4680,56):
        rect(x0,3580,x0+1,4116,(114,120,112))
    for z0 in range(3600,4120,32):
        rect(1360,z0,4696,z0+1,(119,123,116))
    # Parallel unobstructed runway lanes with threshold bars and touchdown
    # markers. Bays alternate between the two headings, never in tandem.
    for lane in range(-27,28):
        mid = CENTER+56*lane
        asphalt=(80,86,86) if lane%2 else (84,89,89)
        for start,direction in [(4032,1),(3664,-1)]:
            lo,hi=sorted([start,start+direction*3072])
            rect(mid-23,lo,mid+23,hi,asphalt,15)
            for side in (-1,1):
                x0=mid+side*21
                rect(x0,lo,x0+1,hi,(211,205,178))
            for delta in range(114,2960,72):
                z0=start+direction*delta
                rect(mid-1,z0-15,mid+1,z0+15,PALE)
            for side in (-1,1):
                for off in (0,300,600,2950):
                    z0=start+direction*(off+64)
                    x0=mid+side*13
                    rect(x0-3,z0-14,x0+3,z0+14,PALE)
                    if off==0:
                        rect(x0-5,z0-14,x0-5,z0+14,PALE)
                for d in range(140,3060,192):
                    z0=start+direction*d
                    x0=mid+side*24
                    rect(x0-1,z0-2,x0+1,z0+2,GOLD)
    # Main taxiways and central pedestrian corridor.
    for z0 in (3700,3996,LANDING):
        rect(1392,z0-7,4650,z0+7,(85,89,86))
        for offset in (-6,6):
            rect(1392,z0+offset,4650,z0+offset+1,PALE)
        for x0 in range(1392,4648,28):
            rect(x0,z0-1,x0+12,z0+1,GOLD)
    detail = noise.normal(128,9,(256,256))
    detail[:,::128]-=10
    detail[::128,:]-=10
    detail = np.clip(detail,83,176).astype('uint8')
    surface=np.array(materials)
    surface[h>90]=12
    surface[h<68]=10
    files={'Heightmap.raw':h.tobytes(), 'Materialmap.raw':surface.tobytes(),
           'Textures/Detail.dds':dds(Image.fromarray(detail))}
    # Read-only RFA payloads are deduplicated by the archive writer.
    for ix in range(16):
        for iz in range(16):
            tile=image.crop((256*ix,256*iz,256*(ix+1),256*(iz+1)))
            files[f'Textures/Tx{ix:02d}x{iz:02d}.dds']=dds(tile)
    return files


def chart(heightmap, pads):
    heights=np.frombuffer(heightmap,'u1').reshape((1024,1024))[::-1]
    # The game reads the chart north-up. Give water, beaches and contours
    # different tones so the route stays legible under stock HUD icons.
    chart=np.empty((1024,1024,3),np.uint8)
    chart[:]=[57,92,103]
    for low,color in [(25,(64,111,119)),(49,(88,136,139)),(63,(179,166,125)),
                      (67,(118,137,96)),(77,(105,120,85)),(113,(92,107,79)),
                      (146,(78,98,74)),(181,(75,84,69))]:
        chart[heights>=low]=color
    sea=np.logical_and(heights<64,heights>55)
    chart[sea]=[120,155,151]
    image=Image.fromarray(chart)
    draw=ImageDraw.Draw(image)
    def point(x,z):
        return round(x/8),round(1024-z/8)
    for tick in range(0,1024,128):
        draw.line((tick,0,tick,1023),fill=(85,113,100),width=1)
        draw.line((0,tick,1023,tick),fill=(85,113,100),width=1)
    for ix in range(8):
        write(draw,(ix*128+64,28),chr(65+ix),21,(211,219,192))
        write(draw,(22,ix*128+64),str(ix+1),21,(211,219,192))
    draw.line([point(x,z) for x,z in [(1360,800),(1360,6872),(1568,7184),(4480,7184),
          (4696,6856),(4696,856),(4472,560),(1616,560),(1360,800)]],width=4,fill=(201,191,158))
    for xx in range(1560,4648,56):
        for a,b in [(4032,7104),(592,3664)]:
            draw.line([point(xx,a),point(xx,b)],fill=(92,104,90),width=5)
    draw.rectangle((168,508,588,579),fill=(162,158,133))
    for rect in [(295,224,483,273),(295,801,483,850)]:
        draw.rectangle(rect,fill=INK)
        write(draw,((rect[0]+rect[2])//2,rect[1]+25),'RWY  36  N' if rect[1]<400 else 'RWY  18  S',25,GOLD,mono=True)
    for pad in pads:
        x,y=point(pad['x'],pad['z'])
        radius=5 if pad['domain']=='S' else 3
        draw.ellipse((x-radius,y-radius,x+radius,y+radius), fill=TINT[pad['domain']],outline=INK)
    for x,y,label in [(380,467,'FLIGHT  LINE'),(380,620,'MOTOR  POOL'),(811,86,'OUTER  BASIN')]:
        draw.rectangle((x-111,y-21,x+111,y+20),fill=INK)
        write(draw,(x,y),label,23,PALE,mono=True)
    draw.polygon([(953,95),(937,149),(953,139),(970,149)],fill=PALE)
    write(draw,(953,77),'N',24)
    draw.rectangle((756,953,884,960),fill=PALE)
    draw.rectangle((756,953,820,960),fill=GOLD)
    write(draw,(900,958),'1 KM',20,anchor='lm')
    return image


def signage(name,game,pads,files):
    groups=collections.Counter(v['domain'] for v in pads)
    title=name.replace('Test_','').replace('_',' ').upper()
    title={'PARK':'VEHICLE PARK','AIR SEA':'AIR & SEA','GROUND':'GROUND'}.get(title,title)
    map_image=chart(files['Heightmap.raw'],[v for v in pads if not v.get('page')])
    files['Textures/IngameMap.dds']=dds(map_image)
    files['Menu/Briefing.dds']=dds(map_image)
    thumbnail=Image.new('RGB',(256,256),INK)
    thumbnail.paste(map_image.resize((256,256),Image.Resampling.LANCZOS))
    d=ImageDraw.Draw(thumbnail)
    d.rectangle((0,111,255,255),fill=INK)
    d.rectangle((0,111,255,116),fill=GOLD)
    write(d,(14,144),title,29 if len(title)<11 else 25,PALE,'lm')
    write(d,(15,181),f'{len(pads):03d} BAYS  /  0 AI',21,GOLD,'lm',True)
    files['Menu/Thumbnail.dds']=dds(thumbnail.resize((128,128),Image.Resampling.LANCZOS))
    # The standard front-end accepts 4:3 load pictures.
    plate=Image.new('RGB',(1024,768),(25,38,35));d=ImageDraw.Draw(plate)
    for j in range(0,768,32):
        d.line((0,j,1024,j),fill=(30,44,39),width=1)
    for j in range(0,1024,32):
        d.line((j,0,j,768),fill=(30,44,39),width=1)
    d.rectangle((51,53,59,127),fill=GOLD)
    write(d,(83,66),'OPENBF42    /    '+game.upper(),21,GOLD,'lm',True)
    write(d,(80,111),title,50,PALE,'lm')
    write(d,(968,110),'8.192 x 8.192 KM',24,PALE,'rm',True)
    plate.paste(map_image.resize((492,492),Image.Resampling.LANCZOS),(54,162))
    d.rectangle((54,162,545,653),outline=(205,199,158),width=2)
    write(d,(591,191),'INSPECTION FIELD',22,GOLD,'lm',True)
    write(d,(589,258),f'{len(pads):03d}',62 if len(pads)>999 else 82,PALE,'lm',True)
    write(d,(749,270),'VEHICLE BAYS',21,PALE,'lm')
    d.line((590,312,965,312),fill=(89,107,90),width=2)
    line=341
    for k,text in [('A','AIRCRAFT'),('W','FLOATPLANES'),('T','TRACKED'),('G','GROUND'),('F','FIXED'),('S','SHIPS')]:
        if groups[k]:
            write(d,(592,line),k,21,TINT[k],'lm',True)
            write(d,(641,line),text,19,PALE,'lm')
            write(d,(955,line),str(groups[k]),22,PALE,'rm',True)
            line+=30
    d.line((590,516,965,516),fill=(89,107,90),width=2)
    write(d,(592,543),'0 BOTS    /    3 SEC RESPAWN',21,GOLD,'lm',True)
    write(d,(592,575),'RUNWAYS   18/36   3072 M',21,PALE,'lm',True)
    files['Menu/Field.dds']=dds(plate)
    text='Choose a vehicle by number or name using the button at the top of the screen.'
    desc=f'{len(pads)} bays. No bots. Use the top vehicle list to enter. Replacements in 3 seconds.'
    files['Menu/Init.con']=f"""Game.setLocalized 0
Game.setAlliedSkirmish "{text}"
Game.setAxisSkirmish "{text}"
Game.setAlliedObjectives "{desc}"
Game.setAxisObjectives "{desc}"
Game.setMultiplayerBriefingObjectives "{desc}"
Game.setMultiplayerBriefingMapType "VEHICLE PARK"
Game.setLoadPicture ../../Bf1942/Levels/{name}/Menu/Field.dds
"""


def board_mesh(index, width, height):
    vertices=[];indices=[]
    cx=(index%4)*128;cy=(index//4)*64
    def quad(points, normal, uv):
        start=len(vertices)
        for p,t in zip(points,uv):
            vertices.append((*p,*normal,t[0]/512,t[1]/512))
        indices.extend([start,start+1,start+2,start,start+2,start+3])
    def face(left,right,low,top,z,sign,uv):
        quad([(left,top,z),(right,top,z),(right,low,z),(left,low,z)],(0,0,sign),uv)
    w=width/2
    high=height+.55
    texture=[(cx+2,cy+2),(cx+126,cy+2),(cx+126,cy+62),(cx+2,cy+62)]
    face(-w,w,.55,high,-.033,-1,texture)
    face(w,-w,.55,high,.033,1,texture)
    for side in (-1,1):
        p=side*w*.74
        face(p-width*.017,p+width*.017,0,.56,0,-1,[(cx+5,cy+4)]*4)
    mat=b'park'
    out=struct.pack('<2I6f4I',9,0,-w,0,-.034,w,high,.034,0,1,1,len(mat))+mat
    out+=bytes(12)+struct.pack('<6I',4,0,32,len(vertices),len(indices),0)
    out+=b''.join(struct.pack('<8f',*v) for v in vertices)
    out+=struct.pack('<'+'H'*len(indices),*indices)
    return out


def boards(pads,files):
    parts=[]
    placements=[]
    for start in range(0,len(pads),32):
        sheet=Image.new('RGB',(512,512),INK)
        draw=ImageDraw.Draw(sheet)
        atlas=f'ob42_park_{start//32:02d}'
        for i,v in enumerate(pads[start:start+32]):
            x0,y0=128*(i%4),64*(i//4)
            color=TINT[v['domain']]
            draw.rectangle((x0+2,y0+2,x0+125,y0+61),fill=INK,outline=color,width=3)
            write(draw,(x0+64,y0+24),v['id'],37,color,mono=True)
            text=v['label'].replace('_',' ').upper()
            if len(text)>17:
                text=text[:16]+'.'
            write(draw,(x0+64,y0+49),text,12 if len(text)<15 else 10,PALE,mono=True)
            mark='ob42_'+v['id']
            wet=v['domain'] in 'SW'
            width=6 if wet else 4.3 if v['domain']=='A' else 2.9
            files['StandardMesh/'+mark+'.sm']=board_mesh(i,width,width*.45)
            files['StandardMesh/'+mark+'.rs']=f"""subshader "park" "StandardMesh/Default"
{{
    texture "texture/{atlas}";
    lighting false;
    twosided true;
}}"""
            parts.append(f"""GeometryTemplate.create StandardMesh {mark}
GeometryTemplate.file {mark}
ObjectTemplate.create SimpleObject {mark}
ObjectTemplate.geometry {mark}
""")
            sign=1 if v.get('yaw')==0 else -1
            lo,hi=v['bounds']
            side=-1 if v['x']<CENTER else 1
            distance=max(abs(lo[0]),abs(hi[0]))+width/2+1.5
            x=v['x']+side*max(distance, 5)
            z=v['z']+sign*min(0,lo[2])
            if v['domain']=='A':
                x=v['x']+side*24
                z=v['z']-sign*14
            placements.append(f"""Object.create {mark}
Object.absolutePosition {x:.3f}/{WATER if wet else GROUND}/{z:.3f}
Object.rotation 0/0/0
""")
        files[f'Texture/{atlas}.dds']=dds(sheet)
    files['OpenBF42/Boards.con']=''.join(parts)
    files['StaticObjects.con']=''.join(placements)
    files['Init.con']+='\nrun OpenBF42/Boards.con\n'


def mount_stands(pads, files):
    """Visual supports for freestanding displays from raised emplacements.

    Keep these in the training scenery, out of the vehicle hierarchy, just
    like the bay signs. The mesh has no control, collision or spawn nodes.
    """
    for pad in pads:
        if not pad.get('stand'):
            continue
        h = pad['stand']
        low, high = pad['bounds']
        rx = min(.34, max(.17, (high[0]-low[0])*.43))
        rz = min(.34, max(.17, (high[2]-low[2])*.43))
        vertices = []
        indices = []

        def quad(points, normal):
            i = len(vertices)
            for p in points:
                vertices.append((*p, *normal, .5/512, .5/512))
            indices.extend([i,i+1,i+2,i,i+2,i+3])

        def box(y0, y1, x, z):
            for sign in (-1, 1):
                quad([(sign*x,y0,-z),(sign*x,y1,-z),(sign*x,y1,z),(sign*x,y0,z)],(sign,0,0))
                quad([(-x,y0,sign*z),(-x,y1,sign*z),(x,y1,sign*z),(x,y0,sign*z)],(0,0,sign))
            quad([(-x,y1,-z),(x,y1,-z),(x,y1,z),(-x,y1,z)],(0,1,0))

        edge = min(.065, h*.23)
        box(0, edge, rx, rz)
        box(edge, h-edge, rx*.65, rz*.65)
        box(h-edge, h+.002, rx, rz)
        name = 'ob42_stand_'+pad['id']
        material = b'pedestal'
        data = struct.pack('<2I6f4I',9,0,-rx,0,-rz,rx,h+.002,rz,0,1,1,len(material))+material
        data += bytes(12)+struct.pack('<6I',4,0,32,len(vertices),len(indices),0)
        data += b''.join(struct.pack('<8f',*v) for v in vertices)
        files['StandardMesh/'+name+'.sm'] = data+struct.pack('<'+'H'*len(indices),*indices)
        files['StandardMesh/'+name+'.rs'] = '''subshader "pedestal" "StandardMesh/Default"
{
    texture "texture/ob42_park_00";
    lighting true;
    twosided true;
}'''
        files['OpenBF42/Boards.con'] += f'''GeometryTemplate.create StandardMesh {name}
GeometryTemplate.file {name}
ObjectTemplate.create SimpleObject {name}
ObjectTemplate.geometry {name}
'''
        files['StaticObjects.con'] += f'''Object.create {name}
Object.absolutePosition {pad["x"]}/{GROUND}/{pad["z"]}
Object.rotation {pad["yaw"]}/0/0
'''
