#include "pch.h"

#include "Engine/Gameplay/UserSettings/UserSettingsHost.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"

namespace sw
{
    UserSettingsHost::UserSettingsHost()
        : _pEngineRenderer{ nullptr }
        , _pWindow{ nullptr }
        , _bInitialized{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    void UserSettingsHost::initialize( IEngineRenderer* pEngineRenderer, GenericWindow* pWindow )
    {
        _pEngineRenderer = pEngineRenderer;
        _pWindow         = pWindow;
        _bInitialized    = SW_TRUE;
    }

    void UserSettingsHost::shutdown()
    {
        _pEngineRenderer = nullptr;
        _pWindow         = nullptr;
        _bInitialized    = SW_FALSE;
    }

    void UserSettingsHost::update( RealSeconds deltaTime )
    {
        if ( _bInitialized == SW_FALSE || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return;
        UserSettingsSubsystem& settings = engine::EngineScopeUtil::getSubsystem<UserSettingsSubsystem>();
        settings.update( deltaTime );
        DisplaySettingsRequest request;
        if ( settings.consumeDisplayRequest( request ) )
            applyDisplayRequest( request );
    }

    void UserSettingsHost::applyDisplayRequest( const DisplaySettingsRequest& request )
    {
        RHI* pRHI = _pEngineRenderer != nullptr ? _pEngineRenderer->findRHI() : nullptr;
        if ( pRHI == nullptr || pRHI->hasDevice() == false )
            return;

        // 렌더 스레드가 지난 프레임을 그리는 중일 수 있다 — 스왑체인 · present 값을 바꾸기 전에 비운다(Engine::onMainWindowResize 와 같은 규칙).
        _pEngineRenderer->waitRenderThreadIdle( RHIWaitIdleReason::Resize );

        if ( pRHI->getDevice().isVSyncEnabled() != request._bVSync )
        {
            pRHI->setVSync( request._bVSync ); // 서 있는 장치와 다음에 세울 장치(백엔드 교체)에 함께 간다
            SW_LOG_INFO_ID( "UserSettingsHost.VSync", "VSync %#", request._bVSync ? "on" : "off" );
        }

        // 창 크기가 바뀌면 창이 대기 크기를 적고, 다음 프레임 시작의 `GenericWindow::applyPendingResize` 에서 Engine::onMainWindowResize 가 스왑체인을 맞춘다.
        if ( _pWindow != nullptr )
        {
            const bool bSameMode = _pWindow->getDisplayMode() == request._mode;
            const bool bSameSize = _pWindow->getWidth() == request._width && _pWindow->getHeight() == request._height;
            const bool bNoChange = bSameMode && ( bSameSize || request._mode != WindowDisplayMode::Windowed );
            if ( bNoChange == false && _pWindow->setDisplayMode( request._mode, request._width, request._height ) == false )
                SW_LOG_WARNING_ID( "UserSettingsHost.PlatformCannotChangeWindow", "This platform cannot change the window mode" );
        }
    }
} // namespace sw
