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

#include "Engine/Input/IInputDevice.h"
#include "Engine/InputCore/GamepadButton.h"
#include "Engine/InputCore/Key.h"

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

        /** @brief 수정 키 하나의 비트 · 좌우 키 · 데이터 이름(`<bind modifier="Ctrl+Shift">`) · 화면 표기입니다. 판정 · 리매핑 파일 · 글리프가 이 표 하나를 본다. */
        struct Info
        {
            uint8       _bit;
            Key         _left;
            Key         _right;
            const utf8* _pName;
            const utf8* _pGlyph;
        };
        inline constexpr Info kArrInfo[] = {
            { Ctrl, Key::LeftControl, Key::RightControl,  "Ctrl",  "Ctrl"},
            {Shift,   Key::LeftShift,   Key::RightShift, "Shift", "Shift"},
            {  Alt,     Key::LeftAlt,     Key::RightAlt,   "Alt",   "Alt"},
            {Super,   Key::LeftSuper,   Key::RightSuper, "Super",   "Win"},
        };

        /** @brief @p key 가 수정 키(좌우 어느 쪽이든)면 그 비트, 아니면 `None` 입니다. */
        inline constexpr uint8 findBit( Key key )
        {
            for ( const Info& info : kArrInfo )
            {
                if ( key == info._left || key == info._right )
                    return info._bit;
            }
            return None;
        }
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
        [[maybe_unused]] uint8 _reservedLayout{ 0 }; /**< 빈 칸. 원시 입력 리플레이 덩이가 이 배치를 바이트로 쓰므로(`ReplayRawInputTrack`) 칸을 빼면 `ReplayFile` 판을 올려야 한다(그 파일의 static_assert 가 크기 · 칸 자리를 묶는다). */
        uint8                  _bRepeat        : 1;  /**< 이미 눌린 키의 누름(자동 반복)입니다. 플랫폼이 아니라 `InputSubsystem::beginFrame` 이 키 상태로 채운다. */
        uint8                  _bSynthetic     : 1;  /**< 가상 입력 원천(`IVirtualInputSource`)이 낸 이벤트입니다. `InputSubsystem::beginFrame` 이 켭니다. */
        uint8                  _bEditorUI      : 1;  /**< 에디터 UI(ImGui)가 받은 키를 엔진 입력 맵에 넘긴 이벤트입니다(`EditorInputActionSubsystem`). 배타 가상 입력이 OS 이벤트를 버려도 이것은 남는다 — 시나리오가 ImGui 에 넣은 키가 같은 길로 닿는다. */
        uint8                  _bTextContinued : 1;  /**< 조합 글(`TextComposition`)이 칸보다 길어 다음 이벤트로 이어진다 — 받는 쪽은 이어 붙여 마지막 조각에서 한 번 넘긴다. */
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
            , _reservedLayout{ 0 }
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

        static RawInputEvent makeKeyDown( Key key, uint16 vk = 0 )
        {
            RawInputEvent event{};
            event._type                               = RawInputEventKind::KeyDown;
            event._deviceKind                         = InputDeviceKind::Keyboard;
            event._payload._keyData._key              = key;
            event._payload._keyData._nativeVirtualKey = vk;
            return event;
        }

        static RawInputEvent makeKeyUp( Key key, uint16 vk = 0 )
        {
            RawInputEvent event{};
            event._type                               = RawInputEventKind::KeyUp;
            event._deviceKind                         = InputDeviceKind::Keyboard;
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

        static RawInputEvent makeMouseButtonDown( MouseButton btn, int32 x = 0, int32 y = 0 )
        {
            RawInputEvent event{};
            event._type                       = RawInputEventKind::MouseButtonDown;
            event._deviceKind                 = InputDeviceKind::Mouse;
            event._payload._mouseData._button = btn;
            event._payload._mouseData._x      = x;
            event._payload._mouseData._y      = y;
            return event;
        }

        static RawInputEvent makeMouseButtonUp( MouseButton btn, int32 x = 0, int32 y = 0 )
        {
            RawInputEvent event{};
            event._type                       = RawInputEventKind::MouseButtonUp;
            event._deviceKind                 = InputDeviceKind::Mouse;
            event._payload._mouseData._button = btn;
            event._payload._mouseData._x      = x;
            event._payload._mouseData._y      = y;
            return event;
        }

        static RawInputEvent makeMouseDoubleClick( MouseButton btn, int32 x = 0, int32 y = 0 )
        {
            RawInputEvent event{};
            event._type                       = RawInputEventKind::MouseDoubleClick;
            event._deviceKind                 = InputDeviceKind::Mouse;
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

// 고르기 한 번이 앞 선택과 어떻게 합쳐지는지(선택 모드)와 수정 키 → 모드 변환입니다.
// 에디터(씬 뷰 · 계층 · 미리보기 창 · 시퀀서 키 · Output Log 행)와 게임 키트(RTS 유닛 고르기)가 이 열거 하나로 고른다(언리얼 뷰포트 · 아웃라이너의 선택 연산, 유니티 `Selection` + `EventModifiers`).
namespace sw
{
    /** @brief 선택 모드입니다. 순서가 없는 선택(씬 오브젝트 · 애셋 집합 · 유닛)에는 범위가 없어 `Extend` · `ExtendAdd` 가 `Add` 와 같다. */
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
} // namespace sw

namespace sw
{
    /** @brief 가상 입력이 붙어 있는 동안 OS 입력을 어떻게 처리할지 정합니다. */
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
