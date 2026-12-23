/* Minimal ELF32 (i386) shared-object loader for the guest address space. */
#include "emu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PT_LOAD 1
#define PT_DYNAMIC 2
#define DT_NULL 0
#define DT_HASH 4
#define DT_STRTAB 5
#define DT_SYMTAB 6
#define DT_REL 17
#define DT_RELSZ 18
#define DT_JMPREL 23
#define DT_PLTRELSZ 2
#define DT_INIT_ARRAY 25
#define DT_INIT_ARRAYSZ 27
#define R_386_32 1
#define R_386_GLOB_DAT 6
#define R_386_JUMP_SLOT 7
#define R_386_RELATIVE 8

typedef struct { uint8_t ident[16]; uint16_t type, machine; uint32_t version, entry, phoff, shoff, flags;
                 uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; } Ehdr;
typedef struct { uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align; } Phdr;
typedef struct { uint32_t name, value, size; uint8_t info, other; uint16_t shndx; } Sym;
typedef struct { uint32_t offset, info; } Rel;

struct GLib {
    gaddr base;
    Sym *symtab; const char *strtab; uint32_t nsyms;
    Rel *rel; uint32_t nrel, nplt; Rel *jmprel;
    gaddr init_array; uint32_t ninit;
    uint32_t span;
};

gaddr elf_base(GLib *l) { return l->base; }

static int apply(GLib *l, Rel *r, uint32_t n, const char *kind) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t type = r[i].info & 0xff, si = r[i].info >> 8;
        uint32_t *where = g2h(l->base + r[i].offset);
        if (!where) { fprintf(stderr, "bad reloc offset 0x%x\n", r[i].offset); return -1; }
        if (type == R_386_RELATIVE) { *where += l->base; continue; }
        if (type != R_386_32 && type != R_386_GLOB_DAT && type != R_386_JUMP_SLOT) {
            fprintf(stderr, "unsupported %s relocation type %u\n", kind, type); return -1;
        }
        Sym *s = &l->symtab[si];
        const char *name = l->strtab + s->name;
        uint32_t S;
        if (s->shndx != 0) S = l->base + s->value;
        else S = imports_resolve(name, type == R_386_GLOB_DAT);
        *where = (type == R_386_32) ? S + *where : S;
    }
    return 0;
}

GLib *elf_load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)len);
    if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) { fprintf(stderr, "read failed\n"); fclose(f); return NULL; }
    fclose(f);
    Ehdr *eh = (Ehdr *)buf;
    if (memcmp(eh->ident, "\177ELF", 4) || eh->ident[4] != 1 || eh->machine != 3 || eh->type != 3) {
        fprintf(stderr, "not an i386 ELF shared object\n"); return NULL;
    }
    GLib *l = calloc(1, sizeof *l);
    l->base = G_IMAGE_BASE;
    Phdr *ph = (Phdr *)(buf + eh->phoff);
    uint32_t dyn_vaddr = 0, maxv = 0;
    for (int i = 0; i < eh->phnum; i++) {
        if (ph[i].type == PT_DYNAMIC) dyn_vaddr = ph[i].vaddr;
        if (ph[i].type != PT_LOAD) continue;
        uint32_t end = ph[i].vaddr + ph[i].memsz;
        if (end > maxv) maxv = end;
        if (end > G_IMAGE_SIZE) { fprintf(stderr, "image too large for guest region\n"); return NULL; }
        memcpy(g2h(l->base + ph[i].vaddr), buf + ph[i].offset, ph[i].filesz);   /* rest is zero from mmap */
    }
    l->span = maxv;
    /* Data must not be executable: Unicorn takes its slow write path on executable pages. */
    for (int i = 0; i < eh->phnum; i++) {
        if (ph[i].type != PT_LOAD || (ph[i].flags & 1)) continue;               /* skip code */
        uint32_t lo = (ph[i].vaddr + 0xfff) & ~0xfffu, hi = (ph[i].vaddr + ph[i].memsz + 0xfff) & ~0xfffu;
        if (hi > lo) uc_mem_protect(g_uc, l->base + lo, hi - lo, UC_PROT_READ | UC_PROT_WRITE);
    }
    free(buf);
    uint32_t *d = g2h(l->base + dyn_vaddr);
    uint32_t hash = 0, strtab = 0, symtab = 0, rel = 0, relsz = 0, jmprel = 0, pltrelsz = 0;
    for (; d[0] != DT_NULL; d += 2) {
        switch (d[0]) {
        case DT_HASH: hash = d[1]; break;
        case DT_STRTAB: strtab = d[1]; break;
        case DT_SYMTAB: symtab = d[1]; break;
        case DT_REL: rel = d[1]; break;
        case DT_RELSZ: relsz = d[1]; break;
        case DT_JMPREL: jmprel = d[1]; break;
        case DT_PLTRELSZ: pltrelsz = d[1]; break;
        case DT_INIT_ARRAY: l->init_array = l->base + d[1]; break;
        case DT_INIT_ARRAYSZ: l->ninit = d[1] / 4; break;
        }
    }
    l->nsyms = hash ? ((uint32_t *)g2h(l->base + hash))[1] : 0;     /* nchain == symbol count */
    l->symtab = g2h(l->base + symtab);
    l->strtab = g2h(l->base + strtab);
    if (rel && apply(l, g2h(l->base + rel), relsz / 8, "REL")) return NULL;
    if (jmprel && apply(l, g2h(l->base + jmprel), pltrelsz / 8, "PLT")) return NULL;
    return l;
}

gaddr elf_sym(GLib *l, const char *name) {
    for (uint32_t i = 1; i < l->nsyms; i++)
        if (l->symtab[i].shndx && !strcmp(l->strtab + l->symtab[i].name, name)) return l->base + l->symtab[i].value;
    return 0;
}

int elf_run_init(GLib *l) {
    int ran = 0;
    for (uint32_t i = 0; i < l->ninit; i++) {
        uint32_t fn = ((uint32_t *)g2h(l->init_array))[i];
        if (fn == 0 || fn == 0xFFFFFFFFu) continue;
        emu_call(fn, 0);
        if (emu_fault) { fprintf(stderr, "constructor %u at 0x%08x faulted\n", i, fn); return -1; }
        ran++;
    }
    fprintf(stderr, "[emu] ran %d init_array constructors\n", ran);
    return 0;
}
