//
//  TerrainChunk.m
//  prototype
//
//  Created by Ari Ronen on 10/18/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//

#include "TerrainChunk.h"
#include "F3Timing.h"

#include "Liquids.h"
#include "Terrain.h"
#include "Geometry.h"
#include "SkyCycle.h"
#include "Shadow.h"   // H.2 baked shadows
#include "BlockTraits.h"   // K.2-1: per-type behaviour



extern Vector colorTable[256];
static Terrain* ter;

// Stage R / R.2: the empty-chunk shortcut (TerrainChunk.h, typesEmpty). g_empty_shortcut is the
// kill switch and the A/B lever: FALSE restores the old scheduling exactly (the bit is still kept,
// nothing reads it). g_empty_selfcheck makes rebuild2() run the full scan on a chunk the bit calls
// empty and count the ones that were not (must stay 0). Both written only by diagnostics exports
// (port/src/harness/probes.cpp) and read only on the main thread.
bool g_empty_shortcut = true;
bool g_empty_selfcheck = false;
int  g_empty_selfcheck_runs = 0;
int  g_empty_selfcheck_stale = 0;


extern int16_t cubeTexture[];
extern int16_t liquidTexture[2*6*6];
extern int16_t side2ShortVertices[3*6*6];
extern int16_t side3ShortVertices[3*6*6];
extern int16_t side4ShortVertices[3*6*6];
extern int16_t side2Texture[2*6*6];
extern int16_t side3Texture[2*6*6];
extern int16_t side4Texture[2*6*6];
extern int16_t side1Texture[2*6*6];
extern int16_t side1ShortVertices[3*6*6];
extern int16_t ramp1ShortVertices[3*6*6];
extern int16_t ramp2ShortVertices[3*6*6];
extern int16_t ramp3ShortVertices[3*6*6];
extern int16_t ramp4ShortVertices[3*6*6];
extern int16_t ramp2Texture[2*6*6];
extern int16_t ramp3Texture[2*6*6];
extern int16_t ramp4Texture[2*6*6];
extern int16_t ramp1Texture[2*6*6];
extern int16_t cubeShortVertices[3*6*6];
extern int16_t liquidCube[3*6*6];
extern uint8_t cubeColors[3*6];
extern float zzzzColors[3*6*6];
extern float cubeNormals[3*6*6];


// OPT.F4 (TerrainChunk.h): the shared air plane. const, so a stray write through a const_cast faults instead of
// putting a block into every lazy chunk (and from there into every all-air band the next save writes).
alignas(16) static const block8 kAirPlane[2*CHUNK_SIZE3]={};
alignas(16) static block8 kAirPlaneWritable[2*CHUNK_SIZE3];   // --empty-bit-mutate=noalloc only
const block8* g_airPlane=kAirPlane;
bool TerrainChunk::testNoAlloc=false;

// The mutation puts the bug back the way it would ship (Terrain::setLand writing a lazy chunk without allocating) on
// a writable copy of the plane, so the selftest sees every lazy chunk change instead of the run dying on the fault.
// Before any chunk exists.
void tc_setTestNoAlloc(){
    TerrainChunk::testNoAlloc=true;
    g_airPlane=kAirPlaneWritable;
}

block8* TerrainChunk::allocPlanes(){
    planes=(block8*)calloc(2,CHUNK_SIZE3);
    if(!planes){fprintf(stderr,"out of memory for chunk storage\n");abort();}
    pblocks=planes;
    pcolors=planes+CHUNK_SIZE3;
    return planes;
}
void TerrainChunk::dropPlanes(){
    free(planes);
    planes=NULL;
    pblocks=g_airPlane;
    pcolors=g_airPlane+CHUNK_SIZE3;
}
bool TerrainChunk::dropPlanesIfAir(){
    if(!planes||!tc_typesAllZero(planes)||!tc_typesAllZero(planes+CHUNK_SIZE3))return false;
    dropPlanes();
    return true;
}
void TerrainChunk::landPlanes(const block8* blocks,const color8* colors){
    if(!blocks||(tc_typesAllZero(blocks)&&tc_typesAllZero(colors))){dropPlanes();return;}
    memcpy(wblocks(),blocks,CHUNK_SIZE3);
    memcpy(wcolors(),colors,CHUNK_SIZE3);
}

void TerrainChunk::resetForReuse(){
    // OPT.F4: owned planes are kept for the generator writing into this slot next; Terrain::addChunk frees them if
    // the column lands all-air.
    if(planes)memset(planes,0,2*CHUNK_SIZE3);
    std::vector<SmallHost>().swap(hosts);   // MB.2: the voxels are air now
    if(objects){free(objects);objects=NULL;}   // Q.1 F6
    num_objects=0;
    n_vertices=0;
    num_lamps=0;   // AT.8
    typesEmpty=false;   // R.2: "not known" until Terrain::addChunk sees what lands in it
   
    
}
TerrainChunk::TerrainChunk(const int* boundz,Terrain* terrain){
    rebuildCounter=0;
    planes=NULL;   // OPT.F4: born lazy
    pblocks=g_airPlane;
    pcolors=g_airPlane+CHUNK_SIZE3;
    num_objects=0;
    objects=NULL;
    needsVBO=false;
    modified=false;
    meshed=false;
    bakedNight=pendingNight=false;   // DN.5
    typesEmpty=false;   // R.2: "not known" until Terrain::addChunk sees what lands in it
	ter=terrain;
	vertexBuffer=vertexBuffer2=0;
    drawFirst=0;
    idx32=false;
	vbCapacity=vb2Capacity=0;

    num_objects=0;
	
	
	for(int i=0;i<6;i++){
		pbounds[i]=boundz[i];
		rbounds[i]=(float)pbounds[i]*BLOCK_SIZE;
		
	}

	n_vertices=0;
    n_vertices2=0;
    verticesbg=NULL;
    verticesbg2=NULL;
    // A brand-new chunk has no geometry, and render() decides that by testing n_vertices==0 --
    // so every field the draw path reads has to say "empty" from the moment the object exists, not
    // from the first rebuild2()/prepareVBO() pair. These were left uninitialized: a chunk is
    // allocated out of a heap that has just held vertex and colour data, so n_vertices came up
    // garbage-nonzero, render() sailed past its guard, and the index memcpy read
    // allIndices+face_idx[i] with face_idx[i] in the tens of millions -- an out-of-bounds
    // access with a NULL indices for a destination. Stock never reached it because every chunk
    // was meshed before it could be drawn; deferring the mesh of a RESIDENT chunk (a wider
    // "don't mesh it yet" test during a sliced bulk reload) makes it reachable. See WORKING/chunk-streaming-redesign-
    // prompt.md's "Decision (2026-08-13, pass 70)" §2, which recorded the crash without a cause.
    n_vertices=0;
    n_vertices2=0;
    geomHash=0;   // Phase N Stage 1 — same reason the two counts above are zeroed here: a chunk
    fullHash=0;   // is allocated out of a heap that has just held vertex data.
    vis_vertices=0;
    idxn=0;
    for(int i=0;i<7;i++){
        num_vertices[i]=0;
        face_idx[i]=0;
        num_vertices2[i]=0;
        face_idx2[i]=0;
        visibleFaces[i]=false;
    }
   
}

void TerrainChunk::setBounds( int* boundz){
    modified=false;
    meshed=false;   // every landing path comes through here
    // MB.2: every path that lands a column calls this first, so the slot's old hosts never reach the new column
    // (readColumn then loads the new one's).
    std::vector<SmallHost>().swap(hosts);
	for(int i=0;i<6;i++){
		pbounds[i]=boundz[i];
       
		rbounds[i]=(float)pbounds[i]*BLOCK_SIZE;
	}	
}
static int face_visibility[CHUNK_SIZE*CHUNK_SIZE*CHUNK_SIZE];
// FX-1: rebuild2's post-fill invariant aborts under ASan (a count/fill disagreement is a bug to see).
#if defined(__SANITIZE_ADDRESS__)
#define EDEN_TC_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define EDEN_TC_ASAN 1
#endif
#endif
#ifndef EDEN_TC_ASAN
#define EDEN_TC_ASAN 0
#endif
int g_mesh_fill_mismatch=0;   // FIX.1: rebuild2 meshes dropped by the post-fill invariant (selftests read it)
bool g_test_count80=false;    // --mp-mutate=count80 (FIX.1): type 80 keeps its faces in the count pass again
bool g_test_idx_cap=false;   // --render-mutate=u16cap (FIX.2): a chunk past 65,536 vertices drawn through the u16 list
bool g_test_lone_portal=false;   // --mp-mutate=loneportal (FIX.1): a portal top with no bottom registers again
static short face_size[CHUNK_SIZE*CHUNK_SIZE*CHUNK_SIZE*6];

extern BurnNode* burnList;
static int angledFace[TYPE_ICE_SIDE4-TYPE_STONE_RAMP1+1]={
    5,5,5,5,
    5,5,5,5,
    5,5,5,5,
    5,5,5,5,
   
    
    2,0,3,1,
    2,0,3,1,
    2,0,3,1,
    2,0,3,1,
    
};
#define FACE_FRONT (1<<0)
#define FACE_BACK (1<<1)
#define FACE_LEFT (1<<2)
#define FACE_RIGHT (1<<3)
#define FACE_BOTTOM (1<<4)
#define FACE_TOP (1<<5)
#define FACE_ALL 0b111111
bool TerrainChunk::testNoCeilingTop=false;
#define RAMP1 0
#define RAMP2 1
#define RAMP3 2
#define RAMP4 3
#define SIDE1 4
#define SIDE2 5
#define SIDE3 6
#define SIDE4 7


extern map_t wetmap;
extern bool isRampFaceSolid[4][6];
extern bool isSideFaceSolid[4][6];

const static int dz2[6]={-1,1,0,0,0,0};
const static int dx2[6]={0,0,-1,1,0,0};
const static int dy2[6]={0,0,0,0,-1,1};
extern uint8_t blockColor[BLOCK_IDS][3];


static bool hasBlocky[CHUNK_SIZE];
static bool hasVisy[CHUNK_SIZE];


extern block8* blockarray;

extern int genLevel(int type,int level);
extern int getLevel(int type);
extern int getBaseType(int type);
extern int g_offcx;
extern int g_offcz;

// ---- MB.3: small-block hosts (docs/rendering.md "Small blocks") ------------------------------------------------
// One function, emitHost, decides every face of a host's cells, and rebuild2's count and fill passes both call it
// (rule 7): HostCount adds the face to the counts, HostFill writes its 6 vertices. Count and fill run in the same
// synchronous rebuild2 with no world write in between, so the two calls see equal inputs and make equal decisions.
bool g_test_hostcount=false;   // --mesh-mutate=hostcount (MB.3): the count pass misses each host's first face

static const int faceAxis[6]={2,2,0,0,1,1};      // the normal's axis (0 x, 1 y, 2 z) of face f, in dx2/dy2/dz2 order
static const int faceSign[6]={-1,1,-1,1,-1,1};
static const int rampDir[6]={3,1,2,0,4,5};       // face f as isRampFaceSolid/isSideFaceSolid's direction d

// Does a neighbour of type nt (paint np) hide the face of a cell of type t (paint p)? The full-block rule, per cell:
// an opaque (not see-through, not IS_NOTSOLID) neighbour hides it, and so does the same see-through type and paint.
static inline bool cellHides(int t,int p,int nt,int np){
    if(nt<=0||nt==TYPE_CUSTOM)return false;
    if(blockinfo[nt]&IS_ATLAS2)return nt==t&&np==p;
    return !(blockinfo[nt]&IS_NOTSOLID);
}

// The voxel next to a host, across face f.
struct HostNb { int type,paint; const SmallHost* host; };

// Does that voxel hide the face toward it of cell c (x, y, z in an n grid) of type t, paint p?
static bool voxelHides(int f,const int c[3],int n,int t,int p,const HostNb& nb){
    if(nb.type==-2)return true;   // below the world (full blocks draw no bottom at y 0 either)
    if(nb.host){
        // the neighbour's touching cells, at quarter resolution: hidden only when every one of them hides this face
        const SmallHost& h=*nb.host;
        const int m=h.n,k=4/n,ax=faceAxis[f],t1=ax==0?1:0,t2=ax==2?1:2;
        int nc[3];
        nc[ax]=faceSign[f]>0?0:m-1;
        for(int q1=c[t1]*k;q1<c[t1]*k+k;q1++)
            for(int q2=c[t2]*k;q2<c[t2]*k+k;q2++){
                nc[t1]=q1*m/4; nc[t2]=q2*m/4;
                const int j=sh_index(m,nc[0],nc[2],nc[1]);
                if(!cellHides(t,p,h.type(j),h.paint(j)))return false;
            }
        return true;
    }
    const int nt=nb.type;
    if(nt>=TYPE_STONE_RAMP1&&nt<=TYPE_ICE_RAMP4)return isRampFaceSolid[nt%4][rampDir[f]];
    if(nt>=TYPE_STONE_SIDE1&&nt<=TYPE_ICE_SIDE4)return isSideFaceSolid[nt%4][rampDir[f]];
    return cellHides(t,p,nt,nb.paint);
}

// Each face's texture coordinate t (0 u, 1 v) on the full cube is P[axis] or 1-P[axis] of its vertex position P:
// derived once from cubeShortVertices/cubeTexture, so a cell's crop of the tile is where it sits on the full face.
static int texAxis[6][2],texFlip[6][2];
static void hostTexInit(){
    static bool done=false;
    if(done)return;
    done=true;
    for(int f=0;f<6;f++)
        for(int t=0;t<2;t++){
            texAxis[f][t]=0; texFlip[f][t]=0;
            bool found=false;
            for(int a=0;a<3&&!found;a++)
                for(int fl=0;fl<2&&!found;fl++){
                    bool ok=true;
                    for(int v=0;v<6&&ok;v++){
                        const int P=cubeShortVertices[f*18+v*3+a];
                        ok=cubeTexture[f*12+v*2+t]==(fl?1-P:P);
                    }
                    if(ok){ texAxis[f][t]=a; texFlip[f][t]=fl; found=true; }
                }
            if(!found)printg("MB.3: cube face %d tex %d is not axis-aligned\n",f,t);
        }
}

// The host at world (gx, gz, gy): every visible face of every non-air cell goes to s.face(f, atlas2, c, type, paint).
template<class Sink> static void emitHost(const SmallHost& h,int gx,int gz,int gy,Sink& s){
    HostNb nb[6];
    bool enclosed=true;
    Terrain* ter=World::getWorld->terrain;
    for(int f=0;f<6;f++){
        const int x=gx+dx2[f],z=gz+dz2[f],y=gy+dy2[f];
        HostNb& b=nb[f];
        b.host=NULL; b.paint=0;
        if(y<0){ b.type=-2; continue; }
        if(y>=T_HEIGHT){ b.type=0; enclosed=false; continue; }
        b.type=GBLOCK(x,z,y);
        if(b.type==TYPE_CUSTOM)b.host=ter->hostAt(x,z,y);
        else b.paint=getColorc(x,z,y);
        if(b.host||!b.type||(blockinfo[b.type]&(IS_NOTSOLID|IS_ATLAS2|IS_RAMPORSIDE)))enclosed=false;
    }
    if(enclosed)return;   // six opaque cubes round it: nothing inside can be seen
    const int n=h.n;
    int c[3];
    for(c[0]=0;c[0]<n;c[0]++)
        for(c[2]=0;c[2]<n;c[2]++)
            for(c[1]=0;c[1]<n;c[1]++){
                const int i=sh_index(n,c[0],c[2],c[1]);
                const int t=h.type(i);
                if(!t)continue;
                const int p=h.paint(i);
                const bool a2=(blockinfo[t]&IS_ATLAS2)!=0;
                for(int f=0;f<6;f++){
                    int d[3]={c[0],c[1],c[2]};
                    d[faceAxis[f]]+=faceSign[f];
                    bool hidden;
                    if(d[faceAxis[f]]>=0&&d[faceAxis[f]]<n){
                        const int j=sh_index(n,d[0],d[2],d[1]);
                        hidden=cellHides(t,p,h.type(j),h.paint(j));
                    }else hidden=voxelHides(f,c,n,t,p,nb[f]);
                    if(!hidden)s.face(f,a2,c,t,p);
                }
            }
}

int TerrainChunk::rebuild2(){   //here be dragons//
    rebuildCounter++;
    
    if(needsVBO){
        printg("not ready to rebuild chunk yet rbc: %d\n",rebuildCounter);
        return -1;
    }
    needsVBO=true;
   
    
   
    
    clearOldVerticesOnly=false;
    has_light=false;
    num_lamps=0;
    
   
    for(int i=0;i<7;i++){
        num_vertices[i]=0;
        num_vertices2[i]=0;
        face_idx[i]=0;
        face_idx2[i]=0;
    }
   
    
	clearMeshes();
    memset(hasBlocky,0,sizeof(bool)*CHUNK_SIZE);
    // Stage R / R.2: an all-air chunk takes the "return early 1" below without the 4096-voxel scan.
    // Everything above has already run, so the chunk is left exactly as the scan would leave it --
    // needsVBO=TRUE, has_light=FALSE, num_objects=0 (clearMeshes), clearOldVerticesOnly=TRUE, and
    // the vertex counts zeroed -- because on an all-zero type plane the scan sets nothing. It sits
    // ahead of BOTH mesher passes, so their counting/fill agreement is not involved.
    // g_empty_selfcheck runs the scan anyway and counts a bit that was wrong.
    const bool emptyShortcut=g_empty_shortcut&&typesEmpty;
    if(emptyShortcut&&!g_empty_selfcheck){
        clearOldVerticesOnly=true;
        return 0;
    }
    if(emptyShortcut)g_empty_selfcheck_runs++;
    bool hasSeeThrough=false;
    bool hasAnything=false;
    for(int y=0;y<CHUNK_SIZE;y++){
        for(int x=0;x<CHUNK_SIZE;x++){
			for(int z=0;z<CHUNK_SIZE;z++){
				int type=pblocks[CC(x,z,y)];
                if( type==TYPE_LIGHTBOX){
                    has_light=true;
                    if(num_lamps<MAX_LAMPS){lamps[num_lamps][0]=x;lamps[num_lamps][1]=y;lamps[num_lamps][2]=z;num_lamps++;}   // AT.8
                }
				// K.1-3 (plan D12): bytes 128..255 are the world's palette ids, drawn from their rows (a
				// definition's, or the "missing" block's: BlockRegistry::resolve), and never rewritten. Until
				// K.1-3 this pass "repaired" any such byte to stone IN THE WORLD (the repair that once destroyed
				// every 2026 block, D.2c). It now takes the same branches as any stock type, here and in the
				// fill pass, so the two passes still agree (rule 7).
				if(blockinfo[type]&IS_ATLAS2){
                    hasSeeThrough=true;
                    hasAnything=true;
                    hasBlocky[y]=true;
                }else if(type==TYPE_CUSTOM){
                    hasBlocky[y]=true;   // MB.3: a host's faces are its cells' (emitHost)
                    hasAnything=true;
                }else if(type==TYPE_LIGHTBOX){
                    hasBlocky[y]=true;
                    hasAnything=true;
                }else if(type!=0){
                    hasBlocky[y]=true;
                    hasAnything=true;
                    if(type==TYPE_DOOR_TOP||type==TYPE_GOLDEN_CUBE||type==TYPE_FLOWER||type==TYPE_PORTAL_TOP){
                        num_objects++;
                    }
                }
			}
			
		}
	}
    // R.2: the scan just read every type, so it can refresh the bit -- this is how a chunk dug back
    // to all air rejoins the shortcut (setLand never sets the bit).
    typesEmpty=!hasAnything;
    if(emptyShortcut&&hasAnything){
        g_empty_selfcheck_stale++;
        printg("R.2 empty-bit self-check: chunk at %d %d %d was marked empty and is not\n",
               pbounds[0],pbounds[1],pbounds[2]);
    }
    if(!hasAnything){
        clearOldVerticesOnly=true;

        return 0;}
    hasAnything=false;
    memset(face_visibility,0,sizeof(int)*CHUNK_SIZE*CHUNK_SIZE*CHUNK_SIZE);
    memset(hasVisy,0,sizeof(bool)*CHUNK_SIZE);
    int ex=pbounds[0]+CHUNK_SIZE;
    int ez=pbounds[2]+CHUNK_SIZE;
    int ey=pbounds[1]+CHUNK_SIZE;
    // P.8: neighbour colour; inside this chunk read pcolors directly (what getColorc would return).
    #define nbColor(x,z,y) (((x)>=pbounds[0]&&(x)<ex&&(z)>=pbounds[2]&&(z)<ez&&(y)>=pbounds[1]&&(y)<ey)? \
        pcolors[((x)-pbounds[0])*(CHUNK_SIZE*CHUNK_SIZE)+((z)-pbounds[2])*(CHUNK_SIZE)+((y)-pbounds[1])] : getColorc((x),(z),(y)))
   
    // MB.3: a full block always draws its face toward a host (v1): type 80 is solid to liquids and creatures but
    // never hides a neighbour's face.
    #define NB_OPEN(t) ((IS_NOTSOLID&blockinfo[t])||(t)==TYPE_CUSTOM)
    if(hasSeeThrough){
        for(int gy=pbounds[1];gy<ey;gy++){
            if(!hasBlocky[gy-pbounds[1]])continue;
            for(int gx=pbounds[0];gx<ex;gx++){
                
                for(int gz=pbounds[2];gz<ez;gz++){
                   
                    int idx1= GBLOCKIDX(gx,gz,gy);
                    if(!blockarray[idx1])continue;       
                    if((blockinfo[blockarray[idx1]]&IS_RAMPORSIDE)){
                        hasAnything=true;
                        hasVisy[gy-pbounds[1]]=true;
                        
                        face_visibility[(gx-pbounds[0])*(CHUNK_SIZE*CHUNK_SIZE)+(gz-pbounds[2])*(CHUNK_SIZE)+(gy-pbounds[1])]=FACE_ALL;
                        
                        continue;
                    }
                    
                    int isvisible=0;            
                    for(int f=0;f<6;f++){
                        int type;
                       
                        
                        type=GBLOCK_SAFE(gx+dx2[f],gz+dz2[f],gy+dy2[f]);
                        if((gx==0&&dx2[f]>0)||(gz==0&&dz2[f]>0)||(gy==0&&dy2[f]<0))continue;
                        if(blockinfo[type]&IS_NOTSOLID||type==TYPE_CUSTOM||(f==5&&blockinfo[blockarray[idx1]]&IS_LIQUID&&getLevel(blockarray[idx1])<4)){
                            isvisible|=1<<f;
                            if(blockinfo[type]&IS_ATLAS2){
                                if(blockinfo[type]&IS_LIQUID){
                                    if(blockinfo[type]==blockinfo[blockarray[idx1]]) 
                                        if((f==4||f==5||getLevel(type)>=getLevel(blockarray[idx1]))&&pcolors[(gx-pbounds[0])*(CHUNK_SIZE*CHUNK_SIZE)+(gz-pbounds[2])*(CHUNK_SIZE)+(gy-pbounds[1])]==nbColor(gx+dx2[f],gz+dz2[f],gy+dy2[f])){
                                            isvisible&=~(1<<f);
                                        }
                                    
                                }else 
                                    if(type==blockarray[idx1]){
                                        if(pcolors[(gx-pbounds[0])*(CHUNK_SIZE*CHUNK_SIZE)+(gz-pbounds[2])*(CHUNK_SIZE)+(gy-pbounds[1])]==nbColor(gx+dx2[f],gz+dz2[f],gy+dy2[f])){
                                            
                                            
                                            isvisible&=~(1<<f);
                                            
                                        }
                                    }
                            }
                        }
                        
                        
                    }
                    if(isvisible){hasAnything=true;
                        hasVisy[gy-pbounds[1]]=true;
                    }
                    face_visibility[(gx-pbounds[0])*(CHUNK_SIZE*CHUNK_SIZE)+(gz-pbounds[2])*(CHUNK_SIZE)+(gy-pbounds[1])]=isvisible;
                }
            }
        }       
    }else
        for(int gy=pbounds[1];gy<ey;gy++){
            if(!hasBlocky[gy-pbounds[1]])continue;
            for(int gx=pbounds[0];gx<ex;gx++){
                
                for(int gz=pbounds[2];gz<ez;gz++){
                    
                    if(!GBLOCK(gx,gz,gy))continue;
                    int isvisible=0;
                    
                    
                    
                    if(NB_OPEN(GBLOCK(gx,gz,gy+1)))isvisible|=FACE_TOP;
                    if(NB_OPEN(GBLOCK_SAFE(gx,gz,gy-1)))isvisible|=FACE_BOTTOM;
                    
                    // crash count 9  are we not bounds checking when we do these border checks??? 
                    if(
NB_OPEN(GBLOCK(gx+1,gz,gy)))isvisible|=FACE_RIGHT;
                    if(NB_OPEN(GBLOCK(gx-1,gz,gy)))isvisible|=FACE_LEFT;
                    if(NB_OPEN(GBLOCK(gx,gz+1,gy)))isvisible|=FACE_BACK;
                    if(NB_OPEN(GBLOCK(gx,gz-1,gy)))isvisible|=FACE_FRONT;
                    
                    if(isvisible){hasAnything=true;
                        hasVisy[gy-pbounds[1]]=true;
                    }
                    face_visibility[(gx-pbounds[0])*(CHUNK_SIZE*CHUNK_SIZE)+(gz-pbounds[2])*(CHUNK_SIZE)+(gy-pbounds[1])]=isvisible;
                }
            }
        }
    
    
    if(pbounds[1]==0){
        for(int x=0;x<CHUNK_SIZE;x++)
            for(int z=0;z<CHUNK_SIZE;z++)
                face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+0]&=~FACE_BOTTOM;
    }else if(pbounds[1]+CHUNK_SIZE==T_HEIGHT){
        for(int x=0;x<CHUNK_SIZE;x++)
            for(int z=0;z<CHUNK_SIZE;z++)
                if(!testNoCeilingTop&&pblocks[x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE+CHUNK_SIZE-1]){   // QA.24: the hook is --evict-mutate=noceiling
                    face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+CHUNK_SIZE-1]|=FACE_TOP;
                    hasAnything=true;
                    hasVisy[CHUNK_SIZE-1]=true;
                }
    }
    #undef NB_OPEN
    // MB.3: every host is visited by both passes; emitHost decides its faces (an 80 with no host keeps the mask
    // computed above, and the count pass clears it: FX-1).
    for(const SmallHost& h:hosts){
        face_visibility[h.idx]=FACE_ALL;
        hasVisy[h.idx%CHUNK_SIZE]=true;
        hasAnything=true;
    }
   
    
    if(!hasAnything){   
       
        
        clearOldVerticesOnly=true;
        return 0;
    }
    
    for(int y=0;y<CHUNK_SIZE;y++){
        if(!hasVisy[y])continue;
        for(int x=0;x<CHUNK_SIZE;x++){		
			for(int z=0;z<CHUNK_SIZE;z++){
                if(!face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y])continue;
                
				int type=pblocks[x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE+y];
                if((blockinfo[type]&IS_OBJECT)||(blockinfo[type]&IS_PORTAL)){
                    for(int f=0;f<6;f++)
                    face_size[x*(CHUNK_SIZE*CHUNK_SIZE*6)+z*(CHUNK_SIZE*6)+y*6+f]=1;
                    continue;
                }
                int isvisible=face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y];
                
                

                
                int d;
                
                for(int f=0;f<6;f++){
                    if(isvisible&(1<<f)){                        
                        if(f==5||f==4||f==0||f==1){//top
                            d=1;
                            
                        }else {
                            d=5;
                        }
                        
                        int size=1;
                        face_size[x*(CHUNK_SIZE*CHUNK_SIZE*6)+z*(CHUNK_SIZE*6)+y*6+f]=size;
                    }
                }
				
			}
		}
	}
    int objidx=0;
    if(num_objects>0){
        objects=(StaticObject*)malloc(sizeof(StaticObject)*num_objects);
        
    }
    for(int y=0;y<CHUNK_SIZE;y++){
        if(!hasVisy[y])continue;
        for(int x=0;x<CHUNK_SIZE;x++){
            
			for(int z=0;z<CHUNK_SIZE;z++){
                if(!face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y])continue; 
                
                int type=pblocks[x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE+y];
                int isvisible=face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y];
                if(blockinfo[type]&IS_PORTAL){
                   
                    // FX-6: a top with no portal bottom below (a peer's or a world file's bytes) would
                    // give dir=-75 and Portal::enterPortal reads dx[-2]: no portal for it.
                    const int below=getLandc(x+pbounds[0],z+pbounds[2],y+pbounds[1]-1);
                    if(type==TYPE_PORTAL_TOP&&((below>=TYPE_PORTAL1&&below<=TYPE_PORTAL4)||g_test_lone_portal)){

                        objects[objidx].color=pcolors[x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE+y];
                       
                        objects[objidx].open=false;
                        objects[objidx].type=TYPE_PORTAL_TOP;
                        objects[objidx].dir=getLandc(x+pbounds[0],z+pbounds[2],y+pbounds[1]-1)-TYPE_PORTAL1;
                        objects[objidx].pos.x=x+pbounds[0];
                        objects[objidx].pos.y=y-1+pbounds[1];
                        objects[objidx].pos.z=z+pbounds[2];
                        // Mutates the global portal list.
                        World::getWorld->terrain->portals->addPortal(x+pbounds[0],y+pbounds[1],z+pbounds[2],objects[objidx].dir,objects[objidx].color);
                        
                        objidx++;
                    }
                    for(int f=0;f<6;f++){	
                        
                        if( isvisible&(1<<f) ){
                            n_vertices+=FACE_VERTS;
                            num_vertices[f]+=FACE_VERTS;
                        }
                    }
                    
                    
                }else if(blockinfo[type]&IS_OBJECT){

                        face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y]=0;
                        if(type==TYPE_DOOR_TOP){
                            
                            objects[objidx].color=pcolors[x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE+y];
                            objects[objidx].open=false;
                            objects[objidx].type=TYPE_DOOR_TOP;
                            objects[objidx].dir=getLandc(x+pbounds[0],z+pbounds[2],y+pbounds[1]-1)-TYPE_DOOR1;
                            objects[objidx].dir=ABS(objects[objidx].dir)%4;
                            objects[objidx].pos.x=x+pbounds[0];
                            objects[objidx].pos.y=y-1+pbounds[1];
                            objects[objidx].pos.z=z+pbounds[2];
                            {
                                // This StaticObject is rebuilt from scratch on every remesh of this
                                // chunk (initial streaming in AND any nearby block edit dirtying
                                // it, not just an actual door open/close) -- ani/rot used to be
                                // hardcoded to 0/M_PI/2 regardless of the player's actual position,
                                // a value distinct from both real states (-1 open, 1 closed), so
                                // Terrain::render's prev_ani!=ani transition check always fired a
                                // door sound once per remesh. Seed both to match render()'s own
                                // distance test instead, so a remesh near an already-open (or
                                // already-closed) door doesn't sound like it just opened/closed.
                                Vector ppos=World::getWorld->player->pos;
                                Vector v1;
                                v1.x=objects[objidx].pos.x+.5f;
                                v1.z=objects[objidx].pos.z+.5f;
                                v1.y=ppos.y;
                                Vector vdist=v_sub(ppos,v1);
                                int ddist=v_length2(vdist);
                                if(ppos.y>=objects[objidx].pos.y&&ppos.y<=objects[objidx].pos.y+2&&ddist<2*2){
                                    objects[objidx].ani=-1;
                                    objects[objidx].rot=0;
                                }else{
                                    objects[objidx].ani=1;
                                    objects[objidx].rot=M_PI/2;
                                }
                            }

                            objidx++;
                        }else if(type==TYPE_GOLDEN_CUBE){
                            objects[objidx].color=pcolors[x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE+y];
                            objects[objidx].open=false;
                            objects[objidx].type=TYPE_GOLDEN_CUBE;
                            objects[objidx].dir=0;
                            objects[objidx].pos.x=x+pbounds[0];
                            objects[objidx].pos.y=y+pbounds[1];
                            objects[objidx].pos.z=z+pbounds[2];
                            
                            objidx++;
                        }else if(type==TYPE_FLOWER){
                            objects[objidx].color=pcolors[x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE+y];
                            objects[objidx].open=false;
                            objects[objidx].type=TYPE_FLOWER;
                            objects[objidx].dir=0;
                            objects[objidx].pos.x=x+pbounds[0];
                            objects[objidx].pos.y=y+pbounds[1];
                            objects[objidx].pos.z=z+pbounds[2];
                            
                            objidx++;
                            
                        }
                    }else
                        if(blockinfo[type]&IS_ATLAS2){
                            for(int f=0;f<6;f++){		
                                if( isvisible&(1<<f) ){
                                    n_vertices2+=FACE_VERTS;
                                    num_vertices2[f]+=FACE_VERTS;
                                }
                            }
                            
                            
                        } else if(type==TYPE_CUSTOM)       {
                            // MB.3: a host counts what emitHost decides; the fill pass calls it the same way.
                            // FX-1: an 80 with no host counts no vertices, so it must draw none: the fill pass
                            // would draw it as a plain cube past the malloc below (rule 7).
                            if(const SmallHost* h=sh_find(hosts,CC(x,z,y))){
                                struct HostCount {
                                    TerrainChunk* c; bool skip;
                                    void face(int f,bool a2,const int*,int,int){
                                        if(skip){ skip=false; return; }   // --mesh-mutate=hostcount
                                        if(a2){ c->n_vertices2+=FACE_VERTS; c->num_vertices2[f]+=FACE_VERTS; }
                                        else{ c->n_vertices+=FACE_VERTS; c->num_vertices[f]+=FACE_VERTS; }
                                    }
                                } cs={this,g_test_hostcount};
                                emitHost(*h,x+pbounds[0],z+pbounds[2],y+pbounds[1],cs);
                            }else if(!g_test_count80)face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y]=0;
                        }else{
                            if(type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_SIDE4){
                                isvisible|=(1<<angledFace[type-TYPE_STONE_RAMP1]);
                                face_visibility[x*(CHUNK_SIZE*CHUNK_SIZE)+z*(CHUNK_SIZE)+y]=isvisible;
                            }
                            for(int f=0;f<6;f++){	
                                
                                if( isvisible&(1<<f) ){
                                    n_vertices+=FACE_VERTS;
                                    if(type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_SIDE4&&f==angledFace[type-TYPE_STONE_RAMP1])
                                        num_vertices[6]+=FACE_VERTS;
                                    else
                                        num_vertices[f]+=FACE_VERTS;
                                }
                            }
                            
                            
                            
                        }
            }
		}
	}
    const int mutantSlack=g_test_hostcount?6*1024:0;   // --mesh-mutate=hostcount fills past its count: a fail, not a heap crash
    verticesbg=(vertexStructSmall*)malloc(sizeof(vertexStructSmall)*(n_vertices+mutantSlack));
    verticesbg2=(vertexStructSmall*)malloc(sizeof(vertexStructSmall)*(n_vertices2+mutantSlack));
    if(objidx<num_objects){num_objects=objidx;
    
        printg("objidx<num_objects?\n");
    }else if(objidx!=num_objects){
        printg("miscount on num objects\n");
    }
    if(!n_vertices&&!n_vertices2){
        clearOldVerticesOnly=true;
        
        return 0;}
    layoutBuckets();
    // FX-1: each face range's end as counted. The fill below never writes past one (a count/fill
    // disagreement drops the mesh instead of overrunning the heap), and must end exactly on each.
    int face_end[7],face_end2[7];
    for(int i=0;i<7;i++){
        face_end[i]=face_idx[i]+num_vertices[i];
        face_end2[i]=face_idx2[i]+num_vertices2[i];
    }
    bool fillOverrun=false;
    
    float skylight=1.0f;
    float light[3]={1.0f,1.0f,1.0f};
    if(!LOW_MEM_DEVICE&&sky_isNight())
        skylight=.35f;
    pendingNight=skylight!=1.0f;   // DN.5: published with the upload (prepareVBO)
    // H.2: the shadow tops round this chunk, gathered now. NULL = Off: every colour below is stock.
    unsigned char shadeLocal[SHADOW_GATHER_BYTES];
    const unsigned char* mshade=NULL;
    int mshadeMode=SHADOW_OFF;
    if(g_shadow_mode!=SHADOW_OFF){
        shadow_gather(pbounds[0],pbounds[2],pbounds[1],shadeLocal);
        mshade=shadeLocal;
        mshadeMode=g_shadow_mode;
    }
    if(!mshade)mshadeMode=SHADOW_OFF;
    
    Resources* res=Resources::getResources;
	for(int idx=0;idx<CHUNK_SIZE3;idx++){
        if(!face_visibility[idx])continue;
        
        int isvisible=face_visibility[idx];        
        int type=pblocks[idx];
        int y=idx%CHUNK_SIZE;
        int z=(idx/CHUNK_SIZE)%CHUNK_SIZE;
        int x=(idx/CHUNK_SIZE2)%CHUNK_SIZE;        
        
        bool burned=false;
        if(IS_FLAMMABLE&blockinfo[type]&&isOnFire(x+pbounds[0],z+pbounds[2],y+pbounds[1])){
            burned=true;
            
        }
        
        
        short offsets[3];
        offsets[0]=x;
        offsets[1]=y;
        offsets[2]=z;	
        
        float paint[3];
        
        color8 clr=pcolors[idx];
        // K.1-3: the missing block is never painted when drawn (its paint byte is kept in the world).
        if(blockinfo[type]&(IS_PORTAL|IS_MISSING)){
            clr=0;
          
        }
        bool coloring=false;
        bool isLiquid=false;
        Vector cl=colorTable[clr];
        paint[0]=cl.x;
        paint[1]=cl.y;
        paint[2]=cl.z;
       
       
        if(skylight!=1.0f){
        calcLight3(x+pbounds[0],z+pbounds[2],y+pbounds[1],skylight,light);
        }
        // H.2: the top face's light with the baked shadow (Shadow.h). Classic: one shade per face
        // (light_top); Smooth: one per corner (light_corner[vx*2+vz]). Unshaded, both are light[].
        // Colours only -- the counting pass never sees this.
        float light_top[3]={light[0],light[1],light[2]};
        float light_corner[4][3];
        if(mshadeMode!=SHADOW_OFF&&(FACE_TOP&isvisible)){
            const int gx=x+pbounds[0],gz=z+pbounds[2],gy=y+pbounds[1];
            if(mshadeMode==SHADOW_CLASSIC){
                const int sh=shadow_classic(mshade,x,z,y);
                if(sh<255)shadow_lightTop(gx,gz,gy,skylight,sh,light,light_top);
            }else{
                int sh[4];
                if(shadow_corners(mshade,x,z,y,sh))
                    shadow_lightTops(gx,gz,gy,skylight,sh,4,light,light_corner);
                else
                    for(int k=0;k<4;k++){ light_corner[k][0]=light[0]; light_corner[k][1]=light[1]; light_corner[k][2]=light[2]; }
            }
        }
        // MB.3: a host's cells, decided by emitHost exactly as the count pass decided them. The full-block colour math
        // for the cell's type and paint (D9 leaves out every type with special colours: liquids, lamps, TNT, ramps),
        // light of the host voxel, top faces with the face's shadow (Smooth: the mean of its corners).
        if(type==TYPE_CUSTOM){
            if(const SmallHost* h=sh_find(hosts,idx)){
                hostTexInit();
                float lt[3];
                for(int k=0;k<3;k++)
                    lt[k]=mshadeMode==SHADOW_SMOOTH&&(FACE_TOP&isvisible)?
                        (light_corner[0][k]+light_corner[1][k]+light_corner[2][k]+light_corner[3][k])*.25f:light_top[k];
                struct HostFill {
                    TerrainChunk* ch; Resources* res; int* fe; int* fe2; bool* over;
                    int ox,oy,oz,n; const float* light; const float* lt;
                    void face(int f,bool a2,const int* c,int t,int p){
                        int& at=a2?ch->face_idx2[f]:ch->face_idx[f];
                        if(at+FACE_VERTS>(a2?fe2:fe)[f]){ *over=true; return; }   // FX-1
                        vertexStructSmall* va=(a2?ch->verticesbg2:ch->verticesbg)+at;
                        at+=FACE_VERTS;
                        int bf=blockTypeFaces[t][f];
                        int clr=(blockinfo[t]&IS_MISSING)?0:p;
                        float paint[3];
                        const Vector cl=colorTable[clr];
                        paint[0]=cl.x; paint[1]=cl.y; paint[2]=cl.z;
                        if(clr==0){
                            for(int i=0;i<3;i++)paint[i]=(float)blockColor[t][i]/255;
                            if(trait_paintArtBatch(t)){
                                for(int i=0;i<3;i++)paint[i]=1.0f;
                                if(bf==TEX_GRASS_TOP||bf==TEX_GRASS_TOP2)
                                    for(int i=0;i<3;i++)paint[i]=(float)blockColor[TYPE_GRASS][i]/255;
                                else if(trait_hasUnpaintedTwin(bf))bf=trait_unpaintedTwin(bf);
                                else if(bf==TEX_GRASS_FLOWER){}
                                else if(bf==TEX_DIRT)for(int i=0;i<3;i++)paint[i]=(float)blockColor[TEX_DIRT][i]/255;
                                else if(t!=TYPE_VINE)for(int i=0;i<3;i++)paint[i]=(float)blockColor[t][i]/255;
                            }
                        }
                        const CGPoint tp=res->getBlockTexShort(bf);
                        const int u=4/n,off[3]={ox,oy,oz};
                        const float* li=f==5?lt:light;
                        const int* qs=tc_quadSource(cubeShortVertices,f);
                        for(int v=0;v<FACE_VERTS;v++){
                            const int sv=f*18+qs[v]*3;
                            int g[3];
                            for(int k=0;k<3;k++){
                                g[k]=c[k]+cubeShortVertices[sv+k];   // in cells
                                va[v].position[k]=4*off[k]+u*g[k];
                                int col=li[k]*paint[k]*(float)cubeColors[f*3+k];
                                va[v].colors[k]=col>paint[k]*255?paint[k]*255:col;
                            }
                            const int tu=texFlip[f][0]?n-g[texAxis[f][0]]:g[texAxis[f][0]];
                            const int tv=texFlip[f][1]?n-g[texAxis[f][1]]:g[texAxis[f][1]];
                            va[v].texs[0]=u*tu;
                            va[v].texs[1]=4*tp.x+u*tv*tp.y;
                            va[v].colors[3]=a2?255:0;
                        }
                    }
                } fs={this,res,face_end,face_end2,&fillOverrun,x,y,z,h->n,light,lt};
                emitHost(*h,x+pbounds[0],z+pbounds[2],y+pbounds[1],fs);
                continue;
            }
        }
        int top_shadow=255;
        if(FACE_TOP&isvisible){
            top_shadow-=0;
        }
        vertexStructSmall* vert_array=verticesbg;
        int vert_c=0;   // the face's first vertex, set per face below
        bool is2=false;
        if(blockinfo[type]&IS_ATLAS2){
            is2=true;
            vert_array=verticesbg2;
        }
        
        int rtype;
        int sideface=-1;
        int wshadow=80;
        
        int specialFace=-1;
        
        int gshadows[8]={235,178,191,223,  204, 159,127, 160,  };
        if((type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_SIDE4)){
            specialFace=angledFace[type-TYPE_STONE_RAMP1];
            rtype=type%4;
            if(type>=TYPE_STONE_SIDE1)rtype+=4;
            wshadow=gshadows[rtype];
            sideface=specialFace;
            
            
            if((type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_RAMP4))
                top_shadow=( wshadow )/255.0f*top_shadow;
        }
        
        if(clr==0){
            if(trait_paintArtBatch(type)){   // K.2-1
                coloring=true;
            }
            if(blockinfo[type]&IS_BLOCKTNT){
                 extern  int blockTntMap[BLOCK_IDS];
                for(int i=0;i<3;i++)
                    paint[i]=(float)blockColor[blockTntMap[type]][i]/255;
            }else{
            for(int i=0;i<3;i++)
                paint[i]=(float)blockColor[type][i]/255;
            }
        }
        const int16_t* cubeVertices=cubeShortVertices;
        const int16_t* cubeTextureCustom=cubeTexture;
        if(blockinfo[type]&IS_LIQUID){
            isLiquid=true;
            int level=getLevel(type);
            int maxlevel=0;
            int maxleveld=0;
            for(int f=0;f<6;f++){
                if(!( isvisible&(1<<f) ) ){
                    if(f!=4&&f!=5){
                        int type2=getLandc((pbounds[0]+x+dx2[f]),(pbounds[2]+z+dz2[f]),(pbounds[1]+y+dy2[f]));
                        int level2=getLevel(type2);
                        if(level2>maxlevel){
                            maxlevel=level2;
                            maxleveld=f;
                        }
                    }
                    continue;
                }
                int sf=f*6*3;
                if(f!=4&&f!=5){
                    int type2=getLandc(pbounds[0]+x+dx2[f],(pbounds[2]+z+dz2[f]),(pbounds[1]+y+dy2[f]));
                    int level2=getLevel(type2);
                    if(level2<level){
                        if(getBaseType(type2)==getBaseType(type)){
                            
                            if(level2>maxlevel){
                                maxlevel=level2;
                                maxleveld=f;
                            }
                        }
                    }else level2=level;
                    
                    
                    
                    for(int v=0;v<6;v++){
                        int sv=sf+v*3;
                        
                        
                        
                        if(cubeShortVertices[sv+1]){
                            liquidCube[sv+1]=level;
                        }else{
                            liquidCube[sv+1]=level2;
                        }
                        
                        
                    }
                    
                }else{
                    for(int v=0;v<6;v++){
                        int sv=sf+v*3;
                        
                        
                        
                        if(cubeShortVertices[sv+1]){
                            liquidCube[sv+1]=level;
                        }
                        
                        
                    }  
                }
                
            }
            
            if(maxlevel==level)maxleveld=0;
            if(maxlevel<level)maxleveld=(2+maxleveld)%4;
            const int16_t* cubeVerticesTop;
            if(maxleveld==0){                
                cubeVerticesTop=side3Texture;
            }else if(maxleveld==1){               
                cubeVerticesTop=side1Texture;
            }else if(maxleveld==2){               
                cubeVerticesTop=side2Texture;
            }else if(maxleveld==3){               
                cubeVerticesTop=side4Texture;
            }
            
            for(int v=0;v<6;v++){
                for(int coord=0;coord<2;coord++){
                    
                    liquidTexture[5*6*2+v*2+coord]=cubeVerticesTop[5*6*2+v*2+coord];
                    
                }
            }
            
            cubeTextureCustom=liquidTexture;
            
            
        }else 
            if(type>=TYPE_STONE_SIDE1&&type<=TYPE_ICE_SIDE4){
                
                if(type%4==0){
                    cubeVertices=side1ShortVertices;
                    cubeTextureCustom=side1Texture;
                }else if((type+1)%4==0){
                    cubeVertices=side2ShortVertices;
                    cubeTextureCustom=side2Texture;
                }else if((type+2)%4==0){
                    cubeVertices=side3ShortVertices;
                    cubeTextureCustom=side3Texture;
                }else if((type+3)%4==0){
                    cubeVertices=side4ShortVertices;
                    cubeTextureCustom=side4Texture;
                }
                
            }else if(type>=TYPE_STONE_RAMP1&&type<=TYPE_ICE_RAMP4){
                if(type%4==0){
                    cubeVertices=ramp1ShortVertices;
                    cubeTextureCustom=ramp1Texture;
                }else if((type+1)%4==0){
                    cubeVertices=ramp2ShortVertices;
                    cubeTextureCustom=ramp2Texture;
                }else if((type+2)%4==0){
                    cubeVertices=ramp3ShortVertices;
                    cubeTextureCustom=ramp3Texture;
                }else if((type+3)%4==0){
                    cubeVertices=ramp4ShortVertices;
                    cubeTextureCustom=ramp4Texture;
                }
                
            }
        

        for(int f=0;f<6;f++){
            if(!( isvisible&(1<<f) ) )continue;
            int size=face_size[x*(CHUNK_SIZE*CHUNK_SIZE*6)+z*(CHUNK_SIZE*6)+y*6+f];
            int mergeAxis;
            if(f==5||f==4||f==0||f==1){
                mergeAxis=0;
            }else{
                mergeAxis=2;
            }
            
            
            if(!is2){
                const int ff=(f==specialFace)?6:f;
                if(face_idx[ff]+FACE_VERTS>face_end[ff]){fillOverrun=true;continue;}   // FX-1
                vert_c=face_idx[ff];
                face_idx[ff]+=FACE_VERTS;
            }else{
                if(face_idx2[f]+FACE_VERTS>face_end2[f]){fillOverrun=true;continue;}   // FX-1
                vert_c=face_idx2[f];
                face_idx2[f]+=FACE_VERTS;

            }

            int sf=f*6*3;
            
            int bf=blockTypeFaces[type][f];
            bool nosidecolor=false;
            if(coloring){
                for(int i=0;i<3;i++)
                    paint[i]=1.0f;
                
                if(bf==TEX_GRASS_TOP||bf==TEX_GRASS_TOP2)
                {
                    
                    
                    for(int i=0;i<3;i++){
                        paint[i]=(float)(blockColor[TYPE_GRASS][i])/255;
                        if(paint[i]<0)paint[i]=0;
                    }
                }else if(bf==TEX_BLOCKTNT){
                    bf=TEX_BLOCKTNT;
                }
                else if(trait_hasUnpaintedTwin(bf)){
                    bf=trait_unpaintedTwin(bf);   // K.2-1 (D.2t: the colour art, drawn white)
                }else if(bf==TEX_GRASS_FLOWER){
                    // H.14: full-colour art, drawn white
                }else if(blockinfo[type]&IS_BLOCKTNT){
                    extern  int blockTntMap[BLOCK_IDS];
                    for(int i=0;i<3;i++){
                        paint[i]=(float)blockColor[ blockTntMap[type]][i]/255;
                    }
                } else if(bf==TEX_DIRT){
                    for(int i=0;i<3;i++)
                        paint[i]=(float)blockColor[TEX_DIRT][i]/255;
                } else if(!(blockinfo[type]&IS_LIQUID)&&type!=TYPE_VINE){
                    
                    
                    for(int i=0;i<3;i++){
                        paint[i]=(float)blockColor[type][i]/255;
                    }
                }
            }else{
                if(blockinfo[type]&IS_BLOCKTNT||type==TYPE_FIREWORK){
                    nosidecolor=true;
                    
                }
            }
                       CGPoint tp;
            tp=res->getBlockTexShort(bf);
            
            
            
            const int* qs=tc_quadSource(cubeVertices,f);   // OPT.F8: the face's 4 corners
            for(int q=0;q<FACE_VERTS;q++){
                const int v=qs[q];
                int sv=sf+v*3;
                // H.2: this vertex's top-face light -- the face's, or (Smooth) its corner's.
                const float* lt=light_top;
                if(f==5&&mshadeMode==SHADOW_SMOOTH)
                    lt=light_corner[(cubeShortVertices[sv]?2:0)+(cubeShortVertices[sv+2]?1:0)];
               
                for(int coord=0;coord<3;coord++){
                    
                    
                    if(isLiquid){
                        vert_array[vert_c].position[coord]=liquidCube[sv+coord]+4*offsets[coord];
                        
                    }else if(coord==mergeAxis){
                        
                        vert_array[vert_c].position[coord]=4*cubeVertices[sv+coord]*size+4*offsets[coord];  //crash count 1
                        
                    }
                    else{
                        vert_array[vert_c].position[coord]=4*cubeVertices[sv+coord]+4*offsets[coord];                    
                    }
                    int color;
                    if(type==TYPE_CLOUD&&f==4&&false)
                        color=light[coord]*paint[coord]*180;
                    else if(f==5){
                        // H.2: lt (above), never top_shadow (Shadow.h).
                        color=lt[coord]*paint[coord]*(float)cubeColors[f*3+coord];
                    }else if(type>=TYPE_STONE_SIDE1&&type<=TYPE_ICE_SIDE4&&sideface==f){
                        color=light[coord]*paint[coord]*wshadow;
                    }
                    else if(nosidecolor){
                        color=light[coord]*(float)cubeColors[f*3+coord];
                    }else
                        color=light[coord]*paint[coord]*(float)cubeColors[f*3+coord];
                    
                    if(burned){
                        color/=2.0f;
                    }
                    if(type==TYPE_LIGHTBOX||getBaseType(type)==TYPE_LAVA){
                        color=paint[coord]*255;
                    }
                    if(!nosidecolor&& color>paint[coord]*255) vert_array[vert_c].colors[coord]=paint[coord]*255;
                    else vert_array[vert_c].colors[coord]=color;
                }
                
                int st=f*6*2+v*2;
                
                vert_array[vert_c].texs[0]=4*cubeTextureCustom[st]*size;
                
                
                
                
                
                vert_array[vert_c].texs[1]=4*(cubeTextureCustom[st+1]*tp.y+tp.x);
                if(!(blockinfo[type]&IS_ATLAS2)){
                    vert_array[vert_c].colors[3]=0;
                }
                else{
                    if(blockinfo[type]&IS_WATER)vert_array[vert_c].colors[3]=145;
                    else
                        vert_array[vert_c].colors[3]=255;
                }
                
                vert_c++;
            }
        }

    }
    // FX-1 post-fill invariant: every face range filled exactly to its counted end. A miss means
    // the counting and fill passes disagree (rule 7): fatal under the sanitizer, else no mesh.
    for(int i=0;i<7;i++)
        if(face_idx[i]!=face_end[i]||face_idx2[i]!=face_end2[i])fillOverrun=true;
    if(fillOverrun){
        g_mesh_fill_mismatch++;
        fprintf(stderr,"rebuild2: count/fill mismatch at chunk (%d,%d,%d), mesh dropped\n",pbounds[0],pbounds[1],pbounds[2]);
#if EDEN_TC_ASAN
        abort();
#endif
        clearOldVerticesOnly=true;
        return 0;
    }

    layoutBuckets();
    for(int i=0;i<7;i++)
        visibleFaces[i]=false;
    vis_vertices=0;
   
    needsVBO=true;
    
    
    return 1;
	
}
// OPT.F8: the opaque face buckets' order in vertexBuffer. render() draws one span, from the first to the last
// visible bucket in this order; a hidden bucket inside it is back-facing from the eye (that is what hiding it
// means), so the GPU culls it and the image is the same. The order keeps the span short: the y pair round the
// always-drawn bucket 6, then z, then x (-x -z -y 6 +y +z +x). An eye outside the chunk on every axis sees one
// bucket of each pair, and the span holds 0-2 hidden ones. The transparent buckets stay 0..5 (render2 draws them
// as one span when all six are visible).
static const int kOpaqueOrder[7]={2,0,4,6,5,1,3};
void TerrainChunk::layoutBuckets(){
    int at=0;
    for(int k=0;k<7;k++){ face_idx[kOpaqueOrder[k]]=at; at+=num_vertices[kOpaqueOrder[k]]; }
    face_idx2[0]=0;
    for(int i=1;i<7;i++)face_idx2[i]=face_idx2[i-1]+num_vertices2[i-1];
}

// OPT.F8 (TerrainChunk.h): the quad index lists every chunk draws through, in place of 6 vertices a face and a
// per-chunk identity index buffer re-uploaded whenever the eye crossed a chunk plane. Grown by doubling; the u16
// list stops at 16,384 quads (65,536 vertices), a bigger chunk (small blocks) draws through the u32 one.
R::Buf tc_quadIndices(bool u32,int quads){
    static R::Buf buf[2];
    static int cap[2];
    const int k=u32?1:0;
    const int most=u32?INT32_MAX/FACE_INDICES:65536/FACE_VERTS;
    if(quads>most)quads=most;
    if(buf[k]&&cap[k]>=quads)return buf[k];
    int n=cap[k]?cap[k]:4096;
    while(n<quads)n*=2;
    if(n>most)n=most;
    if(!buf[k])buf[k]=R::bufCreate(R::BK_INDEX,R::U_STATIC);
    const int isz=u32?4:2;
    unsigned char* idx=(unsigned char*)malloc((size_t)n*FACE_INDICES*isz);
    if(!idx){fprintf(stderr,"out of memory for the quad index list\n");abort();}
    static const int kPat[FACE_INDICES]={0,1,2,2,1,3};
    for(int q=0;q<n;q++)
        for(int i=0;i<FACE_INDICES;i++){
            const unsigned v=(unsigned)(q*FACE_VERTS+kPat[i]);
            if(u32)((uint32_t*)idx)[q*FACE_INDICES+i]=v;
            else ((uint16_t*)idx)[q*FACE_INDICES+i]=(uint16_t)v;
        }
    R::bufData(buf[k],idx,n*FACE_INDICES*isz);
    g_f3.up_bytes+=n*FACE_INDICES*isz;
    free(idx);
    cap[k]=n;
    return buf[k];
}

// M3(a) (ROADMAP Phase M): persistent chunk VBOs. prepareVBO() used to glDeleteBuffers +
// glGenBuffers its buffer names on every re-mesh -- a window reload re-meshes every resident chunk,
// so a reload burst did ~1,500 buffer create/delete calls in a couple of seconds, and a WebGL
// implementation may keep a deleted buffer alive until the GPU has drained it. Same fix row E3 gave
// the object batches (TerrainRender.cpp objBatchDraw): keep the name, track its byte capacity, and
// glBufferSubData when the new geometry fits, glBufferData (grow only, never shrink) when it does
// not. prepareVBO() runs on the main thread.
// G.5b-6: the buffers are R::Buf (bufCreate/bufData/bufSubData/bufDestroy); same calls underneath.
// OPT.F5: a slot that meshes to nothing frees its buffer, and one whose capacity exceeds twice the
// new need is recreated at the new size, so a slot that streams from terrain to air or sparse keeps no
// largest-ever buffer.
static void chunkUploadArray(R::Buf* name,int* capBytes,const void* data,int bytes){
    if(*name&&(bytes<=0||*capBytes>2*bytes)){
        R::bufDestroy(*name);
        *name=0;
        *capBytes=0;
    }
    if(bytes<=0)return;
    g_f3.up_bytes+=bytes;
    if(*name==0){
        *name=R::bufCreate(R::BK_VERTEX,R::U_STATIC);
        if(*name==0)return;
        *capBytes=0;
    }
    if(bytes>*capBytes){
        R::bufData(*name,data,bytes);
        *capBytes=bytes;
    }else{
        R::bufSubData(*name,0,data,bytes);
    }
}
// Phase N Stage 1: opt-in mesh fingerprinting. Default OFF — this is a pass over every published
// vertex, and prepareVBO() runs for every re-meshed chunk. eden_debug_set_mesh_checksum() (a
// diagnostics-only export, port/src/harness/probes.cpp) is the only writer.
bool g_mesh_checksum_enabled = false;

// FNV-1a 64. Not a security hash — chosen because it is six lines with no dependency and its
// avalanche is far more than enough to catch a shifted vertex. `pad` is deliberately NOT hashed:
// it is the 2-byte alignment filler in vertexStructSmall (Graphics.h) that the mesher never
// assigns, so including it would make the fingerprint a function of allocation history.
static inline void eden_mesh_hash_span(unsigned long long& h, const void* p, unsigned n){
    const unsigned char* b=(const unsigned char*)p;
    for(unsigned i=0;i<n;i++){ h^=b[i]; h*=1099511628211ULL; }
}
static void eden_mesh_hash_vertices(unsigned long long& geom, unsigned long long& full,
                                    const vertexStructSmall* v, int count){
    eden_mesh_hash_span(geom,&count,sizeof(count));
    eden_mesh_hash_span(full,&count,sizeof(count));
    if(!v||count<=0) return;
    for(int i=0;i<count;i++){
        eden_mesh_hash_span(geom,v[i].position,sizeof(v[i].position));
        eden_mesh_hash_span(geom,v[i].texs,sizeof(v[i].texs));
        eden_mesh_hash_span(full,v[i].position,sizeof(v[i].position));
        eden_mesh_hash_span(full,v[i].texs,sizeof(v[i].texs));
        eden_mesh_hash_span(full,v[i].colors,sizeof(v[i].colors));
    }
}

void TerrainChunk::prepareVBO(){
    rebuildCounter=0;
    // Before anything below frees or zeroes them. n_vertices/n_vertices2 (not the rt* copies) are
    // the counts that match verticesbg/verticesbg2 at this instant — the rt* ones are only
    // assigned from them further down.
    if(g_mesh_checksum_enabled){
        if(clearOldVerticesOnly||!needsVBO){
            if(clearOldVerticesOnly){ geomHash=0; fullHash=0; }
        } else {
            unsigned long long geom=1469598103934665603ULL, full=1469598103934665603ULL;
            eden_mesh_hash_vertices(geom,full,verticesbg,n_vertices);
            eden_mesh_hash_vertices(geom,full,verticesbg2,n_vertices2);
            geomHash=geom; fullHash=full;
        }
    }
    // Q.1 F7: rebuild2() returns early for a chunk with no faces after filling objects, so an
    // objects-only chunk (a lone door, flower, golden cube) keeps them. The earlier early returns
    // leave num_objects counted but objects unallocated: that must read as 0.
    if(!objects)num_objects=0;
    if(clearOldVerticesOnly){
       
        n_vertices=0;
        n_vertices2=0;
        vis_vertices=0;
        for(int i=0;i<7;i++){
            num_vertices[i]=0;
            face_idx[i]=0;
            num_vertices2[i]=0;
            face_idx2[i]=0;
            visibleFaces[i]=0;
            
        }
        
        
        if(vertexBuffer2)
            R::bufDestroy(vertexBuffer2);
        if(vertexBuffer)
            R::bufDestroy(vertexBuffer);
        vertexBuffer=0;
        vertexBuffer2=0;
        vbCapacity=vb2Capacity=0;
        
        if(verticesbg)
        free(verticesbg);
        if(verticesbg2)
        free(verticesbg2);
        verticesbg=NULL;
        verticesbg2=NULL;
        needsVBO=false;
       
    }
    if(!needsVBO){return;}
   
    // M3(a): re-upload into the persistent buffer names rather than delete/recreate them. render()
    // early-returns on n_vertices==0 and render2() is only called for chunks with n_vertices2>0
    // (TerrainRender.cpp), so a name left allocated with stale contents is never drawn.
    chunkUploadArray(&vertexBuffer, &vbCapacity, verticesbg, sizeof(vertexStructSmall)*n_vertices);
    chunkUploadArray(&vertexBuffer2, &vb2Capacity, verticesbg2, sizeof(vertexStructSmall)*n_vertices2);
    if(verticesbg)
        free(verticesbg);
    if(verticesbg2)
        free(verticesbg2);
   
    verticesbg=NULL;
    verticesbg2=NULL;
    needsVBO=false;
    bakedNight=pendingNight;   // DN.5: the colours just uploaded were baked with this night bit
    
}

int TerrainChunk::getLand(int x,int z,int y){
	if(x<0||x>=CHUNK_SIZE||y<0||y>=CHUNK_SIZE||z<0||z>=CHUNK_SIZE)
	return getLandc(x+pbounds[0] ,z+pbounds[2] ,y+pbounds[1]);
	return pblocks[x*CHUNK_SIZE*CHUNK_SIZE+z*CHUNK_SIZE+y];
	
}


void TerrainChunk::setLand(int x,int z,int y,int type){
   
	if(x<0||x>=CHUNK_SIZE||y<0||y>=CHUNK_SIZE||z<0||z>=CHUNK_SIZE){
        ter->setLand(x+pbounds[0] ,z+pbounds[2] ,y+pbounds[1] ,type ,true);
	}else{		
        
		putBlock(CC(x,z,y),(block8)type);
        if(type)typesEmpty=false;    // R.2 (TerrainChunk.h): never leave an empty bit on a block
		ter->setLand(x+pbounds[0] ,z+pbounds[2] ,y+pbounds[1] ,type ,false);
	}

	
}


// B.5b-1a (ring streaming). unbuild(): OPT.F5 frees the GL buffers here too (a dropped slot that
// stays empty would otherwise keep its largest-ever buffer; the next upload re-creates one). Also
// resets the flags rebuild2() leaves behind (needsVBO, clearOldVerticesOnly, has_light), so a dropped
// chunk is in the same state however it got here -- which is what lets a walked window and a fresh
// load at the same spot hash equal (eden_debug_chunk_state). Main thread.
void TerrainChunk::dropGeometry(){
    clearMeshes();
	n_vertices=0;
    n_vertices2=0;
    vis_vertices=0;
    for(int i=0;i<7;i++){
        num_vertices[i]=0;
        face_idx[i]=0;
        num_vertices2[i]=0;
        face_idx2[i]=0;
        visibleFaces[i]=0;
    }
    geomHash=0;
    fullHash=0;
    if(vertexBuffer)R::bufDestroy(vertexBuffer);
    if(vertexBuffer2)R::bufDestroy(vertexBuffer2);
    vertexBuffer=vertexBuffer2=0;
    vbCapacity=vb2Capacity=0;
    needsVBO=false;
    clearOldVerticesOnly=false;
    has_light=false;
    num_lamps=0;
    meshed=false;
}
bool TerrainChunk::holdsGeometry() const{
    return n_vertices||n_vertices2||n_vertices||n_vertices2||needsVBO||
           verticesbg||verticesbg2||clearOldVerticesOnly||has_light;
}

TerrainChunk::~TerrainChunk(){
	
	
    clearMeshes();
    
	n_vertices=0;
    n_vertices2=0;
    vis_vertices=0;
    for(int i=0;i<7;i++){
        num_vertices[i]=0;
        face_idx[i]=0;
        num_vertices2[i]=0;
        face_idx2[i]=0;
        visibleFaces[i]=0;
        
    }
    for(int i=0;i<6;i++)
        pbounds[i]=0;
    
    if(vertexBuffer2)
        R::bufDestroy(vertexBuffer2);
    if(vertexBuffer)
        R::bufDestroy(vertexBuffer);
    vertexBuffer=0;
    vertexBuffer2=0;
    vbCapacity=vb2Capacity=0;
    dropPlanes();   // OPT.F4
}

void TerrainChunk::clearMeshes(){
    
    if(objects){free(objects);objects=NULL;}   // Q.1 F6: freed whatever num_objects says
    num_objects=0;
    if(verticesbg)
    free(verticesbg);
    if(verticesbg2)
    free(verticesbg2);
    verticesbg=NULL;
    verticesbg2=NULL;
    
    
   
	n_vertices=n_vertices2=0;
}


int TerrainChunk::render(){
    
	if(n_vertices==0)
        return 0;
   
   
	R::mv().push();
	R::mv().translate((pbounds[0]-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)*4, pbounds[1]*4, (pbounds[2]-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)*4);
    
	// G.5b-6: one R::drawWorld below over vertexBuffer + the quad index list (kFmtTerrain); the pass state,
	// fog and the atlas texture transform are Terrain::render's (Graphics::beginTerrain).
	

    extern Vector g_cullEye;   // Q.1 F19: the eye, not the third-person pivot (TerrainRender.cpp)
    const Vector* cam=&g_cullEye;
    visibleFaces[5]=cam->y>=pbounds[1]&&num_vertices[5]!=0;
    visibleFaces[1]=cam->z>=pbounds[2]&&num_vertices[1]!=0;
    visibleFaces[0]=cam->z<=pbounds[5]&&num_vertices[0]!=0;
    visibleFaces[3]=cam->x>=pbounds[0]&&num_vertices[3]!=0;
    visibleFaces[2]=cam->x<=pbounds[3]&&num_vertices[2]!=0;
    visibleFaces[4]=cam->y<=pbounds[4]&&num_vertices[4]!=0;
    visibleFaces[6]=num_vertices[6]!=0;

    // OPT.F8: one draw, the span of quads from the first to the last visible bucket (kOpaqueOrder), through the
    // shared quad index list: u16 while the span ends inside 65,536 vertices, u32 past it (FX-2's big chunks).
    int lo=-1,hi=-1;
    for(int k=0;k<7;k++)
        if(visibleFaces[kOpaqueOrder[k]]){ if(lo<0)lo=k; hi=k; }
    vis_vertices=0;
    if(lo>=0){
        const int first=face_idx[kOpaqueOrder[lo]];
        const int end=face_idx[kOpaqueOrder[hi]]+num_vertices[kOpaqueOrder[hi]];
        const int q0=first/FACE_VERTS;
        int nq=(end-first)/FACE_VERTS;
        idx32=end>65536;
        if(g_test_idx_cap&&idx32){ idx32=false; nq=MAX(0,MIN(nq,65536/FACE_VERTS-q0)); }
        drawFirst=q0*FACE_INDICES;
        vis_vertices=nq*FACE_INDICES;
    }
    if(vis_vertices!=0){
        R::Geometry g={};
        g.fmt=&R::kFmtTerrain; g.vbuf=vertexBuffer; g.ibuf=tc_quadIndices(idx32,drawFirst/FACE_INDICES+vis_vertices/FACE_INDICES);
        g.itype=idx32?R::I_U32:R::I_U16;
        g.first=drawFirst; g.count=vis_vertices; g.prim=R::TRIANGLES;
        const R::Rgba white={1,1,1,1};
        R::uv().push(); R::uv().scale(0.25f,0.25f,1);   // texs are stored x4 (small blocks crop a tile to 1/4 steps)
        R::drawWorld(g,Resources::getResources->atlas->name,white);
        R::uv().pop();
    }
   
    R::mv().pop();
    
	return vis_vertices;

	

	
}
void TerrainChunk::render2(){
   
    R::mv().push();
    R::uv().push(); R::uv().scale(0.25f,0.25f,1);   // texs are stored x4, as in render()
	R::mv().translate((pbounds[0]-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)*4, pbounds[1]*4, (pbounds[2]-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)*4);
	
	
	// G.5b-6: R::drawWorld over vertexBuffer2 (kFmtTerrain, atlas2); Terrain::render2 states the rest.
	// OPT.F8: vertex ranges drawn as their quads' ranges of the shared index list.
	const bool i32=n_vertices2>65536;
	R::Geometry g={};
	g.fmt=&R::kFmtTerrain; g.vbuf=vertexBuffer2; g.prim=R::TRIANGLES;
	g.ibuf=tc_quadIndices(i32,n_vertices2/FACE_VERTS); g.itype=i32?R::I_U32:R::I_U16;
	const R::Tex atlas2=Resources::getResources->atlas2->name;
	const R::Rgba white={1,1,1,1};
#define DRAW2(first_,count_) do{ g.first=(first_)/FACE_VERTS*FACE_INDICES; g.count=(count_)/FACE_VERTS*FACE_INDICES; R::drawWorld(g,atlas2,white); }while(0)
	
     extern Vector g_cullEye;   // Q.1 F19
     const Vector* cam=&g_cullEye;

    bool v5=cam->y>=pbounds[1]&&num_vertices2[5]!=0;
    bool v1=cam->z>=pbounds[2]&&num_vertices2[1]!=0;
    bool v0=cam->z<=pbounds[5]&&num_vertices2[0]!=0;
    bool v3=cam->x>=pbounds[0]&&num_vertices2[3]!=0;
    bool v2=cam->x<=pbounds[3]&&num_vertices2[2]!=0;
    bool v4=cam->y<=pbounds[4]&&num_vertices2[4]!=0;

    // Row #20 (perf-audit): faces 0-5 are laid out back-to-back in vertexBuffer2 by construction
    // (face_idx2[i]=num_vertices2[i-1]+face_idx2[i-1] above), so when EVERY face is being drawn —
    // the common case, since it just means the camera sits within this chunk's XYZ span — the six
    // draws below collapse into one glDrawArrays over the whole contiguous span instead of six
    // separate ones. This does submit the six faces in ascending-index order (0,1,2,3,4,5) rather
    // than the scrambled per-axis order the individual calls use, which only matters for
    // translucent overdraw between two DIFFERENT faces of the SAME chunk landing on the same
    // screen pixel at overlapping depth — for this stream (water/lava/glass/leaves quads facing
    // six different directions of one 16x16x64 chunk) that is not a real-world case, and the
    // cross-CHUNK back-to-front order this pass depends on (Terrain::render2's renderList2 qsort,
    // docs/rendering.md) is untouched either way. The partial-visibility case (fewer than six
    // faces — typically a chunk at the world's edge, where an order change would be most visible)
    // is deliberately left on the original per-face path below, unmodified.
    if(v0&&v1&&v2&&v3&&v4&&v5){
        int total=num_vertices2[0]+num_vertices2[1]+num_vertices2[2]+
                   num_vertices2[3]+num_vertices2[4]+num_vertices2[5];
        DRAW2(face_idx2[0], total);
    }else{
        if(v5) DRAW2(face_idx2[5], num_vertices2[5]);
        if(v1) DRAW2(face_idx2[1], num_vertices2[1]);
        if(v0) DRAW2(face_idx2[0], num_vertices2[0]);
        if(v3) DRAW2(face_idx2[3], num_vertices2[3]);
        if(v2) DRAW2(face_idx2[2], num_vertices2[2]);
        if(v4) DRAW2(face_idx2[4], num_vertices2[4]);
    }
#undef DRAW2

	R::uv().pop();
	R::mv().pop();
	
}


