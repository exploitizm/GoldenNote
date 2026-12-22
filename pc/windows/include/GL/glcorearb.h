// GoldenNote - OpenGL for Windows: opengl32.dll has only version 1.1, the driver has the rest.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every OpenGL function the game calls is a pointer here, filled in by load_opengl() once there is
// a context. A call to one that isn't listed doesn't compile.

#pragma once
#include_next <GL/glcorearb.h>

#define PC_GL_FUNCTIONS(X)                                                                         \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                                                     \
    X(PFNGLATTACHSHADERPROC, glAttachShader)                                                       \
    X(PFNGLBINDBUFFERPROC, glBindBuffer)                                                           \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                                                 \
    X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer)                                               \
    X(PFNGLBINDTEXTUREPROC, glBindTexture)                                                         \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)                                                 \
    X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate)                                             \
    X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer)                                                 \
    X(PFNGLBUFFERDATAPROC, glBufferData)                                                           \
    X(PFNGLBUFFERSUBDATAPROC, glBufferSubData)                                                     \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)                                   \
    X(PFNGLCLEARPROC, glClear)                                                                     \
    X(PFNGLCLEARCOLORPROC, glClearColor)                                                           \
    X(PFNGLCOMPILESHADERPROC, glCompileShader)                                                     \
    X(PFNGLCOPYIMAGESUBDATAPROC, glCopyImageSubData)                                               \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                                                     \
    X(PFNGLCREATESHADERPROC, glCreateShader)                                                       \
    X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers)                                                     \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                                           \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram)                                                     \
    X(PFNGLDELETERENDERBUFFERSPROC, glDeleteRenderbuffers)                                         \
    X(PFNGLDELETESHADERPROC, glDeleteShader)                                                       \
    X(PFNGLDELETETEXTURESPROC, glDeleteTextures)                                                   \
    X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays)                                           \
    X(PFNGLDISABLEPROC, glDisable)                                                                 \
    X(PFNGLDRAWARRAYSPROC, glDrawArrays)                                                           \
    X(PFNGLDRAWARRAYSINSTANCEDBASEINSTANCEPROC, glDrawArraysInstancedBaseInstance)                 \
    X(PFNGLENABLEPROC, glEnable)                                                                   \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)                                 \
    X(PFNGLFINISHPROC, glFinish)                                                                   \
    X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer)                                 \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)                                       \
    X(PFNGLGENBUFFERSPROC, glGenBuffers)                                                           \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                                                 \
    X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers)                                               \
    X(PFNGLGENTEXTURESPROC, glGenTextures)                                                         \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays)                                                 \
    X(PFNGLGETINTEGERVPROC, glGetIntegerv)                                                         \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                                             \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                                       \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                                               \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                                         \
    X(PFNGLGETSTRINGPROC, glGetString)                                                             \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                                         \
    X(PFNGLPIXELSTOREIPROC, glPixelStorei)                                                         \
    X(PFNGLREADPIXELSPROC, glReadPixels)                                                           \
    X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, glRenderbufferStorageMultisample)                   \
    X(PFNGLSCISSORPROC, glScissor)                                                                 \
    X(PFNGLSHADERSOURCEPROC, glShaderSource)                                                       \
    X(PFNGLTEXBUFFERPROC, glTexBuffer)                                                             \
    X(PFNGLTEXIMAGE2DPROC, glTexImage2D)                                                           \
    X(PFNGLTEXPARAMETERIPROC, glTexParameteri)                                                     \
    X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D)                                                     \
    X(PFNGLUNIFORM1FPROC, glUniform1f)                                                             \
    X(PFNGLUNIFORM1IPROC, glUniform1i)                                                             \
    X(PFNGLUNIFORM1IVPROC, glUniform1iv)                                                           \
    X(PFNGLUNIFORM2FPROC, glUniform2f)                                                             \
    X(PFNGLUNIFORM2IPROC, glUniform2i)                                                             \
    X(PFNGLUNIFORM4FPROC, glUniform4f)                                                             \
    X(PFNGLUNIFORM4FVPROC, glUniform4fv)                                                           \
    X(PFNGLUSEPROGRAMPROC, glUseProgram)                                                           \
    X(PFNGLVERTEXATTRIBDIVISORPROC, glVertexAttribDivisor)                                         \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                                         \
    X(PFNGLVIEWPORTPROC, glViewport)

#define PC_GL_DECLARE(type, name) extern type pc_##name;
PC_GL_FUNCTIONS(PC_GL_DECLARE)
#undef PC_GL_DECLARE

#define glActiveTexture pc_glActiveTexture
#define glAttachShader pc_glAttachShader
#define glBindBuffer pc_glBindBuffer
#define glBindFramebuffer pc_glBindFramebuffer
#define glBindRenderbuffer pc_glBindRenderbuffer
#define glBindTexture pc_glBindTexture
#define glBindVertexArray pc_glBindVertexArray
#define glBlendFuncSeparate pc_glBlendFuncSeparate
#define glBlitFramebuffer pc_glBlitFramebuffer
#define glBufferData pc_glBufferData
#define glBufferSubData pc_glBufferSubData
#define glCheckFramebufferStatus pc_glCheckFramebufferStatus
#define glClear pc_glClear
#define glClearColor pc_glClearColor
#define glCompileShader pc_glCompileShader
#define glCopyImageSubData pc_glCopyImageSubData
#define glCreateProgram pc_glCreateProgram
#define glCreateShader pc_glCreateShader
#define glDeleteBuffers pc_glDeleteBuffers
#define glDeleteFramebuffers pc_glDeleteFramebuffers
#define glDeleteProgram pc_glDeleteProgram
#define glDeleteRenderbuffers pc_glDeleteRenderbuffers
#define glDeleteShader pc_glDeleteShader
#define glDeleteTextures pc_glDeleteTextures
#define glDeleteVertexArrays pc_glDeleteVertexArrays
#define glDisable pc_glDisable
#define glDrawArrays pc_glDrawArrays
#define glDrawArraysInstancedBaseInstance pc_glDrawArraysInstancedBaseInstance
#define glEnable pc_glEnable
#define glEnableVertexAttribArray pc_glEnableVertexAttribArray
#define glFinish pc_glFinish
#define glFramebufferRenderbuffer pc_glFramebufferRenderbuffer
#define glFramebufferTexture2D pc_glFramebufferTexture2D
#define glGenBuffers pc_glGenBuffers
#define glGenFramebuffers pc_glGenFramebuffers
#define glGenRenderbuffers pc_glGenRenderbuffers
#define glGenTextures pc_glGenTextures
#define glGenVertexArrays pc_glGenVertexArrays
#define glGetIntegerv pc_glGetIntegerv
#define glGetProgramInfoLog pc_glGetProgramInfoLog
#define glGetProgramiv pc_glGetProgramiv
#define glGetShaderInfoLog pc_glGetShaderInfoLog
#define glGetShaderiv pc_glGetShaderiv
#define glGetString pc_glGetString
#define glLinkProgram pc_glLinkProgram
#define glPixelStorei pc_glPixelStorei
#define glReadPixels pc_glReadPixels
#define glRenderbufferStorageMultisample pc_glRenderbufferStorageMultisample
#define glScissor pc_glScissor
#define glShaderSource pc_glShaderSource
#define glTexBuffer pc_glTexBuffer
#define glTexImage2D pc_glTexImage2D
#define glTexParameteri pc_glTexParameteri
#define glTexSubImage2D pc_glTexSubImage2D
#define glUniform1f pc_glUniform1f
#define glUniform1i pc_glUniform1i
#define glUniform1iv pc_glUniform1iv
#define glUniform2f pc_glUniform2f
#define glUniform2i pc_glUniform2i
#define glUniform4f pc_glUniform4f
#define glUniform4fv pc_glUniform4fv
#define glUseProgram pc_glUseProgram
#define glVertexAttribDivisor pc_glVertexAttribDivisor
#define glVertexAttribPointer pc_glVertexAttribPointer
#define glViewport pc_glViewport
