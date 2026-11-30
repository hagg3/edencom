//
//  Liquids.m
//  Eden
//
//  Created by Ari Ronen on 7/15/11.
//  Copyright 2011 __MyCompanyName__. All rights reserved.
//

#include "Liquids.h"
#include "hashmap.h"
#include "Terrain.h"
#include "port/src/shim/foundation/platform_shims.h" // eden_platform_now_ms


enum wet_types{
    WT_SOURCE=0,
    WT_NORMAL=1,
};
#define MAX_SPREAD 4

static float delay;
static PNode* plist;

static PNode2* plist2;
//map_t wetmap;
//map_t usedmap;
static double start; // eden_platform_now_ms() at construction (was an NSDate)
static double last,now;

Liquids::Liquids(){
 //   wetmap=hashmap_new();
//    usedmap=hashmap_new();
    delay=0;
    plist=NULL;
    plist2=NULL;
    
    start = eden_platform_now_ms();
  //  last=(eden_platform_now_ms()-start)/1000.0;
  

}
void addPoint(int x,int z,int y){
    //int idx=threeToOne(x,y,z);
    //if(hashmap_contains(usedmap,idx))return;
   // hashmap_put(usedmap,idx,NULL);
    PNode* point=(PNode*)malloc(sizeof(PNode));
    point->x=x;
    point->y=y;
    point->z=z;
    point->next=plist;
    point->prev=NULL;
    if(plist)plist->prev=point;
    plist=point;
}
void addPoint2(int x,int z,int y,int type,int level){
    
    PNode2* point=(PNode2*)malloc(sizeof(PNode2));
    point->x=x;
    point->y=y;
    point->z=z;
    point->type=type;
    point->level=level;
    point->next=plist2;
    point->prev=NULL;
    if(plist2)plist2->prev=point;
    plist2=point;
}
PNode2* removePoint2(PNode2* point){
   
    PNode2* prev=point->prev;
    PNode2* next=point->next;
    free(point);
    if(prev)prev->next=next;
    if(next)next->prev=prev;
    if(point==plist2)plist2=next;
    return next;    
} 
PNode* removePoint(PNode* point){
    
    PNode* prev=point->prev;
    PNode* next=point->next;
    free(point);
    if(prev)prev->next=next;
    if(next)next->prev=prev;
    if(point==plist)plist=next;
    return next;    
} 

void Liquids::addSource(int x,int z,int y){
    addPoint(x,z,y);
    return;
   
}
void Liquids::removeSource(int x,int z,int y,int type){
  addPoint2(x,z,y,getBaseType(type),getLevel(type));
}


void Liquids::clearLiquids(){
    PNode* node=plist;
    while(node){
       
        
            node=removePoint(node);
       
    }
   PNode2* node2=plist2;
    while(node2){
        
        
        node2=removePoint2(node2);
        
    }
   
}
// B.5b-1b. Both lists are doubly linked with plist/plist2 as the head; this drops one column's nodes.
int Liquids::dropColumn(int cx,int cz){
    int n=0;
    PNode* node=plist;
    while(node){
        PNode* next=node->next;
        if(node->x/CHUNK_SIZE==cx&&node->z/CHUNK_SIZE==cz){
            if(node==plist)plist=next; else if(node->prev)node->prev->next=next;
            if(next)next->prev=node->prev;
            free(node);
            n++;
        }
        node=next;
    }
    PNode2* node2=plist2;
    while(node2){
        PNode2* next=node2->next;
        if(node2->x/CHUNK_SIZE==cx&&node2->z/CHUNK_SIZE==cz){
            if(node2==plist2)plist2=next; else if(node2->prev)node2->prev->next=next;
            if(next)next->prev=node2->prev;
            free(node2);
            n++;
        }
        node2=next;
    }
    return n;
}
int Liquids::countOutsideWindow(){
    int n=0;
    for(PNode* node=plist;node;node=node->next)
        if(!isColumnResident(node->x,node->z))n++;
    for(PNode2* node2=plist2;node2;node2=node2->next)
        if(!isColumnResident(node2->x,node2->z))n++;
    return n;
}
 int genLevel(int type,int level){
    if(type==TYPE_WATER){
        if(level==4)return TYPE_WATER;
        if(level==3)return TYPE_WATER3;
        if(level==2)return TYPE_WATER2;
        if(level==1)return TYPE_WATER1;
        if(level==0)return TYPE_NONE;
    }else if(type==TYPE_LAVA){
        if(level==4)return TYPE_LAVA;
        if(level==3)return TYPE_LAVA3;
        if(level==2)return TYPE_LAVA2;
        if(level==1)return TYPE_LAVA1;
        if(level==0)return TYPE_NONE;
    }    
    return type;
}

static bool updateNode2(PNode2* pnode){
    
    int nx,ny,nz,type;  
    
    type=pnode->type;
    
    const int dx[]={-1,1,0,0,0,0};
    const int dz[]={0,0,-1,1,0,0};  
    const int dy[]={0,0,0,0,-1,0};
   
    int ntype,nbasetype;
    for(int i=0;i<5;i++){
        nx=pnode->x+dx[i];
        nz=pnode->z+dz[i];
        ny=pnode->y+dy[i];
        if(!isColumnResident(nx,nz))continue;   // B.5b-1b: never past the window edge (it aliases)
        ntype=getLandc(nx, nz, ny);
        nbasetype=getBaseType(ntype);
        if(blockinfo[ntype]&IS_LIQUID&&nbasetype==type){
            if(i==4){
                 World::getWorld->terrain->updateChunks(nx,nz,ny,TYPE_NONE);
                addPoint2(nx,nz,ny,nbasetype,getLevel(ntype));
            }else{
                int nlevel=getLevel(ntype);
                bool bdelete=true;
                if(nlevel==4||nlevel>=pnode->level)continue;
                for(int j=0;j<4;j++){   // still fed by a higher neighbour of the cell?
                    if(!isColumnResident(nx+dx[j],nz+dz[j]))continue;
                    int tblock=getLandc(nx+dx[j],nz+dz[j],ny+dy[j]);
                    if(nbasetype==getBaseType(tblock)&&getLevel(tblock)>nlevel){
                        bdelete=false;
                        break;
                    }
                }
                if(bdelete){
                    World::getWorld->terrain->updateChunks(nx,nz,ny,TYPE_NONE);
                    addPoint2(nx,nz,ny,nbasetype,nlevel);
                }
                
            }
           
            
            
            
            
            
        }
        
    } 
    
    return true;
}
static bool updateNode(PNode* pnode){
    int nx,ny,nz,type;  
    //int pidx=threeToOne(pnode->x,pnode->y,pnode->z);
    // WetNode* node;
    type=getLandc(pnode->x,pnode->z,pnode->y);
    if(!(blockinfo[type]&IS_LIQUID))return true;
    int color=World::getWorld->terrain->getColor(pnode->x,pnode->z,pnode->y);
    /*if(hashmap_get(wetmap, pidx, (any_t)&node)==MAP_MISSING){
     
     if(type==TYPE_WATER||type==TYPE_LAVA){
     [World::getWorld->terrain updateChunks:pnode->x:pnode->z:pnode->y:TYPE_NONE];
     }
     
     
     nx=pnode->x;
     ny=pnode->y;
     nz=pnode->z;
     type=getLandc(nx, nz, ny+1);
     if(type==TYPE_WATER){
     addVert(nx,ny,nz,TYPE_WATER,0);
     
     }else if(type==TYPE_LAVA){
     addVert(nx,ny,nz,TYPE_LAVA,0);
     }else{
     
     int c1=getLandc(nx+1,nz,ny);
     int c2=getLandc(nx-1,nz,ny);
     int c3=getLandc(nx,nz+1,ny);
     int c4=getLandc(nx,nz-1,ny);
     
     if(c1==TYPE_LAVA||c2==TYPE_LAVA||c3==TYPE_LAVA||c4==TYPE_LAVA){
     addHoriz(nx,ny,nz,TYPE_LAVA,0);
     }else  if(c1==TYPE_WATER||c2==TYPE_WATER||c3==TYPE_WATER||c4==TYPE_WATER){
     addHoriz(nx,ny,nz,TYPE_WATER,0);
     }
     }
     return TRUE;
     }else{
     if(type!=TYPE_WATER&&type!=TYPE_LAVA){
     [World::getWorld->terrain updateChunks:pnode->x:pnode->z:pnode->y:node->blockType];
     }
     }
     */
    const int dx[]={-1,1,0,0,0,0};
    const int dz[]={0,0,-1,1,0,0};     
    
    nx=pnode->x;
    ny=pnode->y-1;
    nz=pnode->z;
    int ntype=getLandc(nx, nz, ny);
    if(ntype==TYPE_NONE||blockinfo[ntype]&IS_LIQUID){
        if(ntype==TYPE_WATER||ntype==TYPE_LAVA)return true;
       
        if(getBaseType(type)!=TYPE_LAVA||!World::getWorld->player->test(nx,ny,nz,1)){
            
            if(blockinfo[type]&IS_WATER)
                World::getWorld->terrain->updateChunks(nx,nz,ny,TYPE_WATER);
            else if(blockinfo[type]&IS_LAVA)
                World::getWorld->terrain->updateChunks(nx,nz,ny,TYPE_LAVA);
            
            
            World::getWorld->terrain->setColor(nx,nz,ny,color);
            
            addPoint(nx,nz,ny);
            return true;
        }else
            return false;
        /*
         WetNode* new_node;
         int idx=threeToOne(nx,ny,nz);
         if(hashmap_get(wetmap, idx, (any_t)&new_node)==MAP_MISSING){
         addVert(nx,ny,nz,node->blockType,node->color);
         
         
         }  else if(type==TYPE_WATER||type==TYPE_LAVA){
         new_node->spread=MAX_SPREAD;
         BOOL test=FALSE;
         for(int i=0;i<4;i++){    
         if(new_node->heights[i]<MAX_SPREAD){
                     new_node->heights[i]=MAX_SPREAD;   
                     test=TRUE;
                 }
             }  
             if(test)
                 [World::getWorld->terrain updateChunks:new_node->x:new_node->z:new_node->y:node->blockType];
             
         } else{
             printg("assert,can't find liquid source in map\n");
         }*/
     }
     int level=getLevel(type);
     if(level==1)return true;
     
     int btype=getBaseType(type);
     
     for(int i=0;i<4;i++){
         nx=pnode->x+dx[i];
         nz=pnode->z+dz[i];
         ny=pnode->y;
         if(!isColumnResident(nx,nz))continue;   // B.5b-1b: never past the window edge (it aliases)
         ntype=getLandc(nx, nz, ny);
         if(ntype==TYPE_NONE||(blockinfo[ntype]&IS_LIQUID&&getLevel(ntype)<level-1)){
             if(btype!=TYPE_LAVA||!World::getWorld->player->test(nx,ny,nz,1)){
             World::getWorld->terrain->updateChunks(nx,nz,ny,genLevel(btype,level-1));
             
             World::getWorld->terrain->setColor(nx,nz,ny,color);
             
             addPoint(nx,nz,ny);
             }
             
         }
         
     } 
         
    return true;
 }
bool Liquids::update(float etime){
    
    delay+=etime;
    if(delay>.5f){
        last=(eden_platform_now_ms()-start)/1000.0;
        delay=0;
       /* hashmap_iterate(wetmap, resetFeedCount, NULL);
        hashmap_iterate(wetmap, updateNode, NULL);
        hashmap_iterate(wetmap, removeUnfed, NULL);
        hashmap_remove_all(usedmap,FALSE);*/
         int n=0;
        
        PNode2* node2=plist2;        
        
        while(node2){
            n++;
            if(updateNode2(node2)){
                node2=removePoint2(node2);
            }else{               
                node2=node2->next;
            }
        }

        
        PNode* node=plist;        
       
        while(node){
            n++;
            if(updateNode(node)){
                node=removePoint(node);
            }else{               
                node=node->next;
            }
        }
       
         now=(eden_platform_now_ms()-start)/1000.0;
        float eetime=(float)(now-last);
        eetime++;
        if(n!=0){
           
         // printg("nodes: %d  etime: %f  etime/node: %f\n",n,eetime,eetime/n);//eetime/(float)n);
            return false;
        }
        
        
    }
    return true;
}

