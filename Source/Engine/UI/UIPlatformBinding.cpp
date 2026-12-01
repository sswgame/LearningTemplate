#include "pch.h"

#include "Engine/UI/UIPlatformBinding.h"

#include "Core/Log/Logger.h"

#include "Engine/Foundation/EngineSubsystemHost.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Foundation/QuitRequestSubsystem.h"
#include "Engine/UI/Accessibility/IUIAccessibilityBridge.h"
#include "Engine/UI/Accessibility/UIAccessibilitySubsystem.h"
#include "Engine/UI/Input/UIClipboardSubsystem.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/Window/GenericWindow.h"
#include "Engine/Window/PlatformClipboard.h"

namespace sw
{
    UIPlatformBinding::UIPlatformBinding()
        : _quitCommandRegistration{}
    {
    }

    void UIPlatformBinding::install( GenericWindow* pWindow, HostKind hostKind )
    {
        UISubsystem* pUI = engine::findSubsystem<UISubsystem>();
        if ( pUI == nullptr )
            return;
        if ( PlatformClipboard::isAvailable() )
        {
            UIClipboardAPI api{};
            api._pRead  = &PlatformClipboard::readText;
            api._pWrite = &PlatformClipboard::writeText;
            engine::getSubsystem<UIClipboardSubsystem>().setAPI( api );
        }
        if ( hostKind == HostKind::Editor )
            return; // 에디터는 창을 ImGui 가 쓴다 — 게임 UI 만 스크린 리더에 내보이지 않는다
        // 스크린 리더: 창의 접근성 요청(Windows `WM_GETOBJECT`)에 런타임 UI 로 답한다. 이 플랫폼에 연결이 없으면 nullptr 이고 UI 는 그대로 동작한다.
        if ( pWindow != nullptr )
            engine::getSubsystem<UIAccessibilitySubsystem>().setBridge( UIAccessibilityBridgeFactory::createForWindow( *pUI, *pWindow ) );
        _quitCommandRegistration = engine::getSubsystem<UIGlobalCommandRegistrySubsystem>().registerCommand( hashed_string( UIGlobalCommandRegistrySubsystem::kQuitGame ), SW_DELEGATE_METHOD( UICommandDelegate, &UIPlatformBinding::onQuitGameCommand, this ) );
    }

    void UIPlatformBinding::remove()
    {
        UISubsystem* pUI = engine::findSubsystem<UISubsystem>();
        if ( pUI == nullptr )
            return;
        engine::getSubsystem<UIClipboardSubsystem>().setAPI( UIClipboardAPI{} );
        engine::getSubsystem<UIAccessibilitySubsystem>().setBridge( nullptr ); // 창이 사라지기 전에 창의 접근성 훅을 푼다
        _quitCommandRegistration.reset();
    }

    void UIPlatformBinding::onQuitGameCommand( [[maybe_unused]] const hashed_string& command, [[maybe_unused]] Widget& source )
    {
        SW_LOG_INFO_ID( "App.QuitRequested", "Quit requested from the pause menu" );
        // 엔진 루프를 쥐지 않고 종료 요청 서비스로 낸다 — `Engine::requestQuit` 도 같은 서비스로 간다.
        engine::getSubsystem<QuitRequestSubsystem>().request( ProcessExitCode::Passed );
    }
} // namespace sw
