#include "pch.h"

#include "Engine/Platform/Window/Web/WebWindow.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Platform/Window/WindowPlatform.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <emscripten/emscripten.h>

// 숨은 글 칸의 본문은 WebTextInput.js, 모션 센서 권한은 WebMotion.js, 프레임 기다림은 WebFrame.js(Emscripten JS 라이브러리)다.
extern "C"
{
    int  swWebTextInputInstall( void ( *pCallback )( void*, int, const char* ), void* pUserData );
    void swWebTextInputSetWanted( int bWanted );
    void swWebTextInputSetArea( const char* pCanvasSelector, double x, double y, double lineHeight );
    void swWebCursorSet( const char* pCanvasSelector, const char* pCSSName );
    void swWebMotionSetWanted( int bWanted );
    void swWebFrameSetInterval( int milliseconds );
    int  swWebFrameIsWaiting();
}

namespace sw
{
    namespace
    {
        struct WebWindowInternal
        {
            static constexpr float64 kWheelPixelsPerNotch = 100.0; ///< DOM 휠 한 칸의 픽셀 · 줄 수(브라우저마다 다르다)
            static constexpr float64 kWheelLinesPerNotch  = 3.0;

            /** @brief CSS 변수 하나(셸 HTML 의 `--sw-safe-*` — `env(safe-area-inset-*)` 를 담는다)를 CSS 픽셀로 읽습니다. 없으면 0 입니다. */
            static float32 readSafeInset( const utf8* pVariable )
            {
                StringBuilder<constant::buffer::kMax256> script;
                script.appendFormat( "parseFloat(getComputedStyle(document.documentElement).getPropertyValue('%#'))||0", pVariable );
                return static_cast<float32>( emscripten_run_script_int( script.c_str() ) );
            }

            /** @brief CSS 좌표(대상 기준)를 캔버스 물리 픽셀로 옮깁니다. */
            static int32 toPixel( double cssValue, float32 ratio ) { return MathUtil::roundToInt<int32>( static_cast<float32>( cssValue ) * ratio ); }
        };

        const WindowPlatform::Factory s_webWindowFactory{
            []() -> unique_ptr<GenericWindow>
        { return make_unique<WebWindow>(); },
            []() -> unique_ptr<ISplashBackend>
        { return nullptr; } }; // 스플래시는 페이지(셸 HTML)가 그린다 — 엔진이 띄울 창이 없다
        const WindowPlatform::AutoRegister s_webWindowAutoRegister{ &s_webWindowFactory };
    } // namespace

    WebWindow::WebWindow()
        : CallbackInputWindow{}
        , _devicePixelRatio{ 1.0f }
        , _cursorShape{ CursorShape::Arrow }
        , _bCallbacksBound{ SW_FALSE }
        , _bPointerLocked{ SW_FALSE }
        , _bCursorHidden{ SW_FALSE }
        , _bCanvasSizeChanged{ SW_FALSE }
        , _bPageHidden{ SW_FALSE }
        , _bPageVisibilityChanged{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    WebWindow::~WebWindow()
    {
        destroy();
    }

    bool WebWindow::initializeWindow( const utf8* pTitle, uint32 /*width*/, uint32 /*height*/ )
    {
        // 캔버스 크기는 페이지가 정한다(CSS) — 설정의 창 크기를 따르지 않는다
        if ( storeTitle( pTitle ) == false )
            return false;
        applyTitle();
        syncCanvasSize();
        registerCallbacks();
        if ( swWebTextInputInstall( &WebWindow::onTextInput, this ) == 0 )
        {
            SW_LOG_ERROR_ID( "WebWindow.TextInputUnavailable", "The page has no document - the hidden text field for IME and the on-screen keyboard cannot be installed" );
            return false;
        }
        applyTextInputWanted( isTextInputWanted() );
        applyMotionSensorWanted( isMotionSensorWanted() );
        // 처음 포커스는 페이지에 묻는다 — 이미 포커스를 쥔 채 뜬 페이지에는 `focus` 이벤트가 다시 오지 않고, 포커스 없이 뜬 페이지(다른 창을 쓰는 중 · 누르지 않은 iframe)를 쥔 것으로 두면
        // `blur` 도 오지 않아 배경 프레임 상한이 걸리지 않는다(Win32 의 전경 창 질의와 같은 규칙 — `GenericWindow::hasFocus`).
        // 출처: https://html.spec.whatwg.org/multipage/interaction.html#dom-document-hasfocus-dev
        applyPlatformFocus( emscripten_run_script_int( "document.hasFocus()?1:0" ) != 0 );
        return true;
    }

    void WebWindow::destroy()
    {
        unregisterCallbacks();
    }

    void WebWindow::applyTitle()
    {
        // JSON 문자열은 JS 문자열 리터럴로도 유효하다(ES2019 부터 U+2028 · U+2029 포함). 줄 바꿈 · 제어 글자도 이스케이프된다.
        string escaped = "document.title=\"";
        StringUtil::appendJSONEscaped( escaped, getTitle() );
        escaped += "\"";
        emscripten_run_script( escaped.c_str() );
    }

    void WebWindow::applyTextInputWanted( bool bWanted )
    {
        swWebTextInputSetWanted( bWanted ? 1 : 0 );
    }

    void WebWindow::applyTextInputArea( const WindowTextInputArea& area )
    {
        const double ratio = _devicePixelRatio > 0.0f ? static_cast<double>( _devicePixelRatio ) : 1.0;
        swWebTextInputSetArea( kCanvasSelector, area._position._x / ratio, area._position._y / ratio, area._lineHeight / ratio );
    }

    void WebWindow::applyMotionSensorWanted( bool bWanted )
    {
        swWebMotionSetWanted( bWanted ? 1 : 0 );
    }

    void WebWindow::waitForNextFrame( MonotonicNanoseconds frameStart, MonotonicNanoseconds deadline )
    {
        const int64 intervalNanoseconds = ( deadline - frameStart ).toNanoseconds();
        const int32 intervalMilliseconds =
            intervalNanoseconds > 0 ? static_cast<int32>( ( intervalNanoseconds + constant::time::kNanosecondsPerMillisecond - 1 ) / constant::time::kNanosecondsPerMillisecond ) : 0;
        swWebFrameSetInterval( intervalMilliseconds );
        applyPageVisibility(); // 프레임 도중에 숨었으면 지금 알린다 — 숨은 탭에는 다음 프레임이 오지 않는다
    }

    bool WebWindow::processMessages()
    {
        if ( _bCanvasSizeChanged != SW_FALSE )
        {
            _bCanvasSizeChanged = SW_FALSE;
            syncCanvasSize();
        }
        applyPageVisibility();
        return CallbackInputWindow::processMessages();
    }

    void WebWindow::applyPageVisibility()
    {
        if ( _bPageVisibilityChanged == SW_FALSE )
            return;
        _bPageVisibilityChanged = SW_FALSE;
        notifyLifecycleEvent( _bPageHidden != SW_FALSE ? WindowLifecycleEvent::AppSuspended : WindowLifecycleEvent::AppResumed );
    }

    bool WebWindow::setCursorShape( CursorShape shape )
    {
        _cursorShape = shape;
        applyCursor();
        return true;
    }

    bool WebWindow::setCursorVisible( bool bVisible )
    {
        _bCursorHidden = bVisible ? SW_FALSE : SW_TRUE;
        applyCursor();
        return true;
    }

    void WebWindow::applyCursor() const
    {
        swWebCursorSet( kCanvasSelector, _bCursorHidden != SW_FALSE ? kHiddenCursorCSSName : EnumNameCache::getEnumText( _cursorShape ) );
    }

    void WebWindow::onTextInput( void* pUserData, int type, const char* pText )
    {
        static_cast<WebWindow*>( pUserData )->queueTextInput( type == 0 ? WindowTextInputType::Composition : WindowTextInputType::Commit, string_view( pText != nullptr ? pText : "" ) );
    }

    void WebWindow::syncCanvasSize()
    {
        double cssWidth  = 0.0;
        double cssHeight = 0.0;
        if ( emscripten_get_element_css_size( kCanvasSelector, &cssWidth, &cssHeight ) != EMSCRIPTEN_RESULT_SUCCESS )
            return;
        _devicePixelRatio   = static_cast<float32>( emscripten_get_device_pixel_ratio() );
        const uint32 width  = static_cast<uint32>( MathUtil::max( 1.0, cssWidth * _devicePixelRatio ) );
        const uint32 height = static_cast<uint32>( MathUtil::max( 1.0, cssHeight * _devicePixelRatio ) );
        (void)emscripten_set_canvas_element_size( kCanvasSelector, static_cast<int>( width ), static_cast<int>( height ) );
        const float4 safeInsets{ WebWindowInternal::readSafeInset( "--sw-safe-left" ) * _devicePixelRatio, WebWindowInternal::readSafeInset( "--sw-safe-top" ) * _devicePixelRatio,
                                 WebWindowInternal::readSafeInset( "--sw-safe-right" ) * _devicePixelRatio, WebWindowInternal::readSafeInset( "--sw-safe-bottom" ) * _devicePixelRatio };
        applyPlatformResize( width, height, _devicePixelRatio, safeInsets );
    }

    void WebWindow::registerCallbacks()
    {
        if ( _bCallbacksBound != SW_FALSE )
            return;
        // 마우스 · 손가락은 캔버스, 키 · 크기 · 보임은 창 전체가 받는다(캔버스는 키 포커스를 잘 받지 않는다).
        (void)emscripten_set_mousemove_callback( kCanvasSelector, this, EM_TRUE, &WebWindow::onMouse );
        (void)emscripten_set_mousedown_callback( kCanvasSelector, this, EM_TRUE, &WebWindow::onMouse );
        (void)emscripten_set_mouseup_callback( kCanvasSelector, this, EM_TRUE, &WebWindow::onMouse );
        (void)emscripten_set_wheel_callback( kCanvasSelector, this, EM_TRUE, &WebWindow::onWheel );
        (void)emscripten_set_touchstart_callback( kCanvasSelector, this, EM_TRUE, &WebWindow::onTouch );
        (void)emscripten_set_touchmove_callback( kCanvasSelector, this, EM_TRUE, &WebWindow::onTouch );
        (void)emscripten_set_touchend_callback( kCanvasSelector, this, EM_TRUE, &WebWindow::onTouch );
        (void)emscripten_set_touchcancel_callback( kCanvasSelector, this, EM_TRUE, &WebWindow::onTouch );
        (void)emscripten_set_keydown_callback( EMSCRIPTEN_EVENT_TARGET_WINDOW, this, EM_TRUE, &WebWindow::onKey );
        (void)emscripten_set_keyup_callback( EMSCRIPTEN_EVENT_TARGET_WINDOW, this, EM_TRUE, &WebWindow::onKey );
        (void)emscripten_set_keypress_callback( EMSCRIPTEN_EVENT_TARGET_WINDOW, this, EM_TRUE, &WebWindow::onKey );
        (void)emscripten_set_resize_callback( EMSCRIPTEN_EVENT_TARGET_WINDOW, this, EM_TRUE, &WebWindow::onResize );
        (void)emscripten_set_visibilitychange_callback( this, EM_TRUE, &WebWindow::onVisibility );
        (void)emscripten_set_focus_callback( EMSCRIPTEN_EVENT_TARGET_WINDOW, this, EM_TRUE, &WebWindow::onFocus );
        (void)emscripten_set_blur_callback( EMSCRIPTEN_EVENT_TARGET_WINDOW, this, EM_TRUE, &WebWindow::onFocus );
        (void)emscripten_set_pointerlockchange_callback( EMSCRIPTEN_EVENT_TARGET_DOCUMENT, this, EM_TRUE, &WebWindow::onPointerLockChange );
        // 기기 자이로. 권한이 필요한 브라우저의 요청은 사용자 입력 안에서만 되므로 `applyMotionSensorWanted`(WebMotion.js)가 맡고, 받지 못하면 이벤트가 오지 않는다.
        // 보안 컨텍스트(https · localhost)가 아니면 이벤트가 오지 않는다 — https://w3c.github.io/deviceorientation/
        (void)emscripten_set_devicemotion_callback( this, EM_TRUE, &WebWindow::onDeviceMotion );
        _bCallbacksBound = SW_TRUE;
    }

    void WebWindow::unregisterCallbacks()
    {
        if ( _bCallbacksBound == SW_FALSE )
            return;
        (void)emscripten_html5_remove_all_event_listeners();
        _bCallbacksBound = SW_FALSE;
    }

    bool WebWindow::setPointerLock( WindowPointerLock lock )
    {
        if ( lock == WindowPointerLock::Released )
        {
            if ( _bPointerLocked != SW_FALSE )
                (void)emscripten_exit_pointerlock();
            return true;
        }
        if ( lock == WindowPointerLock::Confined )
            return false; // 브라우저에는 가두기가 없다 — 입력 관리자가 한 번 알린다
        if ( _bPointerLocked != SW_FALSE )
            return true;
        // 사용자 입력 처리 밖에서 청하면 브라우저가 거절한다 — defer 면 다음 입력 콜백 안에서 청한다(DEFERRED 도 받아들인 것이다).
        // https://emscripten.org/docs/api_reference/html5.h.html#c.emscripten_request_pointerlock
        const EMSCRIPTEN_RESULT result = emscripten_request_pointerlock( kCanvasSelector, EM_TRUE );
        return result == EMSCRIPTEN_RESULT_SUCCESS || result == EMSCRIPTEN_RESULT_DEFERRED;
    }

    EM_BOOL WebWindow::onPointerLockChange( int /*eventType*/, const EmscriptenPointerlockChangeEvent* pEvent, void* pUserData )
    {
        static_cast<WebWindow*>( pUserData )->_bPointerLocked = pEvent->isActive ? SW_TRUE : SW_FALSE;
        return EM_FALSE;
    }

    EM_BOOL WebWindow::onMouse( int eventType, const EmscriptenMouseEvent* pEvent, void* pUserData )
    {
        WebWindow* const pWindow = static_cast<WebWindow*>( pUserData );
        if ( pWindow->_bPointerLocked != SW_FALSE && eventType == EMSCRIPTEN_EVENT_MOUSEMOVE )
        {
            // 잠긴 동안 위치는 서 있다 — 이동량(movementX/Y, CSS 픽셀)만 물리 픽셀로 넘긴다. 버튼 이벤트는 그대로 아래 길이다.
            PlatformInputEvent relative{};
            relative._type      = PlatformInputType::PointerRelative;
            relative._relativeX = static_cast<float32>( pEvent->movementX ) * pWindow->_devicePixelRatio;
            relative._relativeY = static_cast<float32>( pEvent->movementY ) * pWindow->_devicePixelRatio;
            pWindow->queueInput( relative );
            return EM_TRUE;
        }
        PlatformInputEvent input{};
        input._x      = WebWindowInternal::toPixel( pEvent->targetX, pWindow->_devicePixelRatio );
        input._y      = WebWindowInternal::toPixel( pEvent->targetY, pWindow->_devicePixelRatio );
        input._button = static_cast<uint8>( pEvent->button );
        input._type   = eventType == EMSCRIPTEN_EVENT_MOUSEDOWN ? PlatformInputType::PointerDown
                                                                : ( eventType == EMSCRIPTEN_EVENT_MOUSEUP ? PlatformInputType::PointerUp : PlatformInputType::PointerMove );
        pWindow->queueInput( input );
        return EM_TRUE;
    }

    EM_BOOL WebWindow::onWheel( int /*eventType*/, const EmscriptenWheelEvent* pEvent, void* pUserData )
    {
        PlatformInputEvent input{};
        input._type = PlatformInputType::Wheel;
        // DOM 은 아래가 + 이고 줄 · 픽셀 단위가 섞인다 — 한 칸(줄 3 · 100 픽셀 남짓)을 1 로 접는다(브라우저마다 다르다, 기억).
        const double lines = pEvent->deltaMode == DOM_DELTA_PIXEL ? pEvent->deltaY / WebWindowInternal::kWheelPixelsPerNotch : ( pEvent->deltaMode == DOM_DELTA_LINE ? pEvent->deltaY / WebWindowInternal::kWheelLinesPerNotch : pEvent->deltaY );
        input._wheel       = static_cast<float32>( -lines );
        static_cast<WebWindow*>( pUserData )->queueInput( input );
        return EM_TRUE;
    }

    EM_BOOL WebWindow::onKey( int eventType, const EmscriptenKeyboardEvent* pEvent, void* pUserData )
    {
        WebWindow* const   pWindow     = static_cast<WebWindow*>( pUserData );
        const bool         bFieldInput = pWindow->isTextInputWanted(); // 숨은 글 칸이 포커스를 가져 글은 그 칸의 `input` · 조합 이벤트로 온다
        PlatformInputEvent input{};
        if ( eventType == EMSCRIPTEN_EVENT_KEYPRESS )
        {
            if ( bFieldInput )
                return EM_FALSE; // 같은 글자가 글 칸의 `input` 으로도 온다 — 두 번 넣지 않는다
            // 확정 글자 — DOM key 가 한 글자(조합이 아닌 것)일 때만 글 입력이다("Enter" 같은 이름은 키다).
            const string_view key( pEvent->key );
            const bool        bWrongLength = key.empty() || key.size() > 4;
            const bool        bKeyName     = key.size() > 1 && CharUtil::isASCII( key[0] );
            if ( bWrongLength || bKeyName )
                return EM_FALSE;
            pWindow->queueTextInput( WindowTextInputType::Commit, key );
            return EM_TRUE;
        }
        // 입력기가 조합 중인 키(keyCode 229, key "Process")는 입력기의 것이다 — 엔진에 넘기면 조합 중 백스페이스가 확정 글자까지 지운다.
        // https://developer.mozilla.org/docs/Web/API/Element/keydown_event#keydown_events_with_ime
        constexpr unsigned int kIMEProcessKeyCode = 229;
        if ( pEvent->keyCode == kIMEProcessKeyCode )
            return EM_FALSE;
        input._type = eventType == EMSCRIPTEN_EVENT_KEYDOWN ? PlatformInputType::KeyDown : PlatformInputType::KeyUp;
        Memory::copy( input._arrText, pEvent->code, MathUtil::min( string_view( pEvent->code ).size(), sizeof( input._arrText ) - 1 ) );
        pWindow->queueInput( input );
        // 글자를 내는 키는 브라우저가 keypress(글 칸이면 `input`)를 이어 보내야 한다 — 기본 동작을 막으면 글이 오지 않는다. 탭 · 백스페이스 같은 탐색 키만 막는다.
        // 글 칸이 받는 동안 스페이스는 글자다(막으면 띄어쓰기가 오지 않는다).
        const string_view code( pEvent->code );
        return code == "Tab" || code == "Backspace" || ( code == "Space" && bFieldInput == false ) || StringUtil::startsWith( code, "Arrow" ) ? EM_TRUE : EM_FALSE;
    }

    EM_BOOL WebWindow::onTouch( int eventType, const EmscriptenTouchEvent* pEvent, void* pUserData )
    {
        WebWindow* const        pWindow = static_cast<WebWindow*>( pUserData );
        const PlatformInputType type    = eventType == EMSCRIPTEN_EVENT_TOUCHSTART ? PlatformInputType::TouchDown
                                                                                   : ( eventType == EMSCRIPTEN_EVENT_TOUCHMOVE ? PlatformInputType::TouchMove : PlatformInputType::TouchUp );
        for ( int touchIndex = 0; touchIndex < pEvent->numTouches; ++touchIndex )
        {
            const EmscriptenTouchPoint& touch = pEvent->touches[touchIndex];
            if ( touch.isChanged == false )
                continue;
            const optional<uint16> slot = pWindow->mapTouchSlot( static_cast<int64>( touch.identifier ), type ); // 브라우저 식별자는 누적 번호다 — 빈 칸에 묶는다
            if ( slot.has_value() == false )
                continue;
            PlatformInputEvent input{};
            input._type         = type;
            input._pointerIndex = *slot;
            input._x            = WebWindowInternal::toPixel( touch.targetX, pWindow->_devicePixelRatio );
            input._y            = WebWindowInternal::toPixel( touch.targetY, pWindow->_devicePixelRatio );
            pWindow->queueInput( input );
        }
        return EM_TRUE; // 브라우저의 스크롤 · 확대 · 마우스 흉내를 막는다
    }

    EM_BOOL WebWindow::onResize( int /*eventType*/, const EmscriptenUiEvent* /*pEvent*/, void* pUserData )
    {
        // 창 크기 · 회전 · 확대(배율)가 모두 여기로 온다. 캔버스 크기는 프레임 사이에서만 바꾼다 — 프레임이 GPU 를 기다리며 멈춘(JSPI) 동안에도 이 콜백은 온다.
        static_cast<WebWindow*>( pUserData )->_bCanvasSizeChanged = SW_TRUE;
        return EM_FALSE;
    }

    EM_BOOL WebWindow::onVisibility( int /*eventType*/, const EmscriptenVisibilityChangeEvent* pEvent, void* pUserData )
    {
        WebWindow* const pWindow         = static_cast<WebWindow*>( pUserData );
        pWindow->_bPageHidden            = pEvent->hidden ? SW_TRUE : SW_FALSE;
        pWindow->_bPageVisibilityChanged = SW_TRUE;
        if ( swWebFrameIsWaiting() != 0 )
            pWindow->applyPageVisibility(); // 프레임 사이다 — 프레임 도중이면 그 프레임의 끝(`waitForNextFrame`)이 알린다
        return EM_FALSE;
    }

    EM_BOOL WebWindow::onFocus( int eventType, const EmscriptenFocusEvent* /*pEvent*/, void* pUserData )
    {
        static_cast<WebWindow*>( pUserData )->applyPlatformFocus( eventType == EMSCRIPTEN_EVENT_FOCUS );
        return EM_FALSE;
    }

    EM_BOOL WebWindow::onDeviceMotion( int /*eventType*/, const EmscriptenDeviceMotionEvent* pEvent, void* pUserData )
    {
        // 자이로가 없는 기기(데스크톱)는 회전율을 지원하지 않는다고 알린다.
        if ( ( pEvent->supportedFields & EMSCRIPTEN_DEVICE_MOTION_EVENT_SUPPORTS_ROTATION_RATE ) == 0 )
            return EM_FALSE;
        WebWindow* const pWindow = static_cast<WebWindow*>( pUserData );
        // 포커스를 잃은 동안의 이벤트는 버린다 — 입력 층이 비운 각속도가 되살아나 남는다.
        if ( pWindow->hasFocus() == false )
            return EM_FALSE;
        // 화면이 기기 기본 방향에서 돌아간 각(0 · 90 · 180 · -90 = 270). 못 읽으면 기본 방향으로 둔다.
        EmscriptenOrientationChangeEvent orientation{};
        const bool                       bOriented = emscripten_get_orientation_status( &orientation ) == EMSCRIPTEN_RESULT_SUCCESS;
        const int32                      angle     = bOriented ? orientation.orientationAngle : 0;
        PlatformInputEvent               input{};
        input._type                         = PlatformInputType::DeviceGyro;
        constexpr int32 kQuarterTurnDegrees = 90;
        input._button                       = static_cast<uint8>( ( ( angle / kQuarterTurnDegrees ) % 4 + 4 ) % 4 );
        // 회전율은 도/초이고 alpha · beta · gamma 가 차례로 기기의 X · Y · Z 축이다(방향 각의 이름과 축이 다르다) — https://w3c.github.io/deviceorientation/#devicemotion
        input._relativeX = static_cast<float32>( pEvent->rotationRateAlpha );
        input._relativeY = static_cast<float32>( pEvent->rotationRateBeta );
        input._wheel     = static_cast<float32>( pEvent->rotationRateGamma );
        pWindow->queueInput( input );
        return EM_FALSE;
    }
} // namespace sw
