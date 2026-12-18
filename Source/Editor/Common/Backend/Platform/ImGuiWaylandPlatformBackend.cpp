#include "pch.h"

#include "Editor/Common/Backend/IImGuiPlatformBackend.h"

#if defined( SW_PLATFORM_LINUX )
    #include "Core/Container/map.h"

    #include "Editor/Common/Backend/ImGuiCursorShape.h"
    #include "Editor/Common/Backend/ImGuiKeyForward.h"
    #include "Editor/Common/Backend/Platform/ImGuiLinuxPlatformBackendBase.h"

    #include "Engine/InputCore/InputKeyTable.h"
    #include "Engine/Window/CursorShape.h"
    #include "Engine/Window/GenericWindow.h"
    #include "Engine/Window/Linux/Wayland/WaylandInputEvent.h"
    #include "Engine/Window/NativeWindowEvent.h"

    #include <imgui.h>
    #include <cfloat>

namespace sw::editor
{
    namespace
    {
        /** @brief Wayland 입력 값 · 번호를 ImGui 로 옮기는 표입니다(이 파일은 Wayland 헤더 없이 짓는다 — 번호만 상수로 둔다). keysym 은 X11 KeySym 과 번호가 같아 키 표는 `InputKeyTable` 하나를 쓴다. */
        struct ImGuiWaylandInternal
        {
            // 리눅스 입력 이벤트 버튼 번호(`linux/input-event-codes.h` 의 BTN_*, WaylandInputEvent::_button).
            static constexpr uint32 kButtonLeft        = 0x110;
            static constexpr uint32 kButtonRight       = 0x111;
            static constexpr uint32 kButtonMiddle      = 0x112;
            static constexpr uint32 kButtonSide        = 0x113; ///< 뒤로
            static constexpr uint32 kButtonExtra       = 0x114; ///< 앞으로
            static constexpr int32  kImGuiMouseBack    = 3;     // ImGuiKey_MouseX1
            static constexpr int32  kImGuiMouseForward = 4;     // ImGuiKey_MouseX2

            /** @brief 리눅스 버튼 번호를 ImGui 마우스 버튼 번호로 바꿉니다. 모르는 버튼은 -1 입니다. */
            static int32 mapButton( uint32 button )
            {
                static const map<uint32, int32> s_mapImGuiMouseButton{
                    {  kButtonLeft,   ImGuiMouseButton_Left},
                    { kButtonRight,  ImGuiMouseButton_Right},
                    {kButtonMiddle, ImGuiMouseButton_Middle},
                    {  kButtonSide,         kImGuiMouseBack},
                    { kButtonExtra,      kImGuiMouseForward},
                };
                const auto iter = s_mapImGuiMouseButton.find( button );
                return iter != s_mapImGuiMouseButton.end() ? iter->second : -1;
            }
        };
    } // namespace

    /**
     * @class ImGuiWaylandPlatformBackend
     * @brief Wayland 창(`WaylandWindow`)용 ImGui 플랫폼 백엔드입니다 — 창 하나만 다룬다.
     * @details Wayland 클라이언트는 창 자리를 정하지 못하고 최상위 창을 나란히 놓을 수도 없다(xdg-shell). 그래서 ImGui 멀티 뷰포트(패널을 OS 창으로 떼어 내기)는 켜지 않는다 —
     *          `PlatformHasViewports` 를 알리지 않으면 ImGui 가 `ViewportsEnable` 을 스스로 끄고 패널은 메인 창 안에서만 도킹한다.
     *          입력은 창이 `NativeWindowEvent::kMessageWayland` 로 넘기는 `WaylandInputEvent` 이고(키 · 포인터 · 휠 · 포커스), 클립보드는 창의 클립보드 능력(`GenericWindow::supportsClipboard`)에,
     *          커서 모양은 창의 커서 모양 능력(`supportsCursorShape`)에 잇는다(`ImGuiLinuxPlatformBackendBase`).
     */
    class ImGuiWaylandPlatformBackend : public ImGuiLinuxPlatformBackendBase
    {
    public:
        /** @brief `ImGuiIO::BackendPlatformName` 에 거는 이름입니다. */
        static constexpr const utf8* kPlatformName = "imgui_impl_wayland";

        ImGuiWaylandPlatformBackend()
            : _heldModifierKeyMask{ 0 }
        {
        }

        bool initialize( GenericWindow* pWindow, RHIBackend backendType ) override
        {
            if ( pWindow == nullptr )
                return false;
            (void)backendType;

            // 이 백엔드는 Wayland 창 전용이다 — 다른 창이면 입력 이벤트가 오지 않으므로 오류로 멈춘다.
            if ( pWindow->getSurfaceKind() != NativeSurfaceKind::Wayland )
            {
                SW_LOG_ERROR_ID( "ImGuiWayland.ImGuiWaylandPlatformBackend", "The ImGui Wayland platform backend needs a Wayland window" );
                return false;
            }
            // 메인 뷰포트의 `PlatformHandle` 은 비워 둔다 — Wayland 의 연결 · 표면은 ImGui 뷰포트로 내보내지 않는다(렌더러는 메인 창의 스왑체인을 쓰고,
            // 활성 백엔드가 X11 이 아니라 `tryGetViewportX11Surface` 는 false 다).
            bindWindow( *pWindow, kPlatformName );
            refreshMonitors();
            return true;
        }

        void shutdown() override { unbindWindow(); }

    protected:
        bool processPlatformEvent( const NativeWindowEvent& event ) override
        {
            if ( event._message != NativeWindowEvent::kMessageWayland || event._lParam == 0 )
                return false;
            const WaylandInputEvent& input = *reinterpret_cast<const WaylandInputEvent*>( event._lParam );
            ImGuiIO&                 io    = ImGui::GetIO();
            switch ( input._kind )
            {
                case WaylandInputKind::PointerMove:
                {
                    io.AddMousePosEvent( static_cast<float32>( input._x ), static_cast<float32>( input._y ) );
                    return io.WantCaptureMouse;
                }
                case WaylandInputKind::PointerDown:
                case WaylandInputKind::PointerUp:
                {
                    const int32 button = ImGuiWaylandInternal::mapButton( input._button );
                    if ( button < 0 )
                        return false;
                    io.AddMouseButtonEvent( button, input._kind == WaylandInputKind::PointerDown );
                    return io.WantCaptureMouse;
                }
                case WaylandInputKind::PointerWheel:
                {
                    io.AddMouseWheelEvent( input._horizontalWheel, input._wheel );
                    return io.WantCaptureMouse;
                }
                case WaylandInputKind::PointerLeave:
                {
                    io.AddMousePosEvent( -FLT_MAX, -FLT_MAX ); // 창 밖 — 호버가 남지 않게 한다
                    return false;
                }
                case WaylandInputKind::FocusGained:
                case WaylandInputKind::FocusLost:
                {
                    _heldModifierKeyMask = 0; // 초점 밖에서 뗀 키는 오지 않는다 - ImGui 도 초점을 잃으면 키를 모두 뗀다
                    io.AddFocusEvent( input._kind == WaylandInputKind::FocusGained );
                    return false;
                }
                case WaylandInputKind::KeyDown:
                case WaylandInputKind::KeyUp:
                {
                    const bool     bIsDown   = input._kind == WaylandInputKind::KeyDown;
                    const Key      engineKey = InputKeyTable::mapX11Key( static_cast<uint64>( input._keySym ), input._keyCode );
                    const ImGuiKey modifier  = ImGuiKeyForward::toImGuiModifier( engineKey );
                    const ImGuiKey key       = ImGuiKeyForward::toImGuiKey( engineKey );
                    if ( modifier != ImGuiKey_None )
                        io.AddKeyEvent( modifier, trackModifierKey( key, bIsDown ) );
                    if ( key != ImGuiKey_None )
                        io.AddKeyEvent( key, bIsDown );
                    return io.WantCaptureKeyboard;
                }
                case WaylandInputKind::PointerEnter:
                case WaylandInputKind::PointerRelative:
                {
                    break; // 들어옴은 이어 오는 움직임이 알리고, 상대 이동은 포인터를 잠근 게임 입력용이다
                }
            }
            return false;
        }

        /**
         * @brief 좌우 수정 키 @p key 의 누름을 기록하고, 같은 수정 키(Ctrl · Shift · Alt · Super)가 한쪽이라도 눌려 있으면 true 를 돌려줍니다.
         * @details wl_keyboard 의 키 사건에는 수정 상태가 없다 - 좌우를 함께 누른 채 하나만 떼도 수정 키가 풀리던 것을 키마다의 누름으로 막는다(X11 은 사건의 state 를 쓴다).
         *          ImGui 는 왼쪽 넷(Ctrl · Shift · Alt · Super) 뒤에 오른쪽 넷을 같은 순서로 둔다 - 짝은 번호의 아래 두 비트가 같다.
         */
        bool trackModifierKey( ImGuiKey key, bool bIsDown )
        {
            static_assert( ImGuiKey_RightCtrl - ImGuiKey_LeftCtrl == ImGuiKey_RightSuper - ImGuiKey_RightCtrl + 1, "ImGui 좌우 수정 키 배치가 바뀌었다" );
            if ( key < ImGuiKey_LeftCtrl || key > ImGuiKey_RightSuper )
                return bIsDown;
            const uint32 bit       = static_cast<uint32>( key - ImGuiKey_LeftCtrl );
            const uint8  mask      = static_cast<uint8>( 1u << bit );
            _heldModifierKeyMask   = bIsDown ? static_cast<uint8>( _heldModifierKeyMask | mask ) : static_cast<uint8>( _heldModifierKeyMask & ~mask );
            const uint32 sideCount = static_cast<uint32>( ImGuiKey_RightCtrl - ImGuiKey_LeftCtrl );
            const uint32 kind      = bit % sideCount;
            const uint32 pairMask  = ( 1u << kind ) | ( 1u << ( kind + sideCount ) );
            return ( _heldModifierKeyMask & pairMask ) != 0;
        }

        /** @brief ImGui 커서를 창의 커서 모양으로 겁니다. 창이 커서 모양을 못 바꾸면 false 입니다. */
        bool applyMouseCursor( int32 cursor ) override
        {
            GenericWindow& window = *getWindow();
            return window.supportsCursorShape() && window.setCursorShape( ImGuiCursorShape::toCursorShape( cursor ) );
        }

        /** @brief 모니터 목록을 창 크기의 하나로 둡니다. Wayland 클라이언트는 출력(모니터)의 전역 자리를 모르고, 멀티 뷰포트를 켜지 않아 창 밖 자리가 필요 없다. */
        void refreshMonitors() override
        {
            const GenericWindow& window     = *getWindow();
            ImGuiPlatformIO&     platformIO = ImGui::GetPlatformIO();
            platformIO.Monitors.resize( 0 );
            ImGuiPlatformMonitor monitor{};
            monitor.MainPos  = ImVec2( 0.0f, 0.0f );
            monitor.MainSize = ImVec2( static_cast<float32>( window.getWidth() ), static_cast<float32>( window.getHeight() ) );
            monitor.WorkPos  = monitor.MainPos;
            monitor.WorkSize = monitor.MainSize;
            monitor.DpiScale = getDPIScale();
            platformIO.Monitors.push_back( monitor );
        }

    private:
        uint8 _heldModifierKeyMask; ///< 누른 좌우 수정 키(`ImGuiKey_LeftCtrl` 부터 8 개 — 왼쪽 넷, 오른쪽 넷)
    };

    unique_ptr<IImGuiPlatformBackend> IImGuiPlatformBackend::createPlatformBackendFor( const GenericWindow& window )
    {
        if ( window.getSurfaceKind() == NativeSurfaceKind::Wayland )
            return make_unique<ImGuiWaylandPlatformBackend>();
        return ImGuiLinuxPlatformBackendBase::createX11();
    }
} // namespace sw::editor
#endif
