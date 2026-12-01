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
