#pragma once

#include "StartPoint.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

// What the SP list in the pause menu (SPList.cpp) and export / import (Transfer.cpp) use of the mod's
// core (main.cpp).
namespace core {
    using SP = std::shared_ptr<StartPoint>;

    // The open level's SPs, by position.
    std::vector<SP> const& sps();
    // The SP restarts go to, null for the level start.
    SP const& active();
    // Restarts go to a startpos of the level (the setting to hide them off), not an SP or the level start.
    bool onLevelStartPos();
    // "SP 2/5 (4.8%)", or with its name; "Level start" for null.
    std::string label(SP const& sp);
    // Restarts go to `sp` (null: the level start) from now on.
    void select(SP const& sp);
    // Before restarting from the pause menu: practice checkpoints would win over the SP.
    void prepareRestart();
    // "Play from here" in the SP list: restarts go to `sp` (prepareRestart and select), said as going to it is.
    void playFrom(SP const& sp);
    // Deletes the SP without restarting; restarts go to the one before it if they went to it.
    void remove(SP const& sp);
    struct RemoveResult {
        int removed = 0;
        int left = 0;           // couldn't be set aside or deleted: still in the level
        bool saved = false;     // they went to a version
        bool existing = false;  // saved: a version had them already (the newest now)
    };
    // Deletes these SPs the same way, saved as a version first if `save` (storage::setAside).
    RemoveResult remove(std::vector<SP> const& sps, bool save);
    void rename(SP const& sp, std::string name);

    // The auto part's length (its setting), in seconds: SPs placed from now on get it. Set within the setting's
    // limits (autoPartRange), saved at once.
    double autoPartSeconds();
    std::pair<double, double> autoPartRange();
    void setAutoPartSeconds(double seconds);

    // An SP's own auto part length in the SP list, in tenths of a second (rounded down: one placed by 1.0.0 is up to a
    // tenth longer than the length it was placed with): what it plays, or the length asked for that its next start
    // takes on (`waits`); the most it can be (all of its reserve). The least is MIN_LENGTH.
    struct Length {
        int tenths = 0;
        int most = 0;
        bool waits = false;
        // Can't be changed now: its reserve file is held by another program (StartPoint::reserveUnread).
        bool held = false;
    };
    constexpr int MIN_LENGTH = 2;
    Length length(SP const& sp);
    // Asks for a length (within MIN_LENGTH and the most): the SP's next start takes it on, all of its reserve at once.
    void setLength(SP const& sp, int tenths);

    // Repeating a part of the level (the SP list's repeat button, its key): each time the player gets to its end, a
    // restart from its start, till it's been passed `count` times (in a row) or turned off. Normal mode only.
    struct LoopSetup {
        SP from;                // the part's start; null: the level start
        SP to;                  // its end at an SP, or (null)
        float toPercent = 100;  // at a percent of the level, as the game counts it; 100: the level's end
        int count = 0;          // passes to make; 0 (and not endless): none, it can't start
        bool endless = false;   // till it's turned off
        bool inRow = false;     // a death or a restart on the way sets the count back to 0
        bool notices = true;    // a notice with the count on each pass
    };
    constexpr int MAX_LOOP_COUNT = 999;
    // The shortest part, in percents: the step of its percent field. A shorter one would be passed right at its start,
    // a restart each frame.
    constexpr float MIN_LOOP_PART = 0.1f;
    // Where the part starts and ends, in percents. The level start's is where the level really starts: 0, or the
    // percent of the startpos it picked itself (a level of your own with one on).
    float loopFromPercent(LoopSetup const& setup);
    float loopToPercent(LoopSetup const& setup);
    // Its end is past its start, by MIN_LOOP_PART at least (an SP's: further in x too).
    bool loopEndPast(LoopSetup const& setup);
    // What to set up the part with: the last one set up in this entry of the level, or from the SP restarts go to
    // (the level start from a startpos of the level) to the next SP (the level's end past the last).
    LoopSetup loopSetup();
    struct LoopState {
        bool on = false;
        int passes = 0;  // since it was started
        int streak = 0;  // in a row
    };
    LoopState loopState();
    // Why a part can't start.
    enum class LoopProblem { None, EndNotPast, NoCount, Practice };
    LoopProblem loopProblem(LoopSetup const& setup);
    // Sets the part up and turns repeating on (loopProblem() None): the restart from its start is the caller's
    // (the pause menu's restart). Otherwise says why not, and returns false.
    bool startLoop(LoopSetup const& setup);
    // "Repeat a part: 20.0–30.0%", under the notice of the restart to its start, once it's on.
    void notifyLoopOn();
    void stopLoop();

    // Changes with every level entered; 0 out of levels. Tells whether a file dialog came back to the
    // level it was opened in.
    int session();
    // The mod's one notification.
    void notify(geode::NotificationIcon icon, std::string const& text);
    // Writes the SPs not written yet.
    void saveAll();

    struct Incoming {
        geode::ByteSpan file;  // checked with storage::readHeader
        std::string name;
        geode::ByteSpan reserve;  // its reserve file, empty: none
    };
    // What importing does with the level's own SPs.
    enum class Replace {
        No,           // they stay, the new ones come in beside them
        SaveVersion,  // they go to a version (storage::setAside), to bring back from the SP list
        Delete,
    };
    struct ImportResult {
        int added = 0, failed = 0;
        int notMoved = 0;  // replacing: SPs of the level that couldn't be set aside or deleted
        bool saved = false;  // replacing: the level's SPs went to a version
        bool existing = false;  // saved: a version had them already (the newest now)
    };
    // Adds SPs from files to the level; replacing, all of the level's own SPs go once some of the new
    // ones are in. If some failed, they go to a version even when deleting them was asked.
    ImportResult import(std::vector<Incoming> const& files, Replace replace);
}
