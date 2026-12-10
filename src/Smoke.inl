// Smoke test, for development: built in with SPC_SMOKE only (build.bat smoke), as a part of main.cpp,
// whose gameplay code it drives. With <mod save dir>/smoketest.json present at the main menu, the mod
// opens the level, plays it with noclip, places SPs when the player passes the given x, starts from
// each of them, goes back to the level start and closes the game without saving. The file is renamed
// before the test starts, so a crash doesn't repeat it. tools/run_smoke.ps1 runs one.
// The player follows a reference run (a Trajectory Logger CSV: state and inputs per step, matched by x)
// when one is given, and jumps blindly every half second otherwise.

#include <Geode/modify/AppDelegate.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/GJEffectManager.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/cocos/support/zip_support/ZipUtils.h>
#include <Geode/cocos/kazmath/include/kazmath/GL/matrix.h>
#include <Geode/cocos/touch_dispatcher/CCTouchHandler.h>
#include <Geode/utils/file.hpp>

#include "Disk.hpp"
#include "SPList.hpp"
#include "Transfer.hpp"
#include "Update.hpp"

// Eclipse Menu's API headers, from the installed mod (build.bat smoke finds them; not part of this repo): the
// test turns its options on and off as its menu does.
#ifdef SPC_ECLIPSE_API
#include <include/config.hpp>
#endif

#include <fstream>
#include <set>
#include <thread>

void dumpCommands(PlayLayer* pl, std::string_view tag, int group);

namespace {

bool g_smokeTakeover = false;  // a press ends the auto part whatever the setting says
std::string g_lastNotice;      // the test waits for some

// "perf:start" … "perf:report:<tag>": what the mod's recording takes of each frame, against the game layer's whole
// update (smoke::timed).
struct Perf {
    bool on = false;
    std::array<double, 3> frame{};              // this frame so far, by smoke::Timed (µs)
    std::array<std::vector<double>, 3> frames;  // a value a frame, by smoke::Timed (µs)
    std::vector<double> snapshots;              // each hidden checkpoint (µs)
    std::vector<double> scenes;                 // each frame's whole scene, update and drawing (µs)
    std::vector<double> intervals;              // from one frame's scene to the next one's (µs)
    std::optional<std::chrono::steady_clock::time_point> lastScene;
    // The section hooks (SPCHighDetailSections) while measured: add, remove; all of them and high detail ones.
    std::array<uint64_t, 2> sectionCalls{}, sectionHigh{};
};
Perf g_perf;
// "sectionhooks:on": the section hooks on from the next level on, with nothing kept out too (what they cost by
// themselves); "sectionhooks:auto": as the mod has them.
bool g_forceSectionHooks = false;

void sectionCall(size_t kind, GameObject* obj) {
    if (!g_perf.on) return;
    g_perf.sectionCalls[kind]++;
    if (obj && obj->m_isHighDetail) g_perf.sectionHigh[kind]++;
}

// In ms: mean, median, 95th and 99th percentile, max.
std::string perfLine(std::vector<double> v) {
    if (v.empty()) return "none";
    std::sort(v.begin(), v.end());
    auto at = [&](double q) { return v[std::min(v.size() - 1, static_cast<size_t>(q * static_cast<double>(v.size() - 1) + 0.5))] / 1000; };
    double sum = 0;
    for (double x : v) sum += x;
    return fmt::format("mean {:.3f} p50 {:.3f} p95 {:.3f} p99 {:.3f} max {:.3f} ms", sum / static_cast<double>(v.size()) / 1000,
        at(0.5), at(0.95), at(0.99), v.back() / 1000);
}

double perfSum(std::vector<double> const& v) {
    double sum = 0;
    for (double x : v) sum += x;
    return sum;
}

void perfReport(PlayLayer* pl, std::string_view tag) {
    auto& p = g_perf;
    auto const& frames = p.frames[static_cast<size_t>(smoke::Timed::Frame)];
    auto const& record = p.frames[static_cast<size_t>(smoke::Timed::Record)];
    auto const& snaps = p.frames[static_cast<size_t>(smoke::Timed::Snapshot)];
    log::info("PERF {}: {} objects, {} frames; frame (game layer update) {}", tag, pl->m_objects ? pl->m_objects->count() : 0,
        frames.size(), perfLine(frames));
    log::info("PERF {}: recording a frame {}", tag, perfLine(record));
    log::info("PERF {}: hidden checkpoints a frame {}", tag, perfLine(snaps));
    log::info("PERF {}: {} hidden checkpoints, each {}", tag, p.snapshots.size(), perfLine(p.snapshots));
    double all = perfSum(frames);
    if (all > 0) {
        log::info("PERF {}: of the frames' time: recording {:.1f}%, hidden checkpoints {:.1f}%", tag,
            100 * perfSum(record) / all, 100 * perfSum(snaps) / all);
    }
    log::info("PERF {}: scene (update and drawing) {}", tag, perfLine(p.scenes));
    double between = perfSum(p.intervals);
    log::info("PERF {}: between frames {}; {:.1f} FPS", tag, perfLine(p.intervals),
        between > 0 ? static_cast<double>(p.intervals.size()) * 1e6 / between : 0.0);
    double n = std::max<double>(1.0, static_cast<double>(frames.size()));
    log::info("PERF {}: section hooks a frame: add {:.0f} ({:.0f} high detail), remove {:.0f} ({:.0f})",
        tag, p.sectionCalls[0] / n, p.sectionHigh[0] / n, p.sectionCalls[1] / n, p.sectionHigh[1] / n);
}

struct RefRow {
    float x = 0, y = 0, rot = 0;
    double yVel = 0;
    std::vector<std::pair<int, bool>> inputs;  // player 1: button, down
};

struct SmokeTest {
    bool trace = false;        // "trace:on": every step of an auto part logged (TRACE)
    bool speedLog = false;     // "speed_log:on": every change of player 1's speed logged (SPEED)
    bool lookLog = false;      // "look_log:on": how player 1 looks as a robot or spider, on each change (LOOK)
    int autoPartPresses = 0;   // presses that came in while the auto part had the buttons (another mod's clicker)
    bool snapshots = true;     // "snapshots:off": the mod makes no hidden checkpoints (no SPs can be placed then)
    float watchX = NAN;        // "watch:<x>": the speed portals placed at this x, where they are, every few steps
    int camWatch = 0;          // "camwatch:<steps>": the camera every few steps for that many steps (CAM)
    float checkpointAtX = NAN; // "checkpoint_at:<x>": a practice checkpoint of the game's own once the player is there
    float lagAtX = NAN;        // "lag:<ms>:<x>": one step that long once the player is there (a lag spike)
    int lagMs = 0;
    bool active = false;
    std::vector<float> placeAtX;
    size_t placed = 0;
    size_t tested = 0;         // SPs started from so far
    bool backAtStart = false;
    int base = 0;              // blind jumps: step of the first attempt that this attempt's step 0 matches
    // In the current phase: steps of time (a step at 240 a second, whatever rate the game runs at: stepUnit).
    double stepsLeft = -1;
    std::vector<RefRow> reference;
    int refIndex = -1;         // row the player is at, -1 at the start of an attempt
    std::vector<std::pair<float, int>> firstRun;  // x and hits so far, per step of the first attempt
    float phaseStartX = 0;
    bool deathPhase = false;   // an attempt from an SP that ends in a real death (no noclip, no input)
    bool dying = false;
    bool died = false;     // that death came, in the game's destroyPlayer now
    bool dieOwn = false;   // "die_next:own": after that death the game restarts as it does (no next phase of the test)
    bool cleanup = false;      // delete the saved SPs at the end
    int compat = 0;            // phases with other mods' ways in (see smokeCompat)
    int takeoverAt = -1;       // auto part step to press at, ending the auto part
    // notice_clock: a notification shown with the game's time running slower or faster (as with a speedhack).
    std::chrono::steady_clock::time_point noticeStart;
    long long noticeSeenMs = -1;  // when it came on screen
    long long noticeHiddenMs = -1;  // when the mod started hiding it (it fades out after that)
    float noticeScale = 1.f, noticeWasScale = 1.f;
    bool ui = false;           // look at the mod's UI at the end (pictures in the mod save dir)
    bool uiDone = false;
    bool pausing = false;      // the smoke test opens the pause menu itself
    bool checkHold = false;    // after the takeover press: is the button held a step later
    // A time for other mods' keys: pressed (as from the keyboard) one every EXTERNAL_KEY_STEPS.
    int externalSeconds = 0;
    std::vector<enumKeyCodes> externalKeys;
    size_t externalPressed = 0;
    int externalStep = 0;
    bool externalOn = false;
    bool externalDone = false;
    // Files in the mod save dir: the SPs exported to one once tested (and its variants checked, and the SPs
    // replaced by it), or imported from one at the level start.
    std::string exportTo;
    bool exported = false;
    std::string importFrom;
    bool checkSaved = false;  // at the level start: what an earlier run saved (SPs, versions, names)
    // The storage manager on a copy of a root (the player's SPs), through its buttons; nothing else.
    bool storageUI = false;
    std::string storageRoot;
    // At the level start: out of it, as a player leaves it; what stays of the root's folders.
    bool quit = false;
    // UI: the file dialogs through the buttons instead of renaming and the lists (tools/answer_dialogs.ps1).
    bool dialogs = false;
    // Moving SPs over to a new level version: the level updated in memory before it's entered (the real
    // one given back once the SPs are loaded); what the move-over stands on, logged; the version for the
    // level before the update taken back through the Versions list's way; that list, pictured.
    matjson::Value update;
    bool updated = false;
    bool keepUpdate = false;
    std::string realLevelString;
    int realLevelVersion = 0;
    bool probe = false;
    bool moveVersion = false;
    bool versionsUI = false;
    bool versionsUIDone = false;
    unsigned int waitFrom = 0;
    int waits = 0;
    // The level's Low Detail Mode as it was, given back at the end.
    Ref<GJGameLevel> level;
    std::optional<bool> lowDetailWas;
    // "meddle": after each restart from an SP the player is made a mini cube at 0.9, as Mega Hack's Smart StartPos
    // may make it (the mod puts it back, see undoOthersAtSpawn).
    bool meddle = false;
    bool logRestarts = false;  // "log_restarts:on": every restart, whoever made it (another mod's switcher too)
    // "resave": a level's string and version before the editor first saved it, given back at the end.
    struct Resaved {
        Ref<GJGameLevel> level;
        std::string string;
        int version = 0;
    };
    std::optional<Resaved> beforeResave;
    // A script ("actions"): steps run one after another, each logged (see nextAction).
    std::vector<std::string> actions;
    size_t actionAt = 0;
    bool scripted = false;
    bool started = false;         // the first step ran
    bool reentering = false;      // out of the level to enter it (or another) again: the test goes on
    enum class Wait { None, Steps, Placing, Playing } wait = Wait::None;
    bool placeQueued = false;     // a placing press waits for the frame: one SP a frame
    bool recordFirst = false;     // the first pass of a "place": hits and player modes by x
    std::vector<std::pair<float, std::string>> firstModes;  // x where the mode became this
    int waitAuto = -1;            // "at": the auto part step to wait for
    int waitAutoSteps = 0;
    std::vector<std::shared_ptr<StartPoint>> playList;  // "play": SPs to start from, in turn
    size_t playAt = 0;
    float handoffX = NAN;         // of the attempt being played, once handed over
    std::string handoffMode;
    std::vector<std::function<void()>> restores;  // settings changed by "setting", put back at the end
    // The asking GitHub for a newer version (smokeUpdate): the next main menu asks ("update_launch"), at that address;
    // the mod's version as the asking takes it ("update_version"); "Don't remind me" to be put back at the end.
    bool updateAtMenu = false;
    std::string updateUrl;
    std::optional<geode::VersionInfo> updateVersion;
    bool updateSkipKept = false;
    int referenceLevel = 0;       // the level the reference run is of: other levels get blind jumps
    // "foreign_players" (or "foreign:<n>" in a script, for the next level entered): as Globed with that many other
    // players in the level, two player objects each, made between the level's first two batches of objects.
    // "foreign_counter": false (or "foreign_counter:off"): they take IDs from the level's (storage::foreignCounter).
    int foreignPlayers = 0;
    // What GameObject::objectFromVector does, past the mod's own hook (SPCSmokeObjectProbe): "ofv:off" as asked,
    // "ofv:low" high detail objects left out all the same (as if the game or a mod kept that mode), "ofv:drop" every
    // second high detail object made comes back as none (some left out).
    std::string objectsMode = "off";
    // Of the level being entered (from 0 again once it's in, or left): frames between its batches, the player
    // objects made in them. Not by the PlayLayer's address: the next one often gets the same.
    int betweenBatches = 0;
    int foreignMade = 0;
    bool autoPartKept = false;  // the auto part's length as it was, put back at the end ("press")
    int barLeft = 0;
    int barSteps = 0;  // "bar:<steps>": the game's progress bar and percent logged at restarts and these steps after (BAR)
    // "click:<offset>" (or "click:none") before "from"/"fromx": in the next attempt from an SP no blind jumps, and a
    // click (jump held CLICK_STEPS steps) <offset> steps from the auto part's first jump press, ending the auto part
    // whatever the setting; it comes in the step after the auto part's input, as a click the game queued (or Click
    // Between Frames) does. The player's y and speed are logged each step near that jump (CLICK).
    struct Click {
        bool armed = false;
        bool press = false;
        int offset = 0;
        int step = -1;     // of the attempt, from the restart
        int jumpAt = -1;   // the auto part's first jump press
        int fixedAt = -1;  // "click_at:<step>": that auto part step instead
    } click;
    // Blind jumps miss most portals: with "steer_portals" the player is put at a portal's height just before
    // it (outside auto parts), so every mode of the level comes up.
    bool steer = false;
    std::vector<CCPoint> portals;  // by x
    // A watchdog: placing gives up when x stops growing (2.2 levels turn the gameplay, and x stands still),
    // and a step that waits too long ends the test, so the game never stays open on its own.
    float furthestX = 0;
    int stillSteps = 0;
    int idleSteps = 0;
};

constexpr int EXTERNAL_KEY_STEPS = 600;

// A key press and release passed on the way Geode passes on keyboard input (raw input on Windows): its
// event first, which keybinds listen to, then the game's keyboard dispatcher.
void pressKey(enumKeyCodes key) {
    for (bool down : {true, false}) {
        KeyboardInputData data(key, down ? KeyboardInputData::Action::Press : KeyboardInputData::Action::Release,
            {static_cast<uint64_t>(key), 0}, 0.0, KeyboardModifier::None);
        if (KeyboardInputEvent(key).send(data) == ListenerResult::Propagate) {
            CCKeyboardDispatcher::get()->dispatchKeyboardMSG(key, down, false, 0.0);
        }
    }
}

// One half of a press, the same way.
void sendKey(enumKeyCodes key, bool down) {
    KeyboardInputData data(key, down ? KeyboardInputData::Action::Press : KeyboardInputData::Action::Release,
        {static_cast<uint64_t>(key), 0}, 0.0, KeyboardModifier::None);
    if (KeyboardInputEvent(key).send(data) == ListenerResult::Propagate) {
        CCKeyboardDispatcher::get()->dispatchKeyboardMSG(key, down, false, 0.0);
    }
}

SmokeTest g_smoke;

// What the game asked of GameObject::objectFromVector for the level layer being made (SPCSmokeObjectProbe).
struct ObjectsAsked {
    PlayLayer* layer = nullptr;
    int calls = 0;
    int low = 0;           // asked to leave high detail objects out (Low Detail Mode)
    int none = 0;          // no object made
    int high = 0;          // high detail objects made
    int highAskedLow = 0;  // of those, dropped ("ofv:drop")
    int beforeInit = 0;    // calls before the layer's init returned
    bool initDone = false;
} g_objectsAsked;

void nextAction();

// What the player is: form, size, gravity, dual, mirror, speed ("ship+mini+upside@0.90").
std::string modeOf(PlayLayer* pl) {
    auto p = pl->m_player1;
    std::string m = p->m_isShip ? "ship" : p->m_isBird ? "ufo" : p->m_isBall ? "ball" : p->m_isDart ? "wave"
        : p->m_isRobot ? "robot" : p->m_isSpider ? "spider" : p->m_isSwing ? "swing" : "cube";
    if (p->m_vehicleSize < 1.f) m += "+mini";
    if (p->m_isUpsideDown) m += "+upside";
    if (pl->m_gameState.m_isDualMode) m += "+dual";
    if (pl->m_cameraFlip < 0.f) m += "+mirror";
    return fmt::format("{}@{:.2f}", m, p->m_playerSpeed);
}

// The first pass's mode at x.
std::string firstModeAt(float x) {
    auto const& modes = g_smoke.firstModes;
    auto it = std::upper_bound(modes.begin(), modes.end(), x, [](float x, auto const& e) { return x < e.first; });
    return it == modes.begin() ? "?" : std::prev(it)->second;
}

// Hits of the first attempt between two x.
int firstRunHits(float from, float to) {
    auto const& run = g_smoke.firstRun;
    auto at = [&](float x) {
        auto it = std::lower_bound(run.begin(), run.end(), x, [](auto const& e, float x) { return e.first < x; });
        return it == run.end() ? (run.empty() ? 0 : run.back().second) : it->second;
    };
    return at(to) - at(from);
}

std::filesystem::path smokeTestPath(std::string_view state) {
    return disk::saveDir() / fmt::format("smoketest{}.json", state);
}

std::vector<RefRow> loadReference(std::filesystem::path const& path) {
    std::vector<RefRow> rows;
    auto res = disk::readString(path);
    if (!res) {
        log::error("Smoke test: reference {}: {}", path, res.unwrapErr());
        return rows;
    }
    auto lines = geode::utils::string::split(res.unwrap(), "\n");
    if (lines.empty()) return rows;
    auto header = geode::utils::string::split(lines[0], ",");
    auto column = [&](std::string_view name) {
        auto it = std::find(header.begin(), header.end(), name);
        return it == header.end() ? -1 : static_cast<int>(it - header.begin());
    };
    int cx = column("x"), cy = column("y"), cv = column("yvel"), cr = column("rot"), ci = column("inputs");
    if (cx < 0 || cy < 0 || cv < 0 || cr < 0 || ci < 0) {
        log::error("Smoke test: reference {} lacks a column", path);
        return rows;
    }
    for (size_t i = 1; i < lines.size(); i++) {
        auto cells = geode::utils::string::split(lines[i], ",");
        if (static_cast<int>(cells.size()) <= ci) continue;
        RefRow r;
        r.x = std::strtof(cells[cx].c_str(), nullptr);
        r.y = std::strtof(cells[cy].c_str(), nullptr);
        r.yVel = std::strtod(cells[cv].c_str(), nullptr);
        r.rot = std::strtof(cells[cr].c_str(), nullptr);
        for (auto const& token : geode::utils::string::split(cells[ci], " ")) {
            // D1, U1, D1p2, ...: player 2 is left out.
            if (token.size() != 2 || (token[0] != 'D' && token[0] != 'U')) continue;
            r.inputs.push_back({token[1] - '0', token[0] == 'D'});
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

// Before a step: put the player on the reference row it has reached and press what the run pressed.
void followReference(PlayLayer* pl) {
    auto& t = g_smoke;
    auto const& ref = t.reference;
    auto p = pl->m_player1;
    float x = p->m_position.x + 0.01f;
    if (t.refIndex < 0) {
        // Join the run where the player is, without the inputs before it.
        auto it = std::upper_bound(ref.begin(), ref.end(), x, [](float x, RefRow const& r) { return x < r.x; });
        t.refIndex = std::max(0, static_cast<int>(it - ref.begin()) - 1);
    }
    while (t.refIndex + 1 < static_cast<int>(ref.size()) && ref[t.refIndex + 1].x <= x) {
        t.refIndex++;
        for (auto [button, down] : ref[t.refIndex].inputs) pl->handleButton(down, button, true);
    }
    auto const& r = ref[t.refIndex];
    p->m_position.y = r.y;
    p->setPositionY(r.y);
    p->m_yVelocity = r.yVel;
    p->setRotation(r.rot);
}

// An object of a level string ("1,8,2,105,3,15,...") with its y moved by `dy`.
std::string movedUp(std::string const& object, float dy) {
    auto parts = utils::string::split(object, ",");
    for (size_t i = 0; i + 1 < parts.size(); i += 2) {
        if (parts[i] == "3") parts[i + 1] = fmt::format("{}", utils::numFromString<float>(parts[i + 1]).unwrapOr(0.f) + dy);
    }
    return fmt::format("{}", fmt::join(parts, ","));
}

// The level as its author might update it, in memory only: objects of its string deleted ("delete": indices,
// which are m_objects ones: see smokeProbe), copies of one put in far above the level ("insert": {"at",
// "of", "copies"}, original indices), shifting those after them; the version raised ("bump", on by
// default). The real level comes back once the SPs are loaded (restoreSmokeUpdate).
void smokeUpdate(GJGameLevel* level, matjson::Value const& update) {
    auto raw = std::string(ZipUtils::decompressString(level->m_levelString, false, 0));
    auto parts = utils::string::split(raw, ";");
    if (parts.size() < 2) return log::error("Smoke test: update: no objects in the level string");
    std::vector<std::string> objects(parts.begin() + 1, parts.end());
    std::erase_if(objects, [](auto const& o) { return o.empty(); });
    std::set<size_t> gone;
    for (auto const& v : update["delete"]) gone.insert(static_cast<size_t>(v.asInt().unwrapOr(-1)));
    // Or by what they are: [id, x, y], every object like that.
    for (auto const& like : update["delete_like"]) {
        auto id = fmt::to_string(like[0].asInt().unwrapOr(0));
        auto x = static_cast<float>(like[1].asDouble().unwrapOr(0)), y = static_cast<float>(like[2].asDouble().unwrapOr(0));
        for (size_t i = 0; i < objects.size(); i++) {
            auto fields = utils::string::split(objects[i], ",");
            bool sameId = false, sameX = false, sameY = false;
            for (size_t k = 0; k + 1 < fields.size(); k += 2) {
                if (fields[k] == "1") sameId = fields[k + 1] == id;
                if (fields[k] == "2") sameX = std::abs(utils::numFromString<float>(fields[k + 1]).unwrapOr(NAN) - x) < 0.01f;
                if (fields[k] == "3") sameY = std::abs(utils::numFromString<float>(fields[k + 1]).unwrapOr(NAN) - y) < 0.01f;
            }
            if (sameId && sameX && sameY) gone.insert(i);
        }
    }
    std::vector<std::string> kept;
    for (size_t i = 0; i < objects.size(); i++) {
        if (!gone.contains(i)) kept.push_back(objects[i]);
    }
    if (update.contains("insert")) {
        auto const& insert = update["insert"];
        auto at = static_cast<size_t>(insert["at"].asInt().unwrapOr(0));
        auto of = static_cast<size_t>(insert["of"].asInt().unwrapOr(0));
        auto copies = static_cast<size_t>(insert["copies"].asInt().unwrapOr(1));
        size_t pos = 0;
        for (size_t i = 0; i < at && i < objects.size(); i++) pos += !gone.contains(i);
        if (of < objects.size()) kept.insert(kept.begin() + pos, copies, movedUp(objects[of], 30000.f));
    }
    // Objects of its own, as the level string has them ("1,31,2,600,3,105": a startpos at 600,105), at the end.
    for (auto const& v : update["add"]) {
        if (auto s = v.asString(); s.isOk()) kept.push_back(s.unwrap());
    }
    std::string joined = parts[0] + ";";
    for (auto const& o : kept) joined += o + ";";
    auto& t = g_smoke;
    t.realLevelString = level->m_levelString;
    t.realLevelVersion = level->m_levelVersion;
    t.updated = true;
    // "keep": the level stays updated till the end of the test (entered again, it's still so).
    t.keepUpdate = update["keep"].asBool().unwrapOr(false);
    level->m_levelString = ZipUtils::compressString(joined, false, 6, 0);
    if (update["bump"].asBool().unwrapOr(true)) level->m_levelVersion += 1;
    log::info("Smoke test: update: {} objects -> {}, version {} -> {}", objects.size(), kept.size(), t.realLevelVersion,
        level->m_levelVersion);
}

void restoreSmokeUpdate() {
    auto& t = g_smoke;
    if (!t.updated || !t.level) return;
    t.level->m_levelString = t.realLevelString;
    t.level->m_levelVersion = t.realLevelVersion;
    t.updated = false;
    log::info("Smoke test: update: the level is as it was");
}

// The mod's own counter for other mods' objects made between the level's batches of objects, on or off; on again
// at the end.
void smokeForeignCounter(bool on) {
    storage::foreignCounter(on);
    log::info("Smoke test: FOREIGN: the counter for other mods' objects while the level loads {}", on ? "on" : "off");
    if (!on) g_smoke.restores.push_back([] { storage::foreignCounter(true); });
}

GJGameLevel* smokeLevelFromFile(std::string const& name);

void startSmokeTest() {
    auto path = smokeTestPath("");
    std::error_code ec;
    if (g_smoke.active || !std::filesystem::exists(path, ec)) return;
    auto res = disk::readJson(path);
    std::filesystem::rename(path, smokeTestPath(".done"), ec);
    if (!res) {
        log::error("smoketest.json: {}", res.unwrapErr());
        return;
    }
    auto root = std::move(res).unwrap();
    int id = static_cast<int>(root["level"].asInt().unwrapOr(1));
    auto level = id < 100 ? GameLevelManager::get()->getMainLevel(id, false) : GameLevelManager::get()->getSavedLevel(id);
    // Or one only in memory, from a file (smokeLevelFromFile).
    if (auto file = root["level_file"].asString(); file.isOk()) level = smokeLevelFromFile(file.unwrap());
    // Or one of the player's own levels, by name.
    if (auto name = root["editor_level"].asString(); name.isOk()) {
        level = nullptr;
        for (auto local : CCArrayExt<GJGameLevel*>(LocalLevelManager::get()->m_localLevels)) {
            if (std::string(local->m_levelName) == name.unwrap()) {
                level = local;
                break;
            }
        }
    }
    if (!level || std::string(level->m_levelString).empty()) {
        log::error("Smoke test: level {} is not downloaded", id);
        return;
    }
    g_smoke = SmokeTest{};
    g_smoke.active = true;
    for (auto const& v : root["place_at_x"]) g_smoke.placeAtX.push_back(static_cast<float>(v.asDouble().unwrapOr(0)));
    std::sort(g_smoke.placeAtX.begin(), g_smoke.placeAtX.end());
    auto ref = root["reference"].asString();
    if (ref.isOk()) g_smoke.reference = loadReference(ref.unwrap());
    g_smoke.referenceLevel = level->m_levelID.value();
    // Its SPs go to a folder of their own; without SPs to place it tests the ones saved there.
    g_smoke.storageRoot = root["storage_root"].asString().unwrapOr("levels-smoketest");
    storage::setRoot(g_smoke.storageRoot);
    g_smoke.cleanup = root["cleanup"].asBool().unwrapOr(false);
    g_smoke.quit = root["quit"].asBool().unwrapOr(false);
    g_smoke.ui = root["ui"].asBool().unwrapOr(false);
    g_smoke.externalSeconds = static_cast<int>(root["external_seconds"].asInt().unwrapOr(0));
    // Letters and digits: "E,E,Q".
    for (auto const& key : geode::utils::string::split(root["external_keys"].asString().unwrapOr(""), ",")) {
        if (key.size() == 1 && std::isalnum(static_cast<unsigned char>(key[0]))) {
            g_smoke.externalKeys.push_back(static_cast<enumKeyCodes>(std::toupper(static_cast<unsigned char>(key[0]))));
        }
    }
    g_smoke.level = level;
    if (auto ldm = root["low_detail"].asBool(); ldm.isOk()) {
        log::info("Smoke test: Low Detail Mode {} -> {} (the level has the option: {})", level->m_lowDetailModeToggled,
            ldm.unwrap(), level->m_lowDetailMode);
        g_smoke.lowDetailWas = level->m_lowDetailModeToggled;
        level->m_lowDetailModeToggled = ldm.unwrap();
    }
    g_smoke.exportTo = root["export_to"].asString().unwrapOr("");
    g_smoke.importFrom = root["import_from"].asString().unwrapOr("");
    g_smoke.checkSaved = root["check_saved"].asBool().unwrapOr(false);
    // "storage_from" without the storage manager: the level's SPs (and the rest) from a copy, as the player's would be.
    bool copyStorage = root["storage_ui"].asBool().unwrapOr(false) || root.contains("storage_from");
    if (copyStorage) {
        auto dir = disk::saveDir();
        auto name = root["storage_root"].asString().unwrapOr("");
        auto from = root["storage_from"].asString().unwrapOr("levels");
        // Its copy is deleted from: never a root the player's SPs are in.
        if (name.starts_with("levels-smoketest")) {
            std::error_code ec;
            std::filesystem::remove_all(dir / name, ec);
            auto originals = dir / name;
            originals += "-2.2081";
            std::filesystem::remove_all(originals, ec);
            std::filesystem::copy(dir / from, dir / name, std::filesystem::copy_options::recursive, ec);
            log::info("Smoke test: storage: {} copied to {} ({})", from, name, ec ? ec.message() : "ok");
            g_smoke.storageUI = !ec && root["storage_ui"].asBool().unwrapOr(false);
        }
        else log::error("Smoke test: storage_from needs a storage_root of its own (levels-smoketest...)");
    }
    storage::dump2081(root["dump_2081"].asBool().unwrapOr(false));
    g_smoke.dialogs = root["dialogs"].asBool().unwrapOr(false);
    g_smoke.probe = root["probe"].asBool().unwrapOr(false);
    g_smoke.moveVersion = root["move_version"].asBool().unwrapOr(false);
    g_smoke.versionsUI = root["versions_ui"].asBool().unwrapOr(false);
    for (auto const& step : root["actions"]) {
        if (auto s = step.asString(); s.isOk()) g_smoke.actions.push_back(s.unwrap());
    }
    g_smoke.scripted = !g_smoke.actions.empty();
    g_smoke.steer = root["steer_portals"].asBool().unwrapOr(false);
    g_smoke.foreignPlayers = static_cast<int>(root["foreign_players"].asInt().unwrapOr(0));
    if (!root["foreign_counter"].asBool().unwrapOr(true)) smokeForeignCounter(false);
    if (root.contains("update")) smokeUpdate(level, root["update"]);
    if (g_smoke.placeAtX.empty() && !g_smoke.scripted) g_smoke.stepsLeft = 60;
    log::info("Smoke test: level {} \"{}\" ({} stars), {} SPs to place, reference of {} rows, cleanup {}, Russian {}, {} steps, "
        "block input {}, auto part {:.2f} s", id, level->m_levelName, level->m_stars.value(), g_smoke.placeAtX.size(),
        g_smoke.reference.size(), g_smoke.cleanup, text::russian(), g_smoke.actions.size(),
        Mod::get()->getSettingValue<bool>("block-input"), autoPartSeconds());
    CCDirector::get()->replaceScene(PlayLayer::scene(level, false));
}

constexpr char const* CAPELING_SWITCHER = "capeling.startpos_switcher";

// What another mod's switcher does: capeling's Startpos Switcher through its own keys if it's
// installed, otherwise the same steps by hand.
void foreignSwitch(PlayLayer* pl, int dir) {
    if (Loader::get()->getLoadedMod(CAPELING_SWITCHER)) {
        KeybindSettingPressedEventV3(CAPELING_SWITCHER, dir > 0 ? "rightSwitch" : "leftSwitch").send(Keybind(), true, false, 0.0);
        return;
    }
    StartPosObject* obj = dir > 0 && !g_session.sps.empty() ? g_session.sps.front()->object.data() : nullptr;
    pl->setActiveStartPosObject(obj);
    pl->resetLevel();
}

void logRestart(PlayLayer* pl, std::string_view what) {
    auto sp = spOf(pl->m_startPosObject);
    log::info("Smoke test: {}: {}, startpos {}, our checkpoint {}, auto part {}, test mode {}, percent {:.3f}{}", what,
        activeLabel(), sp ? fmt::format("of SP {}", sp->id) : (pl->m_startPosObject ? "of the level" : "none"),
        g_session.active && currentCheckpoint(pl) == g_session.active->cp ? "loaded" : "not loaded",
        g_play.sp ? fmt::format("of SP {}", g_play.sp->id) : "none", pl->m_isTestMode, pl->getCurrentPercent(),
        sp ? fmt::format(" (the SP's {:.3f}, by the level's time {:.3f})", sp->percent, startPosPercent(pl, objectPosition(*sp).x))
            : pl->m_startPosObject ? fmt::format(" (by the level's time {:.3f})", startPosPercent(pl, pl->m_startPosObject->getPositionX()))
            : "");
}

// Startpos switchers' "3/5" labels on screen (MegaHack's, at the bottom), and the SPs' objects: the
// switchers' lists grow by each one made, not by those that came back.
void logSwitchers(std::string_view when) {
    std::vector<std::string> labels;
    std::function<void(CCNode*)> walk = [&](CCNode* node) {
        if (auto label = typeinfo_cast<CCLabelBMFont*>(node)) {
            std::string_view s = label->getString() ? label->getString() : "";
            auto slash = s.find('/');
            auto digits = [](std::string_view part) {
                return !part.empty() && std::all_of(part.begin(), part.end(), [](char c) { return c >= '0' && c <= '9'; });
            };
            if (slash != std::string_view::npos && digits(s.substr(0, slash)) && digits(s.substr(slash + 1))) {
                labels.push_back(fmt::format("{}{}", s, label->isVisible() ? "" : " (hidden)"));
            }
        }
        if (!node->getChildren()) return;
        for (auto child : CCArrayExt<CCNode*>(node->getChildren())) walk(child);
    };
    if (auto scene = CCDirector::get()->getRunningScene()) walk(scene);
    // GD's own lists of startposes (2.2091), which other mods may take theirs from: all, and those of SPs.
    std::string lists = "no level";
    if (auto pl = PlayLayer::get()) {
        auto count = [](CCArray* a, bool sps) {
            if (!a) return std::string("none");
            int n = 0, ofSPs = 0;
            for (auto o : CCArrayExt<CCObject*>(a)) {
                n++;
                if (auto obj = typeinfo_cast<StartPosObject*>(o); obj && spOf(obj)) ofSPs++;
            }
            return sps ? fmt::format("{} ({} of SPs)", n, ofSPs) : fmt::format("{}", n);
        };
        // Its order: each one's x (r: a deleted SP's object set aside, h: the level's, hidden).
        auto order = [](CCArray* a) {
            std::vector<std::string> xs;
            if (a) {
                for (auto o : CCArrayExt<CCObject*>(a)) {
                    auto obj = typeinfo_cast<StartPosObject*>(o);
                    if (!obj) continue;
                    xs.push_back(fmt::format("{:.0f}{}", obj->getPositionX(),
                        isRetired(obj) ? "r" : storage::isHidden(obj) ? "h" : ""));
                }
            }
            return fmt::format("[{}]", fmt::join(xs, " "));
        };
        lists = fmt::format("m_startPosObjects {} {}, for the current mode {} {}", count(pl->m_startPosObjects, true),
            order(pl->m_startPosObjects), count(pl->getStartPosObjectsForCurrentMode(), true),
            order(pl->getStartPosObjectsForCurrentMode()));
    }
    log::info("Smoke test: switchers {}: labels [{}], {} SPs, {} objects made, {} deleted SPs' objects spare; {}", when,
        fmt::join(labels, ", "), g_session.sps.size(), g_session.objectsMade, g_session.retired.size(), lists);
}

// Other mods' ways in: how Blitzkrieg sees the SPs, another switcher picking an SP and the level start,
// and a press ending the auto part with control not blocked. Returns false once done.
bool smokeCompat(PlayLayer* pl) {
    auto& t = g_smoke;
    auto& sps = g_session.sps;
    switch (t.compat++) {
        case 0: {
            // Blitzkrieg makes its stages of the StartPosObjects in m_objects.
            std::vector<std::string> found;
            for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
                if (auto spo = typeinfo_cast<StartPosObject*>(obj)) {
                    auto sp = spOf(spo);
                    found.push_back(fmt::format("{:.2f}%{}", spo->getPositionX() / pl->m_levelLength * 100.f,
                        sp ? fmt::format(" (SP {}, {:.2f}%)", sp->id, sp->percent) : ""));
                }
            }
            log::info("Smoke test: startposes in the level: {} [{}], object ID {}, type {}, level length {:.1f}, timestamp {}",
                found.size(), fmt::join(found, ", "), sps.empty() ? 0 : sps.front()->object->m_objectID,
                sps.empty() ? -1 : static_cast<int>(sps.front()->object->m_objectType),
                pl->m_levelLength, pl->m_level->m_timestamp);
            foreignSwitch(pl, 1);
            logRestart(pl, "another switcher, forward");
            t.refIndex = -1;
            t.stepsLeft = (g_play.sp ? g_play.sp->handoff() : 0) + TAIL_STEPS + 100;
            t.phaseStartX = pl->m_player1->m_position.x;
            return true;
        }
        case 1: {
            log::info("Smoke test: that attempt, x {:.1f} to {:.1f}: {} hits, original run {}", t.phaseStartX,
                pl->m_player1->m_position.x, g_rec.hits, firstRunHits(t.phaseStartX, pl->m_player1->m_position.x));
            // An SP placed now goes first at the next restart, unless another switcher picks a startpos before
            // it, even the one it's on now (as the game's own switching does it, setActiveStartPosObject).
            if (sps.size() >= 2 && pl->m_startPosObject == sps.front()->object) {
                CheckpointObject* cp = sps.front()->cp;  // not a Ref: it would add a retain
                unsigned int before = cp->retainCount();
                choose(sps.back());
                pl->setActiveStartPosObject(nullptr);
                pl->setActiveStartPosObject(sps.front()->object);
                pl->resetLevel();
                logRestart(pl, "another switcher picks the startpos it was on, an SP placed before");
                log::info("Smoke test: retains of that SP's checkpoint: {} before, {} after", before, cp->retainCount());
            }
            foreignSwitch(pl, -1);
            logRestart(pl, "another switcher, back");
            t.refIndex = -1;
            t.stepsLeft = 100;
            return true;
        }
        case 2: {
            g_smokeTakeover = true;
            choose(sps.back(), true);
            t.takeoverAt = 50;
            t.base = sps.back()->spawnStep;
            t.refIndex = -1;
            pl->resetLevel();
            logRestart(pl, "takeover");
            t.phaseStartX = pl->m_player1->m_position.x;
            t.stepsLeft = sps.back()->handoff() + TAIL_STEPS + 100;
            return true;
        }
        default:
            log::info("Smoke test: takeover attempt, x {:.1f} to {:.1f}: {} hits, original run {}", t.phaseStartX,
                pl->m_player1->m_position.x, g_rec.hits, firstRunHits(t.phaseStartX, pl->m_player1->m_position.x));
            g_smokeTakeover = false;
            return false;
    }
}

void restoreSmokeLevel() {
    restoreSmokeUpdate();
    auto& t = g_smoke;
    if (t.level && t.lowDetailWas) t.level->m_lowDetailModeToggled = *t.lowDetailWas;
    t.lowDetailWas.reset();
    if (auto const& r = t.beforeResave) {
        r->level->m_levelString = r->string;
        r->level->m_levelVersion = r->version;
        log::info("Smoke test: resave: the level is as it was");
    }
    t.beforeResave.reset();
}

// What made a version, for the log.
char const* asideKind(storage::AsideFor why) {
    switch (why) {
        case storage::AsideFor::Replace: return "replaced";
        case storage::AsideFor::Delete: return "deleted";
        case storage::AsideFor::OtherLevelVersion: break;
    }
    return "old";
}

// Export and import: the SPs go to a file, which is checked against the level, then variants of it that
// must be refused (another level, mode, game or level version; damaged), then the file replaces the
// SPs (forced: they're the same SPs), and the next attempts start from the imported ones.
void smokeTransfer() {
    auto& t = g_smoke;
    auto dir = disk::saveDir();
    // UTF-8, as "open:" takes it (a std::string path would be read in the Windows code page).
    auto path = dir / std::filesystem::path(utils::string::utf8ToWide(t.exportTo));
    int packed = 0;
    auto exported = transfer::pack(g_session.sps, packed);
    if (exported.isErr()) {
        log::error("Smoke test: export failed: {}", exported.unwrapErr());
        return;
    }
    auto const& bytes = exported.unwrap();
    auto written = disk::writeBinarySafe(path, bytes);
    log::info("Smoke test: exported {} of {} SPs to {}: {} KB, written {}", packed, g_session.sps.size(), path,
        bytes.size() / 1024, written.isOk());
    auto check = [](std::string_view what, std::filesystem::path const& file) -> std::optional<transfer::Pack> {
        auto pack = transfer::open(file);
        if (pack.isErr()) {
            log::info("Smoke test: import of {}: refused: {}", what, pack.unwrapErr());
            return std::nullopt;
        }
        auto const& items = pack.unwrap().items;
        auto count = [&](auto pred) { return std::count_if(items.begin(), items.end(), pred); };
        log::info("Smoke test: import of {}: {} SPs, {} already here, {} repeated, {} near one, {} damaged, the level's own {}",
            what, items.size(), count([](auto const& i) { return i.here; }), count([](auto const& i) { return i.repeated; }),
            count([](auto const& i) { return i.nearby > 0; }), pack.unwrap().damaged, pack.unwrap().sameAsLevel);
        return std::move(pack).unwrap();
    };
    auto pack = check("the export", path);
    // The export again, changed on the way.
    auto variant = [&](std::string_view what, geode::Function<void(transfer::Raw&)> change) {
        auto raw = transfer::split(bytes);
        if (raw.isErr()) return log::error("Smoke test: no variant {}: {}", what, raw.unwrapErr());
        change(raw.unwrap());
        auto file = dir / "smoke-variant.spcreator";
        (void)disk::writeBinary(file, transfer::join(raw.unwrap()));
        check(what, file);
    };
    variant("another level", [](transfer::Raw& r) { r.manifest["level"]["key"] = "online-1"; });
    variant("Low Detail Mode", [](transfer::Raw& r) {
        r.manifest["level"]["key"] = r.manifest["level"]["key"].asString().unwrapOr("") + "-ldm";
    });
    variant("another game version", [](transfer::Raw& r) { r.manifest["level"]["identity"]["game"] = "2.2074"; });
    variant("another level version", [](transfer::Raw& r) {
        r.manifest["level"]["identity"]["version"] = r.manifest["level"]["identity"]["version"].asInt().unwrapOr(0) + 1;
    });
    variant("a newer format", [](transfer::Raw& r) { r.manifest["format"] = 3; });
    variant("one SP damaged", [](transfer::Raw& r) {
        if (!r.files.empty()) r.files[0][r.files[0].size() / 2] ^= 0x5a;
    });
    variant("an SP more than pack.json lists", [](transfer::Raw& r) {
        if (!r.files.empty()) r.files.push_back(r.files[0]);
    });
    // Whole, but the compressed SP file inside isn't right; and one SP as a file of before compression, the same.
    for (auto how : {"garbled", "cut", "trailing", "bigger", "smaller", "huge", "dense", "bomb", "older", "flat"}) {
        variant(fmt::format("one SP file {}", how), [how](transfer::Raw& r) {
            if (!r.files.empty()) r.files[0] = storage::variantOf(r.files[0], how);
        });
    }
    // More than a pack's SPs may unpack to: those past it aren't unpacked.
    variant("40 SP files unpacking to 32 MB each", [](transfer::Raw& r) {
        if (r.files.empty()) return;
        auto noise = storage::variantOf(r.files[0], "noise");
        auto entry = r.manifest["sps"][0];
        // SP files only (format 1 has no reserves).
        r.manifest["format"] = 1;
        r.files.assign(40, noise);
        auto list = matjson::Value::array();
        for (int i = 0; i < 40; i++) list.push(entry);
        r.manifest["sps"] = list;
    });
    for (auto [what, keep] : {std::pair{"cut off", 0.5}, std::pair{"not a file of the mod", 0.0}}) {
        auto file = dir / "smoke-variant.spcreator";
        ByteVector cut(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(bytes.size() * keep));
        if (keep == 0.0) cut.assign(4096, 0x41);
        (void)disk::writeBinary(file, cut);
        check(what, file);
    }
    {
        // pack.json nested a million deep: matjson would recurse until the stack runs out.
        ByteVector deep(bytes.begin(), bytes.begin() + 8);
        uint32_t size = 1000000;
        deep.insert(deep.end(), reinterpret_cast<uint8_t*>(&size), reinterpret_cast<uint8_t*>(&size) + 4);
        deep.insert(deep.end(), size, '[');
        auto file = dir / "smoke-variant.spcreator";
        (void)disk::writeBinary(file, deep);
        check("pack.json nested deep", file);
    }
    std::error_code ec;
    std::filesystem::remove(dir / "smoke-variant.spcreator", ec);
    if (!pack) return;
    auto ids = [] {
        std::vector<int> ids;
        for (auto const& sp : g_session.sps) ids.push_back(sp->id);
        return fmt::format("{} ({})", ids.size(), fmt::join(ids, ","));
    };
    auto versions = [] {
        std::vector<std::string> list;
        for (auto const& v : storage::versions()) {
            list.push_back(fmt::format("{}{}: {} SPs, {} KB, {}{}", disk::pathString(v.dir.filename()),
                v.name.empty() ? "" : fmt::format(" \"{}\"", v.name), v.sps, v.bytes / 1024, asideKind(v.why),
                v.fits ? "" : ", doesn't fit"));
        }
        return fmt::format("{} [{}]", list.size(), fmt::join(list, "; "));
    };
    auto all = [](transfer::Pack const& p) { return std::vector<bool>(p.items.size(), true); };
    logSwitchers("before replacing");
    // The file in place of the level's SPs, the same ones: they go to a version, and come in again.
    auto result = transfer::take(*pack, all(*pack), core::Replace::SaveVersion);
    log::info("Smoke test: replaced by the import, saving a version: {} added, {} failed, {} not gone, SPs now {}, versions {}",
        result.added, result.failed, result.notMoved, ids(), versions());
    auto level = storage::level();
    auto list = storage::versions();
    if (!level || list.empty()) return log::error("Smoke test: no version");
    // The last one deleted: the version brings it back.
    if (g_session.sps.size() == 3) {
        // A copy: removing takes the SP out of the vector the reference would point into.
        auto last = g_session.sps.back();
        removeSP(PlayLayer::get(), last);
        auto version = transfer::openVersion(list.front());
        if (version.isErr()) return log::error("Smoke test: the version refused: {}", version.unwrapErr());
        auto const& items = version.unwrap().items;
        log::info("Smoke test: the version: {} SPs, {} already here, the level's own {}", items.size(),
            std::count_if(items.begin(), items.end(), [](auto const& i) { return i.here; }), version.unwrap().sameAsLevel);
        auto added = transfer::take(version.unwrap(), all(version.unwrap()), core::Replace::No);
        log::info("Smoke test: the version added: {} added, SPs now {}", added.added, ids());
        auto again = transfer::openVersion(list.front());
        if (again.isErr()) return log::error("Smoke test: the version refused: {}", again.unwrapErr());
        log::info("Smoke test: the version again: the level's own {}", again.unwrap().sameAsLevel);
        // In place of the level's, deleting them: no other version.
        auto replaced = transfer::take(again.unwrap(), all(again.unwrap()), core::Replace::Delete);
        log::info("Smoke test: replaced by the version, deleting: {} added, {} not gone, SPs now {}, versions {}", replaced.added,
            replaced.notMoved, ids(), versions());
    }
    // Deleting the level's SPs while one of the new ones fails: they're saved instead.
    if (!g_session.sps.empty()) {
        auto file = storage::fileOf(*g_session.sps.front());
        ByteVector junk(4096, 0x41);
        if (file.isOk()) {
            auto partly = core::import({{file.unwrap(), ""}, {junk, ""}}, core::Replace::Delete);
            log::info("Smoke test: deleting with one of two failing (the same SPs as the version): {} added, {} failed, saved {}, "
                "in a version already {}, SPs now {}, versions {}", partly.added, partly.failed, partly.saved, partly.existing,
                ids(), versions());
        }
    }
    // Saving SPs a version has already makes no copy: that one goes up, its name kept. Not when a name of
    // theirs differs, or that version's copy is damaged.
    auto saveAgain = [&](std::string_view what) {
        auto again = transfer::take(*pack, all(*pack), core::Replace::SaveVersion);
        log::info("Smoke test: {}: {} added, saved {}, in a version already {}, SPs now {}, versions {}", what, again.added,
            again.saved, again.existing, ids(), versions());
    };
    if (auto named = storage::versions(); !named.empty()) {
        log::info("Smoke test: version renamed: {}, versions {}", storage::renameVersion(named.front(), "Smoke версия"), versions());
    }
    saveAgain("the file in place of 1 SP");
    if (!g_session.sps.empty()) core::rename(g_session.sps.front(), "Named");
    saveAgain("the file in place of the same SPs, one named");
    saveAgain("the file in place of the same SPs");
    if (auto newest = storage::versions(); !newest.empty()) {
        std::error_code ec3;
        for (auto it = std::filesystem::directory_iterator(newest.front().dir, ec3); !ec3 && it != std::filesystem::directory_iterator();
             it.increment(ec3)) {
            if (it->path().extension() != ".spc") continue;
            auto bytes = disk::readBinary(it->path());
            if (bytes.isOk() && !bytes.unwrap().empty()) {
                bytes.unwrap()[bytes.unwrap().size() / 2] ^= 0x5a;
                (void)disk::writeBinary(it->path(), bytes.unwrap());
                log::info("Smoke test: damaged {} of {}", it->path().filename(), newest.front().dir.filename());
            }
            break;
        }
    }
    saveAgain("the file in place of the same SPs, the version's copy damaged");
    list = storage::versions();
    if (list.empty()) return log::error("Smoke test: no version");
    // One made for another version of the level: listed, refused, deleted like the others.
    std::error_code ec2;
    auto old = list.front().dir.parent_path() / (level->key + "-old-1000000000");
    std::filesystem::create_directories(old, ec2);
    auto identity = level->identity;
    identity["version"] = identity["version"].asInt().unwrapOr(0) + 1;
    (void)disk::writeString(old / "level.json", identity.dump());
    for (auto it = std::filesystem::directory_iterator(list.front().dir, ec2); !ec2 && it != std::filesystem::directory_iterator();
         it.increment(ec2)) {
        if (it->path().extension() == ".spc") {
            std::filesystem::copy_file(it->path(), old / it->path().filename(), ec2);
            break;
        }
    }
    log::info("Smoke test: with one for another level version: versions {}", versions());
    for (auto const& v : storage::versions()) {
        if (v.fits) continue;
        auto refused = transfer::openVersion(v);
        log::info("Smoke test: opening it: {}", refused.isErr() ? refused.unwrapErr() : std::string("opened"));
    }
    // Never the level's own folder.
    storage::Version own;
    own.dir = list.front().dir.parent_path() / level->key;
    log::info("Smoke test: deleting the level's own folder as a version: {}, it's there {}", storage::removeVersion(own),
        std::filesystem::exists(own.dir / "level.json", ec2));
    int removed = 0;
    for (auto const& v : storage::versions()) removed += storage::removeVersion(v);
    log::info("Smoke test: deleted {} versions, versions now {}, folders there {} {}", removed, versions(),
        std::filesystem::exists(list.front().dir, ec2), std::filesystem::exists(old, ec2));
    logSwitchers("after replacing");
}

// At the level start, after a run that saved SPs and versions: what came back, and a version that holds the
// level's SPs again is found as such (it's all on disk: nothing of the last visit is left in memory).
void smokeCheckSaved() {
    auto describe = [] {
        std::vector<std::string> sps, list;
        for (auto const& sp : g_session.sps) sps.push_back(fmt::format("{} \"{}\" {:.1f}%", sp->id, sp->name, sp->percent));
        for (auto const& v : storage::versions()) {
            std::vector<std::string> names;
            if (auto files = storage::readVersion(v); files.isOk()) {
                for (auto const& f : files.unwrap()) names.push_back(fmt::format("\"{}\"", f.name));
            }
            list.push_back(fmt::format("{} \"{}\": {} SPs [{}]{}", disk::pathString(v.dir.filename()), v.name, v.sps,
                fmt::join(names, ", "), v.fits ? "" : ", doesn't fit"));
        }
        return fmt::format("SPs [{}], versions {} [{}]", fmt::join(sps, ", "), list.size(), fmt::join(list, "; "));
    };
    log::info("Smoke test: saved before: {}", describe());
    auto list = storage::versions();
    if (list.empty()) return log::error("Smoke test: no version saved before");
    auto all = [](transfer::Pack const& p) { return std::vector<bool>(p.items.size(), true); };
    auto version = transfer::openVersion(list.front());
    if (version.isErr()) return log::error("Smoke test: the version refused: {}", version.unwrapErr());
    auto put = transfer::take(version.unwrap(), all(version.unwrap()), core::Replace::Delete);
    log::info("Smoke test: the version in place of the SPs: {} added, {}", put.added, describe());
    auto again = transfer::openVersion(storage::versions().front());
    if (again.isErr()) return log::error("Smoke test: the version refused: {}", again.unwrapErr());
    auto saved = transfer::take(again.unwrap(), all(again.unwrap()), core::Replace::SaveVersion);
    log::info("Smoke test: saving them again: saved {}, in a version already {}, {}", saved.saved, saved.existing, describe());
}

// At the level start: SPs from a file, as on another computer.
void smokeImport() {
    auto path = disk::saveDir() / std::filesystem::path(utils::string::utf8ToWide(g_smoke.importFrom));
    auto pack = transfer::open(path);
    if (pack.isErr()) return log::error("Smoke test: import of {} refused: {}", path, pack.unwrapErr());
    std::vector<bool> picked;
    for (auto const& item : pack.unwrap().items) picked.push_back(!item.here && !item.repeated);
    auto result = transfer::take(pack.unwrap(), picked, core::Replace::No);
    log::info("Smoke test: imported from {}: {} added, {} failed, {} SPs now", path, result.added, result.failed,
        g_session.sps.size());
}

// Last changed first: a setting changed twice ends as it was before both.
void restoreSmokeSettings() {
    auto& restores = g_smoke.restores;
    for (auto it = restores.rbegin(); it != restores.rend(); ++it) (*it)();
    restores.clear();
}

void finishSmokeTest() {
    saveUnsaved();
    restoreSmokeLevel();
    restoreSmokeSettings();
    if (g_smoke.cleanup) storage::removeAll();
    log::info("Smoke test done");
    geode::utils::game::exit(false);
}

// "step_probe:<tag>": the next steps as the game passes them (dt, half tick, last tick of the frame), and how
// many steps and how much level time go by in a second of the clock (probeStep).
struct StepProbe {
    std::string tag;
    int left = 0;
    int stepAt = 0;
    double levelTimeAt = 0;
    std::chrono::steady_clock::time_point at;
} g_stepProbe;

void logListsFit(std::string const& when);

// What's on screen, overlays (notifications) included, as <mod save dir>/<name>.
void captureScreen(std::string const& name) {
    auto director = CCDirector::get();
    auto size = director->getWinSize();
    // With a stencil buffer: lists are cut to their size by a clipping node, which draws its stencil without one.
    auto rt = CCRenderTexture::create(static_cast<int>(size.width), static_cast<int>(size.height), kCCTexture2DPixelFormat_RGBA8888,
        0x88F0 /* GL_DEPTH24_STENCIL8 */);
    // The texture has the content scale's pixels per point, the game draws into it with the window's: scaled down by
    // their ratio, the whole screen fits it (from its bottom left corner).
    float fit = director->getContentScaleFactor() / CCEGLView::get()->getScaleX();
    rt->begin();
    kmGLPushMatrix();
    kmGLScalef(fit, fit, 1.f);
    director->getRunningScene()->visit();
    OverlayManager::get()->visit();
    kmGLPopMatrix();
    rt->end();
    auto image = rt->newCCImage(true);
    auto path = disk::saveDir() / name;
    bool ok = image && image->saveToFile(disk::pathString(path).c_str(), false);
    CC_SAFE_RELEASE(image);
    log::info("Smoke test: screen saved to {}: {}", path, ok);
    logListsFit(name);
}

// Touch priorities of the popups on screen, the top one last: menus of the popups below it must come after
// its own layer (a higher number), or they'd take clicks meant for it.
void logTouchPriorities(std::string_view when) {
    std::vector<FLAlertLayer*> popups;
    for (auto child : CCArrayExt<CCNode*>(CCScene::get()->getChildren())) {
        if (auto popup = typeinfo_cast<FLAlertLayer*>(child)) popups.push_back(popup);
    }
    if (popups.empty()) return;
    auto priority = [](CCTouchDelegate* d) {
        auto handler = CCTouchDispatcher::get()->findHandler(d);
        return handler ? handler->getPriority() : INT_MAX;
    };
    int top = priority(popups.back());
    bool fine = true;
    std::vector<std::string> parts;
    for (size_t i = 0; i < popups.size(); i++) {
        int low = INT_MAX, high = INT_MIN;
        std::function<void(CCNode*)> walk = [&](CCNode* node) {
            if (!node->getChildren()) return;
            for (auto child : CCArrayExt<CCNode*>(node->getChildren())) {
                if (auto menu = typeinfo_cast<CCMenu*>(child)) {
                    low = std::min(low, priority(menu));
                    high = std::max(high, priority(menu));
                }
                walk(child);
            }
        };
        walk(popups[i]);
        if (i + 1 < popups.size() && low <= top) fine = false;
        parts.push_back(fmt::format("{} {} (menus {} to {})", typeid(*popups[i]).name(), priority(popups[i]), low, high));
    }
    log::info("Smoke test: touch priorities {}: {}: {}", when, fine ? "fine" : "a popup below takes clicks", fmt::join(parts, "; "));
}

void pressButton(std::string_view id) {
    auto node = CCScene::get()->getChildByIDRecursive(id);
    auto item = typeinfo_cast<CCMenuItemSpriteExtra*>(node);
    auto button = typeinfo_cast<Button*>(node);
    auto toggler = typeinfo_cast<CCMenuItemToggler*>(node);
    log::info("Smoke test: pressing {}: {}", id, item || button || toggler ? "found" : "not there");
    if (item) item->activate();
    if (button) button->activate();
    if (toggler) toggler->activate();
}

// A tap where a player's finger goes, through the game's touch dispatcher: it gets to the button only if the
// button takes touches there (a menu's item or a Button, not under a popup). Pressing calls the button itself.
void tapButton(std::string_view id) {
    auto node = CCScene::get()->getChildByIDRecursive(id);
    if (!node) return log::info("Smoke test: tapping {}: not there", id);
    auto at = node->convertToWorldSpace({node->getContentWidth() / 2, node->getContentHeight() / 2});
    log::info("Smoke test: tapping {} at {:.0f},{:.0f}", id, at.x, at.y);
    auto ui = CCDirector::get()->convertToUI(at);
    Ref<CCTouch> touch = new CCTouch();
    touch->release();
    touch->setTouchInfo(0, ui.x, ui.y);
    // A set for each event, as the game's window makes them: the handler that takes the touch takes it out of the set.
    auto touches = [&touch] {
        auto set = CCSet::create();
        set->addObject(touch);
        return set;
    };
    auto dispatcher = CCDirector::get()->getTouchDispatcher();
    dispatcher->touchesBegan(touches(), nullptr);
    // Who took it: a swallowing handler above the button takes it from the button.
    std::vector<std::string> takers;
    for (auto handler : CCArrayExt<CCTargetedTouchHandler*>(dispatcher->m_pTargetedHandlers)) {
        if (!handler->getClaimedTouches()->containsObject(touch)) continue;
        auto delegate = handler->getDelegate();
        auto node = dynamic_cast<CCNode*>(delegate);
        takers.push_back(fmt::format("{} \"{}\" (priority {})", typeid(*delegate).name(), node ? node->getID() : "",
            handler->getPriority()));
    }
    auto got = touch->getLocation();
    log::info("Smoke test: tap at {:.0f},{:.0f} for the game, taken by {}", got.x, got.y,
        takers.empty() ? std::string("nothing") : fmt::format("{}", fmt::join(takers, ", ")));
    dispatcher->touchesEnded(touches(), nullptr);
}

// The scrolling lists on screen as a player sees them: each one inside its popup, and its rows' parts across it
// (whatever sticks out at a side is cut off). Logged with each screenshot.
void logListsFit(std::string const& when) {
    auto rectOf = [](CCNode* node) {
        auto a = node->convertToWorldSpace({0.f, 0.f});
        auto b = node->convertToWorldSpace({node->getContentWidth(), node->getContentHeight()});
        return CCRect(std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x), std::abs(b.y - a.y));
    };
    auto within = [](CCRect const& part, CCRect const& box) {
        return part.getMinX() >= box.getMinX() - 1.f && part.getMaxX() <= box.getMaxX() + 1.f &&
            part.getMinY() >= box.getMinY() - 1.f && part.getMaxY() <= box.getMaxY() + 1.f;
    };
    std::vector<ScrollLayer*> lists;
    std::function<void(CCNode*)> find = [&](CCNode* node) {
        if (auto list = typeinfo_cast<ScrollLayer*>(node)) lists.push_back(list);
        for (auto child : CCArrayExt<CCNode*>(node->getChildren())) find(child);
    };
    find(CCScene::get());
    auto win = CCDirector::get()->getWinSize();
    for (auto list : lists) {
        if (!nodeIsVisible(list)) continue;
        auto box = rectOf(list);
        FLAlertLayer* popup = nullptr;
        for (auto up = list->getParent(); up && !popup; up = up->getParent()) popup = typeinfo_cast<FLAlertLayer*>(up);
        auto frame = popup && popup->m_mainLayer ? rectOf(popup->m_mainLayer) : CCRect(0.f, 0.f, win.width, win.height);
        bool inside = within(box, frame);
        // Rows, the plain nodes and menus in them and what those hold; labels and buttons as they are.
        int parts = 0, out = 0;
        std::string firstOut;
        std::function<void(CCNode*)> check = [&](CCNode* node) {
            if (!node->isVisible()) return;
            if (node->getContentWidth() > 0.f) {
                parts++;
                auto r = rectOf(node);
                if (r.getMinX() < box.getMinX() - 1.f || r.getMaxX() > box.getMaxX() + 1.f) {
                    if (out++ == 0) firstOut = fmt::format("{} \"{}\" {:.0f} to {:.0f}", typeid(*node).name(), node->getID(),
                        r.getMinX(), r.getMaxX());
                }
            }
            if (typeid(*node) != typeid(CCNode) && !typeinfo_cast<CCMenu*>(node)) return;
            for (auto child : CCArrayExt<CCNode*>(node->getChildren())) check(child);
        };
        int rows = 0;
        for (auto row : CCArrayExt<CCNode*>(list->m_contentLayer->getChildren())) {
            rows++;
            check(row);
        }
        auto line = fmt::format("list \"{}\" {}: {:.0f},{:.0f} to {:.0f},{:.0f}, in its {} {}; {} rows, {} of {} parts across it{}",
            list->getID(), when, box.getMinX(), box.getMinY(), box.getMaxX(), box.getMaxY(), popup ? "popup" : "screen",
            inside ? "yes" : "NO", rows, parts - out, parts, out ? ", first out: " + firstOut : std::string());
        if (inside && out == 0) log::info("Smoke test: {}", line);
        else log::error("Smoke test: {}", line);
    }
}

void afterFrames(int frames, std::function<void()> then);

// The end of the UI part: in a script, its popups closed and the game going on, then the next step.
void smokeUIDone() {
    if (!g_smoke.scripted) return finishSmokeTest();
    std::vector<FLAlertLayer*> popups;
    for (auto child : CCArrayExt<CCNode*>(CCScene::get()->getChildren())) {
        if (auto popup = typeinfo_cast<FLAlertLayer*>(child)) popups.push_back(popup);
    }
    for (size_t i = popups.size(); i-- > 0;) popups[i]->keyBackClicked();
    afterFrames(10, [] {
        if (auto pause = CCScene::get()->getChildByType<PauseLayer>(0)) pause->onResume(nullptr);
        afterFrames(30, nextAction);
    });
}

// The mod's UI, one step every half second: a notification, the pause menu, the SP list, renaming.
void smokeUI(int stage) {
    auto pl = PlayLayer::get();
    if (!pl) return finishSmokeTest();
    auto& sps = g_session.sps;
    auto next = [stage](float delay = 0.6f) {
        CCScene::get()->runAction(CCSequence::create(CCDelayTime::create(delay),
            CallFuncExt::create([stage] { smokeUI(stage + 1); }), nullptr));
    };
    auto pause = CCScene::get()->getChildByType<PauseLayer>(0);
    // The notification's labels, for when a picture shows no text.
    auto describeNotice = [] {
        if (!g_notice) return;
        std::vector<CCLabelBMFont*> labels;
        std::function<void(CCNode*)> collect = [&](CCNode* node) {
            if (!node->getChildren()) return;
            for (auto child : CCArrayExt<CCNode*>(node->getChildren())) {
                if (auto label = typeinfo_cast<CCLabelBMFont*>(child)) labels.push_back(label);
                collect(child);
            }
        };
        collect(g_notice);
        // Its box against the screen: it has to fit.
        if (auto bg = g_notice->getChildByType<NineSlice>(0)) {
            auto from = bg->convertToWorldSpace({0.f, 0.f});
            auto to = bg->convertToWorldSpace({bg->getContentWidth(), bg->getContentHeight()});
            log::info("Smoke test: notice box x {:.0f} to {:.0f} of a screen {:.0f} wide", from.x, to.x,
                CCDirector::get()->getWinSize().width);
        }
        for (auto label : labels) {
            auto size = label->getScaledContentSize();
            log::info("Smoke test: notice label \"{}\" font {} visible {} opacity {} displayed {} size {:.1f}x{:.1f}",
                label->getString(), label->getFntFile(), label->isVisible(), label->getOpacity(),
                label->getDisplayedOpacity(), size.width, size.height);
        }
    };
    switch (stage) {
        case 0:
            // The longest kind: it has to fit the screen.
            notify(NotificationIcon::Warning, Msg::SPsWithoutLowDetail);
            return next(0.5f);
        case 1:
            describeNotice();
            captureScreen("smoke-notice-en.png");
            if (!sps.empty()) {
                // The SP's object should stay unseen in front of the player.
                core::rename(sps.front(), "Корабль ship");
                choose(sps.front(), true);
                pl->resetLevel();
            }
            notify(NotificationIcon::Success, Msg::Placed, labelOf(sps.empty() ? nullptr : sps.front()));
            // In the mod's own label too.
            notify("Твои SP здесь — без Low Detail Mode: выключи его, и ещё длиннее, чем бывает", NotificationIcon::Warning);
            return next(0.5f);
        case 2:
            describeNotice();
            captureScreen("smoke-notice.png");
            g_smoke.pausing = true;
            pl->pauseGame(false);
            g_smoke.pausing = false;
            return next();
        case 3:
            captureScreen("smoke-pause.png");
            logSwitchers("in the pause menu");
            if (auto btn = pause ? pause->getChildByIDRecursive("sp-list-button"_spr) : nullptr) {
                auto at = btn->getParent()->convertToWorldSpace(btn->getPosition());
                auto size = CCDirector::get()->getWinSize();
                log::info("Smoke test: SP list button at {:.0f},{:.0f} of {:.0f}x{:.0f}, visible {}", at.x, at.y, size.width,
                    size.height, btn->isVisible());
            }
            else log::warn("Smoke test: no SP list button in the pause menu");
            if (!pause) log::error("Smoke test: no pause menu");
            tapButton("sp-list-button"_spr);
            return next();
        case 4:
            if (CCScene::get()->getChildByIDRecursive("sp-rows"_spr)) log::info("Smoke test: the SP list opened by a tap");
            else {
                log::error("Smoke test: a tap on the SP list button opened nothing");
                if (pause) splist::open(pause);
            }
            captureScreen("smoke-list.png");
            if (g_smoke.dialogs) return smokeUI(20);
            if (!sps.empty()) splist::openRename(sps.front());
            return next();
        case 5: {
            // Typing goes through the IME dispatcher, as keyboard text does: does the name field take Cyrillic?
            auto input = findFirstChildRecursive<TextInput>(CCScene::get(), [](auto) { return true; });
            if (input) {
                input->setString("");
                input->focus();
                std::string typed = "Жёлтый ship 2";
                CCIMEDispatcher::sharedDispatcher()->dispatchInsertText(typed.c_str(), static_cast<int>(typed.size()), KEY_None);
                log::info("Smoke test: typed \"{}\" into the name field, it holds \"{}\"", typed, std::string(input->getString()));
            }
            else log::warn("Smoke test: no name field");
            return next(0.3f);
        }
        case 6:
            captureScreen("smoke-rename.png");
            pressButton("save-name-button"_spr);
            splist::openExport();
            return next();
        case 7: {
            captureScreen("smoke-export.png");
            // The SPs of an earlier test, placed at the same x: close to these, or the same.
            auto pack = transfer::open(disk::saveDir() / "smoke-export.spcreator");
            if (pack.isOk()) splist::openImport(std::move(pack).unwrap());
            else log::warn("Smoke test: no import list: {}", pack.unwrapErr());
            return next();
        }
        case 8:
            captureScreen("smoke-import.png");
            pressButton("replace-all-button"_spr);
            return next();
        case 9:
            captureScreen("smoke-replace.png");
            g_lastNotice.clear();
            pressButton("save-and-replace-button"_spr);
            return next();
        case 10:
            log::info("Smoke test: replaced: notice \"{}\", {} SPs", g_lastNotice, sps.size());
            describeNotice();
            pressButton("versions-button"_spr);
            return next();
        case 11:
            captureScreen("smoke-versions.png");
            pressButton(fmt::format("{}/rename-version-0", Mod::get()->getID()));
            return next();
        case 12: {
            auto input = findFirstChildRecursive<TextInput>(CCScene::get(), [](auto) { return true; });
            if (input) input->setString("Перед концовкой (ship)");
            else log::warn("Smoke test: no name field");
            captureScreen("smoke-rename-version.png");
            pressButton("save-name-button"_spr);
            return next();
        }
        case 13: {
            auto list = storage::versions();
            log::info("Smoke test: version renamed in the list: \"{}\"", list.empty() ? std::string("none") : list.front().name);
            captureScreen("smoke-versions-named.png");
            pressButton(fmt::format("{}/open-version-0", Mod::get()->getID()));
            return next();
        }
        case 14:
            captureScreen("smoke-version.png");
            logTouchPriorities("with a version open");
            // The popups below rebuild their lists meanwhile.
            pressButton("add-button"_spr);
            return next();
        case 15: {
            logTouchPriorities("after adding from the version");
            // A delete confirmation that runs out under the next popup rebuilds the list below it.
            pressButton(fmt::format("{}/delete-version-0", Mod::get()->getID()));
            pressButton(fmt::format("{}/open-version-0", Mod::get()->getID()));
            return next(3.2f);
        }
        case 16: {
            logTouchPriorities("after a delete confirmation ran out below");
            // Back to the SP list (the first popup): it rebuilds once on top.
            std::vector<FLAlertLayer*> above;
            for (auto child : CCArrayExt<CCNode*>(CCScene::get()->getChildren())) {
                if (auto popup = typeinfo_cast<FLAlertLayer*>(child)) above.push_back(popup);
            }
            for (size_t i = above.size(); i-- > 1;) above[i]->keyBackClicked();
            return next();
        }
        case 17: {
            logTouchPriorities("back at the SP list");
            auto popup = CCScene::get()->getChildByType<FLAlertLayer>(0);
            auto list = popup ? findFirstChildRecursive<ScrollLayer>(popup, [](auto) { return true; }) : nullptr;
            log::info("Smoke test: SP list rows: {} for {} SPs", list ? list->m_contentLayer->getChildrenCount() : 0, sps.size());
            captureScreen("smoke-list-end.png");
            logSwitchers("at the end");
            return smokeUIDone();
        }
        // The file dialogs through the buttons, as a player goes: export the SPs, then import that file (all
        // of it already here). tools/answer_dialogs.ps1 fills the dialogs in, from outside the game.
        case 20:
            pressButton("export-button"_spr);
            return next();
        case 21:
            g_lastNotice.clear();
            pressButton("export-picked-button"_spr);
            g_smoke.waitFrom = CCDirector::get()->getTotalFrames();
            return smokeUI(22);
        case 22:
        case 24: {
            // The game goes on while the dialog is open: frames keep coming.
            bool done = g_lastNotice == (stage == 22 ? text::format(Msg::Exported, sps.size()) : std::string(text::tr(Msg::AllAlreadyHere)));
            if (!done && ++g_smoke.waits < 120) {
                CCScene::get()->runAction(CCSequence::create(CCDelayTime::create(0.25f),
                    CallFuncExt::create([stage] { smokeUI(stage); }), nullptr));
                return;
            }
            log::info("Smoke test: dialog {}: {} after {} frames, notice \"{}\"", stage == 22 ? "export" : "import",
                done ? "done" : "timed out", CCDirector::get()->getTotalFrames() - g_smoke.waitFrom, g_lastNotice);
            g_smoke.waits = 0;
            if (stage == 24) {
                int open = 0;
                for (auto child : CCArrayExt<CCNode*>(CCScene::get()->getChildren())) {
                    open += typeinfo_cast<FLAlertLayer*>(child) != nullptr;
                }
                log::info("Smoke test: after the import: {} popups open, SP list {}, {} SPs", open,
                    CCScene::get()->getChildByIDRecursive("import-button"_spr) ? "there" : "gone", sps.size());
                captureScreen("smoke-dialog.png");
                return smokeUIDone();
            }
            return next();
        }
        case 23:
            g_lastNotice.clear();
            pressButton("import-button"_spr);
            // A second press while the dialog is open opens no other.
            pressButton("import-button"_spr);
            g_smoke.waitFrom = CCDirector::get()->getTotalFrames();
            return smokeUI(24);
    }
}

// Frames go on across scenes, unlike a scene's actions.
void afterFrames(int frames, std::function<void()> then) {
    Loader::get()->queueInMainThread([frames, then = std::move(then)]() mutable {
        if (frames <= 0) return then();
        afterFrames(frames - 1, std::move(then));
    });
}

void pressToggle(std::string_view id) {
    auto toggler = typeinfo_cast<CCMenuItemToggler*>(CCScene::get()->getChildByIDRecursive(id));
    log::info("Smoke test: ticking {}: {}", id, toggler ? "found" : "not there");
    if (toggler) toggler->activate();
}

std::string describeStorage() {
    std::vector<std::string> parts;
    for (auto const& l : storage::storedLevels()) {
        parts.push_back(fmt::format("{} \"{}\"{}{}: {} SPs, {} KB; {} versions, {} KB", l.key, l.name, l.lowDetail ? " LDM" : "",
            l.open ? " (open)" : "", l.sps, l.spBytes / 1024, l.versions.size(), l.versionBytes / 1024));
    }
    return fmt::format("{} [{}]", parts.size(), fmt::join(parts, "; "));
}

std::vector<std::string> storageFolders(std::string const& name = g_smoke.storageRoot) {
    std::vector<std::string> names;
    std::error_code ec;
    auto root = disk::saveDir() / name;
    for (auto it = std::filesystem::directory_iterator(root, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        names.push_back(disk::pathString(it->path().filename()));
    }
    std::sort(names.begin(), names.end());
    return names;
}

// Index in the storage list (biggest first) of the first level `pred` takes, -1 if none.
template <class F>
int storageIndex(F pred) {
    auto levels = storage::storedLevels();
    for (size_t i = 0; i < levels.size(); i++) {
        if (pred(levels[i])) return static_cast<int>(i);
    }
    return -1;
}

void closeTopPopup() {
    FLAlertLayer* top = nullptr;
    for (auto child : CCArrayExt<CCNode*>(CCScene::get()->getChildren())) {
        if (auto popup = typeinfo_cast<FLAlertLayer*>(child)) top = popup;
    }
    if (top) top->keyBackClicked();
}

// The storage manager on a copy of the player's SPs: from the mod's settings, through its buttons.
void smokeStorage(int stage) {
    static std::string key;  // the level with versions it works on
    auto next = [stage](float delay = 0.6f) {
        CCScene::get()->runAction(CCSequence::create(CCDelayTime::create(delay),
            CallFuncExt::create([stage] { smokeStorage(stage + 1); }), nullptr));
    };
    auto id = [](std::string_view what) { return fmt::format("{}/{}", Mod::get()->getID(), what); };
    switch (stage) {
        case 0:
            // From the pause menu, as a player would.
            if (auto pl = PlayLayer::get()) {
                g_smoke.pausing = true;
                pl->pauseGame(false);
                g_smoke.pausing = false;
            }
            log::info("Smoke test: storage folders: {}", fmt::join(storageFolders(), ", "));
            log::info("Smoke test: storage: {}", describeStorage());
            log::info("Smoke test: storage folders after looking: {}", fmt::join(storageFolders(), ", "));
            openSettingsPopup(Mod::get(), false);
            return next();
        case 1:
            captureScreen("smoke-settings.png");
            tapButton(id("storage-button"));
            return next();
        case 2: {
            if (CCScene::get()->getChildByIDRecursive(id("storage-open-0"))) log::info("Smoke test: the storage opened by a tap");
            else {
                log::error("Smoke test: a tap on the storage button opened nothing");
                pressButton(id("storage-button"));
            }
            captureScreen("smoke-storage.png");
            int i = storageIndex([](auto const& l) { return l.versions.size() >= 2 && !l.open; });
            if (i < 0) i = storageIndex([](auto const& l) { return !l.versions.empty() && !l.open; });
            if (i < 0) {
                log::error("Smoke test: storage: no level with versions");
                return finishSmokeTest();
            }
            key = storage::storedLevels()[i].key;
            log::info("Smoke test: storage: opening {}", key);
            pressButton(id(fmt::format("storage-open-{}", i)));
            return next();
        }
        case 3:
            captureScreen("smoke-storage-level.png");
            pressToggle(id("storage-pick-version-0"));
            g_lastNotice.clear();
            pressButton(id("storage-level-delete-picked"));
            return next(0.5f);
        case 4:
            log::info("Smoke test: storage: first click: notice \"{}\"", g_lastNotice);
            captureScreen("smoke-storage-confirm.png");
            pressButton(id("storage-level-delete-picked"));
            log::info("Smoke test: storage: second click: notice \"{}\", {}", g_lastNotice, describeStorage());
            return next();
        case 5:
            captureScreen("smoke-storage-level-after.png");
            closeTopPopup();
            return next();
        case 6: {
            int i = storageIndex([](auto const& l) { return l.key == key; });
            pressToggle(id(fmt::format("storage-pick-{}", i)));
            pressButton(id("storage-delete-versions"));
            pressButton(id("storage-delete-versions"));
            log::info("Smoke test: storage: versions of {} deleted: notice \"{}\", {}", key, g_lastNotice, describeStorage());
            int open = storageIndex([](auto const& l) { return l.open; });
            pressButton(id(fmt::format("storage-open-{}", open)));
            return next();
        }
        case 7:
            captureScreen("smoke-storage-open.png");
            pressButton(id("storage-level-delete-entirely"));
            pressButton(id("storage-level-delete-entirely"));
            log::info("Smoke test: storage: the open level entirely: notice \"{}\", {}", g_lastNotice, describeStorage());
            closeTopPopup();
            return next();
        case 8: {
            pressButton(id("storage-select-all"));
            pressButton(id("storage-delete-entirely"));
            pressButton(id("storage-delete-entirely"));
            log::info("Smoke test: storage: all levels entirely: notice \"{}\", {}, folders {}", g_lastNotice, describeStorage(),
                fmt::join(storageFolders(), ", "));
            auto levels = storage::storedLevels();
            int open = storageIndex([](auto const& l) { return l.open; });
            if (open >= 0) {
                auto const& l = levels[open];
                storage::Version outside;
                outside.dir = l.dir.parent_path().parent_path() / "levels";
                log::info("Smoke test: storage: deleting the open level's SPs: {}; a folder outside as a version: {}",
                    storage::removeLevelSPs(l), storage::removeStoredVersion(l, outside));
            }
            log::info("Smoke test: storage: the open level's SPs: {} in the session", g_session.sps.size());
            return next();
        }
        case 9: {
            captureScreen("smoke-storage-end.png");
            // Out of the level: none of them is the open one any more.
            if (auto pl = PlayLayer::get()) pl->onQuit();
            afterFrames(120, [] {
                log::info("Smoke test: storage from the menu: {}", describeStorage());
                finishSmokeTest();
            });
            return;
        }
    }
}

void smokeQuit() {
    auto root = g_smoke.storageRoot;  // the test's state goes with the level
    log::info("Smoke test: folders before leaving: {}", fmt::join(storageFolders(root), ", "));
    if (auto pl = PlayLayer::get()) pl->onQuit();
    afterFrames(120, [root] {
        log::info("Smoke test: folders after leaving: {}; storage: {}", fmt::join(storageFolders(root), ", "), describeStorage());
        finishSmokeTest();
    });
}

// What moving SPs over stands on, seen in the level right after its SPs are loaded: the level string's
// objects in m_objects order (the update test deletes by index), the prints' start fields set, and the
// objects each SP's checkpoint refers to (<mod save dir>/smoke-refs.json: indices, their object IDs and x).
void smokeProbe(PlayLayer* pl) {
    auto raw = std::string(ZipUtils::decompressString(pl->m_level->m_levelString, false, 0));
    auto parts = utils::string::split(raw, ";");
    std::vector<std::string> objects(parts.begin() + (parts.empty() ? 0 : 1), parts.end());
    std::erase_if(objects, [](auto const& o) { return o.empty(); });
    size_t count = pl->m_objects->count(), checked = std::min(objects.size(), count), sameId = 0, sameX = 0, unset = 0;
    long long firstOff = -1;
    for (size_t i = 0; i < checked; i++) {
        auto obj = static_cast<GameObject*>(pl->m_objects->objectAtIndex(i));
        auto fields = utils::string::split(objects[i], ",");
        int id = 0;
        float x = NAN;
        for (size_t k = 0; k + 1 < fields.size(); k += 2) {
            if (fields[k] == "1") id = utils::numFromString<int>(fields[k + 1]).unwrapOr(0);
            if (fields[k] == "2") x = utils::numFromString<float>(fields[k + 1]).unwrapOr(NAN);
        }
        bool same = id == obj->m_objectID && std::abs(x - obj->m_startPosition.x) < 0.01f;
        sameId += id == obj->m_objectID;
        sameX += std::abs(x - obj->m_startPosition.x) < 0.01f;
        if (!same && firstOff < 0) firstOff = static_cast<long long>(i);
        unset += obj->m_startPosition.x == 0.f && obj->m_startPosition.y == 0.f;
    }
    log::info("Smoke test: probe: {} objects in the string, {} in m_objects; of {}: {} same ID, {} same x (start position), "
        "first off at {}; {} with no start position", objects.size(), count, checked, sameId, sameX, firstOff, unset);

    auto dump = matjson::Value::object();
    for (auto const& refs : storage::referencesOfSPs()) {
        auto const& seen = refs.all;
        auto id = refs.id;
        auto list = matjson::Value::array();
        for (auto index : seen) {
            auto obj = index < count ? static_cast<GameObject*>(pl->m_objects->objectAtIndex(index)) : nullptr;
            list.push(matjson::makeObject({{"i", static_cast<int>(index)}, {"id", obj ? obj->m_objectID : -1},
                {"x", obj ? obj->m_startPosition.x : 0.f}, {"y", obj ? obj->m_startPosition.y : 0.f},
                {"t", obj && typeinfo_cast<EffectGameObject*>(obj) ? 1 : 0},
                {"s", std::binary_search(refs.states.begin(), refs.states.end(), index) ? 1 : 0}}));
        }
        log::info("Smoke test: probe: SP {} refers to {} objects{}, {} of them with an object state", id, seen.size(),
            seen.empty() ? std::string() : fmt::format(", {} to {}", seen.front(), seen.back()), refs.states.size());
        dump[fmt::to_string(id)] = std::move(list);
    }
    auto res = disk::writeString(disk::saveDir() / "smoke-refs.json", dump.dump());
    if (res.isErr()) log::error("Smoke test: probe: {}", res.unwrapErr());
    // For picking objects to delete.
    (void)disk::writeString(disk::saveDir() / "smoke-level.txt", raw);
}

// The version for the level before the update, taken back the Versions list's way, in place of the SPs
// moved over on entering: so the attempts after it are from these.
void smokeMoveVersion() {
    auto versions = storage::versions();
    for (auto const& v : versions) {
        log::info("Smoke test: version {}: {} SPs, fits {}, movable {}", v.dir.filename(), v.sps, v.fits, v.movable);
    }
    auto it = std::find_if(versions.begin(), versions.end(), [](auto const& v) { return v.movable; });
    if (it == versions.end()) return log::error("Smoke test: no version to move over");
    auto pack = transfer::openVersion(*it);
    if (pack.isErr()) return log::error("Smoke test: moving the version over refused: {}", pack.unwrapErr());
    auto const& p = pack.unwrap();
    size_t here = std::count_if(p.items.begin(), p.items.end(), [](auto const& item) { return item.here; });
    log::info("Smoke test: version moved over: {} SPs ({} like the level's), not moved {} ({})", p.items.size(), here,
        p.notMoved.size(), text::percents(p.notMoved));
    auto result = transfer::take(p, std::vector<bool>(p.items.size(), true), core::Replace::Delete);
    log::info("Smoke test: in place of the level's SPs: {} added, {} failed, {} SPs now", result.added, result.failed,
        g_session.sps.size());
}

// The Versions list with a version for the level before the update, and that version opened.
void smokeVersionsUI(int stage) {
    auto pl = PlayLayer::get();
    if (!pl) return finishSmokeTest();
    auto next = [stage](float delay = 0.6f) {
        CCScene::get()->runAction(CCSequence::create(CCDelayTime::create(delay),
            CallFuncExt::create([stage] { smokeVersionsUI(stage + 1); }), nullptr));
    };
    switch (stage) {
        case 0:
            g_smoke.pausing = true;
            pl->pauseGame(false);
            g_smoke.pausing = false;
            return next();
        case 1:
            pressButton("sp-list-button"_spr);
            return next();
        case 2:
            pressButton("versions-button"_spr);
            return next();
        case 3:
            captureScreen("smoke-versions-move.png");
            g_lastNotice.clear();
            pressButton(fmt::format("{}/move-version-0", Mod::get()->getID()));
            return next();
        case 4:
            log::info("Smoke test: moving from the list: notice \"{}\"", g_lastNotice);
            captureScreen("smoke-version-moved.png");
            return finishSmokeTest();
    }
}

void nextSmokePhase() {
    auto pl = PlayLayer::get();
    auto& t = g_smoke;
    if (!pl || t.storageUI || t.quit) return;
    if (t.externalSeconds > 0 && !t.externalDone) {
        t.externalDone = t.externalOn = true;
        log::info("Smoke test: {} s for other mods' keys, {} to press", t.externalSeconds, t.externalKeys.size());
        t.stepsLeft = t.externalSeconds * STEPS_PER_SECOND;
        return;
    }
    if (t.externalOn) {
        t.externalOn = false;
        t.refIndex = -1;
    }
    if (t.tested > 0 && !t.deathPhase && t.compat == 0) {
        float x = pl->m_player1->m_position.x;
        log::info("Smoke test: SP {} attempt, x {:.1f} to {:.1f}: {} hits, original run {}", g_session.sps[t.tested - 1]->id,
            t.phaseStartX, x, g_rec.hits, firstRunHits(t.phaseStartX, x));
    }
    if (!t.exportTo.empty() && !t.exported && t.tested >= g_session.sps.size() && !g_session.sps.empty()) {
        t.exported = true;
        smokeTransfer();
        t.tested = 0;  // the imported SPs get their attempts too
    }
    if (t.tested >= g_session.sps.size() && !t.deathPhase && !g_session.sps.empty() && smokeCompat(pl)) return;
    if (t.tested < g_session.sps.size()) {
        auto sp = g_session.sps[t.tested++];
        choose(sp, true);
        t.base = sp->spawnStep;
        t.refIndex = -1;
        t.stepsLeft = sp->handoff() + TAIL_STEPS + 200;
        log::info("Smoke test: start from SP {}", sp->id);
        pl->resetLevel();
        t.phaseStartX = pl->m_player1->m_position.x;
        return;
    }
    if (!t.deathPhase && !g_session.sps.empty()) {
        // Test mode must keep a real death from the SP from saving a new best.
        t.deathPhase = true;
        t.dying = true;
        t.stepsLeft = 2000;
        choose(g_session.sps.back(), true);
        log::info("Smoke test: dying from SP {}: best before {}%, level attempts {}", g_session.active->id,
            pl->m_level->m_normalPercent.value(), pl->m_level->m_attempts.value());
        pl->resetLevel();
        return;
    }
    if (t.dying) {
        t.dying = false;
        log::warn("Smoke test: no death from the SP within 2000 steps");
    }
    if (!t.backAtStart && g_session.sps.size() >= 2) {
        // Delete the second SP (restart from the first), then the first (restart from the level start).
        for (size_t i : {size_t(1), size_t(0)}) {
            choose(g_session.sps[i]);
            deleteSP();
            log::info("Smoke test: after deleting: {} SPs, {}, player at x {:.1f}, our checkpoint {}", g_session.sps.size(),
                activeLabel(), pl->m_player1->m_position.x,
                g_session.active && currentCheckpoint(pl) == g_session.active->cp ? "loaded" : "not loaded");
        }
        // capeling's switcher keeps the deleted SPs' objects: its next one is the first SP, deleted now.
        if (Loader::get()->getLoadedMod(CAPELING_SWITCHER)) {
            foreignSwitch(pl, 1);
            logRestart(pl, "another switcher picks a deleted SP");
        }
    }
    if (!t.backAtStart) {
        t.backAtStart = true;
        t.base = 0;
        t.refIndex = -1;
        t.stepsLeft = 100;
        choose(nullptr, true);
        pl->resetLevel();
        log::info("Smoke test: back at the level start, player at x {:.1f}, startpos {}, test mode {}",
            pl->m_player1->m_position.x, pl->m_startPosObject ? "set" : "none", pl->m_isTestMode);
        logSwitchers("back at the level start");
        // MegaHack's switcher through its own key (E: next): its label shows how many startposes it has.
        if (Loader::get()->getLoadedMod("absolllute.megahack")) {
            t.stepsLeft = 600;
            for (int i = 1; i <= 2; i++) {
                CCScene::get()->runAction(CCSequence::create(CCDelayTime::create(0.5f * i), CallFuncExt::create([i] {
                    pressKey(KEY_E);
                    CCScene::get()->runAction(CCSequence::create(CCDelayTime::create(0.2f), CallFuncExt::create([i] {
                        if (auto pl = PlayLayer::get()) logRestart(pl, fmt::format("MegaHack's next, {}", i));
                        logSwitchers(fmt::format("after MegaHack's next, {}", i));
                    }), nullptr));
                }), nullptr));
            }
        }
        return;
    }
    if (t.versionsUI && !t.versionsUIDone) {
        t.versionsUIDone = true;
        smokeVersionsUI(0);
        return;
    }
    if (t.ui && !t.uiDone) {
        t.uiDone = true;
        smokeUI(0);
        return;
    }
    finishSmokeTest();
}

// A script: "actions" in smoketest.json, steps run in turn, each one logged ("Smoke test: ACTION n: ...").
// The state lines ("STATE <tag>") are what runs compare.

void smokeDescribe(std::string const& tag) {
    std::vector<std::string> sps, files, versions;
    for (auto const& sp : g_session.sps) {
        sps.push_back(fmt::format("{} \"{}\" {:.2f}% x {:.1f} h{}{}", sp->id, sp->name, sp->percent, sp->x, sp->handoff(),
            sp->hasReserve() ? fmt::format(" r{}{}{}", sp->reserveSteps(), sp->reserve ? "" : " unread",
                                   sp->wanted > 0 ? fmt::format(" w{}", sp->wanted) : std::string())
                             : sp->reserveUnread ? std::string(" r held") : std::string()));
    }
    std::string names = "-", key = "-";
    int older = 0;
    uintmax_t bytes = 0;
    if (auto level = storage::level()) {
        key = level->key;
        auto dir = disk::saveDir() / std::filesystem::path(utils::string::utf8ToWide(g_smoke.storageRoot)) / std::filesystem::path(utils::string::utf8ToWide(level->key));
        std::error_code ec;
        for (auto it = std::filesystem::directory_iterator(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            files.push_back(disk::pathString(it->path().filename()));
            std::error_code ec2;
            bytes += it->file_size(ec2);
            // Not compressed: of before SP files were.
            char magic[8] = {};
            if (it->path().extension() == ".spc") std::ifstream(it->path(), std::ios::binary).read(magic, sizeof(magic));
            older += std::string_view(magic, sizeof(magic)) == "SPCREATR";
        }
        std::sort(files.begin(), files.end());
        if (auto res = disk::readString(dir / "names.json"); res.isOk()) {
            names = res.unwrap();
            std::erase_if(names, [](char c) { return c == '\n' || c == '\r'; });
        }
    }
    for (auto const& v : storage::versions()) {
        versions.push_back(fmt::format("{} \"{}\" {} SPs{}{}", disk::pathString(v.dir.filename()), v.name, v.sps,
            v.fits ? "" : " (doesn't fit)", v.movable ? " (movable)" : ""));
    }
    log::info("Smoke test: STATE {}: root {}, level {}, {} SPs [{}], active {}, files [{}] ({} KB, {} not compressed), "
        "names {}, versions {} [{}]", tag, g_smoke.storageRoot, key, sps.size(), fmt::join(sps, "; "), activeLabel(),
        fmt::join(files, ", "), bytes / 1024, older, names, versions.size(), fmt::join(versions, "; "));
    // What Blitzkrieg finds: the StartPosObjects in m_objects. And the level's string, which the editor writes anew.
    if (auto pl = PlayLayer::get()) {
        int startPoses = 0, ofSPs = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (auto spo = typeinfo_cast<StartPosObject*>(obj)) {
                startPoses++;
                ofSPs += spOf(spo) != nullptr;
            }
        }
        std::string_view s(pl->m_level->m_levelString.c_str(), pl->m_level->m_levelString.size());
        auto start = !pl->m_startPosObject ? "none" : spOf(pl->m_startPosObject) ? "of an SP" : "its own";
        log::info("Smoke test: STATE {}: {} startposes in m_objects ({} of SPs), the level's startpos {}, string {} bytes, "
            "hash {:016x}", tag, startPoses, ofSPs, start, s.size(), std::hash<std::string_view>{}(s));
    }
}

// "file:<name>": a level only in memory, from <name> in the mod's folder: the inside of its <d> in the game's save (a
// player's level the copy hasn't got). Not in any of the game's lists, so nothing saves it; the same one each time.
GJGameLevel* smokeLevelFromFile(std::string const& name) {
    static std::unordered_map<std::string, Ref<GJGameLevel>> loaded;
    if (auto it = loaded.find(name); it != loaded.end()) return it->second;
    auto path = disk::saveDir() / std::filesystem::path(utils::string::utf8ToWide(name));
    auto text = disk::readString(path);
    if (!text) {
        log::error("Smoke test: level file {}: {}", name, text.unwrapErr());
        return nullptr;
    }
    DS_Dictionary dict;
    std::string xml = "<?xml version=\"1.0\"?><plist version=\"1.0\" gjver=\"2.0\"><dict>" + text.unwrap() + "</dict></plist>";
    if (!dict.loadRootSubDictFromString(xml)) {
        log::error("Smoke test: level file {} doesn't read", name);
        return nullptr;
    }
    auto level = GJGameLevel::createWithCoder(&dict);
    if (!level) return nullptr;
    log::info("Smoke test: level {} \"{}\" from file {}, type {}, {} bytes of level string", level->m_levelID.value(),
        std::string(level->m_levelName), name, static_cast<int>(level->m_levelType), level->m_levelString.size());
    loaded[name] = level;
    return level;
}

GJGameLevel* smokeLevel(std::string const& what) {
    if (what.starts_with("file:")) return smokeLevelFromFile(what.substr(5));
    if (auto id = utils::numFromString<int>(what); id.isOk()) {
        int i = id.unwrap();
        return i < 100 ? GameLevelManager::get()->getMainLevel(i, false) : GameLevelManager::get()->getSavedLevel(i);
    }
    for (auto local : CCArrayExt<GJGameLevel*>(LocalLevelManager::get()->m_localLevels)) {
        if (std::string(local->m_levelName) == what) return local;
    }
    return nullptr;
}

// Out of the level the way a player leaves it, and into `level` (the same one: "reenter"), the script going on there.
void smokeEnter(GJGameLevel* level) {
    auto& t = g_smoke;
    t.reentering = true;
    t.wait = SmokeTest::Wait::None;
    t.stepsLeft = -1;
    t.placeAtX.clear();
    t.placed = 0;
    t.level = level;
    if (auto pl = PlayLayer::get()) pl->onQuit();
    afterFrames(150, [] {
        log::info("Smoke test: entering \"{}\"", g_smoke.level->m_levelName);
        CCDirector::get()->replaceScene(PlayLayer::scene(g_smoke.level, false));
    });
}

// Straight from this level into `level`, as a mod switching levels does: the new layer's init runs while this one
// is still on the screen, playing as it fades out, and goes once the fade is over.
void smokeSwitch(GJGameLevel* level) {
    auto& t = g_smoke;
    t.reentering = true;
    t.wait = SmokeTest::Wait::None;
    t.stepsLeft = -1;
    t.placeAtX.clear();
    t.placed = 0;
    t.level = level;
    t.betweenBatches = t.foreignMade = 0;
    log::info("Smoke test: switching to \"{}\" straight from the level", level->m_levelName);
    CCDirector::get()->replaceScene(CCTransitionFade::create(1.f, PlayLayer::scene(level, false)));
}

// Out of the level, and into `level` the way a player goes into an online level: its page, then Play. The game makes
// the level's objects in the frames after the layer's init then (the page shows a loading circle), not in it as with
// PlayLayer::scene (smokeEnter). The script goes on once in the level.
// `back`: back out of the page a few frames after Play, while the level makes its objects, then in by the page again.
void smokeEnterPage(GJGameLevel* level, bool back = false) {
    auto& t = g_smoke;
    t.reentering = true;
    t.wait = SmokeTest::Wait::None;
    t.stepsLeft = -1;
    t.placeAtX.clear();
    t.placed = 0;
    t.level = level;
    if (auto pl = PlayLayer::get()) pl->onQuit();
    afterFrames(150, [back] {
        log::info("Smoke test: entering \"{}\" by its page", g_smoke.level->m_levelName);
        CCDirector::get()->replaceScene(LevelInfoLayer::scene(g_smoke.level, false));
        afterFrames(60, [back] {
            Ref<LevelInfoLayer> page = CCScene::get() ? CCScene::get()->getChildByType<LevelInfoLayer>(0) : nullptr;
            if (!page) {
                log::error("Smoke test: PAGE: no level page");
                return finishSmokeTest();
            }
            CCObject* button = page;
            if (page->m_playBtnMenu && page->m_playBtnMenu->getChildrenCount() > 0) {
                button = page->m_playBtnMenu->getChildren()->objectAtIndex(0);
            }
            log::info("Smoke test: PAGE: Play");
            page->onPlay(button);
            if (!back) return;
            afterFrames(5, [page] {
                log::info("Smoke test: PAGE BACK: the level {} (objects so far: {}), back", PlayLayer::get() ? "loading" : "not there",
                    PlayLayer::get() && PlayLayer::get()->m_objects ? PlayLayer::get()->m_objects->count() : 0);
                page->onBack(nullptr);
                afterFrames(150, [] {
                    log::info("Smoke test: PAGE BACK: after it, the level {}; its Low Detail Mode {} (has it {})",
                        PlayLayer::get() ? "still there" : "gone", g_smoke.level->m_lowDetailModeToggled, g_smoke.level->m_lowDetailMode);
                    smokeEnterPage(g_smoke.level);
                });
            });
        });
    });
}

// Out of the level into the editor, and back the way its Save and Play goes: the editor writes the level's
// string anew. `edit`: one object moved first, a change to the level.
void smokeResave(bool edit) {
    auto& t = g_smoke;
    if (!t.beforeResave) t.beforeResave = SmokeTest::Resaved{t.level, t.level->m_levelString, t.level->m_levelVersion};
    t.reentering = true;
    t.wait = SmokeTest::Wait::None;
    t.stepsLeft = -1;
    t.placeAtX.clear();
    t.placed = 0;
    if (auto pl = PlayLayer::get()) pl->onQuit();
    afterFrames(150, [edit] {
        log::info("Smoke test: resave: into the editor");
        CCDirector::get()->replaceScene(LevelEditorLayer::scene(g_smoke.level, false));
        afterFrames(150, [edit] {
            auto editor = LevelEditorLayer::get();
            if (!editor) {
                log::error("Smoke test: resave: no editor");
                return finishSmokeTest();
            }
            if (edit && editor->m_objects->count() > 10) {
                auto obj = static_cast<GameObject*>(editor->m_objects->objectAtIndex(10));
                obj->setPosition(obj->getPosition() + CCPoint(0, 30));
                log::info("Smoke test: resave: object {} (ID {}) moved up", 10, obj->m_objectID);
            }
            // As EditorPauseLayer::saveLevel writes it, in memory only: that one writes CCLocalLevels.dat too.
            std::string before = g_smoke.level->m_levelString;
            g_smoke.level->m_levelString = ZipUtils::compressString(editor->getLevelString(), false, 6, 0);
            log::info("Smoke test: resave: the level's string {} ({} -> {} bytes), {} objects; save and play",
                before == g_smoke.level->m_levelString ? "the same" : "written anew", before.size(),
                g_smoke.level->m_levelString.size(), editor->m_objects->count());
            CCDirector::get()->replaceScene(PlayLayer::scene(g_smoke.level, false));
        });
    });
}

void startPlay(PlayLayer* pl) {
    auto& t = g_smoke;
    auto sp = t.playList[t.playAt];
    t.idleSteps = 0;
    choose(sp, true);
    t.base = sp->spawnStep;
    t.refIndex = -1;
    t.handoffX = NAN;
    t.handoffMode.clear();
    pl->resetLevel();
    t.phaseStartX = pl->m_player1->m_position.x;
    t.stepsLeft = sp->handoff() + TAIL_STEPS + 200;
    t.wait = SmokeTest::Wait::Playing;
}

void logPlay(PlayLayer* pl) {
    auto& t = g_smoke;
    auto const& sp = t.playList[t.playAt];
    float x = pl->m_player1->m_position.x;
    bool handed = !std::isnan(t.handoffX);
    log::info("Smoke test: PLAY SP {} \"{}\" x {:.1f}: auto part {} steps, handed over at x {}, as {} (first pass {}); x {:.1f} to "
        "{:.1f}: {} hits, first pass {}; presses in the auto part {}", sp->id, sp->name, sp->x, sp->handoff(),
        handed ? fmt::format("{:.1f}", t.handoffX) : "-", handed ? t.handoffMode : "-", handed ? firstModeAt(t.handoffX) : "-",
        t.phaseStartX, x, g_rec.hits, firstRunHits(t.phaseStartX, x), t.autoPartPresses);
}

// The time an attempt or a wait took is up.
void stepsDone() {
    auto& t = g_smoke;
    auto pl = PlayLayer::get();
    if (!pl) return;
    if (t.wait == SmokeTest::Wait::Placing) {
        t.recordFirst = false;
        std::vector<std::string> modes;
        for (auto const& [x, mode] : t.firstModes) modes.push_back(fmt::format("{:.0f} {}", x, mode));
        log::info("Smoke test: placing done: {} SPs, first pass modes [{}]", g_session.sps.size(), fmt::join(modes, ", "));
    }
    else if (t.wait == SmokeTest::Wait::Playing) {
        logPlay(pl);
        if (++t.playAt < t.playList.size()) return startPlay(pl);
    }
    t.wait = SmokeTest::Wait::None;
    nextAction();
}

enumKeyCodes keyNamed(std::string const& name) {
    if (name == "Comma") return KEY_OEMComma;
    if (name == "Period") return KEY_OEMPeriod;
    if (name == "Delete") return KEY_Delete;
    if (name == "Space") return KEY_Space;
    if (name.size() == 1 && std::isalnum(static_cast<unsigned char>(name[0]))) {
        return static_cast<enumKeyCodes>(std::toupper(static_cast<unsigned char>(name[0])));
    }
    return KEY_None;
}

// `left` presses, `gap` frames apart (0: in the same frame).
void smokeKeys(enumKeyCodes key, int left, int gap) {
    pressKey(key);
    if (--left <= 0) return afterFrames(2, nextAction);
    if (gap <= 0) return smokeKeys(key, left, gap);
    afterFrames(gap, [=] { smokeKeys(key, left, gap); });
}

// Deleting several SPs through the SP list's buttons: `picks` "all" (Select all), "all2" (it twice: none),
// "none", or row indices ("0,2"); then saved first ("save") or not.
void smokeDeleteUI(int stage, std::string picks, bool save) {
    auto pl = PlayLayer::get();
    if (!pl) return finishSmokeTest();
    auto next = [=](int frames) { afterFrames(frames, [=] { smokeDeleteUI(stage + 1, picks, save); }); };
    switch (stage) {
        case 0:
            g_smoke.pausing = true;
            pl->pauseGame(false);
            g_smoke.pausing = false;
            return next(20);
        case 1:
            if (auto pause = CCScene::get()->getChildByType<PauseLayer>(0)) splist::open(pause);
            else log::error("Smoke test: no pause menu");
            return next(30);
        case 2:
            captureScreen("smoke-delete-list.png");
            pressButton("delete-button"_spr);
            return next(30);
        case 3:
            if (picks == "all" || picks == "all2") pressButton("delete-select-all-button"_spr);
            if (picks == "all2") pressButton("delete-select-all-button"_spr);
            if (picks != "all" && picks != "all2" && picks != "none") {
                for (auto const& i : utils::string::split(picks, ",")) {
                    pressToggle(fmt::format("{}/pick-{}", Mod::get()->getID(), i));
                }
            }
            return next(10);
        case 4:
            logTouchPriorities("delete list");
            captureScreen("smoke-delete.png");
            g_lastNotice.clear();
            pressButton("delete-picked-button"_spr);
            return next(30);
        case 5:
            if (!g_lastNotice.empty()) {
                // Nothing picked: no question, the list stays.
                log::info("Smoke test: DELETE {}: notice \"{}\", {} SPs", picks, g_lastNotice, g_session.sps.size());
                return smokeUIDone();
            }
            logTouchPriorities("save first");
            captureScreen("smoke-delete-confirm.png");
            pressButton(save ? "save-and-delete-button"_spr : "delete-only-button"_spr);
            return next(30);
        case 6: {
            std::vector<std::string> versions;
            for (auto const& v : storage::versions()) versions.push_back(fmt::format("{} SPs {}", v.sps, asideKind(v.why)));
            log::info("Smoke test: DELETE {} {}: notice \"{}\", {} SPs left, active {}, versions [{}]", picks,
                save ? "saved" : "deleted", g_lastNotice, g_session.sps.size(), labelOf(g_session.active),
                fmt::join(versions, "; "));
            captureScreen("smoke-delete-end.png");
            pressButton("versions-button"_spr);
            return next(30);
        }
        case 7:
            // What the versions say they were made by.
            captureScreen("smoke-delete-versions.png");
            return smokeUIDone();
    }
}

// Once a frame till the notification is off the screen, by the clock: when it came on (it fades in from there),
// when the mod started hiding it (it fades out from there), and when it was gone (out of the overlay).
void smokeNoticeClock() {
    auto& t = g_smoke;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t.noticeStart)
        .count();
    if (t.noticeSeenMs < 0 && g_notice && g_notice->isShowing()) t.noticeSeenMs = ms;
    if (t.noticeHiddenMs < 0 && (g_noticeHidden || !g_noticeTimed)) t.noticeHiddenMs = ms;
    bool gone = t.noticeSeenMs < 0 ? !g_noticeTimed : (!g_notice || !g_notice->getParent());
    if (!gone && ms < 20000) return Loader::get()->queueInMainThread(smokeNoticeClock);
    log::info("Smoke test: NOTICE at time scale {:.2f}: on screen after {} ms, hiding after {} ms, gone after {} ms "
        "(on screen for {} ms)", t.noticeScale, t.noticeSeenMs, t.noticeHiddenMs, ms,
        t.noticeSeenMs < 0 ? -1 : ms - t.noticeSeenMs);
    CCDirector::get()->getScheduler()->setTimeScale(t.noticeWasScale);
    afterFrames(60, nextAction);
}

// The SP list keeps its scroll when it's rebuilt in place (a delete's confirmation, the delete): scrolled to the
// end, the last SP deleted, then halfway, a confirmation. Each step logs where the list is scrolled.
void smokeListScroll(int stage) {
    auto pl = PlayLayer::get();
    if (!pl) return finishSmokeTest();
    auto next = [=](int frames) { afterFrames(frames, [=] { smokeListScroll(stage + 1); }); };
    auto list = typeinfo_cast<ScrollLayer*>(CCScene::get()->getChildByIDRecursive("sp-rows"_spr));
    auto top = [list] { return list->getContentHeight() - list->m_contentLayer->getContentHeight(); };
    auto where = [&](std::string_view what) {
        if (!list) return log::error("Smoke test: LIST {}: no SP list", what);
        auto content = list->m_contentLayer;
        log::info("Smoke test: LIST {}: scrolled down {:.1f} of {:.1f}, {} rows", what, content->getPositionY() - top(),
            -top(), content->getChildrenCount());
    };
    auto last = std::to_string(g_session.sps.size());
    switch (stage) {
        case 0:
            g_smoke.pausing = true;
            pl->pauseGame(false);
            g_smoke.pausing = false;
            return next(20);
        case 1:
            if (auto pause = CCScene::get()->getChildByType<PauseLayer>(0)) splist::open(pause);
            else log::error("Smoke test: no pause menu");
            return next(30);
        case 2:
            where("opened");
            if (list) list->m_contentLayer->setPositionY(0.f);
            where("scrolled to the end");
            pressButton(fmt::format("{}/delete-sp-{}", Mod::get()->getID(), last));
            return next(10);
        case 3:
            where("delete pressed once");
            pressButton(fmt::format("{}/delete-sp-{}", Mod::get()->getID(), last));
            return next(10);
        case 4:
            where("the last SP deleted");
            if (list) list->m_contentLayer->setPositionY(top() / 2);
            where("scrolled halfway");
            pressButton(fmt::format("{}/delete-sp-{}", Mod::get()->getID(), last));
            return next(10);
        case 5:
            where("delete pressed once, halfway");
            log::info("Smoke test: LIST: {} SPs", g_session.sps.size());
            return smokeUIDone();
    }
}

void smokeSetting(std::string const& key, std::string const& value) {
    auto mod = Mod::get();
    auto& restores = g_smoke.restores;
    if (key == "auto-part-length") {
        auto was = mod->getSettingValue<double>(key);
        restores.push_back([key, was] { Mod::get()->setSettingValue<double>(key, was); });
        mod->setSettingValue<double>(key, utils::numFromString<double>(value).unwrapOr(was));
    }
    else if (key == "language" || key == "recording") {
        auto was = mod->getSettingValue<std::string>(key);
        restores.push_back([key, was] { Mod::get()->setSettingValue<std::string>(key, was); });
        mod->setSettingValue<std::string>(key, value);
    }
    else if (key == "place-sp" || key == "prev-sp" || key == "next-sp" || key == "delete-sp" || key == "repeat-part") {
        // A key named as for "key:" (one, no modifiers).
        auto setting = std::static_pointer_cast<KeybindSettingV3>(mod->getSetting(key));
        if (!setting) return log::error("Smoke test: no keybind setting {}", key);
        auto was = setting->getValue();
        restores.push_back([setting, was] { setting->setValue(was); });
        setting->setValue({Keybind(keyNamed(value), KeyboardModifier::None)});
    }
    else {
        auto was = mod->getSettingValue<bool>(key);
        restores.push_back([key, was] { Mod::get()->setSettingValue<bool>(key, was); });
        mod->setSettingValue<bool>(key, value == "true");
    }
    log::info("Smoke test: setting {} is {} now", key, value);
}

// An option of Eclipse Menu, set the way its menu sets it (the API's "internal" config is its options, and
// setting one turns its hooks on or off), put back at the end. `type`: bool, int or double.
void smokeEclipse(std::string const& type, std::string const& key, std::string const& value) {
#ifdef SPC_ECLIPSE_API
    namespace ec = eclipse::config;
    if (!Loader::get()->getLoadedMod("eclipse.eclipse-menu")) return log::error("Smoke test: Eclipse is not loaded");
    auto& restores = g_smoke.restores;
    std::string was, now;
    if (type == "bool") {
        bool old = ec::getInternal<bool>(key, false);
        restores.push_back([key, old] { ec::setInternal<bool>(key, old); });
        ec::setInternal<bool>(key, value == "true");
        was = old ? "true" : "false";
        now = ec::getInternal<bool>(key, false) ? "true" : "false";
    }
    else if (type == "int") {
        int old = ec::getInternal<int>(key, 0);
        restores.push_back([key, old] { ec::setInternal<int>(key, old); });
        ec::setInternal<int>(key, utils::numFromString<int>(value).unwrapOr(old));
        was = fmt::to_string(old);
        now = fmt::to_string(ec::getInternal<int>(key, 0));
    }
    else if (type == "double") {
        double old = ec::getInternal<double>(key, 0.0);
        restores.push_back([key, old] { ec::setInternal<double>(key, old); });
        ec::setInternal<double>(key, utils::numFromString<double>(value).unwrapOr(old));
        was = fmt::format("{:.4f}", old);
        now = fmt::format("{:.4f}", ec::getInternal<double>(key, 0.0));
    }
    else return log::error("Smoke test: Eclipse option type {}: bool, int or double", type);
    log::info("Smoke test: Eclipse {} is {} now (was {})", key, now, was);
#else
    log::error("Smoke test: Eclipse {} {}: built without Eclipse's API (build.bat smoke with Eclipse installed)", key, value);
#endif
}

// Eclipse's StartPos Switcher as the player sees it: its "x/N" label (there only once the switcher took the
// level's startposes, as the level made its objects), and where the next restart starts from.
void logEclipseSwitcher(PlayLayer* pl, std::string_view when) {
    auto node = CCScene::get()->getChildByIDRecursive("eclipse.eclipse-menu/startpos-switcher");
    std::string label = "-";
    if (node) {
        if (auto l = typeinfo_cast<CCLabelBMFont*>(node->getChildByID("label"))) {
            label = fmt::format("\"{}\"{}", l->getString() ? l->getString() : "", l->isVisible() ? "" : " (hidden)");
        }
    }
    std::vector<std::string> startPoses;
    for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
        if (auto spo = typeinfo_cast<StartPosObject*>(obj)) {
            auto sp = spOf(spo);
            startPoses.push_back(fmt::format("{:.0f}{}", spo->getPositionX(), sp ? fmt::format(" (SP {})", sp->id) : ""));
        }
    }
    auto sp = spOf(pl->m_startPosObject);
    log::info("Smoke test: ECLIPSE {}: switcher {}, label {}, startpos {}, test mode {}, startposes in the level [{}]", when,
        node ? "there" : "not there", label,
        sp ? fmt::format("of SP {}", sp->id) : (pl->m_startPosObject ? "of the level" : "none"), pl->m_isTestMode,
        fmt::join(startPoses, ", "));
}

// A name typed into the rename popup of SP i, as from the keyboard, and saved.
void smokeRename(size_t i, std::string const& typed) {
    auto const& sps = g_session.sps;
    if (i >= sps.size()) {
        log::warn("Smoke test: no SP {} to rename", i);
        return afterFrames(2, nextAction);
    }
    splist::openRename(sps[i]);
    afterFrames(10, [typed] {
        auto input = findFirstChildRecursive<TextInput>(CCScene::get(), [](auto) { return true; });
        if (!input) {
            log::warn("Smoke test: no name field");
            return afterFrames(2, nextAction);
        }
        input->setString("");
        input->focus();
        CCIMEDispatcher::sharedDispatcher()->dispatchInsertText(typed.c_str(), static_cast<int>(typed.size()), KEY_None);
        log::info("Smoke test: typed \"{}\" ({} bytes), the field holds \"{}\"", typed, typed.size(), std::string(input->getString()));
        pressButton("save-name-button"_spr);
        afterFrames(10, nextAction);
    });
}

geode::VersionInfo smokeUpdateVersion() {
    return g_smoke.updateVersion.value_or(Mod::get()->getVersion());
}

// A newer version on GitHub (Update.cpp). "update_version:<x.y.z>": the mod's version as the asking takes it.
// "update_reply:<status>:<body>": an answer taken as GitHub's is. "update_check" ("update_check:<url>"): a real
// asking, the script going on once its answer is taken. "update_launch" ("update_launch:<url>"): this launch's asking
// and showing forgotten, the next main menu asks as the first of a launch does (then "menu_reenter"). "update_popup":
// the popup now, in the level. "update_forget": this launch's asking and showing forgotten, and "Don't remind me"
// (put back at the end; "update_forget:state" keeps it). "update_state:<tag>": what was found, shown, skipped; the
// popup on the screen.
void smokeUpdate(std::string const& op, std::string const& rest) {
    auto& t = g_smoke;
    auto next = [] { Loader::get()->queueInMainThread(nextAction); };
    if (op == "update_version") {
        auto version = VersionInfo::parse(rest);
        if (version.isErr()) log::error("Smoke test: update_version {}: {}", rest, version.unwrapErr());
        else t.updateVersion = version.unwrap();
        return next();
    }
    if (op == "update_reply") {
        auto colon = rest.find(':');
        int code = utils::numFromString<int>(rest.substr(0, colon)).unwrapOr(0);
        update::take(code, colon == std::string::npos ? std::string() : rest.substr(colon + 1), "", smokeUpdateVersion());
        return next();
    }
    if (op == "update_check") {
        update::ask(rest.empty() ? update::LATEST_URL : rest, smokeUpdateVersion(), [] {
            Loader::get()->queueInMainThread(nextAction);
        });
        return;
    }
    if (op == "update_launch") {
        update::forget();
        t.updateAtMenu = true;
        t.updateUrl = rest.empty() ? update::LATEST_URL : rest;
        return next();
    }
    // "update_reply_big:<KB>" ("update_reply_big:<KB>:junk"): a status 200 answer of that size, a newer release with a
    // long text (or that much that isn't JSON), as a scenario's JSON can't carry one (its config goes on a command line).
    if (op == "update_reply_big") {
        auto parts = utils::string::split(rest, ":");
        size_t kb = parts.empty() ? 1024 : utils::numFromString<size_t>(parts[0]).unwrapOr(1024);
        bool junk = parts.size() > 1 && parts[1] == "junk";
        std::string filler(kb * 1024, 'x');
        auto body = junk ? filler
                         : fmt::format("{{\"tag_name\":\"v9.9.9\",\"html_url\":\"{}tag/v9.9.9\",\"body\":\"{}\"}}",
                               update::RELEASES_PAGE, filler);
        auto start = std::chrono::steady_clock::now();
        update::take(200, body, "", smokeUpdateVersion());
        log::info("Smoke test: UPDATE_REPLY_BIG {} bytes{} taken in {:.1f} ms", body.size(), junk ? " (junk)" : "",
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        return next();
    }
    if (op == "update_popup") {
        if (!update::found()) log::error("Smoke test: update_popup: nothing found");
        update::showPopup();
        return afterFrames(30, nextAction);
    }
    if (op == "update_forget") {
        update::forget();
        // "update_forget:state": "Don't remind me" kept.
        if (rest == "state") return next();
        auto mod = Mod::get();
        if (!std::exchange(t.updateSkipKept, true)) {
            auto was = mod->getSavedValue<std::string>("update-skipped");
            t.restores.push_back([was] { Mod::get()->setSavedValue<std::string>("update-skipped", was); });
        }
        mod->setSavedValue<std::string>("update-skipped", "");
        return next();
    }
    if (op == "update_state") {
        auto const& found = update::found();
        auto scene = CCDirector::get()->getRunningScene();
        log::info("Smoke test: UPDATE {}: found {}, shown {}, skipped \"{}\", popup on the screen {}", rest,
            found ? fmt::format("{} ({})", found->version.toNonVString(), found->page) : std::string("none"),
            update::shown(), Mod::get()->getSavedValue<std::string>("update-skipped"),
            scene && scene->getChildByID("update-popup"_spr) != nullptr);
        return next();
    }
    log::error("Smoke test: no op {}", op);
    return next();
}

void nextAction() {
    auto& t = g_smoke;
    auto pl = PlayLayer::get();
    if (!t.active || t.reentering || !pl) return;
    if (t.actionAt >= t.actions.size()) return finishSmokeTest();
    auto const line = t.actions[t.actionAt++];
    t.idleSteps = 0;
    log::info("Smoke test: ACTION {}/{}: {}", t.actionAt, t.actions.size(), line);
    auto colon = line.find(':');
    auto op = line.substr(0, colon);
    auto rest = colon == std::string::npos ? std::string() : line.substr(colon + 1);
    auto args = utils::string::split(rest, ":");
    auto arg = [&](size_t i, int fallback) { return i < args.size() ? utils::numFromString<int>(args[i]).unwrapOr(fallback) : fallback; };
    auto next = [] { Loader::get()->queueInMainThread(nextAction); };
    auto const& sps = g_session.sps;
    if (op == "describe") {
        smokeDescribe(rest);
        return next();
    }
    if (op == "restart") {
        pl->resetLevel();
        return afterFrames(30, nextAction);
    }
    // "rawswitch:<n>": as another mod's switcher goes, to the level's n-th startpos (0: the level start), and
    // whether the game has a checkpoint for it before and after.
    if (op == "rawswitch") {
        auto const& level = g_session.levelStartPoses;
        int n = arg(0, 0);
        StartPosObject* obj = n > 0 && n <= static_cast<int>(level.size()) ? level[n - 1].object : nullptr;
        // ":m" startMusic after, ":s" all music stopped before, ":p" m_musicPrepared off before.
        auto how = args.size() > 1 ? args[1] : std::string();
        bool before = checkpointOf(pl, obj) != nullptr;
        bool prepared = pl->m_musicPrepared;
        if (how == "s") FMODAudioEngine::sharedEngine()->stopAllMusic(true);
        if (how == "p") pl->m_musicPrepared = false;
        pl->setActiveStartPosObject(obj);
        pl->resetLevel();
        if (how == "m") pl->startMusic();
        log::info("Smoke test: RAWSWITCH {} {}: startpos x {:.1f}, the game's checkpoint before {}, after {}, music "
            "prepared before {}, after {}, music {} ms", n, how, obj ? obj->getPositionX() : 0.f, before,
            checkpointOf(pl, obj) != nullptr, prepared, pl->m_musicPrepared, FMODAudioEngine::sharedEngine()->getMusicTimeMS(0));
        return next();
    }
    if (op == "reenter") return smokeEnter(t.level);
    if (op == "level") {
        auto level = smokeLevel(rest);
        if (!level || std::string(level->m_levelString).empty()) {
            log::error("Smoke test: level {} is not there", rest);
            return next();
        }
        return smokeEnter(level);
    }
    // "switch:<id>": straight from this level into that one (smokeSwitch).
    if (op == "switch") {
        auto level = smokeLevel(rest);
        if (!level || std::string(level->m_levelString).empty()) {
            log::error("Smoke test: level {} is not there", rest);
            return next();
        }
        return smokeSwitch(level);
    }
    // "page:<id>": into a saved online level by its page and Play, as a player goes (smokeEnterPage).
    // "page_back:<id>": the same, backing out of the page while the level loads first.
    if (op == "page" || op == "page_back") {
        auto level = smokeLevel(rest);
        if (!level || std::string(level->m_levelString).empty() || level->m_levelID.value() < 100) {
            log::error("Smoke test: PAGE: {} is not a saved online level", rest);
            return next();
        }
        return smokeEnterPage(level, op == "page_back");
    }
    if (op == "ofv") {
        t.objectsMode = rest;
        log::info("Smoke test: OFV {}", rest);
        return next();
    }
    // "uids:<tag>": the layer's objects as numbered (unique ID, object ID, start position), hashed in their order: two
    // entries with the same objects, numbered the same, give the same hash.
    if (op == "uids") {
        uint64_t hash = 1469598103934665603ull;
        auto mix = [&hash](void const* data, size_t size) {
            auto bytes = static_cast<uint8_t const*>(data);
            for (size_t i = 0; i < size; i++) hash = (hash ^ bytes[i]) * 1099511628211ull;
        };
        int high = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            int ids[2] = {obj->m_uniqueID, obj->m_objectID};
            float at[2] = {obj->m_startPosition.x, obj->m_startPosition.y};
            mix(ids, sizeof(ids));
            mix(at, sizeof(at));
            high += obj->m_isHighDetail;
        }
        log::info("Smoke test: UIDS {}: {} objects, {} high detail, hash {:016x}", rest, pl->m_objects->count(), high, hash);
        return next();
    }
    if (op == "root") {
        t.storageRoot = rest;
        storage::setRoot(rest);
        log::info("Smoke test: SPs in {} from the next level entered", rest);
        return next();
    }
    if (op == "place") {
        t.placeAtX.clear();
        for (auto const& x : utils::string::split(rest, ",")) t.placeAtX.push_back(utils::numFromString<float>(x).unwrapOr(0.f));
        std::sort(t.placeAtX.begin(), t.placeAtX.end());
        t.placed = 0;
        t.placeQueued = false;
        t.furthestX = 0;
        t.stillSteps = 0;
        t.recordFirst = true;
        t.firstRun.clear();
        t.firstModes.clear();
        t.base = 0;
        t.refIndex = -1;
        t.stepsLeft = -1;
        t.wait = SmokeTest::Wait::Placing;
        choose(nullptr, true);
        pl->resetLevel();
        return;
    }
    // "back": Esc as the game's window hands it on (CCKeypadDispatcher, keyBackClicked): the pause menu in a level, a
    // popup on top closed. What it opened, if anything, the next step's state shows.
    if (op == "back") {
        // As "pause": the test keeps the game from pausing (keepsPlaying) unless it asks for it.
        t.pausing = true;
        bool took = CCDirector::get()->getKeypadDispatcher()->dispatchKeypadMSG(kTypeBackClicked);
        t.pausing = false;
        auto scene = CCScene::get();
        log::info("Smoke test: Esc given (keypad back), taken {}; pause menu {}", took,
            scene && scene->getChildByType<PauseLayer>(0) ? "there" : "not there");
        return afterFrames(20, nextAction);
    }
    if (op == "key") {
        auto key = keyNamed(args.empty() ? "" : args[0]);
        if (key == KEY_None) {
            log::error("Smoke test: no key {}", rest);
            return next();
        }
        return smokeKeys(key, std::max(1, arg(1, 1)), arg(2, 1));
    }
    if (op == "down" || op == "up") {
        sendKey(keyNamed(rest), op == "down");
        return afterFrames(1, nextAction);
    }
    // The jump button as the game passes it on (keyboard jumps don't come through pressKey: Click Between
    // Frames takes them from raw input): "jump" presses, "jump:up" lets go.
    if (op == "jump") {
        bool down = rest != "up";
        bool before = g_rec.holds[1];
        pl->handleButton(down, 1, true);
        log::info("Smoke test: jump {} at x {:.1f}: auto part {}, jump held {} -> {}", down ? "pressed" : "let go",
            pl->m_player1->m_position.x, g_play.sp && g_play.controlling ? "goes on" : "off", before, g_rec.holds[1]);
        return afterFrames(1, nextAction);
    }
    // Left / right as the game passes them on (Mega Hack's switcher on A and D, Click Between Frames sends them
    // in classic levels too): "move:left" / "move:right" press, "move:left:up" lets go.
    if (op == "move") {
        std::string side = args.empty() ? "" : args[0];
        if (side != "left" && side != "right") {
            log::error("Smoke test: move {}: left or right", rest);
            return next();
        }
        int button = side == "left" ? static_cast<int>(PlayerButton::Left) : static_cast<int>(PlayerButton::Right);
        bool down = args.size() < 2 || args[1] != "up";
        pl->handleButton(down, button, true);
        log::info("Smoke test: {} {} at x {:.1f}: auto part {}, held for the handoff {}, held in the game {}", side,
            down ? "pressed" : "let go", pl->m_player1->m_position.x,
            g_play.sp && g_play.controlling ? "goes on" : "off", g_play.userHolds[button], g_rec.holds[button]);
        return afterFrames(1, nextAction);
    }
    if (op == "from" || op == "fromx") {
        size_t i = static_cast<size_t>(arg(0, 0));
        // fromx: the SP nearest to that x (indices move as SPs come and go).
        if (op == "fromx") {
            float x = utils::numFromString<float>(rest).unwrapOr(0.f);
            i = 0;
            for (size_t k = 1; k < sps.size(); k++) {
                if (std::abs(sps[k]->x - x) < std::abs(sps[i]->x - x)) i = k;
            }
        }
        if (i >= sps.size()) {
            log::warn("Smoke test: no SP {}", i);
            return next();
        }
        choose(sps[i], true);
        t.base = sps[i]->spawnStep;
        t.refIndex = -1;
        pl->resetLevel();
        t.phaseStartX = pl->m_player1->m_position.x;
        return next();
    }
    if (op == "at") {
        t.waitAuto = arg(0, 0);
        t.waitAutoSteps = 0;
        return;
    }
    if (op == "wait") {
        t.stepsLeft = std::max(1, arg(0, 60));
        t.wait = SmokeTest::Wait::Steps;
        return;
    }
    if (op == "play") {
        t.playList = sps;
        t.playAt = 0;
        if (t.playList.empty()) {
            log::info("Smoke test: no SPs to play");
            return next();
        }
        return startPlay(pl);
    }
    if (op == "setting") {
        if (args.size() >= 2) smokeSetting(args[0], rest.substr(args[0].size() + 1));
        return next();
    }
    if (op == "open") {
        auto path = disk::saveDir() / std::filesystem::path(utils::string::utf8ToWide(args.empty() ? "" : args[0]));
        auto pack = transfer::open(path);
        if (pack.isErr()) {
            log::info("Smoke test: OPEN {}: refused: {}", args.empty() ? "" : args[0], pack.unwrapErr());
            return next();
        }
        auto const& items = pack.unwrap().items;
        std::vector<std::string> names;
        for (auto const& item : items) names.push_back(fmt::format("\"{}\" ({} bytes)", item.name, item.name.size()));
        auto count = [&](auto pred) { return std::count_if(items.begin(), items.end(), pred); };
        log::info("Smoke test: OPEN {}: {} SPs, {} already here, {} repeated, {} damaged, the level's own {}, names [{}]", args[0],
            items.size(), count([](auto const& i) { return i.here; }), count([](auto const& i) { return i.repeated; }),
            pack.unwrap().damaged, pack.unwrap().sameAsLevel, fmt::join(names, ", "));
        if (args.size() < 2 || args[1] != "show") return next();
        // The import list with those names on it, then closed.
        splist::openImport(std::move(pack).unwrap());
        return afterFrames(30, [] {
            closeTopPopup();
            afterFrames(10, nextAction);
        });
    }
    if (op == "ui") {
        t.ui = t.uiDone = true;
        return smokeUI(0);
    }
    // "Add" of the SPs of a file that aren't here yet, as import_from does.
    if (op == "import") {
        t.importFrom = rest;
        smokeImport();
        return next();
    }
    // "import_replace:<file>:<save|delete>": "Replace all" of the import popup with the SPs of a file that aren't here
    // yet picked (as "import"), its SPs here saved in a version first or deleted.
    if (op == "import_replace") {
        auto path = disk::saveDir() / std::filesystem::path(utils::string::utf8ToWide(args.empty() ? "" : args[0]));
        auto pack = transfer::open(path);
        if (pack.isErr()) {
            log::error("Smoke test: import of {} refused: {}", path, pack.unwrapErr());
            return next();
        }
        std::vector<bool> picked;
        for (auto const& item : pack.unwrap().items) picked.push_back(!item.here && !item.repeated);
        bool save = args.size() > 1 && args[1] == "save";
        size_t before = sps.size();
        auto result = transfer::take(pack.unwrap(), picked, save ? core::Replace::SaveVersion : core::Replace::Delete);
        log::info("Smoke test: replaced ({}) from {}: {} added, {} failed, {} not moved, {} SPs before, {} now", save ? "saved first" : "deleted",
            path, result.added, result.failed, result.notMoved, before, g_session.sps.size());
        return afterFrames(5, nextAction);
    }
    if (op == "transfer") {
        // "transfer:<file>": to that file (in the mod's save dir) from now on.
        if (!rest.empty()) t.exportTo = rest;
        if (t.exportTo.empty()) t.exportTo = "smoke-qa-export.spcreator";
        if (!sps.empty()) smokeTransfer();
        return next();
    }
    if (op == "delete_list") {
        size_t i = static_cast<size_t>(arg(0, 0));
        // A copy, as the list's button has: core::remove takes the SP out of the vector `sps` is.
        if (i < sps.size()) {
            auto sp = sps[i];
            core::remove(sp);
        }
        return next();
    }
    if (op == "delete_ui") {
        return smokeDeleteUI(0, args.empty() ? "all" : args[0], args.size() > 1 && args[1] == "save");
    }
    if (op == "list_scroll") return smokeListScroll(0);
    // What Blitzkrieg's profile would get (v2.3.5 findStartposesFromCurrentLevel, by x, its default): each
    // StartPosObject in m_objects, its x against the level length; where the object starts from too.
    if (op == "blitz_probe") {
        std::vector<std::string> found;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (auto spo = typeinfo_cast<StartPosObject*>(obj)) {
                auto sp = spOf(spo);
                found.push_back(fmt::format("{:.2f}% x {:.1f} start {:.1f} game {:.1f},{:.1f}{}",
                    spo->getPositionX() / pl->m_levelLength * 100.f, spo->getPositionX(), spo->m_startPosition.x,
                    spo->m_positionX, spo->m_positionY, sp ? fmt::format(" (SP {}, {:.2f}%)", sp->id, sp->percent) : ""));
            }
        }
        log::info("Smoke test: BLITZ {}: {} startposes [{}], level length {:.1f}, paused {}", rest, found.size(),
            fmt::join(found, "; "), pl->m_levelLength, pl->m_isPaused);
        return next();
    }
    // A notification with the game's time scaled (as a speedhack does): it stays NOTICE_SECONDS by the clock.
    if (op == "notice_clock") {
        auto scheduler = CCDirector::get()->getScheduler();
        t.noticeWasScale = scheduler->getTimeScale();
        t.noticeScale = utils::numFromString<float>(rest).unwrapOr(1.f);
        scheduler->setTimeScale(t.noticeScale);
        t.noticeStart = std::chrono::steady_clock::now();
        t.noticeSeenMs = -1;
        t.noticeHiddenMs = -1;
        notify(NotificationIcon::Warning, Msg::TooEarly, autoPartSeconds());
        return smokeNoticeClock();
    }
    // "blocksave:<SP index>:<1|0>": its file can't be written (storage::blockSave), or can again.
    if (op == "blocksave") {
        size_t i = static_cast<size_t>(arg(0, 0));
        if (i >= sps.size()) {
            log::warn("Smoke test: BLOCKSAVE: no SP {}", i);
            return next();
        }
        storage::blockSave(sps[i]->id, arg(1, 1) != 0);
        return next();
    }
    // "holdreserve:<SP index>:<1|0>": its reserve file held by "another program" (storage::holdReserve), or let go.
    if (op == "holdreserve") {
        size_t i = static_cast<size_t>(arg(0, 0));
        if (i >= sps.size()) {
            log::warn("Smoke test: HOLDRESERVE: no SP {}", i);
            return next();
        }
        storage::holdReserve(sps[i]->id, arg(1, 1) != 0);
        return next();
    }
    // "holdsp:<SP index>:<1|0>": the same for its own file (storage::holdSP).
    if (op == "holdsp") {
        size_t i = static_cast<size_t>(arg(0, 0));
        if (i >= sps.size()) {
            log::warn("Smoke test: HOLDSP: no SP {}", i);
            return next();
        }
        storage::holdSP(sps[i]->id, arg(1, 1) != 0);
        return next();
    }
    // "length:<SP index>:<tenths>": its own length asked for, as the SP list's slider does.
    if (op == "length") {
        size_t i = static_cast<size_t>(arg(0, 0));
        if (i >= sps.size()) {
            log::warn("Smoke test: LENGTH: no SP {}", i);
            return next();
        }
        core::setLength(sps[i], arg(1, 6));
        auto len = core::length(sps[i]);
        log::info("Smoke test: LENGTH SP {}: {} tenths{}, most {}; auto part {} steps, asked for {}, reserve {}", sps[i]->id,
            len.tenths, len.waits ? " (waits)" : "", len.most, sps[i]->handoff(), sps[i]->wanted, sps[i]->reserveSteps());
        return next();
    }
    if (op == "rename") {
        auto nameAt = rest.find(':');
        return smokeRename(static_cast<size_t>(arg(0, 0)), nameAt == std::string::npos ? std::string() : rest.substr(nameAt + 1));
    }
    if (op == "resave") return smokeResave(rest == "edit");
    // The pause menu, and out of it through its buttons.
    if (op == "pause") {
        t.pausing = true;
        pl->pauseGame(false);
        t.pausing = false;
        return afterFrames(20, nextAction);
    }
    // Out of the level from the pause menu into the main menu, past onQuit: the test ends there.
    if (op == "pause_menu") {
        log::info("Smoke test: into the main menu, the level not quit");
        CCDirector::get()->replaceScene(MenuLayer::scene(false));
        return afterFrames(120, finishSmokeTest);
    }
    // Out of the level past onQuit, the main menu put in its place as "pause_menu" does (as some ways out go: the pause
    // menu's Edit in the player's own levels, another mod's own exit), then into a level again ("menu_reenter" the same
    // one, "menu_reenter:<id or name>" another), the script going on there: what the mod kept of the level left that way.
    // "level_reenter" ("level_reenter:<id or name>"): from this level straight into one, no menu between, as a mod with
    // a "next level" of its own could go: the new level is made before this one goes.
    if (op == "menu_reenter" || op == "level_reenter") {
        GJGameLevel* level = rest.empty() ? t.level.data() : smokeLevel(rest);
        if (!level) {
            log::error("Smoke test: {}: no level {}", op, rest);
            return next();
        }
        t.reentering = true;
        t.wait = SmokeTest::Wait::None;
        t.stepsLeft = -1;
        t.placeAtX.clear();
        t.placed = 0;
        t.level = level;
        if (op == "level_reenter") {
            log::info("Smoke test: straight into \"{}\" past onQuit: {} SPs in the session, {} unsaved",
                level->m_levelName, g_session.sps.size(), g_session.unsaved.size());
            // Outside the level's own update, as a button's callback would be.
            Loader::get()->queueInMainThread([] {
                CCDirector::get()->replaceScene(PlayLayer::scene(g_smoke.level, false));
            });
            return;
        }
        log::info("Smoke test: into the main menu past onQuit, then into \"{}\": {} SPs in the session, {} unsaved",
            level->m_levelName, g_session.sps.size(), g_session.unsaved.size());
        CCDirector::get()->replaceScene(MenuLayer::scene(false));
        afterFrames(150, [] {
            log::info("Smoke test: entering \"{}\" from the main menu (PlayLayer {})", g_smoke.level->m_levelName,
                PlayLayer::get() ? "still there" : "gone");
            CCDirector::get()->replaceScene(PlayLayer::scene(g_smoke.level, false));
        });
        return;
    }
    if (op == "resume" || op == "pause_restart" || op == "pause_practice" || op == "pause_normal") {
        auto pause = CCScene::get()->getChildByType<PauseLayer>(0);
        if (!pause) log::error("Smoke test: no pause menu");
        else if (op == "resume") pause->onResume(nullptr);
        else if (op == "pause_restart") pause->onRestart(nullptr);
        else if (op == "pause_practice") pause->onPracticeMode(nullptr);
        else pause->onNormalMode(nullptr);
        return afterFrames(30, nextAction);
    }
    if (op == "switchers") {
        logSwitchers(rest);
        return next();
    }
    // The level as a platformer one, in memory ("platformer:on"), put back at the end: keys the mod leaves to the game there.
    if (op == "platformer") {
        bool was = pl->m_isPlatformer;
        pl->m_isPlatformer = rest == "on";
        g_smoke.restores.push_back([was] { if (auto pl = PlayLayer::get()) pl->m_isPlatformer = was; });
        log::info("Smoke test: platformer {} (was {})", pl->m_isPlatformer, was);
        return next();
    }
    // What player 1 holds as the game has it (left / right), and the SP the attempt is from.
    if (op == "holding") {
        auto p = pl->m_player1;
        // And what the game was given (press(): 1-3 player 1 jump, left, right; 4-6 player 2), the auto part's own.
        auto holds = [](Holds const& h) { return fmt::format("{}{}{}{}{}{}", +h[1], +h[2], +h[3], +h[4], +h[5], +h[6]); };
        log::info("Smoke test: HOLDING {}: left {}, right {}, x {:.1f}, active {}; given to the game {}, the auto part {} "
            "(game {}, player {})", rest, p->m_holdingLeft, p->m_holdingRight, p->m_position.x,
            g_session.active ? fmt::format("SP {}", g_session.active->id) : std::string("none"), holds(g_rec.holds),
            g_play.sp && g_play.controlling ? "on" : "off", holds(g_play.gameHolds), holds(g_play.userHolds));
        return next();
    }
    // "gd_action:<id>": one of GD's own actions (GJKeybindManager's ids, 2.2091) pressed and let go, the way its keys reach
    // the level (UILayer::handleAction): 10016-10018 are its startpos keys (None, Next, Previous), unbound by default.
    if (op == "gd_action") {
        int a = utils::numFromString<int>(rest).unwrapOr(0);
        if (!pl->m_uiLayer) {
            log::error("Smoke test: GD ACTION {}: no UILayer", a);
            return next();
        }
        auto name = GJKeybindManager::actionToString(a);
        bool took = pl->m_uiLayer->handleAction(a, true, 0.0);
        pl->m_uiLayer->handleAction(a, false, 0.0);
        log::info("Smoke test: GD ACTION {} {}: handled {}", a, name ? name : "?", took);
        return afterFrames(10, nextAction);
    }
    // GD's own key bindings (2.2091): what it does on the mod's keys and on A / D, and every action bound with its keys.
    if (op == "gd_keys") {
        auto km = GJKeybindManager::sharedState();
        auto nameOf = [](int a) {
            auto s = GJKeybindManager::actionToString(a);
            return std::string(s ? s : "?");
        };
        auto actions = [km, nameOf](enumKeyCodes key) {
            std::vector<std::string> out;
            for (int a : km->actionsForKey(key, false, false, false)) out.push_back(fmt::format("{} {}", a, nameOf(a)));
            return fmt::format("[{}]", fmt::join(out, ", "));
        };
        for (auto [name, key] : std::initializer_list<std::pair<char const*, enumKeyCodes>>{{"V", KEY_V}, {"Comma", KEY_OEMComma},
                 {"Period", KEY_OEMPeriod}, {"Delete", KEY_Delete}, {"A", KEY_A}, {"D", KEY_D}, {"Q", KEY_Q}, {"E", KEY_E}}) {
            log::info("Smoke test: GD KEYS {}: {}", name, actions(key));
        }
        std::map<int, std::vector<std::string>> all;
        for (auto const& [chord, acts] : km->m_chordToActions) {
            for (int a : acts) all[a].push_back(GJKeybindManager::chordToString(chord));
        }
        for (auto const& [a, chords] : all) {
            log::info("Smoke test: GD KEYS action {} {}: {}", a, nameOf(a), fmt::join(chords, " "));
        }
        return next();
    }
    // GD's own startposes on the pause menu (2.2091): "label" (its label and index), "browser" (its list of
    // startposes, what each is), "next" / "prev" (its arrows, through their buttons), "stats" (what the level keeps per
    // startpos: k135 deaths, k137 attempts).
    if (op == "gd_pause") {
        auto pause = CCScene::get()->getChildByType<PauseLayer>(0);
        if (!pause) {
            log::error("Smoke test: GD PAUSE {}: no pause menu", rest);
            return next();
        }
        auto what = [](CCObject* o) -> std::string {
            auto obj = typeinfo_cast<GameObject*>(o);
            if (!obj) return "not an object";
            auto spo = typeinfo_cast<StartPosObject*>(obj);
            auto sp = spo ? spOf(spo) : nullptr;
            return fmt::format("{} {} at {:.0f}", spo ? "startpos" : fmt::format("object {}", obj->m_objectID),
                sp ? fmt::format("of SP {}", sp->id) : (spo ? "of the level" : "(not a startpos)"), obj->getPositionX());
        };
        auto label = [pause, what, pl] {
            auto count = [](CCArray* a) { return a ? static_cast<int>(a->count()) : -1; };
            return fmt::format("label \"{}\", index {}, the game's startpos {}; m_startPosObjects {}, for the current mode {}, "
                "the picker's list {}",
                pause->m_startposLabel ? std::string(pause->m_startposLabel->getString()) : std::string("none"),
                pause->m_startPosIndex, pl->m_startPosObject ? what(pl->m_startPosObject) : std::string("none"),
                count(pl->m_startPosObjects), count(pl->getStartPosObjectsForCurrentMode()),
                !pause->m_startPositions ? "none" : pause->m_startPositions == pl->m_startPosObjects ? "m_startPosObjects" : "its own");
        };
        if (rest == "label") {
            log::info("Smoke test: GD PAUSE label: {}", label());
            return next();
        }
        // What the game's list "for the current mode" goes by (getStartPosObjectsForCurrentMode): the level's
        // dword at +0x4c4 (2: every startpos), practice mode (byte +0x32e0 of the PlayLayer), each startpos's
        // settings byte at +0x1d9; with the members' own offsets, to name them.
        if (rest == "why") {
            auto at = [](void const* o, void const* m) { return reinterpret_cast<uintptr_t>(m) - reinterpret_cast<uintptr_t>(o); };
            auto byteAt = [](void const* o, uintptr_t off) { return *(reinterpret_cast<uint8_t const*>(o) + off); };
            auto lvl = pl->m_level;
            std::vector<std::string> sps;
            for (auto obj : CCArrayExt<GameObject*>(pl->m_startPosObjects)) {
                auto spo = typeinfo_cast<StartPosObject*>(obj);
                auto s = spo ? spo->m_startSettings : nullptr;
                if (!s) continue;
                sps.push_back(fmt::format("{} +0x1d9={} disable={} online={} name \"{}\"", what(obj), byteAt(s, 0x1d9),
                    s->m_disableStartPos, s->m_online, s->m_startPosName));
            }
            auto s0 = sps.empty() ? nullptr : typeinfo_cast<StartPosObject*>(pl->m_startPosObjects->objectAtIndex(0));
            log::info("Smoke test: GD PAUSE why: the pause's byte +0x268 (m_isEditorLevel: the arrows used, for "
                "getQueuedStartPos) {}, queued {}; level type {} (m_levelType at +{:#x}), dword +0x4c4 {}, practice {} "
                "(m_isPracticeMode at +{:#x}, byte +0x32e0 {}); settings offsets: m_disableStartPos +{:#x}, m_online +{:#x}; "
                "startposes [{}]",
                pause->m_isEditorLevel, pause->getQueuedStartPos() ? what(pause->getQueuedStartPos()) : std::string("none"),
                static_cast<int>(lvl->m_levelType), at(lvl, &lvl->m_levelType),
                *reinterpret_cast<int const*>(reinterpret_cast<uint8_t const*>(lvl) + 0x4c4), pl->m_isPracticeMode,
                at(pl, &pl->m_isPracticeMode), byteAt(pl, 0x32e0),
                s0 ? at(s0->m_startSettings, &s0->m_startSettings->m_disableStartPos) : 0,
                s0 ? at(s0->m_startSettings, &s0->m_startSettings->m_online) : 0, fmt::join(sps, "; "));
            return next();
        }
        if (rest == "stats") {
            log::info("Smoke test: GD PAUSE stats: k135 \"{}\", k137 \"{}\"", std::string(pl->m_level->m_startPosDeathCounts),
                std::string(pl->m_level->m_startPosAttemptHistory));
            return next();
        }
        if (rest == "browser") {
            pause->onShowStartposBrowser(nullptr);
            return afterFrames(10, [what] {
                auto browser = CCScene::get()->getChildByType<StartPosBrowser>(0);
                if (!browser) {
                    log::error("Smoke test: GD PAUSE browser: no list");
                    return afterFrames(2, nextAction);
                }
                std::vector<std::string> items;
                if (browser->m_startPosObjects) {
                    for (auto o : CCArrayExt<CCObject*>(browser->m_startPosObjects)) items.push_back(what(o));
                }
                log::info("Smoke test: GD PAUSE browser: {} entries, selected {}: [{}]", items.size(), browser->m_selectedCellIdx,
                    fmt::join(items, "; "));
                captureScreen("smoke-gd-browser.png");
                browser->onClose(nullptr);
                afterFrames(10, nextAction);
            });
        }
        if (rest == "next" || rest == "prev") {
            // Its arrows: the buttons that call PauseLayer::onChangeStartpos (the game's own function), left and right.
            auto target = reinterpret_cast<void*>(geode::base::get() + 0x4d93c0);
            std::vector<CCMenuItemSpriteExtra*> arrows;
            std::function<void(CCNode*)> walk = [&](CCNode* n) {
                if (auto item = typeinfo_cast<CCMenuItemSpriteExtra*>(n)) {
                    auto sel = item->m_pfnSelector;
                    void* raw = nullptr;
                    std::memcpy(&raw, &sel, sizeof raw);
                    if (raw == target) arrows.push_back(item);
                }
                for (auto child : CCArrayExt<CCNode*>(n->getChildren())) walk(child);
            };
            walk(pause);
            std::sort(arrows.begin(), arrows.end(), [](auto a, auto b) {
                return a->convertToWorldSpaceAR({0, 0}).x < b->convertToWorldSpaceAR({0, 0}).x;
            });
            if (arrows.size() != 2) {
                log::error("Smoke test: GD PAUSE {}: {} arrow buttons", rest, arrows.size());
                return next();
            }
            log::info("Smoke test: GD PAUSE {} (tags {} {}), before: {}", rest, arrows[0]->getTag(), arrows[1]->getTag(), label());
            arrows[rest == "prev" ? 0 : 1]->activate();
            return afterFrames(10, [label] {
                log::info("Smoke test: GD PAUSE after the arrow: {}", label());
                afterFrames(2, nextAction);
            });
        }
        if (rest == "create") {
            // Its "create startpos": the popup, and its create button, as is. Only where the menu has GD's startpos
            // label: creating one updates it (PauseLayer::onChangeStartpos), and with none the game crashes.
            if (!pause->m_startposLabel) {
                log::error("Smoke test: GD PAUSE create: the pause menu has no startpos label (no create button either)");
                return next();
            }
            std::vector<CCObject*> before(pl->m_objects->data->arr, pl->m_objects->data->arr + pl->m_objects->count());
            log::info("Smoke test: GD PAUSE create, before: {} objects; {}", before.size(), label());
            pause->onCreateStartpos(nullptr);
            return afterFrames(10, [label, before] {
                auto popup = CCScene::get()->getChildByType<CreateStartPosPopup>(0);
                if (!popup) {
                    log::error("Smoke test: GD PAUSE create: no popup");
                    return afterFrames(2, nextAction);
                }
                popup->onCreate(nullptr);
                afterFrames(10, [label, before] {
                    auto pl = PlayLayer::get();
                    if (!pl) return;
                    // Where the new objects went in m_objects (at the end, or among the level's), and how many of
                    // the level's objects are not in their places any more.
                    std::unordered_set<CCObject*> had(before.begin(), before.end());
                    std::vector<std::string> added;
                    size_t moved = 0;
                    for (unsigned int i = 0; i < pl->m_objects->count(); i++) {
                        auto obj = pl->m_objects->objectAtIndex(i);
                        if (!had.contains(obj)) {
                            added.push_back(fmt::format("{} ({})", i, typeinfo_cast<StartPosObject*>(obj) ? "startpos" : "other"));
                        }
                        else if (i >= before.size() || before[i] != obj) moved++;
                    }
                    log::info("Smoke test: GD PAUSE create, after: {} objects, new at [{}], {} of the {} before out of their "
                        "places, blanks in {}; {}", pl->m_objects->count(), fmt::join(added, ", "), moved, before.size(),
                        storage::blanksShown(), label());
                    afterFrames(2, nextAction);
                });
            });
        }
        log::error("Smoke test: GD PAUSE {}: no such step", rest);
        return next();
    }
    // The SP list over the pause menu, and the popup on top closed.
    if (op == "pause_list") {
        if (auto pause = CCScene::get()->getChildByType<PauseLayer>(0)) splist::open(pause);
        else log::error("Smoke test: no pause menu");
        return afterFrames(30, nextAction);
    }
    if (op == "close_popup") {
        closeTopPopup();
        return afterFrames(20, nextAction);
    }
    // "press:<id>": a button of the mod's (its ID without the mod's prefix) or any other, by its node ID.
    if (op == "press") {
        // Buttons may change the auto part's length, the player's setting: as it was at the end.
        if (!t.autoPartKept) {
            t.autoPartKept = true;
            double was = Mod::get()->getSettingValue<double>("auto-part-length");
            t.restores.push_back([was] { Mod::get()->setSettingValue<double>("auto-part-length", was); });
        }
        pressButton(rest.find('/') == std::string::npos ? fmt::format("{}/{}", Mod::get()->getID(), rest) : rest);
        log::info("Smoke test: auto part length now {:.2f} s", autoPartSeconds());
        return afterFrames(10, nextAction);
    }
    // Where restarts go now, whether the game is paused, where the player and the camera are, the music.
    if (op == "state") {
        auto audio = FMODAudioEngine::sharedEngine();
        bool musicPaused = false;
        if (audio->m_backgroundMusicChannel) audio->m_backgroundMusicChannel->getPaused(&musicPaused);
        log::info("Smoke test: STATE {}: paused {}, active {}, startpos {}, player {:.1f},{:.1f}, camera {:.1f},{:.1f}, "
            "step {}, auto part {}, attempt {}, music {} ms, music paused {}; level: best {}%, attempts {}, completed now {}, "
            "test mode {}", rest, pl->m_isPaused, activeLabel(),
            spOf(pl->m_startPosObject) ? fmt::format("of SP {}", spOf(pl->m_startPosObject)->id)
            : (pl->m_startPosObject ? "of the level" : "none"), pl->m_player1->getPositionX(), pl->m_player1->getPositionY(),
            pl->m_gameState.m_cameraPosition.x, pl->m_gameState.m_cameraPosition.y, g_rec.step,
            g_play.sp ? fmt::format("of SP {} at step {}", g_play.sp->id, g_play.step) : "none", pl->m_attempts,
            audio->getMusicTimeMS(0), musicPaused, pl->m_level->m_normalPercent.value(), pl->m_level->m_attempts.value(),
            pl->m_hasCompletedLevel, pl->m_isTestMode);
        return next();
    }
    // The mod's switcher: what it goes through (* where restarts go now), the startpos the game has, test mode, whose
    // checkpoint the game has, the last notification.
    if (op == "switcher") {
        auto now = current();
        std::vector<std::string> items;
        for (auto const& e : entries()) {
            float x = e.sp ? e.sp->x : e.startPos ? e.startPos->getPositionX() : 0.f;
            bool disabled = e.startPos && e.startPos->m_startSettings && e.startPos->m_startSettings->m_disableStartPos;
            items.push_back(fmt::format("{}{} x {:.0f}{}", e == now ? "*" : "", labelOf(e), x, disabled ? " disabled" : ""));
        }
        auto startPos = pl->m_startPosObject;
        auto sp = spOf(startPos);
        auto cp = currentCheckpoint(pl);
        log::info("Smoke test: SWITCHER {}: [{}], startpos {}, test mode {}, checkpoint {}, practice {} ({} checkpoints), "
            "player x {:.1f}, auto part {}, SP list row {}, notice \"{}\"", rest, fmt::join(items, "; "),
            sp ? fmt::format("of SP {}", sp->id)
               : startPos ? fmt::format("of the level at x {:.0f}", startPos->getPositionX()) : std::string("none"),
            pl->m_isTestMode, !cp ? "none" : (g_session.active && cp == g_session.active->cp) ? "the SP's" : "the game's",
            pl->m_isPracticeMode, pl->m_checkpointArray->count(), pl->m_player1->getPositionX(),
            g_play.sp ? fmt::format("of SP {}", g_play.sp->id) : "none",
            core::onLevelStartPos() ? "none" : g_session.active ? fmt::format("SP {}", g_session.active->id) : "level start",
            g_lastNotice);
        return next();
    }
    // The game's time slowed down or sped up as a speedhack does (Eclipse's scales the scheduler's time), put back
    // at the end.
    if (op == "time_scale") {
        auto scheduler = CCDirector::get()->getScheduler();
        float was = scheduler->getTimeScale();
        t.restores.push_back([was] { CCDirector::get()->getScheduler()->setTimeScale(was); });
        scheduler->setTimeScale(utils::numFromString<float>(rest).unwrapOr(1.f));
        log::info("Smoke test: time scale {} now (was {})", scheduler->getTimeScale(), was);
        return next();
    }
    // The notices about the level's startposes on the screen now (one at most).
    if (op == "level_notices") {
        int count = 0;
        for (auto node : CCArrayExt<CCNode*>(OverlayManager::get()->getChildren())) {
            if (typeinfo_cast<LevelNotice*>(node)) count++;
        }
        log::info("Smoke test: LEVEL NOTICES {}: {} on the screen, timed {}, hiding {}", rest, count,
            g_levelNoticeTimed, g_levelNoticeHiding);
        return next();
    }
    // The notice about the level's startposes once more at once, as entering again while it's up would show it.
    if (op == "level_notice_again") {
        levelStartPosNotice(static_cast<size_t>(arg(0, 2)), !g_session.levelShown);
        return next();
    }
    // A startpos of the level in the switcher (by x) disabled, as its Disable checkbox does.
    // A restart from the level's own startpos i (by x), the way a switcher makes one.
    if (op == "level_from") {
        size_t i = static_cast<size_t>(arg(0, 0));
        auto const& level = g_session.levelStartPoses;
        if (i >= level.size()) {
            log::error("Smoke test: no startpos {} of the level", i);
            return next();
        }
        pl->setActiveStartPosObject(level[i].object);
        pl->resetLevel();
        logRestart(pl, fmt::format("the level's startpos {} at x {:.0f}", i, level[i].x));
        return next();
    }
    if (op == "disable_startpos") {
        size_t i = static_cast<size_t>(arg(0, 0));
        auto const& level = g_session.levelStartPoses;
        if (i < level.size() && level[i].object->m_startSettings) {
            level[i].object->m_startSettings->m_disableStartPos = true;
            log::info("Smoke test: the level's startpos at x {:.0f} disabled", level[i].x);
        }
        else log::error("Smoke test: no startpos {} of the level", i);
        return next();
    }
    if (op == "trace") {
        g_smoke.trace = rest == "on";
        return next();
    }
    if (op == "speed_log") {
        g_smoke.speedLog = rest == "on";
        return next();
    }
    if (op == "look_log") {
        g_smoke.lookLog = rest == "on";
        return next();
    }
    // The next hit outside an auto part a real death (no noclip): another mod's switch after death, a respawn. After
    // it the test starts from its next SP; "die_next:own": the game's own restart after it (a repeated part's).
    if (op == "die_next") {
        t.dying = true;
        t.dieOwn = rest == "own";
        return next();
    }
    // Repeating a part, as the popup's Start sets it up: "loop:<from>:<to>:<count>[:<flags>]", from -1 the level start
    // or an SP's index, to "s<index>" an SP or a percent, flags e endless, r in a row, q no notices; and the restart from
    // its start (paused: behind the menu). "loop:default" what the popup starts with.
    if (op == "loop") {
        auto setup = core::loopSetup();
        if (rest != "default") {
            setup = {};
            int from = arg(0, -1);
            if (from >= 0 && static_cast<size_t>(from) < sps.size()) setup.from = sps[from];
            std::string to = args.size() > 1 ? args[1] : "100";
            if (to.starts_with("s")) {
                size_t i = static_cast<size_t>(utils::numFromString<int>(to.substr(1)).unwrapOr(0));
                if (i < sps.size()) setup.to = sps[i];
            }
            else setup.toPercent = utils::numFromString<float>(to).unwrapOr(100.f);
            setup.count = arg(2, 0);
            std::string flags = args.size() > 3 ? args[3] : "";
            setup.endless = flags.find('e') != std::string::npos;
            setup.inRow = flags.find('r') != std::string::npos;
            setup.notices = flags.find('q') == std::string::npos;
        }
        if (core::startLoop(setup)) {
            Entry to{setup.from};
            if (pl->m_isPaused) restartPaused(pl, to);
            else restartFrom(pl, to);
        }
        t.phaseStartX = pl->m_player1->m_position.x;
        return afterFrames(2, nextAction);
    }
    if (op == "loop_key") {
        log::info("Smoke test: the repeat key {}", loopKey() ? "taken" : "not taken");
        return afterFrames(2, nextAction);
    }
    if (op == "loop_state") {
        auto const& l = g_loop;
        log::info("Smoke test: LOOP {}: on {}, set {}, passes {}, in a row {}, from start {}, passed {}; from {} to {} "
            "({:.2f}% to {:.2f}%), count {}, endless {}, in a row {}, notices {}; player at x {:.1f}, dead {}, paused {}, "
            "practice {}, active {}", rest, l.on, l.set, l.passes, l.streak, l.fromStart, l.passed, labelOf(l.setup.from),
            l.setup.to ? labelOf(l.setup.to) : std::string("a percent"), core::loopFromPercent(l.setup), core::loopToPercent(l.setup),
            l.setup.count, l.setup.endless, l.setup.inRow, l.setup.notices, pl->m_player1->m_position.x,
            pl->m_player1->m_isDead, pl->m_isPaused, pl->m_isPracticeMode, activeLabel());
        return next();
    }
    // What the repeat popup and the SP list show of it: labels, fields, whether buttons can be pressed.
    if (op == "loop_ui") {
        std::vector<std::string> parts;
        for (auto id : {"loop-from", "loop-to-percent", "loop-to-note", "loop-count", "loop-endless-sign", "loop-hint",
                 "loop-start", "loop-stop", "loop-count-minus", "loop-endless", "loop-in-row", "loop-notices",
                 "loop-part-label", "loop-button"}) {
            auto node = CCScene::get()->getChildByIDRecursive(fmt::format("{}/{}", Mod::get()->getID(), id));
            std::string what = "none";
            if (auto label = typeinfo_cast<CCLabelBMFont*>(node)) {
                what = fmt::format("\"{}\" {:.2f}{}", label->getString(), label->getScale(), label->isVisible() ? "" : " hidden");
            }
            else if (auto input = typeinfo_cast<TextInput*>(node)) {
                what = fmt::format("[{}]{}", input->getString(), input->isVisible() ? "" : " hidden");
            }
            else if (auto toggler = typeinfo_cast<CCMenuItemToggler*>(node)) what = toggler->isToggled() ? "ticked" : "unticked";
            else if (auto item = typeinfo_cast<CCMenuItem*>(node)) what = item->isEnabled() ? "enabled" : "disabled";
            parts.push_back(fmt::format("{} {}", id, what));
        }
        log::info("Smoke test: LOOP UI {}: {}", rest, fmt::join(parts, ", "));
        return next();
    }
    // "input:<id>:<text>": text typed into a text field of the mod's, by its ID without the prefix (its callback too).
    if (op == "input") {
        auto id = fmt::format("{}/{}", Mod::get()->getID(), args.empty() ? "" : args[0]);
        auto typed = args.size() > 1 ? rest.substr(args[0].size() + 1) : std::string();
        auto input = typeinfo_cast<TextInput*>(CCScene::get()->getChildByIDRecursive(id));
        if (!input) log::error("Smoke test: no text field {}", id);
        else {
            input->setString(typed, true);
            log::info("Smoke test: typed \"{}\" into {}, it holds \"{}\"", typed, id, std::string(input->getString()));
        }
        return afterFrames(5, nextAction);
    }
    // "type:<id>:<text>": the whole field selected and the text typed (or pasted) the way the keyboard puts it in:
    // through the field's filter and length limit, unlike "input:". An empty text erases the field (Backspace).
    if (op == "type") {
        auto id = fmt::format("{}/{}", Mod::get()->getID(), args.empty() ? "" : args[0]);
        auto typed = args.size() > 1 ? rest.substr(args[0].size() + 1) : std::string();
        auto input = typeinfo_cast<TextInput*>(CCScene::get()->getChildByIDRecursive(id));
        if (!input) log::error("Smoke test: no text field {}", id);
        else {
            std::string was = input->getString();
            // As a click on the field and Ctrl+A, then the keys: the text goes to the field the keyboard is attached to.
            input->focus();
            input->setSelection(0, -1);
            auto ime = CCIMEDispatcher::sharedDispatcher();
            if (typed.empty()) ime->dispatchDeleteBackward();
            else ime->dispatchInsertText(typed.c_str(), static_cast<int>(typed.size()), KEY_None);
            input->unfocus();
            log::info("Smoke test: keyboard typed \"{}\" into {} (it held \"{}\"), it holds \"{}\"", typed, id, was,
                std::string(input->getString()));
        }
        return afterFrames(5, nextAction);
    }
    // "lag:<ms>": this frame that long now; "lag:<ms>:<x>": one step that long once player 1 is at x (a lag spike
    // where an SP gets placed, say), once.
    if (op == "lag") {
        int ms = std::clamp(arg(0, 250), 1, 5000);
        if (args.size() > 1) {
            g_smoke.lagMs = ms;
            g_smoke.lagAtX = utils::numFromString<float>(args[1]).unwrapOr(NAN);
            log::info("Smoke test: LAG {} ms armed for x {:.1f}", ms, g_smoke.lagAtX);
            return next();
        }
        log::info("Smoke test: LAG {} ms now at x {:.1f}", ms, pl->m_player1->m_position.x);
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return next();
    }
    // The auto part's length setting as Geode read it from mod.json: its arrows' and slider's steps.
    // Each SP's percent: as placed (the game's then, what other mods get at a restart), by the level's time at its x
    // (startPosPercent, the switcher's for the level's startposes), Blitzkrieg's stage for it (by the time to the
    // level's last object), and by x.
    if (op == "percents") {
        float length = pl->m_levelLength;
        float time = pl->timeForPos({length, 0.f}, 0, 0, true, 0);
        log::info("Smoke test: PERCENTS level length {:.1f}, its time {:.3f}, timestamp {} ({:.3f} s), by time {}", length, time,
            pl->m_level->m_timestamp, pl->m_level->m_timestamp / 240.f, pl->m_level->m_timestamp > 0);
        for (auto const& sp : sps) {
            float x = objectPosition(*sp).x;
            float at = pl->timeForPos({x, 0.f}, 0, 0, true, 0);
            log::info("Smoke test: PERCENTS SP {} x {:.1f}: placed {:.2f}%, by the level's time {:.2f}%, Blitzkrieg {:.2f}%, by x {:.2f}%, "
                "time {:.3f}", sp->id, x, sp->percent, startPosPercent(pl, x), time > 0 ? at / time * 100.f : 0.f,
                length > 0 ? x / length * 100.f : 0.f, at);
        }
        for (auto const& l : g_session.levelStartPoses) {
            float at = pl->timeForPos({l.x, 0.f}, 0, 0, true, 0);
            log::info("Smoke test: PERCENTS the level's startpos x {:.1f}: {:.2f}%, Blitzkrieg {:.2f}%, by x {:.2f}%, time {:.3f}",
                l.x, l.percent, time > 0 ? at / time * 100.f : 0.f, length > 0 ? l.x / length * 100.f : 0.f, at);
        }
        return next();
    }
    // Labels with a percent on screen (Mega Hack's best run among them), and the game's percent now against the
    // mod's way of counting it (startPosPercent) at the player's x.
    if (op == "labels") {
        std::vector<std::string> found;
        std::function<void(CCNode*)> walk = [&](CCNode* node) {
            if (auto label = typeinfo_cast<CCLabelBMFont*>(node)) {
                std::string_view s = label->getString() ? label->getString() : "";
                if (s.find('%') != std::string_view::npos) found.push_back(fmt::format("\"{}\"{}", s, label->isVisible() ? "" : " (hidden)"));
            }
            if (!node->getChildren()) return;
            for (auto child : CCArrayExt<CCNode*>(node->getChildren())) walk(child);
        };
        if (auto scene = CCDirector::get()->getRunningScene()) walk(scene);
        float x = pl->m_player1->m_position.x;
        log::info("Smoke test: LABELS {}: [{}]; the game's percent {:.3f}, the mod's way at x {:.1f}: {:.3f}, level time {:.4f}",
            rest, fmt::join(found, ", "), pl->getCurrentPercent(), x, startPosPercent(pl, x), pl->m_gameState.m_levelTime);
        return next();
    }
    if (op == "bar") {
        t.barSteps = arg(0, 10);
        return next();
    }
    if (op == "setting_steps") {
        if (auto s = geode::cast::typeinfo_pointer_cast<FloatSettingV3>(Mod::get()->getSetting("auto-part-length"))) {
            log::info("Smoke test: auto part length setting: arrows {} step {}, big arrows {}, slider {} step {}",
                s->isArrowsEnabled(), s->getArrowStepSize(), s->isBigArrowsEnabled(), s->isSliderEnabled(), s->getSliderSnap());
        }
        return next();
    }
    if (op == "click_at") {
        t.click = {};
        t.click.armed = true;
        t.click.press = args.size() < 2 || args[1] != "none";  // "click_at:<step>:none": only watched
        t.click.fixedAt = arg(0, 0);
        g_smokeTakeover = true;
        log::info("Smoke test: CLICK at auto part step {} in the next attempt from an SP", t.click.fixedAt);
        return next();
    }
    if (op == "click") {
        t.click = {};
        t.click.armed = true;
        t.click.press = rest != "none";
        t.click.offset = arg(0, 0);
        g_smokeTakeover = true;
        log::info("Smoke test: CLICK {} in the next attempt from an SP", t.click.press ? fmt::format("at {:+}", t.click.offset) : "none");
        return next();
    }
    if (op == "fullmatch") {
        storage::fullMatch(rest != "off");
        log::info("Smoke test: FULLMATCH {}", rest);
        return next();
    }
    if (op == "hdcheck") {
        storage::checkHighDetail(pl, rest);
        return next();
    }
    if (op == "foreign") {
        t.foreignPlayers = arg(0, 0);
        log::info("Smoke test: FOREIGN: {} other players in the levels entered from here on", t.foreignPlayers);
        return next();
    }
    if (op == "foreign_counter") {
        smokeForeignCounter(rest != "off");
        return next();
    }
    if (op == "practice") {
        pl->togglePracticeMode(rest != "off");
        log::info("Smoke test: practice {}", pl->m_isPracticeMode);
        return next();
    }
    if (op == "checkpoint_at") {
        t.checkpointAtX = utils::numFromString<float>(rest).unwrapOr(NAN);
        return next();
    }
    if (op == "commands") {
        dumpCommands(pl, rest, arg(0, 2));
        return next();
    }
    if (op == "snapshots") {
        t.snapshots = rest != "off";
        log::info("Smoke test: the mod's hidden checkpoints {}", t.snapshots ? "on" : "off");
        return next();
    }
    if (op == "perf") {
        if (rest == "start") {
            g_perf = Perf{};
            g_perf.on = true;
            log::info("Smoke test: PERF start");
        } else {
            std::string_view tag = rest;
            if (tag.starts_with("report:")) tag.remove_prefix(7);
            perfReport(pl, tag);
            g_perf.on = false;
        }
        return next();
    }
    if (op == "sectionhooks") {
        g_forceSectionHooks = rest == "on";
        log::info("Smoke test: section hooks {} from the next level on", g_forceSectionHooks ? "forced on" : "as the mod has them");
        return next();
    }
    if (op == "watch") {
        g_smoke.watchX = rest == "off" ? NAN : utils::numFromString<float>(rest).unwrapOr(NAN);
        return next();
    }
    if (op == "camwatch") {
        g_smoke.camWatch = utils::numFromString<int>(rest).unwrapOr(0);
        return next();
    }
    // The level's objects of the given IDs between two x ("objects:200,201,202,203,1334:0:3000"): where, groups,
    // "idmap:<tag>": every object of m_objects as "place,unique ID,object ID,x,y,start x,start y,print" in
    // smoke-idmap-<tag>.csv (the mod's save dir): how another mod's options change the objects and their IDs. The
    // print: what the mod's prints take of an object (storage printOf with rotation), hashed the same way here.
    if (op == "idmap") {
        std::string out = "place,uid,oid,x,y,sx,sy,print\n";
        unsigned int i = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            uint64_t h = 1469598103934665603ull;
            auto add = [&h](auto const& value) {
                auto bytes = reinterpret_cast<unsigned char const*>(&value);
                for (size_t k = 0; k < sizeof(value); k++) h = (h ^ bytes[k]) * 1099511628211ull;
            };
            add(obj->m_objectID);
            add(obj->m_startPosition.x);
            add(obj->m_startPosition.y);
            add(obj->m_startRotationX);
            add(obj->m_startRotationY);
            add(obj->m_startScaleX);
            add(obj->m_startScaleY);
            add(obj->m_startFlipX);
            add(obj->m_startFlipY);
            if (obj->m_groups) {
                for (int g = 0; g < obj->m_groupCount && g < static_cast<int>(obj->m_groups->size()); g++) add((*obj->m_groups)[g]);
            }
            out += fmt::format("{},{},{},{:.1f},{:.1f},{:.1f},{:.1f},{:016x}\n", i++, obj->m_uniqueID, obj->m_objectID,
                obj->getPositionX(), obj->getPositionY(), obj->m_startPosition.x, obj->m_startPosition.y, h);
        }
        auto path = disk::saveDir() / fmt::format("smoke-idmap-{}.csv", rest);
        if (auto res = disk::writeStringSafe(path, out); res.isErr()) log::error("Smoke test: IDMAP {}: {}", rest, res.unwrapErr());
        else log::info("Smoke test: IDMAP {}: {} objects", rest, i);
        return next();
    }
    // "hdtriggers:<tag>[:<group>]": the high detail triggers the player has passed (by position), and with a group how
    // many of its objects are toggled off: a high detail toggle trigger's group, to see whether it fired (Б9: with
    // "ldm-shared" they fire as in a full entry, though out of the sections).
    if (op == "hdtriggers") {
        float px = pl->m_player1->getPositionX();
        int behind = 0, spawnOnly = 0;
        std::vector<std::string> passed;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            auto fx = typeinfo_cast<EffectGameObject*>(obj);
            if (!fx || !obj->m_isHighDetail || obj->getPositionX() >= px || obj->getPositionX() < 0.f) continue;
            if (fx->m_isSpawnTriggered || fx->m_isTouchTriggered) {
                spawnOnly++;
                continue;
            }
            behind++;
            if (passed.size() < 5) passed.push_back(fmt::format("{}@{:.0f}", obj->m_objectID, obj->getPositionX()));
        }
        int members = 0, off = 0;
        if (args.size() > 1) {
            int group = arg(1, 0);
            for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
                bool in = false;
                for (short i = 0; obj->m_groups && i < obj->m_groupCount; i++) in |= (*obj->m_groups)[i] == group;
                if (!in) continue;
                members++;
                off += obj->m_isGroupDisabled;
            }
        }
        log::info("Smoke test: HDTRIGGERS {}: player x {:.0f}, high detail triggers passed {} [{}], spawn/touch ones {}; "
            "group {}: {} objects, {} toggled off", args.empty() ? "" : args[0], px, behind, fmt::join(passed, " "),
            spawnOnly, args.size() > 1 ? args[1] : "-", members, off);
        return next();
    }
    // "level_ldm:<level>,<toggled 0/1>,<has it 0/1>": the level's Low Detail Mode flags set before entering it, as
    // Eclipse's Auto LDM sets the toggle on the level page (the test enters without that page).
    if (op == "level_ldm") {
        auto parts = utils::string::split(std::string(rest), ",");
        auto level = parts.size() == 3 ? smokeLevel(parts[0]) : nullptr;
        if (!level) {
            log::error("Smoke test: LEVEL_LDM: no level in {}", rest);
            return next();
        }
        level->m_lowDetailModeToggled = parts[1] == "1";
        level->m_lowDetailMode = parts[2] == "1";
        log::info("Smoke test: LEVEL_LDM {}: toggled {}, has it {}", parts[0], level->m_lowDetailModeToggled, level->m_lowDetailMode);
        return next();
    }
    // "ldm:<tag>": Low Detail Mode as the layer and the level have it, and the objects the level made.
    if (op == "ldm") {
        int high = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) high += obj->m_isHighDetail;
        log::info("Smoke test: LDM {}: layer {}, level has it {}, level toggled {}; {} objects, {} high detail", rest,
            pl->m_lowDetailMode, pl->m_level->m_lowDetailMode, pl->m_level->m_lowDetailModeToggled, pl->m_objects->count(), high);
        return next();
    }
    // "strcount:<tag>": the level string's objects, and those of them marked high detail (key 103), against what
    // the layer made.
    if (op == "strcount") {
        auto start = std::chrono::steady_clock::now();
        auto raw = std::string(ZipUtils::decompressString(pl->m_level->m_levelString, false, 0));
        auto parts = utils::string::split(raw, ";");
        size_t objects = 0, high = 0;
        std::map<int, int> byId;  // object ID: in the layer minus in the string
        for (size_t i = 1; i < parts.size(); i++) {
            if (parts[i].empty()) continue;
            objects++;
            auto fields = utils::string::split(parts[i], ",");
            bool isHigh = false;
            int id = 0;
            for (size_t k = 0; k + 1 < fields.size(); k += 2) {
                if (fields[k] == "103") isHigh = fields[k + 1] == "1";
                if (fields[k] == "1") id = utils::numFromString<int>(fields[k + 1]).unwrapOr(0);
            }
            high += isHigh;
            if (!isHigh || !pl->m_lowDetailMode) byId[id]--;
        }
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) byId[obj->m_objectID]++;
        std::vector<std::string> extra;
        for (auto const& [id, n] : byId) {
            if (n != 0) extra.push_back(fmt::format("{}:{:+}", id, n));
        }
        log::info("Smoke test: STRCOUNT {}: objects by ID, the layer's against the string's: [{}]", rest, fmt::join(extra, " "));
        if (!parts.empty()) log::info("Smoke test: STRCOUNT {}: header {}", rest, parts[0].substr(0, 300));
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        int made = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) made += obj->m_isHighDetail;
        log::info("Smoke test: STRCOUNT {}: string {} objects, {} high detail, {} without them; layer {} objects, {} high "
            "detail made; Low Detail Mode {} (level has it {}, toggled {}); {} bytes compressed, {} raw, {:.1f} ms", rest,
            objects, high, objects - high, pl->m_objects->count(), made, pl->m_lowDetailMode, pl->m_level->m_lowDetailMode,
            pl->m_level->m_lowDetailModeToggled, pl->m_level->m_levelString.size(), raw.size(), ms);
        return next();
    }
    if (op == "objects") {
        std::set<int> ids;
        for (auto const& id : utils::string::split(args.size() > 0 ? args[0] : std::string(), ",")) {
            ids.insert(utils::numFromString<int>(id).unwrapOr(-1));
        }
        float from = args.size() > 1 ? utils::numFromString<float>(args[1]).unwrapOr(0.f) : 0.f;
        float to = args.size() > 2 ? utils::numFromString<float>(args[2]).unwrapOr(1e9f) : 1e9f;
        if (auto s = pl->m_levelSettings) {
            log::info("Smoke test: OBJECTS: the level starts as mode {} speed {} mini {} dual {} flipped {}", s->m_startMode,
                static_cast<int>(s->m_startSpeed), s->m_startMini, s->m_startDual, s->m_isFlipped);
        }
        int count = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            float x = obj->getPositionX();
            if (!ids.contains(obj->m_objectID) || x < from || x > to) continue;
            count++;
            std::vector<int> groups;
            for (short i = 0; obj->m_groups && i < obj->m_groupCount; i++) groups.push_back((*obj->m_groups)[i]);
            std::string extra;
            if (auto sp = typeinfo_cast<StartPosObject*>(obj); sp && sp->m_startSettings) {
                auto s = sp->m_startSettings;
                extra = fmt::format(", startpos: mode {} speed {} mini {} dual {} flipped {} disabled {}{}", s->m_startMode,
                    static_cast<int>(s->m_startSpeed), s->m_startMini, s->m_startDual, s->m_isFlipped, s->m_disableStartPos,
                    spOf(sp) ? fmt::format(", of SP {}", spOf(sp)->id) : std::string());
            }
            log::info("Smoke test: OBJECT {} at {:.1f},{:.1f}: groups [{}], disabled {}, hidden {}, activated {}{}", obj->m_objectID,
                x, obj->getPositionY(), fmt::join(groups, " "), obj->m_isDisabled, obj->m_isHide, obj->m_isActivated, extra);
        }
        log::info("Smoke test: OBJECTS {}: {} found", rest, count);
        return next();
    }
    // The triggers between two x that aim at the given groups ("triggers:1,2,242:0:2000").
    if (op == "triggers") {
        std::set<int> groups;
        for (auto const& g : utils::string::split(args.size() > 0 ? args[0] : std::string(), ",")) {
            groups.insert(utils::numFromString<int>(g).unwrapOr(-1));
        }
        float from = args.size() > 1 ? utils::numFromString<float>(args[1]).unwrapOr(0.f) : 0.f;
        float to = args.size() > 2 ? utils::numFromString<float>(args[2]).unwrapOr(1e9f) : 1e9f;
        int count = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            auto fx = typeinfo_cast<EffectGameObject*>(obj);
            float x = obj->getPositionX();
            if (!fx || x < from || x > to) continue;
            if (!groups.contains(fx->m_targetGroupID) && !groups.contains(fx->m_centerGroupID)) continue;
            count++;
            log::info("Smoke test: TRIGGER {} at {:.1f},{:.1f}: target {}, center {}, duration {:.2f}, move {:.1f},{:.1f} mode {}, "
                "touch {}, spawn {}, multi {}, activate group {}", obj->m_objectID, x, obj->getPositionY(), fx->m_targetGroupID,
                fx->m_centerGroupID, fx->m_duration, fx->m_moveOffset.x, fx->m_moveOffset.y,
                static_cast<int>(fx->m_moveTargetMode), fx->m_isTouchTriggered, fx->m_isSpawnTriggered,
                fx->m_isMultiTriggered, fx->m_activateGroup);
        }
        log::info("Smoke test: TRIGGERS {}: {} found", rest, count);
        return next();
    }
    // "hdprobe:<tag>": the level's high detail objects that may matter to play (QA 1.1.0, Same SPs in Low Detail Mode):
    // by type (GameObjectType), the high detail triggers (spawn / touch triggered ones apart), and the other triggers
    // aiming at a group with a high detail object in it, by trigger ID; up to 10 of each kind with where they are.
    if (op == "hdprobe") {
        std::map<int, int> hdTypes, hdTriggers, aimingAt;
        std::set<int> hdGroups;
        int hd = 0, hdSpawned = 0;
        std::vector<std::string> samples;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (!obj->m_isHighDetail) continue;
            hd++;
            hdTypes[static_cast<int>(obj->m_objectType)]++;
            for (short i = 0; obj->m_groups && i < obj->m_groupCount; i++) hdGroups.insert((*obj->m_groups)[i]);
            if (auto fx = typeinfo_cast<EffectGameObject*>(obj)) {
                hdTriggers[obj->m_objectID]++;
                hdSpawned += fx->m_isSpawnTriggered || fx->m_isTouchTriggered;
                if (samples.size() < 10) {
                    samples.push_back(fmt::format("HD trigger {} at {:.0f},{:.0f} target {} spawn {} touch {}", obj->m_objectID,
                        obj->getPositionX(), obj->getPositionY(), fx->m_targetGroupID, fx->m_isSpawnTriggered,
                        fx->m_isTouchTriggered));
                }
            }
        }
        int aimSamples = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            auto fx = typeinfo_cast<EffectGameObject*>(obj);
            if (!fx || obj->m_isHighDetail || !hdGroups.contains(fx->m_targetGroupID) || fx->m_targetGroupID == 0) continue;
            aimingAt[obj->m_objectID]++;
            if (aimSamples++ < 10) {
                samples.push_back(fmt::format("trigger {} at {:.0f},{:.0f} aims at group {} (high detail objects in it), spawn {} touch {}",
                    obj->m_objectID, obj->getPositionX(), obj->getPositionY(), fx->m_targetGroupID, fx->m_isSpawnTriggered,
                    fx->m_isTouchTriggered));
            }
        }
        auto join = [](std::map<int, int> const& m) {
            std::vector<std::string> out;
            for (auto [k, v] : m) out.push_back(fmt::format("{}:{}", k, v));
            return fmt::format("{}", fmt::join(out, " "));
        };
        log::info("Smoke test: HDPROBE {}: {} high detail objects; by type [{}]; high detail triggers [{}] ({} spawn/touch "
            "triggered); {} groups with high detail objects; other triggers aiming at them [{}]", rest, hd, join(hdTypes),
            join(hdTriggers), hdSpawned, hdGroups.size(), join(aimingAt));
        for (auto const& s : samples) log::info("Smoke test: HDPROBE {}: {}", rest, s);
        return next();
    }
    if (op == "step_probe") {
        g_stepProbe.tag = rest;
        g_stepProbe.left = 1001;  // starts at the next step
        return next();
    }
    // Frames on the pause menu, where steps (wait) don't come.
    if (op == "frames") return afterFrames(std::max(1, arg(0, 30)), nextAction);
    // Until the level's end animation has started ("end_anim:<frames at most>", 1200 by default), frame by frame: for
    // keys pressed while the player goes into the end.
    if (op == "end_anim") {
        int left = std::max(1, arg(0, 1200));
        struct Waiter {
            static void check(int left) {
                auto pl = PlayLayer::get();
                if (!pl || pl->m_levelEndAnimationStarted || left <= 0) {
                    log::info("Smoke test: end animation {} at x {:.1f}, completed {}, timestamp {}",
                        pl && pl->m_levelEndAnimationStarted ? "started" : "not started",
                        pl ? pl->m_player1->getPositionX() : 0.f, pl && pl->m_hasCompletedLevel,
                        pl ? pl->m_level->m_timestamp : 0);
                    return nextAction();
                }
                afterFrames(1, [left] { check(left - 1); });
            }
        };
        return Waiter::check(left);
    }
    // The level's objects in the camera's view, and how many the game has shown (it shows and hides them as the
    // camera goes).
    if (op == "in_view") {
        float from = pl->m_gameState.m_cameraPosition.x;
        float to = from + CCDirector::get()->getWinSize().width;
        int in = 0, shown = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            float x = obj->getPositionX();
            if (x < from || x > to || obj->m_objectID == 31) continue;
            in++;
            if (obj->m_isActivated) shown++;
        }
        log::info("Smoke test: IN VIEW {}: camera {:.1f} to {:.1f}: {} objects, {} shown", rest, from, to, in, shown);
        return next();
    }
    // "spobjects:<tag>": how the startpos objects stand for drawing, the SPs' and the level's (up to 3), and the
    // camera: an SP's sprite on the screen for a moment after a restart (Valera, 01.12).
    if (op == "spobjects") {
        float from = pl->m_gameState.m_cameraPosition.x;
        log::info("Smoke test: SPOBJ {}: camera {:.1f} to {:.1f}, step {}", rest, from,
            from + CCDirector::get()->getWinSize().width, g_rec.step);
        auto describe = [&](StartPosObject* obj, std::string const& who) {
            auto parent = obj->getParent();
            log::info("Smoke test: SPOBJ {} {} x {:.1f} y {:.1f}: visible {} opacity {} activated {} hide {} invisible {} "
                "disabled {} {} parent {} in objects {} retired {}", rest, who, obj->getPositionX(), obj->getPositionY(),
                obj->isVisible(), static_cast<int>(obj->getOpacity()), obj->m_isActivated, obj->m_isHide,
                obj->m_isInvisible, obj->m_isDisabled, obj->m_isDisabled2, parent ? typeid(*parent).name() : "none",
                pl->m_objects->containsObject(obj), isRetired(obj));
        };
        float to = from + CCDirector::get()->getWinSize().width;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            auto startPos = obj->m_objectID == 31 ? typeinfo_cast<StartPosObject*>(obj) : nullptr;
            if (!startPos || obj->getPositionX() < from - 60.f || obj->getPositionX() > to + 60.f) continue;
            auto sp = spOf(startPos);
            describe(startPos, sp ? fmt::format("SP {}", sp->id) : std::string("level"));
        }
        for (auto obj : g_session.retired) describe(obj, "retired");
        return next();
    }
    if (op.starts_with("update_")) return smokeUpdate(op, rest);
    // "notice_layout:<tag>": the shown notification's icon to the left or right of its text.
    // "say:<name>": a warning the mod gives, shown as it would be (for its screenshot).
    if (op == "say") {
        static std::map<std::string, Msg> const said{{"outoforder", Msg::OutOfOrder},
            {"without_ldm", Msg::SPsWithoutLowDetail}, {"for_full", Msg::ForFullDetail},
            {"for_ldm_apart", Msg::ForLowDetailApart}, {"for_full_apart", Msg::ForFullDetailApart}};
        if (auto it = said.find(std::string(rest)); it != said.end()) notify(NotificationIcon::Warning, it->second);
        else log::error("Smoke test: SAY: no {}", rest);
        return afterFrames(30, nextAction);
    }
    if (op == "notice_layout") {
        auto icon = g_notice ? g_notice->getIcon() : nullptr;
        auto label = g_notice ? findFirstChildRecursive<geode::Label>(g_notice, [](geode::Label*) { return true; }) : nullptr;
        if (icon && label) {
            log::info("Smoke test: NOTICE LAYOUT {}: icon x {:.1f}, text x {:.1f}: icon on the {}", rest, icon->getPositionX(),
                label->getPositionX(), icon->getPositionX() < label->getPositionX() ? "left" : "right");
        }
        else log::info("Smoke test: NOTICE LAYOUT {}: no notification", rest);
        return next();
    }
    // An Eclipse Menu option: "eclipse:bool:level.startpos_switcher:true", "eclipse:double:global.speedhack:0.3".
    if (op == "eclipse") {
        if (args.size() >= 3) smokeEclipse(args[0], args[1], args[2]);
        else log::error("Smoke test: eclipse {}: type:key:value", rest);
        return afterFrames(2, nextAction);
    }
    if (op == "eclipse_switcher") {
        logEclipseSwitcher(pl, rest);
        return next();
    }
    if (op == "meddle") {
        t.meddle = rest == "on";
        return next();
    }
    if (op == "log_restarts") {
        t.logRestarts = rest == "on";
        return next();
    }
    if (op == "shot") {
        captureScreen(rest + ".png");
        return next();
    }
    // "groundin": the ground and ceiling of the mode's corridor put in place at once, as the game does at its portal
    // (a probe: animateInDualGroundNew with the last portal and the mode's height).
    if (op == "groundin") {
        auto& gs = pl->m_gameState;
        auto portal = gs.m_lastActivatedPortal1;
        log::info("Smoke test: GROUNDIN: portal {} at x {:.1f}, height {:.1f}", portal ? portal->m_objectID : -1,
            portal ? portal->getPositionX() : 0.f, gs.m_lastModeHeight);
        if (portal) pl->animateInDualGroundNew(portal, gs.m_lastModeHeight, true, 0.f);
        return next();
    }
    // "camstate:<label>": the camera, the mode's corridor and the ground and ceiling bars, to the log.
    if (op == "camstate") {
        auto& gs = pl->m_gameState;
        auto groundY = [](GJGroundLayer* g) { return g ? fmt::format("{:.1f}{}", g->getPositionY(), g->isVisible() ? "" : " hidden") : std::string("none"); };
        log::info("Smoke test: CAMSTATE {}: player {:.1f},{:.1f} {}; camera {:.1f},{:.1f} zoom {:.3f} (target {:.3f}) angle "
            "{:.1f}; portalY {:.1f}, lastModeHeight {:.1f}, flyCameraY {:.1f}, flyCameraTargetY {:.1f}, flyGroundActive {}, "
            "free mode {}, dual {}, static camera {}, gameplay offset {},{}; middle ground {:.1f}; ground {}, ceiling {}; "
            "camera center Y {:.1f}", rest, pl->m_player1->m_position.x, pl->m_player1->m_position.y,
            pl->m_player1->m_isDart ? "wave" : pl->m_player1->m_isShip ? "ship" : "other", gs.m_cameraPosition.x,
            gs.m_cameraPosition.y, gs.m_cameraZoom, gs.m_targetCameraZoom, gs.m_cameraAngle, gs.m_portalY,
            gs.m_lastModeHeight, gs.m_flyCameraY, gs.m_flyCameraTargetY, gs.m_flyGroundActive, gs.m_isFreeMode,
            gs.m_isDualMode, gs.m_staticCameraActive, gs.m_gameplayOffsetX, gs.m_gameplayOffsetY, gs.m_middleGroundOffsetY,
            groundY(pl->m_groundLayer), groundY(pl->m_groundLayer2), gs.m_cameraCenterY);
        return next();
    }
    if (op == "damage") {
        // The file of SP i made wrong inside (storage::variantOf), for the next load to set aside or read.
        size_t i = static_cast<size_t>(arg(0, 0));
        auto how = args.size() > 1 ? args[1] : std::string("garbled");
        auto level = storage::level();
        if (i < sps.size() && level) {
            core::saveAll();
            auto path = disk::saveDir() / std::filesystem::path(utils::string::utf8ToWide(t.storageRoot)) / std::filesystem::path(utils::string::utf8ToWide(level->key)) / fmt::format("sp-{}.spc", sps[i]->id);
            auto bytes = disk::readBinary(path);
            auto res = bytes.isOk() ? disk::writeBinary(path, storage::variantOf(bytes.unwrap(), how))
                                    : Result<>(Err(bytes.unwrapErr()));
            log::info("Smoke test: SP {} file {}: {}", sps[i]->id, how, res.isOk() ? "written" : res.unwrapErr());
        }
        return next();
    }
    // "rsvfile:<SP index>:<how>": SP i's reserve file (sp-<id>.rsv beside its own) as another program, a crash or an
    // older mod may leave it, the level's SPs saved first: "delete"; "cut" (its first half); "garbage" (as many bytes
    // of noise); "copy:<j>" (SP j's reserve file in its place: another SP's run); "orphan:<id>" (a copy of it as
    // sp-<id>.rsv, of no SP file); "spc" (SP i's own file deleted, its reserve left alone).
    if (op == "rsvfile") {
        size_t i = static_cast<size_t>(arg(0, 0));
        auto how = args.size() > 1 ? args[1] : std::string("delete");
        auto level = storage::level();
        if (i >= sps.size() || !level) {
            log::warn("Smoke test: RSVFILE: no SP {}", i);
            return next();
        }
        core::saveAll();
        auto dir = disk::saveDir() / std::filesystem::path(utils::string::utf8ToWide(t.storageRoot)) /
            std::filesystem::path(utils::string::utf8ToWide(level->key));
        auto rsvOf = [&](int id) { return dir / fmt::format("sp-{}.rsv", id); };
        auto path = rsvOf(sps[i]->id);
        std::error_code ec;
        std::string result = "ok";
        if (how == "delete") {
            if (!std::filesystem::remove(path, ec)) result = ec ? ec.message() : "none there";
        }
        else if (how == "spc") {
            if (!std::filesystem::remove(dir / fmt::format("sp-{}.spc", sps[i]->id), ec)) result = ec ? ec.message() : "none there";
        }
        else if (how == "cut" || how == "garbage") {
            auto bytes = disk::readBinary(path);
            if (bytes.isErr()) result = bytes.unwrapErr();
            else {
                auto data = std::move(bytes).unwrap();
                if (how == "cut") data.resize(data.size() / 2);
                else for (size_t k = 0; k < data.size(); k++) data[k] = static_cast<uint8_t>((k * 131 + 7) ^ (k >> 5));
                auto res = disk::writeBinary(path, data);
                result = res.isOk() ? fmt::format("{} bytes written", data.size()) : res.unwrapErr();
            }
        }
        else if (how == "copy" && args.size() > 2) {
            size_t j = static_cast<size_t>(arg(2, 0));
            if (j >= sps.size()) result = "no such SP";
            else std::filesystem::copy_file(rsvOf(sps[j]->id), path, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) result = ec.message();
        }
        else if (how == "orphan" && args.size() > 2) {
            std::filesystem::copy_file(path, rsvOf(arg(2, 999)), std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) result = ec.message();
        }
        else result = "no such way";
        log::info("Smoke test: RSVFILE SP {} {}: {}", sps[i]->id, rest, result);
        return next();
    }
    log::error("Smoke test: no such step: {}", op);
    next();
}

// Before each step of the smoke test.
void smokeStep(PlayLayer* pl) {
    auto& t = g_smoke;
    if (t.dying) {
        // No input: the player crashes soon after the handoff.
    }
    else if (t.click.armed) {
        // Only the click (afterAutoPartStep).
    }
    else if (!t.reference.empty() && pl->m_level->m_levelID.value() == t.referenceLevel) {
        // During the auto part the SP's own replay drives.
        if (!(g_play.sp && g_play.controlling)) followReference(pl);
    }
    else {
        // Blind jumps: held 30 steps of every 120, counted in the steps of the first attempt. Never pressed in
        // the auto part (with control not blocked a press would end it): held as a player would, so the handoff
        // gives the game what the first attempt held there.
        // By time, so the jumps come at the same moments at any tick rate.
        int run = t.base + static_cast<int>(std::floor(g_rec.clock + SAME_TIME));
        bool hold = run % 120 < 30;
        if (g_play.sp && g_play.controlling) g_play.userHolds[1] = hold;
        else if (hold != g_rec.holds[1]) pl->handleButton(hold, 1, true);
        if (t.steer && !(g_play.sp && g_play.controlling)) {
            auto p = pl->m_player1;
            float x = p->m_position.x;
            auto it = std::lower_bound(t.portals.begin(), t.portals.end(), x - 5.f, [](CCPoint const& a, float x) { return a.x < x; });
            if (it != t.portals.end() && it->x - x < 45.f) {
                p->m_position.y = it->y;
                p->setPositionY(it->y);
                p->m_yVelocity = 0;
            }
        }
    }
    if (g_play.sp && g_play.controlling && g_play.cursor > g_play.sp->handoff() - SAME_TIME) {
        t.handoffX = pl->m_player1->m_position.x;
        t.handoffMode = modeOf(pl);
    }
    if (t.waitAuto >= 0) {
        if (g_play.sp && g_play.controlling && g_play.cursor > t.waitAuto - SAME_TIME) {
            log::info("Smoke test: at step {} of the auto part of SP {}, x {:.1f}", g_play.step, g_play.sp->id, pl->m_player1->m_position.x);
            t.waitAuto = -1;
            Loader::get()->queueInMainThread(nextAction);
        }
        else if (++t.waitAutoSteps > 3000) {
            log::warn("Smoke test: no auto part step {} came", t.waitAuto);
            t.waitAuto = -1;
            Loader::get()->queueInMainThread(nextAction);
        }
    }
    if (t.externalOn && ++t.externalStep % EXTERNAL_KEY_STEPS == 0 && t.externalPressed < t.externalKeys.size()) {
        auto key = t.externalKeys[t.externalPressed++];
        log::info("Smoke test: pressing {}", static_cast<char>(key));
        // Out of the step: the key may restart the level.
        Loader::get()->queueInMainThread([key] { pressKey(key); });
    }
    if (t.takeoverAt >= 0 && g_play.sp && g_play.controlling && g_play.cursor > t.takeoverAt - SAME_TIME) {
        t.takeoverAt = -1;
        pl->handleButton(true, 1, true);
        log::info("Smoke test: pressed in the auto part: auto part {}, jump held {}", g_play.sp ? "goes on" : "ended",
            g_rec.holds[1]);
        t.checkHold = true;
    }
    else if (t.checkHold) {
        t.checkHold = false;
        log::info("Smoke test: a step after the press: jump held {}, auto part {}", g_rec.holds[1], g_play.sp ? "on" : "off");
    }
    if (t.recordFirst || (!t.scripted && t.tested == 0)) {
        float x = pl->m_player1->m_position.x;
        t.firstRun.push_back({x, g_rec.hits});
        if (t.recordFirst) {
            auto mode = modeOf(pl);
            if (t.firstModes.empty() || t.firstModes.back().second != mode) t.firstModes.push_back({x, mode});
        }
    }
    if (t.scripted && ++t.idleSteps > 240 * 180) {
        log::error("Smoke test: STUCK: a step waited 3 minutes, test ended (step {} of {})", t.actionAt, t.actions.size());
        t.idleSteps = INT_MIN;
        Loader::get()->queueInMainThread(finishSmokeTest);
        return;
    }
    if (t.placed < t.placeAtX.size() && t.scripted) {
        float x = pl->m_player1->m_position.x;
        if (x > t.furthestX + 1.f) {
            t.furthestX = x;
            t.stillSteps = 0;
        }
        else if (++t.stillSteps > 240 * 10) {
            log::error("Smoke test: STUCK: x stays at {:.1f} for 10 s, {} SPs left unplaced", x, t.placeAtX.size() - t.placed);
            t.placed = t.placeAtX.size();
            t.stepsLeft = TAIL_STEPS + 20;
        }
    }
    if (t.placed < t.placeAtX.size()) {
        // One SP a frame: a press waits for the frame, and two in one would be the same SP.
        if (!t.placeQueued && pl->m_player1->m_position.x >= t.placeAtX[t.placed]) {
            t.placeQueued = true;
            if (++t.placed == t.placeAtX.size()) t.stepsLeft = TAIL_STEPS + 20;
            Loader::get()->queueInMainThread([] {
                g_smoke.placeQueued = false;
                // A script places SPs through the key, as a player does.
                if (g_smoke.scripted) pressKey(KEY_V);
                else placeSP();
            });
        }
        return;
    }
    if (t.stepsLeft > 0) {
        t.stepsLeft -= g_stepUnit;
        if (t.stepsLeft < SAME_TIME) {
            t.stepsLeft = 0;
            Loader::get()->queueInMainThread(t.scripted ? stepsDone : nextSmokePhase);
        }
    }
}

}

namespace smoke {

bool takesOver() {
    return g_smokeTakeover;
}

bool keepsPlaying() {
    return g_smoke.active && !g_smoke.pausing;
}

bool asksUpdate(std::string& url, geode::VersionInfo& current) {
    auto& t = g_smoke;
    if (!std::exchange(t.updateAtMenu, false)) return false;
    url = t.updateUrl;
    current = smokeUpdateVersion();
    return true;
}

bool opensLinks() {
    return false;
}

bool takesSnapshots() {
    return !g_smoke.active || g_smoke.snapshots;
}

void timed(Timed what, double us) {
    auto& p = g_perf;
    if (!p.on) return;
    if (what == Timed::Scene) {
        p.scenes.push_back(us);
        return;
    }
    auto i = static_cast<size_t>(what);
    if (what == Timed::Snapshot) p.snapshots.push_back(us);
    if (what != Timed::Frame) {
        p.frame[i] += us;
        return;
    }
    // The frame's end: its values in.
    p.frame[i] = us;
    for (size_t k = 0; k < p.frames.size(); k++) p.frames[k].push_back(p.frame[k]);
    p.frame = {};
}

void noticed(std::string const& text) {
    g_lastNotice = text;
}

constexpr int CLICK_STEPS = 12;  // a quick click: 50 ms
constexpr int CLICK_WATCH = 150;  // steps after the auto part's jump logged: past the landing

// After the auto part's input of the step, before the game's physics: where a click the game queued comes in.
void logBar(PlayLayer* pl, std::string_view when);

void afterAutoPartStep(PlayLayer* pl) {
    if (g_smoke.active && g_smoke.barLeft > 0) {
        logBar(pl, fmt::format("before step {}", g_smoke.barSteps - g_smoke.barLeft));
        g_smoke.barLeft--;
    }
    auto& c = g_smoke.click;
    if (!g_smoke.active || !c.armed || c.step < 0) return;
    int k = c.step++;
    if (c.jumpAt < 0) {
        if (!g_play.sp) {
            log::warn("Smoke test: CLICK: the attempt isn't from an SP");
            c.armed = false;
            return;
        }
        for (auto const& in : g_play.sp->inputs) {
            if (in.p1 && in.button == static_cast<int>(PlayerButton::Jump) && in.down) {
                c.jumpAt = in.step;
                break;
            }
        }
        if (c.jumpAt < 0) {
            log::warn("Smoke test: CLICK: no jump press in the auto part of SP {}", g_play.sp->id);
            c.armed = false;
            return;
        }
    }
    int at = c.jumpAt + c.offset;
    if (c.press && k == at) {
        bool on = g_play.sp && g_play.controlling;
        pl->handleButton(true, static_cast<int>(PlayerButton::Jump), true);
        log::info("Smoke test: CLICK pressed at step {} (the auto part's jump at {}), auto part {} -> {}", k, c.jumpAt,
            on ? "on" : "off", g_play.sp && g_play.controlling ? "on" : "off");
    }
    if (c.press && k == at + CLICK_STEPS) pl->handleButton(false, static_cast<int>(PlayerButton::Jump), true);
    auto p = pl->m_player1;
    if (k >= c.jumpAt - 3 && k <= std::max(c.jumpAt, at) + CLICK_WATCH) {
        log::info("Smoke test: CLICK {} step {}: y {:.2f}, yVel {:.3f}, on ground {}, jump held {}, auto part {}",
            c.fixedAt >= 0 ? fmt::format("@{}{}", c.fixedAt, c.press ? "" : "none") : c.press ? fmt::format("{:+}", c.offset) : std::string("none"),
            k - c.jumpAt, p->m_position.y, p->m_yVelocity,
            p->m_isOnGround, g_rec.holds[1] || g_play.gameHolds[1], g_play.sp && g_play.controlling ? "on" : "off");
    }
    else if (k > std::max(c.jumpAt, at) + CLICK_WATCH) {
        c.armed = false;
        g_smokeTakeover = false;
    }
}

// What Globed does with other players in the level as it loads: two player objects each, in the level's object
// layer, made in a frame between its batches of objects.
void betweenBatches(PlayLayer* pl) {
    auto& t = g_smoke;
    if (!t.active) return;
    if (t.betweenBatches++ > 0 || t.foreignPlayers <= 0) return;
    std::vector<int> ids;
    for (int i = 0; i < t.foreignPlayers * 2; i++) {
        auto player = PlayerObject::create(1, 1, pl, pl->m_objectLayer, false);
        if (!player) continue;
        player->setPosition({75.f + 30.f * i, 135.f});
        pl->m_objectLayer->addChild(player);
        ids.push_back(player->m_uniqueID);
    }
    t.foreignMade = static_cast<int>(ids.size());
    log::info("Smoke test: FOREIGN: before batch 2 ({} level objects so far): {} player objects made, unique IDs {}",
        pl->m_objects->count(), ids.size(), fmt::join(ids, ","));
}

void probeStep(PlayLayer* pl) {
    auto& p = g_stepProbe;
    if (p.left <= 0) return;
    auto now = std::chrono::steady_clock::now();
    if (p.left > 1000) {
        p.left = 12;
        p.stepAt = g_rec.step;
        p.levelTimeAt = pl->m_gameState.m_levelTime;
        p.at = now;
    }
    if (p.left > 1) {
        log::info("Smoke test: STEP {}: step {}, dt {:.9f}, half {}, last {}, level time {:.6f}, time warp {:.3f}", p.tag,
            g_rec.step, g_stepDt, g_stepHalf, g_stepLast, pl->m_gameState.m_levelTime, pl->m_gameState.m_timeWarp);
        p.left--;
        return;
    }
    double seconds = std::chrono::duration<double>(now - p.at).count();
    if (seconds < 1.0) return;
    log::info("Smoke test: STEP {}: {} steps and {:.4f} s of level time in {:.4f} s", p.tag, g_rec.step - p.stepAt,
        pl->m_gameState.m_levelTime - p.levelTimeAt, seconds);
    p.left = 0;
}

// How player 1 looks as a robot or spider, against its state: upside down or not, and the parts that draw it (the
// player, its main layer, the robot's and spider's sprites: scale, rotation, flips). Logged on each change, and once
// more with `when` (a restart). A few snapshots of the screen at the first steps after a restart from an SP.
void logLook(PlayLayer* pl, std::string_view when = {}) {
    auto p = pl->m_player1;
    static std::string last;
    static int shots = 0;
    if (!p || (!p->m_isRobot && !p->m_isSpider)) {
        last.clear();
        return;
    }
    auto node = [](CCNode* n) -> std::string {
        if (!n) return "-";
        auto s = typeinfo_cast<CCSprite*>(n);
        return fmt::format("{:.2f},{:.2f} r{:.0f}{}{}{}", n->getScaleX(), n->getScaleY(), n->getRotation(),
            s && s->isFlipX() ? " fx" : "", s && s->isFlipY() ? " fy" : "", n->isVisible() ? "" : " hidden");
    };
    auto look = fmt::format("upside {}, {}, player {}, main layer {}, robot {}, spider {}", p->m_isUpsideDown, modeOf(pl),
        node(p), node(p->m_mainLayer), node(p->m_robotSprite), node(p->m_spiderSprite));
    bool shot = g_play.sp && g_play.controlling && (g_play.step == 1 || g_play.step == 60) && shots < 16;
    if (look == last && when.empty() && !shot) return;
    last = look;
    auto where = g_play.sp ? fmt::format("SP {} {} step {}", g_play.sp->id, g_play.controlling ? "auto part" : "after the handoff",
        g_play.step) : std::string("no SP");
    log::info("Smoke test: LOOK{} step {} x {:.1f} ({}): {}", when.empty() ? "" : fmt::format(" {}", when), g_rec.step,
        p->m_position.x, where, look);
    if (shot) {
        captureScreen(fmt::format("smoke-look-sp{}-step{}.png", g_play.sp->id, g_play.step));
        shots++;
    }
}

void beforeStep(PlayLayer* pl) {
    if (g_smoke.active) {
        if (g_smoke.lookLog) logLook(pl);
        // Every change of a step's time (stepUnit: another tick rate) or of the time warp.
        static double lastUnit = 1;
        static float lastWarp = 1;
        float warp = pl->m_gameState.m_timeWarp;
        if (std::abs(g_stepUnit - lastUnit) > 1e-4 || std::abs(warp - lastWarp) > 1e-4) {
            log::info("Smoke test: STEP TIME at step {} (x {:.1f}): unit {:.6f}, dt {:.9f}, time warp {:.4f}", g_rec.step,
                pl->m_player1->m_position.x, g_stepUnit, g_stepDt, warp);
            lastUnit = g_stepUnit;
            lastWarp = warp;
        }
        probeStep(pl);
        // Player 1's speed other than a step before, however it changed.
        static float lastSpeed = 0;
        float speed = pl->m_player1->m_playerSpeed;
        if (g_smoke.speedLog && std::abs(speed - lastSpeed) > 1e-4) {
            log::info("Smoke test: SPEED {:.2f} -> {:.2f} by step {} (x {:.1f}), auto part {}", lastSpeed, speed, g_rec.step,
                pl->m_player1->m_position.x,
                g_play.sp && g_play.controlling ? fmt::format("SP {} step {}", g_play.sp->id, g_play.step) : std::string("none"));
        }
        lastSpeed = speed;
        if (!std::isnan(g_smoke.lagAtX) && pl->m_player1->m_position.x >= g_smoke.lagAtX) {
            g_smoke.lagAtX = NAN;
            log::info("Smoke test: LAG {} ms at x {:.1f}, step {}", g_smoke.lagMs, pl->m_player1->m_position.x, g_rec.step);
            std::this_thread::sleep_for(std::chrono::milliseconds(g_smoke.lagMs));
        }
        if (!std::isnan(g_smoke.checkpointAtX) && pl->m_player1->m_position.x >= g_smoke.checkpointAtX) {
            g_smoke.checkpointAtX = NAN;
            if (auto cp = pl->createCheckpoint()) {
                pl->storeCheckpoint(cp);
                log::info("Smoke test: practice checkpoint at {:.1f},{:.1f}, step {}, {} now", pl->m_player1->m_position.x,
                    pl->m_player1->m_position.y, g_rec.step, pl->m_checkpointArray->count());
                if (g_smoke.speedLog) dumpCommands(pl, "practice checkpoint placed", 2);
            }
        }
        if (g_play.sp && g_play.controlling && g_play.step == 0) {
            g_smoke.autoPartPresses = 0;
            if (g_smoke.speedLog) dumpCommands(pl, fmt::format("SP {} auto part starts", g_play.sp->id), 2);
        }
        // The camera against the player, in the auto part and after it: its zoom, offset and static camera (x, y).
        if (g_smoke.camWatch > 0) {
            g_smoke.camWatch--;
            if (g_rec.step % 4 == 0) {
                auto const& gs = pl->m_gameState;
                float x = pl->m_player1->m_position.x;
                log::info("Smoke test: CAM step {}: player {:.1f},{:.1f}, camera {:.1f},{:.1f}, x - camera {:.1f}, zoom {:.3f}, "
                    "offset {:.1f},{:.1f}, static active {:.0f},{:.0f} position {:.1f},{:.1f} target {:.1f},{:.1f} follow {:.0f},{:.0f}, "
                    "screen {:.1f}, auto part {}", g_rec.step, x, pl->m_player1->m_position.y, gs.m_cameraPosition.x,
                    gs.m_cameraPosition.y, x - gs.m_cameraPosition.x, gs.m_cameraZoom, gs.m_cameraOffset.x, gs.m_cameraOffset.y,
                    gs.m_staticCameraActive.x, gs.m_staticCameraActive.y, gs.m_staticCameraPosition.x, gs.m_staticCameraPosition.y,
                    gs.m_staticCameraTarget.x, gs.m_staticCameraTarget.y, gs.m_staticFollow.x, gs.m_staticFollow.y,
                    CCDirector::get()->getWinSize().width,
                    g_play.sp && g_play.controlling ? fmt::format("SP {} step {}", g_play.sp->id, g_play.step) : std::string("none"));
            }
        }
        // The speed portals placed at watchX: where they are now, and the player.
        if (!std::isnan(g_smoke.watchX) && g_rec.step % 8 == 0) {
            std::string at;
            for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
                if (obj->m_objectID < 200 || obj->m_objectID > 203 || std::abs(obj->m_startPosition.x - g_smoke.watchX) > 1) continue;
                at += fmt::format(" {:.1f}{}", obj->getPositionY(), obj->m_groupCount > 1 && obj->m_groups &&
                    std::find(obj->m_groups->begin(), obj->m_groups->begin() + obj->m_groupCount, 2) !=
                    obj->m_groups->begin() + obj->m_groupCount ? "(g2)" : "");
            }
            log::info("Smoke test: WATCH step {}: player {:.1f},{:.1f} @{:.2f}, auto part {}, portals at x {:.1f}: y{}", g_rec.step,
                pl->m_player1->m_position.x, pl->m_player1->m_position.y, pl->m_player1->m_playerSpeed,
                g_play.sp && g_play.controlling ? fmt::format("step {}", g_play.step) : std::string("none"), g_smoke.watchX, at);
        }
        // The state each step of an auto part starts from, and the inputs gone in so far.
        if (g_smoke.trace && g_play.sp && g_play.controlling) {
            auto p = pl->m_player1;
            if (g_play.step == 0) {
                std::string ins;
                for (auto const& in : g_play.sp->inputs) ins += fmt::format(" {}{}@{}", in.down ? "D" : "U", in.button, in.step);
                log::info("Smoke test: TRACE SP {} inputs:{}", g_play.sp->id, ins);
                // The recorded frames around each input.
                auto const& fr = g_play.sp->frames;
                std::string around;
                for (auto const& in : g_play.sp->inputs) {
                    for (int k = std::max(0, in.step - 3); k <= in.step + 3 && k < static_cast<int>(fr.size()); k++) {
                        around += fmt::format(" {}:{:.3f},{:.3f}", k, fr[k].x, fr[k].p1.y);
                    }
                    around += " |";
                }
                log::info("Smoke test: TRACE SP {} frames:{}", g_play.sp->id, around);
            }
            auto const& fr = g_play.sp->frames;
            auto const& rec = fr[std::min(static_cast<size_t>(std::max(0L, std::lround(g_play.cursor))), fr.size() - 1)];
            auto cam = pl->m_gameState.m_cameraPosition;
            log::info("Smoke test: TRACE SP {} step {} at {:.3f}: x {:.3f}, y {:.3f}, yVel {:.4f}, rot {:.1f}, {}, on ground {}, "
                "inputs in {}, holds {}, camera {:.1f},{:.1f} (recorded {:.1f},{:.1f})", g_play.sp->id, g_play.step,
                g_play.cursor, p->m_position.x, p->m_position.y, p->m_yVelocity, p->getRotation(), modeOf(pl),
                p->m_isOnGround, g_play.nextInput, g_play.gameHolds[1], cam.x, cam.y, rec.camX, rec.camY);
        }
        smokeStep(pl);
    }
}

void loaded(PlayLayer* pl, storage::Loaded const& loaded) {
    if (!g_smoke.active) return;
    if (!g_smoke.keepUpdate) restoreSmokeUpdate();
    if (loaded.movedOver) {
        log::info("Smoke test: SPs moved over to this version: {}, not: {} ({})", loaded.moved, loaded.notMoved.size(),
            text::percents(loaded.notMoved));
    }
    if (g_smoke.probe) smokeProbe(pl);
}

void ready(PlayLayer* pl) {
    auto& t = g_smoke;
    if (!t.active) return;
    log::info("Smoke test: FOREIGN: the level made its {} objects in {} batches, {} player objects of other mods made "
        "meanwhile, its objects in order: {}, SPs saved: {}", pl->m_objects->count(), t.betweenBatches + 1, t.foreignMade,
        storage::offMsg() != Msg::OutOfOrder, storage::level().has_value());
    t.betweenBatches = t.foreignMade = 0;
    if (auto& c = g_objectsAsked; c.layer == pl) {
        log::info("Smoke test: OBJECTS ASKED: {} made from the level's string, {} of them in the layer's init; {} asked "
            "without high detail ones; {} not made; {} high detail made ({} of those dropped)",
            c.calls, c.beforeInit, c.low, c.none, c.high, c.highAskedLow);
    }
    if (t.scripted) {
        if (t.steer) {
            // Mode, gravity, size, dual, mirror, speed portals and teleports.
            static std::set<int> const ids = {12, 13, 47, 111, 660, 745, 1331, 1933, 10, 11, 2926, 99, 101, 286, 287, 45, 46,
                200, 201, 202, 203, 1334, 747};
            t.portals.clear();
            for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
                if (ids.contains(obj->m_objectID)) t.portals.push_back(obj->m_startPosition);
            }
            std::sort(t.portals.begin(), t.portals.end(), [](CCPoint const& a, CCPoint const& b) { return a.x < b.x; });
            log::info("Smoke test: steering into {} portals", t.portals.size());
        }
        // The first step a second in, or the next one once in the level again.
        bool again = std::exchange(t.reentering, false);
        if (!t.started || again) {
            t.started = true;
            pl->runAction(CCSequence::create(CCDelayTime::create(1.f), CallFuncExt::create([] { nextAction(); }), nullptr));
        }
        return;
    }
    if (!t.importFrom.empty()) smokeImport();
    if (t.moveVersion) smokeMoveVersion();
    if (t.checkSaved) smokeCheckSaved();
    if (t.storageUI) pl->runAction(CCSequence::create(CCDelayTime::create(1.f), CallFuncExt::create([] { smokeStorage(0); }), nullptr));
    if (t.quit) pl->runAction(CCSequence::create(CCDelayTime::create(1.f), CallFuncExt::create([] { smokeQuit(); }), nullptr));
}

void logBar(PlayLayer* pl, std::string_view when) {
    log::info("Smoke test: BAR {}: label \"{}\", bar scale {:.4f}, percent {:.2f}, player x {:.1f}, level time {:.4f}", when,
        pl->m_percentageLabel ? pl->m_percentageLabel->getString() : "-", pl->m_progressBar ? pl->m_progressBar->getScaleX() : -1.f,
        pl->getCurrentPercent(), pl->m_player1->m_position.x, pl->m_gameState.m_levelTime);
}

void restarted(PlayLayer* pl) {
    if (g_smoke.barSteps > 0) {
        logBar(pl, "restart");
        g_smoke.barLeft = g_smoke.barSteps;
    }
    if (g_smoke.active) g_smoke.refIndex = -1;  // the bot finds its place in the run again
    if (g_smoke.click.armed) {
        g_smoke.click.step = 0;
        g_smoke.click.jumpAt = g_smoke.click.fixedAt;
    }
    if (g_smoke.externalOn || g_smoke.logRestarts) logRestart(pl, "restart");
    if (g_smoke.lookLog) logLook(pl, "restart");
    if (g_smoke.meddle && g_play.sp) {
        auto p = pl->m_player1;
        if (p->m_isShip) p->toggleFlyMode(false, true);
        else if (p->m_isBall) p->toggleRollMode(false, true);
        else if (p->m_isBird) p->toggleBirdMode(false, true);
        else if (p->m_isDart) p->toggleDartMode(false, true);
        else if (p->m_isRobot) p->toggleRobotMode(false, true);
        else if (p->m_isSpider) p->toggleSpiderMode(false, true);
        p->togglePlayerScale(true, true);
        p->m_playerSpeed = 0.9f;
        log::info("Smoke test: SP {} restart, meddled with: player {}", g_play.sp->id, modeOf(pl));
    }
    // What the player starts as from an SP, and the settings its startpos has (another mod may set them).
    if (auto sp = g_play.sp; sp && sp->object && sp->object->m_startSettings) {
        auto st = sp->object->m_startSettings;
        log::info("Smoke test: SP {} restart: player {}, its startpos: mode {} speed {} mini {} flipped {} dual {} mirror {} "
            "reset camera {}", sp->id, modeOf(pl), st->m_startMode, static_cast<int>(st->m_startSpeed), st->m_startMini,
            st->m_isFlipped, st->m_startDual, st->m_mirrorMode, st->m_resetCamera);
    }
}

bool hit(PlayLayer* pl, PlayerObject* player, GameObject* object) {
    auto& t = g_smoke;
    if (t.dying) {
        // A real death: see died().
        t.dying = false;
        t.died = true;
        return false;
    }
    if (!t.active) return false;
    // Noclip; the first hits of each attempt go to the log.
    if (g_rec.hits <= 3) {
        log::info("Smoke test: hit object {} at {:.1f},{:.1f}, player at {:.1f},{:.1f}", object ? object->m_objectID : 0,
            object ? object->getPositionX() : 0.f, object ? object->getPositionY() : 0.f, player->m_position.x,
            player->m_position.y);
    }
    return true;
}

void died(PlayLayer* pl) {
    if (!std::exchange(g_smoke.died, false)) return;
    log::info("Smoke test: died from SP at {:.2f}%: best now {}%, level attempts {}, test mode {}", pl->getCurrentPercent(),
        pl->m_level->m_normalPercent.value(), pl->m_level->m_attempts.value(), pl->m_isTestMode);
    if (std::exchange(g_smoke.dieOwn, false)) return log::info("Smoke test: the game restarts after that death itself");
    Loader::get()->queueInMainThread(nextSmokePhase);
}

void quitting() {
    if (!g_smoke.active) return;
    g_smoke.betweenBatches = g_smoke.foreignMade = 0;
    if (g_smoke.reentering) {
        log::info("Smoke test: out of the level, to enter one again");
        return;
    }
    // Left midway: its noclip and the rest end here.
    log::warn("Smoke test: the level was quit, test stopped");
    restoreSmokeLevel();
    restoreSmokeSettings();
    g_smoke = SmokeTest{};
    g_smokeTakeover = false;
}

}

// Minimized, the game stops its main loop: a smoke test (waiting to start or running) goes on in the
// background instead, so the window can stay minimized while it runs.
class $modify(SPCAppDelegate, AppDelegate) {
    void applicationDidEnterBackground() {
        std::error_code ec;
        if (g_smoke.active || std::filesystem::exists(smokeTestPath(""), ec)) {
            log::info("Smoke test: the window went to the background, the game goes on");
            return;
        }
        AppDelegate::applicationDidEnterBackground();
    }
};

class $modify(SPCMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        Loader::get()->queueInMainThread(startSmokeTest);
        return true;
    }
};

// What the level has ready as it finishes making its objects (where Eclipse's switcher takes its startposes) and
// as its setup completes (where the SPs' objects are added now): the anticheat spike's place in m_objects (the
// SPs' objects have to come after it), the startpos the level picked, its length.
void probeSetup(PlayLayer* pl, std::string_view when) {
    if (!g_smoke.active) return;
    auto spike = pl->m_anticheatSpike;
    int index = spike ? static_cast<int>(pl->m_objects->indexOfObject(spike)) : -2;
    log::info("Smoke test: SETUP {}: {} objects, anticheat spike {} (at {}), startpos {}, test mode {}, level length {:.1f}, "
        "{} SPs loaded", when, pl->m_objects->count(), spike ? "there" : "none", index,
        pl->m_startPosObject ? fmt::format("at {:.0f}", pl->m_startPosObject->getPositionX()) : "none", pl->m_isTestMode,
        pl->m_levelLength, g_session.sps.size());
}

// Player 1's speed set anew ("speed_log:on"): by a speed portal, a startpos, a restart. Changes it gets some
// other way (a checkpoint loaded) beforeStep logs.
class $modify(SPCSmokeSpeedProbe, PlayerObject) {
    void updateTimeMod(float speed, bool noEffects) {
        float was = m_playerSpeed;
        PlayerObject::updateTimeMod(speed, noEffects);
        auto pl = PlayLayer::get();
        if (!g_smoke.active || !g_smoke.speedLog || !pl || this != pl->m_player1) return;
        log::info("Smoke test: SPEED SET {:.2f} -> {:.2f} (asked {:.2f}, no effects {}) at {:.1f},{:.1f}, step {}, auto part {}",
            was, m_playerSpeed, speed, noEffects, m_position.x, m_position.y, g_rec.step,
            g_play.sp && g_play.controlling ? fmt::format("SP {} step {}", g_play.sp->id, g_play.step) : std::string("none"));
        // The speed portals near it, where they are now (triggers move them) and as the game has them.
        static std::set<int> const portals = {200, 201, 202, 203, 1334};
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (!portals.contains(obj->m_objectID) || std::abs(obj->getPositionX() - m_position.x) > 150) continue;
            std::vector<int> groups;
            for (short i = 0; obj->m_groups && i < obj->m_groupCount; i++) groups.push_back((*obj->m_groups)[i]);
            log::info("Smoke test: SPEED SET near: portal {} at {:.1f},{:.1f} (placed at {:.1f},{:.1f}), groups [{}], "
                "no effects {}, activated {}, disabled {}, visible {}, opacity {}", obj->m_objectID, obj->getPositionX(),
                obj->getPositionY(), obj->m_startPosition.x, obj->m_startPosition.y, fmt::join(groups, " "),
                obj->m_hasNoEffects, obj->m_isActivated, obj->m_isDisabled, obj->isVisible(), obj->getOpacity());
        }
    }
};

// Where the game is when it makes a player-follow command ("speed_log:on"): a restart, a checkpoint loading, a step.
char const* g_smokeIn = "a step";

class $modify(SPCSmokeFollowProbe, GJEffectManager) {
    void createPlayerFollowCommand(float delay, float speed, int offset, float maxSpeed, float duration, int targetID,
        int uniqueID, int controlID) {
        if (g_smoke.active && g_smoke.speedLog) {
            auto pl = PlayLayer::get();
            log::info("Smoke test: FOLLOW Y command for group {} in {}: delay {:.2f}, speed {:.2f}, offset {}, max speed {:.2f}, "
                "duration {:.2f}, unique {}, control {}; step {}, player {:.1f},{:.1f}", targetID, g_smokeIn, delay, speed, offset,
                maxSpeed, duration, uniqueID, controlID, g_rec.step, pl ? pl->m_player1->m_position.x : 0.f,
                pl ? pl->m_player1->m_position.y : 0.f);
        }
        GJEffectManager::createPlayerFollowCommand(delay, speed, offset, maxSpeed, duration, targetID, uniqueID, controlID);
    }
};

// Player 1's form switched ("trace:on"): by whom (a restart, a checkpoint loading, a step), and the player loaded
// from a player checkpoint (how the mod puts back what another mod changed after a restart), form before and after.
std::string formOf(PlayerObject* p) {
    return p->m_isShip ? "ship" : p->m_isBall ? "ball" : p->m_isBird ? "ufo" : p->m_isDart ? "wave" : p->m_isRobot ? "robot"
        : p->m_isSpider ? "spider" : p->m_isSwing ? "swing" : "cube";
}

#define SPC_SMOKE_FORM_PROBE(name, form)                                                                          \
    void name(bool enable, bool noEffects) {                                                                      \
        auto pl = PlayLayer::get();                                                                               \
        if (g_smoke.active && g_smoke.trace && pl && this == pl->m_player1) {                                     \
            log::info("Smoke test: FORM {} {} (no effects {}) in {}: was {}, step {}, auto part {}", form,        \
                enable ? "on" : "off", noEffects, g_smokeIn, formOf(this), g_rec.step,                            \
                g_play.sp && g_play.controlling ? fmt::format("SP {} step {}", g_play.sp->id, g_play.step)        \
                                                : std::string("none"));                                           \
        }                                                                                                         \
        PlayerObject::name(enable, noEffects);                                                                    \
    }

class $modify(SPCSmokeFormProbe, PlayerObject) {
    SPC_SMOKE_FORM_PROBE(toggleFlyMode, "ship")
    SPC_SMOKE_FORM_PROBE(toggleRollMode, "ball")
    SPC_SMOKE_FORM_PROBE(toggleBirdMode, "ufo")
    SPC_SMOKE_FORM_PROBE(toggleDartMode, "wave")
    SPC_SMOKE_FORM_PROBE(toggleRobotMode, "robot")
    SPC_SMOKE_FORM_PROBE(toggleSpiderMode, "spider")
    SPC_SMOKE_FORM_PROBE(toggleSwingMode, "swing")
    SPC_SMOKE_FORM_PROBE(togglePlayerScale, "mini")

    void switchedToMode(GameObjectType type) {
        auto pl = PlayLayer::get();
        bool watch = g_smoke.active && g_smoke.trace && pl && this == pl->m_player1;
        if (watch) {
            log::info("Smoke test: FORM switchedToMode {} in {}: was {}, step {}, auto part {}", static_cast<int>(type), g_smokeIn,
                formOf(this), g_rec.step, g_play.sp && g_play.controlling ? fmt::format("SP {} step {}", g_play.sp->id, g_play.step)
                                                                          : std::string("none"));
        }
        auto was = std::exchange(g_smokeIn, "switchedToMode");
        PlayerObject::switchedToMode(type);
        g_smokeIn = was;
    }

    void loadFromCheckpoint(PlayerCheckpoint* cp) {
        auto pl = PlayLayer::get();
        bool watch = g_smoke.active && g_smoke.trace && pl && this == pl->m_player1;
        auto before = watch ? formOf(this) : std::string();
        auto was = std::exchange(g_smokeIn, "a player checkpoint loading");
        PlayerObject::loadFromCheckpoint(cp);
        g_smokeIn = was;
        if (watch) {
            log::info("Smoke test: PLAYER CHECKPOINT loaded in {}: {} -> {} (the checkpoint's: ship {}, ball {}, ufo {}, "
                "wave {}, robot {}, spider {}, swing {}, mini {}, speed {:.2f}), step {}", g_smokeIn, before, formOf(this),
                cp->m_isShip, cp->m_isBall, cp->m_isBird, cp->m_isDart, cp->m_isRobot, cp->m_isSpider, cp->m_isSwing,
                cp->m_isMini, cp->m_playerSpeed, g_rec.step);
        }
    }
};

#undef SPC_SMOKE_FORM_PROBE

class $modify(SPCSmokeResetProbe, PlayLayer) {
    void resetLevel() {
        auto was = std::exchange(g_smokeIn, "a restart");
        PlayLayer::resetLevel();
        g_smokeIn = was;
    }

    void loadFromCheckpoint(CheckpointObject* cp) {
        auto was = std::exchange(g_smokeIn, "loading a checkpoint");
        PlayLayer::loadFromCheckpoint(cp);
        g_smokeIn = was;
    }
};

std::string commandText(GroupCommandObject2 const& c) {
    return fmt::format("type {} target {} duration {:.2f} elapsed {:.2f} finished {} disabled {} lock Y {} follow Y {:.2f} "
        "offset {:.1f},{:.1f}", c.m_commandType, c.m_targetGroupID, c.m_duration, c.m_deltaTime, c.m_finished, c.m_disabled,
        c.m_lockToPlayerY, c.m_followYMod, c.m_currentXOffset, c.m_currentYOffset);
}

// The group commands aimed at `group`: those running in the game now, and those in the active SP's checkpoint (the
// run it was placed in, at its spawn).
void dumpCommands(PlayLayer* pl, std::string_view tag, int group) {
    auto em = pl->m_effectManager;
    int count = 0;
    auto live = [&](std::string_view where, std::vector<GroupCommandObject2*> const& v) {
        for (auto c : v) {
            if (!c || c->m_targetGroupID != group) continue;
            count++;
            log::info("Smoke test: COMMANDS {}: live {}: {}", tag, where, commandText(*c));
        }
    };
    live("518", em->m_unkVector518);
    live("530", em->m_unkVector530);
    live("5b0", em->m_unkVector5b0);
    live("600", em->m_unkVector600);
    for (auto const& c : em->m_unkVector560) {
        if (c.m_targetGroupID != group) continue;
        count++;
        log::info("Smoke test: COMMANDS {}: live 560: {}", tag, commandText(c));
    }
    if (auto sp = g_session.active; sp && sp->cp) {
        for (auto const& c : sp->cp->m_effectManagerState.m_vectorGroupCommandObject2) {
            if (c.m_targetGroupID != group) continue;
            count++;
            log::info("Smoke test: COMMANDS {}: SP {} checkpoint: {}", tag, sp->id, commandText(c));
        }
    }
    log::info("Smoke test: COMMANDS {}: {} for group {}", tag, count, group);
}

// Presses another mod sends (Eclipse's AutoClicker) while the auto part has the buttons: counted for the PLAY line.
class $modify(SPCSmokePressProbe, GJBaseGameLayer) {
    // Before the mod's own hook, which keeps such presses from the game.
    static void onModify(auto& self) {
        if (auto res = self.setHookPriority("GJBaseGameLayer::handleButton", Priority::VeryEarly); res.isErr()) {
            log::error("Smoke test: can't set the priority of the handleButton probe: {}", res.unwrapErr());
        }
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (g_smoke.active && down && g_play.sp && g_play.controlling && !g_play.injecting && static_cast<GJBaseGameLayer*>(PlayLayer::get()) == this) {
            g_smoke.autoPartPresses++;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

// "perf": the game layer's whole update of a frame in the level (the mod's hooks in it), the frame for smoke::timed.
class $modify(SPCSmokePerfProbe, GJBaseGameLayer) {
    void update(float dt) {
        if (!g_perf.on || static_cast<GJBaseGameLayer*>(PlayLayer::get()) != this) return GJBaseGameLayer::update(dt);
        smoke::Timer timer(smoke::Timed::Frame);
        GJBaseGameLayer::update(dt);
    }
};

// "perf": each frame's whole scene (the game's update and the drawing), and the time from one frame to the next.
class $modify(SPCSmokePerfScene, CCDirector) {
    void drawScene() {
        auto& p = g_perf;
        if (!p.on) return CCDirector::drawScene();
        auto now = std::chrono::steady_clock::now();
        if (p.lastScene) p.intervals.push_back(std::chrono::duration<double, std::micro>(now - *p.lastScene).count());
        p.lastScene = now;
        smoke::Timer timer(smoke::Timed::Scene);
        CCDirector::drawScene();
    }
};

// "page": a level page that wants to download its level — not in a test: the copy's saves stay as they are.
class $modify(SPCSmokePageProbe, LevelInfoLayer) {
    void downloadLevel() {
        if (g_smoke.active) {
            log::error("Smoke test: PAGE: the level's page wants to download it: not done in a test");
            return;
        }
        LevelInfoLayer::downloadLevel();
    }
};

// What the game, past the mod's own hook (SPCLevelObjects), asks of each object it makes for a level layer from the
// level's string: whether to leave high detail objects out (Low Detail Mode). "ofv:low" / "ofv:drop": see objectsMode.
class $modify(SPCSmokeObjectProbe, GameObject) {
    static void onModify(auto& self) {
        if (auto res = self.setHookPriority("GameObject::objectFromVector", Priority::VeryLate); res.isErr()) {
            log::error("Smoke test: can't set the priority of the objectFromVector probe: {}", res.unwrapErr());
        }
    }

    static GameObject* objectFromVector(std::vector<std::string>& values, std::vector<void*>& present,
        GJBaseGameLayer* layer, bool lowDetail) {
        auto pl = g_smoke.active ? typeinfo_cast<PlayLayer*>(layer) : nullptr;
        if (!pl) return GameObject::objectFromVector(values, present, layer, lowDetail);
        auto& c = g_objectsAsked;
        if (c.layer != pl) c = ObjectsAsked{pl};
        c.calls++;
        c.beforeInit += !c.initDone;
        c.low += lowDetail;
        auto const& mode = g_smoke.objectsMode;
        if (mode == "low") lowDetail = true;
        // "ofv:skip": every thousandth object not made at all, its unique ID not taken (the rest in order).
        if (mode == "skip" && c.calls % 1000 == 0) {
            c.none++;
            return nullptr;
        }
        auto obj = GameObject::objectFromVector(values, present, layer, lowDetail);
        if (obj && obj->m_isHighDetail) {
            c.high++;
            if (mode == "drop" && c.high % 2 == 0) {
                c.highAskedLow++;
                obj = nullptr;
            }
        }
        if (!obj) c.none++;
        return obj;
    }
};

class $modify(SPCSmokeSetupProbe, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (g_smoke.active) g_objectsAsked = ObjectsAsked{this};
        bool ok = PlayLayer::init(level, dontCreateObjects);
        if (g_smoke.active) {
            if (g_objectsAsked.layer == this) g_objectsAsked.initDone = true;
            log::info("Smoke test: INIT returned: {} objects so far, {} made from the level's string",
                m_objects ? m_objects->count() : 0, g_objectsAsked.layer == this ? g_objectsAsked.calls : 0);
        }
        return ok;
    }

    void createObjectsFromSetupFinished() {
        probeSetup(this, "objects finished, before");
        PlayLayer::createObjectsFromSetupFinished();
        probeSetup(this, "objects finished, after");
    }

    void setupHasCompleted() {
        probeSetup(this, "setup completed, before");
        PlayLayer::setupHasCompleted();
        probeSetup(this, "setup completed, after");
    }
};
