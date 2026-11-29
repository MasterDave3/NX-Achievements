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
    int complete = 0;
};

struct GameInfo {
    std::string id;
    std::string name;
    int achievements = 0;
    int complete = 0;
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

int percentage(int current, int total) {
    if (total <= 0) return 0;
    long long value = static_cast<long long>(current) * 100 / total;
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    return static_cast<int>(value);
}

std::string percentText(int current, int total) {
    return std::to_string(percentage(current, total)) + "%";
}

void ensureConfigDir() {
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/achievements", 0777);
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

// Stream the catalog line by line. The full file is never held in memory; only
// one small summary row per title ID is kept.
std::unordered_map<std::string, CatalogEntry> loadCatalogSummary() {
    std::unordered_map<std::string, CatalogEntry> out;
    const Progress progress = loadProgress();

    FsFileSystem sd;
    if (R_FAILED(fsOpenSdCardFileSystem(&sd))) return out;

    FsFile file;
    if (R_FAILED(fsFsOpenFile(&sd, CATALOG_FILE, FsOpenMode_Read, &file))) {
        fsFsClose(&sd);
        return out;
    }

    auto processLine = [&out, &progress](const std::string &raw) {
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

        int target = 0;
        if (parts.size() >= 5) target = std::max(0, std::atoi(parts[4].c_str()));

        CatalogEntry &entry = out[id];
        if (entry.name.empty()) entry.name = parts[2];
        ++entry.achievements;

        const bool complete = target > 0
            ? progress.count(parts[1]) >= target
            : progress.unlocked.count(parts[1]) != 0;
        if (complete) ++entry.complete;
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
            games.push_back({id, it->second.name,
                             it->second.achievements, it->second.complete});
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

class GuiUnlock : public tsl::Gui {
private:
    std::string m_name;
    std::string m_description;
    std::string m_status;
    std::string m_progress;

public:
    GuiUnlock(std::string name, std::string description,
              std::string status = "100%", std::string progress = "")
        : m_name(std::move(name)),
          m_description(std::move(description)),
          m_status(std::move(status)),
          m_progress(std::move(progress)) {}

    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame("NX-Achievements", m_status);
        auto *list = new tsl::elm::List();

        const std::string title = "\u2605 " + m_name + " - " + m_description;
        const std::string value = m_progress.empty() ? "Unlocked!" : m_progress;
        auto *item = new tsl::elm::ListItem(title, value);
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

class PagerElement : public tsl::elm::Element {
public:
    enum class Page : u8 { Games = 0, Achievements = 1 };

    PagerElement()
        : m_games(detectInstalledGamesOnSd()), m_progress(loadProgress()) {
        if (!m_games.empty()) selectGame(0);
    }

    void draw(tsl::gfx::Renderer *renderer) override {
        const s32 x = this->getX();
        const s32 y = this->getY();
        const s32 w = this->getWidth();
        const s32 h = this->getHeight();

        constexpr s32 headerHeight = 52;
        constexpr s32 footerHeight = 64;
        constexpr s32 rowGap = 12;
        constexpr s32 rowsPerPage = 3;
        const s32 rowHeight =
            (h - headerHeight - footerHeight - rowGap * (rowsPerPage - 1)) /
            rowsPerPage;

        const std::string pageTitle =
            m_page == Page::Games ? "1/2  Detected games" : "2/2  Achievements";
        renderer->drawString(pageTitle.c_str(), false, x + 10, y + 8, 18,
                             a(tsl::style::color::ColorDescription));

        if (m_page == Page::Games) {
            renderer->drawString("Only SD-installed titles in the catalog", false,
                                 x + 10, y + 30, 15,
                                 a(tsl::style::color::ColorDescription));
        } else {
            const std::string sub = m_selectedName + "  " +
                percentText(gameComplete(), gameTotal());
            renderer->drawString(sub.c_str(), false, x + 10, y + 30, 15,
                                 a(tsl::style::color::ColorDescription));
        }

        const size_t count = currentCount();
        const size_t selected = currentIndex();
        const size_t start = count == 0 ? 0 : (selected / rowsPerPage) * rowsPerPage;

        for (size_t row = 0; row < rowsPerPage; ++row) {
            const size_t index = start + row;
            if (index >= count) break;

            const s32 cy = y + headerHeight +
                           static_cast<s32>(row) * (rowHeight + rowGap);
            const bool isSelected = index == selected;

            renderer->drawRect(x, cy, w, rowHeight,
                               a(isSelected ? tsl::style::color::ColorClickAnimation
                                            : tsl::style::color::ColorTransparent));
            renderer->drawRect(x, cy, w, 1, a(tsl::style::color::ColorFrame));
            renderer->drawRect(x, cy + rowHeight - 1, w, 1,
                               a(tsl::style::color::ColorFrame));
            if (isSelected) {
                renderer->drawRect(x, cy, 5, rowHeight,
                                   a(tsl::style::color::ColorHighlight));
            }

            if (m_page == Page::Games) {
                drawGameRow(renderer, m_games[index], x, cy, w, rowHeight,
                            isSelected);
            } else if (index < m_achievements.size()) {
                drawAchievementRow(renderer, m_achievements[index], x, cy, w,
                                   rowHeight, isSelected);
            }
        }

        const s32 footerY = y + h - footerHeight + 8;
        renderer->drawRect(x, footerY - 8, w, 1, a(tsl::style::color::ColorFrame));
        renderer->drawString("L/R Page   Up/Down Select   A Enable/Open", false,
                             x + 10, footerY, 16,
                             a(tsl::style::color::ColorDescription));
        renderer->drawString("X -1   Y Reset   B Back", false, x + 10,
                             footerY + 24, 16,
                             a(tsl::style::color::ColorDescription));
    }

    void layout(u16 parentX, u16 parentY, u16 parentWidth,
                u16 parentHeight) override {
        // Keep the boundaries assigned by OverlayFrame.
        (void)parentX;
        (void)parentY;
        (void)parentWidth;
        (void)parentHeight;
    }

    bool handleInput(u64 keysDown, u64 keysHeld, const HidTouchState &touchPos,
                     HidAnalogStickState left, HidAnalogStickState right) override {
        (void)keysHeld;
        (void)touchPos;
        (void)left;
        (void)right;

        if (keysDown & (HidNpadButton_L | HidNpadButton_AnyLeft |
                        HidNpadButton_R | HidNpadButton_AnyRight)) {
            m_page = m_page == Page::Games ? Page::Achievements : Page::Games;
            if (m_page == Page::Achievements && m_selectedId.empty() &&
                !m_games.empty())
                selectGame(0);
            if (m_page == Page::Games) refreshGames();
            return true;
        }

        if (keysDown & HidNpadButton_AnyUp) {
            moveSelection(-1);
            return true;
        }
        if (keysDown & HidNpadButton_AnyDown) {
            moveSelection(1);
            return true;
        }

        if (keysDown & HidNpadButton_A) {
            if (m_page == Page::Games) {
                if (!m_games.empty()) selectGame(m_gameIndex);
                return true;
            }
            if (!m_achievements.empty()) {
                enableSelected();
            }
            return true;
        }

        if (m_page == Page::Achievements) {
            if (keysDown & (HidNpadButton_X | HidNpadButton_Y)) {
                adjustSelected(keysDown & HidNpadButton_X ? -1 : 0);
                return true;
            }
        }

        if (keysDown & HidNpadButton_B) {
            if (m_page == Page::Achievements) {
                m_page = Page::Games;
                refreshGames();
            } else {
                tsl::goBack();
            }
            return true;
        }

        return false;
    }

    tsl::elm::Element *requestFocus(tsl::elm::Element *oldFocus,
                                    tsl::FocusDirection direction) override {
        (void)oldFocus;
        (void)direction;
        return this;
    }

private:
    Page m_page = Page::Games;
    std::vector<GameInfo> m_games;
    std::vector<Achievement> m_achievements;
    Progress m_progress;
    std::string m_selectedId;
    std::string m_selectedName;
    size_t m_gameIndex = 0;
    size_t m_achievementIndex = 0;

    size_t currentCount() const {
        return m_page == Page::Games ? m_games.size() : m_achievements.size();
    }

    size_t currentIndex() const {
        return m_page == Page::Games ? m_gameIndex : m_achievementIndex;
    }

    void moveSelection(int delta) {
        const size_t count = currentCount();
        if (count == 0) return;
        size_t &index = m_page == Page::Games ? m_gameIndex : m_achievementIndex;
        if (delta < 0) index = (index + count - 1) % count;
        else index = (index + 1) % count;
    }

    void selectGame(size_t index) {
        if (index >= m_games.size()) return;
        m_gameIndex = index;
        m_selectedId = m_games[index].id;
        m_selectedName = m_games[index].name;
        m_achievements = loadAchievementsForTitle(m_selectedId);
        m_achievementIndex = 0;
        m_page = Page::Achievements;
        m_progress = loadProgress();
    }

    void refreshGames() {
        const std::string keep = m_selectedId;
        m_games = detectInstalledGamesOnSd();
        m_progress = loadProgress();
        m_gameIndex = 0;
        if (!keep.empty()) {
            for (size_t i = 0; i < m_games.size(); ++i) {
                if (m_games[i].id == keep) {
                    m_gameIndex = i;
                    break;
                }
            }
        }
    }

    int gameTotal() const {
        if (m_gameIndex < m_games.size()) return m_games[m_gameIndex].achievements;
        return static_cast<int>(m_achievements.size());
    }

    int gameComplete() const {
        if (m_gameIndex < m_games.size()) return m_games[m_gameIndex].complete;
        int complete = 0;
        for (const auto &achievement : m_achievements) {
            if (isComplete(achievement)) ++complete;
        }
        return complete;
    }

    bool isComplete(const Achievement &achievement) const {
        if (achievement.target > 0)
            return m_progress.count(achievement.id) >= achievement.target;
        return m_progress.unlocked.count(achievement.id) != 0;
    }

    int achievementPercent(const Achievement &achievement) const {
        if (achievement.target > 0)
            return percentage(m_progress.count(achievement.id), achievement.target);
        return isComplete(achievement) ? 100 : 0;
    }

    void drawCentered(tsl::gfx::Renderer *renderer, const std::string &text,
                      s32 x, s32 y, s32 w, float size, tsl::Color color) {
        const auto dims = renderer->drawString(text.c_str(), false, 0, 0, size,
                                               tsl::style::color::ColorTransparent);
        const s32 tw = static_cast<s32>(dims.first);
        renderer->drawString(text.c_str(), false, x + w - tw - 14, y, size, color);
    }

    void drawGameRow(tsl::gfx::Renderer *renderer, const GameInfo &game,
                     s32 x, s32 y, s32 w, s32 h, bool selected) {
        const std::string primary = "\u2714  " + game.name;
        const std::string secondary = std::to_string(game.achievements) +
                                      " achievements   " + game.id;
        renderer->drawString(primary.c_str(), false, x + 16, y + 16, 22,
                             a(selected ? tsl::style::color::ColorHighlight
                                        : tsl::style::color::ColorText),
                             w - 92);
        renderer->drawString(secondary.c_str(), false, x + 16, y + 56, 17,
                             a(tsl::style::color::ColorDescription), w - 40);
        drawCentered(renderer,
                     percentText(game.complete, game.achievements),
                     x, y + 16, w, 22,
                     a(tsl::style::color::ColorHighlight));
        (void)h;
    }

    void drawAchievementRow(tsl::gfx::Renderer *renderer,
                            const Achievement &achievement,
                            s32 x, s32 y, s32 w, s32 h, bool selected) {
        const bool complete = isComplete(achievement);
        const std::string primary = std::string(complete ? "\u2714  " : "\u2610  ") +
                                    achievement.name;
        renderer->drawString(primary.c_str(), false, x + 16, y + 16, 22,
                             a(selected ? tsl::style::color::ColorHighlight
                                        : tsl::style::color::ColorText),
                             w - 92);
        renderer->drawString(achievement.description.c_str(), false, x + 16,
                             y + 56, 17, a(tsl::style::color::ColorDescription),
                             w - 40);
        drawCentered(renderer,
                     percentText(achievementPercent(achievement), 100),
                     x, y + 16, w, 22,
                     a(complete ? tsl::style::color::ColorHighlight
                                : tsl::style::color::ColorText));
        (void)h;
    }

    void enableSelected() {
        if (m_achievementIndex >= m_achievements.size()) return;
        const Achievement &achievement = m_achievements[m_achievementIndex];
        Progress state = loadProgress();

        if (achievement.target > 0) {
            const int previous = std::min(state.count(achievement.id),
                                          achievement.target);
            if (previous >= achievement.target) return;
            const int next = previous + 1;
            state.counts[achievement.id] = next;
            state.unlocked.erase(achievement.id);
            saveProgress(state);
            m_progress = state;

            const std::string progressText =
                std::to_string(previous) + "/" +
                std::to_string(achievement.target) + "  +1  ->  " +
                std::to_string(next) + "/" +
                std::to_string(achievement.target);
            tsl::changeTo<GuiUnlock>(
                achievement.name, achievement.description,
                percentText(next, achievement.target), progressText);
            return;
        }

        if (state.unlocked.count(achievement.id)) return;
        state.unlocked.insert(achievement.id);
        saveProgress(state);
        m_progress = state;
        tsl::changeTo<GuiUnlock>(achievement.name, achievement.description,
                                 "100%", "");
    }

    void adjustSelected(int mode) {
        if (m_achievementIndex >= m_achievements.size()) return;
        const Achievement &achievement = m_achievements[m_achievementIndex];
        if (achievement.target <= 0) return;

        Progress state = loadProgress();
        const int current = state.count(achievement.id);
        int next = current;
        if (mode < 0 && current > 0) next = current - 1;
        if (mode == 0) next = 0;
        if (next == current) return;

        if (next > 0) state.counts[achievement.id] = next;
        else state.counts.erase(achievement.id);
        state.unlocked.erase(achievement.id);
        saveProgress(state);
        m_progress = state;
    }
};

class GuiPager : public tsl::Gui {
public:
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame(
            "NX-Achievements", std::string(VERSION) + " - games / achievements");
        frame->setContent(new PagerElement());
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
        return initially<GuiPager>();
    }
};

} // namespace

int main(int argc, char **argv) {
    return tsl::loop<OverlayNXA>(argc, argv);
}
