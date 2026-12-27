#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Container/EnumArray.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Input/Core/InputKeyTable.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Device/KeyboardDevice.h"
#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Input/Windows/XInputGamepadBackend.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Platform/Window/NativeWindowEvent.h"

#include <imm.h>

#pragma comment( lib, "imm32.lib" )

namespace sw
{
    namespace
    {
        constexpr UINT   kRawInputFailed          = static_cast<UINT>( -1 ); ///< `GetRawInputData` 의 실패 반환값
        constexpr uint32 kFirstPrintableCodepoint = 32;
        constexpr int32  kKeyDownStateBit         = 0x8000; ///< `GetKeyState` 의 눌림 비트

        /**
         * @brief 커서 모양의 Win32 표준 커서 자원 번호(`IDC_*`)입니다.
         * @details `IDC_*` 는 `MAKEINTRESOURCE` 포인터라 constexpr 표에 못 담아 WinUser.h 의 번호를 적고 쓰는 곳에서 `MAKEINTRESOURCEW` 로 바꾼다.
         */
        constexpr auto kArrWin32CursorID = EnumArray<CursorShape, WORD>::makeKeyed( {
            {           CursorShape::Arrow, 32512}, // IDC_ARROW
            {            CursorShape::Hand, 32649}, // IDC_HAND
            {        CursorShape::TextBeam, 32513}, // IDC_IBEAM
            {CursorShape::ResizeHorizontal, 32644}, // IDC_SIZEWE
            {  CursorShape::ResizeVertical, 32645}, // IDC_SIZENS
            {      CursorShape::NotAllowed, 32648}, // IDC_NO
        } );

        /**
         * @brief 마우스 메시지의 lParam 에서 클라이언트 좌표를 꺼냅니다. 좌표는 부호 있는 16 비트입니다(창 밖 캡처 중에는 음수).
         * @details 장치에 직접 적지 않는다. 장치 상태는 `beginFrame` 이 큐를 재생할 때만 바뀐다. lParam 0 을 "좌표 없음" 으로 보지
         *          않는다. (0, 0) 은 창 왼쪽 위 픽셀이라는 정당한 좌표이기 때문이다.
         */
        void readMouseEventPosition( LPARAM lParam, int32& outX, int32& outY )
        {
            outX = static_cast<int32>( static_cast<int16>( LOWORD( lParam ) ) );
            outY = static_cast<int32>( static_cast<int16>( HIWORD( lParam ) ) );
        }

        /**
         * @brief 마우스 잠금 영역을 화면 좌표로 구합니다(클라이언트 영역이며, 서브 사각형이 있으면 그 안).
         * @details `applyMouseLockMode` 의 ClipCursor 와 가운데 고정의 되돌림이 같은 사각형을 봐야 한다. 둘이 따로 계산하면 서브 사각형을
         *          쓸 때 되돌림이 클립 밖 좌표를 가리킨다.
         * @param outClientTopLeft 잠금 영역의 왼쪽 위 좌표입니다(클라이언트 좌표).
         */
        bool tryComputeLockRect( const MouseDevice& mouse, HWND pHwnd, RECT& outScreenRect, POINT& outClientTopLeft )
        {
            RECT clientRect{};
            if ( GetClientRect( pHwnd, &clientRect ) == FALSE )
                return false;
            POINT ptTopLeft{ clientRect.left, clientRect.top };
            POINT ptBottomRight{ clientRect.right, clientRect.bottom };
            ClientToScreen( pHwnd, &ptTopLeft );
            ClientToScreen( pHwnd, &ptBottomRight );

            outScreenRect    = RECT{ ptTopLeft.x, ptTopLeft.y, ptBottomRight.x, ptBottomRight.y };
            outClientTopLeft = POINT{ 0, 0 };
            if ( mouse.hasClipSubRect() )
            {
                int32 subL{ 0 };
                int32 subT{ 0 };
                int32 subR{ 0 };
                int32 subB{ 0 };
                mouse.getClipSubRect( subL, subT, subR, subB );
                outScreenRect    = RECT{ ptTopLeft.x + subL, ptTopLeft.y + subT, ptTopLeft.x + subR, ptTopLeft.y + subB };
                outClientTopLeft = POINT{ subL, subT };
            }
            return true;
        }

        /**
         * @brief WM_CHAR 의 UTF-16 코드 유닛 하나를 UTF-8 글자로 바꿉니다. 글자가 아직 완성되지 않았거나 제어 문자면 빈 문자열입니다.
         * @details BMP 밖 글자(이모지, 확장 한자)는 높은 서로게이트와 낮은 서로게이트, 두 개의 WM_CHAR 로 온다. 높은 반쪽은 다음 WM_CHAR 까지
         *          @p pendingHighSurrogate 에 보관했다가 짝과 합쳐 한 글자(UTF-8 4 바이트)로 보낸다. 짝 없는 반쪽은 U+FFFD 한 글자로 처리한다
         *          (`StringUtil::utf16ToUTF8` 과 같은 규칙).
         */
        string decodeCharMessage( uint32 codeUnit, uint16& pendingHighSurrogate )
        {
            const uint32 highSurrogate    = pendingHighSurrogate;
            const bool   bIsHighSurrogate = CharUtil::isHighSurrogate( codeUnit );
            const bool   bIsLowSurrogate  = CharUtil::isLowSurrogate( codeUnit );
            pendingHighSurrogate          = bIsHighSurrogate ? static_cast<uint16>( codeUnit ) : uint16{ 0 };

            string text;
            uint32 codepoint = codeUnit;
            if ( highSurrogate != 0 && bIsLowSurrogate )
                codepoint = CharUtil::combineSurrogatePair( highSurrogate, codeUnit );
            else if ( highSurrogate != 0 )
                StringUtil::appendUTF8( text, CharUtil::kReplacementCodepoint ); // 짝을 잃은 앞 반쪽
            else if ( bIsLowSurrogate )
                codepoint = CharUtil::kReplacementCodepoint;

            const bool bIsText = bIsHighSurrogate == false && ( codepoint >= kFirstPrintableCodepoint || codepoint == '\t' || codepoint == '\n' || codepoint == '\r' );
            if ( bIsText )
                StringUtil::appendUTF8( text, codepoint );
            return text;
        }

        /**
         * @brief 활성 창의 IME 조합 중인 문자열을 UTF-8 로 읽습니다.
         * @details `ImmGetCompositionStringW` 가 알린 바이트 수만큼 버퍼를 잡는다 - 예전 256 자 고정 버퍼는 그보다 긴 조합(일본어 문장 변환)을 통째로 버렸다.
         * @return 읽었으면 true 입니다(빈 조합 문자열도 읽은 것입니다). 활성 창 · IME 컨텍스트가 없으면 false 입니다.
         */
        [[nodiscard]] bool readIMEComposition( LPARAM lParam, string& outUTF8 )
        {
            const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
            GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
            if ( pWindow == nullptr )
                return false;
            HWND pHwnd = static_cast<HWND>( pWindow->tryGetWin32Handle() );
            if ( pHwnd == nullptr || ( lParam & GCS_COMPSTR ) == 0 )
                return false;
            HIMC hImc = ImmGetContext( pHwnd );
            if ( hImc == nullptr )
                return false;

            // 반환값은 바이트 수이고 버퍼는 와이드 문자 배열이다.
            bool       bRead = false;
            const LONG size  = ImmGetCompositionStringW( hImc, GCS_COMPSTR, nullptr, 0 );
            if ( size == 0 )
            {
                outUTF8.clear(); // 글자를 다 지운 조합이다 - 위젯이 비운다
                bRead = true;
            }
            else if ( size > 0 )
            {
                wstring    composition( static_cast<size_t>( size ) / sizeof( utf16 ), L' ' );
                const LONG written = ImmGetCompositionStringW( hImc, GCS_COMPSTR, composition.data(), static_cast<DWORD>( size ) );
                if ( written >= 0 )
                {
                    composition.resize( static_cast<size_t>( written ) / sizeof( utf16 ) );
                    outUTF8 = StringUtil::utf16ToUTF8( composition.c_str() );
                    bRead   = true;
                }
            }
            ImmReleaseContext( pHwnd, hImc );
            return bRead;
        }

        /**
         * @brief 원시 마우스 입력(HID 일반 데스크톱 · 마우스)을 등록하거나 해제하고, 마우스 장치에 원시 원천이 있는지 선언합니다.
         * @details 잠금이 걸린 동안만 등록한다 — 풀린 커서는 OS 가속이 붙은 위치(WM_MOUSEMOVE)가 맞다. 언리얼은 `HighPrecisionMouseMode`
         *          에서, 유니티 Input System 은 늘 Raw Input 을 쓴다. 대상 창은 nullptr(키보드 포커스를 따른다)이다 — `RIDEV_REMOVE` 는
         *          대상 창이 있으면 실패하고, 포커스 밖 창은 어차피 받지 않는다. 레거시 메시지(`RIDEV_NOLEGACY`)는 끄지 않는다(버튼 · 위치가 그 길이다).
         *          등록이 실패하면 오류를 남기고 원천을 켜지 않는다 — 장치가 원시 원천 없이 위치 차이를 쓰는 것이 그 상태의 뜻이다.
         *          등록이 성공해도 원천은 첫 원시 보고가 와야 확정된다(`MouseDevice::getMovementDelta`) — 보고 없이 커서만 옮기는 환경(원격 제어 · 터치)에서 시선이 멈추지 않게.
         */
        void setRawMouseInput( MouseDevice& mouse, bool bEnable, optional<int2>& inoutLastAbsolute )
        {
            if ( mouse.isRawMotionSource() == bEnable )
                return;
            constexpr USHORT     kHidUsagePageGenericDesktop = 0x01;
            constexpr USHORT     kHidUsageMouse              = 0x02;
            const RAWINPUTDEVICE device{ kHidUsagePageGenericDesktop, kHidUsageMouse, bEnable ? 0u : static_cast<DWORD>( RIDEV_REMOVE ), nullptr };
            if ( RegisterRawInputDevices( &device, 1, sizeof( RAWINPUTDEVICE ) ) == FALSE )
            {
                SW_LOG_ERROR_ID( "InputSubsystem.RawMouseRegistration", "RegisterRawInputDevices(%#) failed (error %#) - mouse look keeps reading cursor positions", bEnable ? "add" : "remove",
                                 static_cast<uint32>( GetLastError() ) );
                return;
            }
            mouse.setRawMotionSource( bEnable );
            inoutLastAbsolute = nullopt; // 다음 등록의 첫 절대 보고가 지난 잠금의 좌표에서 이동을 재지 않게 한다
        }

        /** @brief 활성 창이 마우스를 붙잡게 합니다(창 밖으로 끌어도 뗌이 도착한다). */
        void captureMouseOnActiveWindow()
        {
            const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
            GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
            if ( pWindow == nullptr )
                return;
            HWND pHwnd = static_cast<HWND>( pWindow->tryGetWin32Handle() );
            if ( pHwnd != nullptr )
                SetCapture( pHwnd );
        }
    } // namespace

    void InputSubsystem::onNativeWindowEvent( const NativeWindowEvent& event )
    {
        processNativeEvent( event );
    }

    // 긴 케이스(글자 조합 · IME · 마우스 붙잡기)는 함수로 뺐다. 남은 것은 메시지마다 짧은 switch 디스패처이고,
    // 포인터 · 포커스 훅이 InputSubsystem 의 비공개 멤버라 케이스를 밖으로 더 뺄 수 없어 나누지 않는다.
    void InputSubsystem::processNativeEvent( const NativeWindowEvent& event )
    {
        switch ( event._message )
        {
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN:
            {
                const Key key = InputKeyTable::mapWin32VirtualKey( event._wParam, event._lParam );
                if ( event._wParam == VK_MENU )
                    onPlatformAltChanged( true );
                postRawEvent( RawInputEvent::makeKeyDown( key, static_cast<uint16>( event._wParam ) ) ); // 반복(lParam 30 번 비트)은 `beginFrame` 이 키 상태로 가른다
                break;
            }
            case WM_KEYUP:
            case WM_SYSKEYUP:
            {
                const Key key = InputKeyTable::mapWin32VirtualKey( event._wParam, event._lParam );
                if ( event._wParam == VK_MENU )
                    onPlatformAltChanged( false );
                postRawEvent( RawInputEvent::makeKeyUp( key, static_cast<uint16>( event._wParam ) ) );
                break;
            }
            case WM_INPUT:
            {
                HRAWINPUT hRawInput = reinterpret_cast<HRAWINPUT>( event._lParam );
                RAWINPUT  rawInput{};
                UINT      size = sizeof( RAWINPUT );
                if ( GetRawInputData( hRawInput, RID_INPUT, &rawInput, &size, sizeof( RAWINPUTHEADER ) ) != kRawInputFailed )
                {
                    // 등록은 잠금이 맡는다(`setRawMouseInput`). 버튼 · 휠만 담은 보고(이동 0)는 레거시 메시지가 이미 낸다.
                    if ( rawInput.header.dwType == RIM_TYPEMOUSE )
                    {
                        const RAWMOUSE& mouse  = rawInput.data.mouse;
                        const float2    motion = Win32RawMouseUtil::readMotion( mouse, Win32RawMouseUtil::getAbsoluteArea( mouse ), _lastRawMouseAbsolute );
                        if ( motion._x != 0.0f || motion._y != 0.0f )
                        {
                            _rawMouseEventCount.add();
                            postRawEvent( RawInputEvent::makeMouseRawDelta( motion._x, motion._y ) );
                        }
                    }
                }
                break;
            }
            case WM_LBUTTONDOWN:
            case WM_RBUTTONDOWN:
            case WM_MBUTTONDOWN:
            case WM_XBUTTONDOWN:
            {
                const optional<MouseButton> btn = InputKeyTable::mapWin32MouseButton( event._message, event._wParam );
                if ( btn.has_value() )
                {
                    // 클라이언트 영역의 누름만 여기로 온다(제목 표시줄과 X 는 WM_NCLBUTTONDOWN). 포커스를 잃었다 돌아온 뒤 잠금을 다시 잡는 지점이다.
                    // 잠금을 건 그 누름은 게임에 넘기지 않는다(짝인 뗌도 아래에서 삼킨다).
                    if ( onPlatformPointerPressed( *btn ) )
                        break;

                    int32 mouseX = 0;
                    int32 mouseY = 0;
                    readMouseEventPosition( event._lParam, mouseX, mouseY );

                    captureMouseOnActiveWindow();

                    postRawEvent( RawInputEvent::makeMouseButtonDown( *btn, mouseX, mouseY ) );
                }
                break;
            }
            case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDBLCLK:
            case WM_XBUTTONDBLCLK:
            {
                const optional<MouseButton> btn = InputKeyTable::mapWin32MouseButton( event._message, event._wParam );
                if ( btn.has_value() && isMouseButtonConsumed( *btn ) == false )
                {
                    int32 mouseX = 0;
                    int32 mouseY = 0;
                    readMouseEventPosition( event._lParam, mouseX, mouseY );
                    postRawEvent( RawInputEvent::makeMouseDoubleClick( *btn, mouseX, mouseY ) );
                }
                break;
            }
            case WM_LBUTTONUP:
            case WM_RBUTTONUP:
            case WM_MBUTTONUP:
            case WM_XBUTTONUP:
            {
                const optional<MouseButton> btn = InputKeyTable::mapWin32MouseButton( event._message, event._wParam );
                if ( btn.has_value() )
                {
                    int32 mouseX = 0;
                    int32 mouseY = 0;
                    readMouseEventPosition( event._lParam, mouseX, mouseY );

                    const bool bNoMouseButtonHeld = ( GetKeyState( VK_LBUTTON ) & kKeyDownStateBit ) == 0 && ( GetKeyState( VK_RBUTTON ) & kKeyDownStateBit ) == 0 && ( GetKeyState( VK_MBUTTON ) & kKeyDownStateBit ) == 0;
                    if ( bNoMouseButtonHeld )
                        ReleaseCapture();

                    if ( onPlatformPointerReleased( *btn ) )
                        break; // 잠금을 건 누름의 짝이다. 누름을 삼켰으니 뗌도 게임에 전달하지 않는다

                    postRawEvent( RawInputEvent::makeMouseButtonUp( *btn, mouseX, mouseY ) );
                }
                break;
            }
            case WM_MOUSEMOVE:
            {
                int32 mouseX = 0;
                int32 mouseY = 0;
                readMouseEventPosition( event._lParam, mouseX, mouseY );

                // 포인터가 창 안으로 들어온 첫 이동이다. 이탈 알림을 요청해 둬야 WM_MOUSELEAVE 가 온다. 요청하지 않으면
                // `isPointerInside()` 가 늘 false 다.
                // `_bTrackingPointerLeave` 는 창 메시지 펌프(창을 만든 메인 스레드, `App::run` → `processMessages`)에서만 닿는다. 검사와 표시는 `exchange` 한 번이라
                // 다른 스레드에서 와도 요청이 겹치지 않는다. 요청이 실패하면 표시를 되돌려 다음 이동에서 다시 요청한다.
                SW_ASSERT( engine::isOnPoolWorker() == false );
                const HWND hTrackWnd = static_cast<HWND>( event.findWin32Window() );
                if ( hTrackWnd != nullptr && _bTrackingPointerLeave.exchange( true ) == false )
                {
                    TRACKMOUSEEVENT trackEvent{};
                    trackEvent.cbSize    = sizeof( TRACKMOUSEEVENT );
                    trackEvent.dwFlags   = TME_LEAVE;
                    trackEvent.hwndTrack = hTrackWnd;
                    if ( TrackMouseEvent( &trackEvent ) == FALSE )
                        _bTrackingPointerLeave = false;
                    postWindowStateEvent( RawInputEvent::makePointerCrossing( true ) );
                }
                postRawEvent( RawInputEvent::makeMouseMove( mouseX, mouseY ) );
                break;
            }
            case WM_MOUSELEAVE:
            {
                _bTrackingPointerLeave = false;
                postWindowStateEvent( RawInputEvent::makePointerCrossing( false ) );
                break;
            }
            case WM_MOUSEWHEEL:
            {
                const float32 delta = static_cast<float32>( GET_WHEEL_DELTA_WPARAM( event._wParam ) ) / static_cast<float32>( WHEEL_DELTA );
                postRawEvent( RawInputEvent::makeMouseWheel( delta ) );
                break;
            }
            case WM_MOUSEHWHEEL:
            {
                const float32 delta = static_cast<float32>( GET_WHEEL_DELTA_WPARAM( event._wParam ) ) / static_cast<float32>( WHEEL_DELTA );
                postRawEvent( RawInputEvent::makeMouseHorizontalWheel( delta ) );
                break;
            }
            case WM_CHAR:
            {
                if ( event._wParam == 0 || event._wParam >= CharUtil::kSurrogatePairFirst )
                    break;
                const string text = decodeCharMessage( static_cast<uint32>( event._wParam ), _pendingHighSurrogate );
                if ( text.empty() == false )
                    postRawEvent( RawInputEvent::makeTextInput( text ) );
                break;
            }
            case WM_IME_COMPOSITION:
            {
                string composition;
                if ( readIMEComposition( event._lParam, composition ) )
                    postTextComposition( composition );
                break;
            }
            case WM_IME_ENDCOMPOSITION:
            {
                // 취소(Esc)는 빈 조합을 알리지 않고 이것만 온다. 확정이면 이어 오는 WM_CHAR 가 글을 넣는다.
                postTextComposition( string_view{} );
                break;
            }
            // 포커스: OS 쪽 일(커서 가두기와 풀기)은 지금 하고, 장치 상태 리셋은 큐 순서 안에서 한다(`beginFrame` 참고).
            // 커서 풀기를 미루면 다음 프레임이 오기 전까지 다른 창에서도 커서가 갇혀 있다. 포커스를 얻어도 잠금은 다시 걸지 않는다.
            // 제목 표시줄이나 X 를 눌러 활성화한 사용자가 그 버튼까지 커서를 가져갈 수 있어야 하기 때문이다(클라이언트를 누르면 다시 잡는다).
            case WM_SETFOCUS:
            {
                onPlatformFocusChanged( true );
                postWindowStateEvent( RawInputEvent::makeFocusChange( true ) );
                break;
            }
            case WM_KILLFOCUS:
            {
                onPlatformFocusChanged( false );
                postWindowStateEvent( RawInputEvent::makeFocusChange( false ) );
                break;
            }
            case WM_SIZE:
            case WM_MOVE:
            case WM_DISPLAYCHANGE:
            {
                syncMouseLock(); // 클립 사각형을 새 창 위치로 다시 측정한다(DPI 변경은 SetWindowPos 를 거쳐 여기로 온다)
                break;
            }
            case WM_ACTIVATE:
            {
                const bool bGained = ( LOWORD( event._wParam ) != WA_INACTIVE );
                onPlatformFocusChanged( bGained );
                postWindowStateEvent( RawInputEvent::makeFocusChange( bGained ) );
                break;
            }
            default:
            {
                break;
            }
        }
    }

    void InputSubsystem::pollPlatform()
    {
        if ( _pKeyboard != nullptr )
        {
            uint32                          count{ 0 };
            const InputKeyTable::VkKeyPair* pTable = InputKeyTable::getWin32PollKeyTable( count );
            for ( uint32 eventIndex = 0; eventIndex < count; ++eventIndex )
            {
                _pKeyboard->setKeyDown( pTable[eventIndex]._key, ( GetAsyncKeyState( pTable[eventIndex]._vk ) & kKeyDownStateBit ) != 0 );
            }
        }

        if ( _pMouse != nullptr )
        {
            // 잠금을 다시 잡느라 삼킨 버튼은 떼어질 때까지 눌리지 않은 것으로 둔다(메시지 경로와 같은 규칙).
            struct PolledButton
            {
                MouseButton _button;
                int32       _virtualKey;
            };
            static constexpr PolledButton kArrPolledButton[]{
                {  MouseButton::Left,  VK_LBUTTON},
                { MouseButton::Right,  VK_RBUTTON},
                {MouseButton::Middle,  VK_MBUTTON},
                {    MouseButton::X1, VK_XBUTTON1},
                {    MouseButton::X2, VK_XBUTTON2}
            };
            for ( const PolledButton& polled : kArrPolledButton )
            {
                const bool bDown = isMouseButtonConsumed( polled._button ) == false && ( GetAsyncKeyState( polled._virtualKey ) & kKeyDownStateBit ) != 0;
                _pMouse->setButtonDown( polled._button, bDown );
            }

            POINT cursorPoint{};
            if ( GetCursorPos( &cursorPoint ) )
            {
                const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
                GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
                if ( pWindow != nullptr )
                {
                    HWND pHwnd = static_cast<HWND>( pWindow->tryGetWin32Handle() );
                    if ( pHwnd != nullptr )
                        ScreenToClient( pHwnd, &cursorPoint );
                }
                _pMouse->setPosition( static_cast<int32>( cursorPoint.x ), static_cast<int32>( cursorPoint.y ) );
            }
        }
    }

    void InputSubsystem::registerPlatformGamepads()
    {
        // 슬롯 수, 0번 캐시, 연결 콜백은 엔진 정책이라 기반 클래스가 맡는다. 여기서 정하는 것은 XInput 이라는 것과,
        // 칸들이 XInput 패드 · HID 패드를 나눠 쥐는 데 함께 드는 하드웨어 표 하나다.
        registerGamepadSlots<XInputGamepadBackend>( make_shared<PadClaimTracker>() );
    }

    void InputSubsystem::setCursorVisiblePlatform( bool bVisible )
    {
        Win32CursorUtil::setCursorVisible( bVisible );
    }

    void InputSubsystem::applyCursorShapePlatform()
    {
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        HWND                             pHwnd       = pWindow != nullptr ? static_cast<HWND>( pWindow->tryGetWin32Handle() ) : nullptr;
        if ( pHwnd == nullptr )
            return;
        const LPCWSTR pCursorName = MAKEINTRESOURCEW( kArrWin32CursorID[_cursorShape] );
        // 창 클래스 커서를 바꾼다 — 마우스가 움직일 때마다 `DefWindowProc` 의 WM_SETCURSOR 가 그 커서로 되돌리므로 `SetCursor` 만으로는 다음 이동에 사라진다.
        HCURSOR pCursor = LoadCursorW( nullptr, pCursorName );
        SetClassLongPtrW( pHwnd, GCLP_HCURSOR, reinterpret_cast<LONG_PTR>( pCursor ) );
        SetCursor( pCursor );
    }

    void InputSubsystem::applyMouseLockMode()
    {
        if ( _pMouse == nullptr )
            return;

        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pWindow == nullptr )
            return;

        HWND pHwnd = static_cast<HWND>( pWindow->tryGetWin32Handle() );
        // 전경이 아닌 창은 커서를 가두지 않는다. ClipCursor 는 화면 전체에 걸리기 때문이다.
        if ( pHwnd == nullptr || GetForegroundWindow() != pHwnd )
        {
            releaseMouseLockMode();
            return;
        }

        RECT  clipRect{};
        POINT clientTopLeft{};
        if ( tryComputeLockRect( *_pMouse, pHwnd, clipRect, clientTopLeft ) == false )
            return;

        ClipCursor( &clipRect );
        setRawMouseInput( *_pMouse, true, _lastRawMouseAbsolute ); // 잠금의 상대 이동은 원시 입력이다(감사 P-1) — 가속 · 가장자리 · 가운데 되돌림을 타지 않는다

        if ( _pMouse->getLockMode() == MouseLockMode::LockedInCenter )
            recenterLockedCursorPlatform();
    }

    void InputSubsystem::recenterLockedCursorPlatform()
    {
        if ( _pMouse == nullptr || _pMouse->getLockMode() != MouseLockMode::LockedInCenter )
            return;

        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pWindow == nullptr )
            return;
        HWND pHwnd = static_cast<HWND>( pWindow->tryGetWin32Handle() );
        // 다른 창을 쓰는 동안 커서를 빼앗지 않는다.
        if ( pHwnd == nullptr || GetForegroundWindow() != pHwnd )
            return;

        RECT  lockRect{};
        POINT clientTopLeft{};
        if ( tryComputeLockRect( *_pMouse, pHwnd, lockRect, clientTopLeft ) == false )
            return;

        const int32 halfWidth  = static_cast<int32>( lockRect.right - lockRect.left ) / 2;
        const int32 halfHeight = static_cast<int32>( lockRect.bottom - lockRect.top ) / 2;
        const int2  clientCenter{ static_cast<int32>( clientTopLeft.x ) + halfWidth, static_cast<int32>( clientTopLeft.y ) + halfHeight };
        if ( _pMouse->getPosition() == clientCenter )
            return;

        SetCursorPos( static_cast<int32>( lockRect.left ) + halfWidth, static_cast<int32>( lockRect.top ) + halfHeight );
        // 되돌림은 사용자가 움직인 것이 아니다. 이번 프레임 델타는 그대로 두고 기준점만 옮긴다. SetCursorPos 가 만드는
        // WM_MOUSEMOVE(가운데)는 다음 프레임에 델타 0 으로 들어온다.
        _pMouse->setPositionWithoutDelta( clientCenter._x, clientCenter._y );
    }

    void InputSubsystem::releaseMouseLockMode()
    {
        ClipCursor( nullptr );
        if ( _pMouse != nullptr )
            setRawMouseInput( *_pMouse, false, _lastRawMouseAbsolute );
    }

    bool InputSubsystem::isWindowFocusedPlatform() const
    {
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        HWND                             pHwnd       = pWindow != nullptr ? static_cast<HWND>( pWindow->tryGetWin32Handle() ) : nullptr;
        if ( pHwnd == nullptr )
            return _bWindowFocused == SW_TRUE;
        return GetForegroundWindow() == pHwnd;
    }

    void InputSubsystem::disableWindowsAccessibilityShortcuts()
    {
        SW_ASSERT( engine::isOnPoolWorker() == false ); // 검사 뒤 채우기 — 입력 설정은 메인 스레드 전용이다(`InputSubsystem` 의 다른 메서드와 같다)
        if ( _bAccessibilityShortcutsDisabled == SW_TRUE )
            return;
        // 바꾸는 것은 dwFlags 뿐이다 — 끄기 전 dwFlags 만 적어 두고, 되돌릴 때 그 사이 사용자가 바꾼 다른 칸(필터 키 시간 …)은 그대로 둔다.
        STICKYKEYS stickyKeys{ sizeof( STICKYKEYS ), 0 };
        SystemParametersInfoW( SPI_GETSTICKYKEYS, sizeof( STICKYKEYS ), &stickyKeys, 0 );
        _arrSavedAccessibilityFlags[0] = stickyKeys.dwFlags;
        if ( ( stickyKeys.dwFlags & SKF_STICKYKEYSON ) == 0 ) // 사용자가 켠 기능은 그대로 둔다 — 단축키만 끈다(감사 P-11, 언리얼 FWindowsApplication 과 같다)
            stickyKeys.dwFlags &= static_cast<DWORD>( ~SKF_HOTKEYACTIVE );
        SystemParametersInfoW( SPI_SETSTICKYKEYS, sizeof( STICKYKEYS ), &stickyKeys, 0 );

        TOGGLEKEYS toggleKeys{ sizeof( TOGGLEKEYS ), 0 };
        SystemParametersInfoW( SPI_GETTOGGLEKEYS, sizeof( TOGGLEKEYS ), &toggleKeys, 0 );
        _arrSavedAccessibilityFlags[1] = toggleKeys.dwFlags;
        if ( ( toggleKeys.dwFlags & TKF_TOGGLEKEYSON ) == 0 )
            toggleKeys.dwFlags &= static_cast<DWORD>( ~TKF_HOTKEYACTIVE );
        SystemParametersInfoW( SPI_SETTOGGLEKEYS, sizeof( TOGGLEKEYS ), &toggleKeys, 0 );

        FILTERKEYS filterKeys{ sizeof( FILTERKEYS ), 0, 0, 0, 0, 0 };
        SystemParametersInfoW( SPI_GETFILTERKEYS, sizeof( FILTERKEYS ), &filterKeys, 0 );
        _arrSavedAccessibilityFlags[2] = filterKeys.dwFlags;
        if ( ( filterKeys.dwFlags & FKF_FILTERKEYSON ) == 0 )
            filterKeys.dwFlags &= static_cast<DWORD>( ~FKF_HOTKEYACTIVE );
        SystemParametersInfoW( SPI_SETFILTERKEYS, sizeof( FILTERKEYS ), &filterKeys, 0 );

        _bAccessibilityShortcutsDisabled = SW_TRUE;
    }

    void InputSubsystem::restoreWindowsAccessibilityShortcuts()
    {
        SW_ASSERT( engine::isOnPoolWorker() == false ); // `disable…` 와 같은 칸을 쓴다(`shutdown` 이 부른다)
        if ( _bAccessibilityShortcutsDisabled == SW_FALSE )
            return;
        STICKYKEYS stickyKeys{ sizeof( STICKYKEYS ), 0 };
        SystemParametersInfoW( SPI_GETSTICKYKEYS, sizeof( STICKYKEYS ), &stickyKeys, 0 );
        stickyKeys.dwFlags = _arrSavedAccessibilityFlags[0];
        SystemParametersInfoW( SPI_SETSTICKYKEYS, sizeof( STICKYKEYS ), &stickyKeys, 0 );

        TOGGLEKEYS toggleKeys{ sizeof( TOGGLEKEYS ), 0 };
        SystemParametersInfoW( SPI_GETTOGGLEKEYS, sizeof( TOGGLEKEYS ), &toggleKeys, 0 );
        toggleKeys.dwFlags = _arrSavedAccessibilityFlags[1];
        SystemParametersInfoW( SPI_SETTOGGLEKEYS, sizeof( TOGGLEKEYS ), &toggleKeys, 0 );

        FILTERKEYS filterKeys{ sizeof( FILTERKEYS ), 0, 0, 0, 0, 0 };
        SystemParametersInfoW( SPI_GETFILTERKEYS, sizeof( FILTERKEYS ), &filterKeys, 0 );
        filterKeys.dwFlags = _arrSavedAccessibilityFlags[2];
        SystemParametersInfoW( SPI_SETFILTERKEYS, sizeof( FILTERKEYS ), &filterKeys, 0 );

        _bAccessibilityShortcutsDisabled = SW_FALSE;
    }
} // namespace sw
