#include "pch.h"

#include "Engine/Window/Linux/Wayland/WaylandWindow.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Window/Linux/Wayland/WaylandShell.h"
#include "Engine/Window/NativeWindowEvent.h"
#include "Engine/Window/PlatformInputEvent.h"
#include "Engine/Window/WindowMonitor.h"
#include "Engine/Window/WindowTextInputEvent.h"

#if defined( SW_WITH_WAYLAND )
    #include "Core/Process/Posix/ScopedPipeSignalBlock.h"

    #include <fcntl.h>
    #include <linux/input-event-codes.h>
    #include <poll.h>
    #include <sys/mman.h>
    #include <unistd.h>
    #include <wayland-client.h>
    #include <wayland-cursor.h>
    #include <xkbcommon/xkbcommon.h>

    // 구성 때 wayland-scanner 가 만든다(cmake/Toolchain/Platform/Linux.cmake 의 프로토콜 XML 목록)
    #include "cursor-shape-v1-client-protocol.h"
    #include "fractional-scale-v1-client-protocol.h"
    #include "pointer-constraints-unstable-v1-client-protocol.h"
    #include "relative-pointer-unstable-v1-client-protocol.h"
    #include "text-input-unstable-v3-client-protocol.h"
    #include "xdg-shell-client-protocol.h"

    #include <cerrno>
    #include <cstring>
#endif

namespace sw
{
} // namespace sw

#if defined( SW_WITH_WAYLAND )
namespace sw
{
    /** @brief 바인드한 `wl_output` 하나와 그 값입니다(`GenericWindow::tryGetMonitors`). `_bEntered` 는 창(wl_surface)이 이 출력에 걸쳐 있는지입니다. */
    struct WaylandOutput
    {
        wl_output*   _pOutput{ nullptr };
        uint32       _registryName{ 0 }; ///< 레지스트리 이름(`global_remove` 가 이것으로 알린다)
        string       _name;              ///< 제조사 · 모델(판 4 의 `name` 은 바인드하지 않는다)
        vector<int2> _listResolution;    ///< 알린 모드(요즘 컴포지터는 지금 모드 하나만 알린다)
        int2         _position{};        ///< 컴포지터 공간의 자리
        int2         _size{};            ///< 지금 모드의 픽셀 크기
        int32        _scale{ 1 };
        bool         _bEntered{ SW_FALSE };
        bool         _bModesDone{ false }; ///< 지난 `done` 뒤로 모드가 아직 오지 않았다 — 다음 `mode` 가 새 묶음이라 목록을 비우고 받는다
    };
} // namespace sw

namespace sw
{
    /** @brief 처리기에 넘길 차례를 기다리는 입력 하나입니다. 글은 키 뒤에 와야 해서 한 줄에 함께 줄 선다. 글 길이는 정해지지 않아(입력기는 문장을 확정한다) `PlatformInputEvent` 에 싣지 않는다. */
    struct WaylandQueuedInput
    {
        PlatformInputEvent  _input;
        string              _text;
        WindowTextInputKind _textKind{ WindowTextInputKind::Commit };
        bool                _bText{ false };
    };
} // namespace sw

namespace sw
{
    /** @brief 라이브러리 객체와 리스너가 쌓은 것입니다. 연결 · 셸 객체는 `WaylandShell` 이다. 리스너는 C 콜백이라 이 값의 주소를 사용자 값으로 받는다. */
    struct WaylandWindow::State : WaylandShell
    {
        wl_subcompositor* _pSubcompositor{ nullptr }; ///< 개발 콘솔 덧그림(서브표면)이 쓴다 — 없으면 그 덧그림만 못 세운다
        wl_seat*          _pSeat{ nullptr };
        wl_keyboard*      _pKeyboard{ nullptr };
        wl_pointer*       _pPointer{ nullptr };
        xkb_context*      _pXkbContext{ nullptr };
        xkb_keymap*       _pKeymap{ nullptr };
        xkb_state*        _pXkbState{ nullptr };
        wl_cursor_theme*  _pCursorTheme{ nullptr };
        wl_surface*       _pCursorSurface{ nullptr };

        wl_data_device_manager*     _pDataDeviceManager{ nullptr };
        wl_data_device*             _pDataDevice{ nullptr };
        wl_data_source*             _pDataSource{ nullptr };      ///< 우리가 내놓은 선택(없으면 nullptr). 글은 `_clipboardText`
        wl_data_offer*              _pSelectionOffer{ nullptr };  ///< 다른 프로그램이 내놓은 현재 선택
        wl_data_offer*              _pIntroducedOffer{ nullptr }; ///< 방금 소개된 제안(`selection` 이 오기 전까지 형식을 모은다)
        wl_data_offer*              _pDragOffer{ nullptr };       ///< 지금 이 표면 위로 끌리는 파일 목록 제안(받는 끌기만 — `enter` 가 소개된 제안을 넘겨받는다)
        string                      _clipboardText;
        vector<WindowFileDropEvent> _listPendingFileDrop;            ///< 리스너가 쌓고 `processMessages` 가 넘기는 끌어 놓기 사건
        int32                       _dragX{ 0 };                     ///< 마지막 끌기 위치(표면 좌표)
        int32                       _dragY{ 0 };                     ///< 위와 같다
        bool                        _bIntroducedHasURIList{ false }; ///< `_pIntroducedOffer` 가 text/uri-list 를 내놓는지
        bool                        _bDropPending{ false };          ///< `drop` 이 왔다 — 목록 읽기는 `processMessages` 가 한다(리스너 안에서 파이프를 기다리지 않는다)

        // 선택 확장(컴포지터에 없으면 nullptr — 없는 것이 정상인 길과 있어야 하는 길은 호출 쪽이 가른다: 소수 배율은 정수 배율로, 포인터 잠금은 호출 쪽이 오류로 알린다).
        wp_fractional_scale_manager_v1*  _pFractionalScaleManager{ nullptr };
        wp_fractional_scale_v1*          _pFractionalScale{ nullptr };
        uint32                           _fractionalScale120{ 0 }; ///< 컴포지터가 알린 선호 배율(1/120 단위, 0 이면 아직 못 받았다)
        zwp_pointer_constraints_v1*      _pPointerConstraints{ nullptr };
        zwp_relative_pointer_manager_v1* _pRelativePointerManager{ nullptr };
        zwp_relative_pointer_v1*         _pRelativePointer{ nullptr };
        zwp_locked_pointer_v1*           _pLockedPointer{ nullptr };
        zwp_confined_pointer_v1*         _pConfinedPointer{ nullptr };
        wp_cursor_shape_manager_v1*      _pCursorShapeManager{ nullptr };
        zwp_text_input_manager_v3*       _pTextInputManager{ nullptr };               ///< 입력기 확장. 없으면 키가 낸 글자만 온다
        zwp_text_input_v3*               _pTextInput{ nullptr };                      ///< 자리(seat)마다 하나다
        WindowTextInputFrame             _textInputFrame;                             ///< `done` 까지 모으는 조합 · 확정 글
        WindowTextInputArea              _textInputArea;                              ///< 입력기에 알릴 글 커서(`applyTextInputArea`)
        bool                             _bTextInputWanted{ false };                  ///< 받는 쪽이 원한다
        bool                             _bTextInputEntered{ false };                 ///< 컴포지터가 이 표면에 키보드 포커스를 주었다(`enter`)
        bool                             _bTextInputEnabled{ false };                 ///< `enable` 을 보낸 상태다
        wp_cursor_shape_device_v1*       _pCursorShapeDevice{ nullptr };              ///< 포인터 장치가 생길 때 만든다
        CursorShape                      _cursorShape{ CursorShape::Arrow };          ///< 기억해 둔 모양(들어올 때 · 보일 때 적용한다)
        WindowPointerLock                _pointerLock{ WindowPointerLock::Released }; ///< 걸어 둔 방식
        bool                             _bPointerLocked{ false };                    ///< 컴포지터가 잠금을 켰다(`locked`) — 이 동안 포인터 움직임 대신 상대 이동이 온다

        vector<WaylandOutput>      _listOutput;                   ///< 바인드한 출력과 그 값
        bool                       _bOutputsChanged{ false };     ///< 출력 값이 바뀌었다 - `processMessages` 가 세대를 올린다
        vector<WaylandQueuedInput> _listPendingInput;             ///< 리스너가 쌓고 `processMessages` 가 넘긴다
        vector<uint32>             _listPressedButton;            ///< 누름을 넘기고 뗌을 아직 넘기지 않은 버튼(리눅스 이벤트 버튼 번호)
        int2                       _lastPointer{};                ///< 포인터의 마지막 자리(표면 픽셀) — `wl_pointer.button` 에는 좌표가 없어 버튼 입력에 싣는다(0, 0 이면 커서가 왼쪽 위로 튄다)
        uint32                     _inputSerial{ 0 };             ///< 마지막 키 · 버튼 · 들어옴의 일련번호(선택을 내놓을 때 컴포지터가 요구한다)
        bool                       _bIntroducedHasUTF8{ false };  ///< `_pIntroducedOffer` 가 text/plain;charset=utf-8 을 내놓는지
        bool                       _bIntroducedHasPlain{ false }; ///< 위와 같이 text/plain
        bool                       _bSelectionHasUTF8{ false };   ///< `_pSelectionOffer` 가 내놓는 형식(선택이 된 순간 소개 때 모은 값을 옮긴다)
        bool                       _bSelectionHasPlain{ false };
        uint32                     _pointerSerial{ 0 }; ///< 마지막 포인터 들어옴의 일련번호(커서를 바꿀 때 쓴다)
        bool                       _bCursorVisible{ true };

        // 키 자동 반복. 컴포지터는 반복 누름을 보내지 않고 빠르기(`repeat_info`)만 알려, 창이 같은 키의 누름을 다시 만든다(SDL · GLFW 의 Wayland 백엔드와 같다).
        static constexpr uint32 kMaxKeyRepeatsPerFrame = 4; ///< 프레임이 멎었다 오면 밀린 반복을 다 내지 않는다
        xkb_keycode_t           _repeatKeyCode{ 0 };        ///< 반복 중인 키(0 은 없음)
        int32                   _repeatRate{ 0 };           ///< 초당 반복 수(0 이면 반복하지 않는다 — 프로토콜)
        int32                   _repeatDelayMs{ 0 };        ///< 누른 뒤 첫 반복까지
        MonotonicNanoseconds    _nextRepeat{};              ///< 다음 반복 시각

        void pushInput( const PlatformInputEvent& event )
        {
            WaylandQueuedInput queued;
            queued._input = event;
            _listPendingInput.push_back( std::move( queued ) );
        }

        /** @brief 종류만 있는 입력(포커스 · 들어옴 · 나감)을 줄 세웁니다. */
        void pushInput( PlatformInputKind kind )
        {
            PlatformInputEvent event;
            event._kind = kind;
            pushInput( event );
        }

        /** @brief 포인터가 (@p x, @p y)로 움직였습니다. 자리를 기억해 이어 오는 버튼 입력에 싣는다. */
        void pushPointerMove( int32 x, int32 y )
        {
            _lastPointer = int2{ x, y };
            PlatformInputEvent event;
            event._kind = PlatformInputKind::PointerMove;
            event._x    = x;
            event._y    = y;
            pushInput( event );
        }

        /** @brief 키 하나의 누름 · 뗌과 누름이 낸 글자를 줄 세웁니다. 리스너와 자동 반복(`pushDueKeyRepeats`)이 같이 쓴다. */
        void pushKey( xkb_keycode_t keyCode, bool bDown )
        {
            PlatformInputEvent event;
            event._kind    = bDown ? PlatformInputKind::KeyDown : PlatformInputKind::KeyUp;
            event._keySym  = xkb_state_key_get_one_sym( _pXkbState, keyCode );
            event._keyCode = static_cast<int32>( keyCode );
            pushInput( event );
            if ( bDown == false )
                return;
            utf8        arrText[constant::buffer::kMax32]{};
            const int32 byteCount = xkb_state_key_get_utf8( _pXkbState, keyCode, arrText, constant::buffer::kMax32 );
            if ( byteCount <= 0 )
                return;
            const string_view text( arrText, static_cast<size_t>( byteCount ) );
            size_t            offset = 0;
            if ( WindowTextInputEvent::isControlCodepoint( StringUtil::decodeUTF8( text, offset ) ) == false )
                pushText( WindowTextInputKind::Commit, text );
        }

        /** @brief 반복할 때가 된 키의 누름을 다시 줄 세웁니다. 반복인지는 입력 관리자가 키 상태로 가른다(`InputSubsystem::beginFrame`). */
        void pushDueKeyRepeats( MonotonicNanoseconds now )
        {
            const bool bNoRepeat = _repeatKeyCode == 0 || _repeatRate <= 0;
            if ( bNoRepeat || _pXkbState == nullptr )
                return;
            const Duration interval = Duration::fromSeconds( 1.0 / static_cast<float64>( _repeatRate ) );
            for ( uint32 count = 0; count < kMaxKeyRepeatsPerFrame && now >= _nextRepeat; ++count )
            {
                pushKey( _repeatKeyCode, true );
                _nextRepeat += interval;
            }
            if ( now >= _nextRepeat )
                _nextRepeat = now + interval;
        }

        void pushText( WindowTextInputKind kind, string_view text )
        {
            WaylandQueuedInput queued;
            queued._text.assign( text.data(), text.size() );
            queued._textKind = kind;
            queued._bText    = true;
            _listPendingInput.push_back( std::move( queued ) );
        }

        /** @brief 입력기의 켜짐을 맞춥니다. 프로토콜상 `enter` 와 `leave` 사이에만 켤 수 있다 - 켜기는 상태를 초기화하므로 바뀔 때만 보낸다. */
        void syncTextInput()
        {
            const bool bEnable = _bTextInputWanted && _bTextInputEntered;
            if ( _pTextInput == nullptr || bEnable == _bTextInputEnabled )
                return;
            _bTextInputEnabled = bEnable;
            if ( bEnable )
            {
                zwp_text_input_v3_enable( _pTextInput );
                zwp_text_input_v3_set_cursor_rectangle( _pTextInput, _textInputArea._position._x, _textInputArea._position._y, 1, _textInputArea._lineHeight );
            }
            else
            {
                zwp_text_input_v3_disable( _pTextInput );
            }
            zwp_text_input_v3_commit( _pTextInput );
        }

        void clearComposition()
        {
            if ( _textInputFrame.reset() )
                pushText( WindowTextInputKind::Composition, string_view{} );
        }

        WaylandOutput* findOutput( const wl_output* pOutput )
        {
            return VectorUtil::findBy<&WaylandOutput::_pOutput>( _listOutput, pOutput );
        }

        /** @brief 표면이 어느 출력 위에 올라 있는지입니다(`wl_surface.enter`) — 첫 버퍼를 붙이기 전의 표면은 화면에 없다. */
        bool isOnAnyOutput() const
        {
            return VectorUtil::containsIf( _listOutput, []( const WaylandOutput& output )
            { return output._bEntered; } );
        }

        /** @brief 소개됐지만 선택이 되지 않은 제안(끌어다 놓기 따위)을 버립니다. */
        void dropIntroducedOffer()
        {
            const bool bUnclaimed = _pIntroducedOffer != _pSelectionOffer && _pIntroducedOffer != _pDragOffer;
            if ( _pIntroducedOffer != nullptr && bUnclaimed )
                wl_data_offer_destroy( _pIntroducedOffer );
            _pIntroducedOffer      = nullptr;
            _bIntroducedHasUTF8    = false;
            _bIntroducedHasPlain   = false;
            _bIntroducedHasURIList = false;
        }

        /** @brief 끌기 제안을 놓습니다(나감 · 놓기 뒤). */
        void dropDragOffer()
        {
            if ( _pDragOffer != nullptr && _pDragOffer != _pSelectionOffer )
                wl_data_offer_destroy( _pDragOffer );
            if ( _pIntroducedOffer == _pDragOffer )
                _pIntroducedOffer = nullptr;
            _pDragOffer   = nullptr;
            _bDropPending = false;
        }

        /** @brief 걸어 둔 잠금 · 가둠을 풉니다(없으면 아무것도 하지 않는다). */
        void releasePointerConstraint()
        {
            if ( _pLockedPointer != nullptr )
                zwp_locked_pointer_v1_destroy( _pLockedPointer );
            if ( _pConfinedPointer != nullptr )
                zwp_confined_pointer_v1_destroy( _pConfinedPointer );
            _pLockedPointer   = nullptr;
            _pConfinedPointer = nullptr;
            _pointerLock      = WindowPointerLock::Released;
            _bPointerLocked   = false;
        }

        /** @brief 자리에서 키보드가 사라졌습니다. 능력을 잃은 장치의 객체에는 더 사건이 오지 않으므로 놓고, 다시 오면 새로 만듭니다(`onSeatCapabilities`). */
        void releaseKeyboard()
        {
            if ( _pKeyboard == nullptr )
                return;
            wl_keyboard_destroy( _pKeyboard );
            _pKeyboard     = nullptr;
            _repeatKeyCode = 0;
            pushInput( PlatformInputKind::FocusLost ); // `leave` 도 오지 않는다 — 눌린 키가 남지 않게 여기서 놓는다
        }

        /**
         * @brief 리눅스 이벤트 버튼 번호(`linux/input-event-codes.h` 의 BTN_*)를 `PlatformInputEvent::_button`(DOM 순서)으로 바꿉니다.
         * @return 모르는 버튼이면 false 입니다(엔진이 쓰지 않는 버튼은 넘기지 않는다).
         */
        static bool mapButton( uint32 linuxButton, uint8& outButton )
        {
            static constexpr uint32 kArrDomButton[]{ BTN_LEFT, BTN_MIDDLE, BTN_RIGHT, BTN_SIDE, BTN_EXTRA }; // 인덱스가 DOM 번호(3 뒤로 · 4 앞으로)
            for ( uint8 domButton = 0; domButton < SW_COUNT_OF( kArrDomButton ); ++domButton )
            {
                if ( kArrDomButton[domButton] == linuxButton )
                {
                    outButton = domButton;
                    return true;
                }
            }
            return false;
        }

        /** @brief 버튼 사건을 넘기고 눌린 버튼을 기억합니다. 엔진이 쓰지 않는 버튼은 넘기지 않는다. */
        void pushPointerButton( uint32 button, bool bDown )
        {
            PlatformInputEvent event;
            if ( mapButton( button, event._button ) == false )
                return;
            if ( bDown )
                (void)VectorUtil::addUnique( _listPressedButton, button );
            else
                (void)VectorUtil::removeSingle( _listPressedButton, button );
            event._kind = bDown ? PlatformInputKind::PointerDown : PlatformInputKind::PointerUp;
            event._x    = _lastPointer._x;
            event._y    = _lastPointer._y;
            pushInput( event );
        }

        /** @brief 포인터가 표면을 떠났습니다. 눌린 버튼의 뗌은 이 표면에 더 오지 않으므로(장치가 사라짐 · 컴포지터의 창 끌기) 나감보다 먼저 넘긴다. */
        void pushPointerLeave()
        {
            while ( _listPressedButton.empty() == false )
            {
                pushPointerButton( _listPressedButton.back(), false );
            }
            pushInput( PlatformInputKind::PointerLeave );
        }

        /** @brief 자리에서 포인터가 사라졌습니다. 걸어 둔 잠금의 방식은 남겨 다시 생긴 포인터에 잇습니다. */
        void releasePointer()
        {
            if ( _pPointer == nullptr )
                return;
            const WindowPointerLock lock = _pointerLock;
            releasePointerConstraint();
            _pointerLock = lock;
            if ( _pCursorShapeDevice != nullptr )
                wp_cursor_shape_device_v1_destroy( _pCursorShapeDevice );
            if ( _pRelativePointer != nullptr )
                zwp_relative_pointer_v1_destroy( _pRelativePointer );
            wl_pointer_destroy( _pPointer );
            _pCursorShapeDevice = nullptr;
            _pRelativePointer   = nullptr;
            _pPointer           = nullptr;
            _pointerSerial      = 0; // 새 포인터가 들어올 때의 번호로만 커서를 바꾼다
            pushPointerLeave();
        }

        void dropSelectionOffer()
        {
            if ( _pSelectionOffer != nullptr )
                wl_data_offer_destroy( _pSelectionOffer );
            if ( _pIntroducedOffer == _pSelectionOffer )
                _pIntroducedOffer = nullptr;
            _pSelectionOffer    = nullptr;
            _bSelectionHasUTF8  = false;
            _bSelectionHasPlain = false;
        }
    };
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 리스너 묶음입니다(C 콜백 — 사용자 값이 `WaylandWindow::State*`). */
        struct WaylandWindowInternal
        {
            using State = WaylandWindow::State;

            /** @brief 바인드할 판 상한입니다 — 리스너 구조체가 이 판까지의 이벤트만 채운다. */
            static constexpr uint32 kSeatVersion          = 5;
            static constexpr uint32 kSubcompositorVersion = 1;
            static constexpr uint32 kOutputVersion        = 2; ///< 2 에서 `scale` 이벤트가 생긴다
            static constexpr uint32 kTextInputVersion     = 1;
            /** @brief 1 로 바인드한다. 파일 놓기는 판 1 의 `enter` · `drop` 으로 받고, 판 3 의 동작 협상(`source_actions` · `action`)은 쓰지 않아 그 이벤트가 오지 않게 한다. */
            static constexpr uint32 kDataDeviceManagerVersion = 1;
            /** @brief 세 확장은 모두 판 1 만 있다 — 리스너 구조체도 판 1 의 이벤트를 모두 채운다. 판이 오르면 여기와 리스너를 함께 올린다(컴파일러가 알려 주지 않는다). */
            static constexpr uint32 kFractionalScaleVersion    = 1;
            static constexpr uint32 kPointerConstraintsVersion = 1;
            static constexpr uint32 kRelativePointerVersion    = 1;
            static constexpr uint32 kCursorShapeVersion        = 1; ///< 판 1 의 모양 목록만 쓴다(`mapCursorShape`)

            /** @brief 엔진 커서 모양을 `wp_cursor_shape_device_v1` 의 모양 번호로 바꿉니다. */
            static constexpr auto kArrCursorShape = makeKeyedEnumTable<CursorShape, uint32>( {
                {           CursorShape::Arrow,     WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT},
                {            CursorShape::Hand,     WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER},
                {        CursorShape::TextBeam,        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT},
                {CursorShape::ResizeHorizontal,   WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE},
                {  CursorShape::ResizeVertical,   WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE},
                {      CursorShape::NotAllowed, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED},
            } );

            static uint32 mapCursorShape( CursorShape shape ) { return kArrCursorShape[shape]; }
            /** @brief `wp_fractional_scale_v1.preferred_scale` 의 분모입니다(배율 = 값 / 120). */
            static constexpr float32 kFractionalScaleDenominator = 120.0f;
            /** @brief 클립보드 글 형식입니다(우선순위 순서). */
            static constexpr const utf8* kMimeUTF8  = "text/plain;charset=utf-8";
            static constexpr const utf8* kMimePlain = "text/plain";
            /** @brief 파일 끌어 놓기의 형식입니다(RFC 2483 — `WindowFileDropEvent::parseURIList`). */
            static constexpr const utf8* kMimeURIList = "text/uri-list";
            /** @brief 클립보드 읽기 · 쓰기가 상대를 기다리는 한 번의 한도(ms, `poll` 인자)입니다. */
            static constexpr int32 kClipboardWaitMs = static_cast<int32>( GenericWindow::kClipboardReplyTimeout.toMilliseconds() );
            /** @brief 휠 한 칸에 해당하는 축 값입니다(컴포지터 관례 — 마우스 휠 한 칸이 10). */
            static constexpr float32 kAxisUnitsPerNotch = 10.0f;
            /** @brief 기본 커서 테마 크기(픽셀)입니다. */
            static constexpr int32 kCursorSize = 24;

            /** @brief 셸 전역 밖의 전역을 바인드합니다(`WaylandShell::connect` 가 넘긴다). */
            static void onRegistryGlobal( WaylandShell& shell, wl_registry* pRegistry, uint32 name, const utf8* pInterface, uint32 version )
            {
                State& state = static_cast<State&>( shell );
                if ( StringUtil::equals( pInterface, wl_subcompositor_interface.name ) )
                {
                    state._pSubcompositor = static_cast<wl_subcompositor*>( wl_registry_bind( pRegistry, name, &wl_subcompositor_interface, kSubcompositorVersion ) );
                }
                else if ( StringUtil::equals( pInterface, wl_seat_interface.name ) && state._pSeat == nullptr ) // 자리는 하나만 쓴다 — 뒤에 생긴 자리가 쓰던 자리를 덮지 않는다
                {
                    state._pSeat = static_cast<wl_seat*>( wl_registry_bind( pRegistry, name, &wl_seat_interface, version < kSeatVersion ? version : kSeatVersion ) );
                }
                else if ( StringUtil::equals( pInterface, wl_data_device_manager_interface.name ) )
                {
                    state._pDataDeviceManager = static_cast<wl_data_device_manager*>( wl_registry_bind( pRegistry, name, &wl_data_device_manager_interface, kDataDeviceManagerVersion ) );
                }
                else if ( StringUtil::equals( pInterface, wp_fractional_scale_manager_v1_interface.name ) )
                {
                    state._pFractionalScaleManager = static_cast<wp_fractional_scale_manager_v1*>( wl_registry_bind( pRegistry, name, &wp_fractional_scale_manager_v1_interface, kFractionalScaleVersion ) );
                }
                else if ( StringUtil::equals( pInterface, wp_cursor_shape_manager_v1_interface.name ) )
                {
                    state._pCursorShapeManager = static_cast<wp_cursor_shape_manager_v1*>( wl_registry_bind( pRegistry, name, &wp_cursor_shape_manager_v1_interface, kCursorShapeVersion ) );
                }
                else if ( StringUtil::equals( pInterface, zwp_pointer_constraints_v1_interface.name ) )
                {
                    state._pPointerConstraints = static_cast<zwp_pointer_constraints_v1*>( wl_registry_bind( pRegistry, name, &zwp_pointer_constraints_v1_interface, kPointerConstraintsVersion ) );
                }
                else if ( StringUtil::equals( pInterface, zwp_relative_pointer_manager_v1_interface.name ) )
                {
                    state._pRelativePointerManager = static_cast<zwp_relative_pointer_manager_v1*>( wl_registry_bind( pRegistry, name, &zwp_relative_pointer_manager_v1_interface, kRelativePointerVersion ) );
                }
                else if ( StringUtil::equals( pInterface, zwp_text_input_manager_v3_interface.name ) )
                {
                    state._pTextInputManager = static_cast<zwp_text_input_manager_v3*>( wl_registry_bind( pRegistry, name, &zwp_text_input_manager_v3_interface, kTextInputVersion ) );
                }
                else if ( StringUtil::equals( pInterface, wl_output_interface.name ) )
                {
                    WaylandOutput output;
                    output._registryName = name;
                    output._pOutput      = static_cast<wl_output*>( wl_registry_bind( pRegistry, name, &wl_output_interface, version < kOutputVersion ? version : kOutputVersion ) );
                    state._listOutput.push_back( output );
                    wl_output_add_listener( output._pOutput, &s_outputListener, &state );
                }
            }

            static void onOutputGeometry( void* pData, wl_output* pOutput, int32 x, int32 y, int32 physicalWidth, int32 physicalHeight, int32 subpixel, const utf8* pMake, const utf8* pModel, int32 transform )
            {
                (void)physicalWidth; // 배율은 컴포지터가 알린다(`scale`) - 물리 크기로 재지 않는다
                (void)physicalHeight;
                (void)subpixel;
                (void)transform;
                State&         state  = *static_cast<State*>( pData );
                WaylandOutput* pEntry = state.findOutput( pOutput );
                if ( pEntry == nullptr )
                    return;
                pEntry->_position = int2{ x, y };
                utf8 arrName[constant::buffer::kMax128]{};
                formatTruncated( arrName, constant::buffer::kMax128, "%# %#", pMake != nullptr ? pMake : "", pModel != nullptr ? pModel : "" );
                pEntry->_name = arrName;
            }

            static void onOutputMode( void* pData, wl_output* pOutput, uint32 flags, int32 width, int32 height, int32 refresh )
            {
                (void)refresh;
                State&         state  = *static_cast<State*>( pData );
                WaylandOutput* pEntry = state.findOutput( pOutput );
                if ( pEntry == nullptr )
                    return;
                // 모드는 `done` 으로 끝나는 묶음으로 다시 온다(모드가 바뀐 출력). 앞 묶음을 비우지 않으면 지난 모드가 목록에 쌓인다.
                // 출처: https://wayland.app/protocols/wayland#wl_output:event:done
                if ( pEntry->_bModesDone )
                {
                    pEntry->_listResolution.clear();
                    pEntry->_bModesDone = false;
                }
                pEntry->_listResolution.push_back( int2{ width, height } );
                if ( ( flags & WL_OUTPUT_MODE_CURRENT ) != 0 )
                    pEntry->_size = int2{ width, height };
            }

            /** @brief 출력의 값이 한 묶음 끝났습니다(`done`). 받는 쪽은 `GenericWindow::getMonitorGeneration` 으로 다시 읽는다. */
            static void onOutputDone( void* pData, wl_output* pOutput )
            {
                State&         state  = *static_cast<State*>( pData );
                WaylandOutput* pEntry = state.findOutput( pOutput );
                if ( pEntry != nullptr )
                    pEntry->_bModesDone = true;
                state._bOutputsChanged = true;
            }

            static void onOutputScale( void* pData, wl_output* pOutput, int32 factor )
            {
                State&         state  = *static_cast<State*>( pData );
                WaylandOutput* pEntry = state.findOutput( pOutput );
                if ( pEntry != nullptr && factor > 0 )
                    pEntry->_scale = factor;
            }

            static void onSurfaceEnter( void* pData, wl_surface* pSurface, wl_output* pOutput )
            {
                (void)pSurface;
                State&         state  = *static_cast<State*>( pData );
                WaylandOutput* pEntry = state.findOutput( pOutput );
                if ( pEntry == nullptr )
                    return;
                pEntry->_bEntered      = SW_TRUE;
                state._bOutputsChanged = true; // 창이 다른 출력에 들었다 - 화면 출력 능력(HDR)이 출력마다 다르다(Win32 의 WM_MOVE 와 같은 자리)
            }

            static void onSurfaceLeave( void* pData, wl_surface* pSurface, wl_output* pOutput )
            {
                (void)pSurface;
                State&         state  = *static_cast<State*>( pData );
                WaylandOutput* pEntry = state.findOutput( pOutput );
                if ( pEntry != nullptr )
                    pEntry->_bEntered = SW_FALSE;
            }

            static void onDataOfferMime( void* pData, wl_data_offer* pOffer, const utf8* pMime )
            {
                State& state = *static_cast<State*>( pData );
                if ( pOffer != state._pIntroducedOffer )
                    return; // 낡은 제안의 형식이다 — 버려진 뒤에는 오지 않지만 순서가 뒤집힌 알림을 믿지 않는다
                if ( StringUtil::equals( pMime, kMimeUTF8 ) )
                    state._bIntroducedHasUTF8 = true;
                else if ( StringUtil::equals( pMime, kMimePlain ) )
                    state._bIntroducedHasPlain = true;
                else if ( StringUtil::equals( pMime, kMimeURIList ) )
                    state._bIntroducedHasURIList = true;
            }

            static void onDataOfferSourceActions( void* pData, wl_data_offer* pOffer, uint32 sourceActions )
            {
                (void)pData;
                (void)pOffer;
                (void)sourceActions; // 판 1 로 바인드해 오지 않는다 — 파일 놓기는 동작 협상 없이 복사로 받는다
            }

            static void onDataOfferAction( void* pData, wl_data_offer* pOffer, uint32 action )
            {
                (void)pData;
                (void)pOffer;
                (void)action;
            }

            static void onDataDeviceOffer( void* pData, wl_data_device* pDevice, wl_data_offer* pOffer )
            {
                (void)pDevice;
                State& state = *static_cast<State*>( pData );
                state.dropIntroducedOffer();
                state._pIntroducedOffer = pOffer;
                wl_data_offer_add_listener( pOffer, &s_dataOfferListener, &state );
            }

            static void onDataDeviceEnter( void* pData, wl_data_device* pDevice, uint32 serial, wl_surface* pSurface, wl_fixed_t x, wl_fixed_t y, wl_data_offer* pOffer )
            {
                (void)pDevice;
                State&     state       = *static_cast<State*>( pData );
                const bool bStaleOffer = pOffer == nullptr || pOffer != state._pIntroducedOffer;
                if ( pSurface != state._pSurface || bStaleOffer )
                    return; // 다른 표면(떼어 낸 창) · 빈 끌기 · 낡은 제안 — 받지 않는다(제안은 다음 `data_offer` 가 버린다)
                if ( state._bIntroducedHasURIList == false )
                {
                    wl_data_offer_accept( pOffer, serial, nullptr ); // 파일 목록이 아닌 끌기(글 · 이미지)는 받지 않는다고 답한다
                    return;
                }
                // 파일 목록 제안을 넘겨받는다 — 다음 `data_offer` 가 버리지 않는다. 판 1 이라 받는다는 답(형식)만 있고 동작 고르기는 없다.
                state.dropDragOffer();
                state._pDragOffer = pOffer;
                state._dragX      = wl_fixed_to_int( x );
                state._dragY      = wl_fixed_to_int( y );
                wl_data_offer_accept( pOffer, serial, kMimeURIList );
                state._listPendingFileDrop.push_back( WindowFileDropEvent{ WindowFileDropPhase::Enter, state._dragX, state._dragY, {} } );
            }

            static void onDataDeviceLeave( void* pData, wl_data_device* pDevice )
            {
                (void)pDevice;
                State& state = *static_cast<State*>( pData );
                if ( state._pDragOffer == nullptr || state._bDropPending )
                    return; // 놓은 뒤의 나감은 끝이 아니다 — 목록은 `processMessages` 가 읽고 놓는다
                state.dropDragOffer();
                state._listPendingFileDrop.push_back( WindowFileDropEvent{ WindowFileDropPhase::Leave, state._dragX, state._dragY, {} } );
            }

            static void onDataDeviceMotion( void* pData, wl_data_device* pDevice, uint32 time, wl_fixed_t x, wl_fixed_t y )
            {
                (void)pDevice;
                (void)time;
                State& state = *static_cast<State*>( pData );
                if ( state._pDragOffer == nullptr )
                    return;
                state._dragX = wl_fixed_to_int( x );
                state._dragY = wl_fixed_to_int( y );
                state._listPendingFileDrop.push_back( WindowFileDropEvent{ WindowFileDropPhase::Over, state._dragX, state._dragY, {} } );
            }

            static void onDataDeviceDrop( void* pData, wl_data_device* pDevice )
            {
                (void)pDevice;
                State& state = *static_cast<State*>( pData );
                if ( state._pDragOffer != nullptr )
                    state._bDropPending = true;
            }

            /**
             * @brief 제안 @p pOffer 의 @p pMime 형식 글을 파이프로 받아 @p outBytes 에 담습니다. 상대가 끝까지 보냈으면 true 입니다(클립보드 · 끌어 놓기가 같이 쓴다).
             * @details 상대가 느리면 주 스레드가 오래 서지 않도록 한 번 기다림을 `kClipboardWaitMs` 로, 전체를 `GenericWindow` 의 클립보드 한도(시간 · 바이트)로 끊는다.
             */
            static bool receiveOfferText( wl_display* pDisplay, wl_data_offer* pOffer, const utf8* pMime, string& outBytes )
            {
                outBytes.clear();
                int32 arrPipeEnd[2]{ -1, -1 };
                if ( pipe( arrPipeEnd ) != 0 )
                {
                    SW_LOG_WARNING_ID( "WaylandWindow.WaylandClipboardPipeCould", "Wayland data offer: a pipe could not be made - nothing received" );
                    return false;
                }
                wl_data_offer_receive( pOffer, pMime, arrPipeEnd[1] );
                close( arrPipeEnd[1] ); // 보내기 요청이 쓰기 끝을 복제해 들고 있다
                wl_display_flush( pDisplay );
                bool           bCompleted = false;
                const Deadline deadline   = Deadline::after( SystemMonotonicClock::get(), GenericWindow::kClipboardTransferTimeout );
                utf8           arrBuffer[4096];
                while ( deadline.isExpired() == false )
                {
                    // 신호가 끊은 기다림 · 읽기(EINTR)는 실패가 아니다 — 시한 안에서 다시 한다.
                    pollfd      waitEntry{ arrPipeEnd[0], POLLIN, 0 };
                    const int32 ready = poll( &waitEntry, 1, kClipboardWaitMs );
                    if ( ready < 0 && errno == EINTR )
                        continue;
                    if ( ready <= 0 )
                        break;
                    const ssize_t count = read( arrPipeEnd[0], arrBuffer, sizeof( arrBuffer ) );
                    if ( count < 0 && errno == EINTR )
                        continue;
                    if ( count < 0 )
                        break;
                    if ( count == 0 )
                    {
                        bCompleted = true;
                        break;
                    }
                    if ( GenericWindow::appendClipboardChunk( outBytes, string_view( arrBuffer, static_cast<size_t>( count ) ) ) == false )
                        break;
                }
                close( arrPipeEnd[0] );
                return bCompleted;
            }

            static void onDataDeviceSelection( void* pData, wl_data_device* pDevice, wl_data_offer* pOffer )
            {
                (void)pDevice;
                State& state = *static_cast<State*>( pData );
                if ( pOffer == state._pSelectionOffer )
                    return;
                state.dropSelectionOffer();
                if ( pOffer == nullptr )
                    return; // 선택이 비었다
                state._pSelectionOffer    = pOffer;
                state._bSelectionHasUTF8  = state._bIntroducedHasUTF8;
                state._bSelectionHasPlain = state._bIntroducedHasPlain;
            }

            static void onDataSourceTarget( void* pData, wl_data_source* pSource, const utf8* pMime )
            {
                (void)pData;
                (void)pSource;
                (void)pMime;
            }

            static void onDataSourceSend( void* pData, wl_data_source* pSource, const utf8* pMime, int32 fd )
            {
                State&     state      = *static_cast<State*>( pData );
                const bool bKnownMime = StringUtil::equals( pMime, kMimeUTF8 ) || StringUtil::equals( pMime, kMimePlain );
                if ( pSource != state._pDataSource || bKnownMime == false )
                {
                    close( fd );
                    return;
                }
                // 상대가 느리면 주 스레드가 오래 서지 않도록 막지 않는 쓰기로 한 번에 `kClipboardWaitMs`, 전체 클립보드 시한 안에 못 쓰면 포기한다.
                // 상대가 읽기를 닫았으면 쓰기가 SIGPIPE 를 낸다(fd 는 파이프다).
                ScopedPipeSignalBlock pipeSignalBlock;
                const int32           flags = fcntl( fd, F_GETFL, 0 );
                if ( flags != -1 )
                    fcntl( fd, F_SETFL, flags | O_NONBLOCK );
                const Deadline deadline   = Deadline::after( SystemMonotonicClock::get(), GenericWindow::kClipboardTransferTimeout );
                const utf8*    pCursor    = state._clipboardText.data();
                size_t         remaining  = state._clipboardText.size();
                bool           bCompleted = true;
                while ( remaining > 0 )
                {
                    const ssize_t written = write( fd, pCursor, remaining );
                    if ( written > 0 )
                    {
                        pCursor += written;
                        remaining -= static_cast<size_t>( written );
                        continue;
                    }
                    const int32 writeError = written == -1 ? errno : 0;
                    pipeSignalBlock.consumeBrokenPipeSignal( writeError );
                    // 신호가 끊은 쓰기 · 기다림(EINTR)은 실패가 아니다 — 시한 안에서 다시 한다.
                    const bool bRetry = ( writeError == EAGAIN || writeError == EWOULDBLOCK || writeError == EINTR ) && deadline.isExpired() == false;
                    if ( bRetry == false )
                    {
                        bCompleted = false;
                        break;
                    }
                    if ( writeError == EINTR )
                        continue;
                    pollfd      waitEntry{ fd, POLLOUT, 0 };
                    const int32 ready       = poll( &waitEntry, 1, kClipboardWaitMs );
                    const bool  bWaitFailed = ready == 0 || ( ready < 0 && errno != EINTR );
                    if ( bWaitFailed )
                    {
                        bCompleted = false;
                        break;
                    }
                }
                close( fd );
                if ( bCompleted == false )
                    SW_LOG_WARNING_ID( "WaylandWindow.WaylandClipboardReaderStopped", "Wayland clipboard: the reader stopped taking the text - %# bytes were not sent", static_cast<uint64>( remaining ) );
            }

            static void onDataSourceCancelled( void* pData, wl_data_source* pSource )
            {
                State& state = *static_cast<State*>( pData );
                if ( pSource == state._pDataSource )
                {
                    state._pDataSource = nullptr; // 다른 프로그램이 선택을 가져갔다
                    state._clipboardText.clear();
                }
                wl_data_source_destroy( pSource );
            }

            static void onFractionalScalePreferred( void* pData, wp_fractional_scale_v1* pFractionalScale, uint32 scale120 )
            {
                (void)pFractionalScale;
                static_cast<State*>( pData )->_fractionalScale120 = scale120;
            }

            static void onLockedPointerLocked( void* pData, zwp_locked_pointer_v1* pLockedPointer )
            {
                (void)pLockedPointer;
                static_cast<State*>( pData )->_bPointerLocked = true;
            }

            static void onLockedPointerUnlocked( void* pData, zwp_locked_pointer_v1* pLockedPointer )
            {
                (void)pLockedPointer;
                static_cast<State*>( pData )->_bPointerLocked = false; // 포커스를 잃었다 — 영속 수명이라 포커스가 돌아오면 `locked` 가 다시 온다
            }

            static void onConfinedPointerConfined( void* pData, zwp_confined_pointer_v1* pConfinedPointer )
            {
                (void)pData;
                (void)pConfinedPointer; // 가둠은 움직임을 그대로 받는다 — 알 일이 없다
            }

            static void onConfinedPointerUnconfined( void* pData, zwp_confined_pointer_v1* pConfinedPointer )
            {
                (void)pData;
                (void)pConfinedPointer;
            }

            static void onRelativePointerMotion( void* pData, zwp_relative_pointer_v1* pRelativePointer, uint32 timeHigh, uint32 timeLow, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t dxUnaccelerated, wl_fixed_t dyUnaccelerated )
            {
                (void)pRelativePointer;
                (void)timeHigh;
                (void)timeLow;
                (void)dx;
                (void)dy;
                State& state = *static_cast<State*>( pData );
                if ( state._bPointerLocked == false )
                    return; // 잠기지 않았으면 같은 움직임이 `wl_pointer.motion` 으로 오고, 이중으로 세지 않는다
                PlatformInputEvent event;
                event._kind      = PlatformInputKind::PointerRelative;
                event._relativeX = static_cast<float32>( wl_fixed_to_double( dxUnaccelerated ) );
                event._relativeY = static_cast<float32>( wl_fixed_to_double( dyUnaccelerated ) );
                state.pushInput( event );
            }

            /** @brief 모니터를 뺐다(`WaylandShell::connect` 가 넘긴다). */
            static void onRegistryGlobalRemove( WaylandShell& shell, uint32 name )
            {
                State& state = static_cast<State&>( shell );
                for ( size_t index = 0; index < state._listOutput.size(); ++index )
                {
                    if ( state._listOutput[index]._registryName != name )
                        continue;
                    wl_output_destroy( state._listOutput[index]._pOutput );
                    state._listOutput.erase( state._listOutput.begin() + static_cast<ptrdiff_t>( index ) );
                    state._bOutputsChanged = true;
                    return;
                }
            }

            static void onKeyboardKeymap( void* pData, wl_keyboard* pKeyboard, uint32 format, int32 fd, uint32 size )
            {
                (void)pKeyboard;
                State& state = *static_cast<State*>( pData );
                if ( format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 )
                {
                    close( fd );
                    SW_LOG_ERROR_ID( "WaylandWindow.WaylandKeyboardSentKeymap", "Wayland keyboard sent a keymap that is not XKB v1 - keys are not read" );
                    return;
                }
                void* const pMapped = mmap( nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0 );
                close( fd );
                if ( pMapped == MAP_FAILED )
                {
                    SW_LOG_ERROR_ID( "WaylandWindow.WaylandKeymapCouldNot", "Wayland keymap could not be mapped - keys are not read" );
                    return;
                }
                xkb_keymap* const pKeymap = xkb_keymap_new_from_string( state._pXkbContext, static_cast<const utf8*>( pMapped ), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS );
                munmap( pMapped, size );
                if ( pKeymap == nullptr )
                {
                    SW_LOG_ERROR_ID( "WaylandWindow.WaylandKeymapCouldNot2", "Wayland keymap could not be compiled - keys are not read" );
                    return;
                }
                xkb_state_unref( state._pXkbState );
                xkb_keymap_unref( state._pKeymap );
                state._pKeymap   = pKeymap;
                state._pXkbState = xkb_state_new( pKeymap );
            }

            static void onKeyboardEnter( void* pData, wl_keyboard* pKeyboard, uint32 serial, wl_surface* pSurface, wl_array* pKeys )
            {
                (void)pKeyboard;
                (void)pSurface;
                (void)pKeys;
                static_cast<State*>( pData )->_inputSerial = serial;
                static_cast<State*>( pData )->pushInput( PlatformInputKind::FocusGained );
            }

            static void onKeyboardLeave( void* pData, wl_keyboard* pKeyboard, uint32 serial, wl_surface* pSurface )
            {
                (void)pKeyboard;
                (void)serial;
                (void)pSurface;
                State& state         = *static_cast<State*>( pData );
                state._repeatKeyCode = 0; // 뗌은 이 표면에 더 오지 않는다
                state.pushInput( PlatformInputKind::FocusLost );
            }

            static void onKeyboardKey( void* pData, wl_keyboard* pKeyboard, uint32 serial, uint32 time, uint32 key, uint32 keyState )
            {
                (void)pKeyboard;
                (void)time;
                State& state       = *static_cast<State*>( pData );
                state._inputSerial = serial;
                if ( state._pXkbState == nullptr )
                    return;
                // evdev 키 번호 + 8 이 XKB 키 코드다(xkbcommon 규약).
                const xkb_keycode_t keyCode = key + 8;
                const bool          bDown   = keyState == WL_KEYBOARD_KEY_STATE_PRESSED;
                state.pushKey( keyCode, bDown );
                // 반복하지 않는 키(수식 키)를 누르는 동안에도 앞 키의 반복은 잇는다. 반복은 마지막에 누른 반복 키 하나다.
                const bool bRepeatOn = bDown && state._repeatRate > 0;
                if ( bRepeatOn && xkb_keymap_key_repeats( state._pKeymap, keyCode ) != 0 )
                {
                    state._repeatKeyCode = keyCode;
                    state._nextRepeat    = MonotonicClock::now() + Duration::fromMilliseconds( state._repeatDelayMs );
                }
                else if ( bDown == false && keyCode == state._repeatKeyCode )
                {
                    state._repeatKeyCode = 0;
                }
            }

            static void onTextInputEnter( void* pData, zwp_text_input_v3* pTextInput, wl_surface* pSurface )
            {
                (void)pTextInput;
                (void)pSurface;
                State& state             = *static_cast<State*>( pData );
                state._bTextInputEntered = true;
                state.syncTextInput();
            }

            static void onTextInputLeave( void* pData, zwp_text_input_v3* pTextInput, wl_surface* pSurface )
            {
                (void)pTextInput;
                (void)pSurface;
                State& state             = *static_cast<State*>( pData );
                state._bTextInputEntered = false;
                state.syncTextInput();
                state.clearComposition();
            }

            static void onTextInputPreedit( void* pData, zwp_text_input_v3* pTextInput, const utf8* pText, int32 cursorBegin, int32 cursorEnd )
            {
                (void)pTextInput;
                (void)cursorBegin; // 조합 글 안의 커서는 쓰지 않는다 - 받는 쪽은 글 전체만 받는다(`WindowTextInputEvent`)
                (void)cursorEnd;
                static_cast<State*>( pData )->_textInputFrame.setPendingPreedit( pText != nullptr ? string_view{ pText } : string_view{} );
            }

            static void onTextInputCommit( void* pData, zwp_text_input_v3* pTextInput, const utf8* pText )
            {
                (void)pTextInput;
                static_cast<State*>( pData )->_textInputFrame.setPendingCommit( pText != nullptr ? string_view{ pText } : string_view{} );
            }

            static void onTextInputDeleteSurrounding( void* pData, zwp_text_input_v3* pTextInput, uint32 beforeLength, uint32 afterLength )
            {
                // 주변 글을 알리지 않으므로(`set_surrounding_text`) 입력기가 지우라고 할 글이 없다.
                (void)pData;
                (void)pTextInput;
                (void)beforeLength;
                (void)afterLength;
            }

            static void onTextInputDone( void* pData, zwp_text_input_v3* pTextInput, uint32 serial )
            {
                (void)pTextInput;
                (void)serial;
                State&     state = *static_cast<State*>( pData );
                string     commit;
                string     preedit;
                const bool bPreeditChanged = state._textInputFrame.finish( commit, preedit );
                // 프로토콜의 순서다 - 확정 글이 먼저이고, 새 조합이 뒤다.
                if ( commit.empty() == false )
                    state.pushText( WindowTextInputKind::Commit, commit );
                if ( bPreeditChanged )
                    state.pushText( WindowTextInputKind::Composition, preedit );
            }

            static void onKeyboardModifiers( void* pData, wl_keyboard* pKeyboard, uint32 serial, uint32 depressed, uint32 latched, uint32 locked, uint32 group )
            {
                (void)pKeyboard;
                (void)serial;
                State& state = *static_cast<State*>( pData );
                if ( state._pXkbState != nullptr )
                    xkb_state_update_mask( state._pXkbState, depressed, latched, locked, 0, 0, group );
            }

            static void onKeyboardRepeatInfo( void* pData, wl_keyboard* pKeyboard, int32 rate, int32 delay )
            {
                (void)pKeyboard;
                State& state         = *static_cast<State*>( pData );
                state._repeatRate    = rate > 0 ? rate : 0; // 0 은 반복 끔
                state._repeatDelayMs = delay > 0 ? delay : 0;
                if ( state._repeatRate == 0 )
                    state._repeatKeyCode = 0;
            }

            static void onPointerEnter( void* pData, wl_pointer* pPointer, uint32 serial, wl_surface* pSurface, wl_fixed_t x, wl_fixed_t y )
            {
                (void)pPointer;
                (void)pSurface;
                State& state         = *static_cast<State*>( pData );
                state._pointerSerial = serial;
                state.pushInput( PlatformInputKind::PointerEnter );
                state.pushPointerMove( wl_fixed_to_int( x ), wl_fixed_to_int( y ) );
                if ( state._bCursorVisible == false )
                    wl_pointer_set_cursor( state._pPointer, serial, nullptr, 0, 0 );
                else if ( state._pCursorShapeDevice != nullptr )
                    wp_cursor_shape_device_v1_set_shape( state._pCursorShapeDevice, serial, mapCursorShape( state._cursorShape ) ); // 들어올 때마다 커서를 다시 정해야 한다
            }

            static void onPointerLeave( void* pData, wl_pointer* pPointer, uint32 serial, wl_surface* pSurface )
            {
                (void)pPointer;
                (void)serial;
                (void)pSurface;
                static_cast<State*>( pData )->pushPointerLeave();
            }

            static void onPointerMotion( void* pData, wl_pointer* pPointer, uint32 time, wl_fixed_t x, wl_fixed_t y )
            {
                (void)pPointer;
                (void)time;
                static_cast<State*>( pData )->pushPointerMove( wl_fixed_to_int( x ), wl_fixed_to_int( y ) );
            }

            static void onPointerButton( void* pData, wl_pointer* pPointer, uint32 serial, uint32 time, uint32 button, uint32 buttonState )
            {
                (void)pPointer;
                (void)time;
                State& state       = *static_cast<State*>( pData );
                state._inputSerial = serial;
                state.pushPointerButton( button, buttonState == WL_POINTER_BUTTON_STATE_PRESSED );
            }

            static void onPointerAxis( void* pData, wl_pointer* pPointer, uint32 time, uint32 axis, wl_fixed_t value )
            {
                (void)pPointer;
                (void)time;
                // 축 값은 아래(세로) · 오른쪽(가로)이 + 다. 엔진 휠은 위가 + 라 세로는 부호를 뒤집는다(X11 Button4 = +1 과 같은 뜻).
                const float32      notches = static_cast<float32>( wl_fixed_to_double( value ) ) / kAxisUnitsPerNotch;
                PlatformInputEvent event;
                event._kind = PlatformInputKind::Wheel;
                if ( axis == WL_POINTER_AXIS_VERTICAL_SCROLL )
                    event._wheel = -notches;
                else
                    event._horizontalWheel = notches;
                static_cast<State*>( pData )->pushInput( event );
            }

            static void onPointerFrame( void* pData, wl_pointer* pPointer )
            {
                (void)pData;
                (void)pPointer; // 이벤트를 하나씩 넘긴다 — 묶음 경계는 쓰지 않는다
            }

            static void onPointerAxisSource( void* pData, wl_pointer* pPointer, uint32 source )
            {
                (void)pData;
                (void)pPointer;
                (void)source;
            }

            static void onPointerAxisStop( void* pData, wl_pointer* pPointer, uint32 time, uint32 axis )
            {
                (void)pData;
                (void)pPointer;
                (void)time;
                (void)axis;
            }

            static void onPointerAxisDiscrete( void* pData, wl_pointer* pPointer, uint32 axis, int32 discrete )
            {
                (void)pData;
                (void)pPointer;
                (void)axis;
                (void)discrete; // 칸 수는 축 값(`onPointerAxis`)으로 이미 센다
            }

            static void onSeatCapabilities( void* pData, wl_seat* pSeat, uint32 capabilities );
            /** @brief 걸어 둔 방식(`_pointerLock`)의 잠금 · 가둠을 지금 포인터에 겁니다. */
            static void createPointerConstraint( State& state );

            static void onSeatName( void* pData, wl_seat* pSeat, const utf8* pName )
            {
                (void)pData;
                (void)pSeat;
                (void)pName;
            }

            static wl_keyboard_listener makeKeyboardListener()
            {
                wl_keyboard_listener listener{};
                listener.keymap      = &onKeyboardKeymap;
                listener.enter       = &onKeyboardEnter;
                listener.leave       = &onKeyboardLeave;
                listener.key         = &onKeyboardKey;
                listener.modifiers   = &onKeyboardModifiers;
                listener.repeat_info = &onKeyboardRepeatInfo;
                return listener;
            }

            static wl_pointer_listener makePointerListener()
            {
                // 자리 판 5 까지의 이벤트를 채운다(바인드도 5 까지 — `kSeatVersion`).
                wl_pointer_listener listener{};
                listener.enter         = &onPointerEnter;
                listener.leave         = &onPointerLeave;
                listener.motion        = &onPointerMotion;
                listener.button        = &onPointerButton;
                listener.axis          = &onPointerAxis;
                listener.frame         = &onPointerFrame;
                listener.axis_source   = &onPointerAxisSource;
                listener.axis_stop     = &onPointerAxisStop;
                listener.axis_discrete = &onPointerAxisDiscrete;
                return listener;
            }

            static zwp_text_input_v3_listener makeTextInputListener()
            {
                zwp_text_input_v3_listener listener{};
                listener.enter                   = &onTextInputEnter;
                listener.leave                   = &onTextInputLeave;
                listener.preedit_string          = &onTextInputPreedit;
                listener.commit_string           = &onTextInputCommit;
                listener.delete_surrounding_text = &onTextInputDeleteSurrounding;
                listener.done                    = &onTextInputDone;
                return listener;
            }

            static wl_output_listener makeOutputListener()
            {
                wl_output_listener listener{};
                listener.geometry = &onOutputGeometry;
                listener.mode     = &onOutputMode;
                listener.done     = &onOutputDone;
                listener.scale    = &onOutputScale;
                return listener;
            }

            static wl_surface_listener makeSurfaceListener()
            {
                // 판 4 로 바인드해 판 6 의 선호 배율 이벤트는 오지 않는다.
                wl_surface_listener listener{};
                listener.enter = &onSurfaceEnter;
                listener.leave = &onSurfaceLeave;
                return listener;
            }

            static wl_data_offer_listener makeDataOfferListener()
            {
                wl_data_offer_listener listener{};
                listener.offer          = &onDataOfferMime;
                listener.source_actions = &onDataOfferSourceActions;
                listener.action         = &onDataOfferAction;
                return listener;
            }

            static wl_data_device_listener makeDataDeviceListener()
            {
                wl_data_device_listener listener{};
                listener.data_offer = &onDataDeviceOffer;
                listener.enter      = &onDataDeviceEnter;
                listener.leave      = &onDataDeviceLeave;
                listener.motion     = &onDataDeviceMotion;
                listener.drop       = &onDataDeviceDrop;
                listener.selection  = &onDataDeviceSelection;
                return listener;
            }

            static wl_data_source_listener makeDataSourceListener()
            {
                wl_data_source_listener listener{};
                listener.target    = &onDataSourceTarget;
                listener.send      = &onDataSourceSend;
                listener.cancelled = &onDataSourceCancelled;
                return listener;
            }

            static wl_seat_listener makeSeatListener()
            {
                wl_seat_listener listener{};
                listener.capabilities = &onSeatCapabilities;
                listener.name         = &onSeatName;
                return listener;
            }

            static wp_fractional_scale_v1_listener makeFractionalScaleListener()
            {
                wp_fractional_scale_v1_listener listener{};
                listener.preferred_scale = &onFractionalScalePreferred;
                return listener;
            }

            static zwp_locked_pointer_v1_listener makeLockedPointerListener()
            {
                zwp_locked_pointer_v1_listener listener{};
                listener.locked   = &onLockedPointerLocked;
                listener.unlocked = &onLockedPointerUnlocked;
                return listener;
            }

            static zwp_confined_pointer_v1_listener makeConfinedPointerListener()
            {
                zwp_confined_pointer_v1_listener listener{};
                listener.confined   = &onConfinedPointerConfined;
                listener.unconfined = &onConfinedPointerUnconfined;
                return listener;
            }

            static zwp_relative_pointer_v1_listener makeRelativePointerListener()
            {
                zwp_relative_pointer_v1_listener listener{};
                listener.relative_motion = &onRelativePointerMotion;
                return listener;
            }

            // 리스너는 객체가 사는 동안 그 자리에 있어야 한다 — 정적 상수로 둔다(상태를 갖지 않는다).
            static const wl_keyboard_listener             s_keyboardListener;
            static const wl_pointer_listener              s_pointerListener;
            static const wl_seat_listener                 s_seatListener;
            static const wl_output_listener               s_outputListener;
            static const wl_surface_listener              s_surfaceListener;
            static const wl_data_offer_listener           s_dataOfferListener;
            static const wl_data_device_listener          s_dataDeviceListener;
            static const wl_data_source_listener          s_dataSourceListener;
            static const wp_fractional_scale_v1_listener  s_fractionalScaleListener;
            static const zwp_locked_pointer_v1_listener   s_lockedPointerListener;
            static const zwp_confined_pointer_v1_listener s_confinedPointerListener;
            static const zwp_relative_pointer_v1_listener s_relativePointerListener;
            static const zwp_text_input_v3_listener       s_textInputListener;
        };

        const wl_keyboard_listener             WaylandWindowInternal::s_keyboardListener        = WaylandWindowInternal::makeKeyboardListener();
        const wl_pointer_listener              WaylandWindowInternal::s_pointerListener         = WaylandWindowInternal::makePointerListener();
        const wl_seat_listener                 WaylandWindowInternal::s_seatListener            = WaylandWindowInternal::makeSeatListener();
        const wl_output_listener               WaylandWindowInternal::s_outputListener          = WaylandWindowInternal::makeOutputListener();
        const wl_surface_listener              WaylandWindowInternal::s_surfaceListener         = WaylandWindowInternal::makeSurfaceListener();
        const wl_data_offer_listener           WaylandWindowInternal::s_dataOfferListener       = WaylandWindowInternal::makeDataOfferListener();
        const wl_data_device_listener          WaylandWindowInternal::s_dataDeviceListener      = WaylandWindowInternal::makeDataDeviceListener();
        const wl_data_source_listener          WaylandWindowInternal::s_dataSourceListener      = WaylandWindowInternal::makeDataSourceListener();
        const wp_fractional_scale_v1_listener  WaylandWindowInternal::s_fractionalScaleListener = WaylandWindowInternal::makeFractionalScaleListener();
        const zwp_locked_pointer_v1_listener   WaylandWindowInternal::s_lockedPointerListener   = WaylandWindowInternal::makeLockedPointerListener();
        const zwp_confined_pointer_v1_listener WaylandWindowInternal::s_confinedPointerListener = WaylandWindowInternal::makeConfinedPointerListener();
        const zwp_relative_pointer_v1_listener WaylandWindowInternal::s_relativePointerListener = WaylandWindowInternal::makeRelativePointerListener();
        const zwp_text_input_v3_listener       WaylandWindowInternal::s_textInputListener       = WaylandWindowInternal::makeTextInputListener();

        void WaylandWindowInternal::onSeatCapabilities( void* pData, wl_seat* pSeat, uint32 capabilities )
        {
            State&     state     = *static_cast<State*>( pData );
            const bool bKeyboard = ( capabilities & WL_SEAT_CAPABILITY_KEYBOARD ) != 0;
            const bool bPointer  = ( capabilities & WL_SEAT_CAPABILITY_POINTER ) != 0;
            if ( bKeyboard == false )
                state.releaseKeyboard();
            if ( bPointer == false )
                state.releasePointer();
            if ( bKeyboard && state._pKeyboard == nullptr )
            {
                state._pKeyboard = wl_seat_get_keyboard( pSeat );
                wl_keyboard_add_listener( state._pKeyboard, &s_keyboardListener, &state );
            }
            if ( bPointer && state._pPointer == nullptr )
            {
                state._pPointer = wl_seat_get_pointer( pSeat );
                wl_pointer_add_listener( state._pPointer, &s_pointerListener, &state );
                if ( state._pRelativePointerManager != nullptr )
                {
                    state._pRelativePointer = zwp_relative_pointer_manager_v1_get_relative_pointer( state._pRelativePointerManager, state._pPointer );
                    zwp_relative_pointer_v1_add_listener( state._pRelativePointer, &s_relativePointerListener, &state );
                }
                if ( state._pCursorShapeManager != nullptr )
                    state._pCursorShapeDevice = wp_cursor_shape_manager_v1_get_pointer( state._pCursorShapeManager, state._pPointer );
                createPointerConstraint( state ); // 장치를 뺐다 꽂아도 걸어 둔 잠금이 이어진다
            }
        }

        void WaylandWindowInternal::createPointerConstraint( State& state )
        {
            if ( state._pPointerConstraints == nullptr || state._pSurface == nullptr )
                return;
            switch ( state._pointerLock )
            {
                case WindowPointerLock::Released:
                {
                    break;
                }
                case WindowPointerLock::Locked:
                {
                    state._pLockedPointer = zwp_pointer_constraints_v1_lock_pointer( state._pPointerConstraints, state._pSurface, state._pPointer, nullptr, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT );
                    zwp_locked_pointer_v1_add_listener( state._pLockedPointer, &s_lockedPointerListener, &state );
                    break;
                }
                case WindowPointerLock::Confined:
                {
                    state._pConfinedPointer = zwp_pointer_constraints_v1_confine_pointer( state._pPointerConstraints, state._pSurface, state._pPointer, nullptr, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT );
                    zwp_confined_pointer_v1_add_listener( state._pConfinedPointer, &s_confinedPointerListener, &state );
                    break;
                }
            }
        }
    } // namespace
} // namespace sw

namespace sw
{
    WaylandWindow::WaylandWindow()
        : _pState{ make_unique<State>() }
    {
    }

    WaylandWindow::~WaylandWindow()
    {
        WaylandWindow::destroy();
    }

    bool WaylandWindow::initializeWindow( const utf8* pTitle, uint32 width, uint32 height )
    {
        using Internal = WaylandWindowInternal;
        _width         = width;
        _height        = height;
        if ( storeTitle( pTitle ) == false )
            return false; // 오류는 storeTitle 이 남겼다

        State& state = *_pState;
        state        = State{};
        if ( state.connect( &Internal::onRegistryGlobal, &Internal::onRegistryGlobalRemove ) == false )
        {
            SW_LOG_ERROR_ID( "WaylandWindow.WaylandNoCompositorConnect", "Wayland: no compositor to connect to (WAYLAND_DISPLAY) - the window is not created" );
            return false;
        }
        state._pXkbContext         = xkb_context_new( XKB_CONTEXT_NO_FLAGS );
        const bool bMissingGlobals = state._pCompositor == nullptr || state._pWmBase == nullptr;
        if ( bMissingGlobals )
        {
            SW_LOG_ERROR_ID( "WaylandWindow.WaylandCompositorNoWl", "Wayland: the compositor has no wl_compositor or xdg_wm_base - the window is not created" );
            destroy();
            return false;
        }
        if ( state._pSeat != nullptr )
            wl_seat_add_listener( state._pSeat, &Internal::s_seatListener, &state );
        if ( state._pSeat != nullptr && state._pDataDeviceManager != nullptr )
        {
            state._pDataDevice = wl_data_device_manager_get_data_device( state._pDataDeviceManager, state._pSeat );
            wl_data_device_add_listener( state._pDataDevice, &Internal::s_dataDeviceListener, &state );
        }
        state._bTextInputWanted = isTextInputWanted(); // 다시 만든 창도 받는 쪽의 뜻을 잇는다
        state._textInputArea    = _textInputArea;
        if ( state._pSeat != nullptr && state._pTextInputManager != nullptr )
        {
            state._pTextInput = zwp_text_input_manager_v3_get_text_input( state._pTextInputManager, state._pSeat );
            zwp_text_input_v3_add_listener( state._pTextInput, &Internal::s_textInputListener, &state );
        }

        state._pSurface = wl_compositor_create_surface( state._pCompositor );
        wl_surface_add_listener( state._pSurface, &Internal::s_surfaceListener, &state );
        if ( state._pFractionalScaleManager != nullptr )
        {
            // 첫 commit 전에 만든다 — 컴포지터는 객체를 만들 때와 배율이 바뀔 때 `preferred_scale` 을 보낸다.
            state._pFractionalScale = wp_fractional_scale_manager_v1_get_fractional_scale( state._pFractionalScaleManager, state._pSurface );
            wp_fractional_scale_v1_add_listener( state._pFractionalScale, &Internal::s_fractionalScaleListener, &state );
        }
        state.createToplevel( "sw.engine" );
        applyTitle();
        applyMinimumClientSize();
        wl_surface_commit( state._pSurface );
        if ( state.waitForFirstConfigure() == false )
        {
            SW_LOG_ERROR_ID( "WaylandWindow.WaylandCompositorClosedConnection", "Wayland: the compositor closed the connection or did not configure the window in time" );
            destroy();
            return false;
        }
        if ( state._configuredWidth > 0 && state._configuredHeight > 0 )
        {
            _width  = static_cast<uint32>( state._configuredWidth );
            _height = static_cast<uint32>( state._configuredHeight );
        }
        if ( state._pShm != nullptr )
        {
            state._pCursorTheme   = wl_cursor_theme_load( nullptr, Internal::kCursorSize, state._pShm );
            state._pCursorSurface = wl_compositor_create_surface( state._pCompositor );
        }
        _bShouldClose = SW_FALSE;
        SW_LOG_INFO_ID( "WaylandWindow.NativeWaylandWindowCreated", "Native Wayland Window created successfully! (%#×%#)", _width, _height );
        // 없는 확장은 오류가 아니라 능력 차이다 — 소수 배율이 없으면 정수 배율을 쓰고, 포인터 잠금이 없으면 요청하는 쪽(입력 관리자)이 알린다.
        SW_LOG_INFO_ID( "WaylandWindow.WaylandExtensionsFractionalScale", "Wayland extensions: fractional scale %#, cursor shape %#, pointer constraints %#, relative pointer %#, text input %#", state._pFractionalScaleManager != nullptr ? "yes" : "no",
                        state._pCursorShapeManager != nullptr ? "yes" : "no", state._pPointerConstraints != nullptr ? "yes" : "no", state._pRelativePointerManager != nullptr ? "yes" : "no", state._pTextInputManager != nullptr ? "yes" : "no" );
        return true;
    }

    void WaylandWindow::destroy()
    {
        State& state = *_pState;
        state.dropDragOffer(); // 끌리는 중에 닫은 창의 제안도 놓는다(소개된 제안을 넘겨받은 것이라 아래가 놓지 않는다)
        state.dropIntroducedOffer();
        state.dropSelectionOffer();
        if ( state._pDataSource != nullptr )
            wl_data_source_destroy( state._pDataSource );
        if ( state._pDataDevice != nullptr )
            wl_data_device_destroy( state._pDataDevice );
        if ( state._pDataDeviceManager != nullptr )
            wl_data_device_manager_destroy( state._pDataDeviceManager );
        for ( const WaylandOutput& output : state._listOutput )
        {
            wl_output_destroy( output._pOutput );
        }
        state.releasePointer(); // 잠금 · 커서 모양 장치 · 상대 이동까지 놓는다. 쌓인 사건은 끝의 `state = State{}` 가 버린다
        state.releaseKeyboard();
        if ( state._pTextInput != nullptr )
            zwp_text_input_v3_destroy( state._pTextInput );
        if ( state._pTextInputManager != nullptr )
            zwp_text_input_manager_v3_destroy( state._pTextInputManager );
        if ( state._pCursorShapeManager != nullptr )
            wp_cursor_shape_manager_v1_destroy( state._pCursorShapeManager );
        if ( state._pRelativePointerManager != nullptr )
            zwp_relative_pointer_manager_v1_destroy( state._pRelativePointerManager );
        if ( state._pPointerConstraints != nullptr )
            zwp_pointer_constraints_v1_destroy( state._pPointerConstraints );
        if ( state._pFractionalScale != nullptr )
            wp_fractional_scale_v1_destroy( state._pFractionalScale );
        if ( state._pFractionalScaleManager != nullptr )
            wp_fractional_scale_manager_v1_destroy( state._pFractionalScaleManager );
        if ( state._pCursorSurface != nullptr )
            wl_surface_destroy( state._pCursorSurface );
        if ( state._pCursorTheme != nullptr )
            wl_cursor_theme_destroy( state._pCursorTheme );
        if ( state._pSeat != nullptr )
            wl_seat_destroy( state._pSeat );
        if ( state._pSubcompositor != nullptr )
            wl_subcompositor_destroy( state._pSubcompositor );
        xkb_state_unref( state._pXkbState );
        xkb_keymap_unref( state._pKeymap );
        xkb_context_unref( state._pXkbContext );
        state.releaseShell(); // 최상위 창 · 표면 · 셸 전역 · 연결
        state = State{};
    }

    bool WaylandWindow::processMessages()
    {
        State& state = *_pState;
        if ( state._pDisplay == nullptr )
            return _bShouldClose == SW_FALSE;

        if ( state.pollEvents() == false )
        {
            SW_LOG_ERROR_ID( "WaylandWindow.WaylandConnectionCompositorBroke", "Wayland: the connection to the compositor broke - closing the window" );
            return false;
        }
        state.pushDueKeyRepeats( MonotonicClock::now() );

        if ( state._bOutputsChanged )
        {
            state._bOutputsChanged = false;
            notifyMonitorsChanged();
        }

        // 놓은 파일 목록은 리스너 밖에서 읽는다(상대가 파이프에 쓰기를 기다린다). 읽은 뒤 제안을 놓는다.
        if ( state._bDropPending && state._pDragOffer != nullptr )
        {
            WindowFileDropEvent drop{ WindowFileDropPhase::Drop, state._dragX, state._dragY, {} };
            string              listText;
            // 버린 줄(다른 호스트 · 스킴)은 받는 쪽에 경로로 가지 않는다. 못 받았을 때 찍는 시한은 한 번 기다림(`kClipboardWaitMs`)이 아니라 전체 시한이다.
            const int64 timeoutMs = GenericWindow::kClipboardTransferTimeout.toMilliseconds();
            if ( WaylandWindowInternal::receiveOfferText( state._pDisplay, state._pDragOffer, WaylandWindowInternal::kMimeURIList, listText ) )
                (void)WindowFileDropEvent::parseURIList( listText, drop._listPath );
            else
                SW_LOG_WARNING_ID( "WaylandWindow.FileDropListIncomplete", "Wayland file drop: the source did not finish sending the file list within %# ms - nothing dropped", timeoutMs );
            state.dropDragOffer();
            state._listPendingFileDrop.push_back( std::move( drop ) );
        }
        vector<WindowFileDropEvent> listFileDrop;
        listFileDrop.swap( state._listPendingFileDrop );
        for ( const WindowFileDropEvent& fileDrop : listFileDrop )
        {
            dispatchFileDrop( fileDrop );
        }

        // 입력은 X11 과 같이 처리기(입력 관리자 · 에디터)에 하나씩 넘긴다.
        vector<WaylandQueuedInput> listInput;
        listInput.swap( state._listPendingInput );
        for ( const WaylandQueuedInput& queued : listInput )
        {
            if ( queued._bText )
            {
                dispatchTextInput( queued._textKind, queued._text );
                continue;
            }
            const PlatformInputEvent& input = queued._input;
            // 포커스는 처리기가 없어도 적는다(앱 루프의 프레임 페이싱이 읽는다). 뒤에 줄 선 글 · 포커스 바뀜은 처리기가 없어도 넘긴다.
            if ( input._kind == PlatformInputKind::FocusGained || input._kind == PlatformInputKind::FocusLost )
                setFocusState( input._kind == PlatformInputKind::FocusGained );
            dispatchPlatformInput( input );
        }

        const bool bResized = state._configuredWidth > 0 && state._configuredHeight > 0 &&
                              ( static_cast<uint32>( state._configuredWidth ) != _width || static_cast<uint32>( state._configuredHeight ) != _height );
        if ( bResized )
            notifyResized( static_cast<uint32>( state._configuredWidth ), static_cast<uint32>( state._configuredHeight ) );
        if ( state._bCloseRequested && _bRecreating == SW_FALSE )
        {
            state._bCloseRequested = false;
            if ( tryBeginClose() )
                return false;
        }
        return _bShouldClose == SW_FALSE;
    }

    void WaylandWindow::waitForMessages( uint32 timeoutMilliseconds )
    {
        State& state = *_pState;
        if ( state._pDisplay == nullptr )
            return;
        // `processMessages` 가 매 프레임 쌓인 것을 모두 처리하므로 큐는 비어 있다 — 소켓만 기다리고, 읽기는 다음 `processMessages` 가 한다.
        wl_display_flush( state._pDisplay );
        pollfd pollEntry{ wl_display_get_fd( state._pDisplay ), POLLIN, 0 };
        (void)poll( &pollEntry, 1, static_cast<int32>( timeoutMilliseconds ) );
    }

    void WaylandWindow::applyTextInputWanted( bool bWanted )
    {
        State& state            = *_pState;
        state._bTextInputWanted = bWanted;
        state.syncTextInput();
        if ( bWanted == false )
            state.clearComposition(); // X11 과 같다 - 끈 뒤 옛 조합이 남지 않는다
    }

    void WaylandWindow::applyTextInputArea( const WindowTextInputArea& area )
    {
        State& state         = *_pState;
        state._textInputArea = area;
        if ( state._bTextInputEnabled == false )
            return; // 켤 때 보낸다
        zwp_text_input_v3_set_cursor_rectangle( state._pTextInput, area._position._x, area._position._y, 1, area._lineHeight );
        zwp_text_input_v3_commit( state._pTextInput );
    }

    void WaylandWindow::applyWindowVisibility( bool bShow )
    {
        // 버퍼를 붙이기 전의 표면은 화면에 없다 — 만든 직후 · 내보내지 않는 무인 실행의 숨기기는 이미 지켜진다(첫 그림이 붙어야 매핑된다).
        // 이미 화면에 오른 창만 숨길 길이 없다: null 버퍼로 내리면 다시 올릴 때 새 configure 전에 렌더 스레드가 붙이는 버퍼가 규약 위반이다.
        if ( bShow == false && _pState->isOnAnyOutput() )
            SW_LOG_ERROR_ID( "WaylandWindow.WaylandNoWayClient", "Wayland has no way for a client to hide a mapped window - the window stays mapped" );
    }

    bool WaylandWindow::isVisible() const
    {
        return _pState->_bConfigured;
    }

    bool WaylandWindow::setDisplayMode( WindowDisplayMode mode, uint32 width, uint32 height )
    {
        State& state = *_pState;
        if ( state._pToplevel == nullptr )
            return false;
        _displayMode = mode;
        if ( mode == WindowDisplayMode::BorderlessFullscreen )
        {
            xdg_toplevel_set_fullscreen( state._pToplevel, nullptr ); // 크기는 다음 configure 가 준다
            wl_surface_commit( state._pSurface );
            return true;
        }
        xdg_toplevel_unset_fullscreen( state._pToplevel );
        wl_surface_commit( state._pSurface );
        // 창 모드의 크기는 클라이언트가 정한다 — 그 크기로 그린다고 알린다.
        clampToMinimumClientSize( width, height );
        notifyResized( width, height );
        return true;
    }

    void* WaylandWindow::getNativeHandle() const
    {
        return _pState->_pSurface;
    }

    void* WaylandWindow::getNativeDisplay() const
    {
        return _pState->_pDisplay;
    }

    float32 WaylandWindow::getContentScale() const
    {
        // 소수 배율을 알린 컴포지터는 그 값이 정답이다(wl_output 의 정수 배율은 올림한 값이라 소수 배율에서는 어긋난다).
        if ( _pState->_fractionalScale120 != 0 )
            return static_cast<float32>( _pState->_fractionalScale120 ) / WaylandWindowInternal::kFractionalScaleDenominator;
        // 소수 배율 프로토콜이 없는 컴포지터는 정상이다 — 정수 배율이 그 길이다.
        int32 scale = 1;
        for ( const WaylandOutput& output : _pState->_listOutput )
        {
            if ( output._bEntered && output._scale > scale )
                scale = output._scale;
        }
        return static_cast<float32>( scale );
    }

    bool WaylandWindow::tryGetMonitors( vector<WindowMonitor>& outListMonitor ) const
    {
        outListMonitor.clear();
        if ( _pState->_pDisplay == nullptr )
            return false;
        // 출력이 없는 컴포지터(모니터를 뺀 데스크톱 · 출력 없는 headless)는 정상이다 - 빈 목록을 돌려주고 값을 지어내지 않는다. 설정 화면은 스키마의 고정 선택지를 쓴다.
        for ( const WaylandOutput& output : _pState->_listOutput )
        {
            if ( output._size._x <= 0 || output._size._y <= 0 )
                continue; // `mode` 를 아직 받지 못했다
            WindowMonitor monitor;
            monitor._name           = output._name;
            monitor._area           = WindowMonitorRect{ output._position, output._size };
            monitor._workArea       = monitor._area; // xdg-shell 에는 작업 영역을 알리는 길이 없다 - 패널을 피하는 일은 컴포지터가 창을 놓을 때 한다
            monitor._contentScale   = static_cast<float32>( output._scale );
            monitor._listResolution = output._listResolution;
            monitor.normalizeResolutions();
            outListMonitor.push_back( std::move( monitor ) );
        }
        WindowMonitor::orderPrimaryFirst( outListMonitor ); // Wayland 에는 주 출력이 없다 - 첫 출력이다
        return true;
    }

    bool WaylandWindow::supportsFractionalScale() const
    {
        return _pState->_pFractionalScaleManager != nullptr;
    }

    bool WaylandWindow::supportsPointerLock() const
    {
        return _pState->_pPointerConstraints != nullptr && _pState->_pRelativePointerManager != nullptr && _pState->_pPointer != nullptr;
    }

    bool WaylandWindow::setPointerLock( WindowPointerLock lock )
    {
        State& state = *_pState;
        if ( lock == state._pointerLock )
            return true;
        state.releasePointerConstraint();
        if ( lock == WindowPointerLock::Released )
            return true;
        // 가둠은 상대 이동이 필요 없다 — 잠금만 상대 포인터를 요구한다(잠긴 포인터는 움직임이 오지 않는다).
        const bool bSupported = lock == WindowPointerLock::Locked ? supportsPointerLock() : ( state._pPointerConstraints != nullptr && state._pPointer != nullptr );
        if ( bSupported == false )
            return false;
        state._pointerLock = lock;
        WaylandWindowInternal::createPointerConstraint( state );
        wl_display_flush( state._pDisplay );
        return true;
    }

    WindowFileDropSupport WaylandWindow::getFileDropSupport() const
    {
        return _pState->_pDataDevice != nullptr ? WindowFileDropSupport::Hover : WindowFileDropSupport::None;
    }

    bool WaylandWindow::supportsClipboard() const
    {
        return _pState->_pDataDevice != nullptr;
    }

    bool WaylandWindow::readClipboardText( string& outText )
    {
        using Internal = WaylandWindowInternal;
        State& state   = *_pState;
        if ( state._pDataSource != nullptr )
        {
            outText = state._clipboardText; // 우리가 주인이다 — 컴포지터를 거치지 않는다
            return true;
        }
        const utf8* pMime = state._bSelectionHasUTF8 ? Internal::kMimeUTF8 : ( state._bSelectionHasPlain ? Internal::kMimePlain : nullptr );
        if ( state._pSelectionOffer == nullptr || pMime == nullptr )
            return false; // 선택이 없거나 글 형식이 없다(이미지 등)

        string     bytes;
        const bool bCompleted = Internal::receiveOfferText( state._pDisplay, state._pSelectionOffer, pMime, bytes );
        if ( bCompleted == false )
        {
            SW_LOG_WARNING_ID( "WaylandWindow.WaylandClipboardOwnerDid", "Wayland clipboard: the owner did not finish sending within %# ms (%# bytes received) - nothing pasted",
                               GenericWindow::kClipboardTransferTimeout.toMilliseconds(), static_cast<uint64>( bytes.size() ) ); // 전체 시한이다
            return false;
        }
        outText = std::move( bytes );
        return true;
    }

    bool WaylandWindow::writeClipboardText( string_view text )
    {
        using Internal = WaylandWindowInternal;
        State& state   = *_pState;
        // 선택을 내놓으려면 사용자 입력에서 온 일련번호가 있어야 한다(컴포지터가 거절한다).
        // 데이터 장치는 관리자가 있을 때만 만들어진다(`initializeWindow`) — 장치 하나로 둘을 본다.
        if ( state._pDataDevice == nullptr || state._inputSerial == 0 )
            return false;
        wl_data_source* const pSource = wl_data_device_manager_create_data_source( state._pDataDeviceManager );
        wl_data_source_add_listener( pSource, &Internal::s_dataSourceListener, &state );
        wl_data_source_offer( pSource, Internal::kMimeUTF8 );
        wl_data_source_offer( pSource, Internal::kMimePlain );
        // 이전 원천은 컴포지터가 `cancelled` 로 알려 콜백이 지운다(현재 원천이 아니라 글을 건드리지 않는다).
        state._pDataSource = pSource;
        state._clipboardText.assign( text.data(), text.size() );
        wl_data_device_set_selection( state._pDataDevice, pSource, state._inputSerial );
        wl_display_flush( state._pDisplay );
        return true;
    }

    bool WaylandWindow::supportsCursorShape() const
    {
        return _pState->_pCursorShapeDevice != nullptr;
    }

    bool WaylandWindow::setCursorShape( CursorShape shape )
    {
        State& state       = *_pState;
        state._cursorShape = shape;
        if ( state._pCursorShapeDevice == nullptr )
            return false;
        // 숨긴 동안과 포인터가 들어오기 전에는 일련번호가 없거나 보이면 안 된다 — 기억만 하고 들어올 때(`onPointerEnter`) · 보일 때(`setCursorVisible`) 적용한다.
        if ( state._bCursorVisible && state._pointerSerial != 0 )
        {
            wp_cursor_shape_device_v1_set_shape( state._pCursorShapeDevice, state._pointerSerial, WaylandWindowInternal::mapCursorShape( shape ) );
            wl_display_flush( state._pDisplay );
        }
        return true;
    }

    bool WaylandWindow::setCursorVisible( bool bVisible )
    {
        State& state          = *_pState;
        state._bCursorVisible = bVisible;
        if ( state._pPointer == nullptr || state._pointerSerial == 0 )
            return true; // 포인터가 들어올 때(`onPointerEnter`) 적용한다
        if ( bVisible == false )
        {
            wl_pointer_set_cursor( state._pPointer, state._pointerSerial, nullptr, 0, 0 );
            return true;
        }
        if ( state._pCursorShapeDevice != nullptr )
        {
            wp_cursor_shape_device_v1_set_shape( state._pCursorShapeDevice, state._pointerSerial, WaylandWindowInternal::mapCursorShape( state._cursorShape ) );
            return true;
        }
        wl_cursor* const pCursor        = state._pCursorTheme != nullptr ? wl_cursor_theme_get_cursor( state._pCursorTheme, "left_ptr" ) : nullptr;
        const bool       bNoCursorImage = pCursor == nullptr || pCursor->image_count == 0 || state._pCursorSurface == nullptr;
        if ( bNoCursorImage )
            return false; // 커서 테마가 없다 — 호출 쪽이 알린다
        wl_cursor_image* const pImage  = pCursor->images[0];
        wl_buffer* const       pBuffer = wl_cursor_image_get_buffer( pImage );
        wl_pointer_set_cursor( state._pPointer, state._pointerSerial, state._pCursorSurface, static_cast<int32>( pImage->hotspot_x ), static_cast<int32>( pImage->hotspot_y ) );
        wl_surface_attach( state._pCursorSurface, pBuffer, 0, 0 );
        wl_surface_damage( state._pCursorSurface, 0, 0, static_cast<int32>( pImage->width ), static_cast<int32>( pImage->height ) );
        wl_surface_commit( state._pCursorSurface );
        return true;
    }

    void WaylandWindow::applyMinimumClientSize()
    {
        if ( _pState->_pToplevel != nullptr )
            xdg_toplevel_set_min_size( _pState->_pToplevel, static_cast<int32>( _minClientWidth ), static_cast<int32>( _minClientHeight ) );
    }

    void WaylandWindow::applyTitle()
    {
        if ( _pState->_pToplevel != nullptr )
            xdg_toplevel_set_title( _pState->_pToplevel, getTitle() );
    }
} // namespace sw
#endif
