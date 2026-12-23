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
#include "FileManagerHelper.h"   // fmh_defaultBandCount (Stage R / R.2b)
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
extern bool SUPPORTS_OGL2;
extern float SCREEN_HEIGHT;
static int frame_counter=0;
static int frame=0;


static bool last_skycolor_was_defaultblue=false;

// -------------------------------------------------------------------------------------------------
// Persistent dynamic VBOs for the per-frame object batches (perf-audit row 23/E3, 2026-08-06).
//
// Doors, golden cubes, portal frames, portal swirls and flowers are still REBUILT ON THE CPU every
// frame -- they animate (door swing angle, cube rotation, portal UV swirl, flower billboard yaw) and
// none of that geometry logic changed. What changed is where the result lives.
//
// Each batch used to fill a fixed-size `vertexObject objVertices[max_render_objects*6*6]` STACK
// local (~380 KB) and hand it to GL as four CLIENT-SIDE arrays. On real ES 1.1 that was free. On
// WebGL it is not: client-side vertex data is forbidden outright, so the GL shim
// (web-port-final:web/src/shim/gl/gl_es1_shim.cpp, eden_gl_setup_attributes) had to copy the span into a streaming
// VBO once per ENABLED ARRAY per draw -- four uploads of the same interleaved bytes every frame,
// plus a fresh glVertexAttribPointer each time because the buffer it latched kept changing.
//
// Now each batch owns one persistent GL_DYNAMIC_DRAW buffer plus a heap staging array. The frame
// fills the staging array exactly as before, uploads it ONCE with glBufferSubData, and specifies the
// four arrays as byte offsets into that buffer. The shim then takes its VBO-resident path: zero
// uploads, and offsets that are identical frame to frame, so the specifications elide too.
//
// Measured in real Safari with tools/safari-objbatch-probe.js (24 doors + 24 golden cubes +
// 24 portals + 144 flowers in view, against an empty-flat-world control):
//     before   47 glBufferData/frame, 756.5 KB/frame  = 44.3 MB/s at 60 fps
//     after     8 glBufferData + 5 glBufferSubData/frame, 176.6 KB/frame = 10.3 MB/s
// i.e. the object batches' per-frame upload traffic dropped 4.3x, which is the 4-uploads-of-the-
// same-bytes redundancy plus the tail of the array the old fixed-size span always carried.
//
// Three things to know before touching this:
//  - One buffer PER BATCH, deliberately, not one shared buffer. A shared buffer would make all four
//    offset specifications byte-identical and therefore fully elidable, but it would also make each
//    batch's glBufferSubData a write to memory the previous batch's draw is still reading, i.e. an
//    implicit driver sync every batch. Separate buffers trade ~16 elidable setup calls for zero
//    write-after-read hazards; the uploads were the expensive half.
//  - (Until G.5b-6, when the batches became R:: draws that bind nothing for the ES 1.1 code:)
//    objBatchDraw() must be called with GL_ARRAY_BUFFER at the engine's own binding (0 at every
//    call site here), and it restores that before returning. docs/rendering.md: every pass assumes
//    its predecessor restored state, and a leaked non-zero GL_ARRAY_BUFFER silently reinterprets the
//    NEXT client-array glVertexPointer as a byte offset -- that does not fail, it draws garbage.
//  - Growing is REAL now, which retires three latent stack overruns the old fixed 10800-vertex
//    array had. A golden cube emits 144 vertices (6 faces x tess^2 x 6), so 76 visible cubes used to
//    write past the end of it; MAX_FLOWERS is 10000 flowers x 6 vertices = 60000; and `doorso`/
//    `portalso` were themselves unbounded writes into 500/200-entry stack arrays (now clamped).
//    objBatchStage() reallocs instead, and returns NULL rather than lying if that fails, which is
//    what the `objVertices&&` loop guards at each call site are for.
struct ObjectBatch {
    R::Buf buffer;             // renderer buffer (G.5b-6), 0 until the first draw
    int gpuCapacity;           // vertices the GL buffer is currently sized for
    vertexObject* staging;     // CPU staging array (was a stack local)
    int stagingCapacity;
};

static ObjectBatch g_doorBatch   = {0,0,NULL,0};
static ObjectBatch g_goldenBatch = {0,0,NULL,0};
static ObjectBatch g_portalBatch = {0,0,NULL,0};
static ObjectBatch g_swirlBatch  = {0,0,NULL,0};
static ObjectBatch g_flowerBatch = {0,0,NULL,0};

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

// Upload `verts` staged vertices into the batch's buffer and draw them as one R:: draw (G.5b-6): the
// world program, or with `lit` R::drawLit under the LightSet the caller stated (doors, golden cubes;
// Settings > Video > Original lighting decides inside the renderer). kFmtObject carries the normals
// either way; the world program does not read them.
static void objBatchDraw(ObjectBatch* b,int verts,R::Tex tex,bool lit){
    if(verts<=0||b->staging==NULL)return;
    if(b->buffer==0){
        b->buffer=R::bufCreate(R::BK_VERTEX,R::U_DYNAMIC);
        if(b->buffer==0)return;
        b->gpuCapacity=0;
    }
    if(verts>b->gpuCapacity){
        // Powers of two so a scene drifting up in object count reallocates a handful of times per
        // session rather than every frame. Dynamic, not the static usage TerrainChunk::prepareVBO
        // uses -- this whole span is rewritten every single frame.
        int cap=b->gpuCapacity?b->gpuCapacity:1024;
        while(cap<verts)cap*=2;
        R::bufData(b->buffer,NULL,(size_t)cap*sizeof(vertexObject));
        b->gpuCapacity=cap;
    }
    R::bufSubData(b->buffer,0,b->staging,(size_t)verts*sizeof(vertexObject));
    R::Geometry g={};
    g.fmt=&R::kFmtObject; g.vbuf=b->buffer; g.itype=R::I_NONE; g.first=0; g.count=verts; g.prim=R::TRIANGLES;
    const R::Rgba white={1,1,1,1};
    if(lit)R::drawLit(g,tex,white);
    else R::drawWorld(g,tex,white);
}
// -------------------------------------------------------------------------------------------------

void Terrain::render(){
    { Vector at; World::getWorld->cam->viewPoints(&g_cullEye,&at); }   // Q.1 F19, before render2 too
   //  NSLog(@"rendering!!");
    Graphics::beginTerrain();
	
	vertices_rendered=0;
	chunks_rendered=chunks_rendered2=0;
    
    R::uv().scale(1,1.0f/ATLAS_TILES,1);
   // glPushMatrix();
	R::mv().push();
	//float pushx=World::getWorld->fm.chunkOffsetX*CHUNK_SIZE*BLOCK_SIZE;
	//float pushz=World::getWorld->fm.chunkOffsetZ*CHUNK_SIZE*BLOCK_SIZE;
	//glTranslatef(-pushx, 0, -pushz);
   // printg("-------------start renderTree------------\n");
    pass_begin(P_R_CULL);
	renderTree(0);
    pass_end(P_R_CULL);
   //printg("--------x--x--x----end----x--x--x--------\n");
    
   // qsort (renderList, chunks_rendered, sizeof (TerrainChunk*), compare_front2back);
  //  glDisable(GL_TEXTURE_2D);
    int chunksr=chunks_rendered;
    // DN.5: with the day/night cycle on, each chunk is drawn under the world light that matches the
    // night bit its colours were baked with (SkyCycle::worldLight). Off: never set, (1,1,1).
    // AT.2a: also on with Gameplay > Weather (the overcast multiplier rides in worldLight).
    const bool dnLight=SkyCycle::lightActive();
    float wlDay[3],wlNight[3];
    if(dnLight){ SkyCycle::worldLight(false,wlDay); SkyCycle::worldLight(true,wlNight); }
    pass_begin(P_R_CHUNKS);
    for(int i=0;i<chunks_rendered&&!pexp(EDEN_PEXP_NOCHUNKS);i++){
        if(dnLight){ const float* w=renderList[i]->bakedNight?wlNight:wlDay; R::setWorldLight(w[0],w[1],w[2]); }
      
        vertices_rendered+=renderList[i]->render();
        /*if(vertices_rendered>=max_vertices&&World::getWorld->hud.fps<40){
            if(World::getWorld->hud.mode!=MODE_CAMERA){
            [Graphics setZFAR:P_ZFAR-.5f];
            chunks_rendered-=(chunks_rendered-i+1);
            break;
            }
        }*/
    }
    pass_end(P_R_CHUNKS);
    pass_begin(P_R_OBJECTS);
    // DN.5: doors and golden cubes are not baked; with Original lighting off they draw on program 1, so
    // they take the day-baked world light (with it on, the LightSets below carry the clock instead).
    if(dnLight){
        float wl[3]; SkyCycle::worldLight(false,wl); R::setWorldLight(wl[0],wl[1],wl[2]);
    }
#define max_render_objects 300
    // G.5b-6: doors and golden cubes are R::drawLit (smooth shaded, as here); the lights below go into
    // R::LightSets. Their positions were loaded under an identity modelview: eye space as written.
    extern Vector colorTable[256];
    bool isNight=sky_isNight();
    float lightPosition[4] = {0.0f,0.0f, 0.0f, 1.0f};
    float lightAmbient[4]  = {0.3f, 0.3f, 0.3f, 1.0f};
    float lightDiffuse[4]  = {0.7f, 0.7f, 0.7f, 1.0f};
    
    float lightPosition2[4] = {1.0f,1.0f, 0.0f, 1.0f};
    float lightAmbient2[4]  = {0.3f, 0.3f, 0.3f, 1.0f};
    float lightDiffuse2[4]  = {0.3f, 0.3f, 0.3f, 1.0f};
    
    
    if(SkyCycle::enabled()){   // the cycle itself, not lightActive(): weather alone keeps the stock pick
        // DN.5: the stock day and night values below, blended for the clock (SkyCycle::blendLight).
        const float NA[3]={0.17f,0.17f,0.17f}, ND[3]={0.3f,0.3f,0.3f};
        const float NA2[3]={0.15f,0.15f,0.15f}, ND2[3]={0.15f,0.15f,0.15f};
        SkyCycle::blendLight(lightAmbient,NA,lightAmbient);
        SkyCycle::blendLight(lightDiffuse,ND,lightDiffuse);
        SkyCycle::blendLight(lightAmbient2,NA2,lightAmbient2);
        SkyCycle::blendLight(lightDiffuse2,ND2,lightDiffuse2);
    }else if(!LOW_MEM_DEVICE&&isNight){
        float NlightPosition[4] = {0.0f,0.0f, 0.0f, 1.0f};
        float NlightAmbient[4]  = {0.17f, 0.17f, 0.17f, 1.0f};
        float NlightDiffuse[4]  = {0.3f, 0.3f, 0.3f, 1.0f};
        
        float NlightPosition2[4] = {1.0f,1.0f, 0.0f, 1.0f};
        float NlightAmbient2[4]  = {0.15f, 0.15f, 0.15f, 1.0f};
        float NlightDiffuse2[4]  = {0.15f, 0.15f, 0.15f, 1.0f};
        for(int i=0;i<4;i++){
            lightPosition[i]=NlightPosition[i];
            lightAmbient[i]  =NlightAmbient[i];
            lightDiffuse[i]  =NlightDiffuse[i];
            
            lightPosition2[i] =NlightPosition2[i];
            lightAmbient2[i]  =NlightAmbient2[i];
            lightDiffuse2[i]  =NlightDiffuse2[i];
        }
    }
    
    if(Weather::active()){   // AT.2a: the overcast multiplier for the LightSet-lit doors (1.0 when clear)
        const float m=Weather::lightMul();
        for(int c=0;c<3;c++){ lightAmbient[c]*=m; lightDiffuse[c]*=m; lightAmbient2[c]*=m; lightDiffuse2[c]*=m; }
    }
    //PVRTVec4 lightSpecular = PVRTVec4(0.2f, 0.2f, 0.2f, 1.0f);
    
    // Doors: LIGHT0 at the eye, LIGHT1 off, ES 1.1's default model ambient 0.2 and material specular 0
    // (the golden cube puts it back to 0 after itself), so no highlight.
    R::LightSet lights={};
    lights.light[0].on=true;
    for(int i=0;i<4;i++){
        lights.light[0].pos[i]=lightPosition[i];
        lights.light[0].ambient[i]=lightAmbient[i];
        lights.light[0].diffuse[i]=lightDiffuse[i];
        lights.light[1].pos[i]=lightPosition2[i];
        lights.light[1].ambient[i]=lightAmbient2[i];
        lights.light[1].diffuse[i]=lightDiffuse2[i];
        lights.modelAmbient[i]=i<3?0.2f:1.0f;
    }
    R::setLights(lights);
    extern const int16_t cubeShortVertices[36*3];
    extern const int16_t cubeTexture[36*2];
    extern const float cubeNormals[36*3];
    const int16_t* cubeVertices=cubeShortVertices;
    const int16_t* cubeTextureCustom=cubeTexture;
    StaticObject* doorso[500];
    int num_doors=0;
    for(int i=0;i<chunksr;i++){
        for(int j=0;j<renderList[i]->num_objects;j++){
            if(renderList[i]->objects[j].type!=TYPE_DOOR_TOP)continue;
            if(num_doors<500)doorso[num_doors++]=&renderList[i]->objects[j];
        }
    }
    vertexObject* objVertices=objBatchStage(&g_doorBatch,num_doors*6*6);
   // printg("chunksr %d   num doors:%d\n",chunksr,num_doors);
    int vert=0;
    int object=0;
    
    
   
        setViewNow();
    Vector ppos=World::getWorld->player->pos;
    for(int clr=0;clr<60;clr++){
        vert=0;
        object=0;
    for(int i=0;objVertices&&i<num_doors;i++){
        StaticObject* door=doorso[i];
        if(door->color!=clr){
            continue;
        }
        int dir=door->dir;
        Vector v1=door->pos;
        v1.x+=.5f;
        v1.z+=.5f;
        v1.y=ppos.y;
        Vector vdist=v_sub(ppos,v1);
        
        int dist=v_length2(vdist);
        int prev_ani=door->ani;
        if(ppos.y>=door->pos.y&&ppos.y<=door->pos.y+2&&dist<2*2){
            door->ani=-1;
        }else
            door->ani=1;
        
        if(prev_ani!=door->ani){
            if(door->ani<0){
                Resources::getResources->playSound(S_DOOR_OPEN);
            }else if(door->ani > 0){
                Resources::getResources->playSound(S_DOOR_CLOSED);
            }
        }
        float rot=door->rot;
        /*if(renderList[i].objects[j].ani==0){
         renderList[i].objects[j].ani=1;
         }*/
        if(door->ani==1){
            door->rot+=6*last_etime;
        }else if(door->ani==-1){
            door->rot-=6*last_etime;
        }
        if(door->rot<0){
            
            door->rot=0;
            
           
            
        }
        if(door->rot>M_PI/2){
            
            

            door->rot=M_PI/2;
            
        }
        Vector offsets=MakeVector(0,0,0);
        if(dir==0){
            offsets.x=4;
            rot+=M_PI/2;
        }else if(dir==1){
            rot+=M_PI;
            offsets.z=4;
            offsets.x=4;
            
            
        }else if(dir==2){
            rot+=M_PI+M_PI/2;
            offsets.z=4;
            
        }else if(dir==3){
            
        }
        
        if(rot>2*M_PI)rot-=(int)(rot/(2*M_PI))*(2*M_PI);
        
        
        for(int k=0;k<6*6;k++){
            Vector vc;
            
            vc=MakeVector(cubeVertices[k*3]*4,cubeVertices[k*3+1]*2*4,cubeVertices[k*3+2]*.60f-.30);
            
            
            
            vc=rotateVertice(MakeVector(0,rot,0),vc);
            vc.x+=offsets.x;
            vc.z+=offsets.z;
            if(vc.x<0)vc.x=0;
            if(vc.z<0)vc.z=0;
            if(vc.x>4)vc.x=4;
            if(vc.z>4)vc.z=4;
            /*if(vc.x>4)vc.x=4;
             if(vc.z>4)vc.z=4;*/
            objVertices[vert].position[0]=4*(door->pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)+vc.x;
            objVertices[vert].position[1]=4*door->pos.y+vc.y;
            objVertices[vert].position[2]=4*(door->pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)+vc.z;
            if(k==0){
                /* printg("door objVertices[%d]= (%d,%d,%d) suggested offsets(%d,%d),\n",j,door->pos[0]
                 ,door->pos[1]
                 ,door->pos[2],
                 -World::getWorld->fm.chunkOffsetX,-World::getWorld->fm.chunkOffsetZ);*/
                
            }
            Vector vn=MakeVector(cubeNormals[k*3],cubeNormals[k*3+1],cubeNormals[k*3+2]);
            
            vn=rotateVertice(MakeVector(0,rot,0),vn);
            objVertices[vert].normal[0]=vn.x;
            objVertices[vert].normal[1]=vn.y;
            objVertices[vert].normal[2]=vn.z;
            /*
             for(int coord=0;coord<3;coord++){
             if(coord==1)
             objVertices[vert].position[coord]=4*renderList[i].objects[j].pos[coord]+4*cubeVertices[k*3+coord]*2;
             else if (coord==2)
             objVertices[vert].position[coord]=4*renderList[i].objects[j].pos[coord]+.5f*cubeVertices[k*3+coord];
             else
             objVertices[vert].position[coord]=4*renderList[i].objects[j].pos[coord]+4*cubeVertices[k*3+coord];
             }*/
            if(k>=12){
                objVertices[vert].texs[0]=cubeTextureCustom[k*2+0];
                objVertices[vert].texs[1]=0;
            }else{
                if(k>=6){
                    objVertices[vert].texs[0]=cubeTextureCustom[k*2+0];
                    objVertices[vert].texs[1]=cubeTextureCustom[k*2+1]*ATLAS_TILES;
                }
                else{
                    objVertices[vert].texs[0]=1-cubeTextureCustom[k*2+0];
                    objVertices[vert].texs[1]=cubeTextureCustom[k*2+1]*ATLAS_TILES;
                    
                    
                }
            }
            extern Vector colorTable[256];
            Vector color=colorTable[door->color];
            if(true||door->color==0){
                color.x=color.y=color.z=1;
                
            }
            objVertices[vert].colors[0]=color.x*255;
            objVertices[vert].colors[1]=color.y*255;
            objVertices[vert].colors[2]=color.z*255;
            objVertices[vert].colors[3]=255;
            vert++;
            
        }
    }
        if(vert!=0){
        objBatchDraw(&g_doorBatch,vert,Resources::getResources->getDoorTex(clr),true);
        }
    }
    
    //float lightDiffuse[4]  = {0.7f, 0.7f, 0.7f, 1.0f};
    
    cubeVertices=cubeShortVertices;
   cubeTextureCustom=cubeTexture;
    vert=0;
    object=0;
    
    int tess=2;

    float tessf=1.0f/(float)tess;
    // A cube emits 6 faces x tess^2 subquads x 6 vertices; at tess=2 that is 144 per object, which
    // is why max_render_objects of them never fitted the old max_render_objects*6*6 array.
    // Q.1 F9: the rotated unit-cube corners/normals are the same for every golden cube; rotate once per frame.
    static Vector gcV[144],gcN[144];
    {
        int idx=0;
        for(int f=0;f<6;f++)
            for(int x=0;x<tess;x++){
                float xoff=x*tessf;
                for(int y=0;y<tess;y++){
                    float yoff=y*tessf;
                    for(int qc=0;qc<6;qc++){
                        int k=f*6+qc;
                        Vector vc;
                        if(f==0||f==1){
                            vc=MakeVector(cubeVertices[k*3]*tessf+xoff-.5f,cubeVertices[k*3+1]*tessf+yoff-.5f,cubeVertices[k*3+2]-.5f);
                        }else if(f==2||f==3){
                            vc=MakeVector(cubeVertices[k*3]-.5f,cubeVertices[k*3+1]*tessf+yoff-.5f,cubeVertices[k*3+2]*tessf+xoff-.5f);
                        }else{
                            vc=MakeVector(cubeVertices[k*3]*tessf+yoff-.5f,cubeVertices[k*3+1]-.5f,cubeVertices[k*3+2]*tessf+xoff-.5f);
                        }
                        gcV[idx]=rotateVertice(gcrot,vc);
                        gcN[idx]=rotateVertice(gcrot,MakeVector(cubeNormals[k*3],cubeNormals[k*3+1],cubeNormals[k*3+2]));
                        idx++;
                    }
                }
            }
    }
    objVertices=objBatchStage(&g_goldenBatch,max_render_objects*6*tess*tess*6);
    for(int i=0;objVertices&&i<chunksr;i++){
        for(int j=0;j<renderList[i]->num_objects;j++){
            if(renderList[i]->objects[j].type!=TYPE_GOLDEN_CUBE)continue;
            int gidx=0;
            for(int f=0;f<6;f++)
                
                for(int x=0;x<tess;x++){
                    for(int y=0;y<tess;y++){
                        for(int qc=0;qc<6;qc++){
                            Vector vc=gcV[gidx];
                            Vector vn=gcN[gidx];
                            gidx++;
                            vc.x+=.5f;
                            vc.y+=.5f;
                            vc.z+=.5f;
                            objVertices[vert].normal[0]=vn.x;
                            objVertices[vert].normal[1]=vn.y;
                            objVertices[vert].normal[2]=vn.z;
                            
                            
                            objVertices[vert].position[0]=4*(renderList[i]->objects[j].pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)+1+2.3*vc.x;
                            objVertices[vert].position[1]=4*renderList[i]->objects[j].pos.y+1+2.3*vc.y;
                            objVertices[vert].position[2]=4*(renderList[i]->objects[j].pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)+1+2.3*vc.z;
                            
                            //objVertices[vert].texs[0]=xoff;
                            //objVertices[vert].texs[1]=yoff;
                          
                            CalcEnvMap(&objVertices[vert]);
                            
                            
                           
                            
                            
                            extern Vector colorTable[256];
                            Vector color=colorTable[renderList[i]->objects[j].color];
                            if(renderList[i]->objects[j].color==0){
                                color.x=color.y=color.z=1;
                                
                            }
                            objVertices[vert].colors[0]=color.x*255;
                            objVertices[vert].colors[1]=color.y*255;
                            objVertices[vert].colors[2]=color.z*255;
                            objVertices[vert].colors[3]=255;
                            vert++;
                        } 
                    }
                }
            
            object++;
            if(object==max_render_objects)break;
        }
        if(object==max_render_objects)break;
    }
    
    // Golden cubes: LIGHT1 alone, white specular on light and material, shininess 100 (the sphere-map
    // UVs come from CalcEnvMap above). The stock code then put material and LIGHT0 specular back to 0.
    lights.light[0].on=false;
    lights.light[1].on=true;
    for(int i=0;i<4;i++){
        lights.light[1].specular[i]=1.0f;
        lights.matSpecular[i]=1.0f;
    }
    lights.shininess=100.0f;
   // glDisable(GL_TEXTURE_2D);
    R::setLights(lights);
    objBatchDraw(&g_goldenBatch,vert,Resources::getResources->getTex(ICO_SPHEREMAP)->name,true);
    if(dnLight)R::setWorldLight(1,1,1);   // DN.5: the portals glow at any hour
   // glEnable(GL_TEXTURE_2D);
    
    cubeVertices=cubeShortVertices;
     cubeTextureCustom=cubeTexture;
    vert=0;
   object=0;
    objVertices=objBatchStage(&g_portalBatch,max_render_objects*6*6);
    for(int i=0;objVertices&&i<chunksr;i++){
        for(int j=0;j<renderList[i]->num_objects;j++){
            if(renderList[i]->objects[j].type!=TYPE_PORTAL_TOP)continue;
           // printg("drawing portal\n");
            
            float rot=0;
            int dir=(renderList[i]->objects[j].dir+3)%4;
            Vector offsets=MakeVector(0,0,0);
            if(dir==0){
                offsets.x=4;
                rot+=M_PI/2;
            }else if(dir==1){
                rot+=M_PI;
                offsets.z=4;
                offsets.x=4;
                
                
            }else if(dir==2){
                rot+=M_PI+M_PI/2; 
                offsets.z=4;
                
            }else if(dir==3){
                
            }
            
            if(rot>2*M_PI)rot-=(int)(rot/(2*M_PI))*(2*M_PI);
            
            
          //  for(int k=0;k<6*6;k++){
               // Vector vc;
                
                //vc=MakeVector(cubeVertices[k*3]*4,cubeVertices[k*3+1]*2*4,cubeVertices[k*3+2]*.50f-.25);
                
                
               
            
            
            for(int k=0;k<6*6;k++){
                Vector vc=MakeVector(cubeVertices[k*3]*4,cubeVertices[k*3+1]*2*4,cubeVertices[k*3+2]*.25f-.25f);
                
                vc=rotateVertice(MakeVector(0,rot,0),vc);
                vc.x+=offsets.x;
                vc.z+=offsets.z;
               // if(vc.x<0)vc.x=0;
                //if(vc.z<0)vc.z=0;
                //if(vc.x>4)vc.x=4;
                //if(vc.z>4)vc.z=4;
               // vc=rotateVertice(MakeVector(0,rot,0),vc);
                objVertices[vert].position[0]=4*(renderList[i]->objects[j].pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)+vc.x;
                objVertices[vert].position[1]=4*renderList[i]->objects[j].pos.y+vc.y;
                objVertices[vert].position[2]=4*(renderList[i]->objects[j].pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)+vc.z;
                
               
                if(k>=12){
                    objVertices[vert].texs[0]=cubeTextureCustom[k*2+0];     
                    objVertices[vert].texs[1]=0;
                }else{
                    if(k>=6){
                        objVertices[vert].texs[0]=cubeTextureCustom[k*2+0];
                        objVertices[vert].texs[1]=cubeTextureCustom[k*2+1]*ATLAS_TILES;
                    }
                    else{
                        objVertices[vert].texs[0]=1-cubeTextureCustom[k*2+0];
                        objVertices[vert].texs[1]=cubeTextureCustom[k*2+1]*ATLAS_TILES;
                        
                        
                    }
                }
                extern Vector colorTable[256];
                Vector color=colorTable[renderList[i]->objects[j].color];
                if(true||renderList[i]->objects[j].color==0){
                    color.x=color.y=color.z=1;
                    
                }
                objVertices[vert].colors[0]=color.x*255;
                objVertices[vert].colors[1]=color.y*255;
                objVertices[vert].colors[2]=color.z*255;
                objVertices[vert].colors[3]=255;
                vert++;
            }
            
            object++;
            if(object==max_render_objects)break;
        }
        if(object==max_render_objects)break;
    }
    
  
    
    const R::Tex portalTex=Resources::getResources->getTex(ICO_PORTAL)->name;
    objBatchDraw(&g_portalBatch,vert,portalTex,false);
    pass_end(P_R_OBJECTS);
    const bool far=horizon::drawn();
    if(far){
        pass_begin(P_R_HORIZON);
        horizon::render();
        pass_end(P_R_HORIZON);
        R::depthRange(0,1);   // the sky, the sun and the clouds stay at the back, behind the horizon
    }
    
    
    
    
    pass_begin(P_R_SKY);
    ///////////sky
    // G.5b-6: the sky's ortho bracket and state on R::. Fog stays off from here to the end of the pass
    // (the swirls too), as the stock glDisable(GL_FOG) left it. Depth test and write and cull as the
    // pass; the BW layer alpha-blends over the first one. (Stock used whatever blend func the last frame's
    // HUD left: SA,1-SA, or with the HUD hidden beginHud's ONE,ONE, an accident; docs/rendering.md.)
    R::fogOff();
    R::waterTintOff();     // AT.8
    R::proj().push();
    R::proj().loadIdentity();
/*	if(World::getWorld->FLIPPED)
		glRotatef(90,0,0,1);
	else
		glRotatef(270,0,0,1);*/
    if(IS_IPAD){
        if(IS_RETINA)
            R::proj().ortho(0, SCREEN_WIDTH*2, 0, SCREEN_HEIGHT*2, -1, P_ZFAR);
        else
            R::proj().ortho(0, IPAD_WIDTH, 0, IPAD_HEIGHT, -1, P_ZFAR);
	}else
        R::proj().ortho(0, SCREEN_WIDTH, 0, SCREEN_HEIGHT, -1, P_ZFAR);
	R::mv().push();
    R::mv().loadIdentity();
    const R::State skyOpaque={R::B_OFF,true,true,true,0.0f,0.0f};
    const R::State skyBlend={R::B_ALPHA,true,true,true,0.0f,0.0f};
    float handoffColor[4]={1,1,1,1};   // the current colour the stock glColor4f calls left behind
    //skycolor.x=0;
    extern Vector colorTable[256];
    if(SkyCycle::enabled()){
        // DN.3: the day/night cycle owns the sky: keyframed gradient + horizon glow + stars (SkyLook.cpp).
        // The painted region sky and its blend state are left as they are (plan D6).
        const float skyW=IS_IPAD?(IS_RETINA?SCREEN_WIDTH*2:IPAD_WIDTH):SCREEN_WIDTH;
        const float skyH=IS_IPAD?(IS_RETINA?SCREEN_HEIGHT*2:IPAD_HEIGHT):SCREEN_HEIGHT;
        SkyLook::drawSky(skyW,skyH,P_ZFAR);
    }else if(v_equals(final_skycolor,colorTable[14])){
        last_skycolor_was_defaultblue=true;
        R::setState(skyOpaque);
        Resources::getResources->getTex(ICO_SKY_BOX)->drawSky(CGRectMake(0,0, SCREEN_WIDTH,SCREEN_HEIGHT) ,-P_ZFAR/1.000001,1,1,1,1);
        if(  blending_alpha>0&&
           (blending||
            !v_equals(final_skycolor,skycolor)  )
           ){
            if(!blending){
                blending=true;
                blending_alpha=1.0f;
            }
            Vector v=skycolor;
          //  Vector v2=World::getWorld->terrain.final_skycolor;
           // float alpha=1.0;
            R::setState(skyBlend);
            Resources::getResources->getTex(ICO_SKY_BOX_BW)->drawSky(CGRectMake(0,0, SCREEN_WIDTH,SCREEN_HEIGHT) ,-P_ZFAR/1.000004,v.x,v.y,v.z,blending_alpha);
            handoffColor[0]=v.x; handoffColor[1]=v.y; handoffColor[2]=v.z; handoffColor[3]=blending_alpha;
           // blending_alpha-=.04f;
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
        //    extern Vector colorTable[256];
        if(blending){
            R::setState(skyOpaque);
            Resources::getResources->getTex(ICO_SKY_BOX)->drawSky(CGRectMake(0,0, SCREEN_WIDTH,SCREEN_HEIGHT),-P_ZFAR/1.000001,1,1,1,1);
            Vector v=skycolor;
           // blending_alpha+=.04f;
            if(blending_alpha>1.0f){
                blending=false;
            }
            R::setState(skyBlend);
            Resources::getResources->getTex(ICO_SKY_BOX_BW)->drawSky(CGRectMake(0,0, SCREEN_WIDTH,SCREEN_HEIGHT),-P_ZFAR/1.000004,v.x,v.y,v.z,blending_alpha);
        }else{
        Vector v=skycolor;
        R::setState(skyOpaque);
        Resources::getResources->getTex(ICO_SKY_BOX_BW)->drawSky(CGRectMake(0,0, SCREEN_WIDTH,SCREEN_HEIGHT),-P_ZFAR/1.000001,v.x,v.y,v.z,1.0f);
        }
    }
    if(!SkyCycle::enabled()&&Weather::active()&&Weather::skyGrey()>0){
        // AT.2a: cycle off, overcast: the stock/painted sky blended toward its grey (Weather::greySky) by one
        // tinted ICO_SKY_BOX_BW pass a hair nearer than the stock overlays. Only while the sky is greyed.
        Vector v=skycolor;
        if(v_equals(final_skycolor,colorTable[14]))v=MakeVector(0.5,0.72,0.9);   // the stock fog's blue
        float g[3]={v.x,v.y,v.z};
        const float t=Weather::skyGrey();
        const float luma=0.8f*(0.299f*g[0]+0.587f*g[1]+0.114f*g[2]);
        R::setState(skyBlend);
        Resources::getResources->getTex(ICO_SKY_BOX_BW)->drawSky(CGRectMake(0,0, SCREEN_WIDTH,SCREEN_HEIGHT),-P_ZFAR/1.000006,luma,luma,luma,t);
    }
    if(SkyCycle::enabled()){ R::setState(skyBlend); SkyCycle::drawSunMoon(); }   // DN.4: no-op unless Gameplay > Day/night cycle
    R::mv().pop();
    R::proj().pop();
    Clouds::render();   // AT.6: after the sky, sun and moon, depth-tested against the opaque terrain (plan P5)
    if(far)R::depthRange(0,horizon::kVoxelDepth);
    ////////////////sky
    pass_end(P_R_SKY);
    pass_begin(P_R_OBJECTS);
    R::setState(skyOpaque);   // the swirls: no blend, unfogged (see the sky above)
    R::Tex handoffTex=portalTex;
    StaticObject* portalso[200];
    int num_portals=0;
    for(int i=0;i<chunksr;i++){
        for(int j=0;j<renderList[i]->num_objects;j++){
            if(renderList[i]->objects[j].type!=TYPE_PORTAL_TOP)continue;
            if(num_portals<200)portalso[num_portals++]=&renderList[i]->objects[j];
        }
    }
    objVertices=objBatchStage(&g_swirlBatch,num_portals*6);

   // for(int clr=0;clr<60;clr++){
        vert=0;
        object=0;


    for(int i=0;objVertices&&i<num_portals;i++){
        StaticObject* portal=portalso[i];
       // if(portal->color!=clr){
       //     continue;
       // }
            float rot=0;
            int dir=(portal->dir+3)%4;
            Vector offsets=MakeVector(0,0,0);
            if(dir==0){
                offsets.x=4;
                rot+=M_PI/2;
            }else if(dir==1){
                rot+=M_PI;
                offsets.z=4;
                offsets.x=4;
                
                
            }else if(dir==2){
                rot+=M_PI+M_PI/2; 
                offsets.z=4;
                
            }else if(dir==3){
                
            }
            
            if(rot>2*M_PI)rot-=(int)(rot/(2*M_PI))*(2*M_PI);
            
                        
            
            
            
            for(int k=0;k<6;k++){
                
                Vector vc=MakeVector((cubeVertices[k*3]-cubeVertices[k*3]*20.0f/64.0f+10.0f/64.0f)*4,
                                     (cubeVertices[k*3+1]*2-(cubeVertices[k*3+1]*(6.0f/64.0f+4.0f/64.0f))+4.0f/64.0f)*4,
                                     
                                     cubeVertices[k*3+2]*.25f-.26f);
                
                vc=rotateVertice(MakeVector(0,rot,0),vc);
                vc.x+=offsets.x;
                vc.z+=offsets.z;
                
                
                objVertices[vert].position[0]=4*(portal->pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)+vc.x;
                objVertices[vert].position[1]=4*portal->pos.y+vc.y;
                objVertices[vert].position[2]=4*(portal->pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)+vc.z;
                
                
                vc=MakeVector((cubeTextureCustom[k*2+0]*(.723-.276f)+.276f)-.5f,(cubeTextureCustom[k*2+1]*(.947-.053f)+.053f)-.5f,0);
                vc=rotateVertice(portal_rot,vc);
                objVertices[vert].texs[0]=vc.x+.5f;
                objVertices[vert].texs[1]=(vc.y+.5f)*ATLAS_TILES;
                        
                
                extern Vector colorTable[256];
                Vector color=colorTable[portal->color];
                if(portal->color==0){
                    color.x=color.y=color.z=1;
                    
                }
                objVertices[vert].colors[0]=color.x*255;
                objVertices[vert].colors[1]=color.y*255;
                objVertices[vert].colors[2]=color.z*255;
                objVertices[vert].colors[3]=255;
                vert++;
                
            }
           
        
        if(object==max_render_objects)break;
    }
        
        
        
        if(vert!=0){
        handoffTex=Resources::getResources->getTex(ICO_SWIRL)->name;
        objBatchDraw(&g_swirlBatch,vert,handoffTex,false);
        }
    pass_end(P_R_OBJECTS);

   // }
    
       


    
      
        // glEnable(GL_TEXTURE_2D);
    /*if(World::getWorld->hud.fps<55){
        if(World::getWorld->hud.mode!=MODE_CAMERA){
            [Graphics setZFAR:P_ZFAR-.4f];
            
            
        }
    }*/
	R::mv().pop();
    R::uv().scale(1,(float)ATLAS_TILES,1);
    // What the stock pass left for the HUD's pen (G.5b-7): the last texture bound and the sky's last
    // colour. (Its lighting and normal-array lines fed only the shim.)
    Pen::texture(handoffTex);
    Pen::color(handoffColor[0],handoffColor[1],handoffColor[2],handoffColor[3]);
    //if(!SUPPORTS_OGL2)
       	frame_counter++;
   
    
    firstframe=false;
    if(pendingRespawnSound){pendingRespawnSound=false;Resources::getResources->playSound(S_RESPAWN);}   // H.9
	if(frame_counter==120){
	//printg("chunks: %d, faces: %d, vertices: %d\n",chunks_rendered,faces_rendered,vertices_rendered);
		frame_counter=0;
	}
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
    // glPushMatrix();
    // if(!SUPPORTS_OGL2)
  //  glEnable(GL_FOG);
    R::mv().push();
    frame=(frame+1)%128;
    R::uv().translate(0,(int)(frame/16),0);
    
	//float pushx=World::getWorld->fm.chunkOffsetX*CHUNK_SIZE*BLOCK_SIZE;
	//float pushz=World::getWorld->fm.chunkOffsetZ*CHUNK_SIZE*BLOCK_SIZE;
	//glTranslatef(-pushx, 0, -pushz);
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
    
    extern const int16_t cubeShortVertices[36*3];
    extern const int16_t cubeTexture[36*2];
    extern const float cubeNormals[36*3];
    const int16_t* cubeVertices=cubeShortVertices;
    const int16_t* cubeTextureCustom=cubeTexture;
    int vert=0;
    int object=0;
    setViewNow();
    cubeVertices=cubeShortVertices;
    cubeTextureCustom=cubeTexture;
#define MAX_FLOWERS 10000
    static StaticObject flowerList[MAX_FLOWERS];   // main thread only; 320 KB is too much stack for iOS/Windows
    
    vert=0;
    object=0;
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
    // max_render_objects*6*6 (10800) stack array -- 1801 visible flowers overran it.
    vertexObject* objVertices=objBatchStage(&g_flowerBatch,flowers*6);
    for(int i=0;objVertices&&i<flowers;i++){
        
        
        // printg("rendering flower?\n");
        for(int k=0;k<6;k++){
            Vector vc=MakeVector((cubeVertices[k*3]-.5f)*.5f,cubeVertices[k*3+1],cubeVertices[k*3+2]);
            Vector dir;
            dir.y=0;
            dir.x=flowerList[i].pos.x+.5f-World::getWorld->player->pos.x;
            dir.z=flowerList[i].pos.z+.5f-World::getWorld->player->pos.z;
            
            float targetangle=(atan2(dir.z,dir.x)-atan2(0,1))-M_PI_2;
            
            
            
            
            vc=rotateVertice(MakeVector(0,targetangle,0),vc);
            vc.x+=.5f;
            vc.z+=.5f;
            /*
             Vector vn=MakeVector(cubeNormals[k*3],cubeNormals[k*3+1],cubeNormals[k*3+2]);
             
             vn=rotateVertice(gcrot,vn);
             objVertices[vert].normal[0]=vn.x;
             objVertices[vert].normal[1]=vn.y;
             objVertices[vert].normal[2]=vn.z;*/
            
            objVertices[vert].position[0]=4*(flowerList[i].pos.x-World::getWorld->fm->chunkOffsetX*CHUNK_SIZE)+4*vc.x;
            objVertices[vert].position[1]=4*flowerList[i].pos.y+4*vc.y;
            objVertices[vert].position[2]=4*(flowerList[i].pos.z-World::getWorld->fm->chunkOffsetZ*CHUNK_SIZE)+4*vc.z;
            
            
            int sidx=getFlowerIndex(flowerList[i].color);
          //  vert_array[vert_c].texs[0]=cubeTextureCustom[st]*size;
            
           // printg("picking flower:%d\n",sidx);
            
            
            
           // vert_array[vert_c].texs[1]=cubeTextureCustom[st+1]*tp.y+tp.x;
            int row=sidx/8;
            int col=sidx%8;
            float width=1/8.0f;
            float height=1/4.0f;
            objVertices[vert].texs[0]=cubeTextureCustom[k*2+0]*width+col*width;
            objVertices[vert].texs[1]=cubeTextureCustom[k*2+1]*height+row*height;
            
            extern Vector colorTable[256];
            Vector color=colorTable[flowerList[i].color];
            color.x=color.y=color.z=1;
            
            float skylight=.35f;
            if(!isNight||LOW_MEM_DEVICE)skylight=1.0f;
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
            
           // if(!isNight){
            objVertices[vert].colors[0]=color.x*255*light[0];
            objVertices[vert].colors[1]=color.y*255*light[1];
            objVertices[vert].colors[2]=color.z*255*light[2];
           //}else{
                
            //    objVertices[vert].colors[0]=color.x*255*.65f;
             //   objVertices[vert].colors[1]=color.y*255*.65f;
              //  objVertices[vert].colors[2]=color.z*255*.65f;
         //   }
            objVertices[vert].colors[3]=255;
            vert++;
        }
        
    }
    
    
    //glDepthMask(GL_FALSE);
    const R::Tex flowerTex=Resources::getResources->getTex(ICO_FLOWER)->name;
    // DN.5: the flowers are lit every frame with today's night bit, so they take that bit's world light.
    if(dnLight){ const float* w=(isNight&&!LOW_MEM_DEVICE)?wlNight:wlDay; R::setWorldLight(w[0],w[1],w[2]); }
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
