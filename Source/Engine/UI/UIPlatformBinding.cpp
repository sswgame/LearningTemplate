#include "pch.h"

#include "Engine/UI/UIPlatformBinding.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/QuitRequestSubsystem.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/PlatformClipboard.h"
#include "Engine/UI/Accessibility/IUIAccessibilityBridge.h"
#include "Engine/UI/Accessibility/UIAccessibilitySubsystem.h"
#include "Engine/UI/Input/UIClipboardSubsystem.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/Widget.h"

namespace sw
{
    UIPlatformBinding::UIPlatformBinding()
        : _quitCommandRegistration{}
    {
    }

    void UIPlatformBinding::installClipboard()
    {
        if ( engine::EngineScopeUtil::findSubsystem<UISubsystem>() == nullptr )
            return;
        if ( PlatformClipboard::isAvailable() )
        {
            UIClipboardSubsystem::API api{};
            api._pRead  = &PlatformClipboard::readText;
            api._pWrite = &PlatformClipboard::writeText;
            engine::EngineScopeUtil::getSubsystem<UIClipboardSubsystem>().setAPI( api );
        }
    }

    void UIPlatformBinding::installGameWindow( GenericWindow* pWindow )
    {
        UISubsystem* pUI = engine::EngineScopeUtil::findSubsystem<UISubsystem>();
        if ( pUI == nullptr )
            return;
        // 스크린 리더: 창의 접근성 요청(Windows `WM_GETOBJECT`)에 런타임 UI 로 답한다. 이 플랫폼에 연결이 없으면 nullptr 이고 UI 는 그대로 동작한다.
        if ( pWindow != nullptr )
            engine::EngineScopeUtil::getSubsystem<UIAccessibilitySubsystem>().setBridge( UIAccessibilityBridgeFactory::createForWindow( *pUI, *pWindow ) );
        _quitCommandRegistration = engine::EngineScopeUtil::getSubsystem<UIGlobalCommandRegistrySubsystem>().registerCommand( hashed_string( UIGlobalCommandRegistrySubsystem::kQuitGame ), SW_DELEGATE_METHOD( UICommandDelegate, &UIPlatformBinding::onQuitGameCommand, this ) );
    }

    void UIPlatformBinding::remove()
    {
        UISubsystem* pUI = engine::EngineScopeUtil::findSubsystem<UISubsystem>();
        if ( pUI == nullptr )
            return;
        engine::EngineScopeUtil::getSubsystem<UIClipboardSubsystem>().setAPI( UIClipboardSubsystem::API{} );
        engine::EngineScopeUtil::getSubsystem<UIAccessibilitySubsystem>().setBridge( nullptr ); // 창이 사라지기 전에 창의 접근성 훅을 푼다
        _quitCommandRegistration.reset();
    }

    void UIPlatformBinding::onQuitGameCommand( [[maybe_unused]] const hashed_string& command, [[maybe_unused]] Widget& source )
    {
        SW_LOG_INFO_ID( "App.QuitRequested", "Quit requested from the pause menu" );
        // 엔진 루프를 쥐지 않고 종료 요청 서비스로 낸다 — 엔진 루프는 `Engine::isQuitRequested` 로 이 요청을 본다.
        engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>().request( ProcessExitCode::Passed );
    }
} // namespace sw
