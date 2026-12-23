# Ninecraft for macOS: progress notes

Last updated: 2026-12-19

## Goal
Run Minecraft PE 0.6.1 (user-supplied x86 APK) on macOS (Intel and Apple Silicon) using Ninecraft's approach.

## Key finding
MCPI-Revival/Ninecraft supports only Linux and Windows. Its `ancmp` loader runs the game's 32-bit
`libminecraftpe.so` natively on the host CPU. macOS cannot run 32-bit code (and arm64 cannot run 32-bit ARM at all),
so it cannot be built as-is. A native port needs a CPU emulator.

## Chosen approach (user approved, "option 3")
Embed Unicorn (x86-32 mode). Load the i386 ELF into a 32-bit guest address space, relocate it,
resolve each import to a host-side stub, and run the game inside the emulator.

## Facts about the 0.6.1 x86 library (lib/x86/libminecraftpe.so)
- ELF32 i386 DYN, 9.6 MB, stripped, 10205 defined dynamic symbols, 259 undefined imports.
- Segments: R+X at vaddr 0 (size 0x3274a0); RW at 0x328be0 (filesz 0x615580, memsz 0x667f58).
- Relocations: 17622 R_386_RELATIVE, 251 R_386_JUMP_SLOT, 7 R_386_GLOB_DAT. No R_386_32, so no TLS/IRELATIVE.
- DT_NEEDED: liblog, libandroid, libEGL, libGLESv1_CM, libOpenSLES, libstdc++, libm, libc, libdl.
- INIT_ARRAY at 0x328d88 (716 bytes = 179 constructors). JNI_OnLoad at 0xb9b90.
- STL is statically linked (no operator new import). Exports `_ZN6Common20getGameVersionStringERKSs`.
- Imports include: bionic libc/pthread/stdio/socket, libm float funcs, EGL, GLES1 (about 70 gl* calls),
  AInput/ALooper/AConfiguration (NativeActivity), OpenSL ES, dl_iterate_phdr, __stack_chk_guard, __sF, _tolower_tab_.
- Return type of float libm imports (sinf, powf, ...) is in x87 st0 under cdecl, which needs special handling in stubs.

## Design of the prototype (implemented, milestone 1)
- Guest layout: stubs 0x0F000000, image 0x10000000, heap 0x20000000 (512 MB), stack top 0x80000000.
- Guest regions are backed by host mmap via uc_mem_map_ptr, so host stubs read guest memory directly (g2h()).
- Imports: each import gets a 16-byte slot in the stub region; a UC_HOOK_CODE over that range dispatches to a host
  function (StubFn: receives pointer to guest stack args), sets eax/edx, pops the return address.
- Float returns go onto the x87 stack via emu_push_fpu (Unicorn 2.1.4: FP0-7 are physical regs, char[10]; FPSW/FPTAG are uint16).
  Verified by `--selftest`.
- emu_call is re-entrant (stubs can call back into guest code, e.g. pthread_once). Re-entrancy is NOT yet tested.
- Heap: power-of-two size classes with free lists (single-threaded).

## Verified result (2026-12-19, Linux x86_64, Unicorn 2.1.4)
- `ninecraft_emu libminecraftpe.so` -> 177 constructors ran, getGameVersionString returned a string starting "v0.6.1".
- IMPORTANT: 0.6.1 uses STLport, not libstdc++. std::string is 24 bytes:
  [16-byte static buf | _M_end_of_storage][_M_finish][_M_start_of_storage]. See main.c make_string().
  Ninecraft's stl_notes.txt lists which versions use which STL.
- The i386 ABI passes `this` and sret pointers on the stack (cdecl style): sret first, then this/args.

## Progress on 2026-12-21 (milestone 2, Linux x86_64, software OpenGL under Xvfb)
- Title screen renders; "Start Game" -> "Select world" -> "Create new" all work with scripted clicks.
- World generation starts on a guest thread; screenshot after 300 frames (84 s) showed "Building terrain" past halfway.
  A 700-frame run was stopped by the user before it reported. NOT yet seen: the in-game 3D world.
- Test aids (env vars): NC_FRAMES=n (exit after n frames), NC_SHOT=file.ppm, NC_CLICKS="frame:x:y,...",
  NC_SEED, NC_GAMEMODE (creative/survival), NC_TRACE=1 (log fopen).
- Run: ninecraft_emu <libminecraftpe.so> <extracted apk dir (has assets/)> <data dir>

## Next steps, in order
1. Finish world generation and get a screenshot of the world. Measure speed: thread preemption happens only at
   import calls, and generation is slow. Consider running the thread without slicing, or longer slices.
2. Frame rate in-game (the main performance risk).
3. Keyboard input: no Keyboard::feed export; push into _ZN8Keyboard7_inputsE/_states like Ninecraft's
   src/input/keyboard.c. feedText is exported (_ZN8Keyboard8feedTextEc). Mouse grab: Minecraft::grabMouse/releaseMouse
   with SDL relative mouse mode. Esc/back handling.
4. Audio: src/audio.c is silent; implement buffer queue playback with SDL audio or OpenAL.
5. Networking: socket() fails on purpose, gethostname/gethostbyname unimplemented (LAN multiplayer off).
6. In-window world name/seed/game mode prompt instead of fixed defaults.
7. Verify build on macOS (never compiled there). Check SDL2 include path, OpenGL/gl.h, Retina scaling.
8. Package as .app.

## Threads (src/thread.c)
Cooperative: one uc instance, per-thread uc_context and 1 MB stack. Threads run from threads_run() after each frame,
or nested while the main thread waits on a mutex/cond/join/usleep. Preemption only at import calls (8 ms slice).
Mutexes are treated as recursive. A guest loop with no import calls cannot be preempted.

## Files
src/emu.[ch] (memory, stubs, calls), elf.c, imports.c (libc/libm), files.c (stdio/dirent), gfx.c (GLES1/EGL to
desktop GL via SDL2), game.c (AppPlatform vtable, NinecraftApp, main loop), audio.c (silent OpenSL ES),
thread.c, main.c. third_party/stb_image.h.

## Gotchas found
- _tolower_tab_ is a POINTER to a table of int16.
- Struct-returning (sret) stubs must pop the hidden pointer (RET_SRET).
- STLport std::string: 24 bytes (see gstr_init in emu.c).

## Packaging goal (user, 2026-12-21)
Deliver a double-clickable macOS `.app`, like the example the user attached (QuickTune.app): universal x86_64 + arm64,
dependencies inside Contents/Frameworks (so no Homebrew needed). Work resumes 2026-12-22.
- Needed: Info.plist, icon, libunicorn + SDL2 bundled with @rpath, game data dir in ~/Library/Application Support,
  a way for the user to supply the APK (do not bundle Mojang files in anything distributed), signature.
- We have no Apple Developer ID here, so no notarization: the user must allow the app in
  System Settings > Privacy & Security on first launch.
- UNTESTED idea to build from Linux: zig cc cross-compile, official SDL2 macOS release from GitHub, and load GL
  functions via SDL_GL_GetProcAddress so no Apple OpenGL framework is linked. Fallback: GitHub Actions macOS runner,
  or the user builds locally.

### Decision (user, 2026-12-21, supersedes "universal" and cross-compiling above)
- Build for Apple Silicon (arm64) only.
- Build with GitHub (Actions, macOS arm64 runner). Needed first: a GitHub repository of the user's that this session can
  push to. Never commit the APK or any game files.

## 2026-12-21 night: GitHub repo d3pthcharge/Ninecraft-Macos
- Added src/launcher.c (double-click start, asks for APK; tested on Linux with NC_APK), macos/Info.plist,
  .github/workflows/build.yml (static Unicorn 2.1.4 + SDL2 2.32.10, arm64, min macOS 11, self-test, ad-hoc signed .app).
- Push from the session was refused (no write access yet). The workflow has never run.
- Update 2026-12-21 22:58: push works (repo access fixed). First workflow run 50966808008 SUCCEEDED: --selftest passes on
  the macos-15 arm64 runner; Ninecraft.app links only system libraries. NOT yet run on the user's Mac.
  The session's network cannot download the artifact; the user downloads it from the Actions tab.

## 2026-12-21 23:22: first test on the user's Mac
- User report: the title screen opens; it "gets stuck on generating world". Unknown whether the bar moves at all.
  Log (~/Library/Logs/Ninecraft.log) requested, not yet received.
- World generation has never been seen to finish on Linux either. Cause not yet known (slowness or a hang).
- Added NC_STATS=1 in game.c: every 10 s prints main vs guest-thread time (and writes NC_SHOT). Use it to diagnose next.
- User detail (23:24): on the Mac, world generation stuck "around the first r in terrain" (the "Building terrain" screen,
  apparently the bar position under that letter, a bit over halfway). The Linux screenshot after 300 frames showed the
  bar at a similar point (~57%), so check whether generation hangs there on both, not just runs slowly.

## 2026-12-22: speed
- perf: the emulator spends most time in Unicorn's slow STORE path (flatview_translate, helper_le_stl_mmu,
  find_memory_mapping). Mapping heap, stack and the library's data segment without UC_PROT_EXEC: 70 frames went from
  9.0 s to 6.4 s on Linux (world-generation screen). Remaining store overhead may need a patched Unicorn (we build it
  statically in CI) - not tried. Thread switching is NOT the cause.
- Original Ninecraft (i686) now builds here: /home/claude/mcpi-revival/ninecraft/build-i686 (needs i386 packages
  including libsamplerate0-dev:i386). Not yet run; use it as a speed reference.
- Still unknown: whether generation ever finishes.

## 2026-12-22: WORLD GENERATION COMPLETES; 3D world renders (Linux)
- About 3-4 minutes to generate (software GL, 2 cores). In game, roughly 60 fps reported while idle.
- The apparent stall is one generation phase (around the middle of "Building terrain") where the guest thread makes no
  import calls for ~45 s, so it cannot be preempted and the window freezes. It does recover.
- Next: (1) preempt the guest thread by timer/instruction count so the window stays responsive; (2) keyboard input
  (cannot move yet); (3) generation speed (Unicorn slow store path; patched Unicorn?); (4) sound.
