/* Milestone 1: load libminecraftpe.so into the emulator, run its constructors, query the game version. */
#include "emu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* STLport std::string (32-bit): 24 bytes = [16-byte static buf | _M_end_of_storage][_M_finish][_M_start_of_storage].
   Short strings (< 16 bytes) live in the static buffer and _M_start_of_storage points at the object itself. */
static gaddr make_string(const char *s) {
    size_t n = strlen(s);
    gaddr obj = emu_malloc(24);
    uint32_t *o = g2h(obj);
    memset(o, 0, 24);
    if (n < 16) {
        memcpy(o, s, n + 1);
        o[4] = obj + (uint32_t)n;
        o[5] = obj;
    } else {
        gaddr buf = emu_malloc(n + 1);
        memcpy(g2h(buf), s, n + 1);
        o[0] = buf + (uint32_t)n + 1;
        o[4] = buf + (uint32_t)n;
        o[5] = buf;
    }
    return obj;
}

/* Verify x87 float return plumbing: guest does push 0.5f; call sinf stub; fstp [esp]; pop eax; ret */
static int selftest_float(void) {
    gaddr stub = imports_resolve("sinf", 0);
    gaddr code = emu_stub_alloc_data(64);        /* the heap is not executable */
    uint8_t *c = g2h(code);
    int k = 0;
    c[k++] = 0x68; *(uint32_t *)(c + k) = 0x3F000000; k += 4;              /* push 0.5f */
    c[k++] = 0xE8; *(int32_t *)(c + k) = (int32_t)(stub - (code + k + 4)); k += 4;   /* call stub */
    c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x04;                           /* add esp,4 */
    c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x04;                           /* sub esp,4 */
    c[k++] = 0xD9; c[k++] = 0x1C; c[k++] = 0x24;                           /* fstp dword [esp] */
    c[k++] = 0x58;                                                          /* pop eax */
    c[k++] = 0xC3;                                                          /* ret */
    uint32_t r = emu_call(code, 0);
    float f; memcpy(&f, &r, 4);
    printf("selftest sinf(0.5) = %.6f (expected 0.479426)\n", f);
    return (f > 0.47942f && f < 0.47944f) ? 0 : 1;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    static char lib_path[1200], game_path[1200], data_path[1200];
    static char *launch[4];
    if (argc < 2 || !strncmp(argv[1], "-psn_", 5)) {          /* double-clicked app */
        if (launcher_prepare(lib_path, game_path, data_path, sizeof lib_path)) return 1;
        launch[0] = argv[0]; launch[1] = lib_path; launch[2] = game_path; launch[3] = data_path;
        argv = launch; argc = 4;
    }
    if (emu_init()) return 1;
    if (!strcmp(argv[1], "--selftest")) return selftest_float();
    GLib *lib = elf_load(argv[1]);
    if (!lib) return 1;
    printf("loaded at guest 0x%08x\n", elf_base(lib));
    if (elf_run_init(lib)) return 1;

    gaddr getver = elf_sym(lib, "_ZN6Common20getGameVersionStringERKSs");
    if (!getver) { fprintf(stderr, "getGameVersionString not found\n"); return 1; }
    gaddr in = make_string("v%d.%d.%d alpha");
    gaddr out = emu_malloc(24);
    memset(g2h(out), 0, 24);
    emu_call(getver, 2, out, in);                        /* i386 sret: hidden pointer first */
    if (emu_fault) return 1;
    gaddr chars = ((uint32_t *)g2h(out))[5];                 /* _M_start_of_storage */
    printf("game version string: %s\n", (const char *)g2h(chars));
    if (argc >= 4) return game_run(lib, argv[2], argv[3]);     /* <lib> <extracted apk dir> <data dir> */
    return 0;
}
