#include "pch.h"

#include "Engine/UI/Menu/KeyRebindScreen.h"

#include "Core/Log/Logger.h"

#include "Engine/Input/IInputDevice.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widgets/TextWidget.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"

namespace sw
{
    KeyRebindScreen::KeyRebindScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _capturedSlotText{}
        , _settingID{}
        , _pSettings{ nullptr }
        , _openFrame{ 0 }
        , _escapeHeldSeconds{ 0.0f }
        , _listenSeconds{ 0.0f }
        , _bListening{ SW_TRUE }
        , _bEscapeHeld{ SW_FALSE }
    {
    }

    KeyRebindScreen::~KeyRebindScreen() = default;

    UIScreenHandle KeyRebindScreen::open( UISubsystem& ui, UserSettingsSubsystem& settings, const hashed_string& settingID, string_view documentPath )
    {
        const UIScreenHandle handle  = ui.openScreen<KeyRebindScreen>( documentPath );
        UIScreen*            pScreen = ui.findScreen( handle );
        if ( pScreen == nullptr )
            return kInvalidUIScreenHandle;
        KeyRebindScreen& screen = static_cast<KeyRebindScreen&>( *pScreen );
        screen._pSettings       = &settings;
        screen._settingID       = settingID;
        screen._openFrame       = ui.getInputManager() != nullptr ? ui.getInputManager()->getBeginFrameCount() : 0;
        return handle;
    }

    bool KeyRebindScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( command == hashed_string( "Swap" ) )
        {
            if ( _pSettings != nullptr && _capturedSlotText.empty() == false )
                (void)_pSettings->setPendingBinding( _settingID, _capturedSlotText, UserSettingBindingPolicy::Swap );
            close();
            return true;
        }
        if ( command == hashed_string( "Cancel" ) )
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

    void KeyRebindScreen::onTick( float32 deltaSeconds )
    {
        UISubsystem*    pUI           = getUISystem();
        InputSubsystem* pInput        = pUI != nullptr ? pUI->getInputManager() : nullptr;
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
                _escapeHeldSeconds += deltaSeconds;
                if ( _escapeHeldSeconds >= kEscapeHoldSeconds.toSecondsFloat32() ) // 누적기 _escapeHeldSeconds 가 float 라 견주는 자리에서 한 번 되돌린다
                    capture( InputSlot::fromKey( Key::Escape ) );
                return;
            }
            close(); // 1 초 전에 뗐으므로 취소한다
            return;
        }
        InputSlot slot{};
        if ( pInput->findFirstPressedSlot( slot ) == false )
        {
            _listenSeconds += deltaSeconds;
            if ( _listenSeconds >= kListenTimeoutSeconds.toSecondsFloat32() )
                close(); // 받은 것이 없으니 보류 값은 그대로다
            return;
        }
        if ( slot == InputSlot::fromKey( Key::Escape ) )
        {
            _bEscapeHeld       = SW_TRUE;
            _escapeHeldSeconds = 0.0f;
            pUI->getInputRouter().getConsumption().consumeSlot( slot );
            return;
        }
        capture( slot );
    }

    void KeyRebindScreen::capture( const InputSlot& slot )
    {
        UISubsystem* pUI = getUISystem();
        if ( pUI != nullptr )
            pUI->getInputRouter().getConsumption().consumeSlot( slot );
        _capturedSlotText = InputSlot::toText( slot );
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
        WidgetTree& tree = getTree();
        // 상대 이름: 설정이면 그 메뉴 이름(텍스트 키이며 텍스트 위젯이 해석한다), 스키마 밖이면 액션 이름이다.
        const UserSettingDef* pOther  = otherSettingID.empty() ? nullptr : _pSettings->findSetting( otherSettingID );
        TextWidget*           pTarget = tree.findWidget<TextWidget>( "ConflictTarget" );
        if ( pTarget != nullptr )
            pTarget->setText( pOther != nullptr && pOther->_textKey.empty() == false ? string_view( pOther->_textKey ) : string_view( otherAction.c_str() ) );
        Widget* pRow = tree.findWidgetByName( "ConflictRow" );
        if ( pRow != nullptr )
            pRow->setVisibility( WidgetVisibility::Visible );
        Widget* pButtons = tree.findWidgetByName( "ConflictButtons" );
        if ( pButtons != nullptr )
            pButtons->setVisibility( WidgetVisibility::Visible );
        Widget* pPrompt = tree.findWidgetByName( "Prompt" );
        if ( pPrompt != nullptr )
            pPrompt->setVisibility( WidgetVisibility::Collapsed );
        // 스키마 밖 액션과 겹치면 맞바꿀 상대가 없다. 바꾸기를 숨기고 취소만 남긴다.
        Widget* pSwap = tree.findWidgetByName( "Swap" );
        if ( pSwap != nullptr && pOther == nullptr )
            pSwap->setVisibility( WidgetVisibility::Collapsed );
        UISubsystem* pUI = getUISystem();
        if ( pUI == nullptr )
            return;
        Widget* pFocus = pOther != nullptr ? pSwap : tree.findWidgetByName( "Cancel" );
        if ( pFocus != nullptr )
            (void)pUI->getInputRouter().getFocusManager().setFocus( tree, pFocus->getID() );
    }
} // namespace sw
