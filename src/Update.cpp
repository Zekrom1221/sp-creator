#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/web.hpp>

#include "Smoke.hpp"
#include "Text.hpp"
#include "UI.hpp"
#include "Update.hpp"

using namespace geode::prelude;
using text::Msg;

namespace update {

namespace {

using namespace ui;

// The version "Don't remind me" was pressed for: its popup isn't shown again, a newer one's is.
constexpr char const* SKIPPED_KEY = "update-skipped";
constexpr uint64_t TIMEOUT_SECONDS = 10;
// How long a main menu tries to show the popup, in tries a quarter of a second apart: past the menu's way in, and as
// long as an answer usually takes (one coming later shows it at once, take(), if the menu is on the screen).
constexpr int MENU_TRIES = 60;

struct State {
    bool asked = false;  // this launch
    bool shown = false;  // the popup, this launch
    std::optional<Release> found;
    VersionInfo current;  // what it's newer than
};
State g_state;

bool skipped(VersionInfo const& version) {
    return Mod::get()->getSavedValue<std::string>(SKIPPED_KEY) == version.toNonVString();
}

// The main menu on the screen: not in a level, nor on its way in or out (a transition is the running scene then).
bool menuShown() {
    auto scene = CCDirector::get()->getRunningScene();
    return scene && scene->getChildByType<MenuLayer>(0);
}

class UpdatePopup : public Popup {
protected:
    static constexpr float WIDTH = 360.f, HEIGHT = 170.f;

    Release m_release;

    bool init(Release release, VersionInfo const& current) {
        if (!Popup::init(WIDTH, HEIGHT)) return false;
        m_release = std::move(release);
        this->setID("update-popup"_spr);
        setGoldTitle(this, text::format(Msg::UpdateTitle, m_release.version.toNonVString()));
        auto have = text::label(text::format(Msg::UpdateYouHave, current.toNonVString()));
        have->limitLabelWidth(WIDTH - 40.f, 0.55f, 0.1f);
        m_mainLayer->addChildAtPosition(have, Anchor::Center, {0.f, 14.f});
        auto note = text::label(str(Msg::UpdateSkipNote));
        note->limitLabelWidth(WIDTH - 40.f, 0.38f, 0.1f);
        note->setColor(NOTE_COLOR);
        m_mainLayer->addChildAtPosition(note, Anchor::Center, {0.f, -8.f});

        auto open = textButton(str(Msg::UpdateOpen), [this](auto) { this->open(); }, 0.75f);
        auto later = textButton(str(Msg::UpdateLater), [this](auto) { this->later(); }, 0.75f, "GJ_button_04.png");
        auto skip = textButton(str(Msg::UpdateSkip), [this](auto) { this->skip(); }, 0.75f, "GJ_button_06.png");
        open->setID("update-open-button"_spr);
        later->setID("update-later-button"_spr);
        skip->setID("update-skip-button"_spr);
        auto menu = CCMenu::create();
        menu->setContentSize({WIDTH - 20.f, 40.f});
        menu->setLayout(RowLayout::create()->setGap(8.f)->setAutoScale(true));
        menu->addChild(open);
        menu->addChild(later);
        menu->addChild(skip);
        menu->updateLayout();
        m_mainLayer->addChildAtPosition(menu, Anchor::Bottom, {0.f, 30.f});
        // Over another popup, the menu would take that one's touch priority.
        handleTouchPriority(this);
        return true;
    }

    void open() {
        // A test doesn't leave the game for the browser.
        log::info("Update: {} opened", m_release.page);
        if (smoke::opensLinks()) web::openLinkInBrowser(m_release.page);
        this->onClose(nullptr);
    }

    // Again at the next launch (as the popup's close button: Popup::onClose).
    void later() {
        log::info("Update: {} later", m_release.version.toNonVString());
        this->onClose(nullptr);
    }

    void skip() {
        Mod::get()->setSavedValue<std::string>(SKIPPED_KEY, m_release.version.toNonVString());
        log::info("Update: {} not to be reminded of", m_release.version.toNonVString());
        this->onClose(nullptr);
    }

public:
    geode::Label* titleLabel() { return m_title; }
    using Popup::setTitle;

    static UpdatePopup* create(Release release, VersionInfo const& current) {
        auto ret = new UpdatePopup();
        if (ret->init(std::move(release), current)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// The popup, if there's a newer release not shown this launch nor skipped, and the main menu is on the screen.
void showIfDue() {
    auto& s = g_state;
    if (!s.found || s.shown || !menuShown()) return;
    if (skipped(s.found->version)) {
        s.shown = true;
        log::info("Update: {} is out, not to be reminded of", s.found->version.toNonVString());
        return;
    }
    showPopup();
}

// The first main menu of a launch asks GitHub; any main menu shows the popup once it's on the screen (the answer
// may come later, or have come in a level).
void atMenu(MenuLayer* menu) {
    auto& s = g_state;
    std::string url = LATEST_URL;
    VersionInfo current = Mod::get()->getVersion();
    if (!s.asked && Mod::get()->getSettingValue<bool>("check-updates") && smoke::asksUpdate(url, current)) {
        s.asked = true;
        ask(std::move(url), current);
    }
    if (s.shown) return;
    auto tryShow = CallFuncExt::create([] { showIfDue(); });
    menu->runAction(CCRepeat::create(CCSequence::create(CCDelayTime::create(0.25f), tryShow, nullptr), MENU_TRIES));
}

}

Result<std::optional<Release>> read(int code, std::string const& body, VersionInfo const& current) {
    if (code != 200) return Err(fmt::format("status {}", code));
    auto parsed = matjson::parse(body);
    if (parsed.isErr()) return Err(fmt::format("not JSON: {}", parsed.unwrapErr().message));
    auto const& json = parsed.unwrap();
    if (!json.isObject() || !json.contains("tag_name")) return Err("no tag_name");
    auto tag = json["tag_name"].asString();
    if (tag.isErr()) return Err("tag_name not a string");
    auto version = VersionInfo::parse(tag.unwrap());
    if (version.isErr()) return Err(fmt::format("tag {}: {}", tag.unwrap(), version.unwrapErr()));
    // Not GitHub's latest, but a test's answer may be one.
    bool early = (json.contains("prerelease") && json["prerelease"].asBool().unwrapOr(false)) ||
        (json.contains("draft") && json["draft"].asBool().unwrapOr(false));
    if (early || !(version.unwrap() > current)) return Ok(std::optional<Release>());
    std::string page = json.contains("html_url") ? json["html_url"].asString().unwrapOr("") : "";
    if (!page.starts_with(RELEASES_PAGE)) page = std::string(RELEASES_PAGE) + "latest";
    return Ok(std::optional<Release>(Release{version.unwrap(), std::move(page)}));
}

void ask(std::string url, VersionInfo current, geode::Function<void()> done) {
    log::info("Update: asking {} (this is {})", url, current.toNonVString());
    // GitHub's API turns away requests with no User-Agent: the mod's name and version, nothing about the player.
    web::WebRequest request;
    request.userAgent(fmt::format("SP-Creator/{}", Mod::get()->getVersion().toNonVString()));
    request.header("Accept", "application/vnd.github+json");
    request.timeout(asp::Duration::fromSecs(TIMEOUT_SECONDS));
    // Its handle let go: the task goes on, detached (arc's TaskHandle).
    async::spawn(request.get(std::move(url)), [current, done = std::move(done)](web::WebResponse res) mutable {
        take(res.code(), res.string().unwrapOr(""), res.errorMessage(), current);
        if (done) done();
    });
}

void take(int code, std::string const& body, std::string_view error, VersionInfo const& current) {
    auto got = read(code, body, current);
    if (got.isErr()) {
        log::info("Update: nothing to go by ({}{}{})", got.unwrapErr(), error.empty() ? "" : ": ", error);
        return;
    }
    auto release = std::move(got).unwrap();
    if (!release) {
        log::info("Update: nothing newer than {}", current.toNonVString());
        return;
    }
    log::info("Update: {} is out (this is {}), its page {}", release->version.toNonVString(), current.toNonVString(),
        release->page);
    g_state.found = std::move(release);
    g_state.current = current;
    showIfDue();
}

std::optional<Release> const& found() {
    return g_state.found;
}

bool shown() {
    return g_state.shown;
}

void showPopup() {
    auto& s = g_state;
    if (!s.found) return;
    s.shown = true;
    log::info("Update: popup for {} shown{}", s.found->version.toNonVString(), menuShown() ? " in the main menu" : "");
    if (auto popup = UpdatePopup::create(*s.found, s.current)) popup->show();
}

void forget() {
    g_state = State{};
}

}

class $modify(SPCUpdateMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        update::atMenu(this);
        return true;
    }
};
