/* gl_count.h - GL call counter for profiling (dev only).
 *
 * Compiled in only with -DGE_GLCOUNT=1 (EXTRA_CFLAGS for build-pi.sh, or
 * -DGE_GLCOUNT=1 in the x86 cmake flags). Included by gfx_opengl.cpp right
 * after glad.h: every listed gl* call site becomes `(count++, glad_gl*(...))`.
 * gfx_opengl_end_frame() prints one "[GLC]" line every GE_GLCOUNT frames
 * (default 120) with per-frame averages. Release builds are unchanged. */
#ifndef GL_COUNT_H
#define GL_COUNT_H
#ifdef GE_GLCOUNT

#define GLC_LIST(X) \
    X(DrawArrays) X(BufferData) X(TexImage2D) X(TexParameteri) X(TexParameterf) X(BindTexture) \
    X(ActiveTexture) X(UseProgram) X(Uniform1i) X(Uniform1f) X(Uniform2f) X(Enable) X(Disable) \
    X(DepthFunc) X(DepthMask) X(PolygonOffset) X(BlendFunc) X(Viewport) X(Scissor) \
    X(VertexAttribPointer) X(EnableVertexAttribArray) X(DisableVertexAttribArray) \
    X(BindBuffer) X(BindVertexArray) X(BindFramebuffer) X(BindRenderbuffer) X(Clear) X(ClearColor) \
    X(Flush) X(Finish) X(ReadPixels) X(GetIntegerv) X(GetFloatv) X(GetError) X(IsEnabled) \
    X(GetTexParameteriv) X(PixelStorei) X(BlitFramebuffer) X(CompileShader) X(LinkProgram) \
    X(GenTextures) X(DeleteTextures) X(GenerateMipmap) X(DepthRangef) X(GetUniformLocation) \
    X(GetAttribLocation)

enum {
#define X(n) GLC_##n,
    GLC_LIST(X)
#undef X
    GLC_COUNT
};
static unsigned long long ge_glc_n[GLC_COUNT];
static unsigned long long ge_glc_buf_bytes, ge_glc_tex_bytes;

#define GLC_BUMP(n) (ge_glc_n[GLC_##n]++)
/* function-like wrappers; glGenerateMipmap/glDepthRangef are tested for NULL
 * elsewhere, so those two are bumped by hand at their call sites instead. */

#undef glDrawArrays
#define glDrawArrays(...) (GLC_BUMP(DrawArrays), glad_glDrawArrays(__VA_ARGS__))
#undef glBufferData
#define glBufferData(t, sz, ...) (GLC_BUMP(BufferData), ge_glc_buf_bytes += (unsigned long long)(sz), glad_glBufferData(t, sz, __VA_ARGS__))
#undef glTexImage2D
#define glTexImage2D(a, b, c, w, h, ...) (GLC_BUMP(TexImage2D), ge_glc_tex_bytes += 4ull * (unsigned)(w) * (unsigned)(h), glad_glTexImage2D(a, b, c, w, h, __VA_ARGS__))
#undef glTexParameteri
#define glTexParameteri(...) (GLC_BUMP(TexParameteri), glad_glTexParameteri(__VA_ARGS__))
#undef glTexParameterf
#define glTexParameterf(...) (GLC_BUMP(TexParameterf), glad_glTexParameterf(__VA_ARGS__))
#undef glBindTexture
#define glBindTexture(...) (GLC_BUMP(BindTexture), glad_glBindTexture(__VA_ARGS__))
#undef glActiveTexture
#define glActiveTexture(...) (GLC_BUMP(ActiveTexture), glad_glActiveTexture(__VA_ARGS__))
#undef glUseProgram
#define glUseProgram(...) (GLC_BUMP(UseProgram), glad_glUseProgram(__VA_ARGS__))
#undef glUniform1i
#define glUniform1i(...) (GLC_BUMP(Uniform1i), glad_glUniform1i(__VA_ARGS__))
#undef glUniform1f
#define glUniform1f(...) (GLC_BUMP(Uniform1f), glad_glUniform1f(__VA_ARGS__))
#undef glUniform2f
#define glUniform2f(...) (GLC_BUMP(Uniform2f), glad_glUniform2f(__VA_ARGS__))
#undef glEnable
#define glEnable(...) (GLC_BUMP(Enable), glad_glEnable(__VA_ARGS__))
#undef glDisable
#define glDisable(...) (GLC_BUMP(Disable), glad_glDisable(__VA_ARGS__))
#undef glDepthFunc
#define glDepthFunc(...) (GLC_BUMP(DepthFunc), glad_glDepthFunc(__VA_ARGS__))
#undef glDepthMask
#define glDepthMask(...) (GLC_BUMP(DepthMask), glad_glDepthMask(__VA_ARGS__))
#undef glPolygonOffset
#define glPolygonOffset(...) (GLC_BUMP(PolygonOffset), glad_glPolygonOffset(__VA_ARGS__))
#undef glBlendFunc
#define glBlendFunc(...) (GLC_BUMP(BlendFunc), glad_glBlendFunc(__VA_ARGS__))
#undef glViewport
#define glViewport(...) (GLC_BUMP(Viewport), glad_glViewport(__VA_ARGS__))
#undef glScissor
#define glScissor(...) (GLC_BUMP(Scissor), glad_glScissor(__VA_ARGS__))
#undef glVertexAttribPointer
#define glVertexAttribPointer(...) (GLC_BUMP(VertexAttribPointer), glad_glVertexAttribPointer(__VA_ARGS__))
#undef glEnableVertexAttribArray
#define glEnableVertexAttribArray(...) (GLC_BUMP(EnableVertexAttribArray), glad_glEnableVertexAttribArray(__VA_ARGS__))
#undef glDisableVertexAttribArray
#define glDisableVertexAttribArray(...) (GLC_BUMP(DisableVertexAttribArray), glad_glDisableVertexAttribArray(__VA_ARGS__))
#undef glBindBuffer
#define glBindBuffer(...) (GLC_BUMP(BindBuffer), glad_glBindBuffer(__VA_ARGS__))
#undef glBindVertexArray
#define glBindVertexArray(...) (GLC_BUMP(BindVertexArray), glad_glBindVertexArray(__VA_ARGS__))
#undef glBindFramebuffer
#define glBindFramebuffer(...) (GLC_BUMP(BindFramebuffer), glad_glBindFramebuffer(__VA_ARGS__))
#undef glBindRenderbuffer
#define glBindRenderbuffer(...) (GLC_BUMP(BindRenderbuffer), glad_glBindRenderbuffer(__VA_ARGS__))
#undef glClear
#define glClear(...) (GLC_BUMP(Clear), glad_glClear(__VA_ARGS__))
#undef glClearColor
#define glClearColor(...) (GLC_BUMP(ClearColor), glad_glClearColor(__VA_ARGS__))
#undef glFlush
#define glFlush(...) (GLC_BUMP(Flush), glad_glFlush(__VA_ARGS__))
#undef glFinish
#define glFinish(...) (GLC_BUMP(Finish), glad_glFinish(__VA_ARGS__))
#undef glReadPixels
#define glReadPixels(...) (GLC_BUMP(ReadPixels), glad_glReadPixels(__VA_ARGS__))
#undef glGetIntegerv
#define glGetIntegerv(...) (GLC_BUMP(GetIntegerv), glad_glGetIntegerv(__VA_ARGS__))
#undef glGetFloatv
#define glGetFloatv(...) (GLC_BUMP(GetFloatv), glad_glGetFloatv(__VA_ARGS__))
#undef glGetError
#define glGetError(...) (GLC_BUMP(GetError), glad_glGetError(__VA_ARGS__))
#undef glIsEnabled
#define glIsEnabled(...) (GLC_BUMP(IsEnabled), glad_glIsEnabled(__VA_ARGS__))
#undef glGetTexParameteriv
#define glGetTexParameteriv(...) (GLC_BUMP(GetTexParameteriv), glad_glGetTexParameteriv(__VA_ARGS__))
#undef glPixelStorei
#define glPixelStorei(...) (GLC_BUMP(PixelStorei), glad_glPixelStorei(__VA_ARGS__))
#undef glBlitFramebuffer
#define glBlitFramebuffer(...) (GLC_BUMP(BlitFramebuffer), glad_glBlitFramebuffer(__VA_ARGS__))
#undef glCompileShader
#define glCompileShader(...) (GLC_BUMP(CompileShader), glad_glCompileShader(__VA_ARGS__))
#undef glLinkProgram
#define glLinkProgram(...) (GLC_BUMP(LinkProgram), glad_glLinkProgram(__VA_ARGS__))
#undef glGenTextures
#define glGenTextures(...) (GLC_BUMP(GenTextures), glad_glGenTextures(__VA_ARGS__))
#undef glDeleteTextures
#define glDeleteTextures(...) (GLC_BUMP(DeleteTextures), glad_glDeleteTextures(__VA_ARGS__))
#undef glGetUniformLocation
#define glGetUniformLocation(...) (GLC_BUMP(GetUniformLocation), glad_glGetUniformLocation(__VA_ARGS__))
#undef glGetAttribLocation
#define glGetAttribLocation(...) (GLC_BUMP(GetAttribLocation), glad_glGetAttribLocation(__VA_ARGS__))

#else
#define GLC_BUMP(n) ((void)0)
#endif /* GE_GLCOUNT */
#endif
