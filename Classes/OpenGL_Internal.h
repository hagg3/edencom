/*
<codex>
<version>1.0</version>
</codex>
*/

#ifdef __cplusplus
#include "Renderer.h"   /* CHECK_GL_ERROR (G.5b-7) */
#endif

/* Degrees / Radians conversion */
#define DEGREES_TO_RADIANS(__ANGLE__) ((__ANGLE__) / 180.0 * M_PI)
#define RADIANS_TO_DEGREES(__ANGLE__) ((__ANGLE__) / M_PI * 180.0)

#define D2R DEGREES_TO_RADIANS
#define R2D RADIANS_TO_DEGREES
/* G.5b-7: R::takeError (Classes/Renderer.h) is GL's glGetError, which no engine file calls itself. */
#define CHECK_GL_ERROR() ({ GLenum __error = R::takeError(); if(__error) printg("OpenGL error '%s' in %s\n", gluErrorString(__error), __FUNCTION__); (__error ? false : true); })
