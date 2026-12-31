//
//  TerrainOps.cpp
//  Terrain edits: set/destroy/burn/paint, light and block queries, explosions.
//
//  Split out of Terrain.cpp (CUT.13): a pure move. Shared file-scope state is declared in TerrainInternal.h.
//

#include "Terrain.h"
#include "TerrainInternal.h"
#include "Frustum.h"
#include "Globals.h"
#include "Model.h"
#include "VectorUtil.h"

// The repo-root Lighting.h: the light store's accessors live there.
#include "../Lighting.h"
#include "SignTool.h"
#include "CmdScript.h"
#include "ModScript.h"   // K.4: mod scripts stop with the world
#include "Shadow.h"              // H.2 baked shadows
#include "Precip.h"
#include "Ambient.h"              // AT.7
#include "Clouds.h"              // AT.6 cloud layer + shadows
#include "MpWorld.h"             // MP.3a: the session world (no file behind the window)

// Repo-root Lighting.h is the built one; these explicit decls predate it.
void calculateLighting();
#include "F3Timing.h"
#include "SkyCycle.h"
#include "SkyLook.h"
#include "Weather.h"   // AT.2a: overcast light and sky
#include "PassTimers.h"   // P.1b per-pass instruments
#include "Renderer.h"     // G.5b-6: the terrain passes draw through R::
#include "port/src/shim/foundation/platform_shims.h"   // eden_platform_now_ms
#include "BlockTraits.h"   // K.2-1: per-type behaviour
#include "EdenWorldStore.h"   // MB.2: emod::SMALL_MAX_PER_CHUNK
#include "port/src/seam/ActiveInput.h"   // the controller's vibration
#include <algorithm>
bool calculateLightingSlice();

void Terrain::addToUpdateList(int cx,int cy,int cz){
    if(cy<0||cy>=CHUNKS_PER_COLUMN)return;   // Q.1 F16: threeToOne doesn't wrap cy
     //issue #1 continued
    chunksToUpdate[threeToOne(cx,cy,cz)]=true;
    columnsToUpdate[getColIndex(cx,cz)]=true;
    }

void Terrain::addChunk(TerrainChunk* chunk, int cx,int cy,int cz,bool rebuild){
    // R.2: every path that lands a column's voxels ends here, after pblocks is final --
    // fmh_publishColumn (a saved column or a bundled one) and every TerrainGenerator column.
    // So this is the one place the empty bit is computed from scratch.
    resolveHosts(chunk);   // MB.2: before the empty bit, which an orphan turned to air can change
    tc_refreshTypesEmpty(chunk);
    // OPT.F4: a column whose band landed all-air through a per-voxel path (a generator into a reused slot, an
    // orphan host cleared above) gives its storage back.
    if(chunk->typesEmpty)chunk->dropPlanesIfAir();
    // P.10: and its "no lightbox" memory is forgotten (Lighting.h).
    light_markLanded(cx,cz);
    // AT.2b: the rain cache rescans the column's tops when it next draws (Precip.h).
    Precip::onLanded(cx,cz);
    // B.5b-1a: the slot's old mesh belongs to the column that just left it. Stock re-meshed every
    // landed column within a frame or so, so drawing that mesh at the new pbounds was a brief
    // glitch; now a column landing on the window's outer ring is never meshed (it is data for its
    // inner neighbour), so the old mesh would stay drawn there as a copy of terrain 288 blocks away.
    chunk->dropGeometry();

	if(rebuild){
       addToUpdateList(cx,cy,cz);
       
        
       
             addToUpdateList(cx+1,cy,cz);
        
             addToUpdateList(cx-1,cy,cz);
       
             addToUpdateList(cx,cy,cz+1);
       
             addToUpdateList(cx,cy,cz-1);
	}
}

int g_orphan80=0;
void Terrain::resolveHosts(TerrainChunk* chunk){
    std::vector<SmallHost>& v=chunk->hosts;
    if(!v.empty())
        v.erase(std::remove_if(v.begin(),v.end(),[chunk](const SmallHost& h){return chunk->pblocks[h.idx]!=TYPE_CUSTOM;}),v.end());
    const block8* p=chunk->pblocks;
    for(const void* hit=memchr(p,TYPE_CUSTOM,CHUNK_SIZE3);hit;){
        const int i=(int)((const block8*)hit-p);
        if(!sh_find(v,i)){
            const int x=chunk->pbounds[0]+i/(CHUNK_SIZE*CHUNK_SIZE),z=chunk->pbounds[2]+(i/CHUNK_SIZE)%CHUNK_SIZE,
                      y=chunk->pbounds[1]+i%CHUNK_SIZE;
            chunk->wblocks()[i]=0;   // owned: it held an 80
            chunk->wcolors()[i]=0;
            GBLOCK(x,z,y)=0;
            if(g_orphan80++==0)
                fprintf(stderr,"small blocks: host voxel (%d,%d,%d) has no cells: loaded as air, not marked modified "
                        "(later ones are only counted)\n",x,z,y);
        }
        hit=i+1<CHUNK_SIZE3?memchr(p+i+1,TYPE_CUSTOM,(size_t)(CHUNK_SIZE3-i-1)):NULL;
    }
}

const SmallHost* Terrain::hostAt(int x,int z,int y){
    if(y<0||y>=T_HEIGHT||!isColumnResident(x,z)||GBLOCK(x,z,y)!=TYPE_CUSTOM)return NULL;
    TerrainChunk* chunk=chunkTable[threeToOne(x/CHUNK_SIZE,y/CHUNK_SIZE,z/CHUNK_SIZE)];
    return chunk?sh_find(chunk->hosts,CC(x%CHUNK_SIZE,z%CHUNK_SIZE,y%CHUNK_SIZE)):NULL;
}

bool Terrain::setCell(int x,int z,int y,int m,int cx,int cz,int cy,int type,int paint,std::string* why){
    return editCell(x,z,y,m,cx,cz,cy,type,paint,false,why);
}

bool Terrain::paintCell(int x,int z,int y,int m,int cx,int cz,int cy,int paint,std::string* why){
    return editCell(x,z,y,m,cx,cz,cy,0,paint,true,why);
}

bool Terrain::editCell(int x,int z,int y,int m,int cx,int cz,int cy,int type,int paint,bool paintOnly,std::string* why){
    auto refuse=[why](const char* m){ if(why)*why=m; return false; };
    if(y<0||y>=T_HEIGHT)return refuse("Outside the world");
    if((m!=2&&m!=4)||cx<0||cz<0||cy<0||cx>=m||cz>=m||cy>=m)return refuse("Not a small-block cell");
    if(MpWorld::active())return refuse("Small blocks are single-player only");
    if(type<0||type>=BLOCK_IDS||(type&&!trait_smallCellAllowed(type)))return refuse("That block can't be made small");
    if(paint<0||paint>=256)return refuse("Not a paint colour");
    if(!isColumnResident(x,z))return refuse("That part of the world isn't loaded");
    TerrainChunk* chunk=chunkTable[threeToOne(x/CHUNK_SIZE,y/CHUNK_SIZE,z/CHUNK_SIZE)];
    if(!chunk)return refuse("That part of the world isn't loaded");
    const int idx=CC(x%CHUNK_SIZE,z%CHUNK_SIZE,y%CHUNK_SIZE);
    const int cur=GBLOCK(x,z,y),curPaint=getColor(x,z,y);
    SmallHost h;
    const SmallHost* old=cur==TYPE_CUSTOM?sh_find(chunk->hosts,idx):NULL;
    if(old)h=*old;
    else if(cur==TYPE_CUSTOM||cur==TYPE_NONE)sh_fill(h,m,0,0);
    else if(trait_smallCellAllowed(cur))sh_fill(h,m,cur,curPaint);
    else return refuse("This block can't be split into small blocks");
    h.idx=(uint16_t)idx;
    if(!paintOnly)sh_set(h,m,cx,cz,cy,type,paint);
    else if(!sh_paint(h,m,cx,cz,cy,paint))return false;   // nothing to paint: no refusal, *why stays empty
    int pt=0,pp=0;
    const bool plain=sh_canonical(h,&pt,&pp);
    if(old&&!plain&&sh_same(h,*old))return true;   // nothing changed: the chunk is not marked
    if(plain){
        if(!old&&pt==cur&&(pt==TYPE_NONE||pp==curPaint))return true;   // nothing changed
        updateChunks(x,z,y,pt);   // the choke frees the host's cells
        if(pt)setColor(x,z,y,(color8)pp);
        return true;
    }
    if(!old){
        // A sign or a command block needs the whole block under it (and air has neither).
        if(World::getWorld->fm->trailer()->hasAnchored(TrailerPos::fromTerrainArgs(x,z,y)))
            return refuse("Can't split a block with a sign or command block");
        if(chunk->hosts.size()>=emod::SMALL_MAX_PER_CHUNK)
            return refuse("Too many small blocks here: 256 per 16x16x16 area");
        if(!World::getWorld->fm->prepareSmallBlocks(why))return false;
    }
    sh_put(chunk->hosts,h);
    updateChunks(x,z,y,TYPE_CUSTOM);   // marks the chunk modified and queues the re-mesh, a new host or not
    setColor(x,z,y,0);
    return true;
}

bool Terrain::clearHost(int x,int z,int y){
    if(!hostAt(x,z,y))return false;
    updateChunks(x,z,y,TYPE_NONE);
    return true;
}

bool Terrain::smallCellFree(int x,int z,int y,int m,int cx,int cz,int cy){
    if(y<0||y>=T_HEIGHT||(m!=2&&m!=4)||!isColumnResident(x,z))return false;
    const int cur=GBLOCK(x,z,y);
    if(cur==TYPE_NONE)return true;
    const SmallHost* h=hostAt(x,z,y);
    if(!h)return false;
    const int n=h->n,k=m>=n?1:n/m,f=m>n?m/n:1;   // k host cells per axis under a coarser cell, f cells per host cell when finer
    for(int a=0;a<k;a++)
        for(int b=0;b<k;b++)
            for(int c=0;c<k;c++)
                if(h->type(sh_index(n,m>=n?cx/f:cx*k+a,m>=n?cz/f:cz*k+b,m>=n?cy/f:cy*k+c)))return false;
    return true;
}

bool Terrain::paintHost(int x,int z,int y,int paint){
    const SmallHost* old=hostAt(x,z,y);
    if(!old||paint<0||paint>=256)return false;
    SmallHost h=*old;
    const int c=h.count();
    bool changed=false;
    for(int i=0;i<c;i++)
        if(h.cells[i]&&h.cells[c+i]!=paint){ h.cells[c+i]=(uint8_t)paint; changed=true; }
    if(!changed)return false;
    int pt=0,pp=0;
    if(sh_canonical(h,&pt,&pp)){
        updateChunks(x,z,y,pt);
        if(pt)setColor(x,z,y,(color8)pp);
        return true;
    }
    TerrainChunk* chunk=chunkTable[threeToOne(x/CHUNK_SIZE,y/CHUNK_SIZE,z/CHUNK_SIZE)];
    sh_put(chunk->hosts,h);
    updateChunks(x,z,y,TYPE_CUSTOM);
    setColor(x,z,y,0);
    return true;
}


void Terrain::setLand(int x,int z,int y,int type,bool chunkToo){
	
	if(y<0||y>=T_HEIGHT)return;
   
    const int oldtype=GBLOCK(x,z,y);
    GBLOCK(x,z,y)=type;
    // MB.2, the choke point: every runtime voxel write lands here, so a write of anything but 80 onto a host frees
    // its cells and no path can leave a stale payload behind (TerrainChunk::hosts).
    if(oldtype==TYPE_CUSTOM&&type!=TYPE_CUSTOM){
        TerrainChunk* hc=chunkTable[threeToOne(x/CHUNK_SIZE,y/CHUNK_SIZE,z/CHUNK_SIZE)];
        if(hc&&!hc->hosts.empty())sh_erase(hc->hosts,CC(x%CHUNK_SIZE,z%CHUNK_SIZE,y%CHUNK_SIZE));
    }
    if(!openDoors.empty()&&(blockinfo[oldtype]&IS_DOOR)&&type!=oldtype)   // a door built here later starts shut
        openDoors.erase({x,z,oldtype==TYPE_DOOR_TOP?y-1:y});
    // H.2: every runtime edit lands here (TerrainChunk::setLand forwards both of its branches), so
    // this is where the chunks a caster change re-shades are dirtied (Shadow.h).
    shadow_onSetLand(x,z,y,oldtype,type);
    light_onSetLand(x,z,type);   // P.10: a new lightbox un-forgets its column (Lighting.h)
    Precip::onSetLand(x,z,y,type);   // AT.2b: the rain's column-top cache (returns at once while rain is off)

	if(chunkToo){
        int cx=x/CHUNK_SIZE;
        int cy=y/CHUNK_SIZE;
        int cz=z/CHUNK_SIZE;
        
        TerrainChunk* chunk;
        chunk=chunkTable[threeToOne(cx,cy,cz)];
        if(!chunk){
            return;
            
        }
        
        x-=cx*CHUNK_SIZE;
        y-=cy*CHUNK_SIZE;
        z-=cz*CHUNK_SIZE;
       
        if(TerrainChunk::testNoAlloc&&!chunk->ownsPlanes())const_cast<block8*>(chunk->pblocks)[CC(x,z,y)]=(block8)type;
        else chunk->putBlock(CC(x,z,y),(block8)type);   // OPT.F4: air into an air chunk allocates nothing
        // R.2: a block landing in an all-air chunk must take it off the empty shortcut before the
        // next budget decision. Setting air leaves the bit alone; the rebuild2() scan the edit
        // triggers is what notices a chunk that is now all air (TerrainChunk.h).
        if(type)chunk->typesEmpty=false;
        chunk->modified=true;
        
		
	}
	
}
bool Terrain::setColor(int x,int z,int y, color8 color){
    if(y<0||y>=T_HEIGHT)return false;
    
   
    int cx=x/CHUNK_SIZE;
    int cy=y/CHUNK_SIZE;
    int cz=z/CHUNK_SIZE;
    
    TerrainChunk* chunk;
     chunk=chunkTable[threeToOne(cx,cy,cz)];
    if(!chunk){
        return false;
        
    }
    
    x-=cx*CHUNK_SIZE;
    y-=cy*CHUNK_SIZE;
    z-=cz*CHUNK_SIZE;
    color8 c1=chunk->pcolors[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y];
    if(c1==color) return false;
    chunk->modified=true;
    chunk->putColor(CC(x,z,y),color);
		
    return true;

    
    
}
// A player's or peer's break (blast=false: unbreakable blocks refuse, break particles) or a blast's
// (blast=true: only the golden cube refuses, explode particles after). Paint stays on the air cell
// so a broken TNT's colour reaches its explosion; a door or portal takes its other half with it.
void Terrain::destroyBlock(int x,int z,int y,bool blast){
    int cur=getLandc(x,z,y);
    if(cur==TYPE_CUSTOM){   // MB.4: a size-1 mine or a blast takes the whole host; the debris is its most common cell (MB.6)
        int bt=0,bp=0;
        if(const SmallHost* h=hostAt(x,z,y)){
            int cnt[256]={0},best=-1;
            for(int i=0;i<h->count();i++)if(h->type(i)&&++cnt[h->type(i)]>best){best=cnt[h->type(i)];bt=h->type(i);bp=h->paint(i);}
        }
        clearHost(x,z,y);
        if(bt){if(blast)World::getWorld->effects->addBlockExplode(x,z,y,bt,bp);else World::getWorld->effects->addBlockBreak(x,z,y,bt,bp);}
        return;
    }
    if(blast?cur==TYPE_GOLDEN_CUBE:trait_unbreakable(cur))return;   // K.2-1
    if(blockinfo[cur]&IS_LIQUID)liquids->removeSource(x,z,y,cur);
    int paint=getColor(x,z,y);
    if(!blast)World::getWorld->effects->addBlockBreak(x ,z ,y ,getLand(x ,z ,y),paint);
    if(cur==TYPE_LIGHTBOX){
        void addlight(int xx,int zz,int yy,float brightness,Vector color);
        extern Vector colorTable[256];
        addlight(x,z,y,-1.0f,colorTable[paint]);
        refreshChunksInRadius(x,z,y,light_refreshRadius());
    }
    updateChunks(x ,z ,y ,TYPE_NONE);
    setColor(x,z,y,paint);//adds color attribute back in after updatechunks clears it
    if(blockinfo[cur]&(IS_DOOR|IS_PORTAL)){
        const bool top=(cur==TYPE_DOOR_TOP||cur==TYPE_PORTAL_TOP);
        const int other=top?y-1:y+1;
        updateChunks(x ,z ,other ,TYPE_NONE);
        setColor(x,z,other,paint);
        if(blockinfo[cur]&IS_PORTAL)portals->removePortal(x,top?y:y+1,z);
    }
    if(blast)World::getWorld->effects->addBlockExplode(x ,z ,y ,getLand(x,z,y) ,getColor(x,z,y));
}

bool isOnFire(int x ,int z, int y){
    BurnNode* n=burnList;
    while(n!=NULL){
        if(n->x==x&&n->y==y&&n->z==z){
            return true;
        }
        n=n->next;
    }
    
    return false;
}
void Terrain::burnBlock(int x,int z,int y,bool causedByExplosion){
    if(!isColumnResident(x,z))return;   // B.5b-1b: not past the window edge (it aliases)
	int type=getLandc(x, z, y);
	if(type<0)return;
	if(blockinfo[type]&IS_FLAMMABLE){
		BurnNode* n=burnList;
		while(n!=NULL){
			if(n->x==x&&n->y==y&&n->z==z){
				return;
			}
			n=n->next;
		}
		nburn++;
		
		BurnNode* node=(BurnNode*)malloc(sizeof(BurnNode));
		node->x=x;
		node->y=y;
		node->z=z;
		node->type=type;
		node->mpLit=0;
		if(type==TYPE_TNT||type==TYPE_FIREWORK||blockinfo[type]&IS_BLOCKTNT){
            if((type==TYPE_TNT||blockinfo[type]&IS_BLOCKTNT)&&causedByExplosion){
                
                if(blockinfo[type]&IS_BLOCKTNT){
                    node->life=.5f+randf(.3f);
                }else
                node->life=.5+randf(.3f);
            }
            else
            node->life=4;
		
        }else
			node->life=6;
		node->sid=Resources::getResources->startedBurn(node->life,MakeVector(x+.5f,y+.5f,z+.5f));
		node->time=node->life;	
		
		node->pid=World::getWorld->effects->addFire(x ,z ,y ,0 ,node->life+.3);
		node->next=NULL;
        updateChunks(x,z,y,type);
		
        
		BurnNode* front=burnList;
		if(front!=NULL)
			node->next=front;
		burnList=node;
		
	 }
}
/*0,0,1, //front face
0,0,-1, //back face
-1,0,0, //left face
1,0,0, //right face
0,-1,0, //bot face
0,1,0, //top face	*/
bool isRampFaceSolid[4][6]={
    {false,false,false,true,false,true},
    {true,false,false,false,false,true},
    {false,true,false,false,false,true},
    {false,false,true,false,false,true},
};
bool isSideFaceSolid[4][6]={
    {false,false,true,true,false,false},
    {true,false,false,true,false,false},
    {true,true,false,false,false,false},
    {false,true,true,false,false,false}, 
};
bool isFaceSolid(int x,int z,int y, int d){
    int dx[]={1,0,-1,0,0,0};
    int dz[]={0,1,0,-1,0,0};
    int dy[]={0,0,0,0,-1,1};
    int type=getLandc(x+dx[d],z+dz[d],y+dy[d]);
    if(type>0&&type!=TYPE_NONE){
        if(type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_RAMP4){            
            return isRampFaceSolid[type%4][d];
        }else if(type>=TYPE_STONE_SIDE1&&type<=TYPE_ICE_SIDE4){           
            return isSideFaceSolid[type%4][d];
        }else 
            return true;
    }
    return false;
}
bool Terrain::doorIsOpen(int x,int z,int y){
    if(getLand(x,z,y)==TYPE_DOOR_TOP)y--;
    if(!MpWorld::active())return openDoors.count({x,z,y})!=0;
    const Vector p=World::getWorld->player->pos;
    const float dx=p.x-(x+.5f),dz=p.z-(z+.5f);
    return p.y>=y&&p.y<=y+2&&dx*dx+dz*dz<4;
}
bool Terrain::doorBlocks(int x,int z,int y,DoorPanel* panel){
    if(MpWorld::active()||doorIsOpen(x,z,y))return false;
    const float THICK=.15f;   // a little over what is drawn (0.075)
    const int dir=ABS(getLand(x,z,getLand(x,z,y)==TYPE_DOOR_TOP?y-1:y)-TYPE_DOOR1)%4;   // as the mesher reads it
    *panel={(float)x,x+1.0f,(float)z,z+1.0f};
    if(dir==0)panel->z1=z+THICK;
    else if(dir==1)panel->x0=x+1-THICK;
    else if(dir==2)panel->z0=z+1-THICK;
    else panel->x1=x+THICK;
    return true;
}
bool Terrain::toggleDoor(int x,int z,int y){
    if(getLand(x,z,y)==TYPE_DOOR_TOP)y--;
    const std::array<int,3> door={x,z,y};
    if(!openDoors.erase(door)){
        openDoors.insert(door);
        Resources::getResources->playSound(S_DOOR_OPEN);
        return true;
    }
    // Now shut: open it again if that would catch somebody. A shut door is a whole block to a creature.
    DoorPanel p;
    if(doorBlocks(x,z,y,&p)&&(World::getWorld->player->touches(p.x0,p.x1,p.z0,p.z1,y,y+2)||CreatureTouches(x,x+1,z,z+1,y,y+2))){
        openDoors.insert(door);
        return false;
    }
    Resources::getResources->playSound(S_DOOR_CLOSED);
    return true;
}
// The player's facing as a quadrant 0..3 (doors, portals and ramps turn with it).
int yawQuadrant(){
    int yaw=World::getWorld->player->yaw;
    yaw+=360;
    yaw%=360;
    if(yaw>=45&&yaw<=90+45)return 0;
    if(yaw>90+45&&yaw<=180+45)return 1;
    if(yaw>180+45&&yaw<=270+45)return 2;
    return 3;
}
// t is a *_RAMP1. Two adjacent solid side faces make it the matching *_SIDE corner piece; otherwise
// it faces the player. fullWhenEnclosed (block TNT's side fill): three or more solid sides make it
// the full block instead.
int getRampType(int x,int z,int y, int t, bool fullWhenEnclosed){
    bool sides[4];
    int n=0;
    for(int i=0;i<4;i++){
        sides[i]=isFaceSolid(x,z,y,i);
        if(sides[i])n++;
    }
    if(n==2)
    for(int i=0;i<4;i++){
        if(sides[i]&&sides[(i+1)%4])
            return t+(TYPE_STONE_SIDE1-TYPE_STONE_RAMP1)+i;
    }
    if(fullWhenEnclosed&&n>2){
        if(t==TYPE_STONE_RAMP1)return TYPE_STONE;
        if(t==TYPE_ICE_RAMP1)return TYPE_ICE;
        if(t==TYPE_WOOD_RAMP1)return TYPE_WOOD;
        if(t==TYPE_SHINGLE_RAMP1)return TYPE_SHINGLE;
    }
    return t+yawQuadrant();
}

void Terrain::buildBlock(int x,int z,int y){
    if(World::getWorld->hud->blocktype==TYPE_GOLDEN_CUBE){
        if(World::getWorld->hud->goldencubes<=0)return;
        World::getWorld->hud->goldencubes--;
        Resources::getResources->playSound(S_TREASURE_PLACE);
       
    }
    if(y<0||y>=T_HEIGHT)return;
    int cur=getLandc(x,z,y);
    if((blockinfo[cur]&IS_LIQUID&&getLevel(cur)<4)){
               liquids->removeSource(x,z,y,cur);
    }
	int type=World::getWorld->hud->blocktype;
    if(type==TYPE_WATER||type==TYPE_LAVA)
        liquids->addSource(x,z,y);
    
    
    
    if(type==TYPE_ICE_RAMP1||type==TYPE_STONE_RAMP1||type==TYPE_WOOD_RAMP1||type==TYPE_SHINGLE_RAMP1)
    {
        type=getRampType(x,z,y,type);
        
    }
    if(type==TYPE_DOOR_TOP){
        int boty=y;
        if(getLandc(x,z,y-1)==TYPE_NONE){
            boty=y-1;
        }else if(getLandc(x,z,y+1)==TYPE_NONE){
            boty=y;
        }else return;
        
        updateChunks(x,z,boty+1,TYPE_DOOR_TOP);
        
        setColor(x ,z ,boty+1 , World::getWorld->hud->block_paintcolor );
        
        const int r=yawQuadrant();
        updateChunks(x,z,boty,TYPE_DOOR1+r);
        setColor(x,z,boty,World::getWorld->hud->block_paintcolor);
       
        
        return;
    }else if(type==TYPE_PORTAL_TOP){
        int boty=y;
        if(getLandc(x,z,y-1)==TYPE_NONE){
            boty=y-1;
        }else if(getLandc(x,z,y+1)==TYPE_NONE){
            boty=y;
        }else return;
        
        updateChunks(x ,z ,boty+1 ,TYPE_PORTAL_TOP);
        setColor(x ,z ,boty+1, World::getWorld->hud->block_paintcolor );
        
        const int r=yawQuadrant();
        
        updateChunks(x ,z ,boty ,TYPE_PORTAL1+r);
        setColor(x ,z ,boty , World::getWorld->hud->block_paintcolor );
        
        return; 
    }else if(type==TYPE_LIGHTBOX){
        void addlight(int xx,int zz,int yy,float brightness,Vector color);
       extern Vector colorTable[256];
        addlight(x,z,y,1.0f,colorTable[World::getWorld->hud->block_paintcolor]);
        
        updateChunks(x ,z ,y ,type);
        refreshChunksInRadius(x,z,y,light_refreshRadius());
        setColor(x ,z ,y ,World::getWorld->hud->block_paintcolor );

    }else{
        updateChunks(x ,z ,y ,type);
         setColor(x ,z ,y ,World::getWorld->hud->block_paintcolor );
    }
    
    if(World::getWorld->hud->blocktype==TYPE_GOLDEN_CUBE){
        if(World::getWorld->hud->goldencubes<=0){
            World::getWorld->hud->goldencubes=0;
            World::getWorld->hud->blocktype=TYPE_BRICK;
            World::getWorld->hud->block_paintcolor=0;
        }
    }
}
void Terrain::paintBlock(int x,int z,int y,int color){
    
    int pos[3]={x,y,z};
	int cx,cy,cz;
    int cur=getLandc(x,z,y);
    if(cur==TYPE_CUSTOM){paintHost(x,z,y,color);return;}   // MB.4: a host's paint byte stays 0; its cells take the colour

	if(cur==TYPE_LIGHTBOX){
        int pcolor=getColorc(x,z,y);
        if(setColor(x ,z ,y ,color)){
            
            void addlight(int xx,int zz,int yy,float brightness,Vector color);
            extern Vector colorTable[256];
            addlight(x,z,y,-1.0f,colorTable[pcolor]);
            addlight(x,z,y,1.0f,colorTable[color]);
            refreshChunksInRadius(x,z,y,light_refreshRadius());
            
            
            
            cx=pos[0]/CHUNK_SIZE;
            cy=pos[1]/CHUNK_SIZE;
            cz=pos[2]/CHUNK_SIZE;
            addToUpdateList(cx,cy,cz);
        }
        
        
    }
	if(setColor(x ,z ,y ,color)){
	cx=pos[0]/CHUNK_SIZE;
	cy=pos[1]/CHUNK_SIZE;
	cz=pos[2]/CHUNK_SIZE;
    addToUpdateList(cx,cy,cz);
    }
       if(blockinfo[cur]&IS_PORTAL){
        if(cur==TYPE_PORTAL_TOP){
            
            setColor(x,z,y-1,color);
            portals->paintPortal(x,y,z,color);   // Q.1 F28: (x,y,z) y vertical
            pos[1]--;
            cx=pos[0]/CHUNK_SIZE;
            cy=pos[1]/CHUNK_SIZE;
            cz=pos[2]/CHUNK_SIZE;
            addToUpdateList(cx,cy,cz);
        }else{
            
            setColor(x,z,y+1,color);
            portals->paintPortal(x,y+1,z,color);   // Q.1 F28
            
            pos[1]++;
            cx=pos[0]/CHUNK_SIZE;
            cy=pos[1]/CHUNK_SIZE;
            cz=pos[2]/CHUNK_SIZE;
            addToUpdateList(cx,cy,cz);
            
        }
    }
    if(blockinfo[cur]&IS_DOOR){
        if(cur!=TYPE_DOOR_TOP){
           paintBlock(x,z,y+1,color);
        }
    }
    
}
void Terrain::refreshChunksInRadius(int x,int z,int y,int radius){
    // The chunks holding the centre and the 26 points {-r,0,+r}^3 around it (radius <= CHUNK_SIZE, so
    // that reaches every chunk the radius touches). Marking is idempotent; the order is irrelevant.
    // Division stays C's (toward zero) like the 7 unrolled loops it replaced.
    for(int dx=-1;dx<=1;dx++)
    for(int dy=-1;dy<=1;dy++)
    for(int dz=-1;dz<=1;dz++)
        addToUpdateList((x+dx*radius)/CHUNK_SIZE,(y+dy*radius)/CHUNK_SIZE,(z+dz*radius)/CHUNK_SIZE);
}
void Terrain::updateChunks(int x,int z,int y,int type){
    int pos[3]={x,y,z};
	int cx,cy,cz;
	
    if(type==TYPE_NONE){
        setColor(x,z,y,0);
        SignTool::anchorBecameAir(x,z,y); //D.3c: a live edit to air takes the signs + command block on it
    }
    
    setLand(x,z,y,type,true);
	
    
	cx=pos[0]/CHUNK_SIZE;
	cy=pos[1]/CHUNK_SIZE;
	cz=pos[2]/CHUNK_SIZE;
    addToUpdateList(cx,cy,cz);
    
	
	int cx2,cy2,cz2;
	for(int i=0;i<3;i++){
		pos[i]++;
        
		cx2=pos[0]/CHUNK_SIZE;
		cy2=pos[1]/CHUNK_SIZE;
		cz2=pos[2]/CHUNK_SIZE;
        addToUpdateList(cx2,cy2,cz2);
        
		
		pos[i]-=2;
		cx2=pos[0]/CHUNK_SIZE;
		cy2=pos[1]/CHUNK_SIZE;
		cz2=pos[2]/CHUNK_SIZE;
        addToUpdateList(cx2,cy2,cz2);
		
		pos[i]++;
		
	}
}
bool g_test_no_cell_pair=false;   // --mp-mutate=nopair (FIX.1): setCellState leaves a door/portal partner; fails leg 6h
// MP.3b: factored from CmdScript.cpp's setCell (D.4c), which keeps its refusals and calls this.
void Terrain::setCellState(int x,int z,int y,int type,int color){
    void addlight(int xx,int zz,int yy,float brightness,Vector color);
    extern Vector colorTable[256];
    const int cur=getLand(x,z,y);
    if(cur<0)return;
    const int paint=color<0?0:color;
    if(blockinfo[cur]&IS_LIQUID)liquids->removeSource(x,z,y,cur);
    if(cur==TYPE_LIGHTBOX)addlight(x,z,y,-1.0f,colorTable[getColor(x,z,y)&255]);
    if(type==TYPE_LIGHTBOX)addlight(x,z,y,1.0f,colorTable[paint&255]);
    updateChunks(x,z,y,type);                    // air also drops what hangs on the block
    if(type!=TYPE_NONE||paint)setColor(x,z,y,(color8)paint);
    if(type==TYPE_WATER||type==TYPE_LAVA)liquids->addSource(x,z,y);
    if(cur==TYPE_LIGHTBOX||type==TYPE_LIGHTBOX)refreshChunksInRadius(x,z,y,light_refreshRadius());
    // FX-6: a door or portal half overwritten by something else (a remote mine, a console set) takes
    // its partner half with it, as destroyBlock does; a lone portal top would mesh with a garbage dir.
    const int family=blockinfo[cur]&(IS_DOOR|IS_PORTAL);
    if(family&&!(blockinfo[type]&family)&&!g_test_no_cell_pair){
        const bool top=(cur==TYPE_DOOR_TOP||cur==TYPE_PORTAL_TOP);
        const int py=top?y-1:y+1;
        const int pt=getLand(x,z,py);
        if(pt>0&&(blockinfo[pt]&family)&&((pt==TYPE_DOOR_TOP||pt==TYPE_PORTAL_TOP)!=top))
            updateChunks(x,z,py,TYPE_NONE);
        if(family&IS_PORTAL)portals->removePortal(x,top?y:y+1,z);
    }
}

float calcLight(int x,int z,int y,float shadow,int coord){
    // Stage R / R.3: the brick store (Lighting.h). No brick = no light, which adds exactly the 0.0f
    // the dense array's zero did, so the clamp below sees the same value. The y test is new: every
    // caller passes an in-window y, and the dense index read a NEIGHBOURING strip's light for one
    // that was not (or past the array, at its ends).
    const Vector8* lv=(y>=0&&y<T_HEIGHT)?light_get((x+g_offcx)%T_SIZE,(z+g_offcz)%T_SIZE,y):NULL;
    if(lv){
    if(coord==0)
        shadow+=(float)lv->x/64.0f;
    else if(coord==1)
        shadow+=(float)lv->y/64.0f;
    else if(coord==2)
        shadow+=(float)lv->z/64.0f;
    }
    
    
    
    if(shadow<0)shadow=0;
    if(shadow>1.5f)shadow=1.5f;
    return shadow;
}
// Q.1 F26: all three channels from one light_get (same y-range and [0,1.5] clamps as calcLight).
void calcLight3(int x,int z,int y,float shadow,float out[3]){
    const Vector8* lv=(y>=0&&y<T_HEIGHT)?light_get((x+g_offcx)%T_SIZE,(z+g_offcz)%T_SIZE,y):NULL;
    float a=shadow,b=shadow,c=shadow;
    if(lv){
        a+=(float)lv->x/64.0f;
        b+=(float)lv->y/64.0f;
        c+=(float)lv->z/64.0f;
    }
    out[0]=a<0?0:(a>1.5f?1.5f:a);
    out[1]=b<0?0:(b>1.5f?1.5f:b);
    out[2]=c<0?0:(c>1.5f?1.5f:c);
}
// The light at one voxel of the window, by TOROIDAL index (tx,tz in [0,T_SIZE)), for diagnostics
// (eden_debug_light_state). Answers what calcLight would add, whatever the store looks like.
Vector8 lightAtToroidal(int tx,int tz,int y){
    Vector8 v; v.x=v.y=v.z=0;
    if(y<0||y>=T_HEIGHT)return v;
    const Vector8* lv=light_get(tx,tz,y);
    return lv?*lv:v;
}
bool lightingSweepPending(){ return update_lighting; }
unsigned long long lightStoreBytes(){
    return light_storeBytes();
}
int getLandc2(int x,int z,int y){
    if(y<0||y>=T_HEIGHT)return -1;
    return GBLOCK(x,z,y);
    
    
}
// B.5b-1b. The toroidal arrays alias every column T_SIZE blocks apart onto one slot, so a write
// through GBLOCK/updateChunks to a column that is not resident lands in whichever column IS. Stock's
// dynamics did that at the window edge -- a fire or a flow reaching past it wrote into the opposite
// edge -- and under ring streaming it would write into the column that just landed in a departed
// one's slot. Fire, liquid and explosion spread ask this first. (A node's OWN column is
// dropDynamicsInColumn's job: it is resident by construction until the ring evicts it.)
bool isColumnResident(int x,int z){
    const int cx=x/CHUNK_SIZE,cz=z/CHUNK_SIZE;
    TerrainChunk* c=chunkTablec?chunkTablec[threeToOne(cx,0,cz)]:NULL;
    return c&&c->pbounds[0]==cx*CHUNK_SIZE&&c->pbounds[2]==cz*CHUNK_SIZE;
}
 int getLandc(int x,int z,int y){	
   
	return GBLOCK(x,z,y);
	
}
int getColorc(int x,int z,int y){
    if(y<0||y>=T_HEIGHT)return 0;
	
	int cx=x/CHUNK_SIZE;
	int cy=y/CHUNK_SIZE;
	int cz=z/CHUNK_SIZE;
	TerrainChunk* chunk;
    chunk=chunkTablec[threeToOne(cx,cy,cz)];
	if(!chunk)return 0;
	x-=cx*CHUNK_SIZE;
	y-=cy*CHUNK_SIZE;
	z-=cz*CHUNK_SIZE;
	return chunk->pcolors[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y];
   
}

int Terrain::getLand(int x,int z,int y){
     if(y<0||y>=T_HEIGHT)return -1;
    if(x+g_offcx<0||z+g_offcz<0){
        printg("under/overflow (%d,%d)\n",x,z);
    }
	return GBLOCK_SAFE(x,z,y);
	int cx=x/CHUNK_SIZE;
	int cy=y/CHUNK_SIZE;
	int cz=z/CHUNK_SIZE;
	TerrainChunk* chunk;
     chunk=chunkTable[threeToOne(cx,cy,cz)];
	if(!chunk)return -1;
	x-=cx*CHUNK_SIZE;
	y-=cy*CHUNK_SIZE;
	z-=cz*CHUNK_SIZE;
	return chunk->pblocks[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y];
	
}
int Terrain::getColor(int x,int z,int y){
	if(y<0||y>=T_HEIGHT)return 0;	
	
	int cx=x/CHUNK_SIZE;
	int cy=y/CHUNK_SIZE;
	int cz=z/CHUNK_SIZE;
	TerrainChunk* chunk;
     chunk=chunkTable[threeToOne(cx,cy,cz)];
	if(!chunk)return 0;
	x-=cx*CHUNK_SIZE;
	y-=cy*CHUNK_SIZE;
	z-=cz*CHUNK_SIZE;
	return chunk->pcolors[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y];
	
}
void Terrain::shootFirework(int x,int z,int y){
    fireworks->addFirework(x,y,z,getColor(x,z,y));
    Resources::getResources->playSound(S_FIREWORK_LIFTOFF);
    
    destroyBlock(x ,z,y);
}
// The controller feels a blast as far as it is heard, fading faster than the sound.
static void rumbleBlast(Vector at){
    const float g=Resources::getResources->distanceGain(at,EXPLOSION_SOUND_RANGE);
    eden_pad_rumble(EDEN_RUMBLE_EXPLOSION,g*g);
}
// K.2-3: the BT family's base block (what a block-TNT explosion spawns), from each block's "tnt_map" in the
// stock pack (Classes/ContentPack); 0 = none.
extern "C" int blockTntMap[BLOCK_IDS]={};
void Terrain::blocktntexplode(int x,int z,int y,int btype){
    int color=getColor(x,z,y);
    Resources::getResources->playSoundAt(S_EXPLODE,MakeVector(x+.5f,y+.5f,z+.5f),EXPLOSION_SOUND_RANGE);
    
    Vector v=MakeVector(x+.5f,y+.5f,z+.5f);
    rumbleBlast(v);
    

    
    
    
    
    
    ExplodeModels(v,color);
  
    if(color==0){
         World::getWorld->effects->addCreatureVanish(x+.5f,z+.5f,y+.5f,-1,blockTntMap[btype]);
    }else
    World::getWorld->effects->addCreatureVanish(x+.5f,z+.5f,y+.5f,color,blockTntMap[btype]);
    
    int er=2;
    int boundleft=er;
    int boundright=er;
    int boundforward=er;
    int boundbackward=er;
    int boundtop=er;
    int boundbot=er;
    if(getLand(x-1,z,y)>0) boundleft=0;
    if(getLand(x+1,z,y)>0) boundright=0;
    if(getLand(x,z-1,y)>0) boundforward=0;
    if(getLand(x,z+1,y)>0) boundbackward=0;
    if(y+1==T_HEIGHT||getLand(x,z,y+1)>0) boundtop=0;
    if(y-1<=0||getLand(x,z,y-1)>0) boundbot=0;
    paintBlock(x ,z ,y,color);
   	for(int i=0;i<=er;i++){
        for(int j=x-boundleft;j<=x+boundright;j++){
            for(int k=z-boundforward;k<=z+boundbackward;k++){
                if(!isColumnResident(j,k))continue;   // Q.1 F17
                int yy=er-i;
                
                if(abs(j-x)+abs(k-z)==er*2){
                    if(btype==TYPE_BTICESIDE||btype==TYPE_BTSHINGLESIDE||btype==TYPE_BTWOODSIDE||btype==TYPE_BTSTONESIDE)
                    continue;
                }
                if(y-yy>0&&yy<=boundbot){
                    int type=getLandc(j, k, y-yy);
                    if(type==0){
                        if(!World::getWorld->player->test(j ,y-yy ,k,1)){
                            if(btype==TYPE_BTWATER||btype==TYPE_BTLAVA)
                                liquids->addSource(j,k ,y-yy );
                            updateChunks(j,k ,y-yy ,blockTntMap[btype]);
                             paintBlock(j ,k ,y-yy,color);
                        }
                    }else if(type>0&&blockinfo[type]&IS_BLOCKTNT){
                        burnBlock(j ,k ,y-yy ,true);
                    }
                }
                if(y+yy<T_HEIGHT&&yy<=boundtop){
                    int type=getLandc(j, k, y+yy);
                    
                    if(type==0){
                        if(!World::getWorld->player->test(j ,y+yy,k,1)){
                            if(btype==TYPE_BTWATER||btype==TYPE_BTLAVA)
                                liquids->addSource(j,k ,y+yy );
                            updateChunks(j ,k ,y+yy ,blockTntMap[btype]);
                            paintBlock(j ,k ,y+yy,color);
                        }
                    }else if(type>0&&blockinfo[type]&IS_BLOCKTNT){
                        burnBlock(j ,k ,y+yy ,true);
                    }
                    
                }
                
            }
        }
        
    }
    
    if(btype==TYPE_BTICESIDE||btype==TYPE_BTSHINGLESIDE||btype==TYPE_BTWOODSIDE||btype==TYPE_BTSTONESIDE){
        int bstype=0;
        if(btype==TYPE_BTICESIDE)bstype=TYPE_ICE_RAMP1;
        if(btype==TYPE_BTSHINGLESIDE)bstype=TYPE_SHINGLE_RAMP1;
        if(btype==TYPE_BTWOODSIDE)bstype=TYPE_WOOD_RAMP1;
        if(btype==TYPE_BTSTONESIDE)bstype=TYPE_STONE_RAMP1;
    for(int i=0;i<=er;i++){
        
        for(int j=x-boundleft;j<=x+boundright;j++){
            for(int k=z-boundforward;k<=z+boundbackward;k++){
                if(!isColumnResident(j,k))continue;   // Q.1 F17
                if(abs(j-x)+abs(k-z)!=er*2)continue;
                 
                int yy=er-i;
                
                
                if(y-yy>0&&yy<=boundbot){
                    int type=getLandc(j, k, y-yy);
                    if(type==0){
                        if(!World::getWorld->player->test(j ,y-yy ,k,1)){
                            updateChunks(j,k ,y-yy ,getRampType(j,k,y-yy,bstype,true));
                            paintBlock(j ,k ,y-yy,color);
                        }
                    }else if(type>0&&blockinfo[type]&IS_BLOCKTNT){
                        burnBlock(j ,k ,y-yy ,true);
                    }
                }
                if(y+yy<T_HEIGHT&&yy<=boundtop){
                    int type=getLandc(j, k, y+yy);
                    
                    if(type==0){
                        if(!World::getWorld->player->test(j ,y+yy,k,1)){
                            updateChunks(j ,k ,y+yy ,getRampType(j,k,y+yy,bstype,true));
                            paintBlock(j ,k ,y+yy,color);
                        }
                    }else if(type>0&&blockinfo[type]&IS_BLOCKTNT){
                        burnBlock(j ,k ,y+yy ,true);
                    }
                    
                }
                
            }
        }
        
    }
    }
   
     boundleft=er;
    boundright=er;
    boundforward=er;
     boundbackward=er;
     boundtop=er;
    boundbot=er;
    
   	for(int i=0;i<=er;i++){
        for(int j=x-boundleft;j<=x+boundright;j++){
            for(int k=z-boundforward;k<=z+boundbackward;k++){
                if(!isColumnResident(j,k))continue;   // Q.1 F17
                int yy=er-i;
                
                
                if(y-yy>0&&yy<=boundbot){
                    int type=getLandc(j, k, y-yy);
                    if(type>0&&blockinfo[type]&IS_BLOCKTNT){
                        burnBlock(j ,k ,y-yy ,true);
                    }
                }
                if(y+yy<T_HEIGHT&&yy<=boundtop){
                    int type=getLandc(j, k, y+yy);
                    
                    if(type>0&&blockinfo[type]&IS_BLOCKTNT){
                        burnBlock(j ,k ,y+yy ,true);
                    }
                    
                }
                
            }
        }
        
    }
}

// H.9: the explosion sound follows the blast's majority material. Counts the solid blocks in the same
// sphere the explode() loop visits; glass/crystal/ice >=25% -> mix_glass_crystal, else dirt/sand/grass
// or stone majority picks that sound, anything else (wood, brick, mixed) is tnt_explode_mix.
int Terrain::tntSoundForBlast(int x,int z,int y){
    int dirt=0,stone=0,glass=0,total=0;
    for(int j=x-EXPLOSION_RADIUS;j<=x+EXPLOSION_RADIUS;j++){
        for(int k=z-EXPLOSION_RADIUS;k<=z+EXPLOSION_RADIUS;k++){
            if(!isColumnResident(j,k))continue;
            for(int yy=-EXPLOSION_RADIUS;yy<=EXPLOSION_RADIUS;yy++){
                if((j-x)*(j-x)+(k-z)*(k-z)+yy*yy>EXPLOSION_RADIUS*EXPLOSION_RADIUS)continue;
                if(y+yy<0||y+yy>=T_HEIGHT)continue;
                int t=getLandc(j,k,y+yy);
                if(t<=TYPE_NONE||(blockinfo[t]&IS_LIQUID))continue;
                total++;
                const int g=trait_tntGroup(t);   // K.2-1
                if(g==TRAIT_TNT_DIRT)dirt++;
                else if(g==TRAIT_TNT_STONE)stone++;
                else if(g==TRAIT_TNT_GLASS)glass++;
            }
        }
    }
    if(total==0)return S_EXPLODE;
    if(glass*4>=total)return S_TNT_MIX_GLASS;
    if(dirt*2>total)return S_TNT_DIRT;
    if(stone*2>total)return S_TNT_STONE;
    return S_TNT_MIX;
}
void Terrain::explode(int x,int z,int y){
    
	
    int color=getColor(x,z,y);
    if(color!=0)
         Resources::getResources->playSoundAt(S_GOOP_EXPLODE,MakeVector(x+.5f,y+.5f,z+.5f),EXPLOSION_SOUND_RANGE);
    else
        Resources::getResources->playSoundAt(tntSoundForBlast(x,z,y),MakeVector(x+.5f,y+.5f,z+.5f),EXPLOSION_SOUND_RANGE);
    
    Vector v=MakeVector(x+.5f,y+.5f,z+.5f);
    rumbleBlast(v);
    
    
    ExplodeModels(v,color);
    World::getWorld->effects->addCreatureVanish(x+.5f,z+.5f,y+.5f,color,TYPE_TNT);
    
    bool painting=false;
   
    if(color!=0)painting=true;
   	for(int i=1;i<=EXPLOSION_RADIUS;i++){
		for(int j=x-EXPLOSION_RADIUS;j<=x+EXPLOSION_RADIUS;j++){
			for(int k=z-EXPLOSION_RADIUS;k<=z+EXPLOSION_RADIUS;k++){
				int yy=EXPLOSION_RADIUS-i;

				int ox=j-x;
				int oz=k-z;
				int oy=yy;
				if(ox*ox+oz*oz+oy*oy>EXPLOSION_RADIUS*EXPLOSION_RADIUS)
					continue;
                if(!isColumnResident(j,k))continue;   // B.5b-1b: not past the window edge (it aliases)
                
                const int lo=y-yy, hi=y+yy;
                const bool loOk=lo>=0, hiOk=hi<T_HEIGHT;   // y=0 is the floor: the index would wrap into the next column
                if(painting){
                    if(loOk){
                        int type=getLandc(j,k,lo);
                        if(type!=TYPE_TNT||getColor(j,k,lo)==0)
                            paintBlock(j,k,lo,color);
                    }
                    if(hiOk){
                        int type=getLandc(j,k,hi);
                        if(type!=TYPE_TNT||getColor(j,k,hi)==0)
                            paintBlock(j,k,hi,color);
                    }
                }else{
                    if(loOk){
                        int type=getLandc(j,k,lo);
                        if(blockinfo[type]&IS_FLAMMABLE){
                            if(!isOnFire(j,k,lo))burnBlock(j,k,lo,true);
                        }else if(!trait_blastproof(type)){   // K.2-1
                            destroyBlock(j,k,lo,true);
                        }
                    }
                    if(hiOk){
                        int type=getLandc(j,k,hi);
                        if(blockinfo[type]&IS_FLAMMABLE){
                            if(!isOnFire(j,k,hi))burnBlock(j,k,hi,true);
                        }else if(!trait_blastproof(type)){
                            destroyBlock(j,k,hi,true);
                        }
                    }
                }
            }
        }
    }
}
