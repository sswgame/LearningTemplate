/**
 * @file Win32Window.h
 * @brief Windows 전용(Win32 API 기반) GenericWindow 구현입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Platform/Window/GenericWindow.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Engine/Base/EnginePlatformHeaders.h"
#else
using HWND    = void*;
using UINT    = uint32;
using WPARAM  = uint64;
using LPARAM  = int64;
using LRESULT = int64;
    #define CALLBACK
#endif

namespace sw::constant::window
{
    /** @brief 실행 파일 리소스의 앱 아이콘 id 입니다(`Source/Host/App/Windows/App.rc`). 리소스가 없는 실행 파일(테스트)은 Windows 기본 아이콘입니다. */
    inline constexpr uint16 kAppIconAssetID = 1;
} // namespace sw::constant::window

namespace sw
{
    /**
     * @class Win32Window
     * @brief Win32 HWND 창과 메시지 펌프입니다.
     */
    class Win32Window : public GenericWindow
    {
    public:
        /** @brief HWND 없이 시작합니다. */
        Win32Window();
        /** @brief HWND를 파괴합니다. */
        ~Win32Window() override;

        /** @brief Win32 창을 만듭니다. 화면에 띄우는 것은 showWindow() 입니다. */
        [[nodiscard]] bool initializeWindow( const utf8* pTitle, uint32 width, uint32 height ) override;

        /** @brief 만든 창(HWND)을 파괴합니다. */
        void destroy() override;

        /** @brief Windows 메시지 큐(PeekMessage)를 처리하고, 전경 창이 이 프로세스의 것인지 물어 포커스 상태를 맞춥니다(`syncPlatformFocus`). */
        bool processMessages() override;
        /** @brief `MsgWaitForMultipleObjects` 로 메시지가 올 때까지 잡니다. */
        void waitForMessages( uint32 timeoutMilliseconds ) override;
        /** @brief 핸들은 HWND 입니다. */
        NativeSurfaceKind getSurfaceKind() const override { return NativeSurfaceKind::Win32; }

        /** @brief 창이 지금 보이는지 반환합니다. */
        bool isVisible() const override;

        /** @brief 창 스타일(WS_OVERLAPPEDWINDOW, WS_POPUP)과 위치, 크기를 바꿉니다. 크기는 이 호출 안의 WM_SIZE 가 적고 다음 프레임 시작에 적용된다. */
        bool               setDisplayMode( WindowDisplayMode mode, uint32 width, uint32 height ) override;
        [[nodiscard]] bool canMinimize() const override { return true; }
        bool               setMinimized( bool bMinimized ) override;
        /** @brief 포커스 상태를 적고 `WM_SETFOCUS` · `WM_KILLFOCUS` 를 자기 창에 `SendMessageW` 로 보냅니다. 처리기는 이 호출 안에서 돈다. */
        [[nodiscard]] bool sendFocusEvent( bool bFocused ) override;
        /** @brief `GetWindowRect` 와 화면 좌표의 클라이언트 사각형(`GetClientRect` + `ClientToScreen`) 차이입니다. 숨은 창에도 맞는 값이다. */
        [[nodiscard]] bool tryGetFrameExtents( WindowFrameExtents& outExtents ) const override;
        [[nodiscard]] bool canPlaceWindow() const override { return true; }
        /** @brief `SetWindowPos`(크기 · Z 순서는 그대로)입니다. */
        [[nodiscard]] bool setFramePosition( int32 x, int32 y ) override;

        /** @brief `GetDpiForWindow` / 96 입니다(프로세스가 PerMonitorV2 이며 `WindowsProcess.manifest` 에서 정합니다). 창이 없으면 1 입니다. */
        float32 getContentScale() const override;
        /** @brief `EnumDisplayMonitors` · `GetMonitorInfoW` · `GetDpiForMonitor` · `EnumDisplaySettingsW` 로 읽습니다. */
        [[nodiscard]] bool tryGetMonitors( vector<WindowMonitor>& outListMonitor ) const override;
        /** @brief 데스크톱 창은 가려지는 가장자리가 없다. */
        float4 getSafeAreaInsets() const override { return float4{}; }
        /** @brief 청하지 않는다 — Windows 는 다른 창이 닫히면 OS 가 초점을 돌려주고, 쓰고 있는 사람의 전경을 뺏지 않는다. */
        [[nodiscard]] bool requestInputFocus() override { return false; }
        /** @brief 창이 하지 않는다 — 커서 모양 · 숨기기 · 포인터 묶기는 Win32 입력 관리자가 OS(`SetCursor` · `ShowCursor` · `ClipCursor`)를 직접 부른다. */
        [[nodiscard]] bool supportsCursorShape() const override { return false; }
        [[nodiscard]] bool setCursorShape( CursorShape /*shape*/ ) override
        {
            return false;
        }
        [[nodiscard]] bool setCursorVisible( bool /*bVisible*/ ) override
        {
            return false;
        }
        /**
         * @brief 놓은 순간만 받는다(`WM_DROPFILES` — `DragAcceptFiles`). 끄는 동안의 들어옴 · 위치는 OLE `IDropTarget` 이 필요한데 그것은 STA 를 요구하고,
         *        메인 스레드는 오디오가 MTA 로 COM 을 연다(`XAudio2AudioBackend`) — 두 모델을 한 스레드에 섞을 수 없다.
         */
        [[nodiscard]] WindowFileDropSupport getFileDropSupport() const override { return WindowFileDropSupport::DropOnly; }
        [[nodiscard]] bool                  supportsPointerLock() const override { return false; }
        [[nodiscard]] bool                  setPointerLock( WindowPointerLock lock ) override { return lock == WindowPointerLock::Released; }
        /** @brief 창이 잇지 않는다 — Windows 클립보드는 `PlatformClipboard`(Win32Clipboard.cpp)가 창 없이 연다. */
        [[nodiscard]] bool supportsClipboard() const override { return false; }
        [[nodiscard]] bool readClipboardText( string& outText ) override
        {
            outText.clear();
            return false;
        }
        [[nodiscard]] bool writeClipboardText( string_view /*text*/ ) override
        {
            return false;
        }

    protected:
        /** @brief 네이티브 창 핸들(HWND)을 반환합니다. 바깥은 `GenericWindow::tryGetWin32Handle` 로만 읽는다(기반의 보호 구역을 다시 열지 않는다). */
        void* getNativeHandle() const override { return _hWnd; }

        /** @brief `GetWindowRect` 로 지금 위치를 읽습니다. 위치가 없으면 `CreateWindowExW` 에 `CW_USEDEFAULT` 를 넘긴다. */
        [[nodiscard]] optional<int2> tryReadFramePosition() const override;
        /** @brief `SetWindowTextW` 로 제목 줄을 바꿉니다. */
        void applyTitle() override;
        /** @brief `ImmAssociateContextEx` 로 이 창의 입력기를 켜거나 끕니다. 조합 · 확정 글은 Win32 메시지(`WM_IME_COMPOSITION` · `WM_CHAR`)로 와서 입력 관리자가 읽는다. */
        void applyTextInputWanted( bool bWanted ) override;
        /** @brief `ImmSetCompositionWindow` · `ImmSetCandidateWindow` 로 조합 · 후보 창을 글 커서에 놓습니다. */
        void applyTextInputArea( const WindowTextInputArea& area ) override;
        /** @brief 켤 것이 없다 — 데스크톱의 자이로는 패드의 것이고 패드 길(XInput · HID)이 읽는다. */
        void applyMotionSensorWanted( bool /*bWanted*/ ) override {}

        /** @brief 창을 화면에 띄우거나 숨깁니다. */
        void applyWindowVisibility( bool bShow ) override;

    private:
        static LRESULT CALLBACK wndProc( HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam );
        /** @brief `WM_DROPFILES` 의 셸 핸들(`HDROP`)에서 경로 · 놓은 자리를 읽어 처리기에 넘기고 핸들을 놓습니다(`DragFinish`). 헤더가 `shellapi.h` 를 끌지 않게 `void*` 로 받는다. */
        void dispatchDroppedFiles( void* pDropHandle );
        /** @brief `WM_SIZE` 를 처리합니다. 최소화(0x0)는 창 크기로 기억하지 않고, 그 밖은 크기만 적습니다(`notifyResized` — 콜백은 프레임 시작). */
        void onSizeMessage( WPARAM wParam, LPARAM lParam );
        /**
         * @brief `WM_SIZE` 로 최소화 상태를, 모니터 메시지로 모니터 세대를 적습니다. 포커스는 메시지로 적지 않는다(`processMessages` 가 전경 창을 묻는다).
         * @details 외부 처리기(ImGui)보다 먼저 부른다 — 처리기가 메시지를 먹어도 상태는 놓치지 않는다.
         */
        void trackActivityMessage( UINT message, WPARAM wParam );
        /** @brief `WM_GETMINMAXINFO` 의 최소 추적 크기를 `setMinimumClientSize` 로 채웁니다. 창 모드가 아니거나 하한이 없으면 false 입니다(기본 처리로 간다). */
        bool fillMinimumTrackSize( LPARAM lParam ) const;

    private:
        HWND                    _hWnd;
        HMONITOR                _hMonitor; ///< 창이 놓인 모니터(`WM_MOVE`) — 바뀌면 모니터 세대를 올린다
        [[maybe_unused]] uint8  _reservedWin32;
        [[maybe_unused]] uint16 _padding;
    };
} // namespace sw
