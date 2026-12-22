/* OpenGL ES 1.x and EGL imports mapped onto SDL2 + a legacy (compatibility) desktop OpenGL context. */
#include "emu.h"
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif

void *gfx_window;
static GLuint array_buffer;          /* bound GL_ARRAY_BUFFER: pointers are then offsets */

int gfx_init(int w, int h) {
    if (SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return -1; }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    gfx_window = SDL_CreateWindow("Ninecraft (emulated)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, SDL_WINDOW_OPENGL);
    if (!gfx_window || !SDL_GL_CreateContext(gfx_window)) { fprintf(stderr, "window/GL: %s\n", SDL_GetError()); return -1; }
    SDL_GL_SetSwapInterval(0);
    return 0;
}
void gfx_swap(void) { SDL_GL_SwapWindow(gfx_window); }

int gfx_screenshot(const char *path) {
    int w, h; SDL_GL_GetDrawableSize(gfx_window, &w, &h);
    unsigned char *px = malloc((size_t)w * h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px);
    FILE *f = fopen(path, "wb"); if (!f) { free(px); return -1; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = h - 1; y >= 0; y--) fwrite(px + (size_t)y * w * 3, 3, w, f);
    fclose(f); free(px); return 0;
}

static inline float F(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }
static const void *P(uint32_t a) { return a ? g2h(a) : NULL; }
static const void *VP(uint32_t a) { return array_buffer ? (const void *)(uintptr_t)a : P(a); }

#define G(name, ...) static uint64_t i_##name(uint32_t *a) { (void)a; name(__VA_ARGS__); return 0; }
G(glViewport, a[0], a[1], a[2], a[3])
G(glScissor, a[0], a[1], a[2], a[3])
G(glEnable, a[0]) G(glDisable, a[0]) G(glDepthFunc, a[0]) G(glCullFace, a[0]) G(glHint, a[0], a[1])
G(glShadeModel, a[0]) G(glBlendFunc, a[0], a[1]) G(glDepthMask, a[0]) G(glColorMask, a[0], a[1], a[2], a[3])
G(glAlphaFunc, a[0], F(a[1]))
G(glColor4f, F(a[0]), F(a[1]), F(a[2]), F(a[3]))
G(glClearColor, F(a[0]), F(a[1]), F(a[2]), F(a[3]))
G(glClear, a[0])
G(glPushMatrix) G(glPopMatrix) G(glLoadIdentity)
G(glMatrixMode, a[0])
G(glScalef, F(a[0]), F(a[1]), F(a[2]))
G(glTranslatef, F(a[0]), F(a[1]), F(a[2]))
G(glRotatef, F(a[0]), F(a[1]), F(a[2]), F(a[3]))
G(glNormal3f, F(a[0]), F(a[1]), F(a[2]))
G(glPolygonOffset, F(a[0]), F(a[1]))
G(glLineWidth, F(a[0]))
G(glFogf, a[0], F(a[1]))
G(glFogfv, a[0], P(a[1]))
G(glMultMatrixf, P(a[0]))
G(glGetFloatv, a[0], g2h(a[1]))
G(glBindTexture, a[0], a[1])
G(glTexParameteri, a[0], a[1], a[2])
G(glEnableClientState, a[0]) G(glDisableClientState, a[0])
G(glVertexPointer, a[0], a[1], a[2], VP(a[3]))
G(glTexCoordPointer, a[0], a[1], a[2], VP(a[3]))
G(glColorPointer, a[0], a[1], a[2], VP(a[3]))
G(glDrawArrays, a[0], a[1], a[2])
G(glBufferData, a[0], (GLsizeiptr)a[1], P(a[2]), a[3])
G(glTexImage2D, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], P(a[8]))
G(glTexSubImage2D, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], P(a[8]))
G(glReadPixels, a[0], a[1], a[2], a[3], a[4], a[5], g2h(a[6]))
G(glGenTextures, a[0], g2h(a[1]))
G(glDeleteTextures, a[0], P(a[1]))
G(glDeleteBuffers, a[0], P(a[1]))
static uint64_t i_glBindBuffer(uint32_t *a) { if (a[0] == GL_ARRAY_BUFFER) array_buffer = a[1]; glBindBuffer(a[0], a[1]); return 0; }
static uint64_t i_glDepthRangef(uint32_t *a) { glDepthRange(F(a[0]), F(a[1])); return 0; }
static uint64_t i_glOrthof(uint32_t *a) { glOrtho(F(a[0]), F(a[1]), F(a[2]), F(a[3]), F(a[4]), F(a[5])); return 0; }
static uint64_t i_glFogx(uint32_t *a) { glFogi(a[0], (GLint)a[1]); return 0; }
static uint64_t i_glGetString(uint32_t *a) {
    static gaddr s; if (!s) s = emu_strdup_guest("OpenGL ES-CM 1.1");
    (void)a; return s;
}
static uint64_t i_true(uint32_t *a) { (void)a; return 1; }
static uint64_t i_swap(uint32_t *a) { (void)a; return 1; }   /* the host loop swaps */

#define I(n) { #n, i_##n, RET_INT }
const Imp gfx_imps[] = {
    I(glViewport), I(glScissor), I(glEnable), I(glDisable), I(glDepthFunc), I(glCullFace), I(glHint), I(glShadeModel),
    I(glBlendFunc), I(glDepthMask), I(glColorMask), I(glAlphaFunc), I(glColor4f), I(glClearColor), I(glClear),
    I(glPushMatrix), I(glPopMatrix), I(glLoadIdentity), I(glMatrixMode), I(glScalef), I(glTranslatef), I(glRotatef),
    I(glNormal3f), I(glPolygonOffset), I(glLineWidth), I(glFogf), I(glFogfv), I(glFogx), I(glMultMatrixf), I(glGetFloatv),
    I(glBindTexture), I(glTexParameteri), I(glEnableClientState), I(glDisableClientState), I(glVertexPointer),
    I(glTexCoordPointer), I(glColorPointer), I(glDrawArrays), I(glBufferData), I(glBindBuffer), I(glTexImage2D),
    I(glTexSubImage2D), I(glReadPixels), I(glGenTextures), I(glDeleteTextures), I(glDeleteBuffers), I(glDepthRangef),
    I(glOrthof), I(glGetString),
    {"eglGetDisplay", i_true, RET_INT}, {"eglGetCurrentDisplay", i_true, RET_INT}, {"eglSwapInterval", i_true, RET_INT},
    {"eglSwapBuffers", i_swap, RET_INT}, {"eglQuerySurface", i_true, RET_INT},
    { NULL, NULL, 0 }
};
