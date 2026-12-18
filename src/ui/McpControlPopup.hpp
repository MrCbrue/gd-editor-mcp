#pragma once

#include <Geode/Geode.hpp>
#include <Geode/ui/Button.hpp>
#include <Geode/ui/ButtonBackgroundSprite.hpp>
#include <Geode/ui/Label.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/Toggler.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace editor_mcp {

class McpControlPopup : public geode::Popup {
public:
    static McpControlPopup* create();

protected:
    bool init() override;
    void onExit() override;

private:
    enum class Tab {
        Status = 0,
        Activity = 1,
        Scripts = 2,
    };

    void buildTabBar();
    void buildStatusTab();
    void buildActivityTab();
    void buildScriptsTab();

    void selectTab(Tab tab);
    void refreshStatusUI();
    void refreshActivityLog();
    void refreshScriptSelector();
    void loadSelectedScriptIntoEditor();
    void executeEditorScript(bool dryRun);
    void onRefreshTick(float dt);

    Tab m_activeTab = Tab::Status;
    uint64_t m_lastSeenEventId = 0;

    cocos2d::CCNode* m_statusTab = nullptr;
    cocos2d::CCNode* m_activityTab = nullptr;
    cocos2d::CCNode* m_scriptsTab = nullptr;

    geode::ButtonBackgroundSprite* m_tabBtnStatusBg = nullptr;
    geode::ButtonBackgroundSprite* m_tabBtnActivityBg = nullptr;
    geode::ButtonBackgroundSprite* m_tabBtnScriptsBg = nullptr;

    // Status tab widgets
    geode::Label* m_statusBannerLabel = nullptr;
    geode::Label* m_endpointLabel = nullptr;
    geode::Label* m_statsLabel = nullptr;
    geode::Label* m_bindErrorLabel = nullptr;
    geode::Toggler* m_serverToggle = nullptr;
    geode::Toggler* m_readOnlyToggle = nullptr;

    // Activity tab widgets
    geode::ScrollLayer* m_activityScroll = nullptr;

    // Scripts tab widgets
    std::vector<std::string> m_scriptNames;
    size_t m_selectedScriptIdx = 0;
    geode::Label* m_scriptPickerLabel = nullptr;
    geode::TextInput* m_scriptInput = nullptr;
    geode::Label* m_scriptOutputLabel = nullptr;
};

} // namespace editor_mcp
