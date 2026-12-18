#include "McpControlPopup.hpp"

#include "../core/ActivityLog.hpp"
#include "../editor/EditorEngine.hpp"
#include "../scripting/PrefabManager.hpp"
#include "../server/McpServer.hpp"
#include "../server/ToolRegistry.hpp"

#include <Geode/ui/Notification.hpp>
#include <fmt/format.h>

using namespace geode::prelude;

namespace editor_mcp {

namespace {
constexpr float kPopupW = 440.f;
constexpr float kPopupH = 292.f;
constexpr float kTabAreaW = 408.f;
constexpr float kTabAreaH = 206.f;
} // namespace

McpControlPopup* McpControlPopup::create() {
    auto* ret = new McpControlPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool McpControlPopup::init() {
    if (!Popup::init(kPopupW, kPopupH)) {
        return false;
    }

    this->setID("mcp-control-popup"_spr);
    this->setTitle("Editor MCP Control Panel", "goldFont.fnt", 0.62f, 17.f);

    buildTabBar();
    buildStatusTab();
    buildActivityTab();
    buildScriptsTab();

    selectTab(Tab::Status);
    refreshStatusUI();
    refreshActivityLog();
    refreshScriptSelector();

    this->schedule(schedule_selector(McpControlPopup::onRefreshTick), 0.5f);
    return true;
}

void McpControlPopup::onExit() {
    this->unschedule(schedule_selector(McpControlPopup::onRefreshTick));
    Popup::onExit();
}

void McpControlPopup::buildTabBar() {
    auto* tabContainer = CCNode::create();
    tabContainer->setID("tab-bar"_spr);
    tabContainer->setAnchorPoint({0.5f, 0.5f});
    tabContainer->setContentSize({kTabAreaW, 26.f});
    tabContainer->setLayout(
        RowLayout::create()
            ->setGap(10.f)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setCrossAxisAlignment(AxisAlignment::Center)
    );

    auto makeTab = [&](char const* label, Tab tab, ButtonBackgroundSprite*& bgOut) {
        bgOut = ButtonBackgroundSprite::create(label, "bigFont.fnt", "GJ_button_04.png");
        bgOut->setWidth(124.f);
        bgOut->setHeight(24.f);
        bgOut->setLabelScale(0.36f);
        bgOut->setLabelOffset(1.5f);
        auto* btn = Button::createWithNode(bgOut, [this, tab](Button*) {
            this->selectTab(tab);
        });
        tabContainer->addChild(btn);
    };

    makeTab("Status", Tab::Status, m_tabBtnStatusBg);
    makeTab("Activity Log", Tab::Activity, m_tabBtnActivityBg);
    makeTab("Lua Runner", Tab::Scripts, m_tabBtnScriptsBg);
    tabContainer->updateLayout();

    // Cleanly positioned below the title (y ~ 275) and above the tab content panel (top y ~ 222)
    m_mainLayer->addChildAtPosition(tabContainer, Anchor::Top, {0.f, -46.f});
}

void McpControlPopup::buildStatusTab() {
    m_statusTab = CCNode::create();
    m_statusTab->setID("status-tab"_spr);
    m_statusTab->setContentSize({kTabAreaW, kTabAreaH});
    m_statusTab->setAnchorPoint({0.5f, 0.5f});

    auto* panelBg = NineSlice::create("square02_001.png");
    panelBg->setOpacity(75);
    panelBg->setContentSize({kTabAreaW - 4.f, kTabAreaH - 4.f});
    panelBg->setPosition({kTabAreaW / 2.f, kTabAreaH / 2.f});
    m_statusTab->addChild(panelBg);

    m_statusBannerLabel = Label::create("Status: ...", "bigFont.fnt");
    m_statusBannerLabel->setScale(0.48f);
    m_statusBannerLabel->setPosition({kTabAreaW / 2.f, 182.f});
    m_statusTab->addChild(m_statusBannerLabel);

    m_endpointLabel = Label::create("http://127.0.0.1:49220/mcp", "chatFont.fnt");
    m_endpointLabel->setScale(0.75f);
    m_endpointLabel->setColor({140, 225, 255});
    m_endpointLabel->setPosition({kTabAreaW / 2.f, 160.f});
    m_statusTab->addChild(m_endpointLabel);

    m_bindErrorLabel = Label::create("", "chatFont.fnt");
    m_bindErrorLabel->setScale(0.58f);
    m_bindErrorLabel->setColor({255, 110, 110});
    m_bindErrorLabel->setLimitLabelWidth(388.f, 0.58f, 0.35f);
    m_bindErrorLabel->setPosition({kTabAreaW / 2.f, 144.f});
    m_statusTab->addChild(m_bindErrorLabel);

    // Server Enabled toggle
    m_serverToggle = Toggler::createWithStandardSprites(0.72f, [this](Toggler*, bool on) {
        Mod::get()->setSettingValue<bool>("server-enabled", on);
        if (on) {
            McpServer::get().start(static_cast<int>(Mod::get()->getSettingValue<int64_t>("server-port")));
        } else {
            McpServer::get().stop();
        }
        this->refreshStatusUI();
    });
    m_serverToggle->setPosition({64.f, 120.f});
    m_statusTab->addChild(m_serverToggle);

    auto* serverLbl = Label::create("Server Running", "bigFont.fnt");
    serverLbl->setScale(0.35f);
    serverLbl->setAnchorPoint({0.f, 0.5f});
    serverLbl->setPosition({84.f, 120.f});
    m_statusTab->addChild(serverLbl);

    // Read-Only toggle
    m_readOnlyToggle = Toggler::createWithStandardSprites(0.72f, [this](Toggler*, bool on) {
        Mod::get()->setSettingValue<bool>("read-only", on);
        McpServer::get().setReadOnly(on);
        this->refreshStatusUI();
    });
    m_readOnlyToggle->setPosition({238.f, 120.f});
    m_statusTab->addChild(m_readOnlyToggle);

    auto* roLbl = Label::create("Read-Only Lock", "bigFont.fnt");
    roLbl->setScale(0.35f);
    roLbl->setAnchorPoint({0.f, 0.5f});
    roLbl->setPosition({258.f, 120.f});
    m_statusTab->addChild(roLbl);

    // Live Stats Box
    m_statsLabel = Label::create("", "chatFont.fnt");
    m_statsLabel->setScale(0.68f);
    m_statsLabel->setAlignment(Label::Alignment::Center);
    m_statsLabel->setMaxWidth(384.f);
    m_statsLabel->setPosition({kTabAreaW / 2.f, 74.f});
    m_statusTab->addChild(m_statsLabel);

    // Action Buttons row (centered with RowLayout)
    auto* actionRow = CCNode::create();
    actionRow->setAnchorPoint({0.5f, 0.5f});
    actionRow->setContentSize({kTabAreaW - 16.f, 28.f});
    actionRow->setPosition({kTabAreaW / 2.f, 24.f});
    actionRow->setLayout(
        RowLayout::create()
            ->setGap(10.f)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setCrossAxisAlignment(AxisAlignment::Center)
    );

    auto makeActionBtn = [&](char const* text, char const* bg, Button::ButtonCallback cb) {
        auto* spr = ButtonBackgroundSprite::create(text, "bigFont.fnt", bg);
        spr->setWidth(118.f);
        spr->setHeight(25.f);
        spr->setLabelScale(0.34f);
        spr->setLabelOffset(1.5f);
        actionRow->addChild(Button::createWithNode(spr, std::move(cb)));
    };

    makeActionBtn("Copy URL", "GJ_button_01.png", [](Button*) {
        clipboard::write(McpServer::get().getEndpointUrl());
        Notification::create("Copied MCP endpoint URL", NotificationIcon::Success)->show();
    });

    makeActionBtn("Copy Config", "GJ_button_01.png", [](Button*) {
        clipboard::write(McpServer::get().getMcpConfigJson());
        Notification::create("Copied MCP JSON config", NotificationIcon::Success)->show();
    });

    makeActionBtn("Restart", "GJ_button_05.png", [this](Button*) {
        int port = static_cast<int>(Mod::get()->getSettingValue<int64_t>("server-port"));
        McpServer::get().restart(port);
        Notification::create("Restarted MCP server", NotificationIcon::Info)->show();
        this->refreshStatusUI();
    });

    actionRow->updateLayout();
    m_statusTab->addChild(actionRow);

    m_mainLayer->addChildAtPosition(m_statusTab, Anchor::Center, {0.f, -26.f});
}

void McpControlPopup::buildActivityTab() {
    m_activityTab = CCNode::create();
    m_activityTab->setID("activity-tab"_spr);
    m_activityTab->setContentSize({kTabAreaW, kTabAreaH});
    m_activityTab->setAnchorPoint({0.5f, 0.5f});

    auto* bg = NineSlice::create("square02_001.png");
    bg->setOpacity(75);
    bg->setContentSize({kTabAreaW - 4.f, 168.f});
    bg->setPosition({kTabAreaW / 2.f, 120.f});
    m_activityTab->addChild(bg);

    m_activityScroll = ScrollLayer::create({kTabAreaW - 16.f, 158.f});
    m_activityScroll->setAnchorPoint({0.5f, 0.5f});
    m_activityScroll->setPosition({kTabAreaW / 2.f, 120.f});
    m_activityScroll->m_contentLayer->setLayout(ScrollLayer::createDefaultListLayout(2.f));
    m_activityTab->addChild(m_activityScroll);

    auto* btnRow = CCNode::create();
    btnRow->setAnchorPoint({0.5f, 0.5f});
    btnRow->setContentSize({kTabAreaW - 16.f, 26.f});
    btnRow->setPosition({kTabAreaW / 2.f, 16.f});
    btnRow->setLayout(
        RowLayout::create()
            ->setGap(16.f)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setCrossAxisAlignment(AxisAlignment::Center)
    );

    auto* clearSpr = ButtonBackgroundSprite::create("Clear Log", "bigFont.fnt", "GJ_button_06.png");
    clearSpr->setWidth(116.f);
    clearSpr->setHeight(24.f);
    clearSpr->setLabelScale(0.35f);
    clearSpr->setLabelOffset(1.5f);
    btnRow->addChild(Button::createWithNode(clearSpr, [this](Button*) {
        ActivityLog::get().clear();
        m_lastSeenEventId = 0;
        this->refreshActivityLog();
    }));

    auto* refreshSpr = ButtonBackgroundSprite::create("Refresh", "bigFont.fnt", "GJ_button_01.png");
    refreshSpr->setWidth(116.f);
    refreshSpr->setHeight(24.f);
    refreshSpr->setLabelScale(0.35f);
    refreshSpr->setLabelOffset(1.5f);
    btnRow->addChild(Button::createWithNode(refreshSpr, [this](Button*) {
        this->refreshActivityLog();
    }));

    btnRow->updateLayout();
    m_activityTab->addChild(btnRow);

    m_mainLayer->addChildAtPosition(m_activityTab, Anchor::Center, {0.f, -26.f});
}

void McpControlPopup::buildScriptsTab() {
    m_scriptsTab = CCNode::create();
    m_scriptsTab->setID("scripts-tab"_spr);
    m_scriptsTab->setContentSize({kTabAreaW, kTabAreaH});
    m_scriptsTab->setAnchorPoint({0.5f, 0.5f});

    // Saved Script selector bar (y = 192)
    auto* prevSpr = ButtonBackgroundSprite::create("<", "bigFont.fnt", "GJ_button_04.png");
    prevSpr->setWidth(24.f);
    prevSpr->setHeight(22.f);
    prevSpr->setLabelScale(0.38f);
    prevSpr->setLabelOffset(1.5f);
    auto* prevBtn = Button::createWithNode(prevSpr, [this](Button*) {
        if (!m_scriptNames.empty()) {
            m_selectedScriptIdx = (m_selectedScriptIdx + m_scriptNames.size() - 1) % m_scriptNames.size();
            this->loadSelectedScriptIntoEditor();
        }
    });
    prevBtn->setPosition({20.f, 192.f});
    m_scriptsTab->addChild(prevBtn);

    m_scriptPickerLabel = Label::create("(No Saved Scripts)", "chatFont.fnt");
    m_scriptPickerLabel->setScale(0.70f);
    m_scriptPickerLabel->setLimitLabelWidth(216.f, 0.70f, 0.42f);
    m_scriptPickerLabel->setPosition({152.f, 192.f});
    m_scriptsTab->addChild(m_scriptPickerLabel);

    auto* nextSpr = ButtonBackgroundSprite::create(">", "bigFont.fnt", "GJ_button_04.png");
    nextSpr->setWidth(24.f);
    nextSpr->setHeight(22.f);
    nextSpr->setLabelScale(0.38f);
    nextSpr->setLabelOffset(1.5f);
    auto* nextBtn = Button::createWithNode(nextSpr, [this](Button*) {
        if (!m_scriptNames.empty()) {
            m_selectedScriptIdx = (m_selectedScriptIdx + 1) % m_scriptNames.size();
            this->loadSelectedScriptIntoEditor();
        }
    });
    nextBtn->setPosition({284.f, 192.f});
    m_scriptsTab->addChild(nextBtn);

    auto* reloadSpr = ButtonBackgroundSprite::create("Load", "bigFont.fnt", "GJ_button_01.png");
    reloadSpr->setWidth(86.f);
    reloadSpr->setHeight(22.f);
    reloadSpr->setLabelScale(0.35f);
    reloadSpr->setLabelOffset(1.5f);
    auto* reloadBtn = Button::createWithNode(reloadSpr, [this](Button*) {
        this->refreshScriptSelector();
        this->loadSelectedScriptIntoEditor();
    });
    reloadBtn->setPosition({354.f, 192.f});
    m_scriptsTab->addChild(reloadBtn);

    // Multiline Lua 5.4 code editor (y = 61..175)
    m_scriptInput = TextInput::createMultiline(
        {kTabAreaW - 10.f, 114.f},
        "-- Enter Lua 5.4 code using gd.*, geom.*, color.*, prefab.*",
        "chatFont.fnt"
    );
    m_scriptInput->setPosition({kTabAreaW / 2.f, 118.f});
    m_scriptInput->setAlignment(Label::Alignment::Left);
    m_scriptInput->setWrap(true);
    m_scriptInput->setFontScale(0.56f);
    m_scriptInput->setMaxCharCount(0);
    m_scriptInput->setCommonFilter(CommonFilter::None);
    m_scriptsTab->addChild(m_scriptInput);

    // Output status bar (y = 44)
    m_scriptOutputLabel = Label::create("Ready. Press Run to execute in the open editor.", "chatFont.fnt");
    m_scriptOutputLabel->setScale(0.60f);
    m_scriptOutputLabel->setColor({185, 235, 190});
    m_scriptOutputLabel->setLimitLabelWidth(394.f, 0.60f, 0.35f);
    m_scriptOutputLabel->setPosition({kTabAreaW / 2.f, 44.f});
    m_scriptsTab->addChild(m_scriptOutputLabel);

    // Run / Dry Run / Undo buttons row (y = 16)
    auto* actionRow = CCNode::create();
    actionRow->setAnchorPoint({0.5f, 0.5f});
    actionRow->setContentSize({kTabAreaW - 16.f, 26.f});
    actionRow->setPosition({kTabAreaW / 2.f, 16.f});
    actionRow->setLayout(
        RowLayout::create()
            ->setGap(10.f)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setCrossAxisAlignment(AxisAlignment::Center)
    );

    auto makeBtn = [&](char const* text, char const* bg, Button::ButtonCallback cb) {
        auto* spr = ButtonBackgroundSprite::create(text, "bigFont.fnt", bg);
        spr->setWidth(118.f);
        spr->setHeight(24.f);
        spr->setLabelScale(0.35f);
        spr->setLabelOffset(1.5f);
        actionRow->addChild(Button::createWithNode(spr, std::move(cb)));
    };

    makeBtn("Run Script", "GJ_button_01.png", [this](Button*) {
        this->executeEditorScript(false);
    });
    makeBtn("Dry Run", "GJ_button_04.png", [this](Button*) {
        this->executeEditorScript(true);
    });
    makeBtn("Undo Last", "GJ_button_05.png", [this](Button*) {
        auto res = EditorEngine::get().undoAction(matjson::makeObject({{"steps", 1}}));
        if (m_scriptOutputLabel) {
            m_scriptOutputLabel->setText(res.isError ? res.summary : "Undid last editor batch.");
            m_scriptOutputLabel->setColor(res.isError ? ccColor3B{255, 110, 110} : ccColor3B{180, 235, 255});
        }
    });

    actionRow->updateLayout();
    m_scriptsTab->addChild(actionRow);

    m_mainLayer->addChildAtPosition(m_scriptsTab, Anchor::Center, {0.f, -26.f});
}

void McpControlPopup::selectTab(Tab tab) {
    m_activeTab = tab;
    if (m_statusTab) m_statusTab->setVisible(tab == Tab::Status);
    if (m_activityTab) m_activityTab->setVisible(tab == Tab::Activity);
    if (m_scriptsTab) m_scriptsTab->setVisible(tab == Tab::Scripts);

    if (m_tabBtnStatusBg) m_tabBtnStatusBg->setBG(tab == Tab::Status ? "GJ_button_01.png" : "GJ_button_04.png", false);
    if (m_tabBtnActivityBg) m_tabBtnActivityBg->setBG(tab == Tab::Activity ? "GJ_button_01.png" : "GJ_button_04.png", false);
    if (m_tabBtnScriptsBg) m_tabBtnScriptsBg->setBG(tab == Tab::Scripts ? "GJ_button_01.png" : "GJ_button_04.png", false);

    if (tab == Tab::Status) refreshStatusUI();
    if (tab == Tab::Activity) refreshActivityLog();
    if (tab == Tab::Scripts && m_scriptInput && m_scriptInput->getString().empty()) {
        loadSelectedScriptIntoEditor();
    }
}

void McpControlPopup::refreshStatusUI() {
    auto stats = ActivityLog::get().getStats();
    bool ro = McpServer::get().isReadOnly();

    if (m_statusBannerLabel) {
        if (!stats.running) {
            m_statusBannerLabel->setText("SERVER STOPPED");
            m_statusBannerLabel->setColor({255, 105, 105});
        } else if (ro) {
            m_statusBannerLabel->setText("RUNNING (READ-ONLY)");
            m_statusBannerLabel->setColor({255, 210, 80});
        } else {
            m_statusBannerLabel->setText("SERVER ONLINE");
            m_statusBannerLabel->setColor({95, 255, 130});
        }
    }

    if (m_endpointLabel) {
        m_endpointLabel->setText(McpServer::get().getEndpointUrl());
    }
    if (m_bindErrorLabel) {
        m_bindErrorLabel->setText(stats.bindError);
    }
    if (m_serverToggle) {
        m_serverToggle->setToggled(Mod::get()->getSettingValue<bool>("server-enabled"), false);
    }
    if (m_readOnlyToggle) {
        m_readOnlyToggle->setToggled(ro, false);
    }

    if (m_statsLabel) {
        auto ed = EditorEngine::get().getQuickStatus();
        bool inEd = ed["in_editor"].asBool().unwrapOr(false);
        int objCnt = ed["object_count"].asInt().unwrapOr(0);
        m_statsLabel->setText(fmt::format(
            "Tools: {}  |  Requests: {} ({} err)\n"
            "Placed: {}  |  Deleted: {}  |  Lua Scripts Run: {}\n"
            "Editor: {} ({} objects)",
            ToolRegistry::get().toolCount(),
            stats.requestsTotal, stats.errorsTotal,
            stats.objectsPlaced, stats.objectsDeleted, stats.scriptsRun,
            inEd ? ed["level_name"].asString().unwrapOr("Open") : "Not in editor",
            objCnt
        ));
    }
}

void McpControlPopup::refreshActivityLog() {
    if (!m_activityScroll || !m_activityScroll->m_contentLayer) return;
    auto entries = ActivityLog::get().getRecent(60);

    auto* content = m_activityScroll->m_contentLayer;
    content->removeAllChildren();

    float const scrollW = m_activityScroll->getContentWidth();
    float const scrollH = m_activityScroll->getContentHeight();

    if (entries.empty()) {
        auto* emptyRow = CCNode::create();
        emptyRow->setAnchorPoint({0.5f, 0.5f});
        emptyRow->setContentSize({scrollW, scrollH});

        auto* emptyLbl = Label::create("No MCP tool calls yet. Connect an agent to 127.0.0.1!", "chatFont.fnt");
        emptyLbl->setScale(0.68f);
        emptyLbl->setColor({180, 180, 195});
        emptyLbl->setAlignment(Label::Alignment::Center);
        emptyLbl->setLimitLabelWidth(scrollW - 16.f, 0.68f, 0.40f);
        emptyLbl->setPosition({scrollW / 2.f, scrollH / 2.f});
        emptyRow->addChild(emptyLbl);
        content->addChild(emptyRow);
    } else {
        m_lastSeenEventId = entries.front().id;
        for (auto const& e : entries) {
            auto* row = CCNode::create();
            row->setAnchorPoint({0.5f, 0.5f});
            row->setContentSize({scrollW - 8.f, 16.f});

            std::string line = fmt::format(
                "[{}] {} - {} ({:.1f}ms)",
                e.timestamp, e.toolName, e.summary, e.durationMs
            );
            auto* lbl = Label::create(line, "chatFont.fnt");
            lbl->setScale(0.58f);
            lbl->setAnchorPoint({0.f, 0.5f});
            lbl->setAlignment(Label::Alignment::Left);
            lbl->setPosition({4.f, 8.f});
            lbl->setLimitLabelWidth(scrollW - 16.f, 0.58f, 0.35f);
            lbl->setColor(e.ok ? ccColor3B{165, 255, 185} : ccColor3B{255, 130, 130});
            row->addChild(lbl);
            content->addChild(row);
        }
    }

    content->updateLayout();
    m_activityScroll->scrollToTop();
}

void McpControlPopup::refreshScriptSelector() {
    m_scriptNames.clear();
    for (auto const& s : PrefabManager::get().listScripts()) {
        if (auto n = s["name"].asString()) {
            m_scriptNames.push_back(n.unwrap());
        }
    }
    if (m_selectedScriptIdx >= m_scriptNames.size()) {
        m_selectedScriptIdx = 0;
    }
    if (m_scriptPickerLabel) {
        if (m_scriptNames.empty()) {
            m_scriptPickerLabel->setText("(No Saved Scripts)");
        } else {
            m_scriptPickerLabel->setText(fmt::format(
                "{} ({}/{})",
                m_scriptNames[m_selectedScriptIdx],
                m_selectedScriptIdx + 1,
                m_scriptNames.size()
            ));
        }
    }
}

void McpControlPopup::loadSelectedScriptIntoEditor() {
    if (m_scriptNames.empty() || !m_scriptInput) return;
    std::string name = m_scriptNames[m_selectedScriptIdx];
    if (m_scriptPickerLabel) {
        m_scriptPickerLabel->setText(fmt::format(
            "{} ({}/{})", name, m_selectedScriptIdx + 1, m_scriptNames.size()
        ));
    }
    std::string err;
    if (auto code = PrefabManager::get().loadScript(name, err)) {
        m_scriptInput->setString(*code, false);
    }
}

void McpControlPopup::executeEditorScript(bool dryRun) {
    if (!m_scriptInput) return;
    std::string code = m_scriptInput->getString();
    if (code.empty()) {
        if (m_scriptOutputLabel) {
            m_scriptOutputLabel->setText("Enter Lua code first or click Load.");
            m_scriptOutputLabel->setColor({255, 210, 90});
        }
        return;
    }

    auto res = EditorEngine::get().runLuaScript(matjson::makeObject({
        {"code", code},
        {"dry_run", dryRun},
    }));

    if (m_scriptOutputLabel) {
        if (res.isError) {
            m_scriptOutputLabel->setText(fmt::format("Error: {}", res.summary));
            m_scriptOutputLabel->setColor({255, 115, 115});
        } else {
            std::string stdoutLine = res.structured["stdout"].asString().unwrapOr("");
            if (stdoutLine.size() > 90) stdoutLine.resize(90);
            m_scriptOutputLabel->setText(fmt::format(
                "{} {}",
                res.summary,
                stdoutLine.empty() ? "" : ("| " + stdoutLine)
            ));
            m_scriptOutputLabel->setColor({145, 255, 175});
        }
    }
    refreshStatusUI();
}

void McpControlPopup::onRefreshTick(float) {
    if (m_activeTab == Tab::Status) {
        refreshStatusUI();
    } else if (m_activeTab == Tab::Activity) {
        auto stats = ActivityLog::get().getStats();
        if (stats.lastEventId != m_lastSeenEventId) {
            refreshActivityLog();
        }
    }
}

} // namespace editor_mcp
