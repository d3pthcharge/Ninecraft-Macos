/* Silent OpenSL ES: enough object/interface plumbing for the game's sound engine to initialise. TODO: real output.
   An SL interface is a pointer to a pointer to a table of functions; a[0] is always `self`. */
#include "emu.h"
#include <string.h>

#define NSLOT 16
static gaddr obj_itf, engine_itf, other_itf;
static gaddr iid_engine;

static uint64_t ok(uint32_t *a) { (void)a; return 0; }
static uint64_t get_interface(uint32_t *a) {       /* (self, iid, out) */
    *(uint32_t *)g2h(a[2]) = (a[1] == iid_engine) ? engine_itf : other_itf;
    return 0;
}
static uint64_t create_object(uint32_t *a) {       /* (self, out, ...) */
    *(uint32_t *)g2h(a[1]) = obj_itf;
    return 0;
}
static gaddr make_itf(StubFn special1, int i1, StubFn special2, int i2) {
    gaddr table = emu_stub_alloc_data(NSLOT * 4), itf = emu_stub_alloc_data(4);
    for (int i = 0; i < NSLOT; i++) {
        StubFn f = (special1 && i == i1) ? special1 : (special2 && i == i2) ? special2 : ok;
        ((uint32_t *)g2h(table))[i] = emu_register_stub("SL method", f, RET_INT);
    }
    *(uint32_t *)g2h(itf) = table;
    return itf;
}
static uint64_t i_slCreateEngine(uint32_t *a) {    /* (out, ...) */
    if (!obj_itf) {
        obj_itf = make_itf(get_interface, 3, NULL, 0);              /* SLObjectItf::GetInterface */
        engine_itf = make_itf(create_object, 2, create_object, 7);  /* CreateAudioPlayer, CreateOutputMix */
        other_itf = make_itf(NULL, 0, NULL, 0);
        gaddr p = imports_resolve("SL_IID_ENGINE", 1);
        iid_engine = *(uint32_t *)g2h(p);
    }
    *(uint32_t *)g2h(a[0]) = obj_itf;
    return 0;
}
const Imp audio_imps[] = { { "slCreateEngine", i_slCreateEngine, RET_INT }, { NULL, NULL, 0 } };
