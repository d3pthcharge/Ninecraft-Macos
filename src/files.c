/* Guest stdio / POSIX file access. A guest FILE* is a 4-byte guest cell holding an index into a host table. */
#include "emu.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

char files_asset_dir[1024];
static FILE *tab[256];
static gaddr cell[256];
static DIR *dirs[32];
static gaddr dirent_buf[32];
gaddr imports_sF(void);

FILE *files_stream(gaddr f) {
    gaddr sf = imports_sF();
    if (sf && f >= sf && f < sf + 3 * 84) return f == sf ? stdin : f == sf + 84 ? stdout : stderr;
    for (int i = 1; i < 256; i++) if (cell[i] == f && tab[i]) return tab[i];
    return NULL;
}

#define S(a) ((const char *)g2h(a))
static uint64_t i_fopen(uint32_t *a) {
    FILE *f = fopen(S(a[0]), S(a[1]));
    if (!f && S(a[0])[0] != '/') { char p[2048]; snprintf(p, sizeof p, "%s/%s", files_asset_dir, S(a[0])); f = fopen(p, S(a[1])); }
    if (getenv("NC_TRACE")) fprintf(stderr, "[file] fopen %s %s -> %s\n", S(a[0]), S(a[1]), f ? "ok" : "fail");
    if (!f) return 0;
    for (int i = 1; i < 256; i++) if (!tab[i]) {
        tab[i] = f;
        if (!cell[i]) cell[i] = emu_stub_alloc_data(4);
        return cell[i];
    }
    fclose(f); return 0;
}
static uint64_t i_fclose(uint32_t *a) { for (int i = 1; i < 256; i++) if (cell[i] == a[0] && tab[i]) { fclose(tab[i]); tab[i] = NULL; return 0; } return (uint32_t)-1; }
#define STREAM(n) FILE *f = files_stream(a[n]); if (!f) return (uint32_t)-1;
static uint64_t i_fread(uint32_t *a)  { FILE *f = files_stream(a[3]); return f ? fread(g2h(a[0]), a[1], a[2], f) : 0; }
static uint64_t i_fwrite(uint32_t *a) { FILE *f = files_stream(a[3]); return f ? fwrite(g2h(a[0]), a[1], a[2], f) : 0; }
static uint64_t i_fseek(uint32_t *a)  { STREAM(0) return (uint32_t)fseek(f, (int32_t)a[1], (int)a[2]); }
static uint64_t i_ftell(uint32_t *a)  { STREAM(0) return (uint32_t)ftell(f); }
static uint64_t i_fflush(uint32_t *a) { FILE *f = files_stream(a[0]); fflush(f); return 0; }
static uint64_t i_fputs(uint32_t *a)  { STREAM(1) return (uint32_t)fputs(S(a[0]), f); }
static uint64_t i_getc(uint32_t *a)   { STREAM(0) return (uint32_t)getc(f); }
static uint64_t i_ungetc(uint32_t *a) { STREAM(1) return (uint32_t)ungetc((int)a[0], f); }
static uint64_t i_putc(uint32_t *a)   { STREAM(1) return (uint32_t)putc((int)a[0], f); }
static uint64_t i_setvbuf(uint32_t *a) { (void)a; return 0; }
static uint64_t i_fgetpos(uint32_t *a) { STREAM(0) *(int32_t *)g2h(a[1]) = (int32_t)ftell(f); return 0; }
static uint64_t i_fsetpos(uint32_t *a) { STREAM(0) return (uint32_t)fseek(f, *(int32_t *)g2h(a[1]), SEEK_SET); }
static uint64_t i_remove(uint32_t *a) { return (uint32_t)remove(S(a[0])); }
static uint64_t i_rename(uint32_t *a) { return (uint32_t)rename(S(a[0]), S(a[1])); }
static uint64_t i_mkdir(uint32_t *a)  { return (uint32_t)mkdir(S(a[0]), 0755); }
static uint64_t i_access(uint32_t *a) { return (uint32_t)access(S(a[0]), F_OK); }
static uint64_t i_opendir(uint32_t *a) {
    DIR *d = opendir(S(a[0])); if (!d) return 0;
    for (int i = 0; i < 32; i++) if (!dirs[i]) { dirs[i] = d; return (uint32_t)i + 1; }
    closedir(d); return 0;
}
/* bionic struct dirent: u64 d_ino, s64 d_off, u16 reclen, u8 type, char name[256] (name at offset 19) */
static uint64_t i_readdir(uint32_t *a) {
    unsigned i = a[0] - 1; if (i >= 32 || !dirs[i]) return 0;
    struct dirent *e = readdir(dirs[i]); if (!e) return 0;
    if (!dirent_buf[i]) dirent_buf[i] = emu_stub_alloc_data(280);
    uint8_t *o = g2h(dirent_buf[i]); memset(o, 0, 280);
    o[18] = e->d_type; snprintf((char *)o + 19, 256, "%s", e->d_name);
    return dirent_buf[i];
}
static uint64_t i_closedir(uint32_t *a) { unsigned i = a[0] - 1; if (i < 32 && dirs[i]) { closedir(dirs[i]); dirs[i] = NULL; } return 0; }
static uint64_t i_fail(uint32_t *a) { (void)a; return (uint32_t)-1; }

#define I(n) { #n, i_##n, RET_INT }
const Imp file_imps[] = {
    I(fopen), I(fclose), I(fread), I(fwrite), I(fseek), I(ftell), I(fflush), I(fputs), I(getc), I(ungetc), I(putc),
    I(setvbuf), I(fgetpos), I(fsetpos), I(remove), I(rename), I(mkdir), I(access), I(opendir), I(readdir), I(closedir),
    {"fstat", i_fail, RET_INT}, {"open", i_fail, RET_INT}, {"mmap", i_fail, RET_INT}, {"socket", i_fail, RET_INT},
    { NULL, NULL, 0 }
};
