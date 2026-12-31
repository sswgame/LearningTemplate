#include "pch.h"

#include "Engine/UI/Menu/OptionsMenuScreen.h"

#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Document/UIBindingDef.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/Menu/KeyRebindScreen.h"
#include "Engine/UI/Overlay/UINotificationSubsystem.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/ButtonWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/UIReply.h"

namespace sw
{
    namespace
    {
        constexpr utf8 kTabsName[]                = "Tabs";
        constexpr utf8 kOptionRowsName[]          = "Rows";
        constexpr utf8 kRestartNotificationName[] = "RestartNotification";
        constexpr utf8 kValueName[]               = "Value";
        constexpr utf8 kValueTextName[]           = "ValueText";
        constexpr utf8 kOptionLabelName[]         = "Label";
        constexpr utf8 kGlyphName[]               = "Glyph";
        constexpr utf8 kTabClass[]                = "tab";
        constexpr utf8 kSelectedTabClass[]        = "tab selected";

        /**
         * @brief 설정 @p setting 의 형식에 맞는 행 템플릿 문서 경로입니다(@p documents 의 `_uiOptionsRow*`).
         * @details 열거형 행은 입력 방식 @p mode 가 탐색(패드 · 키보드)이면 좌우로 고르는 `RotatorWidget` 견본(`_uiOptionsRowEnumPad`)이고, 포인터이면 펼치는 콤보 상자 견본이다.
         *          행은 탭을 고를 때 짓는다 — 행을 지은 뒤에 입력 방식이 바뀌어도 그 행은 그대로 쓸 수 있고(콤보는 `UI.Accept` 로, 로테이터는 클릭으로), 다음 탭 전환 때 바뀐다.
         */
        const string& findRowDocument( const EngineDefaultAssets& documents, const UserSettingDef& setting, UIInputMode mode )
        {
            return UserSettingsSchema::getTypeTraits( setting._type )._pGetRowDocument( documents, mode == UIInputMode::Navigation ).get();
        }
    } // namespace

    OptionsMenuScreen::OptionsMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _listCategory{}
        , _listTabButton{}
        , _listRow{}
        , _pSettings{ nullptr }
        , _promptScreen{ kInvalidUIScreenHandle }
        , _selectedTab{ 0 }
        , _settingsSubscription{}
        , _seenGlyphRevision{ 0 }
        , _bRowsDirty{ SW_TRUE }
    {
    }

    OptionsMenuScreen::~OptionsMenuScreen() = default;

    UIScreenHandle OptionsMenuScreen::open( UISubsystem& ui )
    {
        UserSettingsSubsystem* pSettings = ui.findUserSettings();
        if ( pSettings == nullptr )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsMenuNeedsUser", "[UI] Options menu needs the user settings service" );
            return kInvalidUIScreenHandle;
        }
        // 행 짓기가 UI 시스템(행 문서 · 입력 방식)을 읽으므로 올린 뒤에 짓는다 — 올리기 전 준비 람다(`openScreen` 의 prepare)에서는 `getUISubsystem` 이 nullptr 이다.
        const UIScreenHandle     handle  = ui.openScreen<OptionsMenuScreen>( ui.getOptionsMenuDocument() );
        OptionsMenuScreen* const pScreen = ui.getScreenStack().findOpenScreen<OptionsMenuScreen>( handle );
        if ( pScreen == nullptr )
            return kInvalidUIScreenHandle;
        pScreen->_pSettings            = pSettings;
        pScreen->_settingsSubscription = pSettings->registerEventListener( SW_DELEGATE_METHOD( UserSettingEventListener, &OptionsMenuScreen::onSettingEvent, pScreen ) );
        pScreen->rebuild();
        return handle;
    }

    void OptionsMenuScreen::revert()
    {
        if ( _pSettings != nullptr )
            _pSettings->revertPending();
    }

    void OptionsMenuScreen::defaults()
    {
        if ( _pSettings != nullptr && _selectedTab < _listCategory.size() )
            _pSettings->resetCategoryToDefaults( _listCategory[_selectedTab] );
    }

    void OptionsMenuScreen::selectSourceTab()
    {
        const Widget* const pSource = getCommandSource();
        for ( uint32 index = 0; pSource != nullptr && index < static_cast<uint32>( _listTabButton.size() ); ++index )
        {
            if ( _listTabButton[index] == pSource->getID() )
                selectTab( index );
        }
    }

    void OptionsMenuScreen::rebind()
    {
        const Widget* const pSource  = getCommandSource();
        UISubsystem* const  pUI      = getUISubsystem();
        const bool          bUnbound = pUI == nullptr || _pSettings == nullptr;
        if ( pSource == nullptr || bUnbound )
            return;
        for ( const RowEntry& row : _listRow )
        {
            if ( row._value == pSource->getID() && isPromptOpen() == false )
                _promptScreen = KeyRebindScreen::open( *pUI, *_pSettings, row._settingID, pUI->getEngineDefaultAssets()._uiKeyRebind.get() );
        }
    }

    bool OptionsMenuScreen::onBack()
    {
        requestClose();
        return true;
    }

    bool OptionsMenuScreen::onUnhandledAction( const hashed_string& action )
    {
        const uint32 tabCount = getTabCount();
        if ( tabCount == 0 )
            return false;
        if ( action == hashed_string( UIActionName::kTabNext ) )
        {
            selectTab( ( _selectedTab + 1 ) % tabCount );
            return true;
        }
        if ( action == hashed_string( UIActionName::kTabPrevious ) )
        {
            selectTab( ( _selectedTab + tabCount - 1 ) % tabCount );
            return true;
        }
        return false;
    }

    void OptionsMenuScreen::onTick( float32 /*deltaSeconds*/ )
    {
        // 다시 시작 필요 여부는 설정 통보(`onSettingEvent`)나 행 · 문서를 새로 지을 때만 바뀐다 — 그 표시를 보고 틱마다 모든 설정을 훑지 않는다. `refreshGlyphs` 가 표시를 지우므로 먼저 읽는다.
        const bool bSettingsChanged = _bRowsDirty == SW_TRUE;
        refreshGlyphs();
        if ( bSettingsChanged )
            refreshRestartNotification();
    }

    void OptionsMenuScreen::onTreeRebuilt()
    {
        // 문서를 다시 만들었다. 탭과 행은 코드로 붙인 것이라 새 트리에 다시 만든다.
        rebuild();
    }

    void OptionsMenuScreen::selectTab( uint32 index )
    {
        if ( index >= getTabCount() )
            return;
        _selectedTab     = index;
        WidgetTree& tree = getTree();
        for ( uint32 tabIndex = 0; tabIndex < static_cast<uint32>( _listTabButton.size() ); ++tabIndex )
        {
            Widget* pButton = tree.findWidgetByID( _listTabButton[tabIndex] );
            if ( pButton != nullptr )
                pButton->setStyleClass( tabIndex == index ? kSelectedTabClass : kTabClass );
        }
        populateRows();
        // 탐색 방식이면 첫 행으로 간다. 탭을 바꾼 패드 사용자가 바로 행을 고를 수 있다.
        UISubsystem* pUI                = getUISubsystem();
        const bool   bNoNavigationFocus = pUI == nullptr || pUI->getInputRouter().getInputMode() != UIInputMode::Navigation || _listRow.empty() || pUI->getScreenStack().getActiveScreen() != this;
        if ( bNoNavigationFocus )
            return;
        (void)pUI->getInputRouter().getFocusManager().setFocus( tree, _listRow.front()._value );
    }

    void OptionsMenuScreen::apply()
    {
        if ( _pSettings == nullptr )
            return;
        const UserSettingsSubsystem::ApplyResult result             = _pSettings->applyPending();
        UISubsystem*                             pUI                = getUISubsystem();
        const bool                               bOpenConfirmPrompt = result._bAwaitingConfirm && pUI != nullptr && isPromptOpen() == false;
        if ( bOpenConfirmPrompt )
            _promptScreen = SettingsConfirmScreen::open( *pUI, *_pSettings, pUI->getEngineDefaultAssets()._uiSettingsConfirm.get() );
        if ( result._bNeedsRestart && pUI != nullptr )
        {
            UINotificationSubsystem::Def notification{};
            notification._text     = SW_LOCALIZED_MESSAGE( "Notification", "RestartRequired" ).str();
            notification._duration = Duration::fromSeconds( 6 );
            notification._type     = UINotificationType::Warning;
            engine::EngineScopeUtil::getSubsystem<UINotificationSubsystem>().post( notification );
        }
        refreshRestartNotification();
    }

    void OptionsMenuScreen::requestClose()
    {
        if ( _pSettings != nullptr && _pSettings->hasPendingChanges() )
        {
            openUnsavedPrompt();
            return;
        }
        close();
    }

    void OptionsMenuScreen::rebuild()
    {
        WidgetTree&  tree  = getTree();
        PanelWidget* pTabs = tree.findWidget<PanelWidget>( kTabsName );
        _bRowsDirty        = SW_TRUE; // 문서를 새로 읽었다 — 행 · 다시 시작 알림 줄을 다음 틱에 맞춘다(탭이 없어도)
        _listCategory.clear();
        _listTabButton.clear();
        if ( _pSettings == nullptr || pTabs == nullptr )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsMenuDocumentNo", "[UI] Options menu document %# has no '%#' panel", getDocumentPath().c_str(), kTabsName );
            return;
        }
        pTabs->clearChildren();
        vector<const UserSettingDef*> listSetting;
        for ( const UserSettingCategoryDef& category : _pSettings->getCategories() )
        {
            listSetting.clear();
            _pSettings->collectSettings( category._id, listSetting );
            if ( listSetting.empty() )
                continue; // 이 게임이나 플랫폼에 보일 설정이 없는 탭은 뺀다
            unique_ptr<ButtonWidget>                 button = make_unique<ButtonWidget>();
            StringBuilder<constant::buffer::kMax256> tabName;
            tabName.appendFormat( "Tab.%#", category._id.c_str() );
            button->setName( hashed_string( tabName.c_str() ) );
            button->setStyleClass( kTabClass );
            button->setCommand( "SelectSourceTab" ); // 명령 함수 `selectSourceTab`
            unique_ptr<TextWidget> label = make_unique<TextWidget>();
            label->setText( category._textKey.empty() ? string_view( category._id.c_str() ) : string_view( category._textKey ) );
            (void)button->addChild( std::move( label ) );
            _listTabButton.push_back( button->getID() );
            _listCategory.push_back( category._id );
            (void)pTabs->addChild( std::move( button ) );
        }
        selectTab( _selectedTab < getTabCount() ? _selectedTab : 0 );
    }

    void OptionsMenuScreen::populateRows()
    {
        PanelWidget* pRows = getTree().findWidget<PanelWidget>( kOptionRowsName );
        if ( pRows == nullptr || _pSettings == nullptr )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsMenuDocumentNo", "[UI] Options menu document %# has no '%#' panel", getDocumentPath().c_str(), kOptionRowsName );
            return;
        }
        pRows->clearChildren();
        _listRow.clear();
        removeOrphanBindings(); // 지운 행의 설정 바인딩을 정리한다
        if ( _selectedTab >= _listCategory.size() )
            return;
        vector<const UserSettingDef*> listSetting;
        _pSettings->collectSettings( _listCategory[_selectedTab], listSetting );
        for ( const UserSettingDef* pSetting : listSetting )
        {
            createRow( *pRows, *pSetting ); // 실패는 createRow 가 오류로 남기고, 남은 행은 계속 만든다
        }
        _bRowsDirty = SW_TRUE;
    }

    void OptionsMenuScreen::createRow( PanelWidget& rows, const UserSettingDef& setting )
    {
        UISubsystem* pUI = getUISubsystem();
        if ( pUI == nullptr )
            return;
        const string&                documentPath = findRowDocument( pUI->getEngineDefaultAssets(), setting, pUI->getInputRouter().getInputMode() );
        const string                 prefix( setting._id.c_str() );
        vector<UIBindingDef>         listBinding;
        expected<unique_ptr<Widget>> built = engine::EngineScopeUtil::getSubsystem<UIDocumentCacheSubsystem>().instantiateFragment( documentPath, rows.computeTreeDepth(), prefix, listBinding );
        if ( built.has_value() == false )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsRowFailed", "[UI] Options row for '%#' failed: %#", setting._id.c_str(), built.error() );
            return;
        }
        (void)rows.addChild( std::move( *built ) );
        WidgetTree& tree = getTree();
        // 템플릿에 적힌 바인딩(게임이 덮어쓴 행 템플릿)도 그대로 연결한다.
        for ( const UIBindingDef& binding : listBinding )
        {
            addBinding( binding );
        }

        TextWidget* pLabel = tree.findWidget<TextWidget>( hashed_string( UIDocumentCacheSubsystem::makePrefixedName( prefix, kOptionLabelName ) ) );
        if ( pLabel != nullptr )
            pLabel->setText( setting._textKey.empty() ? string_view( prefix ) : string_view( setting._textKey ) );
        RowEntry entry{};
        entry._settingID = setting._id;
        Widget* pValue   = tree.findWidgetByName( hashed_string( UIDocumentCacheSubsystem::makePrefixedName( prefix, kValueName ) ) );
        if ( pValue == nullptr )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsRowDocumentNo", "[UI] Options row document %# has no '%#' widget", documentPath, kValueName );
            return;
        }
        entry._value = pValue->getID();
        if ( pLabel != nullptr && pValue->getAccessibleName().empty() )
            pValue->setAccessibleLabelledBy( pLabel->getName() ); // 스크린 리더가 슬라이더 · 콤보를 옆 레이블의 글로 읽는다
        StringBuilder<constant::buffer::kMax256> expression;
        expression.appendFormat( "{setting:%#}", prefix );
        const utf8* pProperty = UserSettingsSchema::getTypeTraits( setting._type )._pRowValueProperty;
        if ( pProperty != nullptr )
            addBinding( UIBindingDef{ pProperty, expression.toString(), pValue->getID(), 0 } );
        Widget* pValueText = tree.findWidgetByName( hashed_string( UIDocumentCacheSubsystem::makePrefixedName( prefix, kValueTextName ) ) );
        if ( pValueText != nullptr )
        {
            expression.clear();
            expression.appendFormat( "{setting:%#, mode=OneWay}", prefix );
            addBinding( UIBindingDef{ "_text", expression.toString(), pValueText->getID(), 0 } );
        }
        Widget* pGlyph = tree.findWidgetByName( hashed_string( UIDocumentCacheSubsystem::makePrefixedName( prefix, kGlyphName ) ) );
        if ( pGlyph != nullptr )
            entry._glyph = pGlyph->getID();
        _listRow.push_back( entry );
    }

    void OptionsMenuScreen::refreshGlyphs()
    {
        UISubsystem* pUI = getUISubsystem();
        if ( _pSettings == nullptr || pUI == nullptr )
            return;
        // 글리프는 입력 장치 종류 · 키 재배치(UI 글리프 번호)와 설정 값에, 사용 가능 여부는 설정 값에만 기댄다 — 둘 다 안 바뀐 틱은 행마다 해석하지 않는다.
        const uint32 glyphRevision = pUI->getGlyphRevision();
        if ( _bRowsDirty == SW_FALSE && glyphRevision == _seenGlyphRevision )
            return;
        _bRowsDirty                 = SW_FALSE;
        _seenGlyphRevision          = glyphRevision;
        const InputGlyphStyle style = pUI->getInputSubsystem() != nullptr ? pUI->getInputSubsystem()->getActiveGlyphStyle() : InputGlyphStyle::KeyboardMouse;
        for ( const RowEntry& row : _listRow )
        {
            TextWidget* pGlyph = TypeCastUtil::castTo<TextWidget>( getTree().findWidgetByID( row._glyph ) );
            if ( pGlyph == nullptr )
                continue;
            const string glyph = _pSettings->getBindingGlyph( row._settingID, style );
            if ( pGlyph->getText() != glyph )
                pGlyph->setText( glyph );
            Widget* pValue = getTree().findWidgetByID( row._value );
            if ( pValue != nullptr )
                pValue->setEnabled( _pSettings->isSettingEnabled( row._settingID ) );
        }
    }

    void OptionsMenuScreen::onSettingEvent( const UserSettingEvent& /*event*/ )
    {
        _bRowsDirty = SW_TRUE;
    }

    void OptionsMenuScreen::refreshRestartNotification()
    {
        Widget* pNotification = getTree().findWidgetByName( kRestartNotificationName );
        if ( pNotification != nullptr && _pSettings != nullptr )
            pNotification->setVisibility( _pSettings->isRestartRequired() ? WidgetVisibility::Visible : WidgetVisibility::Collapsed );
    }

    void OptionsMenuScreen::openUnsavedPrompt()
    {
        UISubsystem* pUI = getUISubsystem();
        if ( pUI == nullptr || isPromptOpen() )
            return;
        _promptScreen     = pUI->openScreen<UIScreen>( pUI->getEngineDefaultAssets()._uiSettingsUnsaved.get() );
        UIScreen* pPrompt = pUI->getScreenStack().findScreen( _promptScreen );
        if ( pPrompt == nullptr )
            return;
        // 창의 버튼은 이 메뉴를 번호로 찾는다. 메뉴가 먼저 닫혀도(핫 리로드) 매달린 포인터가 없다.
        const UIScreenHandle menuHandle = getHandle();
        const auto           findMenu   = [pUI, menuHandle]
        { return static_cast<OptionsMenuScreen*>( pUI->getScreenStack().findScreen( menuHandle ) ); };
        _listPromptCommand.clear(); // 앞서 연 창의 구독(창이 닫혔으면 이미 무효)
        _listPromptCommand.push_back( pPrompt->registerCommand( "Apply", SW_DELEGATE_LAMBDA( UICommandDelegate, [pPrompt, findMenu]( const hashed_string&, Widget& )
        {
            pPrompt->close();
            OptionsMenuScreen* pMenu = findMenu();
            if ( pMenu != nullptr )
            {
                pMenu->apply();
                pMenu->close();
            }
        } ) ) );
        _listPromptCommand.push_back( pPrompt->registerCommand( "Discard", SW_DELEGATE_LAMBDA( UICommandDelegate, [pPrompt, findMenu]( const hashed_string&, Widget& )
        {
            pPrompt->close();
            OptionsMenuScreen* pMenu = findMenu();
            if ( pMenu != nullptr )
            {
                if ( pMenu->_pSettings != nullptr )
                    pMenu->_pSettings->revertPending();
                pMenu->close();
            }
        } ) ) );
        _listPromptCommand.push_back( pPrompt->registerCommand( hashed_string( ConfirmDialogScreen::kCancelCommand ), SW_DELEGATE_LAMBDA( UICommandDelegate, [pPrompt]( const hashed_string&, Widget& )
        { pPrompt->close(); } ) ) );
    }

    bool OptionsMenuScreen::isPromptOpen() const
    {
        const UISubsystem* pUI = getUISubsystem();
        return pUI != nullptr && pUI->getScreenStack().findOpenScreen( _promptScreen ) != nullptr;
    }

    void SettingsConfirmViewModel::setSecondsLeft( float32 secondsLeft )
    {
        (void)set( _secondsLeft, secondsLeft );
    }

    SettingsConfirmScreen::SettingsConfirmScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _viewModel{}
        , _pSettings{ nullptr }
    {
        setViewModel( &_viewModel );
    }

    SettingsConfirmScreen::~SettingsConfirmScreen()
    {
        setViewModel( nullptr );
    }

    UIScreenHandle SettingsConfirmScreen::open( UISubsystem& ui, UserSettingsSubsystem& settings, string_view documentPath )
    {
        return ui.openScreen<SettingsConfirmScreen>( documentPath, [&settings]( SettingsConfirmScreen& screen )
        {
            screen._pSettings = &settings;
            screen._viewModel.setSecondsLeft( settings.getConfirmSecondsLeft() );
            return true;
        } );
    }

    void SettingsConfirmScreen::keep()
    {
        if ( _pSettings != nullptr )
            _pSettings->confirmChanges();
        close();
    }

    bool SettingsConfirmScreen::onBack()
    {
        revert();
        return true;
    }

    void SettingsConfirmScreen::onTick( float32 /*deltaSeconds*/ )
    {
        // 시간은 매니저가 센다(호스트의 update). 확인 대기가 끝나면(유지, 시간 만료, 다른 곳의 되돌림) 창도 끝난다.
        if ( _pSettings == nullptr || _pSettings->isAwaitingConfirm() == false )
        {
            close();
            return;
        }
        _viewModel.setSecondsLeft( _pSettings->getConfirmSecondsLeft() );
    }

    void SettingsConfirmScreen::revert()
    {
        if ( _pSettings != nullptr )
            _pSettings->revertChangesNow();
        close();
    }
} // namespace sw
