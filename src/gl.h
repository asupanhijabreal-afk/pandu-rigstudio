// OpenGL for Pandu RigStudio.
//   Windows: a minimal OpenGL 3.3 core loader (the functions beyond OpenGL 1.1 of opengl32.dll), loaded through GLFW.
//   Android: OpenGL ES 3.0 headers (RS_GLES), nothing to load.
#pragma once
#ifdef __ANDROID__
#define RS_GLES 1
#include <GLES3/gl3.h>
inline bool loadGL(void* (*)(const char*)) { return true; }
#else
#include <windows.h>
#include <GL/gl.h>
#include <cstddef>

typedef char GLchar; typedef ptrdiff_t GLsizeiptr; typedef ptrdiff_t GLintptr;
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88E4
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_STREAM_DRAW 0x88E0
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_RGBA32F 0x8814
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_GENERATE_MIPMAP 0x8191
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_MULTISAMPLE 0x809D
#define GL_PROGRAM_POINT_SIZE 0x8642
#define GL_UNSIGNED_INT_8_8_8_8_REV 0x8367
#define GL_SRGB8_ALPHA8 0x8C43
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_UNIFORM_BUFFER 0x8A11
#define GL_TRANSFORM_FEEDBACK_BUFFER 0x8C8E
#define GL_RASTERIZER_DISCARD 0x8C89
#define GL_SEPARATE_ATTRIBS 0x8C8D
#define GL_DYNAMIC_COPY 0x88EA

#define RS_GL_FUNCS(X) \
  X(GLuint, glCreateShader, GLenum) X(void, glShaderSource, GLuint, GLsizei, const GLchar* const*, const GLint*) X(void, glCompileShader, GLuint) \
  X(void, glGetShaderiv, GLuint, GLenum, GLint*) X(void, glGetShaderInfoLog, GLuint, GLsizei, GLsizei*, GLchar*) X(GLuint, glCreateProgram) \
  X(void, glAttachShader, GLuint, GLuint) X(void, glLinkProgram, GLuint) X(void, glGetProgramiv, GLuint, GLenum, GLint*) \
  X(void, glGetProgramInfoLog, GLuint, GLsizei, GLsizei*, GLchar*) X(void, glUseProgram, GLuint) X(void, glDeleteShader, GLuint) X(void, glDeleteProgram, GLuint) \
  X(void, glBindAttribLocation, GLuint, GLuint, const GLchar*) X(GLint, glGetUniformLocation, GLuint, const GLchar*) X(void, glUniform1i, GLint, GLint) \
  X(void, glUniform1f, GLint, GLfloat) X(void, glUniform2f, GLint, GLfloat, GLfloat) X(void, glUniform3f, GLint, GLfloat, GLfloat, GLfloat) \
  X(void, glUniform4f, GLint, GLfloat, GLfloat, GLfloat, GLfloat) X(void, glUniformMatrix4fv, GLint, GLsizei, GLboolean, const GLfloat*) \
  X(void, glGenVertexArrays, GLsizei, GLuint*) X(void, glBindVertexArray, GLuint) X(void, glDeleteVertexArrays, GLsizei, const GLuint*) \
  X(void, glGenBuffers, GLsizei, GLuint*) X(void, glBindBuffer, GLenum, GLuint) X(void, glBufferData, GLenum, GLsizeiptr, const void*, GLenum) \
  X(void, glBufferSubData, GLenum, GLintptr, GLsizeiptr, const void*) X(void, glDeleteBuffers, GLsizei, const GLuint*) \
  X(void, glVertexAttribPointer, GLuint, GLint, GLenum, GLboolean, GLsizei, const void*) X(void, glVertexAttribIPointer, GLuint, GLint, GLenum, GLsizei, const void*) \
  X(void, glEnableVertexAttribArray, GLuint) X(void, glDisableVertexAttribArray, GLuint) X(void, glVertexAttrib4f, GLuint, GLfloat, GLfloat, GLfloat, GLfloat) \
  X(void, glActiveTexture, GLenum) X(void, glGenerateMipmap, GLenum) \
  X(void, glGenFramebuffers, GLsizei, GLuint*) X(void, glBindFramebuffer, GLenum, GLuint) X(void, glFramebufferTexture2D, GLenum, GLenum, GLenum, GLuint, GLint) \
  X(void, glGenRenderbuffers, GLsizei, GLuint*) X(void, glBindRenderbuffer, GLenum, GLuint) X(void, glRenderbufferStorage, GLenum, GLenum, GLsizei, GLsizei) \
  X(void, glFramebufferRenderbuffer, GLenum, GLenum, GLenum, GLuint) X(GLenum, glCheckFramebufferStatus, GLenum) \
  X(void, glDeleteFramebuffers, GLsizei, const GLuint*) X(void, glDeleteRenderbuffers, GLsizei, const GLuint*) \
  X(GLuint, glGetUniformBlockIndex, GLuint, const GLchar*) X(void, glUniformBlockBinding, GLuint, GLuint, GLuint) X(void, glBindBufferBase, GLenum, GLuint, GLuint) \
  X(void, glTransformFeedbackVaryings, GLuint, GLsizei, const GLchar* const*, GLenum) X(void, glBeginTransformFeedback, GLenum) X(void, glEndTransformFeedback) X(void, glBlitFramebuffer, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)

#define RS_GL_DECL(ret, name, ...) typedef ret (APIENTRY* PFN_##name)(__VA_ARGS__); extern PFN_##name name;
RS_GL_FUNCS(RS_GL_DECL)
#undef RS_GL_DECL
bool loadGL(void* (*getProc)(const char*));
#endif
