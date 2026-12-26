# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline placement check. Requires component_test exports, not Android code.

Reconstruct rotation as column-vector Ry @ Rx @ Rz, then compose parent and
child using NumPy in double precision. This avoids using the game's float
matrix routines as their own oracle. The command stream is already expanded
by the game; separate fixture tests exercise CON scope and command selection.
"""
import argparse
import itertools
import json
import re
from pathlib import Path

import numpy as np

import catalogue


def axes(text):
    answer = []
    # PC 0x0041ad50: formatted float, one formatted character, repeat.
    # The extraction target is reused for all axes. Splitting on '/' alone
    # would accept an additional separator as part of a number.
    for axis in range(3):
        part = re.match(r'\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)', text)
        if not part:
            break
        answer.append(float(part[1]))
        tail = text[part.end():].lstrip()
        if not tail:
            break
        text = tail[1:]
    if not answer:
        raise ValueError(text)
    return answer+[answer[-1]]*(3-len(answer))


def rotations(v):
    if not any(v):
        return np.eye(3)
    angles=np.deg2rad(v)
    a,b,c=np.cos(angles)
    u,w,t=np.sin(angles)
    yaw=np.array([[a,0,u],[0,1,0],[-u,0,a]])
    pitch=np.array([[1,0,0],[0,b,-w],[0,w,b]])
    roll=np.array([[c,-t,0],[t,c,0],[0,0,1]])
    return yaw @ pitch @ roll


def commands(path,shared=False):
    with path.open(encoding='latin1') as f:
        for row in f:
            if shared and not row.startswith('objects/'):
                continue
            fields=row.rstrip('\r\n').split('\t')
            if len(fields)>=3 and fields[2].startswith('objecttemplate.'):
                yield fields[0],int(fields[1]),fields[2][15:],fields[3:]


def project(stream):
    parents={}
    display={}
    frames={}
    current=None
    index=0
    for file,line,prop,words in stream:
        if prop=='create' and len(words)==2:
            key=catalogue.normal(words[1])
            current=None
            if key not in parents:
                parents[key]=current=[]
                frames[key]=[]
        elif prop=='active' and len(words)==1:
            key=catalogue.normal(words[0])
            current=parents.get(key)
        elif current is None:
            continue
        elif prop in ('setvisibledummyprojectiletemplate','visibledummyprojectiletemplate') and len(words)==1:
            display[key]=catalogue.normal(words[0])
        elif prop=='addfirearmsposition' and len(words)==2:
            frames[key].append((words[0],file,line))
        elif prop=='addtemplate' and len(words)==1:
            index=len(current)
            current.append([catalogue.normal(words[0]),np.eye(4),file,line])
        elif prop=='setactivetemplate' and len(words)==1:
            if re.fullmatch(r'\d+',words[0]) and int(words[0])<len(current):
                index=int(words[0])
        elif prop in ('setposition','setrotation') and len(words) in (1,2):
            # Formatted integer extraction consumes the numeric prefix only.
            at=index
            if len(words)==2:
                token=re.match(r'[-+]?\d+',words[1])
                if not token:
                    continue
                at=int(token[0])
            if 0<=at<len(current):
                try:
                    vec=axes(words[0])
                except ValueError:
                    continue
                if prop=='setposition':
                    current[at][1][:3,3]=vec
                else:
                    current[at][1][:3,:3]=rotations(vec)
    generated={}
    for owner,target in display.items():
        generated[owner]=[]
        for pos,file,line in frames[owner] or [('0/0/0','',0)]:
            pose=np.eye(4)
            pose[:3,3]=axes(pos)
            generated[owner].append([target,pose,file,line])
    return parents,generated


def compare(poses, local, shared, sources, planned):
    expected,generated=project(itertools.chain(commands(local),commands(shared,True)))
    seen=catalogue.models(poses)
    audits={v['target']:v for v in planned}
    rows=[]
    for name,bay in audits.items():
        path,nodes=seen[name]
        original=sources[bay['map']][bay['label']][1]
        actual=[]
        appended={}
        mismatch=0
        reference_errors=0
        max_local=max_model=max_position=0.
        for i,node in enumerate(nodes):
            # Remove the map library only for comparison with donor identifiers.
            row=node[:]
            row[3]=re.sub(r'^lib\d+_', '',row[3])
            if i>=len(original) or row!=original[i]:
                mismatch+=1
            raw=node.index('|')+1
            member=int(node[raw])
            parent=int(node[1])
            pose=np.eye(4)
            if parent>=0:
                key=nodes[parent][3]
                if member==-1:
                    # Automatically appended display nodes follow the
                    # explicit children and carry a translation-only pose.
                    families=generated.get(key,())
                    member=appended.get(parent,0)
                    appended[parent]=member+1
                else:
                    families=expected.get(key,())
                if member<0 or member>=len(families):
                    reference_errors+=1
                else:
                    label,pose,_,_=families[member]
                    if label!=node[3] and not re.fullmatch(re.escape(label)+r'\d+',node[3]):
                        reference_errors+=1
            measured=np.eye(4)
            measured[:3,3]=np.array(node[19:22],float)
            measured[:3,:3]=np.array(node[raw+1:raw+10],float).reshape((3,3)).T
            max_local=max(max_local,float(np.max(np.abs(pose-measured))))
            combined=pose if parent<0 else actual[parent] @ pose
            actual.append(combined)
            stored=np.array(node[10:19],float).reshape((3,3)).T
            scale=np.array(node[raw+10:raw+13],float)
            max_model=max(max_model,float(np.max(np.abs(combined[:3,:3]*scale-stored))))
            max_position=max(max_position,float(np.max(np.abs(combined[:3,3]-np.array(node[7:10],float)))))
        rows.append({'bay':bay['id'],'name':name,'nodes':len(nodes),'source':path,
            'donorDifferences':mismatch+max(0,len(original)-len(nodes)),
            'memberDifferences':reference_errors,'maxRelative':max_local,
            'maxBasis':max_model,'maxPosition':max_position})
    return rows


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('projected',type=Path)
    parser.add_argument('maps',type=Path)
    parser.add_argument('captures',type=Path)
    parser.add_argument('output',type=Path)
    parser.add_argument('--side',default='allied')
    args=parser.parse_args()
    output={}
    for index in sorted((args.maps/'inventory').glob('*.json')):
        game=index.stem
        plans=json.loads(index.read_text('utf8'))
        meta=args.projected.name+'-'+game+'-'
        candidates=sorted(args.projected.glob(meta+'*-cq.nodes'))
        base=next(f for f in candidates if any(s.startswith('objects/') for s,_ in catalogue.models(f).values()))
        sources={(f.name[len(meta):-len('-cq.nodes')] if f!=base else ''):catalogue.models(f) for f in candidates}
        for name,objects in plans.items():
            prefix=f'{args.captures.name}-{game}-{name}-{args.side}'
            rows=compare(args.captures/(prefix+'.placed'),args.captures/(prefix+'.tsv'),base.with_suffix('.tsv'),sources,objects)
            output[game+'/'+name]=rows
    rows=sum(output.values(),[])
    problems=[r for r in rows if r['donorDifferences'] or r['memberDifferences'] or r['maxRelative']>.0001
              or r['maxBasis']>.0001 or r['maxPosition']>.001]
    print('Checked',len(rows),'bays,',sum(r['nodes'] for r in rows),'nodes, issues',len(problems))
    for key in ('maxRelative','maxBasis','maxPosition'):
        worst=max(rows,key=lambda r:r[key])
        print(key,worst[key],worst['name'])
    for r in problems[:6]:
        print(r['name'],r['donorDifferences'],r['memberDifferences'],r['maxRelative'],r['maxPosition'])
    args.output.write_text(json.dumps(output,indent=1,ensure_ascii=False),encoding='utf8')
    if problems:
        raise SystemExit(1)


if __name__=='__main__':
    main()
