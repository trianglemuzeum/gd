#pragma once
// The Dashblox editor UI, laid over GD's editor: the toolbar along the top, the object palette on the
// left (Build tool), Properties / Explorer on the right, and the status line at the bottom left.
// GD's own editor buttons are hidden; everything here calls GD's own editor functions, so placing,
// selecting, undo, groups, saving and playtesting are GD's.

#include "Style.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CreateMenuItem.hpp>
#include <Geode/binding/EditButtonBar.hpp>
#include <Geode/binding/EditorPauseLayer.hpp>
#include <Geode/binding/EditorUI.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJSpriteColor.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/ObjectToolbox.hpp>
#include <Geode/binding/UndoObject.hpp>
#include <Geode/ui/TextInput.hpp>

#if defined(GEODE_IS_WINDOWS)
// to double-check a key is still down (a key let go while GD wasn't focused never sends key-up)
extern "C" __declspec(dllimport) short __stdcall GetAsyncKeyState(int vKey);
#endif

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace dbx {

enum class Tool { Select, Build, Erase, Pan };

// sizes (Dashblox px)
constexpr float TB_Y = 11.f, TB_H = 33.f, BTN = 27.f, DOCK_TOP = 50.f, PAL_W = 247.f, DOCK_W = 218.f;
constexpr float TILE = 38.f, TILE_GAP = 7.f;

struct Area {
    CCRect r;
    bool on = false;
};

// GD's build tabs, in GD's order, with the names Dashblox gives the same groups
inline std::string tabName(int i) {
    static char const* names[] = {"Blocks", "Outlines", "Slopes", "Hazards", "3D", "Gameplay", "Monsters", "Pixel",
                                  "Collectibles", "Particles", "Decoration", "Animated", "Triggers", "Logic", "World"};
    if (i >= 0 && i < (int)(sizeof(names) / sizeof(names[0]))) return names[i];
    return fmt::format("Tab {}", i + 1);
}

inline std::string objectName(int id) {
    std::string f;
    if (auto tb = ObjectToolbox::sharedState()) {
        if (auto fr = tb->intKeyToFrame(id)) f = fr;
    }
    if (f.empty()) return fmt::format("Object {}", id);
    if (f.size() > 4 && f.ends_with(".png")) f.resize(f.size() - 4);
    if (f.size() > 4 && f.compare(f.size() - 4, 4, "_001") == 0) f.resize(f.size() - 4);
    if (f.starts_with("edit_e")) f = f.substr(6);
    else if (f.starts_with("edit_")) f = f.substr(5);
    for (auto& c : f) {
        if (c == '_') c = ' ';
    }
    if (!f.empty()) f[0] = (char)std::toupper((unsigned char)f[0]);
    return f;
}

inline std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

class Shell : public CCNode {
public:
    static Shell* create(EditorUI* ui) {
        auto ret = new Shell();
        if (ret->init(ui)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    // ------------------------------------------------------------------ state other code asks about
    Tool tool() const {
        if (m_pan) return Tool::Pan;
        switch (m_ui->m_selectedMode) {
            case 1: return Tool::Erase;
            case 2: return Tool::Build;
            default: return Tool::Select;
        }
    }
    bool playtesting() const { return m_lel->m_playbackMode != PlaybackMode::Not; }
    bool panTool() const { return m_pan && !playtesting(); }

    bool textFocused() const {
        return (m_search && m_search->isFocused()) || (m_filter && m_filter->isFocused()) || m_fieldFocused;
    }

    // a point (screen points) is over this UI: GD's editor shouldn't place, select or pan there
    bool touchOnUI(CCPoint p) {
        if (m_dropdown) return true;
        for (auto& a : areas())
            if (a.on && a.r.containsPoint(p)) return true;
        return false;
    }

    // ------------------------------------------------------------------ setup
    bool init(EditorUI* ui) {
        if (!CCNode::init()) return false;
        m_ui = ui;
        m_lel = ui->m_editorLayer;
        auto win = CCDirector::get()->getWinSize();
        this->setContentSize(win);
        this->setID("dashblox-editor"_spr);
        m_W = win.width / K();
        m_H = win.height / K();
        collectObjects();
        buildToolbar();
        buildPalette();
        buildRightDock();
        buildStatus();
        // GD's editor: place on drag in Build, select with a drag box in Select, move by dragging
        if (!m_ui->m_swipeEnabled && m_ui->m_swipeBtn) m_ui->toggleSwipe(m_ui->m_swipeBtn);
        if (!m_ui->m_freeMoveEnabled && m_ui->m_freeMoveBtn) m_ui->toggleFreeMove(m_ui->m_freeMoveBtn);
        m_ui->m_toolbarHeight = 0.f;
        hideGD();
        this->scheduleUpdate();
        return true;
    }

    // ------------------------------------------------------------------ positions
    // x, y from the top left in Dashblox px -> a point
    CCPoint at(float x, float y) const { return {px(x), px(m_H - y)}; }

    void place(CCNode* n, float x, float y, float w, float h) {
        // n is anchored bottom-left; (x, y) is its top-left corner in Dashblox px
        n->setAnchorPoint({0, 0});
        n->setPosition({px(x), px(m_H - y - h)});
    }

    // ------------------------------------------------------------------ GD's objects per tab
    struct Tab {
        std::string name;
        std::vector<int> ids;
        int iconId = 0;
    };
    std::vector<Tab> m_tabs;
    std::unordered_map<int, CreateMenuItem*> m_gdItem;     // object id -> GD's own create button

    void collectObjects() {
        m_tabs.clear();
        m_tabs.push_back({"Recent", {}, 0});
        if (auto bars = m_ui->m_createButtonBars) {
            int i = 0;
            for (auto bar : CCArrayExt<EditButtonBar*>(bars)) {
                Tab t;
                t.name = tabName(i++);
                if (bar && bar->m_buttonArray) {
                    for (auto obj : CCArrayExt<CCObject*>(bar->m_buttonArray)) {
                        auto item = typeinfo_cast<CreateMenuItem*>(obj);
                        if (!item || item->m_objectID <= 0) continue;
                        t.ids.push_back(item->m_objectID);
                        if (!m_gdItem.contains(item->m_objectID)) m_gdItem[item->m_objectID] = item;
                    }
                }
                if (!t.ids.empty()) {
                    t.iconId = t.ids.front();
                    m_tabs.push_back(std::move(t));
                }
            }
        }
        // recent objects from earlier sessions
        auto saved = Mod::get()->getSavedValue<std::vector<int>>("recent", {});
        for (int id : saved)
            if (m_gdItem.contains(id)) m_tabs[0].ids.push_back(id);
        m_tabs[0].iconId = m_tabs.size() > 1 ? m_tabs[1].iconId : 1;
    }

    // ================================================================== toolbar
    CCNode* m_toolbar = nullptr;
    CCMenu* m_tbMenu = nullptr;
    struct IconBtn {
        CCMenuItemSpriteExtra* item = nullptr;
        CCNode* bg = nullptr;
        CCNode* icon = nullptr;
    };
    IconBtn m_toolBtn[4];
    IconBtn m_undoBtn, m_redoBtn, m_musicBtn, m_playBtn, m_stopBtn;
    CCLabelBMFont* m_layerLabel = nullptr;
    struct TextBtn {
        CCMenuItemSpriteExtra* item = nullptr;
        CCNode* bg = nullptr;
        CCLabelBMFont* text = nullptr;
        float w = 0;
    };
    TextBtn m_snapBtn, m_moveDrop, m_turnDrop, m_colorDrop, m_explorerBtn, m_propsBtn;
    bool m_snap = false;
    float m_moveStep = 0.03125f;   // blocks
    float m_turnStep = 45.f;       // degrees
    int m_paintColor = 0;          // colour channel new objects get (0 = their own)
    bool m_showExplorer = false, m_showProps = true;
    bool m_pan = false;
    bool m_camKey[4] = {}; // W, A, S, D held for moving the view

    IconBtn iconButton(char const* name, char const* fallback, std::function<void()> cb, float size = BTN) {
        auto const& t = theme();
        IconBtn b;
        auto node = CCNode::create();
        node->setContentSize({px(size), px(size)});
        b.bg = box(size, size, 6, t.button);
        node->addChild(b.bg);
        b.icon = icon(name, size * 0.6f, t.text, fallback);
        b.icon->setPosition({px(size) / 2, px(size) / 2});
        node->addChild(b.icon);
        b.item = CCMenuItemExt::createSpriteExtra(node, [cb](CCMenuItemSpriteExtra*) { cb(); });
        b.item->m_scaleMultiplier = 1.f;
        return b;
    }

    TextBtn textButton(std::string const& text, float w, float h, bool chevron, std::function<void()> cb) {
        auto const& t = theme();
        TextBtn b;
        b.w = w;
        auto node = CCNode::create();
        node->setContentSize({px(w), px(h)});
        b.bg = box(w, h, 6, t.button);
        node->addChild(b.bg);
        b.text = label(text, 11.f, true, t.text);
        b.text->setAnchorPoint({chevron ? 0.f : 0.5f, 0.5f});
        b.text->setPosition({chevron ? px(8) : px(w) / 2, px(h) / 2});
        node->addChild(b.text);
        if (chevron) {
            auto ch = icon("chevron", 11.f, t.text, "v");
            ch->setPosition({px(w - 11), px(h) / 2});
            node->addChild(ch);
        }
        b.item = CCMenuItemExt::createSpriteExtra(node, [cb](CCMenuItemSpriteExtra*) { cb(); });
        b.item->m_scaleMultiplier = 1.f;
        return b;
    }

    void setToggle(TextBtn& b, bool on) {
        auto const& t = theme();
        tint(b.bg, on ? t.onBg : t.button);
        if (b.text) b.text->setColor(on ? t.onText : t.text);
    }

    void addSep(float x) {
        auto line = CCLayerColor::create({theme().sep.r, theme().sep.g, theme().sep.b, 255}, std::max(px(1), 1.f), px(20));
        place(line, x, TB_Y + (TB_H - 20) / 2, 1, 20);
        m_toolbar->addChild(line);
    }

    void putItem(CCMenuItemSpriteExtra* item, float x, float w, float h) {
        // menu items are centred
        item->setPosition({px(x + w / 2), px(m_H - (TB_Y + TB_H / 2))});
        m_tbMenu->addChild(item);
    }

    void buildToolbar() {
        auto const& t = theme();
        m_toolbar = CCNode::create();
        m_toolbar->setID("toolbar"_spr);
        this->addChild(m_toolbar, 10);
        auto bg = box(m_W - 14, TB_H, 9, t.panel, panelOpacity());
        place(bg, 8, TB_Y, m_W - 14, TB_H);
        m_toolbar->addChild(bg);
        m_tbMenu = CCMenu::create();
        m_tbMenu->setPosition({0, 0});
        m_toolbar->addChild(m_tbMenu, 1);

        float x = 15, step = BTN + 3;
        auto add = [&](IconBtn b) { putItem(b.item, x, BTN, BTN); x += step; return b; };
        add(iconButton("menu", "=", [this] { m_ui->onPause(nullptr); }));
        add(iconButton("gear", "*", [this] { m_ui->onSettings(nullptr); }));
        addSep(x + 1); x += 6;
        char const* tools[] = {"pencil", "plus", "trash", "pan"};
        char const* fb[] = {"1", "+", "x", "4"};
        for (int i = 0; i < 4; i++) m_toolBtn[i] = add(iconButton(tools[i], fb[i], [this, i] { setTool((Tool)i); }));
        addSep(x + 1); x += 6;
        m_undoBtn = add(iconButton("undo", "<", [this] { undo(); }));
        m_redoBtn = add(iconButton("redo", ">", [this] { redo(); }));
        addSep(x + 1); x += 6;
        // layers: All, previous, the layer, next
        {
            auto all = iconButton("rewind", "<<", [this] { setLayer(-1); }, BTN);
            tint(all.bg, t.panel, 0);
            putItem(all.item, x, BTN, BTN);
            x += BTN;
        }
        auto prev = iconButton("tri_left", "<", [this] { m_ui->onGroupDown(m_ui->m_layerPrevBtn); }, BTN);
        tint(prev.bg, t.panel, 0);
        putItem(prev.item, x, BTN, BTN);
        x += BTN;
        m_layerLabel = label("All", 12.f, true, t.text);
        m_layerLabel->setPosition(at(x + 14, TB_Y + TB_H / 2));
        m_toolbar->addChild(m_layerLabel, 2);
        x += 28;
        auto next = iconButton("tri_right", ">", [this] { m_ui->onGroupUp(m_ui->m_layerNextBtn); }, BTN);
        tint(next.bg, t.panel, 0);
        putItem(next.item, x, BTN, BTN);

        // right side, from the right edge
        float r = m_W - 6 - 6;
        auto addR = [&](IconBtn b) { r -= BTN; putItem(b.item, r, BTN, BTN); r -= 3; return b; };
        auto addRT = [&](TextBtn b, float h) {
            r -= b.w;
            b.item->setPosition({px(r + b.w / 2), px(m_H - (TB_Y + TB_H / 2))});
            m_tbMenu->addChild(b.item);
            r -= 4;
            (void)h;
            return b;
        };
        m_playBtn = addR(iconButton("play", ">", [this] { playtest(); }));
        m_stopBtn = addR(iconButton("stop", "#", [this] { stopPlaytest(); }));
        m_musicBtn = addR(iconButton("music", "m", [this] { m_ui->onPlayback(m_ui->m_playbackBtn); }));
        r -= 3;
        addSepAt(r);
        r -= 6;
        m_propsBtn = addRT(textButton("Properties", 62, 25, false, [this] { m_showProps = !m_showProps; layoutDock(); }), 25);
        m_explorerBtn = addRT(textButton("Explorer", 52, 25, false, [this] { m_showExplorer = !m_showExplorer; layoutDock(); }), 25);
        r -= 2;
        addSepAt(r);
        r -= 6;
        addR(iconButton("zoom_in", "+", [this] { m_ui->zoomIn(nullptr); }));
        addR(iconButton("zoom_out", "-", [this] { m_ui->zoomOut(nullptr); }));
        r -= 2;
        addSepAt(r);
        r -= 6;
        m_colorDrop = addRT(textButton("No color", 86, 25, true, [this] { openColorDrop(); }), 25);
        m_turnDrop = addRT(textButton("Turn 45\u00b0", 86, 25, true, [this] { openTurnDrop(); }), 25);
        m_moveDrop = addRT(textButton("Move 0.03125", 92, 25, true, [this] { openMoveDrop(); }), 25);
        m_snapBtn = addRT(textButton("Snap", 38, 25, false, [this] { toggleSnap(); }), 25);
        m_tbRight = r;
        m_tbLeftEnd = x + BTN;
        m_snap = m_ui->m_snapSelected;      // GD's own Snap toggle
        m_moveStep = (float)Mod::get()->getSavedValue<double>("move-step", 0.03125);
        m_turnStep = (float)Mod::get()->getSavedValue<double>("turn-step", 45.0);
        m_showExplorer = Mod::get()->getSavedValue<bool>("explorer", false);
        m_showProps = Mod::get()->getSavedValue<bool>("properties", true);
        refreshToolbarTexts();
    }
    float m_tbRight = 0, m_tbLeftEnd = 0;

    void addSepAt(float x) { addSep(x); }

    void refreshToolbarTexts() {
        setText(m_moveDrop.text, "Move " + fmtNum(m_moveStep, 5));
        setText(m_turnDrop.text, "Turn " + fmtNum(m_turnStep, 2) + "\u00b0");
        setText(m_colorDrop.text, m_paintColor == 0 ? "No color" : colorName(m_paintColor));
        setToggle(m_snapBtn, m_snap);
        setToggle(m_explorerBtn, m_showExplorer);
        setToggle(m_propsBtn, m_showProps);
    }

    static std::string colorName(int c) {
        switch (c) {
            case 0: return "None";
            case 1000: return "BG";
            case 1001: return "G1";
            case 1002: return "Line";
            case 1003: return "3DL";
            case 1004: return "Obj";
            case 1009: return "G2";
            case 1010: return "Black";
            case 1011: return "White";
            case 1012: return "Lighter";
            default: return fmt::format("Color {}", c);
        }
    }

    // ------------------------------------------------------------------ dropdowns
    CCNode* m_dropdown = nullptr;
    CCRect m_dropRect;

    void closeDropdown() {
        if (m_dropdown) {
            m_dropdown->removeFromParent();
            m_dropdown = nullptr;
        }
    }

    // a list under a toolbar button; options: (text, selected, action)
    struct Option {
        std::string text;
        bool selected;
        std::function<void()> fn;
    };
    void openDropdown(CCNode* anchorItem, float w, std::vector<Option> opts) {
        bool same = m_dropdown && m_dropOwner == anchorItem;
        closeDropdown();
        if (same) return;
        m_dropOwner = anchorItem;
        auto const& t = theme();
        float rowH = 22.f, pad = 5.f;
        float h = pad * 2 + rowH * opts.size();
        // under the button
        auto wp = anchorItem->getPosition();
        float x = wp.x / K() - w / 2;
        float y = TB_Y + TB_H + 4;
        x = std::clamp(x, 6.f, m_W - w - 6);
        auto node = CCNode::create();
        auto bg = box(w, h, 8, t.panel, 250);
        place(bg, x, y, w, h);
        node->addChild(bg);
        auto menu = CCMenu::create();
        menu->setPosition({0, 0});
        node->addChild(menu, 1);
        float ry = y + pad;
        for (auto& o : opts) {
            auto rowNode = CCNode::create();
            rowNode->setContentSize({px(w - pad * 2), px(rowH - 2)});
            auto rbg = box(w - pad * 2, rowH - 2, 5, o.selected ? t.onBg : t.panel, o.selected ? 255 : 0);
            rowNode->addChild(rbg);
            auto lbl = label(o.text, 11.f, true, o.selected ? t.onText : t.text);
            lbl->setAnchorPoint({0, 0.5f});
            lbl->setPosition({px(6), px(rowH - 2) / 2});
            rowNode->addChild(lbl);
            auto fn = o.fn;
            auto item = CCMenuItemExt::createSpriteExtra(rowNode, [this, fn](CCMenuItemSpriteExtra*) {
                fn();
                closeDropdown();
                refreshToolbarTexts();
            });
            item->m_scaleMultiplier = 1.f;
            item->setPosition({px(x + w / 2), px(m_H - (ry + (rowH - 2) / 2))});
            menu->addChild(item);
            ry += rowH;
        }
        this->addChild(node, 50);
        m_dropdown = node;
        m_dropRect = CCRect(px(x), px(m_H - y - h), px(w), px(h));
    }
    CCNode* m_dropOwner = nullptr;

    void openMoveDrop() {
        std::vector<Option> o;
        for (float s : {0.03125f, 0.0625f, 0.125f, 0.25f, 0.5f, 1.f, 2.f, 4.f})
            o.push_back({"Move " + fmtNum(s, 5), std::abs(s - m_moveStep) < 1e-6f, [this, s] {
                m_moveStep = s;
                Mod::get()->setSavedValue<double>("move-step", s);
            }});
        openDropdown(m_moveDrop.item, 92, o);
    }
    void openTurnDrop() {
        std::vector<Option> o;
        for (float s : {15.f, 26.57f, 45.f, 63.43f, 90.f})
            o.push_back({"Turn " + fmtNum(s, 2) + "\u00b0", std::abs(s - m_turnStep) < 1e-3f, [this, s] {
                m_turnStep = s;
                Mod::get()->setSavedValue<double>("turn-step", s);
            }});
        openDropdown(m_turnDrop.item, 92, o);
    }
    void openColorDrop() {
        std::vector<Option> o;
        for (int c : {0, 1004, 1000, 1001, 1009, 1002, 1003, 1010, 1011, 1, 2, 3, 4, 5, 6, 7, 8}) {
            o.push_back({c == 0 ? "No color" : colorName(c), c == m_paintColor, [this, c] {
                m_paintColor = c;
                // the colour goes on the selection too
                auto sel = selection();
                if (sel->count()) {
                    m_ui->createUndoObject(UndoCommand::Transform, true);
                    for (auto obj : CCArrayExt<GameObject*>(sel))
                        if (obj->m_baseColor && c != 0) obj->m_baseColor->m_colorID = c;
                    toast(c == 0 ? "New objects keep their own color" : "Color " + colorName(c));
                }
            }});
        }
        openDropdown(m_colorDrop.item, 96, o);
    }

    void toggleSnap() {
        if (!m_ui->m_snapBtn) return;
        m_ui->toggleSnap(m_ui->m_snapBtn);
        m_snap = m_ui->m_snapSelected;
        refreshToolbarTexts();
        toast(m_snap ? "Snap on" : "Snap off");
    }

    // ================================================================== palette (Build tool)
    CCNode* m_palette = nullptr;
    geode::TextInput* m_search = nullptr;
    CCMenu* m_tabMenu = nullptr;
    CCMenu* m_gridMenu = nullptr;
    CCNode* m_gridClip = nullptr;
    CCNode* m_gridContent = nullptr;
    CCLabelBMFont* m_tabTitle = nullptr;
    CCLabelBMFont* m_tabCount = nullptr;
    TextBtn m_namesBtn;
    bool m_names = false;
    int m_tab = 1;
    float m_palH = 0, m_gridTop = 0, m_gridH = 0, m_gridScroll = 0, m_gridContentH = 0;
    struct TabBtn {
        CCMenuItemSpriteExtra* item;
        CCNode* bg;
        CCLabelBMFont* text;
    };
    std::vector<TabBtn> m_tabBtns;
    struct Tile {
        int id;
        CCMenuItemSpriteExtra* item;
        CCNode* ring;
        float y;   // top of the tile inside the grid, Dashblox px
    };
    std::vector<Tile> m_tiles;
    std::string m_query;

    float palX() const { return 6; }

    // a text field without its own background (it sits on one of our boxes); w, h in Dashblox px
    geode::TextInput* field(float w, float h, char const* placeholder) {
        auto const& t = theme();
        auto in = geode::TextInput::create(CCSize(px(w), px(h)), placeholder, uiFont(false));
        if (!in) return nullptr;
        in->hideBG();
        in->setAnchorPoint({0, 0.5f});
        in->setPadding({px(2), 0});
        float em = std::string(uiFont(false)) == "chatFont.fnt" ? 22.f : 16.f;
        in->setFontScale(px(11.f) / em);
        in->setPlaceholderScale(px(11.f) / em);
        in->setTextColor({t.text.r, t.text.g, t.text.b, 255});
        in->setPlaceholderColor({t.dim.r, t.dim.g, t.dim.b, 255});
        in->setCaretColor({t.accent.r, t.accent.g, t.accent.b, 255});
        in->setSelectionColor({t.accent.r, t.accent.g, t.accent.b, 110});
        return in;
    }

    void buildPalette() {
        auto const& t = theme();
        m_palette = CCNode::create();
        m_palette->setID("palette"_spr);
        this->addChild(m_palette, 5);
        m_palH = m_H - DOCK_TOP - 32;
        auto bg = box(PAL_W, m_palH, 10, t.panel, panelOpacity());
        place(bg, palX(), DOCK_TOP, PAL_W, m_palH);
        m_palette->addChild(bg);

        // search
        auto sbg = box(PAL_W - 16, 24, 7, t.button);
        place(sbg, palX() + 8, DOCK_TOP + 8, PAL_W - 16, 24);
        m_palette->addChild(sbg);
        m_search = field(PAL_W - 64, 22, "Search all objects");
        if (m_search) {
            m_search->setPosition(at(palX() + 10, DOCK_TOP + 8 + 12));
            m_search->setCallback([this](std::string const& s) {
                m_query = lower(s);
                showTab(m_tab, false);
            });
            m_palette->addChild(m_search, 2);
        }
        auto key = box(36, 16, 4, t.hover);
        place(key, palX() + PAL_W - 8 - 4 - 36, DOCK_TOP + 8 + 4, 36, 16);
        m_palette->addChild(key);
        auto keyText = label("Ctrl+F", 9.f, true, t.dim);
        keyText->setPosition(at(palX() + PAL_W - 8 - 4 - 18, DOCK_TOP + 8 + 12));
        m_palette->addChild(keyText, 1);

        // tabs down the left
        m_tabMenu = CCMenu::create();
        m_tabMenu->setPosition({0, 0});
        m_palette->addChild(m_tabMenu, 2);
        float ty = DOCK_TOP + 40;
        float avail = m_palH - 48;
        float th = std::clamp(avail / std::max<size_t>(m_tabs.size(), 1), 30.f, 46.f);
        for (size_t i = 0; i < m_tabs.size(); i++) {
            auto node = CCNode::create();
            node->setContentSize({px(44), px(th - 2)});
            auto tbg = box(44, th - 2, 7, t.hover, 0);
            node->addChild(tbg);
            CCNode* ic = nullptr;
            if (i == 0) ic = icon("search", 18, t.text, "*");
            else ic = objectSprite(m_tabs[i].iconId, 19);
            if (ic) {
                ic->setPosition({px(22), px(th - 2) - px(th >= 40 ? 15 : 12)});
                node->addChild(ic);
            }
            auto txt = label(m_tabs[i].name, 8.5f, true, t.text);
            txt->setPosition({px(22), px(th >= 40 ? 8 : 6)});
            float maxW = px(42);
            if (txt->getScaledContentSize().width > maxW) txt->setScale(txt->getScale() * maxW / txt->getScaledContentSize().width);
            node->addChild(txt);
            int idx = (int)i;
            auto item = CCMenuItemExt::createSpriteExtra(node, [this, idx](CCMenuItemSpriteExtra*) {
                if (m_search && !m_search->getString().empty()) m_search->setString("", false);
                m_query.clear();
                showTab(idx, false);
            });
            item->m_scaleMultiplier = 1.f;
            item->setPosition(at(palX() + 6 + 22, ty + (th - 2) / 2));
            m_tabMenu->addChild(item);
            m_tabBtns.push_back({item, tbg, txt});
            ty += th;
        }

        // title row
        float ox = palX() + 56;
        m_tabTitle = label("Blocks", 12.5f, true, t.text);
        m_tabTitle->setAnchorPoint({0, 0.5f});
        m_tabTitle->setPosition(at(ox, DOCK_TOP + 40 + 11));
        m_palette->addChild(m_tabTitle, 1);
        m_tabCount = label("0", 9.f, true, t.dim);
        m_tabCount->setAnchorPoint({0, 0.5f});
        m_palette->addChild(m_tabCount, 1);
        auto menu = CCMenu::create();
        menu->setPosition({0, 0});
        m_palette->addChild(menu, 2);
        m_namesBtn = textButton("Names", 40, 19, false, [this] {
            m_names = !m_names;
            setToggle(m_namesBtn, m_names);
            showTab(m_tab, true);
        });
        m_namesBtn.item->setPosition(at(palX() + PAL_W - 8 - 20, DOCK_TOP + 40 + 11));
        menu->addChild(m_namesBtn.item);

        // the grid, clipped to the panel
        m_gridTop = DOCK_TOP + 40 + 28;
        m_gridH = m_palH - (m_gridTop - DOCK_TOP) - 8;
        auto stencil = CCLayerColor::create({255, 255, 255, 255}, px(PAL_W - 56 - 4), px(m_gridH));
        auto clip = CCClippingNode::create(stencil);
        clip->setPosition(at(ox - 2, m_gridTop + m_gridH));
        m_palette->addChild(clip, 1);
        m_gridClip = clip;
        m_gridContent = CCNode::create();
        clip->addChild(m_gridContent);
        m_gridMenu = CCMenu::create();
        m_gridMenu->setPosition({0, 0});
        m_gridContent->addChild(m_gridMenu);
        m_tab = Mod::get()->getSavedValue<int>("tab", 1);
        if (m_tab < 0 || m_tab >= (int)m_tabs.size()) m_tab = 1;
        showTab(m_tab, false);
    }

    // GD's own create button for an object (exactly how GD draws it), shown without GD's grey square.
    // It isn't in a menu, so it's only a picture; the tile around it is the button.
    std::vector<Ref<CreateMenuItem>> m_pictures;
    CCNode* objectSprite(int id, float size) {
        if (id <= 0) return nullptr;
        auto btn = m_ui->getCreateBtn(id, 4);
        if (!btn) return nullptr;
        hideSquare(btn);
        btn->setAnchorPoint({0.5f, 0.5f});
        fitInto(btn, size);
        m_pictures.push_back(btn);
        return btn;
    }
    static void hideSquare(CreateMenuItem* btn) {
        if (auto bs = typeinfo_cast<ButtonSprite*>(btn->getNormalImage())) {
            if (bs->m_BGSprite && bs->m_BGSprite->isVisible()) bs->m_BGSprite->setVisible(false);
        }
    }

    // one picture per object, made once (GD keeps every create button it makes)
    std::unordered_map<int, Ref<CCNode>> m_tileSprites;
    CCNode* tileSprite(int id) {
        auto it = m_tileSprites.find(id);
        if (it != m_tileSprites.end()) {
            auto n = it->second.data();
            if (n) n->removeFromParentAndCleanup(false);
            return n;
        }
        auto n = objectSprite(id, TILE - 10);
        m_tileSprites[id] = n;
        return n;
    }

    void showTab(int idx, bool keepScroll) {
        auto const& t = theme();
        if (idx < 0 || idx >= (int)m_tabs.size()) idx = 1;
        m_tab = idx;
        Mod::get()->setSavedValue("tab", idx);
        for (size_t i = 0; i < m_tabBtns.size(); i++)
            tint(m_tabBtns[i].bg, t.hover, (int)i == idx && m_query.empty() ? 255 : 0);
        // which objects
        std::vector<int> ids;
        std::string title;
        if (!m_query.empty()) {
            title = "Results";
            std::set<int> seen;
            for (size_t i = 1; i < m_tabs.size(); i++) {
                for (int id : m_tabs[i].ids) {
                    if (seen.contains(id)) continue;
                    auto name = lower(objectName(id));
                    if (name.find(m_query) != std::string::npos || std::to_string(id) == m_query ||
                        lower(m_tabs[i].name).find(m_query) != std::string::npos) {
                        ids.push_back(id);
                        seen.insert(id);
                    }
                }
            }
        } else {
            title = m_tabs[idx].name;
            ids = m_tabs[idx].ids;
        }
        setText(m_tabTitle, title);
        setText(m_tabCount, std::to_string(ids.size()));
        m_tabCount->setPosition(at(palX() + 56 + m_tabTitle->getScaledContentSize().width / K() + 5, DOCK_TOP + 40 + 12));
        // tiles
        m_gridMenu->removeAllChildren();
        m_tiles.clear();
        int cols = 4;
        float rowH = TILE + TILE_GAP + (m_names ? 11 : 0);
        float gx0 = 2;   // inside the clip
        for (size_t i = 0; i < ids.size(); i++) {
            int id = ids[i];
            int c = (int)(i % cols), row = (int)(i / cols);
            float tx = gx0 + c * (TILE + TILE_GAP);
            float ty = row * rowH;
            auto node = CCNode::create();
            node->setContentSize({px(TILE), px(TILE)});
            auto tbg = box(TILE, TILE, 7, t.tile);
            node->addChild(tbg);
            if (auto spr = tileSprite(id)) {
                spr->setPosition({px(TILE) / 2, px(TILE) / 2});
                node->addChild(spr);
            }
            auto ring = CCScale9Sprite::create("ring12.png"_spr);
            CCNode* ringNode = nullptr;
            if (ring) {
                float s = px(TILE) / 16.f;
                ring->setContentSize({16, 16});
                ring->setScale(s);
                ring->setPosition({px(TILE) / 2, px(TILE) / 2});
                ring->setColor(t.accent);
                ring->setVisible(false);
                node->addChild(ring, 3);
                ringNode = ring;
            }
            if (m_names) {
                auto nm = label(objectName(id), 7.5f, false, t.dim);
                nm->setPosition({px(TILE) / 2, -px(6)});
                float maxW = px(TILE + 4);
                if (nm->getScaledContentSize().width > maxW) nm->setScale(nm->getScale() * maxW / nm->getScaledContentSize().width);
                node->addChild(nm);
            }
            auto item = CCMenuItemExt::createSpriteExtra(node, [this, id](CCMenuItemSpriteExtra*) { pickObject(id); });
            item->m_scaleMultiplier = 1.f;
            item->setPosition({px(tx + TILE / 2), -px(ty + TILE / 2)});
            m_gridMenu->addChild(item);
            m_tiles.push_back({id, item, ringNode, ty});
        }
        int rows = ((int)ids.size() + cols - 1) / cols;
        m_gridContentH = rows * rowH;
        if (!keepScroll) m_gridScroll = 0;
        scrollGrid(0);
    }

    void scrollGrid(float dy) {
        float maxScroll = std::max(0.f, m_gridContentH - m_gridH + 4);
        m_gridScroll = std::clamp(m_gridScroll + dy, 0.f, maxScroll);
        // content is positioned from the clip's top-left
        m_gridContent->setPosition({0, px(m_gridH) + px(m_gridScroll)});
        // only tiles in view can be clicked (the rest are clipped, and mustn't catch clicks)
        for (auto& tl : m_tiles) {
            float top = tl.y - m_gridScroll;
            bool vis = top + TILE > 0 && top < m_gridH;
            bool inside = top >= -TILE * 0.35f && top + TILE <= m_gridH + TILE * 0.35f;
            tl.item->setVisible(vis);
            tl.item->setEnabled(vis && inside);
        }
    }

    void pickObject(int id) {
        auto it = m_gdItem.find(id);
        if (it != m_gdItem.end() && it->second) m_ui->onCreateButton(it->second);
        else m_ui->m_selectedObjectIndex = id;
        if (tool() != Tool::Build) setTool(Tool::Build);
    }

    void rememberRecent(int id) {
        auto& r = m_tabs[0].ids;
        r.erase(std::remove(r.begin(), r.end(), id), r.end());
        r.insert(r.begin(), id);
        if (r.size() > 32) r.resize(32);
        Mod::get()->setSavedValue("recent", r);
        if (m_tab == 0 && m_query.empty() && m_palette && m_palette->isVisible()) showTab(0, true);
    }

    // ================================================================== right dock: properties + explorer
    CCNode* m_props = nullptr;       // rebuilt when the selection changes
    CCNode* m_explorer = nullptr;
    geode::TextInput* m_filter = nullptr;
    bool m_fieldFocused = false;
    float m_propsH = 0;
    bool m_historyTab = false;
    CCNode* m_explorerList = nullptr;
    float m_explorerScroll = 0, m_explorerListH = 0, m_explorerViewH = 0, m_explorerTopY = 0;
    double m_explorerAt = -1;
    std::string m_explorerFilter;
    size_t m_explorerSig = 0;

    float dockX() const { return m_W - 6 - DOCK_W; }

    void buildRightDock() {
        layoutDock();
    }

    void layoutDock() {
        Mod::get()->setSavedValue("explorer", m_showExplorer);
        Mod::get()->setSavedValue("properties", m_showProps);
        refreshToolbarTexts();
        m_propSig = (size_t)-1;     // rebuild
        rebuildProps();
        rebuildExplorer(true);
    }

    // ---- properties
    size_t m_propSig = (size_t)-1;
    // values for objects you place next (Build tool)
    struct NewProps {
        float rotation = 0, scale = 1;
        bool flip = false, dontFade = false, dontEnter = false, noTouch = false;
        int enterChannel = 0;
    } m_new;

    CCArray* selection() {
        auto arr = m_ui->getSelectedObjects();
        return arr ? arr : CCArray::create();
    }

    size_t selectionSignature() {
        auto sel = selection();
        size_t h = sel->count() * 1000003u + (size_t)tool() * 7919u;
        if (sel->count()) {
            auto o = static_cast<GameObject*>(sel->objectAtIndex(0));
            h ^= std::hash<void*>()(o) + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= (size_t)(long long)(o->getObjectRotation() * 100) * 31u;
            h ^= (size_t)(long long)(o->m_scaleX * 1000) * 131u + (size_t)(long long)(o->m_scaleY * 1000) * 137u;
            h ^= (size_t)o->m_isFlipX * 17u + (size_t)o->m_isDontFade * 19u + (size_t)o->m_isDontEnter * 23u +
                 (size_t)o->m_isNoTouch * 29u + (size_t)(long long)o->m_enterChannel * 37u + (size_t)o->m_groupCount * 41u;
            if (o->m_baseColor) h ^= (size_t)(long long)o->m_baseColor->m_colorID * 43u;
        } else if (tool() == Tool::Build) {
            h ^= (size_t)m_ui->m_selectedObjectIndex * 47u;
        }
        return h;
    }

    struct Row {
        float y;
    };

    void rebuildProps() {
        if (m_props) {
            m_props->removeFromParent();
            m_props = nullptr;
        }
        m_fieldFocused = false;
        if (!m_showProps || playtesting()) {
            m_propsH = 0;
            return;
        }
        auto const& t = theme();
        auto sel = selection();
        int n = (int)sel->count();
        bool building = n == 0 && tool() == Tool::Build && m_ui->m_selectedObjectIndex > 0;
        GameObject* first = n ? static_cast<GameObject*>(sel->objectAtIndex(0)) : nullptr;

        // content first (to know the height), drawn top-down from y = 0
        auto content = CCNode::create();
        auto menu = CCMenu::create();
        menu->setPosition({0, 0});
        content->addChild(menu, 2);
        float y = 9;
        float x0 = 8, w = DOCK_W - 16;
        auto text = [&](std::string const& s, float size, bool bold, ccColor3B c, float x, float yy, float ax = 0) {
            auto l = label(s, size, bold, c);
            l->setAnchorPoint({ax, 0.5f});
            l->setPosition({px(x), -px(yy)});
            content->addChild(l, 1);
            return l;
        };
        std::string header = "Nothing selected";
        if (n == 1) header = objectName(first->m_objectID);
        else if (n > 1) header = fmt::format("{} objects", n);
        else if (building) header = "New " + objectName(m_ui->m_selectedObjectIndex);
        auto hl = text(header, 12.5f, true, t.text, x0, y + 6);
        float maxW = px(w);
        if (hl->getScaledContentSize().width > maxW) hl->setScale(hl->getScale() * maxW / hl->getScaledContentSize().width);
        y += 20;

        if (n > 0 || building) {
            float rotation = building ? m_new.rotation : first->getObjectRotation();
            float scale = building ? m_new.scale : first->m_scaleX;
            bool flip = building ? m_new.flip : first->m_isFlipX;
            int color = building ? m_paintColor : (first->m_baseColor ? first->m_baseColor->m_colorID : 0);
            int enter = building ? m_new.enterChannel : first->m_enterChannel;
            bool dontFade = building ? m_new.dontFade : first->m_isDontFade;
            bool dontEnter = building ? m_new.dontEnter : first->m_isDontEnter;
            bool noTouch = building ? m_new.noTouch : first->m_isNoTouch;

            auto section = [&](char const* s) {
                y += 4;
                text(s, 9.5f, true, t.dim, x0, y + 6);
                y += 16;
            };
            // a value with - and +
            auto numberRow = [&](char const* name, std::string const& value, std::function<void(int)> step) {
                text(name, 10.5f, true, t.text, x0, y + 11);
                float fx = x0 + 88;
                auto vb = box(78, 21, 5, t.button);
                vb->setPosition({px(fx), -px(y + 21)});
                content->addChild(vb);
                text(value, 10.5f, true, t.text, fx + 6, y + 11);
                for (int s = -1; s <= 1; s += 2) {
                    auto node = CCNode::create();
                    node->setContentSize({px(21), px(21)});
                    node->addChild(box(21, 21, 5, t.button));
                    auto ic = icon(s < 0 ? "minus" : "plus", 12, t.text, s < 0 ? "-" : "+");
                    ic->setPosition({px(10.5f), px(10.5f)});
                    node->addChild(ic);
                    auto item = CCMenuItemExt::createSpriteExtra(node, [step, s](CCMenuItemSpriteExtra*) { step(s); });
                    item->m_scaleMultiplier = 1.f;
                    item->setPosition({px(fx + 82 + (s < 0 ? 0 : 24) + 10.5f), -px(y + 10.5f)});
                    menu->addChild(item);
                }
                y += 26;
            };
            auto checkRow = [&](char const* name, bool on, std::function<void()> fn) {
                text(name, 11.f, true, t.text, x0 + 4, y + 10);
                auto node = CCNode::create();
                node->setContentSize({px(17), px(17)});
                node->addChild(box(17, 17, 4, on ? t.accent : t.button));
                if (on) {
                    auto ic = icon("check", 12, {255, 255, 255}, "v");
                    ic->setPosition({px(8.5f), px(8.5f)});
                    node->addChild(ic);
                }
                auto item = CCMenuItemExt::createSpriteExtra(node, [fn](CCMenuItemSpriteExtra*) { fn(); });
                item->m_scaleMultiplier = 1.f;
                item->setPosition({px(x0 + w - 10), -px(y + 10)});
                menu->addChild(item);
                y += 24;
            };
            auto buttonRow = [&](char const* name, std::string const& value, std::function<void()> fn) {
                text(name, 10.5f, true, t.text, x0, y + 11);
                float fx = x0 + 88, bw = w - 88;
                auto node = CCNode::create();
                node->setContentSize({px(bw), px(21)});
                node->addChild(box(bw, 21, 5, t.button));
                auto l = label(value, 10.5f, true, t.text);
                l->setAnchorPoint({0, 0.5f});
                l->setPosition({px(6), px(10.5f)});
                node->addChild(l);
                auto ch = icon("chevron", 10, t.text, "v");
                ch->setPosition({px(bw - 10), px(10.5f)});
                node->addChild(ch);
                auto item = CCMenuItemExt::createSpriteExtra(node, [fn](CCMenuItemSpriteExtra*) { fn(); });
                item->m_scaleMultiplier = 1.f;
                item->setPosition({px(fx + bw / 2), -px(y + 10.5f)});
                menu->addChild(item);
                y += 26;
            };

            section("Transform");
            numberRow("Rotation", fmtNum(rotation, 2), [this, building](int s) {
                if (building) m_new.rotation = std::fmod(m_new.rotation + s * m_turnStep, 360.f);
                else turn(s * m_turnStep);
                m_propSig = (size_t)-1;
            });
            numberRow("Scale", fmtNum(scale, 2) + ", " + fmtNum(building ? m_new.scale : first->m_scaleY, 2), [this, building](int s) {
                if (building) m_new.scale = std::clamp(m_new.scale + s * 0.25f, 0.25f, 4.f);
                else scaleSelection(s * 0.25f);
                m_propSig = (size_t)-1;
            });
            checkRow("Flipped", flip, [this, building] {
                if (building) m_new.flip = !m_new.flip;
                else flipX();
                m_propSig = (size_t)-1;
            });
            section("Appearance");
            buttonRow("Base color", color == 0 ? "None" : colorName(color), [this, building] {
                if (building) openColorDrop();
                else m_ui->editColor();
            });
            numberRow("Enter channel", std::to_string(enter), [this, building](int s) {
                if (building) m_new.enterChannel = std::max(0, m_new.enterChannel + s);
                else forSel([s](GameObject* o) { o->m_enterChannel = (short)std::max(0, o->m_enterChannel + s); });
                m_propSig = (size_t)-1;
            });
            checkRow("Don't fade", dontFade, [this, building, dontFade] {
                if (building) m_new.dontFade = !m_new.dontFade;
                else forSel([v = !dontFade](GameObject* o) { o->m_isDontFade = v; });
                m_propSig = (size_t)-1;
            });
            checkRow("Don't enter", dontEnter, [this, building, dontEnter] {
                if (building) m_new.dontEnter = !m_new.dontEnter;
                else forSel([v = !dontEnter](GameObject* o) { o->m_isDontEnter = v; });
                m_propSig = (size_t)-1;
            });
            section("Behavior");
            checkRow("No touch", noTouch, [this, building, noTouch] {
                if (building) m_new.noTouch = !m_new.noTouch;
                else forSel([v = !noTouch](GameObject* o) { o->m_isNoTouch = v; });
                m_propSig = (size_t)-1;
            });
            // tags: GD's groups
            text("Tags", 10.5f, true, t.text, x0, y + 11);
            float gx = x0 + 34;
            if (!building && first->m_groups && first->m_groupCount > 0) {
                for (int i = 0; i < first->m_groupCount && i < 6; i++) {
                    int g = (*first->m_groups)[i];
                    if (g <= 0) continue;
                    auto gl = label(std::to_string(g), 9.5f, true, t.text);
                    float gw = gl->getScaledContentSize().width / K() + 10;
                    auto gb = box(gw, 17, 8, t.hover);
                    gb->setPosition({px(gx), -px(y + 19)});
                    content->addChild(gb);
                    gl->setPosition({px(gx + gw / 2), -px(y + 10.5f)});
                    content->addChild(gl, 1);
                    gx += gw + 4;
                }
            }
            {
                auto node = CCNode::create();
                node->setContentSize({px(19), px(19)});
                node->addChild(box(19, 19, 5, t.button));
                auto ic = icon("plus", 11, t.text, "+");
                ic->setPosition({px(9.5f), px(9.5f)});
                node->addChild(ic);
                auto item = CCMenuItemExt::createSpriteExtra(node, [this, building](CCMenuItemSpriteExtra*) {
                    if (building) toast("Place it first, then add tags");
                    else m_ui->editGroup(m_ui->m_editGroupBtn);
                });
                item->m_scaleMultiplier = 1.f;
                item->setPosition({px(std::min(gx, x0 + w - 19) + 9.5f), -px(y + 10.5f)});
                menu->addChild(item);
            }
            y += 26;
            if (!building) {
                // everything else GD has for this object
                auto node = CCNode::create();
                node->setContentSize({px(w), px(23)});
                node->addChild(box(w, 23, 6, t.button));
                auto l = label("More options...", 10.5f, true, t.text);
                l->setPosition({px(w / 2), px(11.5f)});
                node->addChild(l);
                auto item = CCMenuItemExt::createSpriteExtra(node, [this](CCMenuItemSpriteExtra*) { m_ui->editObject(m_ui->m_editObjectBtn); });
                item->m_scaleMultiplier = 1.f;
                item->setPosition({px(x0 + w / 2), -px(y + 11.5f)});
                menu->addChild(item);
                y += 28;
            }
        }
        y += 4;
        m_propsH = y;
        // panel at the bottom of the dock if the explorer is open, else under the toolbar
        float top = m_showExplorer ? m_H - 6 - y : DOCK_TOP;
        m_props = CCNode::create();
        auto bg = box(DOCK_W, y, 10, t.panel, panelOpacity());
        bg->setPosition({0, -px(y)});
        m_props->addChild(bg);
        m_props->addChild(content, 1);
        m_props->setPosition({px(dockX()), px(m_H - top)});
        this->addChild(m_props, 6);
        m_propsTop = top;
        m_propSig = selectionSignature();
    }
    float m_propsTop = 0;

    // ---- explorer
    void rebuildExplorer(bool layout) {
        if (layout) {
            if (m_explorer) {
                m_explorer->removeFromParent();
                m_explorer = nullptr;
                m_filter = nullptr;
                m_explorerList = nullptr;
            }
            if (!m_showExplorer || playtesting()) return;
            auto const& t = theme();
            float bottom = m_showProps ? m_H - 6 - m_propsH - 6 : m_H - 6;
            float h = std::max(80.f, bottom - DOCK_TOP);
            m_explorer = CCNode::create();
            this->addChild(m_explorer, 6);
            auto bg = box(DOCK_W, h, 10, t.panel, panelOpacity());
            place(bg, dockX(), DOCK_TOP, DOCK_W, h);
            m_explorer->addChild(bg);
            // Explorer | History
            auto menu = CCMenu::create();
            menu->setPosition({0, 0});
            m_explorer->addChild(menu, 2);
            float segW = (DOCK_W - 16) / 2;
            for (int i = 0; i < 2; i++) {
                bool on = (i == 1) == m_historyTab;
                auto node = CCNode::create();
                node->setContentSize({px(segW - 2), px(22)});
                node->addChild(box(segW - 2, 22, 6, on ? t.onBg : t.button));
                auto l = label(i == 0 ? "Explorer" : "History", 11.f, true, on ? t.onText : t.text);
                l->setPosition({px(segW - 2) / 2, px(11)});
                node->addChild(l);
                auto item = CCMenuItemExt::createSpriteExtra(node, [this, i](CCMenuItemSpriteExtra*) {
                    m_historyTab = i == 1;
                    rebuildExplorer(true);
                });
                item->m_scaleMultiplier = 1.f;
                item->setPosition(at(dockX() + 8 + i * segW + (segW - 2) / 2, DOCK_TOP + 8 + 11));
                menu->addChild(item);
            }
            float listTop = DOCK_TOP + 36;
            if (!m_historyTab) {
                auto fbg = box(DOCK_W - 16, 22, 6, t.button);
                place(fbg, dockX() + 8, DOCK_TOP + 36, DOCK_W - 16, 22);
                m_explorer->addChild(fbg);
                m_filter = field(DOCK_W - 24, 20, "Filter by name or kind");
                if (m_filter) {
                    m_filter->setPosition(at(dockX() + 10, DOCK_TOP + 36 + 11));
                    m_filter->setString(m_explorerFilter, false);
                    m_filter->setCallback([this](std::string const& s) {
                        m_explorerFilter = lower(s);
                        rebuildExplorer(false);
                    });
                    m_explorer->addChild(m_filter, 2);
                }
                listTop = DOCK_TOP + 64;
            }
            m_explorerTopY = listTop;
            m_explorerViewH = DOCK_TOP + h - 6 - listTop;
            auto stencil = CCLayerColor::create({255, 255, 255, 255}, px(DOCK_W - 8), px(m_explorerViewH));
            auto clip = CCClippingNode::create(stencil);
            clip->setPosition(at(dockX() + 4, listTop + m_explorerViewH));
            m_explorer->addChild(clip, 1);
            m_explorerList = CCNode::create();
            clip->addChild(m_explorerList);
            m_explorerScroll = 0;
        }
        fillExplorer();
    }

    struct ExRow {
        std::string text, right;
        int id;      // object kind (0 = none)
        bool bold;
    };
    std::vector<ExRow> m_exRows;
    CCMenu* m_exMenu = nullptr;

    void fillExplorer() {
        if (!m_explorerList) return;
        auto const& t = theme();
        m_explorerList->removeAllChildren();
        m_exRows.clear();
        if (m_historyTab) {
            auto undo = m_lel->m_undoObjects;
            int n = undo ? (int)undo->count() : 0;
            int redo = m_lel->m_redoObjects ? (int)m_lel->m_redoObjects->count() : 0;
            if (redo) m_exRows.push_back({fmt::format("{} step{} to redo", redo, redo == 1 ? "" : "s"), "", 0, false});
            for (int i = n - 1; i >= 0 && (int)m_exRows.size() < 200; i--) {
                auto u = static_cast<UndoObject*>(undo->objectAtIndex(i));
                m_exRows.push_back({undoName(u), "", 0, i == n - 1});
            }
            if (m_exRows.empty()) m_exRows.push_back({"Nothing to undo yet", "", 0, false});
        } else {
            std::map<int, int> counts;
            int total = 0;
            if (auto objs = m_lel->m_objects) {
                for (auto o : CCArrayExt<GameObject*>(objs)) {
                    counts[o->m_objectID]++;
                    total++;
                }
            }
            std::string name = m_lel->m_level ? std::string(m_lel->m_level->m_levelName) : "Level";
            if (name.empty()) name = "Untitled";
            m_exRows.push_back({name, fmt::format("{} objects", total), 0, true});
            std::vector<std::pair<int, int>> kinds(counts.begin(), counts.end());
            std::sort(kinds.begin(), kinds.end(), [](auto& a, auto& b) { return a.second > b.second; });
            for (auto& [id, c] : kinds) {
                auto nm = objectName(id);
                if (!m_explorerFilter.empty() && lower(nm).find(m_explorerFilter) == std::string::npos &&
                    std::to_string(id) != m_explorerFilter)
                    continue;
                m_exRows.push_back({nm, std::to_string(c), id, false});
                if (m_exRows.size() > 300) break;
            }
        }
        m_exMenu = CCMenu::create();
        m_exMenu->setPosition({0, 0});
        m_explorerList->addChild(m_exMenu);
        float rowH = 20, y = 0;
        for (auto& r : m_exRows) {
            auto node = CCNode::create();
            node->setContentSize({px(DOCK_W - 12), px(rowH)});
            auto rbg = box(DOCK_W - 12, rowH - 1, 5, t.hover, 0);
            node->addChild(rbg);
            float tx = 6;
            if (r.bold && !m_historyTab) {
                auto ic = icon("layers", 12, t.text, "#");
                ic->setPosition({px(10), px(rowH / 2)});
                node->addChild(ic);
                tx = 20;
            } else if (!m_historyTab) {
                tx = 18;
            }
            auto l = label(r.text, 10.5f, true, r.bold ? t.text : (m_historyTab ? t.dim : t.text));
            if (m_historyTab && r.bold) l->setColor(t.text);
            l->setAnchorPoint({0, 0.5f});
            l->setPosition({px(tx), px(rowH / 2)});
            float maxW = px(DOCK_W - 12 - tx - 50);
            if (l->getScaledContentSize().width > maxW) l->setScale(l->getScale() * maxW / l->getScaledContentSize().width);
            node->addChild(l);
            if (!r.right.empty()) {
                auto rl = label(r.right, 9.f, true, t.dim);
                rl->setAnchorPoint({1, 0.5f});
                rl->setPosition({px(DOCK_W - 18), px(rowH / 2)});
                node->addChild(rl);
            }
            int id = r.id;
            auto item = CCMenuItemExt::createSpriteExtra(node, [this, id](CCMenuItemSpriteExtra*) {
                if (id > 0) selectKind(id);
            });
            item->m_scaleMultiplier = 1.f;
            item->setPosition({px((DOCK_W - 12) / 2), -px(y + rowH / 2)});
            m_exMenu->addChild(item);
            y += rowH;
        }
        m_explorerListH = y;
        scrollExplorer(0);
    }

    void scrollExplorer(float dy) {
        if (!m_explorerList) return;
        float maxScroll = std::max(0.f, m_explorerListH - m_explorerViewH + 4);
        m_explorerScroll = std::clamp(m_explorerScroll + dy, 0.f, maxScroll);
        m_explorerList->setPosition({0, px(m_explorerViewH) + px(m_explorerScroll)});
        if (m_exMenu) {
            int i = 0;
            for (auto item : CCArrayExt<CCMenuItem*>(m_exMenu->getChildren())) {
                float top = i * 20.f - m_explorerScroll;
                bool in = top >= -4 && top + 20 <= m_explorerViewH + 4;
                item->setVisible(top + 20 > 0 && top < m_explorerViewH);
                item->setEnabled(in);
                i++;
            }
        }
    }

    static std::string undoName(UndoObject* u) {
        if (!u) return "?";
        int n = u->m_objects ? (int)u->m_objects->count() : 1;
        switch (u->m_command) {
            case UndoCommand::New: return "Place object";
            case UndoCommand::Delete: return "Delete object";
            case UndoCommand::DeleteMulti: return fmt::format("Delete {} objects", n);
            case UndoCommand::Paste: return n > 1 ? fmt::format("Paste {} objects", n) : "Paste";
            case UndoCommand::Transform: return n > 1 ? fmt::format("Change {} objects", n) : "Change object";
            case UndoCommand::Select: return "Select";
        }
        return "Edit";
    }

    void selectKind(int id) {
        auto arr = CCArray::create();
        if (auto objs = m_lel->m_objects)
            for (auto o : CCArrayExt<GameObject*>(objs))
                if (o->m_objectID == id && m_ui->canSelectObject(o)) arr->addObject(o);
        if (!arr->count()) return;
        if (tool() != Tool::Select) setTool(Tool::Select);
        m_ui->deselectAll();
        m_ui->selectObjects(arr, false);
        m_ui->updateButtons();
        toast(fmt::format("Selected {} {}", arr->count(), objectName(id)));
    }

    // ================================================================== status + toast
    CCNode* m_status = nullptr;
    CCNode* m_statusBg = nullptr;
    CCLabelBMFont* m_statusText = nullptr;
    CCNode* m_toast = nullptr;
    CCNode* m_paused = nullptr;
    CCLabelBMFont* m_pausedText = nullptr;

    void buildStatus() {
        auto const& t = theme();
        m_status = CCNode::create();
        this->addChild(m_status, 7);
        m_statusText = label("X 0  Y 0", 9.5f, true, t.text);
        m_statusText->setAnchorPoint({0, 0.5f});
        m_statusText->setPosition(at(6 + 7, m_H - 6 - 8.5f));
        m_status->addChild(m_statusText, 1);
        // pause note (playtest)
        m_paused = CCNode::create();
        this->addChild(m_paused, 7);
        m_pausedText = label("Paused at 0.00 s", 11.f, true, t.text);
        m_paused->addChild(m_pausedText, 1);
        m_paused->setVisible(false);
    }

    void updateStatus() {
        auto const& t = theme();
        auto mouse = geode::cocos::getMousePos();
        CCPoint lp = {0, 0};
        if (m_lel->m_objectLayer) lp = m_lel->m_objectLayer->convertToNodeSpace(mouse);
        int count = m_lel->m_objects ? (int)m_lel->m_objects->count() : 0;
        float zoom = m_lel->m_objectLayer ? m_lel->m_objectLayer->getScale() : 1.f;
        auto s = fmt::format("X {:.2f}  Y {:.2f}   \u00b7   {} objects   \u00b7   zoom {}%", lp.x / 30.f, (lp.y - 90.f) / 30.f,
                             count, (int)std::round(zoom * 100));
        setText(m_statusText, s);
        float w = m_statusText->getScaledContentSize().width / K() + 14;
        if (!m_statusBg || std::abs(m_statusBgW - w) > 2) {
            if (m_statusBg) m_statusBg->removeFromParent();
            m_statusBg = box(w, 17, 6, t.panel, panelOpacity());
            place(m_statusBg, 6, m_H - 6 - 17, w, 17);
            m_status->addChild(m_statusBg, 0);
            m_statusBgW = w;
        }
    }
    float m_statusBgW = 0;

    void toast(std::string const& text) {
        auto const& t = theme();
        if (m_toast) m_toast->removeFromParent();
        m_toast = CCNode::create();
        auto l = label(text, 11.f, true, t.text);
        float w = l->getScaledContentSize().width / K() + 18;
        auto bg = box(w, 22, 7, t.panel, 245);
        place(bg, (m_W - w) / 2, m_H - 54, w, 22);
        m_toast->addChild(bg);
        l->setPosition(at(m_W / 2, m_H - 54 + 11));
        m_toast->addChild(l, 1);
        this->addChild(m_toast, 40);
        m_toastLeft = 1.6f;
    }
    float m_toastLeft = 0;

    // ================================================================== actions
    void setTool(Tool tl) {
        if (playtesting()) return;
        m_pan = tl == Tool::Pan;
        int mode = tl == Tool::Build ? 2 : tl == Tool::Erase ? 1 : 3;
        if (m_ui->m_selectedMode != mode) {
            CCMenuItemSpriteExtra* btn = mode == 2 ? m_ui->m_buildModeBtn : mode == 1 ? m_ui->m_deleteModeBtn : m_ui->m_editModeBtn;
            if (btn) m_ui->toggleMode(btn);
            else m_ui->m_selectedMode = mode;
        }
        m_propSig = (size_t)-1;
    }

    void forSel(std::function<void(GameObject*)> fn) {
        auto sel = selection();
        if (!sel->count()) return;
        m_ui->createUndoObject(UndoCommand::Transform, true);
        for (auto o : CCArrayExt<GameObject*>(sel)) fn(o);
    }

    void turn(float degrees) {
        auto sel = selection();
        if (!sel->count()) return;
        m_ui->createUndoObject(UndoCommand::Transform, true);
        auto center = m_ui->getGroupCenter(sel, false);
        m_ui->rotateObjects(sel, degrees, center, false);
    }

    void resetTurn() {
        auto sel = selection();
        if (!sel->count()) return;
        m_ui->createUndoObject(UndoCommand::Transform, true);
        for (auto o : CCArrayExt<GameObject*>(sel)) {
            float r = o->getObjectRotation();
            if (std::abs(r) < 1e-4f) continue;
            auto one = CCArray::create();
            one->addObject(o);
            m_ui->rotateObjects(one, -r, o->getPosition(), false);
        }
    }

    void scaleSelection(float delta) {
        auto sel = selection();
        if (!sel->count()) return;
        m_ui->createUndoObject(UndoCommand::Transform, true);
        for (auto o : CCArrayExt<GameObject*>(sel)) {
            o->updateCustomScaleX(std::clamp(o->m_scaleX + delta, 0.05f, 16.f));
            o->updateCustomScaleY(std::clamp(o->m_scaleY + delta, 0.05f, 16.f));
        }
    }

    void flipX() {
        auto sel = selection();
        if (!sel->count()) return;
        m_ui->createUndoObject(UndoCommand::Transform, true);
        m_ui->flipObjectsX(sel);
    }
    void flipY() {
        auto sel = selection();
        if (!sel->count()) return;
        m_ui->createUndoObject(UndoCommand::Transform, true);
        m_ui->flipObjectsY(sel);
    }

    // move the selection by (dx, dy) blocks; GD's own commands where they fit (they keep GD's undo)
    bool moveBy(float dx, float dy) {
        auto sel = selection();
        if (!sel->count()) return false;
        float ux = dx * 30.f, uy = dy * 30.f;
        auto std1 = [&](float v, float unit) { return std::abs(std::abs(v) - unit) < 1e-3f; };
        if (uy == 0 || ux == 0) {
            float v = ux != 0 ? ux : uy;
            bool horiz = ux != 0;
            bool neg = v < 0;
            EditCommand cmd = EditCommand::Left;
            bool known = true;
            if (std1(v, 30)) cmd = horiz ? (neg ? EditCommand::Left : EditCommand::Right) : (neg ? EditCommand::Down : EditCommand::Up);
            else if (std1(v, 150)) cmd = horiz ? (neg ? EditCommand::BigLeft : EditCommand::BigRight) : (neg ? EditCommand::BigDown : EditCommand::BigUp);
            else if (std1(v, 15)) cmd = horiz ? (neg ? EditCommand::HalfLeft : EditCommand::HalfRight) : (neg ? EditCommand::HalfDown : EditCommand::HalfUp);
            else if (std1(v, 2)) cmd = horiz ? (neg ? EditCommand::SmallLeft : EditCommand::SmallRight) : (neg ? EditCommand::SmallDown : EditCommand::SmallUp);
            else known = false;
            if (known) {
                m_ui->moveObjectCall(cmd);
                return true;
            }
        }
        m_ui->createUndoObject(UndoCommand::Transform, true);
        for (auto o : CCArrayExt<GameObject*>(sel)) m_ui->moveObject(o, {ux, uy});
        return true;
    }

    void undo() {
        auto u = m_lel->m_undoObjects;
        if (!u || !u->count()) return;
        auto name = undoName(static_cast<UndoObject*>(u->lastObject()));
        m_ui->undoLastAction(nullptr);
        toast("Undid " + name);
    }
    void redo() {
        auto r = m_lel->m_redoObjects;
        if (!r || !r->count()) return;
        auto name = undoName(static_cast<UndoObject*>(r->lastObject()));
        m_ui->redoLastAction(nullptr);
        toast("Redid " + name);
    }

    void setLayer(int layer) {
        m_lel->m_currentLayer = (short)layer;
        m_ui->updateGroupIDLabel();
    }

    void playtest() {
        if (m_lel->m_playbackMode == PlaybackMode::Not) m_ui->onPlaytest(m_ui->m_playtestBtn);
        else if (m_lel->m_playbackMode == PlaybackMode::Playing) m_ui->onPlaytest(m_ui->m_playtestPauseBtn ? m_ui->m_playtestPauseBtn : m_ui->m_playtestBtn);
        else m_ui->onPlaytest(m_ui->m_playtestBtn);
    }
    void stopPlaytest() {
        if (m_lel->m_playbackMode != PlaybackMode::Not) m_ui->onStopPlaytest(m_ui->m_playtestStopBtn);
    }

    void save() {
        if (auto pl = EditorPauseLayer::create(m_lel)) {
            pl->saveLevel();
            toast("Saved");
        }
        m_ui->setVisible(true);
    }

    void selectSimilar() {
        auto sel = selection();
        if (!sel->count()) return;
        std::set<int> ids;
        for (auto o : CCArrayExt<GameObject*>(sel)) ids.insert(o->m_objectID);
        auto arr = CCArray::create();
        if (auto objs = m_lel->m_objects)
            for (auto o : CCArrayExt<GameObject*>(objs))
                if (ids.contains(o->m_objectID) && m_ui->canSelectObject(o)) arr->addObject(o);
        m_ui->deselectAll();
        m_ui->selectObjects(arr, false);
        m_ui->updateButtons();
        toast(fmt::format("Selected {} objects", arr->count()));
    }

    void toggleHide() {
        auto sel = selection();
        if (!sel->count()) return;
        bool hide = !static_cast<GameObject*>(sel->objectAtIndex(0))->m_isHide;
        forSel([hide](GameObject* o) { o->m_isHide = hide; });
        toast(hide ? "Hidden in game" : "Shown in game");
    }

    void focusSearch() {
        if (tool() != Tool::Build) setTool(Tool::Build);
        updateVisibility();
        if (m_search) m_search->focus();
    }

    // ================================================================== keys (Dashblox's editor keys)
    // ---- WASD moves the view (setting "wasd"): 0 = when nothing is selected (else the objects, like
    // Dashblox), 1 = always, 2 = never (objects only, like Dashblox)
    static int camKeyIndex(enumKeyCodes key) {
        switch (key) {
            case KEY_W: return 0;
            case KEY_A: return 1;
            case KEY_S: return 2;
            case KEY_D: return 3;
            default: return -1;
        }
    }
    bool wasdMovesView() {
        auto mode = Mod::get()->getSettingValue<std::string>("wasd");
        if (mode == "Never (moves objects)") return false;
        if (mode == "Always") return true;
        return selection()->count() == 0;
    }
    void keyReleased(enumKeyCodes key) {
        int i = camKeyIndex(key);
        if (i >= 0) m_camKey[i] = false;
    }
    void moveView(float dt) {
        bool any = m_camKey[0] || m_camKey[1] || m_camKey[2] || m_camKey[3];
        if (!any) return;
        if (playtesting() || textFocused()) {
            for (auto& k : m_camKey) k = false;
            return;
        }
#if defined(GEODE_IS_WINDOWS)
        static int const vk[4] = { 'W', 'A', 'S', 'D' };
        for (int i = 0; i < 4; i++)
            if (m_camKey[i] && !(GetAsyncKeyState(vk[i]) & 0x8000)) m_camKey[i] = false;
#endif
        float dx = (m_camKey[3] ? 1.f : 0.f) - (m_camKey[1] ? 1.f : 0.f);
        float dy = (m_camKey[0] ? 1.f : 0.f) - (m_camKey[2] ? 1.f : 0.f);
        if (dx == 0.f && dy == 0.f) return;
        float len = std::sqrt(dx * dx + dy * dy);
        // about a screen width a second, Shift for faster
        float speed = CCDirector::get()->getWinSize().width * 1.1f;
        if (CCKeyboardDispatcher::get()->getShiftKeyPressed()) speed *= 2.2f;
        float d = std::min(dt, 0.05f) * speed / len;
        m_ui->moveGamelayer({ -dx * d, -dy * d }); // the level moves the other way to the view
    }

    bool handleKey(enumKeyCodes key) {
        auto kb = CCKeyboardDispatcher::get();
        bool ctrl = kb->getControlKeyPressed() || kb->getCommandKeyPressed();
        bool shift = kb->getShiftKeyPressed();
        bool alt = kb->getAltKeyPressed();
        if (textFocused()) {
            if (key == KEY_Escape || key == KEY_Enter) {
                if (m_search && m_search->isFocused()) m_search->unfocus();
                if (m_filter && m_filter->isFocused()) m_filter->unfocus();
            }
            return true;     // typing: no editor keys
        }
        if (playtesting()) {
            if (key == KEY_Tab && shift) { stopPlaytest(); return true; }
            if (key == KEY_Tab) { playtest(); return true; }
            return false;
        }
        auto has = [&]() { return selection()->count() > 0; };
        bool left = key == KEY_Left || key == KEY_ArrowLeft, right = key == KEY_Right || key == KEY_ArrowRight;
        bool up = key == KEY_Up || key == KEY_ArrowUp, down = key == KEY_Down || key == KEY_ArrowDown;
        if (m_dropdown && key == KEY_Escape) { closeDropdown(); return true; }
        // WASD (and Shift+WASD, faster) moves the view, held down
        if (!ctrl && !alt && camKeyIndex(key) >= 0 && wasdMovesView()) {
            m_camKey[camKeyIndex(key)] = true;
            return true;
        }
        if (!ctrl && !alt && !shift) {
            switch (key) {
                case KEY_One: setTool(Tool::Select); return true;
                case KEY_Two: setTool(Tool::Build); return true;
                case KEY_Three: setTool(Tool::Erase); return true;
                case KEY_Four: setTool(Tool::Pan); return true;
                case KEY_Delete:
                case KEY_Backspace: if (has()) m_ui->onDeleteSelected(nullptr); return true;
                case KEY_OEM3: if (has()) { m_ui->deselectAll(); m_ui->updateButtons(); } return true;
                case KEY_Escape:
                    if (has()) { m_ui->deselectAll(); m_ui->updateButtons(); return true; }
                    return false;    // GD's menu
                case KEY_OEMComma: m_ui->onGroupDown(m_ui->m_layerPrevBtn); return true;
                case KEY_OEMPeriod: m_ui->onGroupUp(m_ui->m_layerNextBtn); return true;
                case KEY_Q: turn(-m_turnStep); return true;
                case KEY_E: turn(m_turnStep); return true;
                case KEY_R: resetTurn(); return true;
                case KEY_F:
                case KEY_X: flipX(); return true;
                case KEY_Y: flipY(); return true;
                case KEY_A: moveBy(-1, 0); return true;
                case KEY_D: moveBy(1, 0); return true;
                case KEY_W: moveBy(0, 1); return true;
                case KEY_S: moveBy(0, -1); return true;
                case KEY_OEMPlus:
                case KEY_Equal: m_ui->zoomIn(nullptr); return true;
                case KEY_OEMMinus: m_ui->zoomOut(nullptr); return true;
                case KEY_K: toggleSnap(); return true;
                case KEY_Tab: playtest(); return true;
                case KEY_M: m_ui->onPlayback(m_ui->m_playbackBtn); return true;
                case KEY_P: m_ui->onPause(nullptr); return true;
                default: break;
            }
            if (left || right || up || down) {
                if (!has()) return false;
                moveBy(left ? -m_moveStep : right ? m_moveStep : 0, up ? m_moveStep : down ? -m_moveStep : 0);
                return true;
            }
            return false;
        }
        if (shift && !ctrl && !alt) {
            switch (key) {
                case KEY_A: moveBy(-m_moveStep, 0); return true;
                case KEY_D: moveBy(m_moveStep, 0); return true;
                case KEY_W: moveBy(0, m_moveStep); return true;
                case KEY_S: moveBy(0, -m_moveStep); return true;
                case KEY_F: flipY(); return true;
                case KEY_Tab: stopPlaytest(); return true;
                default: break;
            }
            if (left || right || up || down) {
                if (!has()) return false;
                moveBy(left ? -5.f : right ? 5.f : 0, up ? 5.f : down ? -5.f : 0);
                return true;
            }
            return false;
        }
        if (ctrl && !alt) {
            switch (key) {
                case KEY_Z:
                    if (shift) redo();
                    else undo();
                    return true;
                case KEY_Y: redo(); return true;
                case KEY_F: focusSearch(); return true;
                case KEY_D: if (has()) m_ui->onDuplicate(nullptr); return true;
                case KEY_C:
                    if (shift) m_ui->onCopyState(nullptr);
                    else if (has()) { m_ui->onCopy(nullptr); toast("Copied"); }
                    return true;
                case KEY_X:
                    if (has()) { m_ui->onCopy(nullptr); m_ui->onDeleteSelected(nullptr); toast("Cut"); }
                    return true;
                case KEY_V:
                    if (shift) m_ui->onPasteInPlace(nullptr);
                    else m_ui->onPaste(nullptr);
                    return true;
                case KEY_B: if (shift) { m_ui->onPasteState(nullptr); return true; } return false;
                case KEY_A: m_ui->selectAll(); m_ui->updateButtons(); return true;
                case KEY_G:
                    if (shift) m_ui->onUngroupSticky(nullptr);
                    else m_ui->onGroupSticky(nullptr);
                    return true;
                case KEY_U: m_ui->onUngroupSticky(nullptr); return true;
                case KEY_H: toggleHide(); return true;
                case KEY_L: m_ui->onLockLayer(nullptr); return true;
                case KEY_S: save(); return true;
                case KEY_Two: m_showExplorer = !m_showExplorer; layoutDock(); return true;
                case KEY_Three: m_showProps = !m_showProps; layoutDock(); return true;
                default: return false;
            }
        }
        if (alt && !ctrl && key == KEY_A) { selectSimilar(); return true; }
        if (ctrl && alt) {
            if (key == KEY_D && has()) { m_ui->onDuplicate(nullptr); m_ui->assignNewGroups(false); return true; }
            if (key == KEY_V) { m_ui->onPaste(nullptr); m_ui->assignNewGroups(false); return true; }
        }
        return false;
    }

    // ================================================================== mouse wheel
    static float wheelStep(float y, float notch) {
        if (std::abs(y) < 1.f) return y * notch;      // touchpads send small steps
        return y > 0 ? notch : -notch;
    }

    // Esc: close what's open, else Back (deselect). Returns false to let GD open its menu.
    bool back() {
        if (m_dropdown) { closeDropdown(); return true; }
        if (m_search && m_search->isFocused()) { m_search->unfocus(); return true; }
        if (m_filter && m_filter->isFocused()) { m_filter->unfocus(); return true; }
        if (!playtesting() && selection()->count()) {
            m_ui->deselectAll();
            m_ui->updateButtons();
            return true;
        }
        return false;
    }

    bool scrollWheel(float y, float) {
        auto p = geode::cocos::getMousePos();
        if (m_palette && m_palette->isVisible()) {
            CCRect grid(px(palX() + 54), px(m_H - (m_gridTop + m_gridH)), px(PAL_W - 56), px(m_gridH));
            if (grid.containsPoint(p)) {
                scrollGrid(wheelStep(y, TILE + TILE_GAP));
                return true;
            }
            if (areaPalette().containsPoint(p)) return true;
        }
        if (m_explorer && m_explorer->isVisible()) {
            CCRect list(px(dockX()), px(m_H - (m_explorerTopY + m_explorerViewH)), px(DOCK_W), px(m_explorerViewH));
            if (list.containsPoint(p)) {
                scrollExplorer(wheelStep(y, 40.f));
                return true;
            }
        }
        for (auto& a : areas())
            if (a.on && a.r.containsPoint(p)) return true;
        return false;
    }

    // ================================================================== placed objects (Build)
    void objectCreated(GameObject* obj) {
        if (!obj) return;
        rememberRecent(obj->m_objectID);
        if (m_new.rotation != 0) obj->setRotation(m_new.rotation);
        if (m_new.scale != 1) {
            obj->updateCustomScaleX(m_new.scale);
            obj->updateCustomScaleY(m_new.scale);
        }
        if (m_new.flip) obj->setFlipX(true);
        if (m_paintColor != 0 && obj->m_baseColor) obj->m_baseColor->m_colorID = m_paintColor;
        if (m_new.enterChannel) obj->m_enterChannel = (short)m_new.enterChannel;
        if (m_new.dontFade) obj->m_isDontFade = true;
        if (m_new.dontEnter) obj->m_isDontEnter = true;
        if (m_new.noTouch) obj->m_isNoTouch = true;
    }

    // ================================================================== hiding GD's editor buttons
    void hideGD() {
        auto kids = m_ui->getChildren();
        if (!kids) return;
        for (auto n : CCArrayExt<CCNode*>(kids)) {
            if (n == this) continue;
            if (n == m_ui->m_rotationControl || n == m_ui->m_scaleControl || n == m_ui->m_transformControl) continue;
            if (n == (CCNode*)m_ui->m_colorOverlay || n == (CCNode*)m_ui->m_hsvOverlay) continue;
            if (n == m_ui->m_transformNode || n == m_ui->m_transformChild) continue;
            if (typeinfo_cast<FLAlertLayer*>(n)) continue;
            if (n->isVisible()) n->setVisible(false);
        }
    }

    // ================================================================== areas the canvas doesn't get
    CCRect areaPalette() const { return CCRect(px(palX()), px(m_H - DOCK_TOP - m_palH), px(PAL_W), px(m_palH)); }

    std::vector<Area> areas() {
        std::vector<Area> a;
        a.push_back({CCRect(px(8), px(m_H - TB_Y - TB_H), px(m_W - 14), px(TB_H)), true});
        a.push_back({areaPalette(), m_palette && m_palette->isVisible()});
        if (m_props) a.push_back({CCRect(px(dockX()), px(m_H - m_propsTop - m_propsH), px(DOCK_W), px(m_propsH)), true});
        if (m_explorer) {
            float bottom = m_showProps ? m_H - 6 - m_propsH - 6 : m_H - 6;
            a.push_back({CCRect(px(dockX()), px(m_H - bottom), px(DOCK_W), px(bottom - DOCK_TOP)), true});
        }
        if (m_statusBg) a.push_back({CCRect(px(6), px(6), px(m_statusBgW), px(17)), true});
        if (m_dropdown) a.push_back({m_dropRect, true});
        return a;
    }

    // ================================================================== every frame
    void updateVisibility() {
        bool pt = playtesting();
        if (m_palette) m_palette->setVisible(!pt && tool() == Tool::Build);
        if (m_props) m_props->setVisible(!pt);
        if (m_explorer) m_explorer->setVisible(!pt);
    }

    void update(float dt) override {
        auto const& t = theme();
        hideGD();
        m_ui->m_toolbarHeight = 0.f;
        bool pt = playtesting();
        // playtest: the panels go away, rebuilt after
        if (pt != m_wasPlaytest) {
            m_wasPlaytest = pt;
            closeDropdown();
            layoutDock();
        }
        updateVisibility();
        // tools
        Tool cur = tool();
        for (int i = 0; i < 4; i++) {
            bool on = (int)cur == i;
            tintIcon(m_toolBtn[i].icon, on ? t.accent : t.text);
            m_toolBtn[i].item->setEnabled(!pt);
        }
        bool canUndo = m_lel->m_undoObjects && m_lel->m_undoObjects->count() > 0;
        bool canRedo = m_lel->m_redoObjects && m_lel->m_redoObjects->count() > 0;
        tintIcon(m_undoBtn.icon, canUndo ? t.text : t.dim);
        tintIcon(m_redoBtn.icon, canRedo ? t.text : t.dim);
        if (auto rgba = typeinfo_cast<CCRGBAProtocol*>(m_undoBtn.icon)) rgba->setOpacity(canUndo ? 255 : 110);
        if (auto rgba = typeinfo_cast<CCRGBAProtocol*>(m_redoBtn.icon)) rgba->setOpacity(canRedo ? 255 : 110);
        setText(m_layerLabel, m_lel->m_currentLayer < 0 ? "All" : std::to_string(m_lel->m_currentLayer));
        tintIcon(m_musicBtn.icon, m_ui->m_isPlayingMusic ? t.accent : t.text);
        // play / pause / stop
        if (m_playBtn.icon) {
            auto mode = m_lel->m_playbackMode;
            if (mode != m_lastPlayMode) {
                m_lastPlayMode = mode;
                auto parent = m_playBtn.icon->getParent();
                auto pos = m_playBtn.icon->getPosition();
                m_playBtn.icon->removeFromParent();
                m_playBtn.icon = icon(mode == PlaybackMode::Playing ? "pause" : "play", BTN * 0.6f, t.text, ">");
                m_playBtn.icon->setPosition(pos);
                parent->addChild(m_playBtn.icon);
            }
        }
        m_stopBtn.item->setVisible(pt);
        m_stopBtn.item->setEnabled(pt);
        // "Paused at"
        bool paused = m_lel->m_playbackMode == PlaybackMode::Paused;
        m_paused->setVisible(paused);
        if (paused) {
            setText(m_pausedText, fmt::format("Paused at {:.2f} s", m_lel->m_gameState.m_levelTime));
            if (!m_pausedBg) {
                float w = m_pausedText->getScaledContentSize().width / K() + 18;
                m_pausedBg = box(w + 10, 22, 7, t.panel, panelOpacity());
                place(m_pausedBg, (m_W - w - 10) / 2, DOCK_TOP, w + 10, 22);
                m_paused->addChild(m_pausedBg, 0);
                m_pausedText->setPosition(at(m_W / 2, DOCK_TOP + 11));
            }
        }
        // tiles: the object Build places
        if (m_palette && m_palette->isVisible()) {
            int selId = m_ui->m_selectedObjectIndex;
            for (auto& tl : m_tiles)
                if (tl.ring) tl.ring->setVisible(tl.id == selId);
            for (auto& pic : m_pictures)
                if (pic) hideSquare(pic);
        }
        // properties follow the selection (not while you're typing in it)
        if (!pt && m_showProps && !textFocused()) {
            auto sig = selectionSignature();
            if (sig != m_propSig) {
                float oldH = m_propsH;
                rebuildProps();
                if (m_showExplorer && std::abs(oldH - m_propsH) > 0.5f) rebuildExplorer(true);
            }
        }
        // explorer refresh twice a second
        m_explorerAt -= dt;
        if (m_explorer && m_explorerAt <= 0) {
            m_explorerAt = 0.5;
            size_t sig = (m_lel->m_objects ? m_lel->m_objects->count() : 0) * 31u +
                         (m_lel->m_undoObjects ? m_lel->m_undoObjects->count() : 0) * 7u +
                         (m_lel->m_redoObjects ? m_lel->m_redoObjects->count() : 0);
            if (sig != m_explorerSig) {
                m_explorerSig = sig;
                fillExplorer();
            }
        }
        moveView(dt);
        updateStatus();
        if (m_toast) {
            m_toastLeft -= dt;
            if (m_toastLeft <= 0) {
                m_toast->removeFromParent();
                m_toast = nullptr;
            }
        }
    }
    bool m_wasPlaytest = false;
    PlaybackMode m_lastPlayMode = PlaybackMode::Not;
    CCNode* m_pausedBg = nullptr;

    EditorUI* m_ui = nullptr;
    LevelEditorLayer* m_lel = nullptr;
    float m_W = 0, m_H = 0;
};

} // namespace dbx
