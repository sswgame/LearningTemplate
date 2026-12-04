#include "pch.h"

#include "Engine/UI/Menu/OptionsMenuScreen.h"

#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Serialization/Compose/AssetTags.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Menu/KeyRebindScreen.h"
#include "Engine/UI/Menu/SettingsConfirmScreen.h"
#include "Engine/UI/Overlay/UINotificationSubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"

namespace sw
{
    namespace
    {
        struct OptionsMenuScreenInternal
        {
            static constexpr utf8 kTabsName[]                = "Tabs";
            static constexpr utf8 kRowsName[]                = "Rows";
            static constexpr utf8 kRestartNotificationName[] = "RestartNotification";
            static constexpr utf8 kValueName[]               = "Value";
            static constexpr utf8 kValueTextName[]           = "ValueText";
            static constexpr utf8 kLabelName[]               = "Label";
            static constexpr utf8 kGlyphName[]               = "Glyph";
            static constexpr utf8 kTabClass[]                = "tab";
            static constexpr utf8 kSelectedTabClass[]        = "tab selected";

            /** @brief 설정 종류 하나의 행 UI — 행 문서(엔진 UI 문서 묶음의 칸)와 값 위젯에 연결하는 필드(설정 바인딩 규약)입니다. */
            struct RowWidgetDesc
            {
                UserSettingKind _type;
                const utf8*     _pValueProperty;                     ///< 키 바인딩은 버튼이라 nullptr 입니다.
                string UIEngineDocuments::* _pRowDocument;           ///< 마우스 · 키보드 모드의 행 문서 칸입니다.
                string UIEngineDocuments::* _pNavigationRowDocument; ///< 패드 탐색 모드(`UIInputMode::Navigation`)의 행 문서 칸입니다.
            };

            /** @brief 종류마다 한 줄, 열거자 순서입니다 — 아래 static_assert 가 순서와 줄 수를 지킵니다. 경로 값은 엔진 기본 에셋 표에 있다. */
            static constexpr RowWidgetDesc kArrRowWidget[] = {
                {      UserSettingKind::Bool,      "_bChecked",       &UIEngineDocuments::_optionsRowBool,       &UIEngineDocuments::_optionsRowBool},
                {       UserSettingKind::Int,         "_value",        &UIEngineDocuments::_optionsRowInt,        &UIEngineDocuments::_optionsRowInt},
                {     UserSettingKind::Float,         "_value",      &UIEngineDocuments::_optionsRowFloat,      &UIEngineDocuments::_optionsRowFloat},
                {      UserSettingKind::Enum, "_selectedIndex",       &UIEngineDocuments::_optionsRowEnum,    &UIEngineDocuments::_optionsRowEnumPad},
                {UserSettingKind::KeyBinding,          nullptr, &UIEngineDocuments::_optionsRowKeyBinding, &UIEngineDocuments::_optionsRowKeyBinding},
                {    UserSettingKind::String,          "_text",     &UIEngineDocuments::_optionsRowString,     &UIEngineDocuments::_optionsRowString},
            };

            static constexpr bool isRowWidgetInEnumOrder()
            {
                for ( size_t index = 0; index < SW_COUNT_OF( kArrRowWidget ); ++index )
                {
                    if ( static_cast<size_t>( kArrRowWidget[index]._type ) != index )
                        return false;
                }
                return true;
            }

            static const RowWidgetDesc& getRowWidget( UserSettingKind type ) { return kArrRowWidget[static_cast<size_t>( type )]; }

            /** @brief @p widget 과 그 자손의 이름을 `<접두>.<이름>` 으로 감쌉니다(같은 견본을 행마다 써도 이름이 겹치지 않게). */
            static void prefixNames( Widget& widget, const string& prefix )
            {
                if ( widget.getName().empty() == false )
                {
                    StringBuilder<constant::buffer::kMax256> name;
                    name.appendFormat( "%#.%#", prefix, widget.getName().c_str() );
                    widget.setName( hashed_string( name.c_str() ) );
                }
                PanelWidget* pPanel = castTo<PanelWidget>( &widget );
                if ( pPanel == nullptr )
                    return;
                for ( uint32 index = 0; index < pPanel->getChildCount(); ++index )
                {
                    prefixNames( *pPanel->getChild( index ), prefix );
                }
            }
        };

        static_assert( OptionsMenuScreenInternal::isRowWidgetInEnumOrder(), "kArrRowWidget rows must follow UserSettingKind order" );
        static_assert( SW_COUNT_OF( OptionsMenuScreenInternal::kArrRowWidget ) == static_cast<size_t>( UserSettingKind::String ) + 1,
                       "kArrRowWidget needs one row per UserSettingKind" );
    } // namespace

    OptionsMenuScreen::OptionsMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _listCategory{}
        , _listTabButton{}
        , _listRow{}
        , _pSettings{ nullptr }
        , _promptScreen{ kInvalidUIScreenHandle }
        , _selectedTab{ 0 }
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
        const UIScreenHandle handle  = ui.openScreen<OptionsMenuScreen>( ui.getOptionsMenuDocument() );
        UIScreen*            pScreen = ui.findScreen( handle );
        if ( pScreen == nullptr )
            return kInvalidUIScreenHandle;
        OptionsMenuScreen& screen = static_cast<OptionsMenuScreen&>( *pScreen );
        screen._pSettings         = pSettings;
        screen.rebuild();
        return handle;
    }

    const string& OptionsMenuScreen::findRowDocument( const UIEngineDocuments& documents, const UserSettingDef& setting, UIInputMode mode )
    {
        const OptionsMenuScreenInternal::RowWidgetDesc& rowWidget = OptionsMenuScreenInternal::getRowWidget( setting._type );
        return documents.*( mode == UIInputMode::Navigation ? rowWidget._pNavigationRowDocument : rowWidget._pRowDocument );
    }

    bool OptionsMenuScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( command == hashed_string( "Apply" ) )
        {
            apply();
            return true;
        }
        if ( command == hashed_string( "Revert" ) )
        {
            if ( _pSettings != nullptr )
                _pSettings->revertPending();
            return true;
        }
        if ( command == hashed_string( "Defaults" ) )
        {
            if ( _pSettings != nullptr && _selectedTab < _listCategory.size() )
                _pSettings->resetCategoryToDefaults( _listCategory[_selectedTab] );
            return true;
        }
        if ( command == hashed_string( "Close" ) )
        {
            requestClose();
            return true;
        }
        if ( command == hashed_string( "SelectTab" ) )
        {
            for ( uint32 index = 0; index < static_cast<uint32>( _listTabButton.size() ); ++index )
            {
                if ( _listTabButton[index] == source.getID() )
                    selectTab( index );
            }
            return true;
        }
        if ( command == hashed_string( "Rebind" ) )
        {
            UISubsystem* pUI = getUISystem();
            for ( const RowEntry& row : _listRow )
            {
                const bool bOpenRebindPrompt = row._value == source.getID() && pUI != nullptr && _pSettings != nullptr && isPromptOpen() == false;
                if ( bOpenRebindPrompt )
                    _promptScreen = KeyRebindScreen::open( *pUI, *_pSettings, row._settingID, pUI->getEngineDocuments()._keyRebind );
            }
            return true;
        }
        return UIScreen::onCommand( command, source );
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

    void OptionsMenuScreen::onTick( float32 deltaSeconds )
    {
        (void)deltaSeconds;
        refreshGlyphs();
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
                pButton->setStyleClass( tabIndex == index ? OptionsMenuScreenInternal::kSelectedTabClass : OptionsMenuScreenInternal::kTabClass );
        }
        populateRows();
        // 탐색 방식이면 첫 행으로 간다. 탭을 바꾼 패드 사용자가 바로 행을 고를 수 있다.
        UISubsystem* pUI                = getUISystem();
        const bool   bNoNavigationFocus = pUI == nullptr || pUI->getInputRouter().getInputMode() != UIInputMode::Navigation || _listRow.empty() || pUI->getActiveScreen() != this;
        if ( bNoNavigationFocus )
            return;
        (void)pUI->getInputRouter().getFocusManager().setFocus( tree, _listRow.front()._value );
    }

    Widget* OptionsMenuScreen::findRowValueWidget( const hashed_string& settingID ) const
    {
        for ( const RowEntry& row : _listRow )
        {
            if ( row._settingID == settingID )
                return getTree().findWidgetByID( row._value );
        }
        return nullptr;
    }

    void OptionsMenuScreen::apply()
    {
        if ( _pSettings == nullptr )
            return;
        const UserSettingsApplyResult result             = _pSettings->applyPending();
        UISubsystem*                  pUI                = getUISystem();
        const bool                    bOpenConfirmPrompt = result._bAwaitingConfirm && pUI != nullptr && isPromptOpen() == false;
        if ( bOpenConfirmPrompt )
            _promptScreen = SettingsConfirmScreen::open( *pUI, *_pSettings, pUI->getEngineDocuments()._settingsConfirm );
        if ( result._bNeedsRestart && pUI != nullptr )
        {
            UINotificationDef notification{};
            notification._text            = SW_LOCALIZED_MESSAGE( "Notification", "RestartRequired" ).str();
            notification._durationSeconds = Duration::fromSeconds( 6 );
            notification._kind            = UINotificationKind::Warning;
            engine::getSubsystem<UINotificationSubsystem>().post( notification );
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
        PanelWidget* pTabs = tree.findWidget<PanelWidget>( OptionsMenuScreenInternal::kTabsName );
        _listCategory.clear();
        _listTabButton.clear();
        if ( _pSettings == nullptr || pTabs == nullptr )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsMenuDocumentNo", "[UI] Options menu document %# has no '%#' panel", getDocumentPath().c_str(), OptionsMenuScreenInternal::kTabsName );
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
            button->setStyleClass( OptionsMenuScreenInternal::kTabClass );
            button->setCommand( "SelectTab" );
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
        PanelWidget* pRows = getTree().findWidget<PanelWidget>( OptionsMenuScreenInternal::kRowsName );
        if ( pRows == nullptr || _pSettings == nullptr )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsMenuDocumentNo", "[UI] Options menu document %# has no '%#' panel", getDocumentPath().c_str(), OptionsMenuScreenInternal::kRowsName );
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
            (void)createRow( *pRows, *pSetting ); // 실패는 createRow 가 오류로 남기고, 남은 행은 계속 만든다
        }
    }

    bool OptionsMenuScreen::createRow( PanelWidget& rows, const UserSettingDef& setting )
    {
        using Internal   = OptionsMenuScreenInternal;
        UISubsystem* pUI = getUISystem();
        if ( pUI == nullptr )
            return false;
        const string&                                     documentPath = findRowDocument( pUI->getEngineDocuments(), setting, pUI->getInputRouter().getInputMode() );
        UIDocumentCacheSubsystem&                         documents    = engine::getSubsystem<UIDocumentCacheSubsystem>();
        const expected<shared_ptr<const UIDocumentAsset>> document     = documents.acquire( documentPath );
        vector<UIBindingDef>                              listBinding;
        expected<unique_ptr<Widget>>                      built = document.has_value() ? ( **document ).instantiate( documents, AssetTagSet{}, listBinding ) : unexpected( document.error() );
        if ( built.has_value() == false )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsRowFailed", "[UI] Options row for '%#' failed: %# (%#)", setting._id.c_str(), built.error().message(), built.error().detail() );
            return false;
        }
        unique_ptr<Widget> row = std::move( *built );
        const string       prefix( setting._id.c_str() );
        Internal::prefixNames( *row, prefix );
        (void)rows.addChild( std::move( row ) );
        WidgetTree& tree = getTree();
        // 템플릿에 적힌 바인딩(게임이 덮어쓴 행 템플릿)도 그대로 연결한다.
        for ( const UIBindingDef& binding : listBinding )
        {
            addBinding( binding );
        }

        fixed_string<constant::buffer::kMax256> widgetName;
        formatstring( widgetName.data(), widgetName.capacity(), "%#.%#", prefix, Internal::kLabelName );
        TextWidget* pLabel = tree.findWidget<TextWidget>( hashed_string( widgetName.c_str() ) );
        if ( pLabel != nullptr )
            pLabel->setText( setting._textKey.empty() ? string_view( prefix ) : string_view( setting._textKey ) );
        RowEntry entry{};
        entry._settingID = setting._id;
        formatstring( widgetName.data(), widgetName.capacity(), "%#.%#", prefix, Internal::kValueName );
        Widget* pValue = tree.findWidgetByName( hashed_string( widgetName.c_str() ) );
        if ( pValue == nullptr )
        {
            SW_LOG_ERROR_ID( "OptionsMenuScreen.OptionsRowDocumentNo", "[UI] Options row document %# has no '%#' widget", documentPath, Internal::kValueName );
            return false;
        }
        entry._value = pValue->getID();
        if ( pLabel != nullptr && pValue->getAccessibleName().empty() )
            pValue->setAccessibleLabelledBy( pLabel->getName() ); // 스크린 리더가 슬라이더 · 콤보를 옆 레이블의 글로 읽는다
        StringBuilder<constant::buffer::kMax256> expression;
        expression.appendFormat( "{setting:%#}", prefix );
        const utf8* pProperty = Internal::getRowWidget( setting._type )._pValueProperty;
        if ( pProperty != nullptr )
            addBinding( UIBindingDef{ pProperty, string( expression.view() ), pValue->getID(), 0 } );
        formatstring( widgetName.data(), widgetName.capacity(), "%#.%#", prefix, Internal::kValueTextName );
        Widget* pValueText = tree.findWidgetByName( hashed_string( widgetName.c_str() ) );
        if ( pValueText != nullptr )
        {
            expression.clear();
            expression.appendFormat( "{setting:%#, mode=OneWay}", prefix );
            addBinding( UIBindingDef{ "_text", string( expression.view() ), pValueText->getID(), 0 } );
        }
        formatstring( widgetName.data(), widgetName.capacity(), "%#.%#", prefix, Internal::kGlyphName );
        Widget* pGlyph = tree.findWidgetByName( hashed_string( widgetName.c_str() ) );
        if ( pGlyph != nullptr )
            entry._glyph = pGlyph->getID();
        _listRow.push_back( entry );
        return true;
    }

    void OptionsMenuScreen::refreshGlyphs()
    {
        UISubsystem* pUI = getUISystem();
        if ( _pSettings == nullptr || pUI == nullptr )
            return;
        const InputGlyphStyle style = pUI->getInputManager() != nullptr ? pUI->getInputManager()->getActiveGlyphStyle() : InputGlyphStyle::KeyboardMouse;
        for ( const RowEntry& row : _listRow )
        {
            TextWidget* pGlyph = castTo<TextWidget>( getTree().findWidgetByID( row._glyph ) );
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

    void OptionsMenuScreen::refreshRestartNotification()
    {
        Widget* pNotification = getTree().findWidgetByName( OptionsMenuScreenInternal::kRestartNotificationName );
        if ( pNotification != nullptr && _pSettings != nullptr )
            pNotification->setVisibility( _pSettings->isRestartRequired() ? WidgetVisibility::Visible : WidgetVisibility::Collapsed );
    }

    void OptionsMenuScreen::openUnsavedPrompt()
    {
        UISubsystem* pUI = getUISystem();
        if ( pUI == nullptr || isPromptOpen() )
            return;
        _promptScreen     = pUI->openScreen( pUI->getEngineDocuments()._settingsUnsaved );
        UIScreen* pPrompt = pUI->findScreen( _promptScreen );
        if ( pPrompt == nullptr )
            return;
        // 창의 버튼은 이 메뉴를 번호로 찾는다. 메뉴가 먼저 닫혀도(핫 리로드) 매달린 포인터가 없다.
        const UIScreenHandle menuHandle = getHandle();
        const auto           findMenu   = [pUI, menuHandle]()
        { return static_cast<OptionsMenuScreen*>( pUI->findScreen( menuHandle ) ); };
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
        _listPromptCommand.push_back( pPrompt->registerCommand( "Cancel", SW_DELEGATE_LAMBDA( UICommandDelegate, [pPrompt]( const hashed_string&, Widget& )
        { pPrompt->close(); } ) ) );
    }

    bool OptionsMenuScreen::isPromptOpen() const
    {
        const UISubsystem* pUI     = getUISystem();
        const UIScreen*    pPrompt = pUI != nullptr ? pUI->findScreen( _promptScreen ) : nullptr;
        return pPrompt != nullptr && pPrompt->isClosing() == false;
    }
} // namespace sw
