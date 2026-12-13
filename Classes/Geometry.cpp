//
//  Geometry.c
//  Eden
//
//  Created by Ari Ronen on 4/25/12.
//  Copyright (c) 2012 __MyCompanyName__. All rights reserved.
//
#include "Geometry.h"
#include <stdio.h>
#include <stdlib.h>
int16_t cubeTexture[] = {
	
	1,1,
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
	
	0,1,
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	0,1,
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	
	1,1,
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
	
	
	
	0,1,
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	
	1,1,
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,	
};
int16_t liquidTexture[2*6*6]={
    1,1,
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
	
	0,1,
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	0,1,
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	
	1,1,
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
	
	
	
	0,1,
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	
	1,1,
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,	
};

int16_t side2ShortVertices[3*6*6];
int16_t side3ShortVertices[3*6*6];
int16_t side4ShortVertices[3*6*6];
int16_t side2Texture[2*6*6];
int16_t side3Texture[2*6*6];
int16_t side4Texture[2*6*6];
int16_t side1Texture[] = {
	
	1,1,    //front face
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
	
	0,1,    //back face
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	1,1,    //left face
	1,0,
	0,1,	
    
	
	0,1,
    1,0,
    0,0,
	
	
    
	1,1,    //right face
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
	
	
	
	0,1,    //bot face
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	
	1,1,    //top face
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
};
int16_t side1ShortVertices[] = {
	-9,-9,-9, //front face
	-9,-9,-9,
	-9,-9,-9,
	-9,-9,-9,
	-9,-9,-9,
	-9,-9,-9,
    
    /* 0,0,0, //front face
     0,1,0,
     1,0,0,
     1,0,0,
     0,1,0,
     1,1,0,*/
	
	
	0,0,1, //back face
	1,0,1,	
	0,1,1,	
	0,1,1,
	1,0,1,
	1,1,1,	
	
	
	0,0,1, //left face
	0,1,1,
	1,0,0,	
	1,0,0,
	0,1,1,
	1,1,0,
	
	
	1,0,0, //right face
	1,1,0,
	1,0,1,
	1,0,1,
	1,1,0,
	1,1,1,	
	
	-9,-9,-9, //bot face
	-9,-9,-9,
	-9,-9,-9,	
	0,0,1,
	1,0,0,
	1,0,1,
	
	
	-9,-9,-9, //top face
	-9,-9,-9,
	-9,-9,-9,
	1,1,0,
	0,1,1,	
	1,1,1
};


int16_t ramp2ShortVertices[3*6*6];
int16_t ramp3ShortVertices[3*6*6];
int16_t ramp4ShortVertices[3*6*6];
int16_t ramp2Texture[2*6*6];
int16_t ramp3Texture[2*6*6];
int16_t ramp4Texture[2*6*6];

int16_t ramp1Texture[] = {
	
	1,1,//front face
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
	
	0,1,//back face
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	0,1,//left face
	1,1,
	0,0,	
	0,1,
	1,1,
	1,0,
	
	
	1,1,//right face
	1,0,
	0,1,	
	0,1,
	1,1,
	0,0,
	
	
	
	0,1,//bot face
	1,1,
	0,0,	
	0,0,
	1,1,
	1,0,
	
	
	1,1,//top face
	1,0,
	0,1,	
	0,1,
	1,0,
	0,0,
	
	
	
	
	
	
	
};
int16_t ramp1ShortVertices[] = {
    /*	0,0,0, //front face
     0,1,0,
     1,0,0,
     1,0,0,
     0,1,0,
     1,1,0,*/
    
    -9,-9,-9, //front face
    -9,-9,-9,
    -9,-9,-9,
    -9,-9,-9,
    -9,-9,-9,
    -9,-9,-9,
	
	
	0,0,1, //back face
	1,0,1,	
	0,1,1,	
	0,1,1,
	1,0,1,
	1,1,1,	
	
	
	-9,-9,-9, //left face
	-9,-9,-9,
	-9,-9,-9,
    0,0,0,
    0,0,1,
	0,1,1,
	
	
	
	
	
	-9,-9,-9, //right face
	-9,-9,-9,
	-9,-9,-9,
	1,0,1,
	1,0,0,
	1,1,1,	
	
	0,0,0, //bot face
	1,0,0,
	0,0,1,	
	0,0,1,
	1,0,0,
	1,0,1,
	
    0,0,0, //top face
	0,1,1,
	1,0,0,
	1,0,0,
	0,1,1,	
	1,1,1
	
	
};


int16_t cubeShortVertices[] = {
	0,0,0, //front face
	0,1,0,
	1,0,0,
	1,0,0,
	0,1,0,
	1,1,0,
	
	
	0,0,1, //back face
	1,0,1,	
	0,1,1,	
	0,1,1,
	1,0,1,
	1,1,1,	
	
	
	0,0,0, //left face
	0,0,1,
	0,1,0,	
	0,1,0,
	0,0,1,
	0,1,1,
	
	
	1,0,0, //right face
	1,1,0,
	1,0,1,
	1,0,1,
	1,1,0,
	1,1,1,	
	
	0,0,0, //bot face
	1,0,0,
	0,0,1,	
	0,0,1,
	1,0,0,
	1,0,1,
	
	
	0,1,0, //top face
	0,1,1,
	1,1,0,
	1,1,0,
	0,1,1,	
	1,1,1
};

int16_t liquidCube[] = {
	0,0,0, //front face
	0,4,0,
	4,0,0,
	4,0,0,
	0,4,0,
	4,4,0,
	
	
	0,0,4, //back face
	4,0,4,	
	0,4,4,	
	0,4,4,
	4,0,4,
	4,4,4,	
	
	
	0,0,0, //left face
	0,0,4,
	0,4,0,	
	0,4,0,
	0,0,4,
	0,4,4,
	
	
	4,0,0, //right face
	4,4,0,
	4,0,4,
	4,0,4,
	4,4,0,
	4,4,4,	
	
	0,0,0, //bot face
	4,0,0,
	0,0,4,	
	0,0,4,
	4,0,0,
	4,0,4,
	
	
	0,4,0, //top face
	0,4,4,
	4,4,0,
	4,4,0,
	0,4,4,	
	4,4,4
};
/*
 const float cubeVertices[] = {
 0,0,0, //front face
 0,1,0,
 1,0,0,
 1,0,0,
 0,1,0,
 1,1,0,
 
 
 0,0,1, //back face
 1,0,1,	
 0,1,1,	
 0,1,1,
 1,0,1,
 1,1,1,	
 
 
 0,0,0, //left face
 0,0,1,
 0,1,0,	
 0,1,0,
 0,0,1,
 0,1,1,
 
 
 1,0,0, //right face
 1,1,0,
 1,0,1,
 1,0,1,
 1,1,0,
 1,1,1,	
 
 0,0,0, //bot face
 1,0,0,
 0,0,1,	
 0,0,1,
 1,0,0,
 1,0,1,
 
 
 0,1,0, //top face
 0,1,1,
 1,1,0,
 1,1,0,
 0,1,1,	
 1,1,1
 };*/
/*static short ramptopface[]={	
 0,1,0, //high left to low right
 0,1,1,
 1,0,0,
 1,0,0,
 0,1,1,	
 1,0,1,
 
 
 0,1,0, //high front to low back
 0,0,1,
 1,1,0,
 1,1,0,
 0,0,1,	
 1,0,1,
 
 
 0,0,0, //high right to low left
 0,0,1,
 1,1,0,
 1,1,0,
 0,0,1,	
 1,1,1,
 
 0,0,0, //high back to low front
 0,1,1,
 1,0,0,
 1,0,0,
 0,1,1,	
 1,1,1,
 };*/
uint8_t cubeColors[] = {
	216,216,216, 
	140,140,140,
	191,191,191,
	114,114,114,
	153,153,153,
	255,255,255,
	
    
};
float zzzzColors[] = {
	1,1,1, //front face
	1,1,1,
	1,1,1,
	1,1,1,
	1,1,1,
	1,1,1,
	
	.5f,.5f,.5f, //back face
	.5f,.5f,.5f,
	.5f,.5f,.5f,
	.5f,.5f,.5f,
	.5f,.5f,.5f,
	.5f,.5f,.5f,
    
	
	.7f,.7f,.7f, //left face
	.7f,.7f,.7f,
	.7f,.7f,.7f,
	.7f,.7f,.7f,
	.7f,.7f,.7f,
	.7f,.7f,.7f,
	
	.4f,.4f,.4f, //right face
	.4f,.4f,.4f,
	.4f,.4f,.4f,
	.4f,.4f,.4f,
	.4f,.4f,.4f,
	.4f,.4f,.4f,
	
	.3f,.3f,.3f, //bot face
	.3f,.3f,.3f,
	.3f,.3f,.3f,
	.3f,.3f,.3f,
	.3f,.3f,.3f,
	.3f,.3f,.3f,
	
	.9f,.9f,.9f, //top face
	.9f,.9f,.9f,
	.9f,.9f,.9f,
	.9f,.9f,.9f,
	.9f,.9f,.9f,
	.9f,.9f,.9f
    
	
};

float cubeNormals[] = {
	0,0,-1, //front face
	0,0,-1,
	0,0,-1,
	0,0,-1,
	0,0,-1,
	0,0,-1,	
	
	0,0,1, //back face
	0,0,1,
	0,0,1,
	0,0,1,
	0,0,1,
	0,0,1,	
	
	-1,0,0, //left face
	-1,0,0,
	-1,0,0,
	-1,0,0,
	-1,0,0,
	-1,0,0,	
	
	1,0,0, //right face
	1,0,0,
	1,0,0,
	1,0,0,
	1,0,0,
	1,0,0,	
	
	0,-1,0, //bot face
	0,-1,0,
	0,-1,0,
	0,-1,0,
	0,-1,0,
	0,-1,0,	
	
	0,1,0, //top face
	0,1,0,
	0,1,0,
	0,1,0,
	0,1,0,
	0,1,0
	
};




void tc_initGeometry(){
    
    for(int f=0;f<6;f++)
        for(int i=0,j=0;i<6*3;i+=3,j+=2){
            int v=f*(6*3)+i;
            int v2;
            int nf=f;
            if(f==0)nf=2;
            if(f==1)nf=3;
            if(f==2)nf=1;
            if(f==3)nf=0;
            v2=nf*(6*3)+i;
            side2ShortVertices[v2]=side1ShortVertices[v+2];
            side2ShortVertices[v2+2]=-side1ShortVertices[v]+1;
            side2ShortVertices[v2+1]=side1ShortVertices[v+1];
            ramp2ShortVertices[v2]=ramp1ShortVertices[v+2];
            ramp2ShortVertices[v2+2]=-ramp1ShortVertices[v]+1;
            ramp2ShortVertices[v2+1]=ramp1ShortVertices[v+1];
            ramp2Texture[nf*(6*2)+j]=ramp1Texture[f*(6*2)+j];
            ramp2Texture[nf*(6*2)+j+1]=ramp1Texture[f*(6*2)+j+1];
            side2Texture[nf*(6*2)+j]=side1Texture[f*(6*2)+j];
            side2Texture[nf*(6*2)+j+1]=side1Texture[f*(6*2)+j+1];
            if(f==5){
                side2Texture[nf*(6*2)+j]=side1Texture[f*(6*2)+j+1];
                side2Texture[nf*(6*2)+j+1]=-side1Texture[f*(6*2)+j]+1;
            }else if(f==4){
                side2Texture[nf*(6*2)+j]=-side1Texture[f*(6*2)+j+1]+1;
                side2Texture[nf*(6*2)+j+1]=side1Texture[f*(6*2)+j];
            }
            
            nf=f;
            if(f==0)nf=1;
            if(f==1)nf=0;
            if(f==2)nf=3;
            if(f==3)nf=2;
            v2=nf*(6*3)+i;
            side3ShortVertices[v2]=-side1ShortVertices[v]+1;
            side3ShortVertices[v2+2]=-side1ShortVertices[v+2]+1;
            side3ShortVertices[v2+1]=side1ShortVertices[v+1];
            ramp3ShortVertices[v2]=-ramp1ShortVertices[v]+1;
            ramp3ShortVertices[v2+2]=-ramp1ShortVertices[v+2]+1;
            ramp3ShortVertices[v2+1]=ramp1ShortVertices[v+1];
            ramp3Texture[nf*(6*2)+j]=ramp1Texture[f*(6*2)+j];
            ramp3Texture[nf*(6*2)+j+1]=ramp1Texture[f*(6*2)+j+1];
            side3Texture[nf*(6*2)+j]=side1Texture[f*(6*2)+j];
            side3Texture[nf*(6*2)+j+1]=side1Texture[f*(6*2)+j+1];
            if(f==4||f==5){
                side3Texture[nf*(6*2)+j]=-side1Texture[f*(6*2)+j]+1;
                side3Texture[nf*(6*2)+j+1]=-side1Texture[f*(6*2)+j+1]+1;
            }
            
            nf=f;
            if(f==0)nf=3;
            if(f==1)nf=2;
            if(f==2)nf=0;
            if(f==3)nf=1;
            
            v2=nf*(6*3)+i;
            side4ShortVertices[v2]=-side1ShortVertices[v+2]+1;
            side4ShortVertices[v2+2]=side1ShortVertices[v];
            side4ShortVertices[v2+1]=side1ShortVertices[v+1];
            ramp4ShortVertices[v2]=-ramp1ShortVertices[v+2]+1;
            ramp4ShortVertices[v2+2]=ramp1ShortVertices[v];
            ramp4ShortVertices[v2+1]=ramp1ShortVertices[v+1];
            ramp4Texture[nf*(6*2)+j]=ramp1Texture[f*(6*2)+j];
            ramp4Texture[nf*(6*2)+j+1]=ramp1Texture[f*(6*2)+j+1];
            side4Texture[nf*(6*2)+j]=side1Texture[f*(6*2)+j];
            side4Texture[nf*(6*2)+j+1]=side1Texture[f*(6*2)+j+1];
            if(f==5){
                side4Texture[nf*(6*2)+j]=-side1Texture[f*(6*2)+j+1]+1;
                side4Texture[nf*(6*2)+j+1]=side1Texture[f*(6*2)+j];
            }else if(f==4){
                side4Texture[nf*(6*2)+j]=side1Texture[f*(6*2)+j+1];
                side4Texture[nf*(6*2)+j+1]=-side1Texture[f*(6*2)+j]+1;
            }
            
        }
    
    // OPT.F8: every face of every table must be a quad the shared index list can draw: the corners
    // tc_quadSource drops are copies (position and texture) of ones it keeps. Static data, so a table edit
    // that breaks it stops the first boot of any build rather than meshing wrong geometry.
    const int16_t* const pos[10]={cubeShortVertices,cubeShortVertices,side1ShortVertices,side2ShortVertices,side3ShortVertices,side4ShortVertices,
        ramp1ShortVertices,ramp2ShortVertices,ramp3ShortVertices,ramp4ShortVertices};
    const int16_t* const tex[10]={cubeTexture,liquidTexture,side1Texture,side2Texture,side3Texture,side4Texture,
        ramp1Texture,ramp2Texture,ramp3Texture,ramp4Texture};
    for(int t=0;t<10;t++)
        for(int f=0;f<6;f++){
            const int* q=tc_quadSource(pos[t],f);
            const int16_t* P=pos[t]+f*18;
            const int16_t* T=tex[t]+f*12;
            auto same=[&](int a,int b){
                return P[a*3]==P[b*3]&&P[a*3+1]==P[b*3+1]&&P[a*3+2]==P[b*3+2]&&T[a*2]==T[b*2]&&T[a*2+1]==T[b*2+1];
            };
            bool ok;
            if(q[0]==3) ok=true;   // a placeholder first triangle (one point): only (3,4,5) is drawn
            else ok=same(3,2)&&same(4,1);
            if(!ok){
                fprintf(stderr,"tc_initGeometry: face table %d face %d is not a quad (a,b,c,c,b,d)\n",t,f);
                abort();
            }
        }
}

const int* tc_quadSource(const int16_t* faceTable,int f){
    static const int kQuad[4]={0,1,2,5};
    static const int kHalf[4]={3,4,3,5};
    const int16_t* P=faceTable+f*18;   // the placeholder is (-9,-9,-9) x3 in the stock tables, moved by tc_initGeometry's flips
    const bool point=P[0]==P[3]&&P[0]==P[6]&&P[1]==P[4]&&P[1]==P[7]&&P[2]==P[5]&&P[2]==P[8];
    return point?kHalf:kQuad;
}
