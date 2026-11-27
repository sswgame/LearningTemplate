#include "pch.h"

#include "Engine/UserSettings/UserSettingsHost.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Presentation/IEngineRenderDriver.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Window/GenericWindow.h"

namespace sw
{
    UserSettingsHost::UserSettingsHost()
        : _pRenderDriver{ nullptr }
        , _pWindow{ nullptr }
        , _bInitialized{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    void UserSettingsHost::initialize( IEngineRenderDriver* pRenderDriver, GenericWindow* pWindow )
    {
        _pRenderDriver = pRenderDriver;
        _pWindow       = pWindow;
        _bInitialized  = SW_TRUE;
    }

    void UserSettingsHost::shutdown()
    {
        _pRenderDriver = nullptr;
        _pWindow       = nullptr;
        _bInitialized  = SW_FALSE;
    }

    void UserSettingsHost::update( float32 deltaSeconds )
    {
        if ( _bInitialized == SW_FALSE || engine::areEngineSubsystemsBound() == false )
            return;
        UserSettingsSubsystem& settings = engine::getSubsystem<UserSettingsSubsystem>();
        settings.update( deltaSeconds );
        DisplaySettingsRequest request;
        if ( settings.consumeDisplayRequest( request ) )
            applyDisplayRequest( request );
    }

    void UserSettingsHost::applyDisplayRequest( const DisplaySettingsRequest& request )
    {
        RHI* pRHI = _pRenderDriver != nullptr ? _pRenderDriver->findRHI() : nullptr;
        if ( pRHI == nullptr || pRHI->hasDevice() == false )
            return;

        // 렌더 스레드가 지난 프레임을 그리는 중일 수 있다 — 스왑체인 · present 값을 바꾸기 전에 비운다(Engine::onMainWindowResize 와 같은 규칙).
        _pRenderDriver->waitRenderThreadIdle( RHIWaitIdleReason::Resize );

        IRHIDevice& device = pRHI->getDevice();
        if ( device.isVSyncEnabled() != request._bVSync )
        {
            device.setVSync( request._bVSync );
            // 백엔드를 바꿔 디바이스를 다시 만들 때도 같은 값이어야 한다.
            pRHI->setPreferredVSync( request._bVSync );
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
