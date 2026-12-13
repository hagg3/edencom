//
//  Geometry.h
//  Eden
//
//  Created by Ari Ronen on 4/25/12.
//  Copyright (c) 2012 __MyCompanyName__. All rights reserved.
//

#ifndef Eden_Geometry_h
#define Eden_Geometry_h


#include <stdint.h>


void tc_initGeometry();
// OPT.F8: which 4 of a face's 6 table vertices (a,b,c,c,b,d) the chunk mesher emits as its corners a,b,c,d, for face f
// of a position table (cubeShortVertices, the ramp and side tables). A ramp/side face whose first triangle is a
// placeholder (one point: stock's -9,-9,-9) emits {3,4,3,5}: corner a = c, so that triangle stays degenerate.
const int* tc_quadSource(const int16_t* faceTable,int f);

#endif
