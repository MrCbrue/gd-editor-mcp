#include "McpControlPopup.hpp"

#include "../core/ActivityLog.hpp"
#include "../server/McpServer.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/ui/ButtonBackgroundSprite.hpp>

using namespace geode::prelude;

class $modify(McpEditorUIHook, EditorUI) {
    struct Fields {
        ButtonBackgroundSprite* hudBg = nullptr;
        CCMenuItemSpriteExtra* hudBtn = nullptr;
    };

    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) {
            return false;
        }

        if (!Mod::get()->getSettingValue<bool>("show-editor-hud")) {
            return true;
        }

        auto* bg = ButtonBackgroundSprite::create("MCP", "bigFont.fnt", "GJ_button_01.png");
        bg->setWidth(42.f);
        bg->setHeight(26.f);
        bg->setLabelScale(0.35f);
        bg->setLabelOffset(1.5f);

        auto* btn = CCMenuItemSpriteExtra::create(
            bg, this, menu_selector(McpEditorUIHook::onOpenMcpPanel)
        );
        btn->setID("mcp-hud-button"_spr);

        m_fields->hudBg = bg;
        m_fields->hudBtn = btn;

        // Place natively inside geode.node-ids's playback-menu (right next to the music play button,
        // where there is wide open space and zero overlap with undo/redo/trash/hide/slider/settings).
        if (auto* playbackMenu = this->getChildByID("playback-menu")) {
            playbackMenu->setContentWidth(std::max(playbackMenu->getContentWidth(), 140.f));
            playbackMenu->addChild(btn);
            playbackMenu->updateLayout();
        } else {
            // Safe fallback when geode.node-ids is not installed: place right next to m_playbackBtn
            auto* fallbackMenu = CCMenu::create();
            fallbackMenu->setID("mcp-hud-menu"_spr);
            fallbackMenu->setPosition({0.f, 0.f});
            if (this->m_playbackBtn) {
                auto worldPos = this->m_playbackBtn->getParent()->convertToWorldSpace(
                    this->m_playbackBtn->getPosition()
                );
                auto localPos = this->convertToNodeSpace(worldPos);
                btn->setPosition({localPos.x + 48.f, localPos.y});
            } else {
                auto win = CCDirector::sharedDirector()->getWinSize();
                btn->setPosition({64.f, win.height - 62.f});
            }
            fallbackMenu->addChild(btn);
            this->addChild(fallbackMenu, 25);
        }

        this->updateMcpHudIndicator(0.f);
        this->schedule(schedule_selector(McpEditorUIHook::updateMcpHudIndicator), 1.0f);
        return true;
    }

    void onOpenMcpPanel(CCObject*) {
        if (auto* popup = editor_mcp::McpControlPopup::create()) {
            popup->show();
        }
    }

    void updateMcpHudIndicator(float) {
        if (!m_fields->hudBg) return;
        bool running = editor_mcp::McpServer::get().isRunning();
        bool ro = editor_mcp::McpServer::get().isReadOnly();
        if (!running) {
            m_fields->hudBg->setColor({255, 110, 110});
        } else if (ro) {
            m_fields->hudBg->setColor({255, 210, 95});
        } else {
            m_fields->hudBg->setColor({110, 255, 165});
        }
    }
};
