#include "diagnostics.h"
#include "storage.h"

#include <SDL.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int MugenPs5_EngineMain(int argc, char **argv);

static void startup_log(const char *format, ...)
{
    char line[512];
    va_list args;

    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    fputs(line, stderr);
    FILE *persistent = MugenPs5_EngineLog();
    if (persistent != NULL) {
        fputs(line, persistent);
    }
}

static int startup_error(const char *operation, const char *path, int error)
{
    startup_log("Startup: %s %s failed (errno %d: %s)\n",
                operation, path, error, strerror(error));
    return 0;
}

static int check_input(const char *path)
{
    struct stat info;
    if (stat(path, &info) != 0) {
        startup_error("stat", path, errno);
    } else if (!S_ISREG(info.st_mode)) {
        startup_log("Startup: stat %s returned unexpected mode 0%o; checking by reading\n",
                    path, (unsigned int)info.st_mode);
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return startup_error("open for reading", path, errno);
    }
    unsigned char first;
    ssize_t count;
    do {
        count = read(fd, &first, 1);
    } while (count < 0 && errno == EINTR);
    int error = count < 0 ? errno : EINVAL;
    close(fd);
    return count == 1 || startup_error("read", path, error);
}

static int seed_file(const char *source, const char *destination)
{
    int existing = open(destination, O_RDONLY);
    if (existing >= 0) {
        close(existing);
        startup_log("Startup: kept existing %s\n", destination);
        return 1;
    }
    int input = open(source, O_RDONLY);
    if (input < 0) {
        return startup_error("open seed source", source, errno);
    }
    int output = open(destination, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (output < 0) {
        int error = errno;
        close(input);
        if (error == EEXIST) {
            return check_input(destination);
        }
        return startup_error("create seed destination", destination, error);
    }

    char buffer[4096];
    size_t copied = 0;
    int ok = 1;
    for (;;) {
        ssize_t count = read(input, buffer, sizeof(buffer));
        if (count == 0) {
            break;
        }
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            ok = startup_error("read seed source", source, errno);
            break;
        }
        for (ssize_t sent = 0; sent < count;) {
            ssize_t written = write(output, buffer + sent, (size_t)(count - sent));
            if (written < 0 && errno == EINTR) {
                continue;
            }
            if (written <= 0) {
                ok = startup_error("write seed destination", destination,
                                   written < 0 ? errno : EIO);
                break;
            }
            sent += written;
        }
        if (!ok) {
            break;
        }
        copied += (size_t)count;
    }
    if (close(output) != 0) {
        ok = startup_error("close seed destination", destination, errno);
    }
    close(input);
    if (ok && copied == 0) {
        ok = startup_error("read empty seed source", source, EINVAL);
    }
    if (!ok) {
        unlink(destination);
    } else {
        startup_log("Startup: seeded %s (%zu bytes from %s)\n",
                    destination, copied, source);
    }
    return ok;
}

static int ensure_directory(const char *path)
{
    if (mkdir(path, 0777) == 0 || errno == EEXIST) {
        return 1;
    }
    return startup_error("mkdir", path, errno);
}

static int prepare_settings(const char *root, const char *game_config, const char *port_config)
{
    char directory[128], game_destination[128], port_destination[128];
    snprintf(directory, sizeof(directory), "%s/data", root);
    snprintf(game_destination, sizeof(game_destination), "%s/mugen.cfg", directory);
    snprintf(port_destination, sizeof(port_destination), "%s/mugen.ps5.cfg", directory);
    if (!ensure_directory(root) || !ensure_directory(directory) ||
        !seed_file(game_config, game_destination) ||
        !seed_file(port_config, port_destination)) {
        return 0;
    }
    MugenPs5_SettingsRoot = root;
    return 1;
}

static int prepare_storage(void)
{
    static const char *const asset_roots[] = {
        MUGEN_PS5_APP_ROOT "/mugen",
        MUGEN_PS5_EXTERNAL_GAME,
        MUGEN_PS5_INSTALL_ROOT "/mugen"
    };
    const char *port_config = MUGEN_PS5_APP_ROOT "/assets/mugen.ps5.cfg";
    char game_config[128];

    if (!check_input(port_config)) {
        port_config = MUGEN_PS5_INSTALL_ROOT "/assets/mugen.ps5.cfg";
        if (!check_input(port_config)) {
            return 0;
        }
    }
    for (size_t i = 0; i < sizeof(asset_roots) / sizeof(asset_roots[0]); ++i) {
        snprintf(game_config, sizeof(game_config), "%s/data/mugen.cfg", asset_roots[i]);
        if (!check_input(game_config)) {
            continue;
        }
        if (!prepare_settings(MUGEN_PS5_SANDBOX_STATE, game_config, port_config)) {
            startup_log("Startup: sandbox settings unavailable; checking shared application state\n");
            if (!ensure_directory("/data/mugen-unleashed") ||
                !prepare_settings(MUGEN_PS5_SHARED_STATE, game_config, port_config)) {
                continue;
            }
        }
        MugenPs5_AssetRoot = asset_roots[i];
        startup_log("Startup: assets=%s settings=%s\n",
                    MugenPs5_AssetRoot, MugenPs5_SettingsRoot);
        return 1;
    }
    startup_log("Startup: could not seed settings from any readable MUGEN game directory\n");
    return 0;
}

int main(void)
{
    char name[] = "mugen-ps5";
    char no_sound[] = "-nosound";
    char *args[] = {name, no_sound, NULL};

    MugenPs5_StartupStage("entry to application main");
    SDL_SetMainReady();
    if (!prepare_storage()) {
        startup_log("Startup: storage initialization failed before entering the MUGEN engine\n");
        return 1;
    }
    MugenPs5_StartupStage("entering MUGEN engine");
    /* A one-shot request outside the game tree runs the same executable
       directly in Quick VS for console validation. */
    if (unlink("/data/mugen-unleashed/test-kfm.once") == 0) {
        char *match_args[] = { name, no_sound, "-p1", "kfm", "-p2", "kfm",
                               "-p1.ai", "1", "-p2.ai", "1",
                               "-s", "kfm.def", "-rounds", "1", NULL };
        startup_log("Startup: one-shot KFM Quick VS validation\n");
        return MugenPs5_EngineMain((int)(sizeof(match_args) / sizeof(match_args[0])) - 1,
                                  match_args);
    }
    return MugenPs5_EngineMain(2, args);
}
