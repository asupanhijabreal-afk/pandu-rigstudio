// single-file library implementations
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include "gl.h"
#ifndef RS_GLES

#define RS_GL_DEF(ret, name, ...) PFN_##name name = nullptr;
RS_GL_FUNCS(RS_GL_DEF)
#undef RS_GL_DEF
bool loadGL(void* (*getProc)(const char*)) {
  bool ok = true;
#define RS_GL_LOAD(ret, name, ...) name = (PFN_##name)getProc(#name); if (!name) ok = false;
  RS_GL_FUNCS(RS_GL_LOAD)
#undef RS_GL_LOAD
  return ok;
}
#endif
