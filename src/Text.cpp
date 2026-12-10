#include "Text.hpp"

#include <Geode/ui/TextInput.hpp>

#include <algorithm>
#include <array>
#include <cmath>

using namespace geode::prelude;

namespace text {

namespace {

struct Entry {
    char const* en;
    char const* ru;
};

constexpr std::array<Entry, static_cast<size_t>(Msg::Count)> TEXTS = {{
    {"Wait until the auto part ends", "Дождись конца авто-части"},
    {"Too early: play {:.1f} s after the spawn first", "Рано: сначала сыграй {:.1f} с после спавна"},
    {"SP recording is off: the SP recording setting", "Запись SP выключена: настройка SP recording"},
    {"SPs are placed in practice only: the SP recording setting", "SP ставятся только в практике: настройка SP recording"},
    {"Placed {}", "Поставлен {}"},
    {"No SPs in this level yet", "В этом уровне пока нет SP"},
    {"No SP selected: switch to the one to delete", "SP не выбран: переключись на тот, который удалить"},
    {"Deleted the SP at {:.1f}%", "SP на {:.1f}% удалён"},
    {"Level start", "Старт уровня"},
    {"SP {}/{} ({:.1f}%)", "SP {}/{} ({:.1f}%)"},
    {"{} (SP {}/{}, {:.1f}%)", "{} (SP {}/{}, {:.1f}%)"},
    {"Level startpos ({:.1f}%)", "Стартпос уровня ({:.1f}%)"},
    {"This is the level's startpos: only SPs made with the mod can be deleted",
        "Это стартпос уровня: удалить можно только SP, сделанные модом"},
    {"This level has startposes of its own: {}\nTo hide them, turn on \"Hide the level's startposes\" in the mod's settings",
        "В уровне есть свои стартпосы: {}\nСкрыть их: включи «Hide the level's startposes» в настройках мода"},
    {"The mod hides this level's own startposes: {}\nNeed them? Turn off \"Hide the level's startposes\" in the mod's settings",
        "Мод скрыл стартпосы уровня: {}\nНужны — выключи «Hide the level's startposes» в настройках мода"},
    {"SPs loaded: {}", "Загружено SP: {}"},
    {"SPs that couldn't be loaded: {}", "Не загрузилось SP: {}"},
    {"This level changed since you placed your SPs: they weren't loaded",
        "Уровень изменился после того, как ты ставил SP: они не загружены"},
    {"SPs can't be saved in this level", "В этом уровне SP не сохраняются"},
    {"SPs are off in this level: another mod got in the way as it loaded\nYour saved SPs are fine: re-enter the level, and if that doesn't help, turn off the mod or feature in the way",
        "SP в этом уровне выключены: другой мод помешал загрузке уровня\nСохранённые SP целы: перезайди в уровень, а если не поможет — выключи мешающий мод или его функцию"},
    {"SPs are off in this level: the SPs of its older version couldn't be set aside in Versions\nYour saved SPs are fine, re-enter the level",
        "SP в этом уровне выключены: не получилось отложить SP старой версии уровня в «Версии»\nСохранённые SP целы, перезайди в уровень"},
    {"SPs are off in this level: the SPs for Low Detail Mode couldn't be moved\nYour saved SPs are fine, re-enter the level",
        "SP в этом уровне выключены: не получилось перенести SP для Low Detail Mode\nСохранённые SP целы, перезайди в уровень"},
    {"Your SPs", "Твои SP"},
    {"No SPs yet. Press {} while playing to place one.", "SP пока нет. Нажми {} во время игры, чтобы поставить."},
    {"Level start", "Старт уровня"},
    {"Click again to delete", "Нажми ещё раз, чтобы удалить"},
    {"Rename SP", "Переименовать SP"},
    {"Name", "Название"},
    {"Save", "Сохранить"},
    {"Your SPs here are for Low Detail Mode: turn it on", "Твои SP здесь — для Low Detail Mode: включи его"},
    {"Your SPs here are for Low Detail Mode off: turn it off, or turn on Same SPs in Low Detail Mode",
        "Твои SP здесь — без Low Detail Mode: выключи его или включи Same SPs in Low Detail Mode"},
    {"Your SPs placed here with Low Detail Mode are kept separately now: re-enter the level",
        "Твои SP, поставленные здесь с Low Detail Mode, теперь хранятся отдельно: перезайди в уровень"},
    {"Your SPs here are for a mod that changes the level's objects", "Твои SP здесь — для мода, который меняет объекты уровня"},
    {"Your SPs here are for the level without the mod that changes its objects: turn it off", "Твои SP здесь — без мода, который меняет объекты уровня: выключи его"},
    {"Export", "Экспорт"},
    {"Import", "Импорт"},
    {"Export SPs", "Экспорт SP"},
    {"Import SPs", "Импорт SP"},
    {"Import files only from people you trust", "Импортируй файлы только от тех, кому доверяешь"},
    {"Add", "Добавить"},
    {"Replace all", "Заменить все"},
    {"Already here", "Уже есть"},
    {"Twice in the file", "Повтор в файле"},
    {"Near your SP {} ({:.1f}%)", "Рядом с твоим SP {} ({:.1f}%)"},
    {"Nothing selected", "Ничего не выбрано"},
    {"The picked SPs are already here", "Выбранные SP уже есть"},
    {"SPs exported: {}", "Экспортировано SP: {}"},
    {"Couldn't write the file", "Не получилось записать файл"},
    {"SPs imported: {}", "Импортировано SP: {}"},
    {"SPs imported: {}. Yours are in Versions", "Импортировано SP: {}. Твои — в «Версиях»"},
    {"SPs imported: {}. Yours were in Versions already: moved up", "Импортировано SP: {}. Твои уже были в «Версиях»: подняты наверх"},
    {"SPs that couldn't be imported: {}", "Не импортировалось SP: {}"},
    {"SPs that couldn't be imported: {}. Yours are in Versions", "Не импортировалось SP: {}. Твои — в «Версиях»"},
    {"SPs imported: {}, but {} of yours couldn't go to Versions", "Импортировано SP: {}, но {} твоих не ушли в «Версии»"},
    {"SPs imported: {}, but {} of yours couldn't be deleted", "Импортировано SP: {}, но {} твоих не удалились"},
    {"All SPs from the file are already here", "Все SP из файла уже есть"},
    {"Not an SP Creator file", "Это не файл SP Creator"},
    {"Couldn't read the file", "Не получилось прочитать файл"},
    {"Made by a newer SP Creator: update the mod", "Файл из новой версии SP Creator: обнови мод"},
    {"The file is damaged", "Файл повреждён"},
    {"The file is too big", "Файл слишком большой"},
    {"These SPs are for another level: {}", "Эти SP для другого уровня: {}"},
    {"These SPs are for another version of this level", "Эти SP для другой версии этого уровня"},
    {"These SPs were made in GD {}", "Эти SP сделаны в GD {}"},
    {"These SPs are for Low Detail Mode: turn it on", "Эти SP для Low Detail Mode: включи его"},
    {"These SPs are for Low Detail Mode apart: turn off Same SPs in Low Detail Mode",
        "Эти SP сделаны отдельно для Low Detail Mode: выключи Same SPs in Low Detail Mode"},
    {"These SPs are for Low Detail Mode off: turn it off, or turn on Same SPs in Low Detail Mode",
        "Эти SP без Low Detail Mode: выключи его или включи Same SPs in Low Detail Mode"},
    {"These SPs are for Low Detail Mode off: turn it off, or delete your Low Detail Mode SPs here",
        "Эти SP без Low Detail Mode: выключи его или удали здешние SP для него"},
    {"These SPs are for a mod that changes the level's objects", "Эти SP для мода, который меняет объекты уровня"},
    {"These SPs are for the level without the mod that changes its objects: turn it off", "Эти SP без мода, который меняет объекты уровня: выключи его"},
    {"another mod", "другой мод"},
    {"SP Creator SPs", "SP из SP Creator"},
    {"Your SPs here ({}) will be replaced. Save them?", "Твои SP здесь ({}) будут заменены. Сохранить их?"},
    {"Saved ones can be brought back: SP list, Versions", "Сохранённые можно вернуть: список SP, «Версии»"},
    {"Save and replace", "Сохранить и заменить"},
    {"Delete and replace", "Удалить и заменить"},
    {"Delete", "Удалить"},
    {"Delete SPs", "Удалить SP"},
    {"The picked SPs ({}) will be deleted. Save them?", "Выбранные SP ({}) будут удалены. Сохранить их?"},
    {"Save and delete", "Сохранить и удалить"},
    {"SPs deleted: {}", "Удалено SP: {}"},
    {"SPs deleted: {}. They are in Versions", "Удалено SP: {}. Они — в «Версиях»"},
    {"SPs deleted: {}. They were in Versions already: moved up", "Удалено SP: {}. Они уже были в «Версиях»: подняты наверх"},
    {"SPs deleted: {}, but {} couldn't go to Versions: they stay", "Удалено SP: {}, но {} не ушли в «Версии»: они остались"},
    {"SPs deleted: {}, but {} couldn't be", "Удалено SP: {}, но {} не удалились"},
    {"Versions", "Версии"},
    {"SP versions", "Версии SP"},
    {"Versions: {}, {} in all", "Версий: {}, всего {}"},
    {"No versions yet. Replace all and Delete can save your SPs as one.",
        "Версий пока нет. «Заменить все» и «Удалить» могут сохранить твои SP версией."},
    {"before Replace all", "до «Заменить все»"},
    {"before a level update", "до обновления уровня"},
    {"before deleting", "до удаления"},
    {"SPs: {}, {}", "SP: {}, {}"},
    {"for another level version: delete only", "для другой версии уровня: только удалить"},
    {"Open", "Открыть"},
    {"SPs of {}", "SP от {}"},
    {"The level has these SPs already", "Эти SP уже стоят в уровне"},
    {"Version deleted", "Версия удалена"},
    {"Couldn't delete the version", "Не получилось удалить версию"},
    {"This version can't be read", "Эту версию не получилось прочитать"},
    {"Rename version", "Переименовать версию"},
    {"Couldn't rename the version", "Не получилось переименовать версию"},
    {"Level updated: SPs moved over: {}", "Уровень обновился: перенесено SP: {}"},
    {"not moved: {} ({})", "не перенесено: {} ({})"},
    {"Move over", "Перенести"},
    {"for another level version", "для другой версии уровня"},
    {"Moved over to this level version: {}", "Перенесено на эту версию уровня: {}"},
    {"None of these SPs can be moved over ({}): the update took away objects they need",
        "Эти SP не получилось перенести ({}): обновление убрало нужные им объекты"},
    {"SPs from GD 2.2081 brought over: {}", "SP из GD 2.2081 перенесены: {}"},
    {"SP storage", "Хранилище SP"},
    {"Levels: {}, {} in all", "Уровней: {}, всего {}"},
    {"No SPs saved yet", "Сохранённых SP пока нет"},
    {"{}: SPs {}, versions {}", "{}: SP {}, версий {}"},
    {"open now: its SPs stay", "открыт сейчас: его SP остаются"},
    {"{} in all", "Всего {}"},
    {"Current SPs: {}, {}", "Текущие SP: {}, {}"},
    {"for an older level version", "для старой версии уровня"},
    {"Select all", "Выбрать все"},
    {"Delete versions", "Удалить версии"},
    {"Delete entirely", "Удалить целиком"},
    {"Delete picked", "Удалить выбранное"},
    {"Click again to delete: {}", "Нажми ещё раз, чтобы удалить: {}"},
    {"Deleted: {}", "Удалено: {}"},
    {"Deleted: {}, but {} couldn't be", "Удалено: {}, но {} не удалилось"},
    {"Nothing to delete there", "Там нечего удалять"},
    {"{} KB", "{} КБ"},
    {"{:.1f} MB", "{:.1f} МБ"},
    {"Auto part", "Авто-часть"},
    {"{:.1f} s", "{:.1f} с"},
    // No arrow in the game's font nor in the mod's (Ubuntu Bold has none).
    {"{} -> {}", "{} -> {}"},
    {"For SPs you place from now on.\nThose placed already stay as they are.",
        "Для SP, которые поставишь дальше.\nУже поставленные не меняются."},
    {"Couldn't change the auto part's length of {}: here it doesn't go the way your run did",
        "Не получилось поменять длину авто-части у {}: здесь она идёт не так, как твой проход"},
    {"Couldn't make the auto part of {} longer: its reserve file is damaged or gone",
        "Не получилось удлинить авто-часть у {}: файл её запаса испорчен или пропал"},
    {"Can't change the auto part's length of {} now: its reserve file is busy with another program",
        "Сейчас не получается поменять длину авто-части у {}: файл её запаса занят другой программой"},
    {"Couldn't save {}: {}. Trying again at a restart or pause",
        "Не получилось сохранить {}: {}. Ещё попытка — при рестарте или паузе"},
    {"SPs that couldn't be saved: {} ({}). Trying again at a restart or pause",
        "Не сохранилось SP: {} ({}). Ещё попытка — при рестарте или паузе"},
    {"Couldn't save {}: {}. It's gone with the level left", "Не получилось сохранить {}: {}. С выходом из уровня он пропал"},
    {"SPs that couldn't be saved: {} ({}). They're gone with the level left",
        "Не сохранилось SP: {} ({}). С выходом из уровня они пропали"},
    {"Couldn't save {}: {}. It stays as it was before the change",
        "Не получилось сохранить {}: {}. Остался прежний, без последнего изменения"},
    {"SPs that couldn't be saved: {} ({}). They stay as they were before the changes",
        "Не сохранилось SP: {} ({}). Остались прежние, без последних изменений"},
    {"SPs that couldn't be saved: {} ({}). The new ones are gone, the rest stay as they were",
        "Не сохранилось SP: {} ({}). Новые пропали, остальные остались прежними"},
    {"the disk is full", "на диске нет места"},
    {"no access to the file (another program may be holding it)", "нет доступа к файлу (его может держать другая программа)"},
    {"the file is busy with another program", "файл занят другой программой"},
    {"not enough memory", "не хватает памяти"},
    {"a write error, see the log", "ошибка записи, подробности в логе"},
    {"SP Creator {} is out", "Вышел SP Creator {}"},
    {"You have {}", "У тебя {}"},
    {"Open", "Открыть"},
    {"Later", "Позже"},
    {"Don't remind me", "Не напоминать"},
    {"\"Don't remind me\" is about this version only", "«Не напоминать» — только об этой версии"},
    {"Couldn't delete {}: {}", "Не получилось удалить {}: {}"},
    {"Repeat a part", "Повтор части"},
    {"From", "От"},
    {"To", "До"},
    {"Passes", "Пройти"},
    {"Endless", "Бесконечно"},
    {"In a row", "Подряд"},
    {"A death sets the count back to 0", "Смерть обнуляет счёт"},
    {"Pass count", "Счёт проходов"},
    {"Start", "Начать"},
    {"Turn off", "Выключить"},
    {"Your own percent", "Свой процент"},
    {"Level end", "Конец уровня"},
    {"The end must be past the start", "Конец должен быть дальше начала"},
    {"Pick how many passes, or Endless", "Выбери, сколько раз пройти, или «Бесконечно»"},
    {"On now: {}", "Сейчас идёт: {}"},
    {"Passed {}/{}", "Пройдено {}/{}"},
    {"In a row {}/{}", "Подряд {}/{}"},
    {"Passed: {}", "Пройдено: {}"},
    {"In a row: {}", "Подряд: {}"},
    {"Part passed: {} of {}", "Часть пройдена: {} из {}"},
    {"Part passed in a row: {} of {}", "Часть пройдена подряд: {} из {}"},
    {"Repeat a part is off", "Повтор части выключен"},
    {"Repeat a part is off: practice mode", "Повтор части выключен: практика"},
    {"Repeat a part works in normal mode only", "Повтор части — только в обычном режиме"},
    {"No part picked yet: the repeat button in the SP list", "Часть не выбрана: кнопка повтора в списке SP"},
    {"{:.1f}–{:.1f}%", "{:.1f}–{:.1f}%"},
    {"Repeat a part: {}", "Повтор части: {}"},
    {"Damaged reserve files of SPs: {}. Their auto part stays as it was",
        "Повреждены файлы запаса: {} SP. Их авто-часть осталась прежней"},
    {"Shared SPs hidden: {}. Low Detail Mode has its own SPs here: delete them to get the shared ones back",
        "Общие SP уровня скрыты: {}. В Low Detail Mode — SP, поставленные в нём отдельно: удали их, чтобы вернулись общие"},
}};
// Entries left out would be null.
static_assert(std::ranges::all_of(TEXTS, [](Entry const& e) { return e.en && e.ru; }), "a text is missing");

bool windowsIsRussian() {
    static bool russian = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
    return russian;
}

bool hasNonAscii(std::string const& str) {
    for (unsigned char c : str) {
        if (c >= 0x80) return true;
    }
    return false;
}

}

bool russian() {
    auto lang = Mod::get()->getSettingValue<std::string>("language");
    if (lang == "Russian") return true;
    if (lang == "English") return false;
    return windowsIsRussian();
}

std::string_view tr(Msg msg) {
    auto const& e = TEXTS[static_cast<size_t>(msg)];
    return russian() ? e.ru : e.en;
}

std::string size(uintmax_t bytes) {
    constexpr uintmax_t MB = 1024 * 1024;
    if (bytes < MB) return format(Msg::Kilobytes, (bytes + 1023) / 1024);
    return format(Msg::Megabytes, static_cast<double>(bytes) / MB);
}

std::string percents(std::vector<float> const& percents) {
    constexpr size_t SHOWN = 5;
    std::vector<std::string> parts;
    for (size_t i = 0; i < percents.size() && i < SHOWN; i++) {
        parts.push_back(std::isfinite(percents[i]) ? fmt::format("{}%", static_cast<int>(percents[i])) : "?");
    }
    if (percents.size() > SHOWN) parts.push_back("...");
    return fmt::format("{}", fmt::join(parts, ", "));
}

std::string capitalized(std::string text) {
    if (text.empty()) return text;
    auto& c0 = reinterpret_cast<unsigned char&>(text[0]);
    if (c0 >= 'a' && c0 <= 'z') {
        c0 = static_cast<unsigned char>(c0 - 'a' + 'A');
        return text;
    }
    if (text.size() < 2) return text;
    auto& c1 = reinterpret_cast<unsigned char&>(text[1]);
    // UTF-8: а-п D0 B0-BF → А-П D0 90-9F; р-я D1 80-8F → Р-Я D0 A0-AF; ё D1 91 → Ё D0 81.
    if (c0 == 0xD0 && c1 >= 0xB0 && c1 <= 0xBF) c1 = static_cast<unsigned char>(c1 - 0x20);
    else if (c0 == 0xD1 && c1 >= 0x80 && c1 <= 0x8F) {
        c0 = 0xD0;
        c1 = static_cast<unsigned char>(c1 + 0x20);
    }
    else if (c0 == 0xD1 && c1 == 0x91) {
        c0 = 0xD0;
        c1 = 0x81;
    }
    return text;
}

std::string date(std::time_t time) {
    std::tm tm{};
    if (time <= 0 || localtime_s(&tm, &time) != 0) return "?";
    char out[32];
    std::strftime(out, sizeof(out), russian() ? "%d.%m.%Y %H:%M" : "%Y-%m-%d %H:%M", &tm);
    return out;
}

char const* font() {
    return russian() ? "spcFont.fnt"_spr : "bigFont.fnt";
}

char const* titleFont() {
    return russian() ? "spcFont.fnt"_spr : "goldFont.fnt";
}

char const* fontFor(std::string const& str, bool title) {
    // A name typed in another language than the mod's needs the mod's font too.
    if (russian() || hasNonAscii(str)) return "spcFont.fnt"_spr;
    return title ? "goldFont.fnt" : "bigFont.fnt";
}

CCLabelBMFont* label(std::string const& str, bool title) {
    auto font = fontFor(str, title);
    auto label = CCLabelBMFont::create(str.c_str(), font);
    if (title && std::string_view(font) != "goldFont.fnt") label->setColor(TITLE_COLOR);
    return label;
}

namespace {

size_t letterSize(unsigned char lead) {
    return lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
}

void trimSpaces(std::string& s) {
    auto first = s.find_first_not_of(' ');
    if (first == std::string::npos) return s.clear();
    s.erase(s.find_last_not_of(' ') + 1);
    s.erase(0, first);
}

}

std::string fitName(std::string_view text) {
    size_t end = 0;
    for (size_t letters = 0; end < text.size() && letters < MAX_NAME_CHARS; letters++) {
        size_t size = letterSize(static_cast<unsigned char>(text[end]));
        if (end + size > text.size()) break;
        end += size;
    }
    return std::string(text.substr(0, end));
}

std::string const& nameChars() {
    // The game's own filters are ASCII only; the mod's font has Cyrillic letters too.
    static std::string const chars = std::string(getCommonFilterAllowedChars(CommonFilter::Any)) +
        "абвгдеёжзийклмнопрстуфхцчшщъыьэюяАБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ";
    return chars;
}

std::string cleanName(std::string_view name) {
    auto const& allowed = nameChars();
    std::string out;
    for (size_t at = 0; at < name.size();) {
        auto lead = static_cast<unsigned char>(name[at]);
        size_t size = letterSize(lead);
        auto letter = name.substr(at, size);
        at += size;
        // Whole letters only (a stray byte of one isn't). The Cyrillic ones are all two bytes, the rest one: a letter
        // found in `allowed` is one of its letters, not bytes of two.
        bool whole = letter.size() == size && (size > 1 || lead < 0x80);
        if (whole && allowed.find(letter) != std::string::npos) out += letter;
    }
    trimSpaces(out);
    out = fitName(out);
    trimSpaces(out);
    return out;
}

}
