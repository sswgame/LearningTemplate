/**
 * @file RawInputEvent.h
 * @brief OS 창 스레드와 백그라운드 입력 폴러에서 생기는 정밀 원시 입력 이벤트 패킷입니다.
 */
#pragma once
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/BitUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Input/GamepadButton.h"
#include "Engine/Input/IInputDevice.h"
#include "Engine/Input/Key.h"

namespace sw
{
    namespace ModifierKey
    {
        inline constexpr uint8 None  = 0;
        inline constexpr uint8 Ctrl  = BitUtil::bit( 0 );
        inline constexpr uint8 Shift = BitUtil::bit( 1 );
        inline constexpr uint8 Alt   = BitUtil::bit( 2 );
        inline constexpr uint8 Super = BitUtil::bit( 3 );
        /** @brief 아는 수정 키 비트 전부입니다. 이보다 큰 마스크는 모르는 비트를 가진 것입니다(파일에서 읽은 마스크의 범위 검사). */
        inline constexpr uint8 All = Ctrl | Shift | Alt | Super;
    } // namespace ModifierKey

    /** @brief 원시 입력 이벤트 종류입니다. */
    enum class RawInputEventKind : uint8
    {
        None = 0,
        KeyDown,
        KeyUp,
        MouseMove,
        MouseButtonDown,
        MouseButtonUp,
        MouseDoubleClick,
        MouseWheel,
        MouseWheelHorizontal,
        GamepadAxis,
        GamepadButtonDown,
        GamepadButtonUp,
        GamepadConnectionChanged,
        TextInput,
        TextComposition,
        FocusGained,
        FocusLost,
        PointerEntered, ///< 포인터가 창 안으로 들어왔습니다. 값은 뒤에 덧붙입니다(리플레이 파일에 번호가 저장됩니다).
        PointerLeft,    ///< 포인터가 창 밖으로 나갔습니다.
        MouseRawDelta,  ///< 위치 없이 장치가 보고한 이동량(Win32 WM_INPUT)만 담습니다. 위치를 건드리지 않습니다.
        TouchDown,      ///< 손가락이 닿았습니다(`_touchData`). 값은 뒤에 덧붙입니다(리플레이 파일에 번호가 남는다).
        TouchMove,      ///< 닿은 손가락이 움직였습니다.
        TouchUp,        ///< 손가락이 떨어졌습니다.
    };

    /**
     * @struct RawInputEvent
     * @brief 락프리 큐로 스레드 사이에 안전하게 넘기는 원시 입력 이벤트 구조체입니다.
     */
    struct RawInputEvent
    {
        RawInputEventKind      _type{ RawInputEventKind::None };
        InputDeviceKind        _deviceKind{ InputDeviceKind::Keyboard };
        uint8                  _deviceIndex{ 0 };
        uint8                  _modifierMask{ 0 }; /**< ModifierKey::Ctrl | Shift | Alt | Super */
        uint8                  _bRepeat        : 1;
        uint8                  _bSynthetic     : 1; /**< 가상 입력 원천(`IVirtualInputSource`)이 낸 이벤트입니다. `InputSubsystem::beginFrame` 이 켭니다. */
        uint8                  _bEditorUI      : 1; /**< 에디터 UI(ImGui)가 받은 키를 엔진 입력 맵에 넘긴 이벤트입니다(`EditorInputActionSubsystem`). 배타 가상 입력이 OS 이벤트를 버려도 이것은 남는다 — 시나리오가 ImGui 에 넣은 키가 같은 길로 닿는다. */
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
        } _payload{};

        RawInputEvent()
            : _type{ RawInputEventKind::None }
            , _deviceKind{ InputDeviceKind::Keyboard }
            , _deviceIndex{ 0 }
            , _modifierMask{ 0 }
            , _bRepeat{ SW_FALSE }
            , _bSynthetic{ SW_FALSE }
            , _bEditorUI{ SW_FALSE }
            , _bTextContinued{ SW_FALSE }
            , _reserved{ 0 }
            , _frameFraction{ 0.0f }
            , _timeMicroseconds{ 0 }
            , _payload{} {}

        /** @brief 손가락 이벤트입니다. @p type 은 `TouchDown` · `TouchMove` · `TouchUp` 입니다. */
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

        static RawInputEvent makeKeyDown( Key key, uint16 vk = 0, bool bRepeat = false, uint8 modifierMask = 0 )
        {
            RawInputEvent event{};
            event._type                               = RawInputEventKind::KeyDown;
            event._deviceKind                         = InputDeviceKind::Keyboard;
            event._modifierMask                       = modifierMask;
            event._bRepeat                            = bRepeat ? SW_TRUE : SW_FALSE;
            event._payload._keyData._key              = key;
            event._payload._keyData._nativeVirtualKey = vk;
            return event;
        }

        static RawInputEvent makeKeyUp( Key key, uint16 vk = 0, uint8 modifierMask = 0 )
        {
            RawInputEvent event{};
            event._type                               = RawInputEventKind::KeyUp;
            event._deviceKind                         = InputDeviceKind::Keyboard;
            event._modifierMask                       = modifierMask;
            event._payload._keyData._key              = key;
            event._payload._keyData._nativeVirtualKey = vk;
            return event;
        }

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

        static RawInputEvent makeMouseButtonDown( MouseButton btn, int32 x = 0, int32 y = 0, uint8 modifierMask = 0 )
        {
            RawInputEvent event{};
            event._type                       = RawInputEventKind::MouseButtonDown;
            event._deviceKind                 = InputDeviceKind::Mouse;
            event._modifierMask               = modifierMask;
            event._payload._mouseData._button = btn;
            event._payload._mouseData._x      = x;
            event._payload._mouseData._y      = y;
            return event;
        }

        static RawInputEvent makeMouseButtonUp( MouseButton btn, int32 x = 0, int32 y = 0, uint8 modifierMask = 0 )
        {
            RawInputEvent event{};
            event._type                       = RawInputEventKind::MouseButtonUp;
            event._deviceKind                 = InputDeviceKind::Mouse;
            event._modifierMask               = modifierMask;
            event._payload._mouseData._button = btn;
            event._payload._mouseData._x      = x;
            event._payload._mouseData._y      = y;
            return event;
        }

        static RawInputEvent makeMouseDoubleClick( MouseButton btn, int32 x = 0, int32 y = 0, uint8 modifierMask = 0 )
        {
            RawInputEvent event{};
            event._type                       = RawInputEventKind::MouseDoubleClick;
            event._deviceKind                 = InputDeviceKind::Mouse;
            event._modifierMask               = modifierMask;
            event._payload._mouseData._button = btn;
            event._payload._mouseData._x      = x;
            event._payload._mouseData._y      = y;
            return event;
        }

        static RawInputEvent makeMouseWheel( float32 delta )
        {
            RawInputEvent event{};
            event._type                           = RawInputEventKind::MouseWheel;
            event._deviceKind                     = InputDeviceKind::Mouse;
            event._payload._mouseData._wheelDelta = delta;
            return event;
        }

        static RawInputEvent makeMouseHorizontalWheel( float32 delta )
        {
            RawInputEvent event{};
            event._type                           = RawInputEventKind::MouseWheelHorizontal;
            event._deviceKind                     = InputDeviceKind::Mouse;
            event._payload._mouseData._wheelDelta = delta;
            return event;
        }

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

        static RawInputEvent makeGamepadButtonDown( GamepadButton btn, uint8 padIndex = 0 )
        {
            RawInputEvent event{};
            event._type                         = RawInputEventKind::GamepadButtonDown;
            event._deviceKind                   = InputDeviceKind::Gamepad;
            event._deviceIndex                  = padIndex;
            event._payload._gamepadData._button = btn;
            return event;
        }

        static RawInputEvent makeGamepadButtonUp( GamepadButton btn, uint8 padIndex = 0 )
        {
            RawInputEvent event{};
            event._type                         = RawInputEventKind::GamepadButtonUp;
            event._deviceKind                   = InputDeviceKind::Gamepad;
            event._deviceIndex                  = padIndex;
            event._payload._gamepadData._button = btn;
            return event;
        }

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

    private:
        /**
         * @brief 글자를 페이로드에 담습니다. 넘치면 UTF-8 글자 경계에서 자릅니다.
         * @details 바이트 수로만 자르면 한글 조합 문자열(글자당 3 바이트)이 길 때 마지막 글자의 앞 바이트만 남아서 받는 쪽이 깨진
         *          UTF-8 을 받는다.
         */
        static void copyTextPayload( RawInputEvent& outEvent, string_view text )
        {
            size_t length = text.size() < kMaxTextBytes ? text.size() : kMaxTextBytes;
            if ( length < text.size() )
            {
                // 잘리는 위치가 연속 바이트(10xxxxxx)면 그 글자의 선두 바이트 앞까지 물러난다.
                length = StringUtil::backOffToUTF8CharacterStart( text.data(), length );
            }
            if ( length > 0 )
                Memory::copy( outEvent._payload._textData._arrUTF8, text.data(), length );
            outEvent._payload._textData._arrUTF8[length] = '\0';
        }
    };
} // namespace sw
