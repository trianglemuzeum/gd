// Dashblox Editor: makes GD's level editor look and work like Dashblox's modern editor.
// The hooks here hand GD's editor events to the Dashblox UI (Shell.hpp) first.

#include "Shell.hpp"

#include <Geode/modify/EditorUI.hpp>

using namespace geode::prelude;

class $modify(DbxEditorUI, EditorUI) {
    struct Fields {
        Ref<dbx::Shell> shell;
        bool panning = false;
        CCPoint panLast;
    };

    dbx::Shell* shell() {
        auto s = m_fields->shell.data();
        return s && s->getParent() == this ? s : nullptr;
    }

    bool init(LevelEditorLayer* layer) {
        if (!EditorUI::init(layer)) return false;
        if (!Mod::get()->getSettingValue<bool>("enabled")) return true;
        if (auto s = dbx::Shell::create(this)) {
            this->addChild(s, 1000);
            m_fields->shell = s;
            log::info("Dashblox editor ready");
        }
        return true;
    }

    void keyDown(enumKeyCodes key, double timestamp) {
        if (auto s = shell()) {
            if (s->handleKey(key)) return;
        }
        EditorUI::keyDown(key, timestamp);
    }

    void keyUp(enumKeyCodes key, double timestamp) {
        if (auto s = shell()) s->keyReleased(key);
        EditorUI::keyUp(key, timestamp);
    }

    void keyBackClicked() {
        if (auto s = shell()) {
            if (s->back()) return;
        }
        EditorUI::keyBackClicked();
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) {
        if (auto s = shell()) {
            auto p = touch->getLocation();
            if (s->m_dropdown && !s->m_dropRect.containsPoint(p)) {
                s->closeDropdown();
                return true;
            }
            // over a panel: GD's canvas leaves it alone (the panel's own buttons take it)
            if (s->touchOnUI(p)) return false;
            if (s->panTool()) {
                m_fields->panning = true;
                m_fields->panLast = p;
                return true;
            }
        }
        m_fields->panning = false;
        return EditorUI::ccTouchBegan(touch, event);
    }

    void ccTouchMoved(CCTouch* touch, CCEvent* event) {
        if (m_fields->panning) {
            auto p = touch->getLocation();
            this->moveGamelayer(p - m_fields->panLast);
            m_fields->panLast = p;
            return;
        }
        EditorUI::ccTouchMoved(touch, event);
    }

    void ccTouchEnded(CCTouch* touch, CCEvent* event) {
        if (m_fields->panning) {
            m_fields->panning = false;
            return;
        }
        EditorUI::ccTouchEnded(touch, event);
    }

    void ccTouchCancelled(CCTouch* touch, CCEvent* event) {
        if (m_fields->panning) {
            m_fields->panning = false;
            return;
        }
        EditorUI::ccTouchCancelled(touch, event);
    }

    bool scrollWheel(float y, float x) {
        if (auto s = shell()) {
            if (s->scrollWheel(y, x)) return true;
        }
        return EditorUI::scrollWheel(y, x);
    }

    GameObject* onCreateObject(int id) {
        auto obj = EditorUI::onCreateObject(id);
        if (auto s = shell()) s->objectCreated(obj);
        return obj;
    }

    void showUI(bool show) {
        EditorUI::showUI(show);
        if (auto s = shell()) s->hideGD();
    }
};
