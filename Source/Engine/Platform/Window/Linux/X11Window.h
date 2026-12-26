/**
 * @file X11Window.h
 * @brief Linux X11 네이티브 창입니다.
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/IClock.h"

#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/Linux/X11InputMethod.h"
#include "Engine/Platform/Window/Linux/X11Monitors.h"

namespace sw
{
    /**
     * @struct X11ClipboardIncrTransfer
     * @brief 큰 글을 INCR(ICCCM 2.7.2)로 붙여넣는 프로그램에 조각으로 보내는 중인 한 건입니다.
     * @details 글은 건마다 복사해 든다 — 보내는 도중에 새로 복사해도 이 건은 처음 글을 끝까지 보낸다. 상대가 사라지면 `_deadline` 이 건을 치운다.
     */
    struct X11ClipboardIncrTransfer
    {

        uint64   _requestor;     ///< 붙여넣는 프로그램의 창
        uint64   _property;      ///< 조각을 적는 그 창의 속성
        string   _text;          ///< 보낼 글(UTF-8)
        size_t   _offset;        ///< 다음에 보낼 바이트 자리
        Deadline _deadline;      ///< 상대가 이 시각까지 다음 조각을 청하지 않으면 건을 버린다
        uint8    _bFinished : 1; ///< 길이 0 조각(끝 신호)을 적었다. 상대가 그것을 지우면 건이 끝난다
        X11ClipboardIncrTransfer( uint64 requestor, uint64 property, string text, Deadline deadline )
            : _requestor{ requestor }
            , _property{ property }
            , _text{ std::move( text ) }
            , _offset{ 0 }
            , _deadline{ deadline }
            , _bFinished{ SW_FALSE }
        {
        }
    };

    /** @struct X11SelectionKey @brief 선택 변환 한 건의 원자 셋(선택 · 형식 · 속성)입니다. 클립보드 읽기가 받은 `SelectionNotify` 가 자기 요청의 답인지 가린다. */
    struct X11SelectionKey
    {
        uint64 _selection{ 0 };
        uint64 _target{ 0 };
        uint64 _property{ 0 }; ///< 0 이면 주인이 변환을 거절했다(ICCCM 2.2)

        /**
         * @brief 이 답이 @p request 의 답이면 true 입니다. 선택 · 형식이 같고 속성은 요청과 같거나 0(거절)이어야 한다.
         * @details 같은 창에 끌어 놓기(`XdndSelection`)나 다른 선택의 답이 먼저 와 있을 수 있다. 그것을 클립보드 답으로 읽으면 엉뚱한 속성을 읽는다.
         */
        [[nodiscard]] bool isAnswerTo( const X11SelectionKey& request ) const
        {
            return _selection == request._selection && _target == request._target && ( _property == request._property || _property == 0 );
        }
    };

    /// @brief X11 네이티브 창입니다.
    class X11Window : public GenericWindow
    {
    public:
        /** @brief Display/Window 없이 시작합니다. */
        X11Window();
        /** @brief X11 창을 파괴합니다. */
        virtual ~X11Window() override;

        /**
         * @brief @p pWindow 가 X11 창이면 `X11Window*`, 아니면(nullptr · Wayland · Win32) nullptr 입니다.
         * @details 엔진은 RTTI 를 끄므로 종류(`getSurfaceKind`) 확인과 캐스트를 이 함수 한 곳에 둔다 — 다른 창 시스템의 창을 `X11Window*` 로 읽는 `static_cast` 를 바깥에 두지 않는다.
         */
        static X11Window* tryCast( GenericWindow* pWindow ) { return pWindow != nullptr && pWindow->getSurfaceKind() == NativeSurfaceKind::X11 ? static_cast<X11Window*>( pWindow ) : nullptr; }

        /**
         * @brief Xlib 스레드 초기화(`XInitThreads`)를 합니다. 이미 했으면 그대로 성공이다. 실패하면 오류를 남기고 false 입니다. 기동 스레드에서만 부른다.
         * @details 스플래시 스레드 · 렌더 스레드가 주 스레드와 함께 Xlib 을 부르므로 첫 Xlib 호출 전에 해야 한다. X 를 여는 곳(주 창 · 스플래시)이 모두 맨 앞에서 부른다.
         *          출처: https://xorg.freedesktop.org/archive/current/doc/man/man3/XInitThreads.3.xhtml ("must be the first Xlib function a multi-threaded program calls")
         */
        [[nodiscard]] static bool initializeXlibThreads();
        /** @brief X11 창을 만듭니다. 화면에 띄우는 것은 showWindow() 입니다. */
        [[nodiscard]] bool initializeWindow( const utf8* pTitle, uint32 width, uint32 height ) override;
        /** @brief X11 창을 파괴합니다. */
        void destroy() override;
        /** @brief X11 이벤트를 처리합니다. 종료 요청이 있으면 false 를 반환합니다. */
        bool processMessages( const ScopedMemoryTag& memoryScope ) override;
        /** @brief 큐가 비었으면 서버 연결 소켓을 `poll` 로 기다립니다. */
        void waitForMessages( const ScopedMemoryTag& memoryScope, uint32 timeoutMilliseconds ) override;
        /** @brief 핸들은 X11 Window, 디스플레이는 Display* 입니다. */
        NativeSurfaceKind getSurfaceKind() const override { return NativeSurfaceKind::X11; }

        /** @brief 창이 보이면 입력 초점을 요청합니다(`GenericWindow::requestInputFocus` · 창이 뜰 때). 창이 없거나 보이지 않으면 청하지 않고 false 입니다(BadMatch 로 프로세스가 끝난다). */
        [[nodiscard]] bool requestInputFocus() override;
        /** @brief X11 창이 지금 화면에 보이는지(창 관리자가 매핑했는지) 반환합니다. */
        bool isVisible() const override;
        /**
         * @brief 데스크톱이 알리는 `Xft.dpi` 리소스 / 96 입니다(GNOME · KDE · xrdb). 없으면 1.
         * @details XWayland 에서도 같은 길이다(컴포지터가 배율을 이 리소스에 적는다). 리소스는 연결을 연 때의 값(`XResourceManagerString` 은 `XOpenDisplay` 가 읽어 둔 것)이라
         *          실행 중 배율을 바꾸면 따라가지 않는다 — 서버에 묻는 길은 왕복이고 `Engine::updateRuntimeUI` 가 프레임마다 부르므로 그대로 둔다.
         *          모니터마다 다른 배율은 두지 않는다. RandR 의 물리 크기(mm)로 재면 EDID 가 없거나 틀린 모니터(프로젝터 · KVM · Xvfb 의 1.04)에서 글자가 튀고, 데스크톱의 나머지 프로그램과도 어긋난다.
         *          GTK(`Gdk/WindowScalingFactor`) · GLFW(`glfwGetMonitorContentScale`)도 X11 에서는 모든 모니터에 같은 값을 준다. Qt 는 물리 DPI 를 옵션(`QT_USE_PHYSICAL_DPI`)으로만 쓴다(기억에 의존한 비교다).
         *          X 서버에 모니터별 배율을 알리는 표준이 없어서이고, 실제로 모니터별 배율이 있는 곳은 Wayland 다(`wl_output.scale`).
         */
        float32 getContentScale() const override;
        /** @brief RandR 의 모니터와 `_NET_WORKAREA` 를 읽습니다(`X11Monitors`). 창이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetMonitors( vector<WindowMonitor>& outListMonitor ) const override;
        /** @brief 데스크톱 창은 가려지는 가장자리가 없다. */
        float4 getSafeAreaInsets() const override { return float4{}; }
        /** @brief 창이 묶지 않는다 — X11 포인터 묶기(`XGrabPointer`)는 입력 관리자가 `tryGetX11Surface` 로 직접 한다. 풀기는 할 일이 없어 늘 된다. */
        [[nodiscard]] bool supportsPointerLock() const override { return false; }
        [[nodiscard]] bool setPointerLock( WindowPointerLock lock ) override { return lock == WindowPointerLock::Released; }

        /** @brief EWMH `_NET_WM_STATE_FULLSCREEN` 을 켜고 끄고, 창 모드면 `XResizeWindow` 로 크기를 바꿉니다. 크기 통보는 다음 ConfigureNotify 입니다. */
        bool               setDisplayMode( WindowDisplayMode mode, uint32 width, uint32 height ) override;
        [[nodiscard]] bool canMinimize() const override;
        bool               setMinimized( bool bMinimized ) override;
        /** @brief 자기 창에 `FocusIn` · `FocusOut` 을 `XSendEvent` 로 보냅니다. 돌아올 때 이벤트는 큐에 있고 다음 `processMessages` 가 처리합니다. */
        [[nodiscard]] bool sendFocusEvent( bool bFocused ) override;
        /**
         * @brief 창 관리자가 적는 `_NET_FRAME_EXTENTS`(EWMH)입니다. 아직 없으면(띄우기 전) `_NET_REQUEST_FRAME_EXTENTS` 로 청하고 그 속성의 `PropertyNotify` 를 잠깐 기다린다(GLFW 와 같은 길).
         * @details EWMH 창 관리자가 없으면(`_NET_SUPPORTING_WM_CHECK` 없음, Xvfb 등) 틀이 없어 두께 0 으로 true 다. 청하는 길(`_NET_REQUEST_FRAME_EXTENTS`)을 내놓지 않는 창 관리자도
         *          두께 0 으로 true 다(칸 배치에만 쓰는 값이다). 창이 아직 없을 때만 false 다.
         */
        [[nodiscard]] bool tryGetFrameExtents( WindowFrameExtents& outExtents ) const override;
        [[nodiscard]] bool canPlaceWindow() const override { return true; }
        /** @brief `XMoveWindow` 이고, 띄우기 전이면 창 관리자가 그 자리를 따르도록 `WM_NORMAL_HINTS` 에 USPosition 을 켠다. */
        [[nodiscard]] bool setFramePosition( int32 x, int32 y ) override;

#if defined( SW_PLATFORM_LINUX )
        /**
         * @brief 이 창을 CLIPBOARD 선택의 주인으로 두고 @p text 를 들고 있습니다. 다른 프로그램의 요청(`SelectionRequest`)은 `processMessages` 가 답합니다.
         * @return 주인이 되지 못하면(창이 없거나 서버가 거절) false 입니다.
         */
        [[nodiscard]] bool writeClipboardText( string_view text ) override;
        /** @brief X11 창은 항상 CLIPBOARD 선택을 잇는다. */
        [[nodiscard]] bool supportsClipboard() const override { return true; }
        /**
         * @brief CLIPBOARD 선택의 글(UTF8_STRING)을 읽습니다. 주인이 이 창이면 들고 있는 글이고, 아니면 주인에게 변환을 청해 짧게 기다립니다. 큰 글은 INCR 조각으로 받습니다.
         * @return 주인이 없거나, UTF-8 글을 주지 않거나, 시간 안에 답하지 않으면 false 입니다.
         */
        [[nodiscard]] bool readClipboardText( string& outText ) override;

        // ---- 창이 소유하는 입력 자원(커서 · 입력기). 모두 이 창의 Display 리소스라 `destroy` 가 창과 함께 내린다 ----
        /** @brief X11 창은 글꼴 커서(`XC_*`)로 모양을 바꾼다. */
        [[nodiscard]] bool supportsCursorShape() const override { return true; }
        /** @brief 모양의 글꼴 커서를 처음 쓸 때 만들어 두고 창에 겁니다. */
        [[nodiscard]] bool setCursorShape( CursorShape shape ) override;
        /** @brief 숨기면 1x1 투명 커서를 겁니다(처음 쓸 때 만든다). 보이면 창 커서를 풀어 부모 창의 커서로 돌린다. */
        [[nodiscard]] bool setCursorVisible( bool bVisible ) override;
        /** @brief XDND(판 5)로 들어옴 · 위치 · 나감 · 놓기를 받는다(`XdndAware` — `initializeWindow`). 경로는 놓은 뒤 `text/uri-list` 선택 변환으로 받는다. */
        [[nodiscard]] WindowFileDropSupport getFileDropSupport() const override { return WindowFileDropSupport::Hover; }
#else
        [[nodiscard]] WindowFileDropSupport getFileDropSupport() const override { return WindowFileDropSupport::None; }
#endif

    protected:
        // 핸들 읽기는 기반의 보호 구역이다 — 바깥은 `GenericWindow::tryGetX11Surface` 로만 읽는다(여기서 다시 public 으로 열지 않는다).
#if defined( SW_PLATFORM_LINUX )
        /** @brief X11 창 핸들을 반환합니다. */
        void* getNativeHandle() const override { return reinterpret_cast<void*>( _x11Window ); }
        /** @brief X11 디스플레이 연결 핸들을 반환합니다. */
        void* findNativeDisplay() const override { return _pX11Display; }
#else
        void* getNativeHandle() const override { return nullptr; }
#endif

        /** @brief `XGetWindowAttributes` 로 지금 위치를 읽습니다. */
        [[nodiscard]] optional<int2> tryReadFramePosition() const override;
        /** @brief `WM_NORMAL_HINTS` 의 최소 크기(PMinSize)를 창 관리자에게 알립니다. */
        void applyMinimumClientSize() override;
        /** @brief `XStoreName` 과 `_NET_WM_NAME`(UTF8_STRING)에 제목을 적습니다. */
        void applyTitle() override;
        /** @brief 입력기(XIM) 문맥에 포커스를 주거나 뺍니다(`X11InputMethod::setWanted`). */
        void applyTextInputWanted( bool bWanted ) override;
        /** @brief `XNSpotLocation` 을 적습니다. */
        void applyTextInputArea( const WindowTextInputArea& area ) override;
        /** @brief 켤 것이 없다 — 데스크톱의 자이로는 패드의 것이고 패드 길(HID)이 읽는다. */
        void applyMotionSensorWanted( bool /*bWanted*/ ) override {}

        /** @brief X11 창을 화면에 띄우거나 숨깁니다. */
        void applyWindowVisibility( bool bShow ) override;

    private:
#if defined( SW_PLATFORM_LINUX )
        /** @brief 선택 이벤트(`SelectionRequest` · `SelectionClear`)면 처리하고 true 입니다. @p pEvent 는 `XEvent*` 입니다. */
        bool handleSelectionEvent( const void* pEvent );
        /** @brief 진행 중인 INCR 보내기가 기다리던 `PropertyNotify`(상대가 조각을 지움)면 다음 조각을 적고 true 입니다. @p pEvent 는 `XEvent*` 입니다. */
        bool handleIncrPropertyEvent( const void* pEvent );
        /**
         * @brief 들고 있는 글을 큰 글로 보내기로 하고 @p property 에 INCR 표지를 적습니다. 건은 `_listClipboardIncr` 에 들어간다. 첫 조각은 상대가 표지를 지울 때 간다.
         * @return 건마다 글을 복사해 들므로 진행 중인 건이 `kClipboardIncrMaxTransfers` 개면 받지 않고 false 입니다(요청은 거절로 답한다).
         */
        [[nodiscard]] bool beginClipboardIncr( uint64 requestor, uint64 property );
        /** @brief 기한이 지난(상대가 사라진) INCR 건을 버립니다. */
        void expireClipboardIncr();
        /** @brief 커서 · 입력 문맥 · 입력기를 내립니다. Display 를 닫기 전에 `destroy` 가 부른다. */
        void releaseInputResources();
        /** @brief 입력기가 낸 글을 처리기로 넘깁니다. */
        void onInputMethodText( WindowTextInputKind kind, string_view text ) { dispatchTextInput( kind, text ); }
        /**
         * @brief XDND 사건(`XdndEnter` · `XdndPosition` · `XdndLeave` · `XdndDrop` 클라이언트 메시지와 `XdndSelection` 의 `SelectionNotify`)이면 처리하고 true 입니다. @p pEvent 는 `XEvent*` 입니다.
         * @details 위치마다 `XdndStatus` 로 답하고(`text/uri-list` 를 내놓는 끌기만 받는다), 놓기는 선택을 이 창 속성으로 변환해 받은 뒤 `XdndFinished` 로 끝낸다(freedesktop XDND 판 5).
         */
        bool                    handleDragAndDropEvent( const void* pEvent );
        static constexpr uint32 kXdndDataWordCount = 4; ///< XDND 클라이언트 메시지에서 `l[0]`(보낸 창) 뒤의 값 수
        /** @brief 끌기 원천 창에 XDND 클라이언트 메시지를 보냅니다(@p arrData 는 `data.l[1..4]`, `l[0]` 은 이 창). */
        void sendDragAndDropMessage( const utf8* pMessageName, const int64 ( &arrData )[kXdndDataWordCount] );
#endif

    private:
        static constexpr size_t kCursorShapeCount = kEnumCount<CursorShape>;

        string                           _clipboardText;     ///< CLIPBOARD 주인일 때 내주는 글(UTF-8). 주인인지는 서버에 묻는다(`XGetSelectionOwner`) — 따로 표시하지 않는다
        vector<X11ClipboardIncrTransfer> _listClipboardIncr; ///< 큰 글을 조각으로 보내는 중인 건
        X11Monitors                      _monitors;          ///< 이 연결의 모니터 질의
        X11InputMethod                   _inputMethod;       ///< 이 연결의 입력기와 문맥
        [[maybe_unused]] void*           _pX11Display;
        [[maybe_unused]] uint64          _x11Window;
        [[maybe_unused]] uint64          _x11WmDelete;
        [[maybe_unused]] uint64          _invisibleCursor;                   ///< 숨길 때 거는 투명 커서(0 이면 아직 없음)
        [[maybe_unused]] uint64          _arrShapeCursor[kCursorShapeCount]; ///< 모양마다 만든 글꼴 커서(0 이면 아직 없음)
        [[maybe_unused]] uint64          _xdndSource;                        ///< 지금 끌고 있는 XDND 원천 창(0 이면 끌기 없음)
        [[maybe_unused]] int32           _xdndX;                             ///< 마지막 위치(창 좌표) — 놓기 사건의 자리
        [[maybe_unused]] int32           _xdndY;                             ///< 위와 같다
        [[maybe_unused]] uint8           _bXdndURIList : 1;                  ///< 원천이 `text/uri-list` 를 내놓는다(받는 끌기)
        [[maybe_unused]] uint8           _reservedX11  : 7;
        [[maybe_unused]] uint16          _padding;
    };
} // namespace sw
