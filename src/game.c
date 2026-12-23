/* Drives Minecraft PE 0.6.1: builds the host AppPlatform, constructs NinecraftApp and runs frames.
   Object offsets follow MCPI-Revival/Ninecraft (include/ninecraft/minecraft.h, 0.6.1). */
#include "emu.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <SDL.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

#define APP_SIZE          0xe6c
#define APP_INTERNAL_PATH 0xdd8
#define APP_EXTERNAL_PATH 0xdf0
#define WIN_W 854
#define WIN_H 480

#define M(n) static uint64_t p_##n(uint32_t *a)
/* a[0] = this (or hidden result pointer for sret methods, then a[1] = this) */
M(nop)  { (void)a; return 0; }
M(one)  { (void)a; return 1; }
M(width)  { (void)a; return WIN_W; }
M(height) { (void)a; return WIN_H; }
M(ppmm)   { (void)a; float f = 6.0f; uint32_t u; memcpy(&u, &f, 4); return u; }

M(loadTexture) {                                   /* TextureData(this, const string &path, bool) */
    const char *res = gstr_get(a[2]);
    char path[2048];
    snprintf(path, sizeof path, "%s/%s", files_asset_dir, res);
    uint32_t *t = g2h(a[0]);
    int w = 0, h = 0;
    unsigned char *px = stbi_load(path, &w, &h, NULL, 4);
    if (!px) { snprintf(path, sizeof path, "%s/images/%s", files_asset_dir, res); px = stbi_load(path, &w, &h, NULL, 4); }
    if (!px) fprintf(stderr, "[game] missing texture %s\n", res);
    gaddr g = 0;
    if (px) { g = emu_malloc((size_t)w * h * 4); memcpy(g2h(g), px, (size_t)w * h * 4); stbi_image_free(px); }
    else { w = h = 0; }
    t[0] = w; t[1] = h; t[2] = g; t[3] = 0;
    t[4] = 1;                                      /* alpha = 1, keep_buffer_data = 0 */
    t[5] = 0;                                      /* texture_type: unsigned byte */
    t[6] = 0xffffffffu;
    return 0;
}
M(readAssetFile) {                                 /* {char *data; int size} (this, const string &) */
    char path[2048];
    snprintf(path, sizeof path, "%s/%s", files_asset_dir, gstr_get(a[2]));
    uint32_t *o = g2h(a[0]); o[0] = 0; o[1] = (uint32_t)-1;
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "[game] missing asset %s\n", path); return 0; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    gaddr g = emu_malloc((size_t)n + 1);
    size_t got = fread(g2h(g), 1, (size_t)n, f); fclose(f);
    ((char *)g2h(g))[got] = 0;
    o[0] = g; o[1] = (uint32_t)got;
    return 0;
}
/* Dialogs: the Linux Ninecraft asks with zenity; here the answers are defaults for now (NC_SEED, NC_GAMEMODE). */
static int dialog_id = -1, dialog_status = -1;
M(showDialog)      { dialog_id = (int)a[1]; dialog_status = -1; return 0; }
M(createUserInput) { (void)a; dialog_status = 1; return 0; }
M(inputStatus)     { (void)a; return (uint32_t)dialog_status; }
M(userInput) {                                     /* vector<string>(this) */
    uint32_t *v = g2h(a[0]); v[0] = v[1] = v[2] = 0;
    if (dialog_id == 1) {                          /* new world: name, seed, game mode */
        const char *val[3] = { "World", getenv("NC_SEED"), getenv("NC_GAMEMODE") };
        if (!val[1]) val[1] = "1234567890";
        if (!val[2]) val[2] = "creative";
        gaddr arr = emu_malloc(3 * 24);
        for (int i = 0; i < 3; i++) gstr_init(arr + i * 24, val[i], strlen(val[i]));
        v = g2h(a[0]); v[0] = arr; v[1] = v[2] = arr + 3 * 24;
    }
    dialog_id = -1;
    return 0;
}
M(emptyVector) { memset(g2h(a[0]), 0, 12); return 0; }
M(dateString)  { char b[64]; time_t t = a[2]; strftime(b, sizeof b, "%b %d %Y %H:%M", localtime(&t)); gstr_init(a[0], b, strlen(b)); return 0; }
M(platformVar) { gstr_init(a[0], "Linux", 5); return 0; }

static const struct { StubFn fn; int ret; const char *name; } vt[] = {
#define V(f, r) { p_##f, r, "AppPlatform::" #f }
    V(nop, 0), V(nop, 0),                          /* destructors */
    V(nop, 0),                                     /* saveScreenshot */
    V(loadTexture, RET_SRET),
    V(nop, 0), V(showDialog, 0), V(createUserInput, 0),   /* playSound, showDialog, createUserInput */
    V(inputStatus, 0),
    V(userInput, RET_SRET),
    V(dateString, RET_SRET),
    V(one, 0),                                     /* checkLicense */
    V(nop, 0), V(nop, 0),                          /* hasBuyButton..., uploadPlatformDependentData */
    V(readAssetFile, RET_SRET),
    V(nop, 0),                                     /* _tick */
    V(width, 0), V(height, 0), V(ppmm, RET_FLT),
    V(one, 0),                                     /* isNetworkEnabled */
    V(emptyVector, RET_SRET),                      /* getOptionStrings */
    V(nop, 0), V(nop, 0), V(nop, 0), V(nop, 0),    /* isPowerVR, getKeyFromKeyCode, buyGame, finish */
    V(nop, 0), V(nop, 0),                          /* isTouchscreen, vibrate */
    V(platformVar, RET_SRET),
    V(nop, 0), V(nop, 0), V(nop, 0), V(nop, 0),    /* keyboard methods */
};

static gaddr make_platform(void) {
    unsigned n = sizeof vt / sizeof vt[0];
    gaddr table = emu_stub_alloc_data(n * 4);
    for (unsigned i = 0; i < n; i++) ((uint32_t *)g2h(table))[i] = emu_register_stub(vt[i].name, vt[i].fn, vt[i].ret);
    gaddr obj = emu_stub_alloc_data(256);
    *(uint32_t *)g2h(obj) = table;
    return obj;
}

static gaddr need(GLib *lib, const char *name) {
    gaddr a = elf_sym(lib, name);
    if (!a) { fprintf(stderr, "missing symbol %s\n", name); exit(1); }
    return a;
}

int game_run(GLib *lib, const char *game_dir, const char *data_dir) {
    snprintf(files_asset_dir, sizeof files_asset_dir, "%s/assets", game_dir);
    if (gfx_init(WIN_W, WIN_H)) return 1;

    gaddr app = emu_malloc(APP_SIZE);
    memset(g2h(app), 0, APP_SIZE);
    fprintf(stderr, "[game] NinecraftApp()\n");
    emu_call(need(lib, "_ZN12NinecraftAppC2Ev"), 1, app);
    if (emu_fault) return 1;
    gstr_init(app + APP_INTERNAL_PATH, data_dir, strlen(data_dir));
    gstr_init(app + APP_EXTERNAL_PATH, data_dir, strlen(data_dir));
    *(uint32_t *)g2h(app + 0x14) = make_platform();
    fprintf(stderr, "[game] NinecraftApp::init()\n");
    emu_call(need(lib, "_ZN12NinecraftApp4initEv"), 1, app);
    if (emu_fault) return 1;
    *(uint8_t *)g2h(app + 4) = 1;                  /* is_inited */
    emu_call(need(lib, "_ZN9Minecraft7setSizeEii"), 3, app, WIN_W, WIN_H);

    gaddr update = need(lib, "_ZN12NinecraftApp6updateEv");
    gaddr mouse = need(lib, "_ZN5Mouse4feedEccssss");
    const char *shot = getenv("NC_SHOT");
    int max_frames = getenv("NC_FRAMES") ? atoi(getenv("NC_FRAMES")) : 0;
    Uint32 t0 = SDL_GetTicks();
    for (int frame = 1; ; frame++) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) return 0;
            if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) {
                int b = e.button.button == SDL_BUTTON_RIGHT ? 2 : 1;
                emu_call(mouse, 6, b, e.type == SDL_MOUSEBUTTONDOWN, e.button.x, e.button.y, 0, 0);
            } else if (e.type == SDL_MOUSEMOTION) {
                emu_call(mouse, 6, 0, 0, e.motion.x, e.motion.y, e.motion.xrel, e.motion.yrel);
            }
        }
        /* test aid: NC_CLICKS="frame:x:y,..." presses at `frame` and releases two frames later */
        for (const char *c = getenv("NC_CLICKS"); c && *c; ) {
            int f, x, y;
            if (sscanf(c, "%d:%d:%d", &f, &x, &y) == 3 && (frame == f || frame == f + 2))
                emu_call(mouse, 6, 1, frame == f, x, y, 0, 0);
            c = strchr(c, ','); if (c) c++;
        }
        Uint32 u0 = SDL_GetTicks();
        emu_call(update, 1, app);
        Uint32 u1 = SDL_GetTicks();
        threads_run();
        static Uint32 main_ms, thread_ms, last; static int last_frame;
        main_ms += u1 - u0; thread_ms += SDL_GetTicks() - u1;
        if (getenv("NC_STATS") && SDL_GetTicks() - last > 10000) {
            fprintf(stderr, "[stats] frame %d (+%d) main %u ms, threads %u ms\n", frame, frame - last_frame, main_ms, thread_ms);
            fprintf(stderr, "[stats] main lock wait %u ms\n", (unsigned)(thread_main_wait_us / 1000)); thread_main_wait_us = 0;
            emu_dump_calls();
            if (shot) gfx_screenshot(shot);
            last = SDL_GetTicks(); last_frame = frame; main_ms = thread_ms = 0;
        }
        if (emu_fault) { fprintf(stderr, "[game] fault in frame %d\n", frame); return 1; }
        if (max_frames && frame >= max_frames) {
            if (shot) gfx_screenshot(shot);
            fprintf(stderr, "[game] %d frames in %u ms\n", frame, SDL_GetTicks() - t0);
            return 0;
        }
        gfx_swap();
    }
}
