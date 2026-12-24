//
//  BlockBreak.m
//  prototype
//
//  Created by Ari Ronen on 11/2/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//

#include "BlockBreak.h"
#include "Globals.h"
#include "Terrain.h"
#include "Graphics.h"

#include "VecMath.h"
#include "Renderer.h"
#include "Model.h"   // MO-4: kCreatureDefs
#include "BlockTraits.h"   // K.2-1: per-type behaviour

#define BREAKP 10
#define VANISHP 60
#define EXPP 1
#define pbuffer_size2 20000
#define max_bparticles pbuffer_size2

#define PT_GRAV 0
#define PT_NOGRAV 1
#define PT_FIREWORK 2
static unsigned short pindices[max_bparticles];
static vertexpBreak pbuffer2[pbuffer_size2];
static vertexpBreak trails[pbuffer_size2];
static int trail_count;
static int pvbi_counter2;

typedef struct{
	Vector pos;
	int pvbi; //particle vertex buffer index
	float vx,vy,vz;	
    int type;
    float size;    
    float rx,rz;
    float vrx,vrz;
}particle;

typedef struct _cnode{
	particle particles[VANISHP];
    int n_particles;
	float life;
    float start_life;
}cnode;





static cnode list[max_bparticles];
static int list_size;

static int num_particles;
static bool updateIndexes;
static Vector polyp[4];
static Vector polyn[4];
static Vector polyf[4][3];
static Vector polyfn[4][3];
static const float SPEED=2.5;
static const float SPEEDY=10;
const float LIFE=2.0f;
void mf(int i,int p1,int p2,int p3){
    polyf[i][0]=polyp[p1];
    polyf[i][1]=polyp[p2];
    polyf[i][2]=polyp[p3];
    polyfn[i][0]=polyn[p1];
    polyfn[i][1]=polyn[p2];
    polyfn[i][2]=polyn[p3];
}
BlockBreak::BlockBreak(){
	
    trail_count=0;
	updateIndexes=true;
	num_particles=0;
    list_size=0;
    memset(pbuffer2,0,sizeof(vertexpBreak)*pbuffer_size2);
	pvbi_counter2=0;
    polyp[0]=MakeVector(0,.816f,0);
    polyp[1]=MakeVector(0,-.816f,.816f);
    polyp[2]=MakeVector(-.816f,-.816f,-.816f);
    polyp[3]=MakeVector(.816f,-.816f,-.816f);
    
    for(int i=0;i<4;i++){
        polyn[i]=polyp[i];
        NormalizeVector(&polyn[i]);
    }
    mf(0,0,2,1);
    mf(1,0,1,3);
    mf(2,0,3,2);
    mf(3,1,2,3);

	
}
int BlockBreak::update(float etime){
    trail_count=0;
	for(int k=0;k<list_size;k++){
       
		for(int i=0;i<list[k].n_particles;i++){
           
			list[k].particles[i].pos.x+=list[k].particles[i].vx*etime;
			list[k].particles[i].pos.y+=list[k].particles[i].vy*etime;			
			list[k].particles[i].pos.z+=list[k].particles[i].vz*etime;
            if(list[k].particles[i].type==PT_GRAV){
                list[k].particles[i].vy-=60*etime;
            }
            list[k].particles[i].rx+=list[k].particles[i].vrx*etime;
            list[k].particles[i].rz+=list[k].particles[i].vrz*etime;
            particle p1=list[k].particles[i];
            if(p1.vy<0&&getLandc(p1.pos.x,p1.pos.z,p1.pos.y-p1.size*.716f)>0){
                float np=(int)(p1.pos.y-p1.size*.716f)+1+p1.size*.716f;
                if(np-p1.pos.y<.5f){
                    list[k].particles[i].pos.y=np;
                    list[k].particles[i].vy=0;
                    list[k].particles[i].vx*=.7f;
                    list[k].particles[i].vz*=.7f;
                    list[k].particles[i].vrx*=.7f;
                    list[k].particles[i].vrz*=.7f;
                }
                
            }
			
             particle p=list[k].particles[i];
            float rsize=p.size;
            if(list[k].life<LIFE/2){
                rsize*=list[k].life/(LIFE/2);
            }
            Mat4f rot= Mat4f::RotationX(p.rx)*Mat4f::RotationZ(p.rz);
            for (int f=0;f<4;f++){
                for(int v=0;v<3;v++){
                    
                    Vec4f vec=
                   rot*
                    Vec4f(polyf[f][v].x*rsize,polyf[f][v].y*rsize,polyf[f][v].z*rsize,1);
                                                                                   
                    pbuffer2[p.pvbi+f*3+v].position[0]=p.pos.x+vec.x;
                     pbuffer2[p.pvbi+f*3+v].position[1]=p.pos.y+vec.y;
                     pbuffer2[p.pvbi+f*3+v].position[2]=p.pos.z+vec.z;
                    
                    
                    vec=rot* Vec4f(polyfn[f][v].x,polyfn[f][v].y,polyfn[f][v].z,1);
                    pbuffer2[p.pvbi+f*3+v].normal[0]=vec.x;
                    pbuffer2[p.pvbi+f*3+v].normal[1]=vec.y;
                    pbuffer2[p.pvbi+f*3+v].normal[2]=vec.z;
                     
                }
                
                    
            }
            if(p.type==PT_FIREWORK){
                if(trail_count<pbuffer_size2-2){
                    float elapsed=list[k].start_life-list[k].life;
                    if(elapsed>list[k].life)
                        elapsed=list[k].life;
                    if(elapsed>.5f)elapsed=.5f;
                    trails[trail_count].position[0]=p.pos.x;
                    trails[trail_count].position[1]=p.pos.y;
                    trails[trail_count].position[2]=p.pos.z;
                    trails[trail_count].colors[0]= pbuffer2[p.pvbi].colors[0];   
                    trails[trail_count].colors[1]= pbuffer2[p.pvbi].colors[1];
                    trails[trail_count].colors[2]= pbuffer2[p.pvbi].colors[2];
                    trails[trail_count].colors[3]= pbuffer2[p.pvbi].colors[3];
                    
                    trail_count++;
                    trails[trail_count].position[0]=p.pos.x-p.vx*elapsed;
                    trails[trail_count].position[1]=p.pos.y-p.vy*elapsed;
                    trails[trail_count].position[2]=p.pos.z-p.vz*elapsed;
                    trails[trail_count].colors[0]= pbuffer2[p.pvbi].colors[0];   
                    trails[trail_count].colors[1]= pbuffer2[p.pvbi].colors[1];
                    trails[trail_count].colors[2]= pbuffer2[p.pvbi].colors[2];
                    trails[trail_count].colors[3]= 0;
                    
                    trail_count++;
                }
                
                
                
            }
            
		}
		list[k].life-=etime;
		if(list[k].life<=0){
            this->removeNode(k);
						
		}
	}
	
	
	if(updateIndexes){
        
		num_particles=0;
		for(int k=0;k<list_size;k++)	
			for(int i=0;i<list[k].n_particles;i++){
                for(int j=0;j<12;j++)
                    pindices[num_particles*12+j]=list[k].particles[i].pvbi+j;
				
                num_particles++;
			}			
        
    }		
	
    updateIndexes=false;

return false;
}

void BlockBreak::removeNode(int idx){
   
    updateIndexes=true;
    num_particles-=list[idx].n_particles;
    
    if(idx!=list_size-1){
        list[idx]=list[list_size-1];
        
    }
    list_size--;
	
    
}
static Vec4f lightPosition = Vec4f(0.0f,0.0f, 0.0f, 1.0f);
static Vec4f lightAmbient  = Vec4f(0.3f, 0.3f, 0.3f, 1.0f);
static Vec4f lightDiffuse  = Vec4f(0.7f, 0.7f, 0.7f, 1.0f);
void BlockBreak::render(){
    // G.5b-4: the debris is an R::drawLit, the firework trails an R::drawWorld of lines. Stated from
    // 2.1's ES 1.1 state (renderer plan §7):
    //  * LIGHT0 ambient .3, diffuse .7, model ambient 0.2, no specular. Its position (0,0,0,1) was loaded
    //    while glMatrixMode was GL_TEXTURE (the push / loadIdentity / pop below went to the texture
    //    stack), so ES 1.1 transformed it by the effects pass's MODELVIEW: the light sits at that
    //    matrix's origin in eye space, not at the eye.
    //  * GL_FLAT shading (Graphics::initGraphics; the glShadeModel(GL_SMOOTH) came after the debris draw),
    //    GL_NORMALIZE (the lit program always normalises).
    //  * Opaque, depth-tested and written, culled, fog off; the atlas through glScalef(1, 1/ATLAS_TILES, 1).
    // With Original lighting off the debris draws unlit, as the port always drew it (R8).
    R::uv().push();
    R::uv().scale(1,1.0f/ATLAS_TILES,1);
    
    const R::Mat4& mvm = R::mv().top();
    R::LightSet ls = {};
    ls.light[0].on = true;
    for (int i = 0; i < 4; ++i)   // MODELVIEW * lightPosition
        ls.light[0].pos[i] = mvm.m[i] * lightPosition.x + mvm.m[4 + i] * lightPosition.y +
                             mvm.m[8 + i] * lightPosition.z + mvm.m[12 + i] * lightPosition.w;
    memcpy(ls.light[0].ambient, lightAmbient.ptr(), sizeof ls.light[0].ambient);
    memcpy(ls.light[0].diffuse, lightDiffuse.ptr(), sizeof ls.light[0].diffuse);
    ls.modelAmbient[0] = ls.modelAmbient[1] = ls.modelAmbient[2] = 0.2f; ls.modelAmbient[3] = 1.0f;
    ls.flat = true;
    R::setLights(ls);
    const R::State opaque = { R::B_OFF, true, true, true, 0.0f, 0.0f };
    R::setState(opaque);
	
    const R::Geometry debris = { &R::kFmtBreak, 0, pbuffer2, 0, pindices, R::I_U16, 0, num_particles*12, R::TRIANGLES };
	R::drawLit(debris, Resources::getResources->atlas->name, R::Rgba{1, 1, 1, 1});
    R::uv().pop();

    const R::State blended = { R::B_ALPHA, true, true, true, 0.0f, 0.0f };
    R::setState(blended);
   
    const R::Geometry lines = { &R::kFmtBreak, 0, trails, 0, nullptr, R::I_NONE, 0, trail_count, R::LINES };
    R::drawWorld(lines, 0, R::Rgba{1, 1, 1, 1});   // untextured
}





static int getPVBI2(){
    
	pvbi_counter2+=12;
	if(pvbi_counter2+12>=pbuffer_size2){
		pvbi_counter2=0;	
	}
   
	return pvbi_counter2;
}
extern Vector colorTable[256];
extern uint8_t blockColor[BLOCK_IDS][3];
extern int blockTypeFaces[BLOCK_IDS][6];

// The four effects share one emitter; these are their numbers.
struct Emitter {
    int count;
    float life;
    int motion;               // PT_*
    float sizeMin, sizeRange;
    float spin;               // vrx/vrz in [-spin, spin]
    bool sphere;              // every particle at speed hMul*SPEED; the four vertical numbers are unused
    int dyRange, dyMin;       // dy = arc4random()%dyRange + dyMin
    float dyDiv, vyScale;     // vy = dy/dyDiv*vyScale
    float hMul, vMul;
};
//                                count    life      motion       size       spin  sphere  dy              vy              hMul vMul
static const Emitter kBreak    = { BREAKP,  LIFE,     PT_GRAV,     .05f, .07f, 10,   false,  50,  50,        100.0f, SPEEDY, 1,   1 };
static const Emitter kExplode  = { EXPP,    LIFE,     PT_GRAV,     .4f,  .1f,  10,   false,  25,  5,         25.0f,  SPEEDY, 2,   4 };
static const Emitter kVanish   = { VANISHP, LIFE/3,   PT_NOGRAV,   .6f,  .1f,  20,   false,  200, -100,      100.0f, SPEED,  6,   6 };
static const Emitter kFirework = { VANISHP, LIFE,     PT_FIREWORK, .2f,  .1f,  20,   true,   200, -100,      1,      0,      3,   0 };

struct Look {
    int tile;          // atlas tile
    uint8_t rgb[3];
};

static void setRgb(Look& l,const uint8_t* rgb){
    memcpy(l.rgb,rgb,3);
}
static void setPaint(Look& l,int color){
    Vector clr=colorTable[color];
    l.rgb[0]=(int)(clr.x*255)%256;
    l.rgb[1]=(int)(clr.y*255)%256;
    l.rgb[2]=(int)(clr.z*255)%256;
}
static int cloudTile(){
    return blockTypeFaces[TYPE_CLOUD][arc4random()%6];
}
// A piece of a block: one of its faces, in its paint or its own colour.
static Look blockLook(int type,int color){
    Look l;
    int bf=blockTypeFaces[type][arc4random()%6];
    if(blockinfo[type]&IS_ATLAS2)
        bf=cloudTile();
    l.tile=bf;
    if(color!=0){
        setPaint(l,color);
    }else if(trait_paintArtParticle(type,bf)){   // K.2-1: white, on the tile's colour art
        l.rgb[0]=l.rgb[1]=l.rgb[2]=255;
        if(bf==TEX_GRASS_SIDE)
            l.tile=TEX_GRASS_SIDE_COLOR;
        else if(bf==TEX_TNT_SIDE)
            l.tile=TEX_TNT_SIDE_COLOR;
        else if(bf==TEX_TNT_TOP)
            l.tile=TEX_TNT_TOP_COLOR;
        else if(bf==TEX_BRICK)
            l.tile=TEX_BRICK_COLOR;
        else if(IS_NEWBLOCK_TEX(bf))
            l.tile=NEWBLOCK_COLOR_TEX(bf);   // D.2t
    }else{
        setRgb(l,blockColor[type]);
    }
    return l;
}
// A firework spark: the paint (0 = a random one), brightened.
static Look sparkLook(int color){
    Look l;
    l.tile=cloudTile();
    if(color==0)
        color=arc4random()%53+1;
    setPaint(l,color);
    for(int i=0;i<3;i++)
        if(l.rgb[i]<50)l.rgb[i]=50;
    if(l.rgb[0]<200&&l.rgb[1]<200&&l.rgb[2]<200){
        int cmax=MAX(MAX(l.rgb[0],l.rgb[1]),l.rgb[2]);
        for(int i=0;i<3;i++)
            if(l.rgb[i]==cmax)
                l.rgb[i]=255;
    }
    return l;
}
// color: a paint, 0 = the creature's own (dirt for anything else), -1 = the block's own.
static Look vanishLook(int color,int type){
    if(type==TYPE_FIREWORK)
        return sparkLook(color);
    Look l;
    l.tile=cloudTile();
    if(color==0){
        if(type<NUM_CREATURES){
            for(int i=0;i<3;i++)
                l.rgb[i]=(int)(kCreatureDefs[type].color[i])%256;
        }else{
            setRgb(l,blockColor[TYPE_DIRT]);
        }
    }else if(color==-1){
        setRgb(l,blockColor[type]);
    }else{
        setPaint(l,color);
    }
    return l;
}

// The order of the random calls is part of the look under a pinned seed (--scene-shot):
// velocity, rotation, spin, size, then whatever look() draws.
template<class LookFn>
static void emitParticles(BlockBreak* bb,const Emitter& e,Vector at,LookFn look){
    while(num_particles*12+e.count*12>max_bparticles){
        bb->removeNode(arc4random()%list_size);
    }
    cnode& node=list[list_size++];
    node.n_particles=e.count;
    node.start_life=node.life=e.life;
    num_particles+=e.count;
    updateIndexes=true;

    for(int i=0;i<e.count;i++){
        particle& p=node.particles[i];
        p.pos=at;

        int dx=(arc4random()%200-100);
        int dz=(arc4random()%200-100);
        int dy=(arc4random()%e.dyRange)+e.dyMin;
        if(e.sphere){
            Vector dir=MakeVector(dx,dy,dz);
            NormalizeVector(&dir);
            p.vx=dir.x*SPEED*e.hMul;
            p.vy=dir.y*SPEED*e.hMul;
            p.vz=dir.z*SPEED*e.hMul;
        }else{
            p.vx=dx/100.0f*SPEED*e.hMul;
            p.vz=dz/100.0f*SPEED*e.hMul;
            p.vy=dy/e.dyDiv*e.vyScale*e.vMul;
        }

        p.rx=randf(6.28);
        p.rz=randf(6.28);
        p.type=e.motion;
        p.vrx=randf(2*e.spin)-e.spin;
        p.vrz=randf(2*e.spin)-e.spin;

        p.pvbi=getPVBI2();
        p.size=randf(e.sizeRange)+e.sizeMin;

        const Look l=look();
        const CGPoint tp=Resources::getResources->getBlockTexShort(l.tile);
        static const int triTextureCustom[6]={0,0,
                                              0,1,
                                              1,1,};
        for(int j=0;j<12;j++){
            vertexpBreak& v=pbuffer2[p.pvbi+j];
            memcpy(v.colors,l.rgb,3);
            v.colors[3]=255;
            v.texs[0]=triTextureCustom[(j%3)*2];
            v.texs[1]=triTextureCustom[(j%3)*2+1]*tp.y+tp.x;
        }
    }
}

static Vector blockCentre(int x,int z,int y){
    return MakeVector(x*BLOCK_SIZE+BLOCK_SIZE/2,y*BLOCK_SIZE+BLOCK_SIZE/2,z*BLOCK_SIZE+BLOCK_SIZE/2);
}

void BlockBreak::addBlockBreak(int x,int z,int y,int type,int color){
    if(type<=0)return;
    emitParticles(this,kBreak,blockCentre(x,z,y),[&]{ return blockLook(type,color); });
}
void BlockBreak::addBlockExplode(int x,int z,int y,int type,int color){
    if(type<=0)return;
    emitParticles(this,kExplode,blockCentre(x,z,y),[&]{ return blockLook(type,color); });
}
void BlockBreak::addCreatureVanish2(float x,float z,float y,int color,int type){
    emitParticles(this,kVanish,MakeVector(x,y,z),[&]{ return vanishLook(color,type); });
}
void BlockBreak::addFirework(float x,float z,float y,int color){
    emitParticles(this,kFirework,MakeVector(x,y,z),[&]{ return sparkLook(color); });
}
void BlockBreak::clearAllEffects(){

	updateIndexes=true;
    num_particles=0;
    list_size=0;
	
	
	
}
