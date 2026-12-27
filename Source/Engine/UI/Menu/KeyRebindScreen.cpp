#include "pch.h"

#include "Engine/UI/Menu/KeyRebindScreen.h"

#include "Core/Log/Logger.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widgets/TextWidget.h"

namespace sw
{
    KeyRebindScreen::KeyRebindScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _capturedSlotText{}
        , _settingID{}
        , _pSettings{ nullptr }
        , _openFrame{ 0 }
        , _escapeHold{}
        , _listenTimeout{}
        , _bListening{ SW_TRUE }
        , _bEscapeHeld{ SW_FALSE }
    {
        _listenTimeout.start( kListenTimeoutSeconds );
    }

    KeyRebindScreen::~KeyRebindScreen() = default;

    UIScreenHandle KeyRebindScreen::open( UISubsystem& ui, UserSettingsSubsystem& settings, const hashed_string& settingID, string_view documentPath )
    {
        return ui.openScreen<KeyRebindScreen>( documentPath, [&ui, &settings, &settingID]( KeyRebindScreen& screen )
        {
            screen._pSettings = &settings;
            screen._settingID = settingID;
            screen._openFrame = ui.getInputSubsystem() != nullptr ? ui.getInputSubsystem()->getBeginFrameCount() : 0;
            return screen.validateWidgets();
        } );
    }

    bool KeyRebindScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( command == hashed_string( kSwapCommand ) )
        {
            if ( _pSettings != nullptr && _capturedSlotText.empty() == false )
                (void)_pSettings->setPendingBinding( _settingID, _capturedSlotText, UserSettingBindingPolicy::Swap );
            close();
            return true;
        }
        if ( command == hashed_string( ConfirmDialogScreen::kCancelCommand ) )
        {
            close();
            return true;
        }
        return UIScreen::onCommand( command, source );
    }

    bool KeyRebindScreen::onBack()
    {
        close();
        return true;
    }

    bool KeyRebindScreen::validateWidgets() const
    {
        const WidgetTree& tree    = getTree();
        bool              bFound  = true;
        const auto        require = [this, &bFound]( const Widget* pWidget, const utf8* pName )
        {
            if ( pWidget != nullptr )
                return;
            SW_LOG_ERROR_ID( "KeyRebindScreen.DocumentWidgetMissing", "[UI] 키 바인딩 창 문서 %# 에 위젯 '%#' 이 없다", getDocumentPath().c_str(), pName );
            bFound = false;
        };
        require( tree.findWidgetByName( hashed_string( kPromptName ) ), kPromptName );
        require( tree.findWidgetByName( hashed_string( kConflictRowName ) ), kConflictRowName );
        require( tree.findWidget<TextWidget>( hashed_string( kConflictTargetName ) ), kConflictTargetName );
        require( tree.findWidgetByName( hashed_string( kConflictButtonsName ) ), kConflictButtonsName );
        require( tree.findWidgetByName( hashed_string( kSwapCommand ) ), kSwapCommand );
        require( tree.findWidgetByName( hashed_string( ConfirmDialogScreen::kCancelCommand ) ), ConfirmDialogScreen::kCancelCommand );
        return bFound;
    }

    void KeyRebindScreen::onTick( float32 deltaSeconds )
    {
        UISubsystem*    pUI           = getUISubsystem();
        InputSubsystem* pInput        = pUI != nullptr ? pUI->getInputSubsystem() : nullptr;
        const bool      bNotListening = _bListening == false || pInput == nullptr || _pSettings == nullptr;
        if ( bNotListening )
            return;
        // 연 프레임의 입력(창을 연 확인이나 클릭)은 받지 않는다.
        if ( pInput->getBeginFrameCount() == _openFrame )
            return;
        const KeyboardDevice* pKeyboard = pInput->getKeyboard();
        if ( _bEscapeHeld )
        {
            if ( pKeyboard != nullptr && pKeyboard->isKeyDown( Key::Escape ) )
            {
                if ( _escapeHold.update( RealSeconds{ deltaSeconds } ) )
                    capture( InputKey::fromKey( Key::Escape ) );
                return;
            }
            close(); // 1 초 전에 뗐으므로 취소한다
            return;
        }
        InputKey slot{};
        if ( pInput->findFirstPressedSlot( slot ) == false )
        {
            if ( _listenTimeout.update( RealSeconds{ deltaSeconds } ) )
                close(); // 받은 것이 없으니 보류 값은 그대로다
            return;
        }
        if ( slot == InputKey::fromKey( Key::Escape ) )
        {
            _bEscapeHeld = SW_TRUE;
            _escapeHold.start( kEscapeHoldSeconds );
            pUI->getInputRouter().getConsumption().consumeSlot( slot );
            return;
        }
        capture( slot );
    }

    void KeyRebindScreen::capture( const InputKey& slot )
    {
        UISubsystem* pUI = getUISubsystem();
        if ( pUI != nullptr )
            pUI->getInputRouter().getConsumption().consumeSlot( slot );
        _capturedSlotText = InputKey::toText( slot );
        _bListening       = SW_FALSE;
        UserSettingBindingConflict conflict{};
        if ( _pSettings->findBindingConflict( _settingID, _capturedSlotText, conflict ) )
        {
            showConflict( conflict._settingID, conflict._action );
            return;
        }
        const UserSettingSetResult result = _pSettings->setPendingBinding( _settingID, _capturedSlotText, UserSettingBindingPolicy::Reject );
        if ( result != UserSettingSetResult::Accepted && result != UserSettingSetResult::Unchanged )
            SW_LOG_WARNING_ID( "KeyRebindScreen.KeyBindingNotAccepted", "[UI] Key binding '%#' for '%#' was not accepted", _capturedSlotText.c_str(), _settingID.c_str() );
        close();
    }

    void KeyRebindScreen::showConflict( const hashed_string& otherSettingID, const hashed_string& otherAction )
    {
        // 연 뒤에 문서를 다시 읽어 위젯이 빠졌으면 겹침을 물을 수 없다. 묻지 못한 채 바인딩하지 않고 취소한다.
        if ( validateWidgets() == false )
        {
            close();
            return;
        }
        WidgetTree& tree = getTree();
        // 상대 이름: 설정이면 그 메뉴 이름(텍스트 키이며 텍스트 위젯이 해석한다), 스키마 밖이면 액션 이름이다.
        const UserSettingDef* pOther = otherSettingID.empty() ? nullptr : _pSettings->findSetting( otherSettingID );
        tree.findWidget<TextWidget>( hashed_string( kConflictTargetName ) )->setText( pOther != nullptr && pOther->_textKey.empty() == false ? string_view( pOther->_textKey ) : string_view( otherAction.c_str() ) );
        tree.findWidgetByName( hashed_string( kConflictRowName ) )->setVisibility( WidgetVisibility::Visible );
        tree.findWidgetByName( hashed_string( kConflictButtonsName ) )->setVisibility( WidgetVisibility::Visible );
        tree.findWidgetByName( hashed_string( kPromptName ) )->setVisibility( WidgetVisibility::Collapsed );
        // 스키마 밖 액션과 겹치면 맞바꿀 상대가 없다. 바꾸기를 숨기고 취소만 남긴다.
        Widget* pSwap = tree.findWidgetByName( hashed_string( kSwapCommand ) );
        if ( pOther == nullptr )
            pSwap->setVisibility( WidgetVisibility::Collapsed );
        UISubsystem* pUI = getUISubsystem();
        if ( pUI == nullptr )
            return;
        Widget* pFocus = pOther != nullptr ? pSwap : tree.findWidgetByName( hashed_string( ConfirmDialogScreen::kCancelCommand ) );
        if ( pFocus != nullptr )
            (void)pUI->getInputRouter().getFocusManager().setFocus( tree, pFocus->getID() );
    }
} // namespace sw
