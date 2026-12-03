#pragma once

#include "Disk.hpp"
#include "StartPoint.hpp"
#include "Text.hpp"

#include <ctime>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Saving SPs between sessions. <mod save dir>/<root>/<level key>/ ("online-<ID>", "-ldm" added for Low
// Detail Mode) holds level.json (the level version
// the SPs belong to), names.json (the names players gave them), objects.bin (prints of the version's
// objects, to move the SPs over when the level is updated) and one sp-<id>.spc file per SP: its
// auto part and its checkpoint, the checkpoint as the game's own string (serializeCheckpoint, the way it saves
// platformer levels); compressed (zlib) but for a short header. SPs of GD 2.2081 (their checkpoints as
// PersistenceAPI wrote them) are written again this way when their level is entered (Convert2081.hpp); their
// folders are kept as they were in <root>-2.2081.
namespace storage {
    // What load() has to tell the player.
    enum class Notice {
        None,
        Loaded,         // `sps` loaded
        Failed,         // `failed` SPs couldn't be loaded
        LevelChanged,   // the SPs were made for another version of the level and set aside (`movedOver`)
        OutOfOrder,     // SPs are off in this level: its objects were out of order
        CantMoveAside,  // SPs of another version couldn't be set aside: SPs are off in this level
        CantMoveLowDetail,  // SPs placed with Low Detail Mode couldn't go to its folder: SPs are off in this level
        // None here, but some placed with Low Detail Mode on / off, which only fit that mode.
        SPsWithLowDetail,
        SPsWithoutLowDetail,
        // Some placed with Low Detail Mode on in the plain folder (a copy of a level without the mode's option, before
        // 1.1.0) were moved to that mode's own just now: they load from the next entry.
        SPsMovedForLowDetail,
        // None here, but some placed with another mod's set of objects (Eclipse's Layout Mode) / without it.
        SPsWithOtherMod,
        SPsWithoutOtherMod,
    };

    struct Loaded {
        std::vector<std::shared_ptr<StartPoint>> sps;  // sorted by x
        int nextId = 1;                                // above every SP file of the level, loaded or not
        Notice notice = Notice::None;
        int failed = 0;
        // With LevelChanged: the set aside SPs could be moved over to this version (their objects were
        // known), `moved` of them were (loaded: `sps`); `notMoved` holds the others' percents (NaN: unknown).
        bool movedOver = false;
        int moved = 0;
        std::vector<float> notMoved;
        // The set aside SPs were made in GD 2.2081: those moved over were converted (kept as they were apart, by
        // the storage folder), the others too can't be in Versions.
        bool from2081 = false;
        // SPs whose reserve file was damaged (not a reserve, or of another run): deleted, the SP plays as it did.
        int reservesDamaged = 0;
        // In Low Detail Mode with "ldm-shared" on, its SPs placed apart (the setting off then) take the place of the
        // shared ones: as many SP files as these are.
        int sharedHidden = 0;
    };

#ifdef SPC_SMOKE
    // Folder under the mod save dir (UTF-8, "levels"); the smoke test keeps its SPs apart.
    void setRoot(std::string_view utf8);
    // Off: objects other mods make between the level's batches take IDs from the level's, as in 0.9.0.
    void foreignCounter(bool on);
    // On: each SP of GD 2.2081 read is dumped (its checkpoint as convert2081::dumpCheckpoint gives it) to
    // <mod save dir>/convert-dump/<its folder>/<file>.json, for comparing with the Python reader.
    void dump2081(bool on);
    // "fullmatch:off": no matchFullLevel(), as before 1.1.0 (Low Detail Mode's own folder).
    void fullMatch(bool on);
    // "hdcheck:<tag>": the high detail objects, those kept out of play, and the sections, in the log.
    void checkHighDetail(PlayLayer* pl, std::string_view tag);
#endif
    // Right before the level creates its objects (see Storage.cpp).
    void beforeCreatingObjects(PlayLayer* pl);
    // This entry in Low Detail Mode makes the high detail objects too: the game asks of each object it makes from the
    // level's string whether to leave them out (GameObject::objectFromVector), and for this layer the answer is no
    // (makesHighDetail(); the level's own setting isn't touched). Once made, keepHighDetailOut() takes them out of
    // their sections, and keptOut() keeps them out (GJBaseGameLayer::addToSection). If the game left some out all
    // the same, the entry isn't a full one: Low Detail Mode as in 1.0.0 when it left out all of them, SPs off
    // otherwise (highDetailFailed()).
    bool wantsHighDetail(PlayLayer* pl, GJGameLevel* level);  // at the layer's init: this entry will
    bool makesHighDetail(GJBaseGameLayer* layer);               // asked for each object the game makes from the string
    void madeForHighDetail(GameObject* obj);                    // what it made then
    // An object the game didn't make in Low Detail Mode, from its values in the level's string (by key): a high detail
    // one counts as left out (lowDetail() in Storage.cpp).
    void leftOut(GJBaseGameLayer* layer, std::vector<std::string> const& values);
    bool keepsHighDetail(PlayLayer* pl);
    void keepHighDetailOut(PlayLayer* pl);
    bool keptOut(GJBaseGameLayer* layer, GameObject* obj);
    bool keepingOut();              // some layer's high detail objects are out: keptOut() has to be asked
    bool highDetailFailed(PlayLayer* pl);
    void layerGone(PlayLayer* pl);  // its destructor
    // A big level makes its objects over several frames, a batch a frame (PlayLayer::processCreateObjectsFromSetup):
    // around each batch after the first, and once it has made them all (or is left, or goes), so that objects
    // other mods make between the batches take no unique IDs from the level's (see Storage.cpp). Only for the
    // level of beforeCreatingObjects(): one that goes after another has come in its place does nothing.
    void beforeBatch(PlayLayer* pl);
    void afterBatch(PlayLayer* pl);
    void objectsMade(PlayLayer* pl);
    // Once the level has made its objects, before the game starts it (setupHasCompleted): which SPs this entry's
    // objects take. Out of order, another mod's set of objects (Eclipse's Layout Mode): a folder of their own
    // (<key>-set-<hash>, by the objects' IDs and kinds). Low Detail Mode without the high detail objects: that mode's
    // own folder (-ldm), as in 1.0.0. Otherwise the level's.
    void matchFullLevel(PlayLayer* pl);
    // Once the level has created its objects.
    Loaded load(PlayLayer* pl);
    // Why SPs are off in the open level (level() is empty), for the player: OutOfOrder (another mod's objects took
    // unique IDs among the level's), CantMoveAside, CantMoveLowDetail, or CantSave for the rest. The saved SPs are as they were.
    text::Msg offMsg();
    // The x of each SP file in the level's folder, from the files' headers (nothing unpacked or checked further),
    // for the SPs' objects to be made before load(), which waits for the game's anticheat spike. Files load()
    // then sets aside (another level version) are in it too; SPs moved over from another version aren't.
    std::vector<float> peekPositions(PlayLayer* pl);
    // GameObject::createWithKey, without taking a unique ID from the game's counter: made while the level makes
    // its objects, or before the game adds its own after them, an object of the mod's leaves theirs as they were.
    GameObject* createKeepingIds(int key);
    // Gives an SP's object a unique ID of the mod's own, which no other object has (the game keys a startpos's
    // checkpoint by its ID); one that has one keeps it.
    void numberObject(PlayLayer* pl, GameObject* obj);
    // The level's own startposes hidden from other mods (main.cpp). An object for them to get instead of
    // `startPos`, made while the level makes its objects (null if it can't be made).
    GameObject* blankFor(GameObject* startPos);
    // Once the level has made its objects (after load()): the startposes of `blanks`, each with its blank, to
    // hide in m_objects too, where Blitzkrieg looks for startposes.
    void hide(PlayLayer* pl, std::vector<std::pair<GameObject*, GameObject*>> const& blanks);
    // `obj` is one of the level's startposes hidden by hide().
    bool isHidden(cocos2d::CCObject* obj);
    // The blanks in the startposes' places in m_objects (or the startposes back). Only while the game doesn't
    // go through m_objects itself (restarts, checkpoints, quitting do): main.cpp puts them in for the pause
    // menu, where Blitzkrieg looks. Storage puts the startposes back while it goes through the level's objects by
    // their place (prints, SPs of another level version).
    void showBlanks(bool on);
    bool blanksShown();
    // The startposes back in m_objects for good, and let go of, if they're `pl`'s (it's going; a level entered
    // in its place may have hidden its own already).
    void unhide(PlayLayer* pl);
    // Do nothing in a level whose SPs can't be saved; failures go to the log, and why to `fault`. Its reserve too
    // (StartPoint::reserve), in a file of its own: written when it's new, the length asked for changed in it, gone
    // with the reserve.
    bool save(StartPoint& sp, disk::Fault* fault = nullptr);
    // The SP's reserve, checkpoint and all, from its file (StartPoint::reserveOnDisk): null if it can't be read (in the
    // log), or the SP has none there. `readable` false: the file is there but can't be read now (another program
    // holding it), not damaged or gone.
    std::shared_ptr<StartPoint> loadReserve(StartPoint const& sp, bool* readable = nullptr);
    // The SP's reserve file as saved (for a version, an export), empty if it has none or it isn't of the SP.
    geode::ByteVector reserveFileOf(StartPoint const& sp);
    // Its file is there: it was saved before.
    bool onDisk(StartPoint const& sp);
    void saveNames(std::vector<std::shared_ptr<StartPoint>> const& sps);
    // False if its file couldn't be deleted (in the log, why in `fault`): it stays. Its reserve file goes too. A level
    // whose SPs can't be saved has no files of them: nothing stays.
    bool remove(StartPoint const& sp, disk::Fault* fault = nullptr);
#ifdef SPC_SMOKE
    // Smoke test: deletes the level's SP folder and its versions.
    void removeAll();
    // Smoke test: on, a folder (not empty) where SP `id`'s file is first written, which fails it (no access, as with
    // a file the player can't write); off, gone.
    void blockSave(int id, bool on);
    // Smoke test: on, SP `id`'s reserve file held open with no sharing, as another program may (it can't be read,
    // replaced or deleted); off, let go.
    void holdReserve(int id, bool on);
    // Smoke test: the same for SP `id`'s own file.
    void holdSP(int id, bool on);
#endif
    // The level is left: its folder goes if nothing is kept for it, no SPs and no versions (with versions,
    // their "for an older level version" comes from its level.json). Versions without SPs go too. The hidden
    // startposes are back in m_objects.
    void leave();

    // Export and import (Transfer.cpp), in the open level.
    struct LevelInfo {
        std::string key;  // the level's SP folder
        std::string name;
        matjson::Value identity;  // as in level.json
    };
    // Empty where SPs aren't saved.
    std::optional<LevelInfo> level();
    // Were SPs of this identity (LevelInfo::identity) made for the open level's version, game, platform?
    bool fits(matjson::Value const& identity);
    // Were they made in GD 2.2081 for the open level's version (on this platform)? Then convertFiles2081 makes them
    // this game's.
    bool fits2081(matjson::Value const& identity);
    // Made in GD 2.2081 at all (on this platform), whatever level version?
    bool made2081(matjson::Value const& identity);
    // SPs of GD 2.2081 made for the player's own level with the key `plainKey` (without the Low Detail Mode suffix)
    // and the name `name`: the open one, its key since changed (2.2091 prints some objects otherwise)? It is if they
    // fit its version (fits2081()) and the SPs it had then were moved over with that key, or, without those to
    // tell, it has the same name.
    bool ownLevel2081(std::string const& plainKey, std::string const& name, matjson::Value const& identity);
    // SP files of GD 2.2081 of that identity, made for the level key `plainKey`, each as this game's file of the
    // open level version (as fileOf() gives them), or nothing where it can't be (in the log).
    std::vector<std::optional<geode::ByteVector>> convertFiles2081(matjson::Value const& identity,
        std::string const& plainKey, std::vector<geode::ByteVector> const& files);
    // The SP's file as saved (write SPs not saved yet first).
    geode::Result<geode::ByteVector> fileOf(StartPoint const& sp);
    // An SP file, checked as far as it can be without reading its checkpoint: whole, of this format and
    // of the open level and version.
    struct Header {
        float x = 0, percent = 0;
        uint64_t content = 0;  // the same SP has the same, whatever its id
    };
    geode::Result<Header> readHeader(geode::ByteSpan file);
    // What reading an SP file unpacks, as far as the file tells without reading it: its body as it gives it,
    // if that's within what is unpacked at all (a compressed file can stand for far more than its own size).
    size_t unpackedSize(geode::ByteSpan file);
    // Content of the SP's saved file, as in Header; 0 if it can't be read.
    uint64_t contentOf(StartPoint const& sp);
    // An SP file to add, with its reserve file (reserveFileOf), if it has one.
    struct NewSP {
        geode::ByteSpan file;
        geode::ByteSpan reserve;
    };
    // SP files (passed through readHeader) loaded and saved under ids from `nextId` on: an SP per file,
    // null where it didn't work (in the log). Reads the checkpoints, not the reserves' (a reserve not of its SP's run
    // is left out).
    std::vector<std::shared_ptr<StartPoint>> add(std::vector<NewSP> const& files, int& nextId);
    // What put SPs into a version: "Replace all" or deleting them (setAside), or load() for another version
    // of the level.
    enum class AsideFor { Replace, Delete, OtherLevelVersion };
    struct Aside {
        std::vector<std::shared_ptr<StartPoint>> moved;  // out of the level's folder: in a version now
        bool existing = false;  // a version had them already, and is the newest now
    };
    // Moves the files of SPs of the level into a folder of their own (with their names), a version of
    // them, out of the way of imported ones or of the player. If a version that fits holds just these SPs
    // already (the same bodies, compressed or not, with the same names), their files are deleted instead, and
    // that version becomes the newest.
    Aside setAside(std::vector<std::shared_ptr<StartPoint>> const& sps, AsideFor why);

    // SPs set aside in a folder next to the level's. Kept until the player deletes them.
    struct Version {
        std::filesystem::path dir;
        AsideFor why = AsideFor::OtherLevelVersion;
        std::time_t time = 0;
        int sps = 0;
        uintmax_t bytes = 0;    // all its files
        bool fits = false;      // made for the open level's version: can be brought back
        bool movable = false;   // made for another, but its SPs can be moved over (moveVersion)
        std::string name;       // given by the player; empty: none
    };
    // The open level's versions that hold SPs, newest first.
    std::vector<Version> versions();
    struct VersionSP {
        geode::ByteVector file;
        std::string name;
        geode::ByteVector reserve;  // its reserve file (see reserveFileOf), empty: none
    };
    // A version's SP files (to pass through readHeader), with their names. Only of a version that fits.
    geode::Result<std::vector<VersionSP>> readVersion(Version const& version);
    struct MovedVersion {
        std::vector<VersionSP> sps;    // for the open level version, as readVersion gives them
        std::vector<float> notMoved;   // percents of those that refer to objects the update took away
    };
    // A version for another level version (`movable`): its SPs read with the objects they refer to found
    // among the open version's, by the prints saved with them.
    geode::Result<MovedVersion> moveVersion(Version const& version);
#ifdef SPC_SMOKE
    // Smoke test: a compressed SP file made whole (sealed) but wrong inside, `how`: "garbled", "cut", "trailing"
    // (bytes after the compressed data), "bigger"/"smaller" (the size it gives), "huge" (past the limit), "dense"
    // (the most a file may hold, far more than its data compresses), "noise" (as much, from 1 MB that doesn't
    // compress), "bomb" (a body that unpacks far past what it gives); or "older": the same SP as a file of
    // before compression; or "flat": its header and zeros, which compress too well to be kept compressed.
    geode::ByteVector variantOf(geode::ByteSpan file, std::string_view how);
    // Smoke test: the objects (indices in m_objects) the checkpoint of each SP of the open level refers to.
    struct References {
        int id = 0;
        std::vector<unsigned int> all;
        std::vector<unsigned int> states;  // those with an object state (moved, used, animated) among them
    };
    std::vector<References> referencesOfSPs();
#endif
    bool removeVersion(Version const& version);
    // An empty name takes the version's name away.
    bool renameVersion(Version const& version, std::string const& name);

    // The storage manager (StorageList.cpp): every level's SPs and versions, a level open or not.
    struct StoredLevel {
        std::string key;               // its folder's name: online-123, main-3-ldm, editor-...
        std::string name;              // from level.json; the key without one
        bool lowDetail = false;        // SPs for Low Detail Mode
        bool otherMod = false;         // SPs for another mod's set of objects (online-123-set-…)
        bool open = false;             // the open level: its SPs stay
        std::filesystem::path dir;     // its own folder (it may be gone, with versions left)
        int sps = 0;
        uintmax_t spBytes = 0;         // all files of its own folder, 0 when it holds nothing of the player's
        std::vector<Version> versions; // newest first; `fits` against its own folder's level.json
        uintmax_t versionBytes = 0;
        uintmax_t bytes() const { return spBytes + versionBytes; }
    };
    // Levels with SPs or versions, the biggest first. Folders with nothing of the player's in them (only what
    // the mod writes when a level is entered, or a version made empty) are left out: they go when their
    // level is left (leave()). Nothing is deleted here.
    std::vector<StoredLevel> storedLevels();
    // A level's own folder, its SPs with it; never the open level's.
    bool removeLevelSPs(StoredLevel const& level);
    // With the level's last version, its own folder goes too if it holds no SPs, but the open level's.
    bool removeStoredVersion(StoredLevel const& level, Version const& version);
}
