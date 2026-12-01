#pragma once

#include <Geode/Geode.hpp>

#include <optional>
#include <string>

// A newer version of the mod on GitHub (setting "check-updates"). The mod isn't in Geode's index, whose mods Geode
// updates itself: once a launch, at the main menu, it asks GitHub for its latest release, and a newer one gets a
// popup there with a button to its page.
namespace update {
    // GitHub's latest release of the mod: drafts and pre-releases aren't one.
    inline constexpr char const* LATEST_URL = "https://api.github.com/repos/Zekrom1221/sp-creator/releases/latest";
    // A release's page is opened only if it's one of these; else the page of the latest.
    inline constexpr char const* RELEASES_PAGE = "https://github.com/Zekrom1221/sp-creator/releases/";

    struct Release {
        geode::VersionInfo version;
        std::string page;
    };

    // The release GitHub's answer (status `code`, `body`) is about, if it's newer than `current`; why there's none to
    // read, else.
    geode::Result<std::optional<Release>> read(int code, std::string const& body, geode::VersionInfo const& current);

    // Asks `url` about the latest release, against `current`; `done` once the answer is in and taken (on the main
    // thread). Normally the first main menu of a launch does it (with LATEST_URL and the mod's version).
    void ask(std::string url, geode::VersionInfo current, geode::Function<void()> done = {});

    // An answer as GitHub's (status `code`, `body`; `error`: the network's, if it failed), against `current`: a newer
    // release kept as found, its popup shown if due. ask() gives it the answer.
    void take(int code, std::string const& body, std::string_view error, geode::VersionInfo const& current);

    // For the smoke test. What was found this launch, and whether its popup was shown; the popup now, over whatever
    // is on the screen; this launch's asking and showing forgotten.
    std::optional<Release> const& found();
    bool shown();
    void showPopup();
    void forget();
}
