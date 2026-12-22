/* Double-click start: keep the game files and saves in the user's data folder; ask for the APK the first time.
   No game files ship with the app. */
#include "emu.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <SDL.h>

static void message(const char *text) {
    fprintf(stderr, "%s\n", text);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Ninecraft", text, NULL);
}

static int choose_apk(char *out, size_t cap) {
    const char *env = getenv("NC_APK");                  /* for testing */
    if (env) { snprintf(out, cap, "%s", env); return 0; }
#ifdef __APPLE__
    message("Choose your Minecraft PE 0.6.1 APK (the x86 version). You only need to do this once.");
    FILE *p = popen("/usr/bin/osascript -e 'POSIX path of (choose file with prompt \"Minecraft PE 0.6.1 x86 APK\")'", "r");
    if (!p) return -1;
    char *ok = fgets(out, (int)cap, p);
    if (pclose(p) != 0 || !ok) return -1;                /* cancelled */
    out[strcspn(out, "\n")] = 0;
    return 0;
#else
    message("Set NC_APK to the path of your Minecraft PE 0.6.1 x86 APK.");
    return -1;
#endif
}

/* No shell involved: the APK path is passed to unzip as a single argument. */
static int extract(const char *apk, const char *dest) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execl("/usr/bin/unzip", "unzip", "-o", "-q", apk, "lib/x86/libminecraftpe.so", "assets/*", "-d", dest, (char *)NULL);
        _exit(127);
    }
    int st;
    if (waitpid(pid, &st, 0) < 0) return -1;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

/* Fills the paths of the library, game folder and save folder. Returns 0 when ready to run. */
int launcher_prepare(char *lib, char *game, char *data, size_t cap) {
    const char *home = getenv("HOME");
    if (!home) return -1;
    char root[512];
#ifdef __APPLE__
    char logs[512];
    snprintf(logs, sizeof logs, "%s/Library/Logs/Ninecraft.log", home);
    if (!isatty(2) && freopen(logs, "w", stderr)) { setvbuf(stderr, NULL, _IOLBF, 0); dup2(fileno(stderr), 1); }
    snprintf(root, sizeof root, "%s/Library/Application Support/Ninecraft", home);
#else
    snprintf(root, sizeof root, "%s/.ninecraft-emu", home);
#endif
    snprintf(game, cap, "%s/game", root);
    snprintf(data, cap, "%s/data", root);
    snprintf(lib, cap, "%s/lib/x86/libminecraftpe.so", game);
    mkdir(root, 0755); mkdir(game, 0755); mkdir(data, 0755);
    if (chdir(data)) { perror("chdir"); return -1; }
    if (access(lib, R_OK) == 0) return 0;

    char apk[2048];
    if (choose_apk(apk, sizeof apk)) return -1;
    if (extract(apk, game) || access(lib, R_OK)) {
        message("That file could not be used. It must be an x86 APK of Minecraft PE 0.6.1.");
        unlink(lib);
        return -1;
    }
    return 0;
}
