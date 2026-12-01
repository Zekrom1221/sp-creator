#pragma once

#include <Geode/Geode.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

// What an SP is made of, shared by the gameplay code (main.cpp) and saving (Storage.cpp).

struct PlayerFrame {
    float y = 0;
    double yVel = 0;
    float rot = 0;
};

// State before one physics step.
struct Frame {
    float x = 0;
    PlayerFrame p1, p2;
    bool dual = false;
    // Only compared with, never forced (the camera of the first frame is put back after loading).
    float camX = 0, camY = 0;
    int hits = 0;  // destroyPlayer calls so far in the attempt (several per death; noclip goes on): not saved
};

struct Input {
    int step = 0;  // goes in before this step
    int button = 1;
    bool p1 = true;
    bool down = false;
    uint64_t seq = 0;  // order of all inputs in the attempt
};

// Buttons held, by holdIndex: 1-3 player 1 (jump, left, right), 4-6 player 2.
using Holds = std::array<bool, 7>;

inline int holdIndex(int button, bool p1) {
    return std::clamp(button, 1, 3) + (p1 ? 0 : 3);
}

// What presses left in a player that loading a checkpoint clears: given back at the spawn (holdAgain).
struct Pressed {
    bool jumpBuffered = false;
    bool ringJump = false;  // m_stateRingJump
};

struct StartPoint {
    int id = 0;
    geode::Ref<CheckpointObject> cp;
    Holds holds{};              // buttons held when the checkpoint was taken
    std::array<Pressed, 2> pressed{};  // the players' then
    // From a file saved before `pressed` went in (0.9.0 betas): held buttons are pressed again at the spawn,
    // as they were then.
    bool pressHolds = false;
    std::vector<Frame> frames;  // frames[k]: state before auto-part step k; the player controls from frames.size()
    std::vector<Input> inputs;  // steps relative to the spawn
    std::vector<Frame> tail;    // the original run right after the handoff, for the comparison (not saved)
    float x = 0, percent = 0;   // where the player takes control
    int spawnStep = 0;          // step of the original attempt the checkpoint was taken at
    std::string name;           // given by the player, empty: shown by its position
    // Its startpos object in the level (main.cpp), at x: other mods that look for startposes find it.
    geode::Ref<StartPosObject> object;
    // The run from further back the SP keeps (an SP of its own, the same handoff): the reserve its length can be set
    // within (the SP list). What plays (cp, frames, inputs above) is its last part. It has a file of its own beside the
    // SP's (Storage.cpp), read once it's needed (storage::loadReserve): till then only `reserveOnDisk` tells of it.
    std::shared_ptr<StartPoint> reserve;
    // The steps of the reserve in its file, which is the one in `reserve` if that's read; 0: none there, or the one in
    // `reserve` isn't written yet.
    int reserveOnDisk = 0;
    // A length asked for in the SP list, in steps, that the next start from the SP takes (see plays()); 0: none.
    int wanted = 0;
    // Its reserve file was there but couldn't be read when the level was entered (another program holding it): left
    // as it is, nothing known of it, till the level is entered again; its length isn't changed till then.
    bool reserveUnread = false;

    // The auto part's length, in steps (of 240 a second).
    int handoff() const { return static_cast<int>(frames.size()); }
    bool hasReserve() const { return reserve || reserveOnDisk > 0; }
    // The longest it can be.
    int reserveSteps() const { return reserve ? reserve->handoff() : std::max(reserveOnDisk, handoff()); }
    // What a start from the SP plays: for a longer length asked for, the reserve (the start of that length comes on
    // the way, see main.cpp's cutAt).
    StartPoint const& plays() const { return reserve && wanted > handoff() ? *reserve : *this; }
};
