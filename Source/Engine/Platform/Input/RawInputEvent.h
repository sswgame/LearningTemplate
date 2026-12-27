/**
 * @file RawInputEvent.h
 * @brief OS 창 스레드와 백그라운드 입력 폴러에서 생기는 정밀 원시 입력 이벤트 패킷, 그 이벤트를 내는 가상 입력 원천의 계약, 수정 키로 고르는 선택 모드입니다.
 * @details 수정 키 상수와 선택 모드는 에디터 View 도 include 하는 값이다(`InputSubsystem.h` 는 View 가 못 본다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 수정 키 비트입니다. */
    struct ModifierKey
    {
        static constexpr uint8 None  = 0;
        static constexpr uint8 Ctrl  = BitUtil::bit( 0 );
        static constexpr uint8 Shift = BitUtil::bit( 1 );
        static constexpr uint8 Alt   = BitUtil::bit( 2 );
        static constexpr uint8 Super = BitUtil::bit( 3 );
        /** @brief 아는 수정 키 비트 전부입니다. 이보다 큰 마스크는 모르는 비트를 가진 것입니다(파일에서 읽은 마스크의 범위 검사). */
        static constexpr uint8 All = Ctrl | Shift | Alt | Super;

        /** @brief 수정 키 하나의 비트 · 좌우 키 · 데이터 이름(`<bind modifier="Ctrl+Shift">`) · 화면 표기입니다. 판정 · 리매핑 파일 · 글리프가 이 표 하나를 본다. */
        struct Info
        {
            uint8       _bit;
            Key         _left;
            Key         _right;
            const utf8* _pName;
            const utf8* _pGlyph;
        };
        static constexpr Info kArrInfo[] = {
            { Ctrl, Key::LeftControl, Key::RightControl,  "Ctrl",  "Ctrl"},
            {Shift,   Key::LeftShift,   Key::RightShift, "Shift", "Shift"},
            {  Alt,     Key::LeftAlt,     Key::RightAlt,   "Alt",   "Alt"},
            {Super,   Key::LeftSuper,   Key::RightSuper, "Super",   "Win"},
        };

        /** @brief @p key 가 수정 키(좌우 어느 쪽이든)면 그 비트, 아니면 `None` 입니다. */
        static constexpr uint8 findBit( Key key )
        {
            for ( const Info& info : kArrInfo )
            {
                if ( key == info._left || key == info._right )
                    return info._bit;
            }
            return None;
        }
    };

    // 원시 입력 이벤트 종류의 목록이다. 칸은 이름과, 그 종류가 페이로드에 싣는 실수 · 글 칸(`IntegerOnly` 는 정수 칸뿐)이다.
    // 열거자(`RawInputEventKind`)와 바깥 파일에서 읽은 이벤트의 검사(`ReplayRawInputTrack.cpp` 의 `isPlayable<둘째 칸>`)가 여기서 나온다 —
    // 종류를 더하면 여기 한 줄이고, 그 종류를 장치에 적용하는 일은 `InputSubsystem::dispatchRawEvent` 의 갈래에 적는다.
    // 번호가 리플레이 파일에 저장되므로 뒤에만 더한다.
    // clang-format off
#define SW_RAW_INPUT_EVENT_KIND_LIST( X )                                                                                         \
    X( None,                     IntegerOnly )                                                                                   \
    X( KeyDown,                  IntegerOnly )                                                                                   \
    X( KeyUp,                    IntegerOnly )                                                                                   \
    X( MouseMove,                IntegerOnly )                                                                                   \
    X( MouseButtonDown,          IntegerOnly )                                                                                   \
    X( MouseButtonUp,            IntegerOnly )                                                                                   \
    X( MouseDoubleClick,         IntegerOnly )                                                                                   \
    X( MouseWheel,               Wheel )                                                                                         \
    X( MouseWheelHorizontal,     Wheel )                                                                                         \
    X( GamepadAxis,              Axis )                                                                                          \
    X( GamepadButtonDown,        IntegerOnly )                                                                                   \
    X( GamepadButtonUp,          IntegerOnly )                                                                                   \
    X( GamepadConnectionChanged, IntegerOnly )                                                                                   \
    X( TextInput,                Text )                                                                                          \
    X( TextComposition,          Text )                                                                                          \
    X( FocusGained,              IntegerOnly )                                                                                   \
    X( FocusLost,                IntegerOnly )                                                                                   \
    X( PointerEntered,           IntegerOnly )  /* 포인터가 창 안으로 들어왔습니다. */                                            \
    X( PointerLeft,              IntegerOnly )  /* 포인터가 창 밖으로 나갔습니다. */                                              \
    X( MouseRawDelta,            RawDelta )     /* 위치 없이 장치가 보고한 이동량(Win32 WM_INPUT)만 담습니다. 위치를 건드리지 않습니다. */ \
    X( TouchDown,                IntegerOnly )  /* 손가락이 닿았습니다(`_touchData`). */                                          \
    X( TouchMove,                IntegerOnly )  /* 닿은 손가락이 움직였습니다. */                                                 \
    X( TouchUp,                  IntegerOnly )  /* 손가락이 떨어졌습니다. */
    // clang-format on

#define SW_RAW_INPUT_EVENT_KIND_ENUMERATOR( id, checkedPayload ) id,
    /** @brief 원시 입력 이벤트 종류입니다(`SW_RAW_INPUT_EVENT_KIND_LIST`). */
    ENUM()
    enum class RawInputEventKind : uint8
    {
        SW_RAW_INPUT_EVENT_KIND_LIST( SW_RAW_INPUT_EVENT_KIND_ENUMERATOR ),
    };
#undef SW_RAW_INPUT_EVENT_KIND_ENUMERATOR

    /**
     * @struct RawInputEvent
     * @brief 락프리 큐로 스레드 사이에 안전하게 넘기는 원시 입력 이벤트 구조체입니다.
     */
    struct RawInputEvent
    {
        RawInputEventKind      _type;
        InputDeviceKind        _deviceKind;
        uint8                  _deviceIndex;
        [[maybe_unused]] uint8 _reservedLayout;     /**< 빈 칸. 원시 입력 리플레이 덩이가 이 배치를 바이트로 쓰므로(`ReplayRawInputTrack`) 칸을 빼면 그 파일의 static_assert(크기 · 칸 자리)를 함께 고친다. */
        uint8                  _bRepeat        : 1; /**< 이미 눌린 키의 누름(자동 반복)입니다. 플랫폼이 아니라 `InputSubsystem::beginFrame` 이 키 상태로 채운다. */
        uint8                  _bSynthetic     : 1; /**< 가상 입력 원천(`IVirtualInputSource`)이 낸 이벤트입니다. `InputSubsystem::beginFrame` 이 켭니다. */
        [[maybe_unused]] uint8 _reservedFlag   : 1; /**< 빈 비트(옛 에디터 출처 표지 자리). 출처는 큐 칸이 든다(`InputSubsystem::postEditorRawEvent`). 리플레이 덩이가 배치를 바이트로 쓰므로 비트를 빼지 않는다. */
        uint8                  _bTextContinued : 1; /**< 조합 글(`TextComposition`)이 칸보다 길어 다음 이벤트로 이어진다 — 받는 쪽은 이어 붙여 마지막 조각에서 한 번 넘긴다. */
        [[maybe_unused]] uint8 _reserved       : 4;
        /**
         * @brief 프레임 안의 자리입니다. 0 은 이 프레임 창의 시작(지난 `beginFrame`), 1 은 이번 `beginFrame` 입니다(서브틱 입력).
         * @details OS 이벤트는 `beginFrame` 이 `_timeMicroseconds` 로 채운다. 가상 이벤트(리플레이 · 시나리오)는 녹화된 값 그대로이고(파일에 저장된다), 손으로 지은 가상 이벤트는 0(프레임 시작)이다.
         */
        float32 _frameFraction;
        /** @brief 이벤트가 큐에 들어온 시각(단조 시계 마이크로초, `InputSubsystem::postRawEvent`)입니다. 가상 이벤트는 쓰지 않습니다. */
        int64 _timeMicroseconds;

        union
        {
            struct
            {
                Key    _key;
                uint16 _nativeVirtualKey;
            } _keyData;

            struct
            {
                int32       _x;
                int32       _y;
                float2      _rawDelta;
                float32     _wheelDelta;
                MouseButton _button;
            } _mouseData;

            struct
            {
                GamepadButton          _button;
                uint16                 _axisIndex;
                float32                _axisValue;
                uint8                  _bConnected : 1;
                [[maybe_unused]] uint8 _reserved   : 7;
            } _gamepadData;

            struct
            {
                int32  _x;
                int32  _y;
                uint16 _pointerIndex;
            } _touchData;

            struct
            {
                utf8 _arrUTF8[constant::buffer::kMax32];
            } _textData;
        } _payload;

        RawInputEvent()
            : _type{ RawInputEventKind::None }
            , _deviceKind{ InputDeviceKind::Keyboard }
            , _deviceIndex{ 0 }
            , _reservedLayout{ 0 }
            , _bRepeat{ SW_FALSE }
            , _bSynthetic{ SW_FALSE }
            , _reservedFlag{ 0 }
            , _bTextContinued{ SW_FALSE }
            , _reserved{ 0 }
            , _frameFraction{ 0.0f }
            , _timeMicroseconds{ 0 }
            , _payload{} {}

        /** @brief @p other 가 같은 장치의 같은 키 · 버튼 · 축 · 손가락에 대한 이벤트인지입니다(누름 · 뗌 · 값 · 위치는 견주지 않는다). 그 밖의 종류는 false 입니다. */
        bool isSameControl( const RawInputEvent& other ) const
        {
            const bool bSameDevice = _deviceKind == other._deviceKind && _deviceIndex == other._deviceIndex;
            if ( getPressKind( _type ) != getPressKind( other._type ) || bSameDevice == false )
                return false;
            switch ( _type )
            {
                case RawInputEventKind::KeyDown:
                case RawInputEventKind::KeyUp:
                    return _payload._keyData._key == other._payload._keyData._key;
                case RawInputEventKind::MouseButtonDown:
                case RawInputEventKind::MouseButtonUp:
                    return _payload._mouseData._button == other._payload._mouseData._button;
                case RawInputEventKind::GamepadButtonDown:
                case RawInputEventKind::GamepadButtonUp:
                    return _payload._gamepadData._button == other._payload._gamepadData._button;
                case RawInputEventKind::GamepadAxis:
                    return _payload._gamepadData._axisIndex == other._payload._gamepadData._axisIndex;
                case RawInputEventKind::TouchDown:
                case RawInputEventKind::TouchMove:
                case RawInputEventKind::TouchUp:
                    return _payload._touchData._pointerIndex == other._payload._touchData._pointerIndex;
                default:
                    return false;
            }
        }

        /** @brief 이 이벤트 뒤에 그 컨트롤이 쥔 채로 남으면 true 입니다(누름 · 닿아 있는 손가락 · 0 이 아닌 축). 뗌 · 축 0 · 순간 이벤트(이동 · 휠 · 글)는 false 입니다. */
        bool isControlHeldAfter() const
        {
            switch ( _type )
            {
                case RawInputEventKind::KeyDown:
                case RawInputEventKind::MouseButtonDown:
                case RawInputEventKind::GamepadButtonDown:
                case RawInputEventKind::TouchDown:
                case RawInputEventKind::TouchMove:
                    return true;
                case RawInputEventKind::GamepadAxis:
                    return _payload._gamepadData._axisValue != 0.0f;
                default:
                    return false;
            }
        }

        /** @brief 뗌 · 손가락 이동을 그 누름 종류로 접습니다(`KeyUp` → `KeyDown`). 나머지는 그대로입니다. */
        static RawInputEventKind getPressKind( RawInputEventKind type )
        {
            switch ( type )
            {
                case RawInputEventKind::KeyUp:
                    return RawInputEventKind::KeyDown;
                case RawInputEventKind::MouseButtonUp:
                    return RawInputEventKind::MouseButtonDown;
                case RawInputEventKind::GamepadButtonUp:
                    return RawInputEventKind::GamepadButtonDown;
                case RawInputEventKind::TouchMove:
                case RawInputEventKind::TouchUp:
                    return RawInputEventKind::TouchDown;
                default:
                    return type;
            }
        }

        /** @brief 손가락 이벤트입니다. @p type 은`TouchDown` · `TouchMove` · `TouchUp` 입니다. */
        static RawInputEvent makeTouch( RawInputEventKind type, uint16 pointerIndex, int32 x, int32 y )
        {
            RawInputEvent event{};
            event._type                             = type;
            event._deviceKind                       = InputDeviceKind::Touch;
            event._payload._touchData._x            = x;
            event._payload._touchData._y            = y;
            event._payload._touchData._pointerIndex = pointerIndex;
            return event;
        }

        static RawInputEvent makeKeyDown( Key key, uint16 vk = 0 ) { return makeKey( RawInputEventKind::KeyDown, key, vk ); }
        static RawInputEvent makeKeyUp( Key key, uint16 vk = 0 ) { return makeKey( RawInputEventKind::KeyUp, key, vk ); }

        /** @brief 커서 위치 이벤트를 만듭니다. 원시 이동량은 싣지 않습니다 — 원시 이동은 `makeMouseRawDelta` 하나로만 온다(출처가 원시 원천을 정한다, `MouseDevice::getMovementDelta`). */
        static RawInputEvent makeMouseMove( int32 x, int32 y )
        {
            RawInputEvent event{};
            event._type                  = RawInputEventKind::MouseMove;
            event._deviceKind            = InputDeviceKind::Mouse;
            event._payload._mouseData._x = x;
            event._payload._mouseData._y = y;
            return event;
        }

        static RawInputEvent makeMouseButtonDown( MouseButton btn, int32 x = 0, int32 y = 0 ) { return makeMouseButton( RawInputEventKind::MouseButtonDown, btn, x, y ); }
        static RawInputEvent makeMouseButtonUp( MouseButton btn, int32 x = 0, int32 y = 0 ) { return makeMouseButton( RawInputEventKind::MouseButtonUp, btn, x, y ); }
        static RawInputEvent makeMouseDoubleClick( MouseButton btn, int32 x = 0, int32 y = 0 ) { return makeMouseButton( RawInputEventKind::MouseDoubleClick, btn, x, y ); }
        static RawInputEvent makeMouseWheel( float32 delta ) { return makeWheel( RawInputEventKind::MouseWheel, delta ); }
        static RawInputEvent makeMouseHorizontalWheel( float32 delta ) { return makeWheel( RawInputEventKind::MouseWheelHorizontal, delta ); }

        /** @brief 위치 없이 이동량만 담은 이벤트를 만듭니다(원시 마우스 입력). */
        static RawInputEvent makeMouseRawDelta( float32 rawDx, float32 rawDy )
        {
            RawInputEvent event{};
            event._type                            = RawInputEventKind::MouseRawDelta;
            event._deviceKind                      = InputDeviceKind::Mouse;
            event._payload._mouseData._rawDelta._x = rawDx;
            event._payload._mouseData._rawDelta._y = rawDy;
            return event;
        }

        /** @brief 포인터가 창 안으로 들어오거나(true) 나간(false) 이벤트를 만듭니다. */
        static RawInputEvent makePointerCrossing( bool bEntered )
        {
            RawInputEvent event{};
            event._type       = bEntered ? RawInputEventKind::PointerEntered : RawInputEventKind::PointerLeft;
            event._deviceKind = InputDeviceKind::Mouse;
            return event;
        }

        /** @brief 창이 포커스를 얻거나(true) 잃은(false) 이벤트를 만듭니다. */
        static RawInputEvent makeFocusChange( bool bGained )
        {
            RawInputEvent event{};
            event._type = bGained ? RawInputEventKind::FocusGained : RawInputEventKind::FocusLost;
            return event;
        }

        static RawInputEvent makeGamepadButtonDown( GamepadButton btn, uint8 padIndex = 0 ) { return makeGamepadButton( RawInputEventKind::GamepadButtonDown, btn, padIndex ); }
        static RawInputEvent makeGamepadButtonUp( GamepadButton btn, uint8 padIndex = 0 ) { return makeGamepadButton( RawInputEventKind::GamepadButtonUp, btn, padIndex ); }

        /// 패드 축 번호입니다(`GamepadDevice::setAxis`): 왼쪽 스틱 x · y 0 · 1, 오른쪽 스틱 x · y 2 · 3, 트리거 4 · 5. 스틱 y 는 x 의 다음 번호다.
        static constexpr uint16 kLeftStickAxisX  = 0;
        static constexpr uint16 kRightStickAxisX = 2;
        static constexpr uint16 kStickAxisCount  = 4;

        static RawInputEvent makeGamepadAxis( uint16 axisIndex, float32 value, uint8 padIndex = 0 )
        {
            RawInputEvent event{};
            event._type                            = RawInputEventKind::GamepadAxis;
            event._deviceKind                      = InputDeviceKind::Gamepad;
            event._deviceIndex                     = padIndex;
            event._payload._gamepadData._axisIndex = axisIndex;
            event._payload._gamepadData._axisValue = value;
            return event;
        }

        static RawInputEvent makeGamepadConnection( uint8 padIndex, bool bConnected )
        {
            RawInputEvent event{};
            event._type                             = RawInputEventKind::GamepadConnectionChanged;
            event._deviceKind                       = InputDeviceKind::Gamepad;
            event._deviceIndex                      = padIndex;
            event._payload._gamepadData._bConnected = bConnected ? SW_TRUE : SW_FALSE;
            event._payload._gamepadData._reserved   = 0;
            return event;
        }

        /** @brief 글 이벤트 하나에 실리는 최대 바이트입니다(`makeTextInput` 은 넘치면 글자 경계에서 자른다). 더 긴 글은 나눠 올린다(`InputSubsystem::postWindowTextInput`). */
        static constexpr size_t kMaxTextBytes = constant::buffer::kMax32 - 1;

        static RawInputEvent makeTextInput( string_view text )
        {
            RawInputEvent event{};
            event._type       = RawInputEventKind::TextInput;
            event._deviceKind = InputDeviceKind::Keyboard;
            copyTextPayload( event, text );
            return event;
        }

        /** @brief 조합 글 조각입니다. 칸보다 긴 조합은 `InputSubsystem::postTextComposition` 이 나눠 앞 조각에 @p bContinued 를 켠다. */
        static RawInputEvent makeTextComposition( string_view text, bool bContinued )
        {
            RawInputEvent event{};
            event._type           = RawInputEventKind::TextComposition;
            event._deviceKind     = InputDeviceKind::Keyboard;
            event._bTextContinued = bContinued ? SW_TRUE : SW_FALSE;
            copyTextPayload( event, text );
            return event;
        }

        /**
         * @brief 글 이벤트(`TextInput` · `TextComposition`)의 글입니다. 칸 안의 첫 NUL 까지입니다.
         * @details 칸을 C 문자열로 읽지 않는다. 바깥 파일(입력 리플레이)에서 바이트 그대로 읽은 이벤트는 NUL 이 없을 수 있어 칸 끝에서 멈춘다.
         */
        [[nodiscard]] string_view getText() const
        {
            const utf8* pText  = _payload._textData._arrUTF8;
            size_t      length = 0;
            while ( length < constant::buffer::kMax32 && pText[length] != '\0' )
            {
                ++length;
            }
            return string_view{ pText, length };
        }

    private:
        /**
         * @brief 글자를 페이로드에 담습니다. 넘치면 UTF-8 글자 경계에서 자릅니다.
         * @details 바이트 수로만 자르면 한글 조합 문자열(글자당 3 바이트)이 길 때 마지막 글자의 앞 바이트만 남아서 받는 쪽이 깨진
         *          UTF-8 을 받는다.
         */
        static void copyTextPayload( RawInputEvent& outEvent, string_view text )
        {
            const size_t length = StringUtil::floorToUTF8Boundary( text, kMaxTextBytes );
            if ( length > 0 )
                Memory::copy( outEvent._payload._textData._arrUTF8, text.data(), length );
            outEvent._payload._textData._arrUTF8[length] = '\0';
        }

        // 누름 · 뗌 짝 팩토리가 함께 쓰는 몸통입니다.
        static RawInputEvent makeKey( RawInputEventKind type, Key key, uint16 vk )
        {
            RawInputEvent event{};
            event._type                               = type;
            event._deviceKind                         = InputDeviceKind::Keyboard;
            event._payload._keyData._key              = key;
            event._payload._keyData._nativeVirtualKey = vk;
            return event;
        }

        static RawInputEvent makeMouseButton( RawInputEventKind type, MouseButton btn, int32 x, int32 y )
        {
            RawInputEvent event{};
            event._type                       = type;
            event._deviceKind                 = InputDeviceKind::Mouse;
            event._payload._mouseData._button = btn;
            event._payload._mouseData._x      = x;
            event._payload._mouseData._y      = y;
            return event;
        }

        static RawInputEvent makeWheel( RawInputEventKind type, float32 delta )
        {
            RawInputEvent event{};
            event._type                           = type;
            event._deviceKind                     = InputDeviceKind::Mouse;
            event._payload._mouseData._wheelDelta = delta;
            return event;
        }

        static RawInputEvent makeGamepadButton( RawInputEventKind type, GamepadButton btn, uint8 padIndex )
        {
            RawInputEvent event{};
            event._type                         = type;
            event._deviceKind                   = InputDeviceKind::Gamepad;
            event._deviceIndex                  = padIndex;
            event._payload._gamepadData._button = btn;
            return event;
        }
    };

    // 고르기 한 번이 앞 선택과 어떻게 합쳐지는지(선택 모드)와 수정 키 → 모드 변환입니다.
    // 에디터(씬 뷰 · 계층 · 미리보기 창 · 시퀀서 키 · Output Log 행)와 게임 키트(RTS 유닛 고르기)가 이 열거 하나로 고른다(언리얼 뷰포트 · 아웃라이너의 선택 연산, 유니티 `Selection` + `EventModifiers`).
    /** @brief 선택 모드입니다. 순서가 없는 선택(씬 오브젝트 · 애셋 집합 · 유닛)에는 범위가 없어 `Extend` · `ExtendAdd` 가 `Add` 와 같다. */
    ENUM()
    enum class SelectionMode : uint8
    {
        Replace = 0, ///< 기존 선택을 지우고 새로 선택
        Add,         ///< 기존 선택에 추가
        Remove,      ///< 기존 선택에서 제거
        Toggle,      ///< 이미 선택되어 있으면 제거, 아니면 추가
        Extend,      ///< 목록에서 기준 항목부터 이 항목까지로 바꾼다(Shift)
        ExtendAdd,   ///< 목록에서 기준 항목부터 이 항목까지를 기존 선택에 더한다(Ctrl+Shift, 윈도 탐색기와 같다)
    };

    /** @brief `SelectionMode` 의 변환입니다. */
    struct SelectionModeInfo
    {
        /** @brief 누를 때의 수정 키(@p modifierMask, `ModifierKey` 비트)로 모드를 고릅니다. Ctrl 은 넣고 빼기, Shift 는 범위, 둘 다면 범위를 더한다. */
        [[nodiscard]] static constexpr SelectionMode fromModifiers( uint8 modifierMask )
        {
            const bool bCtrl  = ( modifierMask & ModifierKey::Ctrl ) != 0;
            const bool bShift = ( modifierMask & ModifierKey::Shift ) != 0;
            if ( bShift )
                return bCtrl ? SelectionMode::ExtendAdd : SelectionMode::Extend;
            return bCtrl ? SelectionMode::Toggle : SelectionMode::Replace;
        }
        /** @brief 범위 모드(`Extend` · `ExtendAdd`)이면 true 입니다. */
        [[nodiscard]] static constexpr bool isRange( SelectionMode mode ) { return mode == SelectionMode::Extend || mode == SelectionMode::ExtendAdd; }
    };

    /** @brief 가상 입력이 붙어 있는 동안 OS 입력을 어떻게 처리할지 정합니다. */
    ENUM()
    enum class VirtualInputMode : uint8
    {
        Exclusive = 0, ///< OS 키, 마우스, 패드 이벤트와 패드 폴링, 창 포커스 이벤트, 커서 가두기를 무시합니다(테스트와 시나리오 기본).
        Mixed,         ///< OS 입력과 함께 적용합니다(사람이 보는 데모, 실제 OS 창 상태를 보는 시나리오). 결정적이지 않습니다.
    };

    /**
     * @class IVirtualInputSource
     * @brief 가상 입력 원천의 계약입니다. 시나리오 · 입력 리플레이 · 테스트가 구현하고, `InputSubsystem::attachVirtualInput` 이 붙입니다.
     *        맨 위에 붙은 동안 `beginFrame` 이 프레임마다 한 번 `emitFrame` 을 부릅니다(게임 스레드).
     * @details 프레임 번호는 붙인 뒤 `beginFrame` 횟수(0 부터)다. 벽시계와 무관하므로 같은 원천은 같은 프레임에 같은 이벤트를 낸다.
     *          낸 이벤트는 그 프레임의 OS 이벤트 뒤에 낸 순서대로 적용된다(같은 프레임의 누름과 뗌은 "눌렸었다" 로 인정하며, OS 이벤트와 같은 규칙이다).
     */
    class IVirtualInputSource
    {
    public:
        virtual ~IVirtualInputSource() = default;

        /** @brief @p frameIndex 프레임에 적용할 이벤트를 @p outListEvent 끝에 더합니다. `_bSynthetic` 은 부르는 쪽이 켭니다. */
        virtual void emitFrame( uint32 frameIndex, vector<RawInputEvent>& outListEvent ) = 0;
        /** @brief @p frameIndex 부터 더 낼 이벤트가 없으면 true 입니다. */
        virtual bool isFinished( uint32 frameIndex ) const = 0;

    protected:
        IVirtualInputSource()                                        = default;
        IVirtualInputSource( const IVirtualInputSource& )            = default;
        IVirtualInputSource& operator=( const IVirtualInputSource& ) = default;
    };
} // namespace sw
