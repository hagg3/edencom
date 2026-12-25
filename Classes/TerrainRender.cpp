//
//  TerrainRender.cpp
//  Terrain::render / render2 and the per-frame object batches.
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
#include "Horizon.h"      // RD.7c
#include "EdenWorldStore.h"   // MB.2: emod::SMALL_MAX_PER_CHUNK
#include <algorithm>
bool calculateLightingSlice();

void Terrain::colort(float r,float g,float b){
	Pen::color(r,g,b,1);
}
static TerrainChunk* renderList[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX*CHUNKS_PER_COLUMN_MAX];
static TerrainChunk* renderList2[CHUNKS_PER_SIDE_MAX*CHUNKS_PER_SIDE_MAX*CHUNKS_PER_COLUMN_MAX];
extern Vector g_cullEye;   // below (Q.1 F19)
static long g_mistCulled=0;   // AT.5: chunks skipped past a pulled-in fog end (--weather-selftest=mist)
long eden_mist_culled(void){ return g_mistCulled; }
// AT.8 (plan S1): the world-space centres of the recorded light cells (TerrainChunk::lamps) of chunks within
// `radius` blocks of the eye, at most `cap`. AT.11: only the chunk columns the radius reaches are walked (a few
// dozen slots, was the whole table), a slot whose chunk is not that column's (the toroidal window) is skipped,
// and when more than `cap` lamps are in range the nearest are kept. No voxel scan.
int eden_lamp_positions(float ex,float ey,float ez,float radius,int cap,float (*out)[3]){
    if(!chunkTablec||cap<=0)return 0;
    enum{CAND=256};
    static float cand[CAND][4];
    int n=0;
    const float r2=radius*radius;
    const int cx0=(int)floorf((ex-radius)/CHUNK_SIZE),cx1=(int)floorf((ex+radius)/CHUNK_SIZE);
    const int cz0=(int)floorf((ez-radius)/CHUNK_SIZE),cz1=(int)floorf((ez+radius)/CHUNK_SIZE);
    for(int cx=cx0;cx<=cx1;cx++)for(int cz=cz0;cz<=cz1;cz++){
        const int s=getColIndex(cx,cz);
        for(int band=0;band<CHUNKS_PER_COLUMN;band++){
            const TerrainChunk* c=chunkTablec[s*CHUNKS_PER_COLUMN+band];
            if(!c||!c->has_light||!c->num_lamps)continue;
            const int* b=c->pbounds;
            if(b[0]!=cx*CHUNK_SIZE||b[2]!=cz*CHUNK_SIZE)continue;
            for(int j=0;j<c->num_lamps&&n<CAND;j++){
                const float x=b[0]+c->lamps[j][0]+0.5f,y=b[1]+c->lamps[j][1]+0.5f,z=b[2]+c->lamps[j][2]+0.5f;
                const float d2=(x-ex)*(x-ex)+(y-ey)*(y-ey)+(z-ez)*(z-ez);
                if(d2>r2)continue;
                cand[n][0]=x;cand[n][1]=y;cand[n][2]=z;cand[n][3]=d2;n++;
            }
        }
    }
    if(n>cap){   // keep the nearest cap (selection: cap is small)
        for(int i=0;i<cap;i++){
            int m=i;
            for(int j=i+1;j<n;j++)if(cand[j][3]<cand[m][3])m=j;
            if(m!=i)for(int k=0;k<4;k++){const float t=cand[i][k];cand[i][k]=cand[m][k];cand[m][k]=t;}
        }
        n=cap;
    }
    for(int i=0;i<n;i++){out[i][0]=cand[i][0];out[i][1]=cand[i][1];out[i][2]=cand[i][2];}
    return n;
}
static void renderTree(int state){
    //once upon a time this descended an oct-tree, profiling showed it was useless, now just iterates through chunk list
    //P.7: one walk fills BOTH lists (was two walks, one per pass), one frustum test per chunk, table order kept.
    //in_view keeps its old meaning: membership in the transparent list (the second walk used to overwrite it).
    int n=CHUNKS_PER_SIDE*CHUNKS_PER_SIDE*CHUNKS_PER_COLUMN;
    int r1=chunks_rendered,r2=chunks_rendered2;
    // AT.5 (plan S3): when the weather pulls the fog in, a chunk wholly past its end would draw as pure fog
    // colour; skip it (draw culling only, as B.5a's view distance; P_ZFAR and the sky are untouched).
    const float mistCull=Graphics::mistCullDistance();
    const float mistCull2=(mistCull+1.0f)*(mistCull+1.0f);
    const Vector eye=g_cullEye;
    const bool far=horizon::drawn();   // RD.7c: the columns past the voxels' window are the horizon's
    const horizon::VoxelWindow vw=far?horizon::voxelWindow():horizon::VoxelWindow{0,0,0};
    for(int i=0;i<n;i++){
        TerrainChunk* chunk=chunkTablec[i];
        chunk->in_view=false;
        bool want1=chunk->n_vertices!=0||chunk->num_objects!=0;
        bool want2=chunk->n_vertices2!=0;
        if(!want1&&!want2)continue;
        if(far&&!vw.contains(chunk->pbounds[0]/CHUNK_SIZE,chunk->pbounds[2]/CHUNK_SIZE))continue;
        if(mistCull>0){
            const int* b=chunk->pbounds;
            const float dx=eye.x<b[0]?b[0]-eye.x:eye.x>b[3]?eye.x-b[3]:0.0f;
            const float dy=eye.y<b[1]?b[1]-eye.y:eye.y>b[4]?eye.y-b[4]:0.0f;
            const float dz=eye.z<b[2]?b[2]-eye.z:eye.z>b[5]?eye.z-b[5]:0.0f;
            if(dx*dx+dy*dy+dz*dz>mistCull2){ g_mistCulled++; continue; }
        }
        if(ViewTestAABB(chunk->rbounds,state)&VT_OUTSIDE) continue;
        if(want1)renderList[r1++]=chunk;
        if(want2){
            chunk->in_view=true;
            renderList2[r2++]=chunk;
        }
    }
    chunks_rendered=r1;
    chunks_rendered2=r2;
}
// Q.1 F19: the eye this frame's chunk face culling and transparent sort use. Set at the top of
// Terrain::render from Camera::viewPoints, so in third person (H.12) it is the real eye, not the
// pivot cam->px/py/pz, which sits up to CAM_TP_DIST away. First person: eye == pivot.
Vector g_cullEye;
int compare_back2front (const void *a, const void *b)
{
    TerrainChunk* first=*((TerrainChunk**)(a));
    TerrainChunk* second=*((TerrainChunk**)(b));
    Vector cam=g_cullEye;   // Q.1 F19: was World::getWorld->player->pos
    Vector center=MakeVector((first->pbounds[3]+first->pbounds[0])/2.0f,
                             (first->pbounds[4]+first->pbounds[1])/2.0f,
                             (first->pbounds[5]+first->pbounds[2])/2.0f);
    
    float dist=(cam.x-center.x)*(cam.x-center.x)+
    (cam.y-center.y)*(cam.y-center.y)+
    (cam.z-center.z)*(cam.z-center.z);
    
    center=MakeVector((second->pbounds[3]+second->pbounds[0])/2.0f,
                      (second->pbounds[4]+second->pbounds[1])/2.0f,
                      (second->pbounds[5]+second->pbounds[2])/2.0f);
    dist-=((cam.x-center.x)*(cam.x-center.x)+
           (cam.y-center.y)*(cam.y-center.y)+
           (cam.z-center.z)*(cam.z-center.z));
    
    if (dist > 0)
        return -1;
    else if (dist < 0)
        return 1;
    else
        return 0;
}
int compare_objects_back2front (const void *a, const void *b)
{
    StaticObject first=*((StaticObject*)(a));
    StaticObject second=*((StaticObject*)(b));
    Vector cam=World::getWorld->player->pos;
    Vector center=first.pos;
    
    float dist=(cam.x-center.x)*(cam.x-center.x)+
    (cam.y-center.y)*(cam.y-center.y)+
    (cam.z-center.z)*(cam.z-center.z);
    
    center=second.pos;
    dist-=((cam.x-center.x)*(cam.x-center.x)+
           (cam.y-center.y)*(cam.y-center.y)+
           (cam.z-center.z)*(cam.z-center.z));
    
    if (dist > 0)
        return -1;
    else if (dist < 0)
        return 1;
    else
        return 0;
}
extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;
static int frame=0;

static bool last_skycolor_was_defaultblue=false;

// -------------------------------------------------------------------------------------------------
// Staging for the per-frame object batches.
//
// Doors, golden cubes, portal frames, portal swirls and flowers are rebuilt on the CPU every frame
// (door swing, cube rotation, portal UV swirl, flower billboard yaw). Each batch fills its own heap
// array and is drawn from client memory, so the renderer copies it into its streaming ring. Do not give
// a batch a buffer it rewrites between draws (doors draw once per colour): every write would wait for
// the draw before it.
//
// objBatchStage() grows the array to fit (a golden cube is 144 vertices, a full flower list 60000) and
// returns NULL if it cannot, and every caller checks.
struct ObjectBatch {
    vertexObject* staging;     // CPU staging array
    int stagingCapacity;
};

static ObjectBatch g_doorBatch   = {NULL,0};
static ObjectBatch g_goldenBatch = {NULL,0};
static ObjectBatch g_portalBatch = {NULL,0};
static ObjectBatch g_swirlBatch  = {NULL,0};
static ObjectBatch g_flowerBatch = {NULL,0};

// Returns a staging array good for `verts` vertices, or NULL if it could not be had. Never shrinks:
// these are per-frame scratch buffers whose high-water mark is what matters.
static vertexObject* objBatchStage(ObjectBatch* b,int verts){
    if(verts<=0)return b->staging;
    if(verts>b->stagingCapacity){
        vertexObject* grown=(vertexObject*)realloc(b->staging,(size_t)verts*sizeof(vertexObject));
        if(grown==NULL)return NULL;   // old (smaller) array is still valid and still owned
        b->staging=grown;
        b->stagingCapacity=verts;
    }
    return b->staging;
}

// Draw `verts` staged vertices as one R:: draw (G.5b-6): the
// world program, or with `lit` R::drawLit under the LightSet the caller stated (doors, golden cubes;
// Settings > Video > Original lighting decides inside the renderer). kFmtObject carries the normals
// either way; the world program does not read them.
static void objBatchDraw(ObjectBatch* b,int verts,R::Tex tex,bool lit){
    if(verts<=0||b->staging==NULL)return;
    R::Geometry g={};
    g.fmt=&R::kFmtObject; g.vmem=b->staging; g.itype=R::I_NONE; g.first=0; g.count=verts; g.prim=R::TRIANGLES;
    const R::Rgba white={1,1,1,1};
    if(lit)R::drawLit(g,tex,white);
    else R::drawWorld(g,tex,white);
}
// -------------------------------------------------------------------------------------------------

// -------------------------------------------------------------------------------------------------
// Terrain::render's passes: chunks, then the per-frame objects (doors, golden cubes, portal frames),
// the horizon, the sky and last the portal swirls.

extern const int16_t cubeShortVertices[36*3];
extern const int16_t cubeTexture[36*2];
extern const float cubeNormals[36*3];

// DN.5: with the day/night cycle on, each chunk is drawn under the world light that matches the night
// bit its colours were baked with (SkyCycle::worldLight). Off: never set, (1,1,1). AT.2a: also on
// with Gameplay > Weather (the overcast multiplier rides in worldLight).
static void drawChunks(bool dnLight){
    float wlDay[3],wlNight[3];
    if(dnLight){ SkyCycle::worldLight(false,wlDay); SkyCycle::worldLight(true,wlNight); }
    for(int i=0;i<chunks_rendered&&!pexp(EDEN_PEXP_NOCHUNKS);i++){
        if(dnLight){ const float* w=renderList[i]->bakedNight?wlNight:wlDay; R::setWorldLight(w[0],w[1],w[2]); }
        vertices_rendered+=renderList[i]->render();
    }
}

// The doors, golden cubes and portals of the chunks in view, in renderList order. The caps are stock.
enum{MAX_DOORS_DRAWN=500,MAX_GOLDEN_DRAWN=300,MAX_PORTALS_DRAWN=300,MAX_SWIRLS_DRAWN=200};
struct ObjectsInView {
    StaticObject* door[MAX_DOORS_DRAWN];
    StaticObject* golden[MAX_GOLDEN_DRAWN];
    StaticObject* portal[MAX_PORTALS_DRAWN];
    int doors,goldens,portals;
};

static void collectObjects(ObjectsInView& in){
    in.doors=in.goldens=in.portals=0;
    for(int i=0;i<chunks_rendered;i++){
        for(int j=0;j<renderList[i]->num_objects;j++){
            StaticObject* o=&renderList[i]->objects[j];
            if(o->type==TYPE_DOOR_TOP){ if(in.doors<MAX_DOORS_DRAWN)in.door[in.doors++]=o; }
            else if(o->type==TYPE_GOLDEN_CUBE){ if(in.goldens<MAX_GOLDEN_DRAWN)in.golden[in.goldens++]=o; }
            else if(o->type==TYPE_PORTAL_TOP){ if(in.portals<MAX_PORTALS_DRAWN)in.portal[in.portals++]=o; }
        }
    }
}

// Which way a door or portal panel faces: `rot` plus its quarter turns, and the shift (in quarter
// blocks) that brings the turned panel back inside its cell.
struct Facing { float rot,x,z; };
static Facing facingOf(int dir,float rot){
    Facing f={rot,0,0};
    if(dir==0){ f.x=4; f.rot+=M_PI/2; }
    else if(dir==1){ f.rot+=M_PI; f.x=4; f.z=4; }
    else if(dir==2){ f.rot+=M_PI+M_PI/2; f.z=4; }
    if(f.rot>2*M_PI)f.rot-=(int)(f.rot/(2*M_PI))*(2*M_PI);
    return f;
}
// A portal's frame and its swirl.
static Facing portalFacing(const StaticObject* portal){ return facingOf((portal->dir+3)%4,0); }

// `vc` (quarter blocks from the object's corner) in the window's vertex space.
static void placeVertex(vertexObject& out,const StaticObject* o,Vector vc){
    out.position[0]=4*(o->pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)+vc.x;
    out.position[1]=4*o->pos.y+vc.y;
    out.position[2]=4*(o->pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)+vc.z;
}
static void setColour(vertexObject& out,Vector c){
    out.colors[0]=c.x*255;
    out.colors[1]=c.y*255;
    out.colors[2]=c.z*255;
    out.colors[3]=255;
}
// The colour a painted object is multiplied by.
static Vector paintTint(int color){
    extern Vector colorTable[256];
    return color==0?MakeVector(1,1,1):colorTable[color];
}
// Vertex k of a door or portal frame: the two broad faces take the whole tile (the first mirrored),
// the edges a line of it.
static void panelUV(vertexObject& out,int k){
    out.texs[0]=k<6?1-cubeTexture[k*2]:cubeTexture[k*2];
    out.texs[1]=k>=12?0:cubeTexture[k*2+1]*ATLAS_TILES;
}

// G.5b-6: doors and golden cubes are R::drawLit (smooth shaded); this is the doors' LightSet, which
// drawGoldenCubes then changes. The positions were loaded under an identity modelview: eye space.
static R::LightSet objectLights(){
    const bool isNight=sky_isNight();
    float position[4] = {0.0f,0.0f, 0.0f, 1.0f};
    float ambient[4]  = {0.3f, 0.3f, 0.3f, 1.0f};
    float diffuse[4]  = {0.7f, 0.7f, 0.7f, 1.0f};
    float position2[4] = {1.0f,1.0f, 0.0f, 1.0f};
    float ambient2[4]  = {0.3f, 0.3f, 0.3f, 1.0f};
    float diffuse2[4]  = {0.3f, 0.3f, 0.3f, 1.0f};

    if(SkyCycle::enabled()){   // the cycle itself, not lightActive(): weather alone keeps the stock pick
        // DN.5: the stock day and night values below, blended for the clock (SkyCycle::blendLight).
        const float NA[3]={0.17f,0.17f,0.17f}, ND[3]={0.3f,0.3f,0.3f};
        const float NA2[3]={0.15f,0.15f,0.15f}, ND2[3]={0.15f,0.15f,0.15f};
        SkyCycle::blendLight(ambient,NA,ambient);
        SkyCycle::blendLight(diffuse,ND,diffuse);
        SkyCycle::blendLight(ambient2,NA2,ambient2);
        SkyCycle::blendLight(diffuse2,ND2,diffuse2);
    }else if(isNight){
        for(int c=0;c<3;c++){
            ambient[c]=0.17f; diffuse[c]=0.3f;
            ambient2[c]=0.15f; diffuse2[c]=0.15f;
        }
    }

    if(Weather::active()){   // AT.2a: the overcast multiplier for the LightSet-lit doors (1.0 when clear)
        const float m=Weather::lightMul();
        for(int c=0;c<3;c++){ ambient[c]*=m; diffuse[c]*=m; ambient2[c]*=m; diffuse2[c]*=m; }
    }

    // Doors: LIGHT0 at the eye, LIGHT1 off, ES 1.1's default model ambient 0.2 and material specular 0
    // (the golden cube puts it back to 0 after itself), so no highlight.
    R::LightSet lights={};
    lights.light[0].on=true;
    for(int i=0;i<4;i++){
        lights.light[0].pos[i]=position[i];
        lights.light[0].ambient[i]=ambient[i];
        lights.light[0].diffuse[i]=diffuse[i];
        lights.light[1].pos[i]=position2[i];
        lights.light[1].ambient[i]=ambient2[i];
        lights.light[1].diffuse[i]=diffuse2[i];
        lights.modelAmbient[i]=i<3?0.2f:1.0f;
    }
    return lights;
}

// Doors, one draw per paint colour (each has its own texture). The swing advances here, and in a
// multiplayer session so does the sound.
static void drawDoors(Terrain& terrain,const ObjectsInView& in){
    vertexObject* out=objBatchStage(&g_doorBatch,in.doors*6*6);
    if(!out)return;
    enum{COLOURS=60};   // a door of a colour past these is neither drawn nor swung
    // Group by colour, keeping the list's order within one: colour c is byColour[first[c]..first[c+1]).
    int first[COLOURS+1]={0},next[COLOURS];
    StaticObject* byColour[MAX_DOORS_DRAWN];
    for(int i=0;i<in.doors;i++){ const int c=in.door[i]->color; if(c<COLOURS)first[c+1]++; }
    for(int c=0;c<COLOURS;c++){ first[c+1]+=first[c]; next[c]=first[c]; }
    for(int i=0;i<in.doors;i++){ const int c=in.door[i]->color; if(c<COLOURS)byColour[next[c]++]=in.door[i]; }

    for(int clr=0;clr<COLOURS;clr++){
        int vert=0;
        for(int i=first[clr];i<first[clr+1];i++){
            StaticObject* door=byColour[i];
            const int ani=terrain.doorIsOpen(door->pos.x,door->pos.z,door->pos.y)?-1:1;
            if(ani!=door->ani&&MpWorld::active())   // elsewhere toggleDoor() plays it
                Resources::getResources->playSound(ani<0?S_DOOR_OPEN:S_DOOR_CLOSED);
            door->ani=ani;
            const Facing face=facingOf(door->dir,door->rot);   // the swing as it stood last frame
            door->rot+=6*last_etime*ani;
            if(door->rot<0)door->rot=0;
            if(door->rot>M_PI/2)door->rot=M_PI/2;
            const Rotation turn(MakeVector(0,face.rot,0));

            for(int k=0;k<6*6;k++){
                Vector vc=turn.apply(MakeVector(cubeShortVertices[k*3]*4,cubeShortVertices[k*3+1]*2*4,cubeShortVertices[k*3+2]*.60f-.30));
                vc.x+=face.x;
                vc.z+=face.z;
                if(vc.x<0)vc.x=0;
                if(vc.z<0)vc.z=0;
                if(vc.x>4)vc.x=4;
                if(vc.z>4)vc.z=4;
                placeVertex(out[vert],door,vc);
                const Vector vn=turn.apply(MakeVector(cubeNormals[k*3],cubeNormals[k*3+1],cubeNormals[k*3+2]));
                out[vert].normal[0]=vn.x;
                out[vert].normal[1]=vn.y;
                out[vert].normal[2]=vn.z;
                panelUV(out[vert],k);
                setColour(out[vert],MakeVector(1,1,1));
                vert++;
            }
        }
        if(vert!=0)objBatchDraw(&g_doorBatch,vert,Resources::getResources->getDoorTex(clr),true);
    }
}

// The golden cubes: each face cut into TESS x TESS quads so the sphere map bends across it. Golden
// cubes are LIGHT1 alone, white specular on light and material, shininess 100 (the UVs come from
// CalcEnvMap, which needs setViewNow() this frame).
static void drawGoldenCubes(const ObjectsInView& in,R::LightSet lights){
    enum{TESS=2,CUBE_VERTS=6*TESS*TESS*6};
    const float tessf=1.0f/(float)TESS;
    // Q.1 F9: every cube turns together, so the turned corners and normals are built once a frame.
    // Most of a face's vertices repeat a corner: twin[g] is the first with g's position and normal,
    // whose sphere-map UV g shares.
    Vector corner[CUBE_VERTS],normal[CUBE_VERTS];
    int twin[CUBE_VERTS];
    const Rotation turn(gcrot);
    int idx=0;
    for(int f=0;f<6;f++)
        for(int x=0;x<TESS;x++){
            const float xoff=x*tessf;
            for(int y=0;y<TESS;y++){
                const float yoff=y*tessf;
                for(int qc=0;qc<6;qc++){
                    const int k=f*6+qc;
                    const int16_t* v=&cubeShortVertices[k*3];
                    Vector vc;
                    if(f==0||f==1){
                        vc=MakeVector(v[0]*tessf+xoff-.5f,v[1]*tessf+yoff-.5f,v[2]-.5f);
                    }else if(f==2||f==3){
                        vc=MakeVector(v[0]-.5f,v[1]*tessf+yoff-.5f,v[2]*tessf+xoff-.5f);
                    }else{
                        vc=MakeVector(v[0]*tessf+yoff-.5f,v[1]-.5f,v[2]*tessf+xoff-.5f);
                    }
                    corner[idx]=turn.apply(vc);
                    normal[idx]=turn.apply(MakeVector(cubeNormals[k*3],cubeNormals[k*3+1],cubeNormals[k*3+2]));
                    int t=0;
                    while(t<idx&&(memcmp(&corner[t],&corner[idx],sizeof(Vector))||memcmp(&normal[t],&normal[idx],sizeof(Vector))))t++;
                    twin[idx]=t;
                    idx++;
                }
            }
        }

    vertexObject* out=objBatchStage(&g_goldenBatch,in.goldens*CUBE_VERTS);
    int vert=0;
    for(int i=0;out&&i<in.goldens;i++){
        const StaticObject* cube=in.golden[i];
        const Vector tint=paintTint(cube->color);
        for(int g=0;g<CUBE_VERTS;g++){
            Vector vc=corner[g];
            vc.x+=.5f;
            vc.y+=.5f;
            vc.z+=.5f;
            out[vert].normal[0]=normal[g].x;
            out[vert].normal[1]=normal[g].y;
            out[vert].normal[2]=normal[g].z;
            out[vert].position[0]=4*(cube->pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)+1+2.3*vc.x;
            out[vert].position[1]=4*cube->pos.y+1+2.3*vc.y;
            out[vert].position[2]=4*(cube->pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)+1+2.3*vc.z;
            if(twin[g]==g){
                CalcEnvMap(&out[vert]);
            }else{
                const vertexObject& first=out[vert-g+twin[g]];
                out[vert].texs[0]=first.texs[0];
                out[vert].texs[1]=first.texs[1];
            }
            setColour(out[vert],tint);
            vert++;
        }
    }

    lights.light[0].on=false;
    lights.light[1].on=true;
    for(int i=0;i<4;i++){
        lights.light[1].specular[i]=1.0f;
        lights.matSpecular[i]=1.0f;
    }
    lights.shininess=100.0f;
    R::setLights(lights);
    objBatchDraw(&g_goldenBatch,vert,Resources::getResources->getTex(ICO_SPHEREMAP)->name,true);
}

// The portals' stone frames. Returns the texture it bound (or would have).
static R::Tex drawPortalFrames(const ObjectsInView& in){
    vertexObject* out=objBatchStage(&g_portalBatch,in.portals*6*6);
    int vert=0;
    for(int i=0;out&&i<in.portals;i++){
        const StaticObject* portal=in.portal[i];
        const Facing face=portalFacing(portal);
        const Rotation turn(MakeVector(0,face.rot,0));
        for(int k=0;k<6*6;k++){
            Vector vc=turn.apply(MakeVector(cubeShortVertices[k*3]*4,cubeShortVertices[k*3+1]*2*4,cubeShortVertices[k*3+2]*.25f-.25f));
            vc.x+=face.x;
            vc.z+=face.z;
            placeVertex(out[vert],portal,vc);
            panelUV(out[vert],k);
            setColour(out[vert],MakeVector(1,1,1));
            vert++;
        }
    }
    const R::Tex tex=Resources::getResources->getTex(ICO_PORTAL)->name;
    objBatchDraw(&g_portalBatch,vert,tex,false);
    return tex;
}

// The spinning face inside each frame: no blend, unfogged (see drawSky). Returns the last texture
// bound: its own, or `bound` when there is nothing to draw.
static R::Tex drawPortalSwirls(const ObjectsInView& in,R::Tex bound){
    R::setState(R::State{R::B_OFF,true,true,true,0.0f,0.0f});
    const int portals=in.portals<MAX_SWIRLS_DRAWN?in.portals:MAX_SWIRLS_DRAWN;
    vertexObject* out=objBatchStage(&g_swirlBatch,portals*6);
    const Rotation spin(portal_rot);
    int vert=0;
    for(int i=0;out&&i<portals;i++){
        const StaticObject* portal=in.portal[i];
        const Facing face=portalFacing(portal);
        const Rotation turn(MakeVector(0,face.rot,0));
        const Vector tint=paintTint(portal->color);
        for(int k=0;k<6;k++){
            Vector vc=MakeVector((cubeShortVertices[k*3]-cubeShortVertices[k*3]*20.0f/64.0f+10.0f/64.0f)*4,
                                 (cubeShortVertices[k*3+1]*2-(cubeShortVertices[k*3+1]*(6.0f/64.0f+4.0f/64.0f))+4.0f/64.0f)*4,
                                 cubeShortVertices[k*3+2]*.25f-.26f);
            vc=turn.apply(vc);
            vc.x+=face.x;
            vc.z+=face.z;
            placeVertex(out[vert],portal,vc);
            const Vector uv=spin.apply(MakeVector((cubeTexture[k*2+0]*(.723-.276f)+.276f)-.5f,(cubeTexture[k*2+1]*(.947-.053f)+.053f)-.5f,0));
            out[vert].texs[0]=uv.x+.5f;
            out[vert].texs[1]=(uv.y+.5f)*ATLAS_TILES;
            setColour(out[vert],tint);
            vert++;
        }
    }
    if(vert!=0){
        bound=Resources::getResources->getTex(ICO_SWIRL)->name;
        objBatchDraw(&g_swirlBatch,vert,bound,false);
    }
    return bound;
}

// The sky, sun and moon, in an ortho bracket. Fog stays off from here to the end of Terrain::render
// (the swirls too). Depth test and write and cull as the pass; the BW layer alpha-blends over the
// first one. `handoffColor` gets the colour of the blended layer, when one was drawn.
static void drawSky(Vector skycolor,Vector final_skycolor,float handoffColor[4]){
    R::fogOff();
    R::waterTintOff();     // AT.8
    R::proj().push();
    R::proj().loadIdentity();
    const float skyW=SCREEN_WIDTH*2,skyH=SCREEN_HEIGHT*2;   // every target is an iPad with a Retina screen
    R::proj().ortho(0, skyW, 0, skyH, -1, P_ZFAR);
    R::mv().push();
    R::mv().loadIdentity();
    const R::State skyOpaque={R::B_OFF,true,true,true,0.0f,0.0f};
    const R::State skyBlend={R::B_ALPHA,true,true,true,0.0f,0.0f};
    const CGRect screen=CGRectMake(0,0, SCREEN_WIDTH,SCREEN_HEIGHT);
    extern Vector colorTable[256];
    if(SkyCycle::enabled()){
        // DN.3: the day/night cycle owns the sky: keyframed gradient + horizon glow + stars (SkyLook.cpp).
        // The painted region sky and its blend state are left as they are (plan D6).
        SkyLook::drawSky(skyW,skyH,P_ZFAR);
    }else if(v_equals(final_skycolor,colorTable[14])){
        last_skycolor_was_defaultblue=true;
        R::setState(skyOpaque);
        Resources::getResources->getTex(ICO_SKY_BOX)->drawSky(screen,-P_ZFAR/1.000001,1,1,1,1);
        if(  blending_alpha>0&&
           (blending||
            !v_equals(final_skycolor,skycolor)  )
           ){
            if(!blending){
                blending=true;
                blending_alpha=1.0f;
            }
            const Vector v=skycolor;
            R::setState(skyBlend);
            Resources::getResources->getTex(ICO_SKY_BOX_BW)->drawSky(screen,-P_ZFAR/1.000004,v.x,v.y,v.z,blending_alpha);
            handoffColor[0]=v.x; handoffColor[1]=v.y; handoffColor[2]=v.z; handoffColor[3]=blending_alpha;
            if(blending_alpha<0){
                blending=false;
            }
        }else{
            if(v_equals(final_skycolor,skycolor)){
                blending_alpha=1.0f;
                blending=false;
            }
        }
    }else{
        if( last_skycolor_was_defaultblue){
            blending=true;
            blending_alpha=0.0f;
            last_skycolor_was_defaultblue=false;
        }
        const Vector v=skycolor;
        if(blending){
            R::setState(skyOpaque);
            Resources::getResources->getTex(ICO_SKY_BOX)->drawSky(screen,-P_ZFAR/1.000001,1,1,1,1);
            if(blending_alpha>1.0f){
                blending=false;
            }
            R::setState(skyBlend);
            Resources::getResources->getTex(ICO_SKY_BOX_BW)->drawSky(screen,-P_ZFAR/1.000004,v.x,v.y,v.z,blending_alpha);
        }else{
            R::setState(skyOpaque);
            Resources::getResources->getTex(ICO_SKY_BOX_BW)->drawSky(screen,-P_ZFAR/1.000001,v.x,v.y,v.z,1.0f);
        }
    }
    if(!SkyCycle::enabled()&&Weather::active()&&Weather::skyGrey()>0){
        // AT.2a: cycle off, overcast: the stock/painted sky blended toward its grey (Weather::greySky) by one
        // tinted ICO_SKY_BOX_BW pass a hair nearer than the stock overlays. Only while the sky is greyed.
        Vector v=skycolor;
        if(v_equals(final_skycolor,colorTable[14]))v=MakeVector(0.5,0.72,0.9);   // the stock fog's blue
        const float t=Weather::skyGrey();
        const float luma=0.8f*(0.299f*v.x+0.587f*v.y+0.114f*v.z);
        R::setState(skyBlend);
        Resources::getResources->getTex(ICO_SKY_BOX_BW)->drawSky(screen,-P_ZFAR/1.000006,luma,luma,luma,t);
    }
    if(SkyCycle::enabled()){ R::setState(skyBlend); SkyCycle::drawSunMoon(); }   // DN.4: no-op unless Gameplay > Day/night cycle
    R::mv().pop();
    R::proj().pop();
}

void Terrain::render(){
    { Vector at; World::getWorld->cam->viewPoints(&g_cullEye,&at); }   // Q.1 F19, before render2 too
    Graphics::beginTerrain();

    vertices_rendered=0;
    chunks_rendered=chunks_rendered2=0;

    R::uv().scale(1,1.0f/ATLAS_TILES,1);
    R::mv().push();
    pass_begin(P_R_CULL);
    renderTree(0);
    pass_end(P_R_CULL);

    const bool dnLight=SkyCycle::lightActive();
    pass_begin(P_R_CHUNKS);
    drawChunks(dnLight);
    pass_end(P_R_CHUNKS);

    pass_begin(P_R_OBJECTS);
    // DN.5: doors and golden cubes are not baked; with Original lighting off they draw on program 1, so
    // they take the day-baked world light (with it on, the LightSets carry the clock instead).
    if(dnLight){
        float wl[3]; SkyCycle::worldLight(false,wl); R::setWorldLight(wl[0],wl[1],wl[2]);
    }
    const R::LightSet lights=objectLights();
    R::setLights(lights);
    ObjectsInView inView;
    collectObjects(inView);
    setViewNow();
    drawDoors(*this,inView);
    drawGoldenCubes(inView,lights);
    if(dnLight)R::setWorldLight(1,1,1);   // DN.5: the portals glow at any hour
    const R::Tex portalTex=drawPortalFrames(inView);
    pass_end(P_R_OBJECTS);

    const bool far=horizon::drawn();
    if(far){
        pass_begin(P_R_HORIZON);
        horizon::render();
        pass_end(P_R_HORIZON);
        R::depthRange(0,1);   // the sky, the sun and the clouds stay at the back, behind the horizon
    }

    pass_begin(P_R_SKY);
    float handoffColor[4]={1,1,1,1};   // the current colour the stock glColor4f calls left behind
    drawSky(skycolor,final_skycolor,handoffColor);
    Clouds::render();   // AT.6: after the sky, sun and moon, depth-tested against the opaque terrain (plan P5)
    if(far)R::depthRange(0,horizon::kVoxelDepth);
    pass_end(P_R_SKY);

    pass_begin(P_R_OBJECTS);
    const R::Tex handoffTex=drawPortalSwirls(inView,portalTex);
    pass_end(P_R_OBJECTS);

    R::mv().pop();
    R::uv().scale(1,(float)ATLAS_TILES,1);
    // What the stock pass left for the HUD's pen (G.5b-7): the last texture bound and the sky's last
    // colour.
    Pen::texture(handoffTex);
    Pen::color(handoffColor[0],handoffColor[1],handoffColor[2],handoffColor[3]);

    firstframe=false;
    if(pendingRespawnSound){pendingRespawnSound=false;Resources::getResources->playSound(S_RESPAWN);}   // H.9
    Graphics::endTerrain();
}
int getFlowerIndex(int color){
    if(color==0)return 31;
    color--;
    int hue=color%9;
    int sat=color/9;
    
    return hue*3+sat/2;
}
void Terrain::render2(){
    // G.5b-6: the transparent pass on R::. Alpha blend (SA,1-SA), depth test and write, cull, the world
    // fog; the blocks' x0.25; the atlas scale plus the liquid row shift on R::uv(). Graphics::endTerrain
    // closes it as it closes Terrain::render.
    const R::State st={R::B_ALPHA,true,true,true,0.0f,0.0f};
    R::setState(st);
    Graphics::applyWorldFog();
    Graphics::applyHeightFog();   // AT.5: before the x0.25 (the plane is the camera's view)
    Graphics::applyWaterTint();   // AT.8: likewise (state it before the x0.25: it reads the camera's view)
	R::mv().push();
	R::mv().scale(.25f,.25f,.25f);
    R::uv().scale(1,1.0f/ATLAS_TILES,1);
    R::mv().push();
    frame=(frame+1)%128;
    R::uv().translate(0,(int)(frame/16),0);
    
    secondPass=true;
    pass_begin(P_R_CULL);
    //P.7: renderList2 was filled by the single renderTree walk above
    qsort (renderList2, chunks_rendered2, sizeof (TerrainChunk*), compare_back2front);
    pass_end(P_R_CULL);
    
    // DN.5: as Terrain::render's opaque chunks, per chunk by the night bit it was baked with.
    const bool dnLight=SkyCycle::lightActive();   // AT.2a: cycle or weather
    float wlDay[3],wlNight[3];
    if(dnLight){ SkyCycle::worldLight(false,wlDay); SkyCycle::worldLight(true,wlNight); }
    pass_begin(P_R_TCHUNKS);
    for(int i=0;i<chunks_rendered2&&!pexp(EDEN_PEXP_NOCHUNKS);i++){
        if(dnLight){ const float* w=renderList2[i]->bakedNight?wlNight:wlDay; R::setWorldLight(w[0],w[1],w[2]); }
        renderList2[i]->render2();
    }
    pass_end(P_R_TCHUNKS);
    R::waterTintOff();   // AT.8: the chunk draws only (the objects below are not water)
    pass_begin(P_R_OBJECTS);
    R::uv().translate(0,-(int)(frame/16),0);
    R::uv().scale(1,(float)ATLAS_TILES,1);

    setViewNow();
#define MAX_FLOWERS 10000
    static StaticObject flowerList[MAX_FLOWERS];   // main thread only; 320 KB is too much stack for iOS/Windows
    
    int flowers=0;
    for(int i=0;i<chunks_rendered;i++){
        for(int j=0;j<renderList[i]->num_objects;j++){
            if(renderList[i]->objects[j].type!=TYPE_FLOWER)continue;
            if(flowers>=MAX_FLOWERS)break;
            flowerList[flowers]=renderList[i]->objects[j];
            flowers++;
        }
    }
    
    qsort (flowerList, flowers, sizeof (StaticObject), compare_objects_back2front);
    extern Vector colorTable[256];
    bool isNight=sky_isNight();
    // 6 vertices per billboard. MAX_FLOWERS of them is 60000, which never fitted the old
    // 300*6*6 (10800) stack array -- 1801 visible flowers overran it.
    vertexObject* objVertices=objBatchStage(&g_flowerBatch,flowers*6);
    int vert=0;
    for(int i=0;objVertices&&i<flowers;i++){
        // The billboard turns to face the player: one angle for all six vertices.
        Vector dir;
        dir.y=0;
        dir.x=flowerList[i].pos.x+.5f-World::getWorld->player->pos.x;
        dir.z=flowerList[i].pos.z+.5f-World::getWorld->player->pos.z;
        const float targetangle=(atan2(dir.z,dir.x)-atan2(0,1))-M_PI_2;
        const Rotation turn(MakeVector(0,targetangle,0));
        for(int k=0;k<6;k++){
            Vector vc=MakeVector((cubeShortVertices[k*3]-.5f)*.5f,cubeShortVertices[k*3+1],cubeShortVertices[k*3+2]);
            vc=turn.apply(vc);
            vc.x+=.5f;
            vc.z+=.5f;
            
            objVertices[vert].position[0]=4*(flowerList[i].pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)+4*vc.x;
            objVertices[vert].position[1]=4*flowerList[i].pos.y+4*vc.y;
            objVertices[vert].position[2]=4*(flowerList[i].pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)+4*vc.z;
            
            int sidx=getFlowerIndex(flowerList[i].color);
            
            int row=sidx/8;
            int col=sidx%8;
            float width=1/8.0f;
            float height=1/4.0f;
            objVertices[vert].texs[0]=cubeTexture[k*2+0]*width+col*width;
            objVertices[vert].texs[1]=cubeTexture[k*2+1]*height+row*height;
            
            extern Vector colorTable[256];
            Vector color=colorTable[flowerList[i].color];
            color.x=color.y=color.z=1;
            
            float skylight=.35f;
            if(!isNight)skylight=1.0f;
            float light[3];
            calcLight3(flowerList[i].pos.x,flowerList[i].pos.z,flowerList[i].pos.y,skylight,light);
            if(light[0]>1){
                light[0]=1;
            }if(light[1]>1){
                light[1]=1;
            }
            if(light[2]>1){
                light[2]=1;
            }
            
            objVertices[vert].colors[0]=color.x*255*light[0];
            objVertices[vert].colors[1]=color.y*255*light[1];
            objVertices[vert].colors[2]=color.z*255*light[2];
            objVertices[vert].colors[3]=255;
            vert++;
        }
        
    }
    
    const R::Tex flowerTex=Resources::getResources->getTex(ICO_FLOWER)->name;
    // DN.5: the flowers are lit every frame with today's night bit, so they take that bit's world light.
    if(dnLight){ const float* w=isNight?wlNight:wlDay; R::setWorldLight(w[0],w[1],w[2]); }
    objBatchDraw(&g_flowerBatch,vert,flowerTex,false);
    if(dnLight)R::setWorldLight(1,1,1);
    pass_end(P_R_OBJECTS);

    secondPass=false;
	R::mv().pop();
    // The flower texture stays the pen's binding, as the stock pass left it (G.5b-7).
    Pen::texture(flowerTex);
    Pen::depthWrite(true);
    Graphics::endTerrain();
    
}
