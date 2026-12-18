// tdort/platform.h - host OS layer (window, input, audio output, timing).
#pragma once
#include <cstdint>
#include <memory>
#include <string>

namespace tdort {

// 3DO control pad bits (host-side mapping; HLE translates for the game).
enum PadBit : uint32_t {
    PadUp = 1 << 0, PadDown = 1 << 1, PadLeft = 1 << 2, PadRight = 1 << 3,
    PadA = 1 << 4, PadB = 1 << 5, PadC = 1 << 6,
    PadL = 1 << 7, PadR = 1 << 8, PadX = 1 << 9 /*Stop*/, PadP = 1 << 10 /*Play/Pause*/,
    PadNextDisc = 1 << 16,   // host only (F4): put the next disc of a multi-disc game in the drive
};

struct Platform {
    virtual ~Platform() = default;
    virtual bool     open(const char* title, int width, int height) = 0;
    virtual bool     pump() = 0;                      // false when the user closed the window
    virtual uint32_t pad() = 0;                       // PadBit mask
    // Player 2: a second controller, as the 3DO's second control pad.
    virtual bool     has_pad2() { return false; }
    virtual uint32_t pad2() { return 0; }
    // 32-bit XRGB frame, width*height pixels.
    virtual void     present(const uint32_t* pixels, int width, int height) = 0;
    virtual void     queue_audio(const int16_t* stereo, int frames) = 0;
    virtual void     wait_frame(uint32_t hz) = 0;     // frame pacing
    virtual void     note_display_width(int /*width*/) {}   // the shown screen's line width (320, or 384 for PAL2)
    virtual void     fatal(const char* /*message*/) {}  // tell the user the game stopped
    // Save states: a key asked for one (1 = save, 2 = load) into slot 1..9.
    virtual int      take_state_request(int& /*slot*/) { return 0; }
    virtual void     notify(const std::string& /*message*/) {}   // a short message over the picture
    // The folder the save states are in (the pause menu shows what each slot holds).
    virtual void     state_folder(const std::string& /*dir*/) {}
    // The player paused the game (pause menu, changing buttons): the runtime
    // keeps the window going but runs no game time.
    virtual bool     paused() { return false; }
    // Save a state on quitting, for continuing later (savestates\resume.state).
    virtual bool     wants_resume_save() { return false; }
    // A save state went into slot 1..9 (the window keeps a small picture of it).
    virtual void     state_saved(int /*slot*/) {}
    // HD texture pack: whether the game has one (the pause menu then offers
    // to turn it off and on, to compare), and whether the player wants it.
    virtual void     hd_pack(bool /*present*/) {}
    virtual bool     hd_wanted() { return true; }
    virtual bool     smooth_wanted() { return true; }   // the pause menu's Smoothing
    virtual void     fps60_available(bool /*yes*/) {}   // the game has a 60 fps patch (patches.cfg): offer the switch
    virtual bool     fps60_wanted() { return false; }   // the pause menu's 60 fps
    virtual bool     paced() const { return false; }   // frames keep real time (a window, not a headless test)
    // Fast-forward: how many game frames to run per frame shown (1 = normal).
    virtual int      speed() { return 1; }
    // Rewind: keep recent snapshots at all (a window, not headless runs), and
    // whether the player is holding the rewind button now.
    virtual bool     keeps_rewind() { return false; }
    virtual bool     rewinding() { return false; }
    // Internal resolution the player chose (1..4, a hotkey); 0 = no choice.
    virtual int      render_scale() { return 0; }
};

std::unique_ptr<Platform> make_platform(bool headless);

} // namespace tdort
