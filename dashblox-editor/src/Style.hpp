#pragma once
// Colours, sizes and the little building blocks every panel is made of (rounded boxes, labels, icons),
// matched to Dashblox's modern editor. Sizes are written in "Dashblox pixels" (measured on a 1396 x 802
// Roblox window) and turned into GD points by px(): the editor comes out the same size on screen.

#include <Geode/Geode.hpp>

namespace dbx {
using namespace geode::prelude;

struct Theme {
    ccColor3B panel;        // panels and the toolbar
    ccColor3B edge;         // their thin outline
    ccColor3B button;       // square buttons, dropdowns, fields
    ccColor3B hover;        // selected tab, pressed
    ccColor3B accent;       // the active tool, selected tile
    ccColor3B text;
    ccColor3B dim;          // counts, hints
    ccColor3B tile;         // object tiles
    ccColor3B onBg;         // a toggle that's on (Snap, Properties)
    ccColor3B onText;
    ccColor3B sep;          // separators
    ccColor3B warn;         // red text (Exit)
};

inline Theme themeNamed(std::string const& name) {
    // presets from Dashblox's Settings > Editor theme
    if (name == "Midnight")
        return {{16, 22, 42}, {40, 50, 80}, {28, 38, 66}, {44, 56, 92}, {86, 196, 255}, {236, 240, 250},
                {140, 152, 182}, {24, 32, 56}, {236, 240, 250}, {16, 22, 42}, {44, 54, 86}, {255, 90, 90}};
    if (name == "Graphite")
        return {{30, 31, 35}, {58, 60, 66}, {46, 48, 54}, {62, 64, 72}, {56, 132, 255}, {240, 240, 242},
                {150, 152, 160}, {40, 42, 47}, {240, 240, 242}, {30, 31, 35}, {66, 68, 76}, {255, 90, 90}};
    if (name == "Ember")
        return {{30, 20, 16}, {64, 44, 34}, {52, 36, 28}, {74, 52, 40}, {255, 160, 50}, {250, 238, 228},
                {176, 150, 132}, {44, 30, 24}, {250, 238, 228}, {30, 20, 16}, {74, 52, 40}, {255, 96, 80}};
    if (name == "Dusk")
        return {{28, 22, 40}, {56, 46, 78}, {46, 36, 66}, {64, 52, 92}, {190, 160, 255}, {242, 238, 252},
                {160, 150, 186}, {38, 30, 56}, {242, 238, 252}, {28, 22, 40}, {64, 52, 92}, {255, 96, 110}};
    if (name == "Paper")
        return {{240, 241, 244}, {206, 209, 216}, {225, 227, 232}, {208, 211, 218}, {40, 110, 240}, {25, 27, 32},
                {108, 112, 122}, {226, 228, 233}, {25, 27, 32}, {240, 241, 244}, {206, 209, 216}, {220, 50, 50}};
    // Ink (Dashblox's default)
    return {{10, 11, 14}, {38, 40, 48}, {28, 30, 36}, {44, 47, 56}, {56, 132, 255}, {240, 240, 242},
            {150, 153, 163}, {24, 26, 31}, {245, 245, 245}, {12, 12, 14}, {45, 48, 56}, {240, 70, 70}};
}

inline Theme const& theme() {
    static Theme t;
    static std::string last = "?";
    auto name = Mod::get()->getSettingValue<std::string>("theme");
    if (name != last) {
        last = name;
        t = themeNamed(name);
    }
    return t;
}

inline GLubyte panelOpacity() {
    auto v = Mod::get()->getSettingValue<int64_t>("opacity");
    return (GLubyte)std::clamp<int64_t>(v * 255 / 100, 40, 255);
}

// Dashblox pixels -> GD points
inline float K() {
    auto win = CCDirector::get()->getWinSize();
    float size = (float)Mod::get()->getSettingValue<int64_t>("ui-size") / 100.f;
    return win.height / 802.f * std::clamp(size, 0.5f, 2.f);
}
inline float px(float v) { return v * K(); }

// a rounded box (corner radius r, all in Dashblox px). Falls back to a plain box if the shape is missing.
inline CCNode* box(float w, float h, float r, ccColor3B color, GLubyte opacity = 255) {
    float wp = px(w), hp = px(h), rp = std::max(px(r), 0.5f);
    // rr16.png is 16 points with 4-point corners (its 9-slice corners are ~5.4 points): scale it so the
    // corners come out rp, but never so far that the corners of a small box would overlap
    float s = std::min({rp / 4.f, wp / 11.f, hp / 11.f});
    s = std::max(s, 0.01f);
    auto spr = CCScale9Sprite::create("rr16.png"_spr);
    if (spr) {
        spr->setContentSize({wp / s, hp / s});
        spr->setScale(s);
        spr->setColor(color);
        spr->setOpacity(opacity);
        spr->setAnchorPoint({0, 0});
        // the holder has the box's real size in points, for layouts and hit tests
        auto holder = CCNode::create();
        holder->setContentSize({wp, hp});
        holder->addChild(spr);
        return holder;
    }
    auto layer = CCLayerColor::create({color.r, color.g, color.b, opacity}, wp, hp);
    return layer;
}

// recolour a box made by box()
inline void tint(CCNode* b, ccColor3B color, GLubyte opacity = 255) {
    if (!b) return;
    if (auto lc = typeinfo_cast<CCLayerColor*>(b)) {
        lc->setColor(color);
        lc->setOpacity(opacity);
        return;
    }
    if (auto kids = b->getChildren()) {
        for (auto child : CCArrayExt<CCNode*>(kids)) {
            if (auto rgba = typeinfo_cast<CCRGBAProtocol*>(child)) {
                rgba->setColor(color);
                rgba->setOpacity(opacity);
            }
        }
    }
}

// the bundled font if it made it into the mod, else GD's chat font
inline char const* uiFont(bool bold) {
    static int ok = -1;
    if (ok < 0) {
        auto test = CCLabelBMFont::create("a", "dbx-semibold.fnt"_spr);
        ok = test ? 1 : 0;
    }
    if (!ok) return "chatFont.fnt";
    return bold ? "dbx-bold.fnt"_spr : "dbx-semibold.fnt"_spr;
}

// text in Source Sans (Dashblox's UI font is close to it). size = font size in Dashblox px.
inline CCLabelBMFont* label(std::string const& text, float size, bool bold, ccColor3B color) {
    CCLabelBMFont* lbl = CCLabelBMFont::create(text.c_str(), bold ? "dbx-bold.fnt"_spr : "dbx-semibold.fnt"_spr);
    float em = 16.f;   // the generated fonts are 64 px UHD = 16 points
    if (!lbl) {
        lbl = CCLabelBMFont::create(text.c_str(), "chatFont.fnt");
        em = 22.f;
    }
    if (!lbl) lbl = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
    lbl->setScale(px(size) / em);
    lbl->setColor(color);
    return lbl;
}

inline void setText(CCLabelBMFont* lbl, std::string const& text) {
    if (lbl && std::string(lbl->getString()) != text) lbl->setString(text.c_str());
}

// a white icon from resources/icons, size in Dashblox px. A text stand-in if it's missing.
inline CCNode* icon(char const* name, float size, ccColor3B color, char const* fallback = "?") {
    auto spr = CCSprite::create(fmt::format("{}/{}.png", Mod::get()->getID(), name).c_str());
    if (spr) {
        spr->setScale(px(size) / std::max(spr->getContentSize().width, 1.f));
        spr->setColor(color);
        return spr;
    }
    return label(fallback, size, true, color);
}

inline void tintIcon(CCNode* n, ccColor3B color) {
    if (auto rgba = typeinfo_cast<CCRGBAProtocol*>(n)) rgba->setColor(color);
}

// fit any node into a square of `size` Dashblox px
inline void fitInto(CCNode* n, float size) {
    auto cs = n->getContentSize();
    float m = std::max({cs.width, cs.height, 1.f});
    n->setScale(px(size) / m);
}

inline std::string fmtNum(float v, int maxDecimals = 2) {
    auto s = fmt::format("{:.{}f}", v, maxDecimals);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

} // namespace dbx
