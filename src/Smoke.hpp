#pragma once

#include <Geode/Geode.hpp>

#include "Storage.hpp"

#include <chrono>
#include <string>

// Where the smoke test comes into the gameplay code (main.cpp). Development builds have it: built with
// SPC_SMOKE (build.bat smoke), main.cpp takes in Smoke.inl, which defines these. A release build has no
// test, and they do nothing.
namespace smoke {

// What the smoke test times ("perf"): the mod's hidden checkpoints, its recording before each step (the hidden
// checkpoints in it), the game layer's whole update (a frame), and the whole scene of a frame, update and drawing.
enum class Timed { Snapshot, Record, Frame, Scene };

#ifdef SPC_SMOKE

void timed(Timed what, double us);
// Times the block it's in.
struct Timer {
    Timed what;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    explicit Timer(Timed what) : what(what) {}
    ~Timer() { timed(what, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count()); }
};

bool takesOver();     // a press ends the auto part whatever the setting says
bool keepsPlaying();  // the game doesn't pause when its window goes to the background
bool takesSnapshots();  // the mod's hidden checkpoints (a test turns them off to see what they do to a level)
void noticed(std::string const& text);
void betweenBatches(PlayLayer* pl);                           // the level makes its objects over several frames
void beforeStep(PlayLayer* pl);                               // plays like a player would
void afterAutoPartStep(PlayLayer* pl);                        // where a click the game queued comes in
void loaded(PlayLayer* pl, storage::Loaded const& loaded);   // right after the level's SPs are read
void ready(PlayLayer* pl);                                    // once they're in the level
void restarted(PlayLayer* pl);
bool hit(PlayLayer* pl, PlayerObject* player, GameObject* object);  // true: noclip, no death
void died(PlayLayer* pl);
void quitting();
// The main menu's asking GitHub for a newer version (Update.cpp): in a test only when a scenario has it, at the
// address and against the version the scenario gives (`url`, `current`).
bool asksUpdate(std::string& url, geode::VersionInfo& current);
bool opensLinks();  // a button's link goes to the browser (in a test, only to the log)

#else

struct Timer {
    explicit Timer(Timed) {}
};
inline bool takesOver() { return false; }
inline bool keepsPlaying() { return false; }
inline bool takesSnapshots() { return true; }
inline void noticed(std::string const&) {}
inline void betweenBatches(PlayLayer*) {}
inline void beforeStep(PlayLayer*) {}
inline void afterAutoPartStep(PlayLayer*) {}
inline void loaded(PlayLayer*, storage::Loaded const&) {}
inline void ready(PlayLayer*) {}
inline void restarted(PlayLayer*) {}
inline bool hit(PlayLayer*, PlayerObject*, GameObject*) { return false; }
inline void died(PlayLayer*) {}
inline void quitting() {}
inline bool asksUpdate(std::string&, geode::VersionInfo&) { return true; }
inline bool opensLinks() { return true; }

#endif

}
