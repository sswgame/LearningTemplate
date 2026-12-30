/**
 * @file WindowWatches.cpp
 * @brief 앱 루프 · 주 창의 자동화 감시 값입니다 — `Engine.FramePacingState` · `Engine.FrameRateLimit` · `Window.RenderPausedTicks` · `Window.Minimized`. 주 창 서비스(`MainWindowSubsystem`)에서 읽는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kWindowWatchField{};
        template <>
        constexpr PrivateField<&FramePacer::_state> kWindowWatchField<struct PacingState>{};
        template <>
        constexpr PrivateField<&FramePacer::_frameRateLimit> kWindowWatchField<struct FrameRateLimit>{};
        template <>
        constexpr PrivateField<&GenericWindow::_renderPausedTickCount> kWindowWatchField<struct RenderPausedTickCount>{};

        struct WindowWatchesInternal
        {
            /** @brief 감시 값 `Engine.FramePacingState` — 앱 루프가 이번 프레임에 고른 페이싱 상태 번호입니다. 주 창 서비스가 없으면(헤드리스) 값이 없습니다. */
            [[nodiscard]] static bool tryGetFramePacingState( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
            {
                const MainWindowSubsystem* pWindowHost = engine::EngineScopeUtil::findSubsystem<MainWindowSubsystem>();
                if ( pWindowHost == nullptr )
                    return false;
                outValue.setEnum( kWindowWatchField<PacingState>.read( pWindowHost->getFramePacer() ) );
                return true;
            }

            /** @brief 감시 값 `Engine.FrameRateLimit` — 이번 프레임에 걸린 초당 프레임 상한입니다. 주 창 서비스가 없으면(헤드리스) 값이 없습니다. */
            [[nodiscard]] static bool tryGetFrameRateLimit( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const MainWindowSubsystem* pWindowHost = engine::EngineScopeUtil::findSubsystem<MainWindowSubsystem>();
                if ( pWindowHost == nullptr )
                    return false;
                outValue = static_cast<float64>( kWindowWatchField<FrameRateLimit>.read( pWindowHost->getFramePacer() ) );
                return true;
            }

            /** @brief 주 창이 있으면 @p read 의 값으로 @p outValue 를 채웁니다. 없으면(헤드리스) 값이 없습니다. */
            template <typename TRead>
            [[nodiscard]] static bool readMainWindow( float64& outValue, TRead read )
            {
                const GenericWindow* pWindow = MainWindowSubsystem::findMainWindow();
                if ( pWindow == nullptr )
                    return false;
                outValue = read( *pWindow );
                return true;
            }

            /** @brief 감시 값 `Window.RenderPausedTicks` — 표면을 잃거나 앱이 멈춰 프레임을 돌지 않은 메인 루프 틱의 누적입니다. 주 창이 없으면(헤드리스) 값이 없습니다. */
            [[nodiscard]] static bool tryGetWindowRenderPausedTicks( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readMainWindow( outValue, []( const GenericWindow& window )
                { return static_cast<float64>( kWindowWatchField<RenderPausedTickCount>.read( window ).get() ); } );
            }

            /** @brief 감시 값 `Window.Minimized` — 주 창이 최소화돼 있으면 1 입니다(플랫폼 통보 기준). 주 창이 없으면(헤드리스) 값이 없습니다. */
            [[nodiscard]] static bool tryGetWindowMinimized( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readMainWindow( outValue, []( const GenericWindow& window )
                { return window.isMinimized() ? 1.0 : 0.0; } );
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( engineFramePacingState, "Engine.FramePacingState",
                         "FramePacingState name of the app loop pacing this frame (Background follows gv_backgroundFrameRate, FullSpeed gv_framePacing)",
                         &WindowWatchesInternal::tryGetFramePacingState, DrawnFrame ); // 앱 루프가 고르는 값이라 백엔드와 무관하다
    SW_AUTOMATION_WATCH( engineFrameRateLimit, "Engine.FrameRateLimit", "Frames per second the app loop is held to this frame (0 = not held)", &WindowWatchesInternal::tryGetFrameRateLimit, DrawnFrame );
    SW_AUTOMATION_WATCH( windowRenderPausedTicks, "Window.RenderPausedTicks", "Main loop ticks that ran no frame because the surface was lost or the app was suspended", &WindowWatchesInternal::tryGetWindowRenderPausedTicks, DrawnFrame );
    SW_AUTOMATION_WATCH( windowMinimized, "Window.Minimized", "1 while the main window is minimized (as the platform reported it)", &WindowWatchesInternal::tryGetWindowMinimized, Simulation );
} // namespace sw
