// main.cpp - entry point of every converted game executable.
#include "tdort/runtime.h"
#include "tdort/platform.h"
#include <cstring>
#include <memory>
#include <string>

int main(int argc, char** argv) {
    tdort::RuntimeConfig cfg;
    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--interp")) cfg.interp_only = true;
        else if (!std::strcmp(argv[i], "--trace")) cfg.trace = true;
        else if (!std::strcmp(argv[i], "--headless")) headless = true;
        else if (!std::strcmp(argv[i], "--resume")) cfg.resume = true;
        else if (!std::strcmp(argv[i], "--data") && i + 1 < argc) cfg.data_dir = argv[++i];
    }
    std::unique_ptr<tdort::Platform> platform;
    for (int starts = 1;; ++starts) {
        auto rt = std::make_unique<tdort::Runtime>(cfg);
        std::string err;
        if (!rt->load_game(err)) { rt->log("load failed: %s", err.c_str()); return 1; }
        if (!platform) {
            platform = tdort::make_platform(headless);
            if (!platform->open(tdort::tdort_game_name, 320, 240)) { rt->log("cannot open window"); return 1; }
        }
        const int code = rt->run(platform.get());
        // a program can restart the console (see Runtime::wants_reboot)
        if (!rt->wants_reboot() || starts >= 50) return code;
        rt->log("the program restarted the console: starting again");
        cfg.rebooted = true; cfg.resume = false;
    }
}

#if defined(_WIN32)
#include <windows.h>
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return main(__argc, __argv); }
#endif
