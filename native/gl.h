#pragma once
#ifdef __ANDROID__
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#else
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>

// opengl32.dll stops at OpenGL 1.1. The driver supplies the rest.
#define GL_CALLS(X) \
    X(PFNGLCREATEPROGRAMPROC,glCreateProgram) X(PFNGLCREATESHADERPROC,glCreateShader) \
    X(PFNGLSHADERSOURCEPROC,glShaderSource) X(PFNGLCOMPILESHADERPROC,glCompileShader) \
    X(PFNGLGETSHADERIVPROC,glGetShaderiv) X(PFNGLGETSHADERINFOLOGPROC,glGetShaderInfoLog) \
    X(PFNGLATTACHSHADERPROC,glAttachShader) X(PFNGLDELETESHADERPROC,glDeleteShader) \
    X(PFNGLLINKPROGRAMPROC,glLinkProgram) X(PFNGLGETPROGRAMIVPROC,glGetProgramiv) \
    X(PFNGLDELETEPROGRAMPROC,glDeleteProgram) X(PFNGLUSEPROGRAMPROC,glUseProgram) \
    X(PFNGLGETUNIFORMLOCATIONPROC,glGetUniformLocation) X(PFNGLUNIFORM1FPROC,glUniform1f) \
    X(PFNGLUNIFORM1IPROC,glUniform1i) X(PFNGLUNIFORM3FVPROC,glUniform3fv) X(PFNGLUNIFORM4FPROC,glUniform4f) \
    X(PFNGLGENBUFFERSPROC,glGenBuffers) X(PFNGLBINDBUFFERPROC,glBindBuffer) X(PFNGLBUFFERDATAPROC,glBufferData) \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC,glEnableVertexAttribArray) X(PFNGLVERTEXATTRIBPOINTERPROC,glVertexAttribPointer) \
    X(PFNGLGENSAMPLERSPROC,glGenSamplers) X(PFNGLSAMPLERPARAMETERIPROC,glSamplerParameteri) \
    X(PFNGLBINDSAMPLERPROC,glBindSampler) X(PFNGLTEXSTORAGE2DPROC,glTexStorage2D) \
    X(PFNGLBLENDFUNCSEPARATEPROC,glBlendFuncSeparate) X(PFNGLBLENDEQUATIONSEPARATEPROC,glBlendEquationSeparate) \
    X(PFNGLCLEARDEPTHFPROC,glClearDepthf) X(PFNGLGENFRAMEBUFFERSPROC,glGenFramebuffers) \
    X(PFNGLBINDFRAMEBUFFERPROC,glBindFramebuffer) X(PFNGLGENRENDERBUFFERSPROC,glGenRenderbuffers) \
    X(PFNGLBINDRENDERBUFFERPROC,glBindRenderbuffer) X(PFNGLRENDERBUFFERSTORAGEPROC,glRenderbufferStorage) \
    X(PFNGLFRAMEBUFFERRENDERBUFFERPROC,glFramebufferRenderbuffer) \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC,glCheckFramebufferStatus)

namespace video {
#define X(type,name) extern type name;
GL_CALLS(X)
#undef X
extern HWND stageWindow;
HDC attach(HWND window);
void detach();
}
#endif
