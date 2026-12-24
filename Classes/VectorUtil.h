//
//  VectorUtil.h
//  Eden
//
//  Created by Ari Ronen on 3/17/12.
//  Copyright (c) 2012 __MyCompanyName__. All rights reserved.
//

#ifndef Eden_VectorUtil_h
#define Eden_VectorUtil_h

#include "Vector.h"
#include "VecMath.h"

// The X*Y*Z turn by `rot` (radians), built once and applied to any number of vertices.
struct Rotation {
    Mat4f m;
    explicit Rotation(Vector rot):m(Mat4f::RotationX(rot.x)*Mat4f::RotationY(rot.y)*Mat4f::RotationZ(rot.z)){}
    Vector apply(Vector v) const{
        const Vec4f pt=m*Vec4f(v.x,v.y,v.z,1);
        Vector r;
        r.x=pt.x; r.y=pt.y; r.z=pt.z;
        return r;
    }
};

Vector rotateVertice(Vector rot,Vector v);

#endif
