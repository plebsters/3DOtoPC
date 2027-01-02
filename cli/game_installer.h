// game_installer.h - "3DO to PC CLI" installer: packs one converted game into
// a Windows Setup program (see game_installer.cpp).
#pragma once
#include <filesystem>
#include <string>

struct GameInstallerOptions {
    std::filesystem::path game;       // the converted game's folder
    std::filesystem::path out_dir;    // where the Setup goes; empty: "installers" beside the games folder
    std::string title;                // UTF-8; empty: from the folder's name
    bool saves = false;               // put the player's own saves in too
};

// 0 = made, 1 = not a converted game, 2 = Inno Setup isn't installed, 3 = failed.
int make_game_installer(const GameInstallerOptions& o);
