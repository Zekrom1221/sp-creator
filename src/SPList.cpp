#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/SliderNode.hpp>
#include <Geode/utils/file.hpp>

#include "Core.hpp"
#include "Disk.hpp"
#include "SPList.hpp"
#include "Storage.hpp"
#include "Text.hpp"
#include "Transfer.hpp"
#include "UI.hpp"

using namespace geode::prelude;
using text::Msg;

// The SP list in the pause menu: play from an SP (or the level start), rename or delete one, delete several;
// export SPs to a file, import them from one; bring back or delete versions of the level's SPs.

namespace {

using namespace ui;

// How far down from its top a list is scrolled. A list rebuilt in place (a delete, its confirmation, a rename)
// is scrolled as far down again by scrollBack, no further than its end: it doesn't jump back to the top.
float scrolledDown(ScrollLayer* list) {
    auto content = list->m_contentLayer;
    return content->getPositionY() - (list->getContentHeight() - content->getContentHeight());
}

void scrollBack(ScrollLayer* list, float down) {
    auto content = list->m_contentLayer;
    float top = list->getContentHeight() - content->getContentHeight();
    content->setPositionY(std::clamp(top + down, top, 0.f));
}

// "SP 3 (45.2%)", or "3. Name (45.2%)".
std::string caption(std::string const& name, size_t number, float percent) {
    if (name.empty()) return fmt::format("SP {} ({:.1f}%)", number, percent);
    return fmt::format("{}. {} ({:.1f}%)", number, name, percent);
}

struct CheckRow {
    std::string caption;
    std::string note;  // under the caption
    ccColor3B noteColor = {190, 190, 190};
    bool enabled = true;  // false: unticked, and stays so
    bool picked = true;   // ticked to begin with
};

// SPs to pick from: for export and import (all ticked to begin with), and deleting (none).
class ChecklistPopup : public Popup {
protected:
    static constexpr float WIDTH = 380.f, HEIGHT = 280.f;
    static constexpr float LIST_WIDTH = 340.f, LIST_HEIGHT = 170.f, ROW_HEIGHT = 30.f;

    std::vector<bool> m_picked;
    std::vector<CCMenuItemToggler*> m_togglers;
    CCLabelBMFont* m_message = nullptr;  // over the list

    bool initList(std::string const& title, std::string const& message, ccColor3B messageColor, std::vector<CheckRow> const& rows) {
        if (!Popup::init(WIDTH, HEIGHT)) return false;
        setGoldTitle(this, title);
        m_message = text::label(message);
        m_mainLayer->addChildAtPosition(m_message, Anchor::Top, {0.f, -44.f});
        this->setMessage(message, messageColor);

        auto bg = NineSlice::create("square02b_001.png", {0, 0, 80, 80});
        bg->setColor({0, 0, 0});
        bg->setOpacity(80);
        bg->setContentSize({LIST_WIDTH + 6.f, LIST_HEIGHT + 6.f});
        m_mainLayer->addChildAtPosition(bg, Anchor::Center, {0.f, -3.f});

        auto list = ScrollLayer::create({LIST_WIDTH, LIST_HEIGHT});
        list->m_contentLayer->setLayout(ScrollLayer::createDefaultListLayout(2.f));
        // A ScrollLayer stands by its centre: on its background.
        m_mainLayer->addChildAtPosition(list, Anchor::Center, {0.f, -3.f});
        auto content = list->m_contentLayer;
        for (size_t i = 0; i < rows.size(); i++) {
            m_picked.push_back(rows[i].enabled && rows[i].picked);
            content->addChild(this->row(rows[i], i));
        }
        float height = std::max(LIST_HEIGHT, (ROW_HEIGHT + 2.f) * static_cast<float>(rows.size()));
        content->setContentSize({LIST_WIDTH, height});
        content->updateLayout();
        list->scrollToTop();
        handleTouchPriority(this);
        return true;
    }

    // In the mod's language, as the first one: the label keeps the font it was made with.
    void setMessage(std::string const& message, ccColor3B color) {
        m_message->setString(message.c_str());
        m_message->setColor(color);
        m_message->limitLabelWidth(LIST_WIDTH, 0.45f, 0.1f);
    }

    CCNode* row(CheckRow const& r, size_t i) {
        auto node = CCNode::create();
        node->setContentSize({LIST_WIDTH, ROW_HEIGHT});
        auto menu = CCMenu::create();
        menu->setContentSize({ROW_HEIGHT, ROW_HEIGHT});
        menu->ignoreAnchorPointForPosition(false);
        auto toggler = CCMenuItemExt::createTogglerWithStandardSprites(0.6f, [this, i](CCMenuItemToggler* t) {
            // Called before it switches.
            m_picked[i] = !t->isToggled();
        });
        toggler->toggle(r.enabled && r.picked);
        if (!r.enabled) disableToggler(toggler);
        toggler->setID(fmt::format("{}/pick-{}", Mod::get()->getID(), i));
        m_togglers.push_back(toggler);
        menu->addChildAtPosition(toggler, Anchor::Center, {}, false);
        node->addChildAtPosition(menu, Anchor::Left, {22.f, 0.f}, false);

        bool noted = !r.note.empty();
        auto label = text::label(r.caption);
        label->setAnchorPoint({0.f, 0.5f});
        label->limitLabelWidth(LIST_WIDTH - 60.f, noted ? 0.42f : 0.5f, 0.1f);
        if (!r.enabled) label->setOpacity(120);
        node->addChildAtPosition(label, Anchor::Left, {42.f, noted ? 5.f : 0.f}, false);
        if (noted) {
            auto note = text::label(r.note);
            note->setAnchorPoint({0.f, 0.5f});
            note->limitLabelWidth(LIST_WIDTH - 60.f, 0.32f, 0.1f);
            note->setColor(r.noteColor);
            node->addChildAtPosition(note, Anchor::Left, {42.f, -8.f}, false);
        }
        return node;
    }

    bool anyPicked() const {
        return std::find(m_picked.begin(), m_picked.end(), true) != m_picked.end();
    }

    // All of those that can be ticked, or none if they all are.
    void pickAll() {
        bool all = true;
        for (size_t i = 0; i < m_picked.size(); i++) {
            if (m_togglers[i]->isEnabled() && !m_picked[i]) all = false;
        }
        for (size_t i = 0; i < m_picked.size(); i++) {
            if (!m_togglers[i]->isEnabled()) continue;
            m_picked[i] = !all;
            m_togglers[i]->toggle(!all);
        }
    }

public:
    geode::Label* titleLabel() { return m_title; }
    using Popup::setTitle;
};

class ExportPopup : public ChecklistPopup {
protected:
    std::vector<core::SP> m_sps;

    bool init() {
        m_sps = core::sps();
        std::vector<CheckRow> rows;
        for (size_t i = 0; i < m_sps.size(); i++) rows.push_back({caption(m_sps[i]->name, i + 1, m_sps[i]->percent)});
        if (!this->initList(str(Msg::ExportTitle), "", WARNING_COLOR, rows)) return false;
        auto exportBtn = textButton(str(Msg::Export), [this](auto) { this->onExport(); });
        exportBtn->setID("export-picked-button"_spr);
        m_buttonMenu->addChildAtPosition(exportBtn, Anchor::Bottom, {0.f, 26.f});
        return true;
    }

    void onExport() {
        std::vector<core::SP> picked;
        for (size_t i = 0; i < m_sps.size(); i++) {
            if (m_picked[i]) picked.push_back(m_sps[i]);
        }
        if (picked.empty()) return core::notify(NotificationIcon::Warning, str(Msg::NothingSelected));
        int packed = 0;
        auto data = transfer::pack(picked, packed);
        if (data.isErr()) return core::notify(NotificationIcon::Error, data.unwrapErr());
        auto level = storage::level();
        auto bytes = std::make_shared<ByteVector>(std::move(data).unwrap());
        bool opened = transfer::chooseFile(true, level ? level->name : "", [bytes, packed](std::optional<std::filesystem::path> path) {
            if (!path) return;
            if (auto written = disk::writeBinarySafe(*path, *bytes); written.isErr()) {
                log::error("Export: can't write {}: {}", *path, written.unwrapErr());
                return core::notify(NotificationIcon::Error, str(Msg::ExportFailed));
            }
            log::info("Exported {} SPs to {}", packed, *path);
            core::notify(NotificationIcon::Success, text::format(Msg::Exported, packed));
        });
        // The SPs are in hand: the dialog finishes without the list.
        if (opened) this->onClose(nullptr);
    }

public:
    static ExportPopup* create() {
        auto ret = new ExportPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// SPs of the level about to go ("Replace all" with SPs in the level, or deleting picked ones): saved as a
// version first, or just deleted. `then` gets which (true: saved). Closing it cancels.
class SaveFirstPopup : public Popup {
protected:
    static constexpr float WIDTH = 360.f, HEIGHT = 160.f;

    geode::Function<void(bool)> m_then;

    bool init(size_t count, bool deleting, geode::Function<void(bool)> then) {
        if (!Popup::init(WIDTH, HEIGHT)) return false;
        m_then = std::move(then);
        setGoldTitle(this, str(deleting ? Msg::DeleteTitle : Msg::Replace));
        auto question = text::label(text::format(deleting ? Msg::DeleteQuestion : Msg::ReplaceQuestion, count));
        question->limitLabelWidth(WIDTH - 40.f, 0.5f, 0.1f);
        m_mainLayer->addChildAtPosition(question, Anchor::Center, {0.f, 16.f});
        auto hint = text::label(str(Msg::ReplaceHint));
        hint->limitLabelWidth(WIDTH - 40.f, 0.38f, 0.1f);
        hint->setColor(NOTE_COLOR);
        m_mainLayer->addChildAtPosition(hint, Anchor::Center, {0.f, -4.f});

        auto save = textButton(str(deleting ? Msg::SaveAndDelete : Msg::SaveAndReplace), [this](auto) { this->pick(true); },
            0.75f);
        auto remove = textButton(str(deleting ? Msg::Delete : Msg::DeleteAndReplace), [this](auto) { this->pick(false); },
            0.75f, "GJ_button_06.png");
        save->setID(deleting ? "save-and-delete-button"_spr : "save-and-replace-button"_spr);
        remove->setID(deleting ? "delete-only-button"_spr : "delete-and-replace-button"_spr);
        auto menu = CCMenu::create();
        menu->setContentSize({WIDTH - 20.f, 40.f});
        menu->setLayout(RowLayout::create()->setGap(10.f)->setAutoScale(true));
        menu->addChild(save);
        menu->addChild(remove);
        menu->updateLayout();
        m_mainLayer->addChildAtPosition(menu, Anchor::Bottom, {0.f, 30.f});
        // Made over another popup, the menu would take that one's touch priority.
        handleTouchPriority(this);
        return true;
    }

    void pick(bool save) {
        auto then = std::move(m_then);
        this->onClose(nullptr);
        if (then) then(save);
    }

public:
    geode::Label* titleLabel() { return m_title; }
    using Popup::setTitle;

    static SaveFirstPopup* create(size_t count, bool deleting, geode::Function<void(bool)> then) {
        auto ret = new SaveFirstPopup();
        if (ret->init(count, deleting, std::move(then))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// SPs from a file, or from a version of the level's: add the picked ones, or put them in place of the
// level's.
class ImportPopup : public ChecklistPopup {
protected:
    transfer::Pack m_pack;
    geode::Function<void()> m_done;

    bool init(transfer::Pack pack, std::string const& title, std::string const& message, ccColor3B messageColor,
        geode::Function<void()> done) {
        m_pack = std::move(pack);
        m_done = std::move(done);
        std::vector<CheckRow> rows;
        for (size_t i = 0; i < m_pack.items.size(); i++) {
            auto const& item = m_pack.items[i];
            CheckRow row{caption(item.name, i + 1, item.header.percent)};
            if (item.repeated) {
                row.note = str(Msg::Repeated);
                row.enabled = false;
            }
            // Ticked all the same: replacing takes it.
            else if (item.here) row.note = str(Msg::AlreadyHere);
            else if (item.nearby > 0) {
                row.note = text::format(Msg::NearYours, item.nearby, item.nearbyPercent);
                row.noteColor = NEAR_COLOR;
            }
            rows.push_back(std::move(row));
        }
        if (!this->initList(title, message, messageColor, rows)) return false;
        auto add = textButton(str(Msg::Add), [this](auto) { this->finish(core::Replace::No); });
        auto replace = textButton(str(Msg::Replace), [this](auto) { this->onReplace(); });
        add->setID("add-button"_spr);
        replace->setID("replace-all-button"_spr);
        m_buttonMenu->addChildAtPosition(add, Anchor::Bottom, {-70.f, 26.f});
        m_buttonMenu->addChildAtPosition(replace, Anchor::Bottom, {70.f, 26.f});
        return true;
    }

    void onReplace() {
        if (!this->anyPicked()) return core::notify(NotificationIcon::Warning, str(Msg::NothingSelected));
        auto own = core::sps().size();
        if (own == 0) return this->finish(core::Replace::No);
        Ref<ImportPopup> self = this;
        auto then = [self](bool save) { self->finish(save ? core::Replace::SaveVersion : core::Replace::Delete); };
        if (auto popup = SaveFirstPopup::create(own, false, std::move(then))) popup->show();
    }

    void finish(core::Replace replace) {
        if (!this->anyPicked()) return core::notify(NotificationIcon::Warning, str(Msg::NothingSelected));
        auto result = transfer::take(m_pack, m_picked, replace);
        // Adding, and all of them are here.
        if (result.added == 0 && result.failed == 0) return core::notify(NotificationIcon::Info, str(Msg::PickedAlreadyHere));
        if (result.failed > 0) {
            auto msg = result.saved ? Msg::ImportFailedSaved : Msg::ImportFailed;
            core::notify(NotificationIcon::Warning, text::format(msg, result.failed));
        }
        else if (result.notMoved > 0) {
            // In a version already, the ones left only couldn't be deleted.
            auto msg = replace == core::Replace::SaveVersion && !result.existing ? Msg::NotSetAside : Msg::NotDeleted;
            core::notify(NotificationIcon::Warning, text::format(msg, result.added, result.notMoved));
        }
        else if (result.existing) core::notify(NotificationIcon::Success, text::format(Msg::ImportedInVersion, result.added));
        else if (result.saved) core::notify(NotificationIcon::Success, text::format(Msg::ImportedSaved, result.added));
        else core::notify(NotificationIcon::Success, text::format(Msg::Imported, result.added));
        if (m_done) m_done();
        this->onClose(nullptr);
    }

public:
    static ImportPopup* create(transfer::Pack pack, std::string const& title, std::string const& message, ccColor3B messageColor,
        geode::Function<void()> done) {
        auto ret = new ImportPopup();
        if (ret->init(std::move(pack), title, message, messageColor, std::move(done))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    // From a file: someone else's SPs.
    static ImportPopup* fromFile(transfer::Pack pack, geode::Function<void()> done) {
        return create(std::move(pack), str(Msg::ImportTitle), str(Msg::ImportWarning), WARNING_COLOR, std::move(done));
    }
};

// The level's SPs to delete, none ticked to begin with: then saved as a version first, or just deleted.
class DeletePopup : public ChecklistPopup {
protected:
    std::vector<core::SP> m_sps;
    geode::Function<void()> m_done;

    bool init(geode::Function<void()> done) {
        m_sps = core::sps();
        m_done = std::move(done);
        std::vector<CheckRow> rows;
        for (size_t i = 0; i < m_sps.size(); i++) {
            CheckRow row{caption(m_sps[i]->name, i + 1, m_sps[i]->percent)};
            row.picked = false;
            rows.push_back(std::move(row));
        }
        if (!this->initList(str(Msg::DeleteTitle), "", WARNING_COLOR, rows)) return false;
        auto all = textButton(str(Msg::SelectAll), [this](auto) { this->pickAll(); }, 0.8f);
        auto remove = textButton(str(Msg::DeletePicked), [this](auto) { this->onDelete(); }, 0.8f, "GJ_button_06.png");
        all->setID("delete-select-all-button"_spr);
        remove->setID("delete-picked-button"_spr);
        auto menu = CCMenu::create();
        menu->setContentSize({WIDTH - 30.f, 36.f});
        menu->setLayout(RowLayout::create()->setGap(10.f)->setAutoScale(true));
        menu->addChild(all);
        menu->addChild(remove);
        menu->updateLayout();
        m_mainLayer->addChildAtPosition(menu, Anchor::Bottom, {0.f, 26.f});
        // Again: this menu came after the list's.
        handleTouchPriority(this);
        return true;
    }

    void onDelete() {
        std::vector<core::SP> picked;
        for (size_t i = 0; i < m_sps.size(); i++) {
            if (m_picked[i]) picked.push_back(m_sps[i]);
        }
        if (picked.empty()) return core::notify(NotificationIcon::Warning, str(Msg::NothingSelected));
        Ref<DeletePopup> self = this;
        auto count = picked.size();
        auto then = [self, picked = std::move(picked)](bool save) { self->finish(picked, save); };
        if (auto popup = SaveFirstPopup::create(count, true, std::move(then))) popup->show();
    }

    void finish(std::vector<core::SP> const& picked, bool save) {
        auto result = core::remove(picked, save);
        auto msg = Msg::SPsDeleted;
        if (result.left > 0) msg = save ? Msg::SPsNotSetAside : Msg::SPsNotDeleted;
        else if (result.existing) msg = Msg::SPsDeletedInVersion;
        else if (result.saved) msg = Msg::SPsDeletedSaved;
        core::notify(result.left > 0 ? NotificationIcon::Warning : NotificationIcon::Success,
            text::format(msg, result.removed, result.left));
        if (m_done) m_done();
        this->onClose(nullptr);
    }

public:
    static DeletePopup* create(geode::Function<void()> done) {
        auto ret = new DeletePopup();
        if (ret->init(std::move(done))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// A name for an SP or a version: `save` gets it, trimmed (empty: no name).
class RenamePopup : public Popup {
protected:
    TextInput* m_input = nullptr;
    geode::Function<void(std::string)> m_save;

    bool init(std::string const& title, std::string const& name, geode::Function<void(std::string)> save) {
        if (!Popup::init(260.f, 130.f)) return false;
        m_save = std::move(save);
        setGoldTitle(this, title);

        m_input = TextInput::create(200.f, str(Msg::NamePlaceholder), text::font());
        m_input->setFilter(text::nameChars());
        // Bytes: room for MAX_NAME_CHARS Cyrillic letters, then cut to that many letters of any kind.
        m_input->setMaxCharCount(MAX_NAME_CHARS * 2);
        m_input->setCallback([this](std::string const& text) {
            if (auto fit = fitName(text); fit != text) m_input->setString(fit);
        });
        m_input->setString(name);
        m_mainLayer->addChildAtPosition(m_input, Anchor::Center, {0.f, 3.f});

        auto saveBtn = textButton(str(Msg::Save), [this](auto) { this->onSave(); });
        saveBtn->setID("save-name-button"_spr);
        m_buttonMenu->addChildAtPosition(saveBtn, Anchor::Bottom, {0.f, 24.f});
        return true;
    }

    void onSave() {
        auto name = fitName(std::string(m_input->getString()));
        if (m_save) m_save(utils::string::trim(name));
        this->onClose(nullptr);
    }

public:
    geode::Label* titleLabel() { return m_title; }
    using Popup::setTitle;

    static RenamePopup* create(std::string const& title, std::string const& name, geode::Function<void(std::string)> save) {
        auto ret = new RenamePopup();
        if (ret->init(title, name, std::move(save))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    static RenamePopup* forSP(core::SP sp, geode::Function<void()> done) {
        auto name = sp->name;
        return create(str(Msg::RenameTitle), name, [sp = std::move(sp), done = std::move(done)](std::string name) mutable {
            core::rename(sp, std::move(name));
            if (done) done();
        });
    }
};

// The level's versions, newest first: bring one back through the import list, or delete it.
class VersionsPopup : public Popup {
protected:
    static constexpr float WIDTH = 380.f, HEIGHT = 280.f;
    static constexpr float LIST_WIDTH = 340.f, LIST_HEIGHT = 180.f, ROW_HEIGHT = 34.f;

    ScrollLayer* m_list = nullptr;
    CCLabelBMFont* m_total = nullptr;
    std::filesystem::path m_confirming;  // delete pressed once on this version
    geode::Function<void()> m_changed;   // the level's SPs changed
    bool m_stale = false;                // to rebuild once on top
    bool m_built = false;                // rebuilt since: kept scrolled where it was

    void refresh() {
        m_stale = true;
        this->rebuildIfOnTop(0.f);
    }

    void rebuildIfOnTop(float) {
        if (!m_stale || !onTop(this)) return;
        m_stale = false;
        this->rebuild();
    }

    bool init(geode::Function<void()> changed) {
        if (!Popup::init(WIDTH, HEIGHT)) return false;
        m_changed = std::move(changed);
        setGoldTitle(this, str(Msg::VersionsTitle));
        m_total = text::label(str(Msg::VersionsTitle));
        m_total->setColor(NOTE_COLOR);
        m_mainLayer->addChildAtPosition(m_total, Anchor::Top, {0.f, -44.f});

        auto bg = NineSlice::create("square02b_001.png", {0, 0, 80, 80});
        bg->setColor({0, 0, 0});
        bg->setOpacity(80);
        bg->setContentSize({LIST_WIDTH + 6.f, LIST_HEIGHT + 6.f});
        m_mainLayer->addChildAtPosition(bg, Anchor::Center, {0.f, -14.f});
        m_list = ScrollLayer::create({LIST_WIDTH, LIST_HEIGHT});
        m_list->setID("version-rows"_spr);
        m_list->m_contentLayer->setLayout(ScrollLayer::createDefaultListLayout(2.f));
        m_mainLayer->addChildAtPosition(m_list, Anchor::Center, {0.f, -14.f});
        this->rebuild();
        this->schedule(schedule_selector(VersionsPopup::rebuildIfOnTop));
        return true;
    }

    static std::string reason(storage::Version const& v) {
        return versionReason(v.why);
    }

    static std::string info(storage::Version const& v) {
        return text::format(Msg::VersionInfo, v.sps, text::size(v.bytes));
    }

    CCNode* row(storage::Version const& v, size_t i) {
        auto node = CCNode::create();
        node->setContentSize({LIST_WIDTH, ROW_HEIGHT});
        bool confirming = m_confirming == v.dir;
        // A named one has its date under the name, without the reason.
        bool named = !v.name.empty();
        auto title = named ? v.name : fmt::format("{}, {}", text::date(v.time), reason(v));
        auto label = text::label(confirming ? str(Msg::ConfirmDelete) : title);
        label->setAnchorPoint({0.f, 0.5f});
        label->limitLabelWidth(LIST_WIDTH - 120.f, 0.42f, 0.1f);
        if (confirming) label->setColor(CONFIRM_COLOR);
        node->addChildAtPosition(label, Anchor::Left, {10.f, 6.f}, false);
        auto under = named ? fmt::format("{}, {}", text::date(v.time), info(v)) : info(v);
        auto note = text::label(v.fits ? under : fmt::format("{}, {}", under, str(v.movable ? Msg::VersionMovable : Msg::VersionDeleteOnly)));
        note->setAnchorPoint({0.f, 0.5f});
        note->limitLabelWidth(LIST_WIDTH - 120.f, 0.32f, 0.1f);
        note->setColor(v.fits ? NOTE_COLOR : NEAR_COLOR);
        node->addChildAtPosition(note, Anchor::Left, {10.f, -8.f}, false);

        auto menu = CCMenu::create();
        menu->setContentSize({110.f, ROW_HEIGHT});
        menu->ignoreAnchorPointForPosition(false);
        menu->setAnchorPoint({1.f, 0.5f});
        menu->setLayout(RowLayout::create()->setGap(6.f)->setAxisAlignment(AxisAlignment::End));
        if (v.fits) {
            auto open = textButton(str(Msg::Open), [this, v](auto) { this->onOpen(v); }, 0.6f);
            open->setID(fmt::format("{}/open-version-{}", Mod::get()->getID(), i));
            menu->addChild(open);
        }
        else if (v.movable) {
            // Only once the level changed: SPs of the open version need no moving.
            auto move = textButton(str(Msg::MoveOver), [this, v](auto) { this->onOpen(v); }, 0.6f);
            move->setID(fmt::format("{}/move-version-{}", Mod::get()->getID(), i));
            menu->addChild(move);
        }
        auto rename = renameButton([this, v](auto) { this->onRename(v); });
        rename->setID(fmt::format("{}/rename-version-{}", Mod::get()->getID(), i));
        menu->addChild(rename);
        auto remove = CCMenuItemExt::createSpriteExtraWithFrameName("GJ_trashBtn_001.png", 0.55f, [this, v](auto) {
            this->onDelete(v);
        });
        remove->setID(fmt::format("{}/delete-version-{}", Mod::get()->getID(), i));
        menu->addChild(remove);
        menu->updateLayout();
        node->addChildAtPosition(menu, Anchor::Right, {-6.f, 0.f}, false);
        return node;
    }

    void rebuild() {
        auto versions = storage::versions();
        uintmax_t total = 0;
        for (auto const& v : versions) total += v.bytes;
        m_total->setString(text::format(Msg::VersionsTotal, versions.size(), text::size(total)).c_str());
        m_total->limitLabelWidth(LIST_WIDTH, 0.45f, 0.1f);

        auto content = m_list->m_contentLayer;
        float down = m_built ? scrolledDown(m_list) : 0.f;
        content->removeAllChildren();
        for (size_t i = 0; i < versions.size(); i++) content->addChild(this->row(versions[i], i));
        if (versions.empty()) {
            auto hint = text::label(str(Msg::VersionsEmpty));
            hint->limitLabelWidth(LIST_WIDTH - 20.f, 0.4f, 0.1f);
            auto holder = CCNode::create();
            holder->setContentSize({LIST_WIDTH, ROW_HEIGHT});
            holder->addChildAtPosition(hint, Anchor::Center, {}, false);
            content->addChild(holder);
        }
        float height = std::max(LIST_HEIGHT, (ROW_HEIGHT + 2.f) * content->getChildrenCount());
        content->setContentSize({LIST_WIDTH, height});
        content->updateLayout();
        scrollBack(m_list, down);
        m_built = true;
        handleTouchPriority(this);
    }

    void onOpen(storage::Version const& v) {
        m_confirming.clear();
        auto pack = transfer::openVersion(v);
        if (pack.isErr()) return core::notify(NotificationIcon::Warning, pack.unwrapErr());
        if (pack.unwrap().sameAsLevel) return core::notify(NotificationIcon::Info, str(Msg::VersionHere));
        Ref<VersionsPopup> self = this;
        bool named = !v.name.empty();
        auto title = named ? v.name : text::format(Msg::VersionTitle, text::date(v.time));
        auto message = named ? fmt::format("{}, {}, {}", text::date(v.time), reason(v), info(v))
            : fmt::format("{}, {}", text::capitalized(reason(v)), info(v));
        auto color = NOTE_COLOR;
        if (auto const& p = pack.unwrap(); p.movedOver) {
            message = text::format(Msg::VersionMovedOver, p.items.size());
            if (!p.notMoved.empty()) {
                message += ", " + text::format(Msg::NotMoved, p.notMoved.size(), text::percents(p.notMoved));
                color = NEAR_COLOR;
            }
        }
        auto popup = ImportPopup::create(std::move(pack).unwrap(), title, message, color, [self] {
                // Replacing may have made a version.
                self->refresh();
                if (self->m_changed) self->m_changed();
            });
        if (popup) popup->show();
    }

    void onRename(storage::Version const& v) {
        this->stopActionByTag(1);
        m_confirming.clear();
        this->refresh();
        Ref<VersionsPopup> self = this;
        auto popup = RenamePopup::create(str(Msg::RenameVersion), v.name, [self, v](std::string name) {
            if (!storage::renameVersion(v, name)) core::notify(NotificationIcon::Warning, str(Msg::VersionNotRenamed));
            self->refresh();
        });
        if (popup) popup->show();
    }

    void onDelete(storage::Version const& v) {
        if (m_confirming != v.dir) {
            m_confirming = v.dir;
            this->refresh();
            confirmFor(this, [this] {
                m_confirming.clear();
                this->refresh();
            });
            return;
        }
        this->stopActionByTag(1);
        m_confirming.clear();
        bool removed = storage::removeVersion(v);
        core::notify(removed ? NotificationIcon::Success : NotificationIcon::Warning,
            str(removed ? Msg::VersionDeleted : Msg::VersionNotDeleted));
        this->refresh();
    }

public:
    geode::Label* titleLabel() { return m_title; }
    using Popup::setTitle;

    static VersionsPopup* create(geode::Function<void()> changed) {
        auto ret = new VersionsPopup();
        if (ret->init(std::move(changed))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

std::string seconds(double value) {
    return text::format(Msg::AutoPartSeconds, value);
}

// A green round button's sprite with "+" or "-" on it (the auto part's length).
CircleButtonSprite* signSprite(char const* sign) {
    auto label = CCLabelBMFont::create(sign, "bigFont.fnt");
    auto spr = CircleButtonSprite::create(label, CircleBaseColor::Green, CircleBaseSize::Small);
    // The font has "+" and "-" low in its line, and the button centres the line: the sign itself in the middle (a
    // letter of a label is a sprite at its own centre). The letter carries its shadow, down and to the right: its white
    // is up and to the left of its middle, by half the shadow (on screenshots, 0.6 of the button's units each way).
    constexpr float HALF_SHADOW = 0.6f;
    auto glyphs = label->getChildren();
    if (auto glyph = glyphs && glyphs->count() ? typeinfo_cast<CCSprite*>(glyphs->objectAtIndex(0)) : nullptr) {
        auto mid = label->getContentSize() / 2;
        auto at = glyph->getPosition();
        spr->setTopOffset(ccp(mid.width - at.x, mid.height - at.y) * label->getScale() + ccp(HALF_SHADOW, -HALF_SHADOW));
    }
    return spr;
}

// A slider in a row of a scrolling list: only where the list shows it (a row scrolled out of sight is still there,
// under the buttons past the list's edge).
class RowSlider : public SliderNode {
    Ref<CCNode> m_area;

public:
    static RowSlider* create(CCNode* area, SliderCallback callback) {
        auto ret = new RowSlider();
        ret->m_area = area;
        if (ret->initStandard(std::move(callback), false)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (m_area) {
            auto at = m_area->convertToNodeSpace(touch->getLocation());
            if (!CCRect{0.f, 0.f, m_area->getContentWidth(), m_area->getContentHeight()}.containsPoint(at)) return false;
        }
        return SliderNode::ccTouchBegan(touch, event);
    }
};

// The auto part's length (its setting) from the SP list: a slider and -/+ in steps of 0.1 s, saved at once.
class AutoPartPopup : public Popup {
protected:
    static constexpr float WIDTH = 300.f, HEIGHT = 190.f;
    static constexpr double STEP = 0.1;

    CCLabelBMFont* m_value = nullptr;
    SliderNode* m_slider = nullptr;
    geode::Function<void()> m_changed;

    bool init(geode::Function<void()> changed) {
        if (!Popup::init(WIDTH, HEIGHT)) return false;
        m_changed = std::move(changed);
        setGoldTitle(this, str(Msg::AutoPartTitle));
        auto [lo, hi] = core::autoPartRange();
        double now = core::autoPartSeconds();

        m_value = text::label(seconds(now));
        m_value->setScale(0.9f);
        m_value->setID("auto-part-value"_spr);
        m_mainLayer->addChildAtPosition(m_value, Anchor::Center, {0.f, 36.f});

        m_slider = SliderNode::create([this](SliderNode*, float value) { this->set(value); });
        m_slider->setMin(static_cast<float>(lo));
        m_slider->setMax(static_cast<float>(hi));
        m_slider->setSnapStep(static_cast<float>(STEP));
        m_slider->setValue(static_cast<float>(now));
        m_slider->setID("auto-part-slider"_spr);
        m_mainLayer->addChildAtPosition(m_slider, Anchor::Center, {0.f, 4.f});
        float half = m_slider->getContentWidth() / 2;

        auto stepButton = [this](char const* sign, int dir) {
            auto spr = signSprite(sign);
            spr->setScale(0.7f);
            return CCMenuItemExt::createSpriteExtra(spr, [this, dir](auto) { this->set(core::autoPartSeconds() + dir * STEP); });
        };
        auto minus = stepButton("-", -1);
        auto plus = stepButton("+", 1);
        minus->setID("auto-part-minus"_spr);
        plus->setID("auto-part-plus"_spr);
        m_buttonMenu->addChildAtPosition(minus, Anchor::Center, {-half - 24.f, 4.f});
        m_buttonMenu->addChildAtPosition(plus, Anchor::Center, {half + 24.f, 4.f});

        for (auto [value, x] : {std::pair{lo, -half}, std::pair{hi, half}}) {
            auto end = text::label(seconds(value));
            end->setScale(0.35f);
            end->setColor(NOTE_COLOR);
            m_mainLayer->addChildAtPosition(end, Anchor::Center, {x, -14.f});
        }

        auto note = text::label(str(Msg::AutoPartNote));
        note->setAlignment(kCCTextAlignmentCenter);
        note->limitLabelWidth(WIDTH - 40.f, 0.4f, 0.1f);
        note->setColor(NOTE_COLOR);
        m_mainLayer->addChildAtPosition(note, Anchor::Bottom, {0.f, 34.f});
        return true;
    }

    // Rounded to the step, within the setting's limits.
    void set(double value) {
        auto [lo, hi] = core::autoPartRange();
        value = std::clamp(std::round(value / STEP) * STEP, lo, hi);
        core::setAutoPartSeconds(value);
        m_value->setString(seconds(value).c_str());
        if (std::abs(m_slider->getValue() - value) > 1e-4) m_slider->setValue(static_cast<float>(value));
        if (m_changed) m_changed();
    }

public:
    geode::Label* titleLabel() { return m_title; }
    using Popup::setTitle;

    static AutoPartPopup* create(geode::Function<void()> changed) {
        auto ret = new AutoPartPopup();
        if (ret->init(std::move(changed))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// A button that can't be pressed now looks it.
void setActive(CCMenuItemSpriteExtra* btn, bool active) {
    btn->setEnabled(active);
    if (auto spr = typeinfo_cast<CCSprite*>(btn->getNormalImage())) {
        spr->setCascadeColorEnabled(true);
        spr->setColor(active ? ccColor3B{255, 255, 255} : ccColor3B{110, 110, 110});
    }
}

// Repeating a part of the level (core::LoopSetup), from the SP list: where it starts and ends, how many passes, how
// they count. Start turns it on and restarts from the part's start, as Play in the list does; Turn off turns it off.
class LoopPopup : public Popup {
protected:
    static constexpr float WIDTH = 360.f, HEIGHT = 290.f;
    static constexpr float NAME_X = -WIDTH / 2 + 22.f;  // the rows' names
    static constexpr float PICK_X = 30.f;               // the middle of what's picked in a row: one column
    static constexpr float ARROW_AT = 92.f;             // its arrows, from there
    static constexpr float FIELD_WIDTH = 70.f;          // the end's percent and the passes, one above the other
    static constexpr float SECOND_X = 20.f;             // the second column of checkboxes
    static constexpr float FROM_Y = 88.f, TO_Y = 54.f, TO_NOTE_Y = 36.f, COUNT_Y = 10.f;
    static constexpr float CHECK_Y = -22.f, IN_ROW_Y = -50.f, HINT_Y = -80.f;
    static constexpr ccColor3B ON_COLOR = {130, 255, 130};

    PauseLayer* m_pause = nullptr;
    geode::Function<void()> m_started;  // before the restart from the part's start: the SP list goes
    geode::Function<void()> m_changed;  // turned off
    core::LoopSetup m_setup;
    CCLabelBMFont* m_from = nullptr;
    TextInput* m_percent = nullptr;
    CCLabelBMFont* m_toNote = nullptr;
    TextInput* m_count = nullptr;
    CCLabelBMFont* m_endlessSign = nullptr;
    CCMenuItemSpriteExtra* m_minus = nullptr;
    CCMenuItemSpriteExtra* m_plus = nullptr;
    CCLabelBMFont* m_hint = nullptr;
    CCMenuItemSpriteExtra* m_start = nullptr;
    CCMenuItemSpriteExtra* m_stop = nullptr;

    bool init(PauseLayer* pause, geode::Function<void()> started, geode::Function<void()> changed) {
        if (!Popup::init(WIDTH, HEIGHT)) return false;
        m_pause = pause;
        m_started = std::move(started);
        m_changed = std::move(changed);
        m_setup = core::loopSetup();
        setGoldTitle(this, str(Msg::LoopTitle));

        for (auto [msg, y] : {std::pair{Msg::LoopFrom, FROM_Y}, std::pair{Msg::LoopTo, TO_Y}, std::pair{Msg::LoopCount, COUNT_Y}}) {
            auto name = text::label(str(msg) + ":");
            name->setScale(0.55f);
            name->setAnchorPoint({0.f, 0.5f});
            m_mainLayer->addChildAtPosition(name, Anchor::Center, {NAME_X, y});
        }

        // From: the level start or an SP.
        m_from = text::label("");
        m_from->setID("loop-from"_spr);
        m_mainLayer->addChildAtPosition(m_from, Anchor::Center, {PICK_X, FROM_Y});
        this->arrows(FROM_Y, "loop-from", [this](int dir) { this->stepFrom(dir); });

        // To: a percent, typed or one of the SPs' past the start (the arrows), 100: the level's end.
        m_percent = TextInput::create(FIELD_WIDTH, "0");
        m_percent->setFilter("0123456789.,");
        m_percent->setMaxCharCount(5);
        m_percent->setCallback([this](std::string const& typed) { this->typedPercent(typed); });
        m_percent->setID("loop-to-percent"_spr);
        m_mainLayer->addChildAtPosition(m_percent, Anchor::Center, {PICK_X, TO_Y});
        // Beside the field, out of the column.
        auto sign = CCLabelBMFont::create("%", "bigFont.fnt");
        sign->setScale(0.55f);
        m_mainLayer->addChildAtPosition(sign, Anchor::Center, {PICK_X + FIELD_WIDTH / 2 + 13.f, TO_Y});
        this->arrows(TO_Y, "loop-to", [this](int dir) { this->stepTo(dir); });
        m_toNote = text::label("");
        m_toNote->setColor(NOTE_COLOR);
        m_toNote->setID("loop-to-note"_spr);
        m_mainLayer->addChildAtPosition(m_toNote, Anchor::Center, {PICK_X, TO_NOTE_Y});

        // Passes: typed, or -/+; endless: "∞" in their place.
        m_count = TextInput::create(FIELD_WIDTH, "0");
        m_count->setCommonFilter(CommonFilter::Uint);
        m_count->setMaxCharCount(3);
        m_count->setCallback([this](std::string const& typed) { this->typedCount(typed); });
        m_count->setID("loop-count"_spr);
        m_mainLayer->addChildAtPosition(m_count, Anchor::Center, {PICK_X, COUNT_Y});
        m_endlessSign = text::label("∞");
        m_endlessSign->setScale(0.7f);
        m_endlessSign->setID("loop-endless-sign"_spr);
        m_mainLayer->addChildAtPosition(m_endlessSign, Anchor::Center, {PICK_X, COUNT_Y});
        auto stepButton = [this](char const* sign, int dir) {
            auto spr = signSprite(sign);
            spr->setScale(0.6f);
            return CCMenuItemExt::createSpriteExtra(spr, [this, dir](auto) { this->setCount(m_setup.count + dir); });
        };
        m_minus = stepButton("-", -1);
        m_plus = stepButton("+", 1);
        m_minus->setID("loop-count-minus"_spr);
        m_plus->setID("loop-count-plus"_spr);
        m_buttonMenu->addChildAtPosition(m_minus, Anchor::Center, {PICK_X - FIELD_WIDTH / 2 - 22.f, COUNT_Y});
        m_buttonMenu->addChildAtPosition(m_plus, Anchor::Center, {PICK_X + FIELD_WIDTH / 2 + 22.f, COUNT_Y});

        this->checkbox(Msg::LoopEndless, "", "loop-endless", m_setup.endless, {NAME_X + 8.f, CHECK_Y}, [this](bool on) {
            m_setup.endless = on;
        });
        this->checkbox(Msg::LoopNotices, "", "loop-notices", m_setup.notices, {SECOND_X, CHECK_Y}, [this](bool on) {
            m_setup.notices = on;
        });
        this->checkbox(Msg::LoopInRow, str(Msg::LoopInRowNote), "loop-in-row", m_setup.inRow, {NAME_X + 8.f, IN_ROW_Y},
            [this](bool on) { m_setup.inRow = on; });

        m_hint = text::label("");
        m_hint->setID("loop-hint"_spr);
        m_mainLayer->addChildAtPosition(m_hint, Anchor::Center, {0.f, HINT_Y});

        m_start = textButton(str(Msg::LoopStart), [this](auto) { this->onStart(); }, 0.8f);
        m_stop = textButton(str(Msg::LoopStop), [this](auto) { this->onStop(); }, 0.8f, "GJ_button_06.png");
        m_start->setID("loop-start"_spr);
        m_stop->setID("loop-stop"_spr);
        m_buttonMenu->addChildAtPosition(m_start, Anchor::Bottom, {-70.f, 26.f});
        m_buttonMenu->addChildAtPosition(m_stop, Anchor::Bottom, {70.f, 26.f});

        this->showPercent();
        m_count->setString(std::to_string(m_setup.count));
        this->update();
        return true;
    }

    void arrows(float y, char const* id, geode::Function<void(int)> step) {
        auto shared = std::make_shared<geode::Function<void(int)>>(std::move(step));
        for (int dir : {-1, 1}) {
            auto spr = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
            spr->setScale(0.45f);
            spr->setFlipX(dir > 0);
            auto btn = CCMenuItemExt::createSpriteExtra(spr, [shared, dir](auto) { (*shared)(dir); });
            btn->setID(fmt::format("{}/{}-{}", Mod::get()->getID(), id, dir < 0 ? "back" : "on"));
            m_buttonMenu->addChildAtPosition(btn, Anchor::Center, {PICK_X + dir * ARROW_AT, y});
        }
    }

    // A checkbox with its caption, and a note after it.
    void checkbox(Msg caption, std::string const& note, char const* id, bool on, CCPoint at, geode::Function<void(bool)> set) {
        auto toggler = CCMenuItemExt::createTogglerWithStandardSprites(0.6f,
            [this, set = std::move(set)](CCMenuItemToggler* t) mutable {
                // Before it switches.
                set(!t->isToggled());
                this->update();
            });
        toggler->toggle(on);
        toggler->setID(fmt::format("{}/{}", Mod::get()->getID(), id));
        m_buttonMenu->addChildAtPosition(toggler, Anchor::Center, at);
        auto label = text::label(str(caption));
        label->setScale(0.45f);
        label->setAnchorPoint({0.f, 0.5f});
        m_mainLayer->addChildAtPosition(label, Anchor::Center, {at.x + 16.f, at.y});
        if (note.empty()) return;
        auto noted = text::label(note);
        noted->setScale(0.35f);
        noted->setAnchorPoint({0.f, 0.5f});
        noted->setColor(NOTE_COLOR);
        m_mainLayer->addChildAtPosition(noted, Anchor::Center, {at.x + 16.f + label->getScaledContentWidth() + 8.f, at.y});
    }

    // "SP 3 (20.0%)" or "3. Name (20.0%)"; "SP 3" or "3. Name".
    static std::string spCaption(core::SP const& sp, bool percent) {
        auto const& sps = core::sps();
        auto it = std::find(sps.begin(), sps.end(), sp);
        size_t number = it == sps.end() ? 0 : static_cast<size_t>(it - sps.begin()) + 1;
        if (percent) return caption(sp->name, number, sp->percent);
        return sp->name.empty() ? fmt::format("SP {}", number) : fmt::format("{}. {}", number, sp->name);
    }

    bool endPast() const {
        return core::loopEndPast(m_setup);
    }

    // The level start, then the SPs: round from either end.
    void stepFrom(int dir) {
        std::vector<core::SP> choices{nullptr};
        for (auto const& sp : core::sps()) choices.push_back(sp);
        int n = static_cast<int>(choices.size());
        auto at = std::find(choices.begin(), choices.end(), m_setup.from);
        int i = at == choices.end() ? 0 : static_cast<int>(at - choices.begin());
        m_setup.from = choices[(i + dir + n) % n];
        // The end isn't past the new start: the next SP's (or the level's end).
        if (!endPast()) this->setTo(this->stops().front());
        this->update();
    }

    struct Stop {
        core::SP sp;
        float percent = 100.f;
    };

    // Where the arrows take the end: the SPs past the start, the level's end.
    std::vector<Stop> stops() const {
        std::vector<Stop> out;
        // The SPs far enough past the start for a part.
        for (auto const& sp : core::sps()) {
            auto setup = m_setup;
            setup.to = sp;
            if (core::loopEndPast(setup)) out.push_back({sp, sp->percent});
        }
        out.push_back({});
        return out;
    }

    // To the next stop that way, round from either end; from a percent typed, the nearest one that way.
    void stepTo(int dir) {
        auto list = this->stops();
        int n = static_cast<int>(list.size());
        int i = -1;
        for (int k = 0; k < n; k++) {
            bool here = m_setup.to ? list[k].sp == m_setup.to : !list[k].sp && m_setup.toPercent >= 100.f;
            if (here) i = (k + dir + n) % n;
        }
        if (i < 0) {
            float p = m_setup.toPercent;
            if (dir > 0) {
                i = 0;
                for (int k = 0; k < n; k++) {
                    if (list[k].percent > p) {
                        i = k;
                        break;
                    }
                }
            }
            else {
                i = n - 1;
                for (int k = n - 1; k >= 0; k--) {
                    if (list[k].percent < p) {
                        i = k;
                        break;
                    }
                }
            }
        }
        this->setTo(list[i]);
        this->update();
    }

    void setTo(Stop const& stop) {
        m_setup.to = stop.sp;
        m_setup.toPercent = stop.percent;
        this->showPercent();
    }

    void showPercent() {
        m_percent->setString(fmt::format("{:.1f}", core::loopToPercent(m_setup)));
    }

    // Its own percent, to a tenth (not one of the stops even if it's the same).
    void typedPercent(std::string const& typed) {
        // One dot and one digit after it, at most 100: the field shows what is used. A comma is a dot (the decimal
        // sign in Russian).
        std::string clean;
        size_t dot = std::string::npos;
        for (char c : typed) {
            if (c == ',') c = '.';
            if (c == '.') {
                if (dot != std::string::npos) continue;
                dot = clean.size();
            }
            else if (dot != std::string::npos && clean.size() > dot + 1) continue;
            clean += c;
        }
        float value = utils::numFromString<float>(clean).unwrapOr(0.f);
        if (value > 100.f) clean = "100";
        if (clean != typed) m_percent->setString(clean);
        m_setup.to = nullptr;
        m_setup.toPercent = std::clamp(std::round(value * 10.f) / 10.f, 0.f, 100.f);
        this->update();
    }

    void typedCount(std::string const& typed) {
        m_setup.count = std::clamp(utils::numFromString<int>(typed).unwrapOr(0), 0, core::MAX_LOOP_COUNT);
        this->update();
    }

    void setCount(int count) {
        m_setup.count = std::clamp(count, 0, core::MAX_LOOP_COUNT);
        m_count->setString(std::to_string(m_setup.count));
        this->update();
    }

    void update() {
        m_from->setString(m_setup.from ? spCaption(m_setup.from, true).c_str() : core::label(nullptr).c_str());
        m_from->setFntFile(text::fontFor(m_from->getString()));
        m_from->limitLabelWidth(2 * ARROW_AT - 30.f, 0.5f, 0.1f);

        std::string note = m_setup.to ? spCaption(m_setup.to, false)
            : str(m_setup.toPercent >= 100.f ? Msg::LoopToLevelEnd : Msg::LoopToOwn);
        m_toNote->setString(note.c_str());
        m_toNote->setFntFile(text::fontFor(note));
        m_toNote->limitLabelWidth(2 * ARROW_AT, 0.35f, 0.1f);

        bool endless = m_setup.endless;
        m_count->setVisible(!endless);
        m_endlessSign->setVisible(endless);
        setActive(m_minus, !endless && m_setup.count > 0);
        setActive(m_plus, !endless && m_setup.count < core::MAX_LOOP_COUNT);

        auto problem = core::loopProblem(m_setup);
        auto state = core::loopState();
        std::string hint;
        auto color = WARNING_COLOR;
        if (problem == core::LoopProblem::EndNotPast) hint = str(Msg::LoopEndNotPast);
        else if (problem == core::LoopProblem::NoCount) hint = str(Msg::LoopNoCount);
        else if (state.on) {
            // What's on: the part set up last, which may differ from what's picked here now.
            auto on = core::loopSetup();
            int done = on.inRow ? state.streak : state.passes;
            hint = text::format(Msg::LoopOnNow, on.endless ? std::to_string(done) : fmt::format("{}/{}", done, on.count));
            color = ON_COLOR;
        }
        m_hint->setString(hint.c_str());
        m_hint->setFntFile(text::fontFor(hint));
        m_hint->setColor(color);
        m_hint->limitLabelWidth(WIDTH - 30.f, 0.42f, 0.1f);
        // In practice mode Start says why not.
        setActive(m_start, problem == core::LoopProblem::None || problem == core::LoopProblem::Practice);
        setActive(m_stop, state.on);
    }

    void onStart() {
        if (!core::startLoop(m_setup)) return this->update();
        auto pause = m_pause;
        auto from = m_setup.from;
        core::playFrom(from);
        core::notifyLoopOn();
        if (m_started) m_started();
        this->onClose(nullptr);
        // Restarting resumes the game; the restart goes to the part's start.
        if (pause) pause->onRestart(nullptr);
    }

    void onStop() {
        core::stopLoop();
        this->update();
        if (m_changed) m_changed();
    }

public:
    geode::Label* titleLabel() { return m_title; }
    using Popup::setTitle;

    static LoopPopup* create(PauseLayer* pause, geode::Function<void()> started, geode::Function<void()> changed) {
        auto ret = new LoopPopup();
        if (ret->init(pause, std::move(started), std::move(changed))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class SPListPopup : public Popup {
protected:
    static constexpr float WIDTH = 460.f, HEIGHT = 290.f;
    static constexpr float LIST_WIDTH = 420.f, LIST_HEIGHT = 180.f, ROW_HEIGHT = 32.f;
    static constexpr float BUTTONS_WIDTH = 110.f;
    static constexpr ccColor3B LOOP_OFF_COLOR = {110, 110, 110};  // the repeat button while no part repeats
    // An SP's own length in its row (each SP's row on a frame of its own), left of its buttons: "-", a slider, "+", a
    // little below their line, and the length above the slider.
    static constexpr float CONTROL_WIDTH = 106.f, SLIDER_WIDTH = 60.f;
    // "-" and "+" from the slider's middle, clear of its thumb at either end.
    static constexpr float SIGN_AT = SLIDER_WIDTH / 2 + 15.f;
    static constexpr float TIME_Y = 8.f, SLIDER_Y = -4.5f;
    // A length asked for, which the SP's next start takes on.
    static constexpr ccColor3B WAITS_COLOR = {255, 210, 90};

    PauseLayer* m_pause = nullptr;
    ScrollLayer* m_list = nullptr;
    CCLabelBMFont* m_autoPart = nullptr;  // the auto part's length, by its button
    CCPoint m_clockAt;                    // its button's
    float m_buttonSize = 28.f;
    CCMenuItemSpriteExtra* m_loopButton = nullptr;  // repeating a part: left of the length
    CCLabelBMFont* m_loopPart = nullptr;            // the part repeated now, left of its button
    core::SP m_confirming;  // delete pressed once on this SP
    bool m_stale = false;   // to rebuild once on top
    bool m_built = false;   // rebuilt since: kept scrolled where it was

public:
    void refresh() {
        m_stale = true;
        this->rebuildIfOnTop(0.f);
    }

protected:
    void rebuildIfOnTop(float) {
        if (!m_stale || !onTop(this)) return;
        m_stale = false;
        this->rebuild();
    }

    bool init(PauseLayer* pause) {
        if (!Popup::init(WIDTH, HEIGHT)) return false;
        m_pause = pause;
        setGoldTitle(this, str(Msg::ListTitle));

        auto bg = NineSlice::create("square02b_001.png", {0, 0, 80, 80});
        bg->setColor({0, 0, 0});
        bg->setOpacity(80);
        bg->setContentSize({LIST_WIDTH + 6.f, LIST_HEIGHT + 6.f});
        m_mainLayer->addChildAtPosition(bg, Anchor::Center, {0.f, 3.f});

        m_list = ScrollLayer::create({LIST_WIDTH, LIST_HEIGHT});
        m_list->setID("sp-rows"_spr);
        m_list->m_contentLayer->setLayout(ScrollLayer::createDefaultListLayout(2.f));
        m_mainLayer->addChildAtPosition(m_list, Anchor::Center, {0.f, 3.f});

        // The auto part's length: a clock above the rows' right column (their play and delete buttons), as big as
        // their play button, with the length by it.
        float size = 28.f;
        if (auto play = CCSprite::createWithSpriteFrameName("GJ_playBtn2_001.png")) size = play->getContentHeight() * 0.32f;
        auto clock = CircleButtonSprite::createWithSpriteFrameName("GJ_timeIcon_001.png", 0.95f, CircleBaseColor::Green,
            CircleBaseSize::Medium);
        clock->setScale(size / clock->getContentHeight());
        auto clockBtn = CCMenuItemExt::createSpriteExtra(clock, [this](auto) { this->onAutoPart(); });
        clockBtn->setID("auto-part-button"_spr);
        CCPoint at = {LIST_WIDTH / 2 - 6.f - size / 2, 3.f + LIST_HEIGHT / 2 + 5.f + size / 2};
        m_buttonMenu->addChildAtPosition(clockBtn, Anchor::Center, at);
        m_autoPart = text::label(seconds(core::autoPartSeconds()));
        m_autoPart->setScale(0.5f);
        m_autoPart->setAnchorPoint({1.f, 0.5f});
        m_autoPart->setID("auto-part-label"_spr);
        m_mainLayer->addChildAtPosition(m_autoPart, Anchor::Center, {at.x - size / 2 - 5.f, at.y});
        m_clockAt = at;
        m_buttonSize = size;

        // Repeating a part, left of the length: the game's round green button with its arrows going round, as big.
        auto loop = CCSprite::createWithSpriteFrameName("GJ_updateBtn_001.png");
        loop->setScale(size / loop->getContentHeight());
        m_loopButton = CCMenuItemExt::createSpriteExtra(loop, [this](auto) { this->onLoop(); });
        m_loopButton->setID("loop-button"_spr);
        m_buttonMenu->addChildAtPosition(m_loopButton, Anchor::Center, at);
        m_loopPart = text::label("");
        m_loopPart->setAnchorPoint({1.f, 0.5f});
        m_loopPart->setColor({130, 255, 130});
        m_loopPart->setID("loop-part-label"_spr);
        m_mainLayer->addChildAtPosition(m_loopPart, Anchor::Center, at);
        this->showLoop();

        auto exportBtn = textButton(str(Msg::Export), [this](auto) { this->onExport(); });
        auto importBtn = textButton(str(Msg::Import), [this](auto) { this->onImport(); });
        auto versionsBtn = textButton(str(Msg::Versions), [this](auto) { this->onVersions(); });
        auto deleteBtn = textButton(str(Msg::Delete), [this](auto) { this->onDeleteSome(); }, 1.f, "GJ_button_06.png");
        exportBtn->setID("export-button"_spr);
        importBtn->setID("import-button"_spr);
        versionsBtn->setID("versions-button"_spr);
        deleteBtn->setID("delete-button"_spr);
        auto buttons = CCMenu::create();
        buttons->setContentSize({WIDTH - 30.f, 40.f});
        buttons->setLayout(RowLayout::create()->setGap(8.f)->setAutoScale(true));
        for (auto btn : {exportBtn, importBtn, versionsBtn, deleteBtn}) buttons->addChild(btn);
        buttons->updateLayout();
        m_mainLayer->addChildAtPosition(buttons, Anchor::Bottom, {0.f, 28.f});
        this->rebuild();
        this->schedule(schedule_selector(SPListPopup::rebuildIfOnTop));
        return true;
    }

    void onVersions() {
        if (!storage::level()) return core::notify(NotificationIcon::Warning, str(storage::offMsg()));
        Ref<SPListPopup> self = this;
        if (auto popup = VersionsPopup::create([self] { self->refresh(); })) popup->show();
    }

    void onAutoPart() {
        Ref<SPListPopup> self = this;
        if (auto popup = AutoPartPopup::create([self] {
                self->m_autoPart->setString(seconds(core::autoPartSeconds()).c_str());
                self->showLoop();
            })) {
            popup->show();
        }
    }

    // The repeat button left of the length (as long as it is), and the part repeated now left of it.
    void showLoop() {
        float x = m_clockAt.x - m_buttonSize / 2 - 5.f - m_autoPart->getScaledContentWidth() - 8.f - m_buttonSize / 2;
        m_loopButton->updateAnchoredPosition(Anchor::Center, {x, m_clockAt.y});
        auto state = core::loopState();
        std::string part;
        if (state.on) {
            auto on = core::loopSetup();
            part = text::format(Msg::LoopPart, core::loopFromPercent(on), core::loopToPercent(on));
        }
        // Green while a part repeats, dimmed while none does (it opens the popup all the same).
        if (auto spr = typeinfo_cast<CCSprite*>(m_loopButton->getNormalImage())) {
            spr->setColor(state.on ? ccColor3B{255, 255, 255} : LOOP_OFF_COLOR);
        }
        m_loopPart->setString(part.c_str());
        m_loopPart->setFntFile(text::fontFor(part));
        m_loopPart->setScale(0.45f);
        m_loopPart->updateAnchoredPosition(Anchor::Center, {x - m_buttonSize / 2 - 5.f, m_clockAt.y});
    }

    void onLoop() {
        Ref<SPListPopup> self = this;
        auto popup = LoopPopup::create(m_pause, [self] { self->onClose(nullptr); }, [self] { self->showLoop(); });
        if (popup) popup->show();
    }

    void onExport() {
        if (core::sps().empty()) return core::notify(NotificationIcon::Warning, str(Msg::NoSPs));
        if (!storage::level()) return core::notify(NotificationIcon::Warning, str(storage::offMsg()));
        if (auto popup = ExportPopup::create()) popup->show();
    }

    // Several at once: picked in a list of their own.
    void onDeleteSome() {
        if (core::sps().empty()) return core::notify(NotificationIcon::Warning, str(Msg::NoSPs));
        if (!storage::level()) return core::notify(NotificationIcon::Warning, str(storage::offMsg()));
        this->stopActionByTag(1);
        m_confirming = nullptr;
        this->refresh();
        Ref<SPListPopup> self = this;
        if (auto popup = DeletePopup::create([self] { self->refresh(); })) popup->show();
    }

    void onImport() {
        if (!storage::level()) return core::notify(NotificationIcon::Warning, str(storage::offMsg()));
        int session = core::session();
        Ref<SPListPopup> self = this;
        transfer::chooseFile(false, "", [self, session](std::optional<std::filesystem::path> path) {
            // Cancelled, or the level was left (or the game went on) meanwhile.
            auto pl = PlayLayer::get();
            if (!path || core::session() != session || !pl || !pl->m_isPaused) return;
            self->onFile(*path);
        });
    }

    void onFile(std::filesystem::path const& path) {
        auto pack = transfer::open(path);
        if (pack.isErr()) return core::notify(NotificationIcon::Warning, pack.unwrapErr());
        if (pack.unwrap().sameAsLevel) return core::notify(NotificationIcon::Info, str(Msg::AllAlreadyHere));
        Ref<SPListPopup> self = this;
        if (auto popup = ImportPopup::fromFile(std::move(pack).unwrap(), [self] { self->refresh(); })) popup->show();
    }

    CCNode* row(core::SP const& sp, int number) {
        auto node = CCNode::create();
        node->setContentSize({LIST_WIDTH, ROW_HEIGHT});
        // From a startpos of the level (not in the list), none.
        bool active = core::active() == sp && (sp || !core::onLevelStartPos());
        bool confirming = sp && m_confirming == sp;
        if (sp) {
            auto frame = NineSlice::create("square02b_001.png", {0, 0, 80, 80});
            frame->setColor({0, 0, 0});
            frame->setOpacity(70);
            frame->setScale(0.5f);
            frame->setContentSize({(LIST_WIDTH - 4.f) * 2.f, ROW_HEIGHT * 2.f});
            node->addChildAtPosition(frame, Anchor::Center, {}, false);
            frame->setZOrder(-1);
        }

        std::string shown;
        if (confirming) shown = str(Msg::ConfirmDelete);
        else if (!sp) shown = str(Msg::ListLevelStart);
        else shown = caption(sp->name, static_cast<size_t>(number), sp->percent);
        auto label = text::label(shown);
        label->setAnchorPoint({0.f, 0.5f});
        label->limitLabelWidth(LIST_WIDTH - 10.f - BUTTONS_WIDTH - 10.f, 0.5f, 0.1f);
        if (confirming) label->setColor({255, 90, 90});
        else if (active) label->setColor({120, 255, 120});
        node->addChildAtPosition(label, Anchor::Left, {10.f, 0.f}, false);

        auto menu = CCMenu::create();
        menu->setContentSize({BUTTONS_WIDTH, ROW_HEIGHT});
        menu->ignoreAnchorPointForPosition(false);
        menu->setAnchorPoint({1.f, 0.5f});
        menu->setLayout(RowLayout::create()->setGap(6.f)->setAxisAlignment(AxisAlignment::End));
        auto play = CCMenuItemExt::createSpriteExtraWithFrameName("GJ_playBtn2_001.png", 0.32f, [this, sp](auto) {
            this->onPlay(sp);
        });
        play->setID(fmt::format("{}/play-sp-{}", Mod::get()->getID(), number));
        menu->addChild(play);
        if (sp) {
            auto rename = renameButton([this, sp](auto) { this->onRename(sp); });
            auto remove = CCMenuItemExt::createSpriteExtraWithFrameName("GJ_trashBtn_001.png", 0.55f, [this, sp](auto) {
                this->onDelete(sp);
            });
            rename->setID(fmt::format("{}/rename-sp-{}", Mod::get()->getID(), number));
            remove->setID(fmt::format("{}/delete-sp-{}", Mod::get()->getID(), number));
            menu->addChild(rename);
            menu->addChild(remove);
        }
        menu->updateLayout();
        node->addChildAtPosition(menu, Anchor::Right, {-6.f, 0.f}, false);
        if (sp) {
            // Right by the buttons (they take less than their column, at its right).
            float left = BUTTONS_WIDTH;
            for (auto child : CCArrayExt<CCNode*>(menu->getChildren())) {
                left = std::min(left, child->getPositionX() - child->getScaledContentWidth() / 2);
            }
            float right = 6.f + BUTTONS_WIDTH - left + 8.f;  // from the row's right edge to the length's
            node->addChildAtPosition(this->lengthControl(sp, number), Anchor::Right, {-right - CONTROL_WIDTH / 2, 0.f}, false);
            label->limitLabelWidth(LIST_WIDTH - 10.f - right - CONTROL_WIDTH - 6.f, 0.5f, 0.1f);
        }
        return node;
    }

    // The SP's own auto part length (core::length): set with the slider or "-" and "+" by tenths of a second, within
    // its reserve. A length asked for, which its next start takes on, in another colour.
    CCNode* lengthControl(core::SP const& sp, int number) {
        auto node = CCNode::create();
        node->setContentSize({CONTROL_WIDTH, ROW_HEIGHT});
        node->setAnchorPoint({0.5f, 0.5f});
        node->setID(fmt::format("{}/length-sp-{}", Mod::get()->getID(), number));
        // The slider's middle: the "+" at the node's right edge.
        float mid = CONTROL_WIDTH / 2 - SIGN_AT - 7.f;
        auto len = core::length(sp);
        auto value = text::label(seconds(len.tenths / 10.0));
        value->setScale(0.38f);
        if (len.waits) value->setColor(WAITS_COLOR);
        node->addChildAtPosition(value, Anchor::Center, {mid, TIME_Y}, false);
        if (len.most <= core::MIN_LENGTH || len.held) return node;

        auto shown = [value, sp] {
            auto now = core::length(sp);
            value->setString(seconds(now.tenths / 10.0).c_str());
            value->setColor(now.waits ? WAITS_COLOR : ccColor3B{255, 255, 255});
        };
        auto slider = RowSlider::create(m_list, [sp, shown](SliderNode*, float v) {
            int tenths = static_cast<int>(std::lround(v * 10.f));
            if (tenths == core::length(sp).tenths) return;
            core::setLength(sp, tenths);
            shown();
        });
        slider->setContentSize({SLIDER_WIDTH * 2.f, 10.f});
        slider->setScale(0.5f);
        slider->setMin(core::MIN_LENGTH / 10.f);
        slider->setMax(len.most / 10.f);
        slider->setSnapStep(0.1f);
        slider->setValue(len.tenths / 10.f);
        slider->setID(fmt::format("{}/length-slider-{}", Mod::get()->getID(), number));
        node->addChildAtPosition(slider, Anchor::Center, {mid, SLIDER_Y}, false);

        auto menu = CCMenu::create();
        menu->setContentSize({CONTROL_WIDTH, ROW_HEIGHT});
        menu->ignoreAnchorPointForPosition(false);
        for (int dir : {-1, 1}) {
            auto spr = signSprite(dir < 0 ? "-" : "+");
            spr->setScale(0.42f);
            auto btn = CCMenuItemExt::createSpriteExtra(spr, [this, sp, dir](auto) {
                core::setLength(sp, core::length(sp).tenths + dir);
                this->refresh();
            });
            btn->setID(fmt::format("{}/length-{}-{}", Mod::get()->getID(), dir < 0 ? "minus" : "plus", number));
            menu->addChildAtPosition(btn, Anchor::Center, {mid + dir * SIGN_AT, SLIDER_Y}, false);
        }
        node->addChildAtPosition(menu, Anchor::Center, {}, false);
        return node;
    }

    void rebuild() {
        auto content = m_list->m_contentLayer;
        float down = m_built ? scrolledDown(m_list) : 0.f;
        content->removeAllChildren();
        content->addChild(this->row(nullptr, 0));
        auto const& sps = core::sps();
        for (size_t i = 0; i < sps.size(); i++) content->addChild(this->row(sps[i], static_cast<int>(i) + 1));
        if (sps.empty()) {
            auto keys = Mod::get()->getSettingValue<std::vector<Keybind>>("place-sp");
            auto hint = text::label(text::format(Msg::ListEmpty, keys.empty() ? std::string("?") : keys.front().toString()));
            hint->limitLabelWidth(LIST_WIDTH - 20.f, 0.45f, 0.1f);
            auto holder = CCNode::create();
            holder->setContentSize({LIST_WIDTH, ROW_HEIGHT});
            holder->addChildAtPosition(hint, Anchor::Center, {}, false);
            content->addChild(holder);
        }
        float height = std::max(LIST_HEIGHT, (ROW_HEIGHT + 2.f) * content->getChildrenCount());
        content->setContentSize({LIST_WIDTH, height});
        content->updateLayout();
        scrollBack(m_list, down);
        m_built = true;
        // A delete may have turned the repeating off.
        this->showLoop();
        handleTouchPriority(this);
    }

    void onPlay(core::SP const& sp) {
        core::playFrom(sp);
        auto pause = m_pause;
        this->onClose(nullptr);
        // Restarting resumes the game; the restart goes to the chosen SP.
        if (pause) pause->onRestart(nullptr);
    }

    void onRename(core::SP const& sp) {
        this->stopActionByTag(1);
        m_confirming = nullptr;
        this->refresh();
        Ref<SPListPopup> self = this;
        if (auto popup = RenamePopup::forSP(sp, [self] { self->refresh(); })) popup->show();
    }

    void onDelete(core::SP const& sp) {
        if (m_confirming != sp) {
            m_confirming = sp;
            this->refresh();
            confirmFor(this, [this] {
                m_confirming = nullptr;
                this->refresh();
            });
            return;
        }
        this->stopActionByTag(1);
        m_confirming = nullptr;
        core::remove(sp);
        this->refresh();
    }

public:
    geode::Label* titleLabel() { return m_title; }
    using Popup::setTitle;

    static SPListPopup* create(PauseLayer* pause) {
        auto ret = new SPListPopup();
        if (ret->init(pause)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

}

namespace splist {

void open(PauseLayer* pause) {
    if (auto popup = SPListPopup::create(pause)) popup->show();
}

void openRename(core::SP const& sp) {
    if (auto popup = RenamePopup::forSP(sp, {})) popup->show();
}

void openExport() {
    if (auto popup = ExportPopup::create()) popup->show();
}

void openImport(transfer::Pack pack) {
    // The SP list below, if it's open, shows what came in, as when the file came through its button.
    Ref<SPListPopup> list = CCScene::get()->getChildByType<SPListPopup>(0);
    if (auto popup = ImportPopup::fromFile(std::move(pack), [list] { if (list) list->refresh(); })) popup->show();
}

}

class $modify(SPCPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto pl = PlayLayer::get();
        if (!pl || pl->m_isPlatformer) return;
        // In node-ids for 2.2091 the pause menu's parts are inside its "main-layer".
        auto menu = this->getChildByIDRecursive("right-button-menu");
        if (!menu) {
            log::warn("Pause menu: no right-button-menu, the SP list button is left out");
            return;
        }
        auto label = CCLabelBMFont::create("SP", "bigFont.fnt");
        auto spr = CircleButtonSprite::create(label, CircleBaseColor::Green, CircleBaseSize::Small);
        auto btn = CCMenuItemExt::createSpriteExtra(spr, [this](auto) { splist::open(this); });
        btn->setID("sp-list-button"_spr);
        menu->addChild(btn);
        menu->updateLayout();
    }
};
