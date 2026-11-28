#define TESLA_INIT_IMPL
#include <tesla.hpp>

#include <memory>
#include <string>
#include <vector>

namespace {

constexpr const char *VERSION = "v0.6.0";

struct InfoRow {
    std::string label;
    std::string value;
};

struct InfoPage {
    std::string title;
    std::vector<InfoRow> rows;
};

// Deliberately tiny overlay: no catalog parsing, no ns enumeration, no extra
// services. libtesla already provides fs, hid, pl, pmdmnt, hidsys and setsys;
// this overlay only draws static text so opening it cannot exhaust heap or
// collide with Ultrahand's own service sessions. The old list rows put the
// value in a narrow right-hand column; these pages use wide stacked cards so
// long paths and counts stay readable in Tesla's 448px-wide side frame.
class ReadableInfo : public tsl::elm::Element {
public:
    ReadableInfo()
        : m_pages{
              {"1/3  Status",
               {
                   {"Overlay", "Loaded safely"},
                   {"Catalog", "503 games\n21,644 achievements"},
                   {"Config", "sdmc:/switch/\nachievements/"},
               }},
              {"2/3  Watcher",
               {
                   {"Watcher", "v0.4.0 installed\nboot not confirmed"},
                   {"Auto toasts", "Waiting for a real\nin-game +1 test"},
                   {"Detector", "1 rule enabled\nLegends Z-A dex"},
               }},
              {"3/3  Controls",
               {
                   {"Pages", "L / R\nChange page"},
                   {"Ultrahand", "ZL + ZR +\nD-Pad Down"},
                   {"Testing", "Not all achievements\nhave been tested"},
               }},
          } {}

    void draw(tsl::gfx::Renderer *renderer) override {
        const s32 x = this->getX();
        const s32 y = this->getY();
        const s32 w = this->getWidth();
        const s32 h = this->getHeight();
        const InfoPage &page = m_pages[m_page];

        renderer->drawString(page.title.c_str(), false, x + 10, y + 8, 18,
                             a(tsl::style::color::ColorDescription));

        constexpr s32 cardGap = 14;
        constexpr s32 footerHeight = 60;
        constexpr s32 headerHeight = 42;
        const s32 cardHeight = (h - headerHeight - footerHeight - cardGap * 2) / 3;
        const s32 cardTop = y + headerHeight;

        for (std::size_t i = 0; i < page.rows.size(); ++i) {
            const s32 cy = cardTop + static_cast<s32>(i) * (cardHeight + cardGap);
            renderer->drawRect(x, cy, w, 1, a(tsl::style::color::ColorFrame));
            renderer->drawRect(x, cy + cardHeight - 1, w, 1,
                               a(tsl::style::color::ColorFrame));
            renderer->drawString(page.rows[i].label.c_str(), false, x + 16,
                                 cy + 10, 17,
                                 a(tsl::style::color::ColorDescription));
            renderer->drawString(page.rows[i].value.c_str(), false, x + 16,
                                 cy + 38, 23,
                                 a(i == 0 ? tsl::style::color::ColorHighlight
                                          : tsl::style::color::ColorText));
        }

        renderer->drawRect(x, y + h - footerHeight + 6, w, 1,
                           a(tsl::style::color::ColorFrame));
        renderer->drawString("L / R  Change page     B  Close", false, x + 10,
                             y + h - footerHeight + 18, 18,
                             a(tsl::style::color::ColorDescription));
    }

    void layout(u16 parentX, u16 parentY, u16 parentWidth,
                u16 parentHeight) override {
        // Keep the boundaries assigned by OverlayFrame. Reusing the parent
        // bounds here would expand the content back over the title/footer.
        (void)parentX;
        (void)parentY;
        (void)parentWidth;
        (void)parentHeight;
    }

    bool handleInput(u64 keysDown, u64 keysHeld, const HidTouchState &touchPos,
                     HidAnalogStickState joyStickPosLeft,
                     HidAnalogStickState joyStickPosRight) override {
        (void)keysHeld;
        (void)touchPos;
        (void)joyStickPosLeft;
        (void)joyStickPosRight;

        if (keysDown & (HidNpadButton_L | HidNpadButton_AnyLeft)) {
            m_page = (m_page + m_pages.size() - 1) % m_pages.size();
            return true;
        }
        if (keysDown & (HidNpadButton_R | HidNpadButton_AnyRight)) {
            m_page = (m_page + 1) % m_pages.size();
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
    std::size_t m_page = 0;
    std::vector<InfoPage> m_pages;
};

class GuiMain : public tsl::Gui {
public:
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame(
            "NX-Achievements", std::string(VERSION) + " - readable mode");
        frame->setContent(new ReadableInfo());
        return frame;
    }
};

class OverlayNXA : public tsl::Overlay {
public:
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
