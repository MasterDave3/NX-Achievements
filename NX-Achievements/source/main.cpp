#define TESLA_INIT_IMPL
#include <tesla.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

constexpr const char *VERSION = "v0.6.0";
constexpr const char *CATALOG_FILE = "/switch/achievements/achievements.txt";
constexpr const char *PROGRESS_FILE = "sdmc:/switch/achievements/progress.txt";
constexpr const char *CONTENTS_DIR = "/Nintendo/Contents";

struct Achievement {
    std::string id;
    std::string name;
    std::string description;
    int target = 0;
};

struct Progress {
    std::unordered_set<std::string> unlocked;
    std::unordered_map<std::string, int> counts;

    int count(const std::string &id) const {
        auto it = counts.find(id);
        return it == counts.end() ? 0 : it->second;
    }
};

struct CatalogEntry {
    std::string name;
    int achievements = 0;
};

struct GameInfo {
    std::string id;
    std::string name;
    int achievements = 0;
};

std::string trim(const std::string &s) {
    const auto begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return "";
    const auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(begin, end - begin + 1);
}

std::vector<std::string> split(const std::string &s, char delim) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string part;
    while (std::getline(ss, part, delim)) out.push_back(trim(part));
    return out;
}

std::string upper(std::string s) {
    for (char &c : s)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool isTitleId(const std::string &s) {
    if (s.size() != 16) return false;
    for (char c : s) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

size_t boundedLen(const char *s, size_t max) {
    size_t len = 0;
    while (len < max && s[len] != '\0') ++len;
    return len;
}

std::string formatTitleId(u64 titleId) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%016llX",
                  static_cast<unsigned long long>(titleId));
    return std::string(buffer);
}

u64 currentTitleId() {
    u64 pid = 0;
    u64 titleId = 0;
    if (R_FAILED(pmdmntGetApplicationProcessId(&pid))) return 0;
    if (R_FAILED(pmdmntGetProgramId(&titleId, pid))) return 0;
    return titleId;
}

void ensureConfigDir() {
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/achievements", 0777);
}

// Stream the catalog line by line. The full 21,644-entry file is never held in
// memory; only one small summary row per title ID is kept.
std::unordered_map<std::string, CatalogEntry> loadCatalogSummary() {
    std::unordered_map<std::string, CatalogEntry> out;
    FsFileSystem sd;
    if (R_FAILED(fsOpenSdCardFileSystem(&sd))) return out;

    FsFile file;
    if (R_FAILED(fsFsOpenFile(&sd, CATALOG_FILE, FsOpenMode_Read, &file))) {
        fsFsClose(&sd);
        return out;
    }

    auto processLine = [&out](const std::string &raw) {
        std::string line = trim(raw);
        if (line.empty() || line[0] == '#') {
            if (line.rfind("# ", 0) == 0 && line.size() > 4 && line.back() == ')') {
                const size_t open = line.rfind(" (");
                if (open != std::string::npos && open > 2) {
                    const std::string name = trim(line.substr(2, open - 2));
                    const std::string id = upper(trim(
                        line.substr(open + 2, line.size() - open - 3)));
                    if (isTitleId(id) && !name.empty()) out[id].name = name;
                }
            }
            return;
        }

        const auto parts = split(line, '|');
        if (parts.size() < 4) return;
        const std::string id = upper(parts[0]);
        if (!isTitleId(id)) return;  // Skip the global '*' goal here.

        CatalogEntry &entry = out[id];
        if (entry.name.empty()) entry.name = parts[2];
        ++entry.achievements;
    };

    char buffer[4096];
    std::string pending;
    u64 offset = 0;
    while (true) {
        u64 read = 0;
        const Result rc = fsFileRead(&file, offset, buffer, sizeof(buffer),
                                     FsReadOption_None, &read);
        if (R_FAILED(rc) || read == 0) break;
        offset += read;
        pending.append(buffer, static_cast<size_t>(read));

        size_t start = 0;
        while (true) {
            const size_t nl = pending.find('\n', start);
            if (nl == std::string::npos) break;
            processLine(pending.substr(start, nl - start));
            start = nl + 1;
        }
        pending.erase(0, start);
    }
    if (!pending.empty()) processLine(pending);

    fsFileClose(&file);
    fsFsClose(&sd);
    return out;
}

std::vector<GameInfo> detectInstalledGamesOnSd() {
    std::vector<GameInfo> games;
    const auto catalog = loadCatalogSummary();

    FsFileSystem sd;
    if (R_FAILED(fsOpenSdCardFileSystem(&sd))) return games;

    FsDir dir;
    if (R_FAILED(fsFsOpenDirectory(&sd, CONTENTS_DIR,
                                   FsDirOpenMode_ReadDirs |
                                       FsDirOpenMode_NoFileSize,
                                   &dir))) {
        fsFsClose(&sd);
        return games;
    }

    std::unordered_set<std::string> seen;
    FsDirectoryEntry entries[128];
    while (true) {
        s64 read = 128;
        const Result rc = fsDirRead(&dir, &read, 128, entries);
        if (R_FAILED(rc) || read <= 0) break;

        for (s64 i = 0; i < read; ++i) {
            const size_t len = boundedLen(entries[i].name, sizeof(entries[i].name));
            const std::string id = upper(std::string(entries[i].name, len));
            if (!isTitleId(id) || !seen.insert(id).second) continue;

            auto it = catalog.find(id);
            if (it == catalog.end() || it->second.achievements <= 0) continue;
            games.push_back({id, it->second.name, it->second.achievements});
        }
    }

    fsDirClose(&dir);
    fsFsClose(&sd);

    std::sort(games.begin(), games.end(),
              [](const GameInfo &a, const GameInfo &b) { return a.name < b.name; });
    return games;
}

std::vector<Achievement> loadAchievementsForTitle(const std::string &wantedId) {
    std::vector<Achievement> out;
    FsFileSystem sd;
    if (R_FAILED(fsOpenSdCardFileSystem(&sd))) return out;

    FsFile file;
    if (R_FAILED(fsFsOpenFile(&sd, CATALOG_FILE, FsOpenMode_Read, &file))) {
        fsFsClose(&sd);
        return out;
    }

    auto processLine = [&out, &wantedId](const std::string &raw) {
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') return;
        const auto parts = split(line, '|');
        if (parts.size() < 4) return;
        if (upper(parts[0]) != wantedId) return;

        int target = 0;
        if (parts.size() >= 5) target = std::max(0, std::atoi(parts[4].c_str()));
        out.push_back({parts[1], parts[2], parts[3], target});
    };

    char buffer[4096];
    std::string pending;
    u64 offset = 0;
    while (true) {
        u64 read = 0;
        const Result rc = fsFileRead(&file, offset, buffer, sizeof(buffer),
                                     FsReadOption_None, &read);
        if (R_FAILED(rc) || read == 0) break;
        offset += read;
        pending.append(buffer, static_cast<size_t>(read));

        size_t start = 0;
        while (true) {
            const size_t nl = pending.find('\n', start);
            if (nl == std::string::npos) break;
            processLine(pending.substr(start, nl - start));
            start = nl + 1;
        }
        pending.erase(0, start);
    }
    if (!pending.empty()) processLine(pending);

    fsFileClose(&file);
    fsFsClose(&sd);
    return out;
}

Progress loadProgress() {
    ensureConfigDir();
    Progress progress;
    std::ifstream file(PROGRESS_FILE);
    if (!file.is_open()) return progress;

    std::string line;
    while (std::getline(file, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto parts = split(line, '|');
        if (parts.empty()) continue;
        if (parts.size() >= 2) {
            const int value = std::atoi(parts[1].c_str());
            if (value > 0) progress.counts[parts[0]] = value;
        } else {
            progress.unlocked.insert(parts[0]);
        }
    }
    return progress;
}

void saveProgress(const Progress &progress) {
    ensureConfigDir();
    std::ofstream file(PROGRESS_FILE, std::ios::trunc);
    for (const auto &entry : progress.counts) {
        if (entry.second > 0) file << entry.first << '|' << entry.second << '\n';
    }
    for (const auto &id : progress.unlocked) {
        if (progress.counts.count(id) == 0) file << id << '\n';
    }
}

// Same libtesla list row, but with more height and the secondary text on its
// own line instead of squeezed into the right column.
class ReadableListItem : public tsl::elm::ListItem {
public:
    ReadableListItem(std::string primary, std::string secondary,
                     bool highlight = false)
        : tsl::elm::ListItem(primary, ""),
          m_primary(std::move(primary)),
          m_secondary(std::move(secondary)),
          m_highlight(highlight) {}

    void draw(tsl::gfx::Renderer *renderer) override {
        const s32 x = this->getX();
        const s32 y = this->getY();
        const s32 w = this->getWidth();
        const s32 h = this->getHeight();

        renderer->drawRect(x, y, w, 1, a(tsl::style::color::ColorFrame));
        renderer->drawRect(x, y + h - 1, w, 1, a(tsl::style::color::ColorFrame));
        renderer->drawString(m_primary.c_str(), false, x + 18, y + 16, 23,
                             a(m_highlight ? tsl::style::color::ColorHighlight
                                           : tsl::style::color::ColorText),
                             w - 40);
        renderer->drawString(m_secondary.c_str(), false, x + 18, y + 58, 18,
                             a(tsl::style::color::ColorDescription), w - 40);
    }

    void layout(u16 parentX, u16 parentY, u16 parentWidth,
                u16 parentHeight) override {
        (void)parentX;
        (void)parentY;
        (void)parentWidth;
        (void)parentHeight;
        this->setBoundaries(this->getX(), this->getY(), this->getWidth(), 104);
    }

private:
    std::string m_primary;
    std::string m_secondary;
    bool m_highlight;
};

class GuiUnlock : public tsl::Gui {
private:
    std::string m_name;
    std::string m_description;
    std::string m_status;
    std::string m_progress;

public:
    GuiUnlock(std::string name, std::string description,
              std::string status = "Achievement unlocked!",
              std::string progress = "")
        : m_name(std::move(name)),
          m_description(std::move(description)),
          m_status(std::move(status)),
          m_progress(std::move(progress)) {}

    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame("NX-Achievements", m_status);
        auto *list = new tsl::elm::List();

        const std::string title = "\u2605 " + m_name + " - " + m_description;
        const std::string value = m_progress.empty() ? "Unlocked!" : m_progress;
        auto *item = new ReadableListItem(title, value, true);
        item->setClickListener([](u64 keys) {
            if (keys & HidNpadButton_A) {
                tsl::goBack();
                return true;
            }
            return false;
        });
        list->addItem(item);

        frame->setContent(list);
        return frame;
    }
};

class GuiGame : public tsl::Gui {
private:
    std::string m_titleId;
    std::string m_gameName;

public:
    GuiGame(std::string titleId, std::string gameName)
        : m_titleId(std::move(titleId)), m_gameName(std::move(gameName)) {}

    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame(
            "NX-Achievements", std::string(VERSION) + " - " + m_gameName);
        auto *list = new tsl::elm::List();
        const auto achievements = loadAchievementsForTitle(m_titleId);
        const auto progress = loadProgress();

        list->addItem(new tsl::elm::CategoryHeader(
            m_gameName + "  (" + std::to_string(achievements.size()) +
            " achievements)"));

        for (const auto &achievement : achievements) {
            const bool counted = achievement.target > 0;
            const int current = counted ? progress.count(achievement.id) : 0;
            const bool complete = counted
                ? current >= achievement.target
                : progress.unlocked.count(achievement.id) != 0;

            std::string primary = complete ? "\u2714 " : "\u2610 ";
            primary += achievement.name;
            if (counted) {
                primary += "  (" +
                           std::to_string(std::min(current, achievement.target)) +
                           "/" + std::to_string(achievement.target) + ")";
            }
            const std::string secondary =
                complete ? "Unlocked" : achievement.description;

            auto *item = new ReadableListItem(primary, secondary, complete);
            const std::string gameId = m_titleId;
            const std::string gameName = m_gameName;
            const std::string id = achievement.id;
            const std::string name = achievement.name;
            const std::string description = achievement.description;
            const int target = achievement.target;

            item->setClickListener([gameId, gameName, id, name, description,
                                    target, counted](u64 keys) {
                auto state = loadProgress();

                if (counted) {
                    const int previous = state.count(id);
                    int value = previous;
                    bool changed = false;
                    bool progressed = false;
                    bool justCompleted = false;

                    if (keys & HidNpadButton_A) {
                        if (value < target) {
                            ++value;
                            changed = true;
                            progressed = true;
                        }
                        justCompleted = value >= target;
                    } else if (keys & HidNpadButton_X) {
                        if (value > 0) {
                            --value;
                            changed = true;
                        }
                    } else if (keys & HidNpadButton_Y) {
                        if (value != 0) {
                            value = 0;
                            changed = true;
                        }
                    }

                    if (!changed) return false;
                    if (value > 0) state.counts[id] = value;
                    else state.counts.erase(id);
                    state.unlocked.erase(id);
                    saveProgress(state);

                    if (progressed) {
                        const std::string progressText =
                            std::to_string(std::min(previous, target)) + "/" +
                            std::to_string(target) + "  +1  ->  " +
                            std::to_string(std::min(value, target)) + "/" +
                            std::to_string(target);
                        tsl::changeTo<GuiUnlock>(
                            name, description,
                            justCompleted ? "Achievement unlocked!"
                                          : "Achievement progress",
                            progressText);
                    } else {
                        tsl::changeTo<GuiGame>(gameId, gameName);
                    }
                    return true;
                }

                if (!(keys & HidNpadButton_A)) return false;
                if (state.unlocked.count(id)) {
                    state.unlocked.erase(id);
                    saveProgress(state);
                    tsl::changeTo<GuiGame>(gameId, gameName);
                } else {
                    state.unlocked.insert(id);
                    saveProgress(state);
                    tsl::changeTo<GuiUnlock>(name, description);
                }
                return true;
            });
            list->addItem(item);
        }

        if (achievements.empty()) {
            list->addItem(new ReadableListItem(
                "No achievements for this game", "Add entries to achievements.txt"));
        }

        list->addItem(new ReadableListItem("Game title ID", m_titleId));
        list->addItem(new ReadableListItem("Config", CATALOG_FILE));
        list->addItem(new ReadableListItem("A", "Toggle unlock / +1 with popup"));
        list->addItem(new ReadableListItem("X", "Counter -1"));
        list->addItem(new ReadableListItem("Y", "Reset counter"));

        frame->setContent(list);
        return frame;
    }
};

class GuiMain : public tsl::Gui {
public:
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame(
            "NX-Achievements", std::string(VERSION) + " - installed games on SD");
        auto *list = new tsl::elm::List();
        const auto games = detectInstalledGamesOnSd();
        const std::string currentId = formatTitleId(currentTitleId());

        list->addItem(new tsl::elm::CategoryHeader(
            "Installed games on SD  (" + std::to_string(games.size()) + ")"));

        for (const auto &game : games) {
            const bool isCurrent = !currentId.empty() && currentId == game.id;
            const std::string primary =
                std::string(isCurrent ? "\u2605 " : "  ") + game.name;
            const std::string secondary =
                std::to_string(game.achievements) + " achievements   " + game.id;
            auto *item = new ReadableListItem(primary, secondary, isCurrent);
            const std::string gameId = game.id;
            const std::string gameName = game.name;
            item->setClickListener([gameId, gameName](u64 keys) {
                if (keys & HidNpadButton_A) {
                    tsl::changeTo<GuiGame>(gameId, gameName);
                    return true;
                }
                return false;
            });
            list->addItem(item);
        }

        if (games.empty()) {
            list->addItem(new ReadableListItem(
                "No supported games detected",
                "Only /Nintendo/Contents titles with catalog entries are shown"));
        }

        list->addItem(new tsl::elm::CategoryHeader("Info"));
        list->addItem(new ReadableListItem(
            "Source", "/Nintendo/Contents on the SD card"));
        list->addItem(new ReadableListItem(
            "Supported list", "Full 503-game catalog is for GitHub, not this menu"));
        list->addItem(new ReadableListItem("Current title ID", currentId));
        list->addItem(new ReadableListItem("A", "Open game"));
        list->addItem(new ReadableListItem("B", "Back"));

        frame->setContent(list);
        return frame;
    }
};

class OverlayNXA : public tsl::Overlay {
public:
    // No nsInitialize(), no extra fs session. libtesla already initialized the
    // services this overlay uses.
    void initServices() override {}
    void exitServices() override {}

    std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return initially<GuiMain>();
    }
};

} // namespace

int main(int argc, char **argv) {
    return tsl::loop<OverlayNXA>(argc, argv);
}
