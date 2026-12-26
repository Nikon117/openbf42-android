// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/mesh/tiled_mesh.hpp"

namespace bf::bfnav::mesh {
Tile buildOne(const Source& src,int x,int z){
    rcContext ctx(false);
    const float pad=src.border*src.cs;
    float lo[3]={x*src.size-pad,src.bottom,z*src.size-pad};
    float hi[3]={(x+1)*src.size+pad,src.top,(z+1)*src.size+pad};
    const int count=src.width+2*src.border;
    const int climb=int(std::floor(src.agent.climb/src.ch));
    const int height=int(std::ceil(src.agent.height/src.ch));
    const float slope=std::cos(src.agent.slope*.01745329252f);
    // The four corners of neighbouring voxels hit the same metre cells.
    // Decode each RFA pixel once per tile, retaining the padded border
    // used for cross-tile contours and the 1 mm edge guard.
    const int firstX=int(std::floor(lo[0]))-1,firstZ=int(std::floor(lo[2]))-1;
    const int stride=int(std::ceil(hi[0]))+2-firstX;
    std::vector<unsigned char> allowed;
    if(src.mask){
        const int lines=int(std::ceil(hi[2]))+2-firstZ;
        allowed.resize(size_t(stride)*lines);
        bool open=false;
        for(int j=0;j<lines;++j){
            const int v=firstZ+j;
            if(v<0||v>=src.ground.worldSize)continue;
            for(int i=0;i<stride;++i){
                const int u=firstX+i;
                if(u>=0&&u<src.ground.worldSize&&!src.mask->pixel(uint32_t(u),uint32_t(v))){
                    allowed[j*stride+i]=1;
                    open=true;
                }
            }
        }
        if(!open)return {};
    }
    rcHeightfield field;
    demand(rcCreateHeightfield(&ctx,field,count,count,lo,hi,src.cs,src.ch),"Tile heightfield failed");
    auto raster=[&](V3 a,V3 b,V3 c){
        const V3 n=simd_cross(b-a,c-a);
        const float n2=simd_length_squared(n);if(n2<1.e-10f)return;
        // The source uses mixed winding. Slopes, low ceilings and ledges
        // are filtered by the voxel spans before any polygon is admitted.
        const unsigned char area=n.y*n.y>=slope*slope*n2?RC_WALKABLE_AREA:RC_NULL_AREA;
        const float p[]={a.x,a.y,a.z},q[]={b.x,b.y,b.z},r[]={c.x,c.y,c.z};
        demand(rcRasterizeTriangle(&ctx,p,q,r,area,field,climb),"Tile rasterization failed");
    };
    const auto& g=src.ground;
    const float step=float(uint32_t(g.worldSize)/g.side);
    auto lower=[&](float v){return std::max(0,int(std::floor(v/step)));};
    auto upper=[&](float v){return std::min(int(g.side),int(std::ceil(v/step)));};
    auto vertex=[&](int i,int j){
        const float u=step*i,v=step*j;return V3{u,g.facetedCollisionSurfaceAt(u,v).height,v};
    };
    for(int j=lower(lo[2]);j<upper(hi[2]);++j)
        for(int i=lower(lo[0]);i<upper(hi[0]);++i){
            const auto a=vertex(i,j),b=vertex(i+1,j),c=vertex(i,j+1),d=vertex(i+1,j+1);
            if((i^j)&1){raster(a,c,b);raster(d,b,c);}
            else{raster(a,c,d);raster(a,d,b);}
        }
    for(auto index:src.colliders[z*src.across+x])
        for(const auto& f:src.collision->faces(index,src.agent.detailed())->triangles){
            if(src.agent.vehicle&&f.material==110)continue;
            raster(f.a,f.b,f.c);
        }
    rcFilterLowHangingWalkableObstacles(&ctx,climb,field);
    rcFilterLedgeSpans(&ctx,height,climb,field);
    rcFilterWalkableLowHeightSpans(&ctx,height,field);
    if(g.waterLevel!=-1){
        for(int j=0;j<count;++j)for(int i=0;i<count;++i){
            const auto u=lo[0]+(i+.5f)*src.cs,v=lo[2]+(j+.5f)*src.cs;
            if(u<0||v<0||u>=g.worldSize||v>=g.worldSize)continue;
            const float limit=g.waterLevelAt(u,v)-src.agent.depth;
            for(auto* p=field.spans[j*count+i];p;p=p->next)
                if(lo[1]+p->smax*src.ch<limit)p->area=RC_NULL_AREA;
        }
    }
    if(!rcGetHeightFieldSpanCount(&ctx,field))return {};
    rcCompactHeightfield compact;
    demand(rcBuildCompactHeightfield(&ctx,height,climb,field,compact),"Compact field failed");
    demand(rcErodeWalkableArea(&ctx,src.radius,compact),"Body clearance failed");
    // The RFA already accounts for the agent footprint. Intersect the
    // legal pivot mask after geometric erosion so we never inflate it twice.
    if(src.mask)for(int j=0;j<count;++j)for(int i=0;i<count;++i){
        const auto& cell=compact.cells[j*count+i];
        if(!cell.count)continue;
        const float u=lo[0]+(i+.5f)*src.cs,v=lo[2]+(j+.5f)*src.cs;
        // Contour vertices land on voxel boundaries. A legal center can
        // still lie next to a forbidden integer cell. Check the entire
        // voxel plus a numerical guard, not a second body-radius erosion.
        auto valid=[&](float a,float b){
            return allowed[(int(std::floor(b))-firstZ)*stride+(int(std::floor(a))-firstX)]!=0;
        };
        const float edge=.5f*src.cs+.001f;
        if(valid(u-edge,v-edge)&&valid(u+edge,v-edge)&&valid(u-edge,v+edge)&&valid(u+edge,v+edge))continue;
        for(unsigned n=0;n<cell.count;++n)compact.areas[cell.index+n]=RC_NULL_AREA;
    }
    demand(rcBuildDistanceField(&ctx,compact)&&rcBuildRegions(&ctx,compact,src.border,12,160),
           "Navigation region build failed");
    rcContourSet contours;
    demand(rcBuildContours(&ctx,compact,src.mask?.35f:1.15f,24,contours),"Navigation contours failed");
    if(!contours.nconts)return {};
    rcPolyMesh mesh;
    demand(rcBuildPolyMesh(&ctx,contours,DT_VERTS_PER_POLYGON,mesh),"Tile polygon build failed");
    if(!mesh.npolys)return {};
    demand(mesh.nverts<65535,"Tile vertex index overflow");
    std::unique_ptr<rcPolyMeshDetail,decltype(&rcFreePolyMeshDetail)> holder(rcAllocPolyMeshDetail(),rcFreePolyMeshDetail);
    demand(bool(holder),"Tile detail allocation failed");
    auto& detail=*holder;
    demand(rcBuildPolyMeshDetail(&ctx,mesh,compact,src.cs*6,src.ch,detail),"Tile detail failed");
    for(int i=0;i<mesh.npolys;++i){mesh.flags[i]=1;mesh.areas[i]=0;}
    dtNavMeshCreateParams data{};
    data.verts=mesh.verts;data.vertCount=mesh.nverts;
    data.polys=mesh.polys;data.polyAreas=mesh.areas;data.polyFlags=mesh.flags;
    data.polyCount=mesh.npolys;data.nvp=mesh.nvp;
    data.detailMeshes=detail.meshes;data.detailVerts=detail.verts;data.detailVertsCount=detail.nverts;
    data.detailTris=detail.tris;data.detailTriCount=detail.ntris;
    data.walkableHeight=src.agent.height;data.walkableClimb=src.agent.climb;data.walkableRadius=src.agent.radius;
    data.tileX=x;data.tileY=z;data.cs=src.cs;data.ch=src.ch;
    dtVcopy(data.bmin,mesh.bmin);dtVcopy(data.bmax,mesh.bmax);data.buildBvTree=true;
    Tile out;out.polygons=mesh.npolys;
    for(int j=src.border;j<count-src.border;++j)for(int i=src.border;i<count-src.border;++i){
        const auto& cell=compact.cells[j*count+i];int valid=0;
        for(unsigned k=0;k<cell.count;++k)valid+=compact.areas[cell.index+k]!=RC_NULL_AREA;
        out.layers+=valid>1;
    }
    unsigned char* bytes=nullptr;
    demand(dtCreateNavMeshData(&data,&bytes,&out.bytes),"Detour tile serialization failed");
    out.buffer.reset(bytes);
    return out;
}
}
