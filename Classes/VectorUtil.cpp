

#include "VectorUtil.h"

Vector rotateVertice(Vector rot,Vector v){
    return Rotation(rot).apply(v);
}
