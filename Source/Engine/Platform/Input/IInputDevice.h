/**
 * @file IInputDevice.h
 * @brief 입력 장치의 다형 추상 인터페이스와 범용 InputKey 스키마, 로컬 멀티 사용자의 장치 묶음, 활성 장치 글리프 종류와 그 표기 조회입니다.
 * @details 에디터 View 도 include 한다(`InputSubsystem.h` 는 View 가 못 본다). 언리얼 `InputCoreTypes.h` 가 키와 표시 이름을 함께 두는 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RawInputEvent;
    enum class InputBindSource : uint8; // Map/InputMapParams.h

    /** @brief 지금 활성인 입력 장치 타입입니다(UI 글리프 자동 전환용). 입력 매니저를 쥐지 않는 쪽(에디터 View · 글리프 표)도 이 헤더로 읽는다. */
    ENUM()
    enum class InputGlyphStyle : uint8
    {
        KeyboardMouse      ENUMERATOR( DisplayName = "Keyboard & Mouse" ) = 0,
        GamepadXbox        ENUMERATOR( DisplayName = "Xbox Gamepad" ),
        GamepadPlayStation ENUMERATOR( DisplayName = "PlayStation Gamepad" ),
        GamepadSwitch      ENUMERATOR( DisplayName = "Nintendo Switch Gamepad" ),
    };

    /** @brief 입력 장치 종류입니다. 장치를 더하면 여기 열거자와 `IInputDevice.cpp` 의 줄(`InputDeviceTypeInfo`)을 더한다 — 줄이 빠지면 컴파일이 멈춘다. */
    ENUM()
    enum class InputDeviceType : uint8
    {
        Keyboard = 0,
        Mouse,
        Gamepad,
        Touch,
        Custom,
        Count,
    };

    /**
     * @struct InputKey
     * @brief 장치 종류, 장치 인덱스(4인 로컬 게임패드 등), 장치 안 컨트롤 인덱스를 하나로 묶어 식별하는 분기 없는 입력 경로입니다.
     */
    struct SW_API InputKey
    {
        InputDeviceType _deviceType{ InputDeviceType::Keyboard };
        uint8           _deviceIndex{ 0 };
        uint16          _controlIndex{ 0 };

        static constexpr InputKey fromKey( Key key ) noexcept
        {
            return InputKey{ InputDeviceType::Keyboard, 0, static_cast<uint16>( key ) };
        }

        static constexpr InputKey fromMouseButton( MouseButton button ) noexcept
        {
            return InputKey{ InputDeviceType::Mouse, 0, static_cast<uint16>( button ) };
        }

        static constexpr InputKey fromGamepadButton( GamepadButton button, uint8 padIndex = 0 ) noexcept
        {
            return InputKey{ InputDeviceType::Gamepad, padIndex, static_cast<uint16>( button ) };
        }

        /** @brief 손가락 하나입니다(`TouchDevice`). @p pointerIndex 는 닿은 순서로 플랫폼 창이 매긴 번호입니다. */
        static constexpr InputKey fromTouch( uint16 pointerIndex ) noexcept
        {
            return InputKey{ InputDeviceType::Touch, 0, pointerIndex };
        }

        static constexpr InputKey fromCustom( InputDeviceType type, uint16 index, uint8 deviceIndex = 0 ) noexcept
        {
            return InputKey{ type, deviceIndex, index };
        }

        bool operator==( const InputKey& other ) const noexcept
        {
            return _deviceType == other._deviceType && _deviceIndex == other._deviceIndex && _controlIndex == other._controlIndex;
        }

        bool operator!=( const InputKey& other ) const noexcept
        {
            return ( *this == other ) == false;
        }

        bool operator<( const InputKey& other ) const noexcept
        {
            if ( _deviceType != other._deviceType )
                return _deviceType < other._deviceType;
            if ( _deviceIndex != other._deviceIndex )
                return _deviceIndex < other._deviceIndex;
            return _controlIndex < other._controlIndex;
        }

        /** @brief @p text 를 슬롯으로 읽습니다. 형식이 틀리거나 모르는 이름이면 false 를 반환하고 @p outSlot 은 그대로 둡니다. */
        [[nodiscard]] static bool tryParse( string_view text, InputKey& outSlot );
        /** @brief 슬롯의 문자열 표기를 반환합니다. 글로 적지 않는 장치의 슬롯이면 빈 문자열입니다. */
        static string toText( const InputKey& slot );
        /** @brief 화면에 보일 컨트롤 표기("E", PlayStation 이면 "Circle")입니다. 보일 것이 없으면 "?" 입니다. */
        static string toGlyphText( const InputKey& slot, InputGlyphStyle style );
    };

    /** @brief `InputDeviceType` 한 줄입니다 — 슬롯의 글 표기 · 파일 철자 · 컨트롤 이름 · 글리프 · 가상 이벤트. */
    struct InputDeviceTypeInfo
    {
        const utf8*     _pTextPrefix; ///< 슬롯 글 `<접두사>.<컨트롤>` 의 접두사. nullptr 이면 글로 적지 않는 장치
        InputBindSource _bindSource;  ///< `<bind source=…>` 철자(`_bBindable` 일 때만)
        bool            _bBindable;
        bool            _bPadIndex; ///< 접두사 뒤에 패드 번호를 붙이고 그 번호가 슬롯의 장치 번호인지
        /** @brief 컨트롤 번호의 이름입니다. 접두사가 있는 장치는 모두 든다. */
        string ( *_pMakeControlName )( uint16 controlIndex );
        /** @brief 컨트롤 이름을 슬롯으로 읽습니다. 모르는 이름이면 비어 있습니다. */
        optional<InputKey> ( *_pFindControl )( string_view name, uint8 padIndex );
        /** @brief 화면 표기입니다. 보일 것이 없으면 "?" 이고, nullptr 이면 늘 "?" 입니다. */
        string ( *_pMakeControlGlyph )( uint16 controlIndex, InputGlyphStyle style );
        /** @brief 슬롯의 누름 · 뗌 원시 이벤트를 만듭니다. 범위 밖 컨트롤이면 false, nullptr 이면 이 장치는 이벤트를 만들지 않습니다. */
        bool ( *_pTryMakeSlotEvent )( const InputKey& slot, int32 pointerX, int32 pointerY, bool bDown, RawInputEvent& outEvent );

        /** @brief 장치 종류의 줄입니다. 범위 밖(`Count`)이면 nullptr 입니다. */
        [[nodiscard]] static const InputDeviceTypeInfo* find( InputDeviceType type );
    };

    /**
     * @class IInputDevice
     * @brief 모든 하드웨어와 가상 입력 장치가 구현해야 하는 추상 기반 인터페이스입니다.
     */
    class SW_API IInputDevice
    {
    public:
        IInputDevice()          = default;
        virtual ~IInputDevice() = default;

        IInputDevice( const IInputDevice& )            = delete;
        IInputDevice& operator=( const IInputDevice& ) = delete;

        virtual InputDeviceType getDeviceType() const = 0;
        virtual string_view     getDeviceName() const = 0;
        virtual uint32          getDeviceIndex() const { return 0; }
        virtual bool            isConnected() const { return true; }

        /** @brief OS 원시 이벤트를 받거나 하드웨어 API 를 폴링합니다. */
        virtual void poll( float32 deltaTime ) = 0;
        /**
         * @brief 이번 프레임의 폴링이 끝났습니다(`onFrameBegin`, `poll`, 이 함수 순서로 부릅니다).
         * @details 폴링으로 상태를 읽는 장치가 "리셋 직후 처음 읽은 값" 을 이전 값으로 삼아 가짜 엣지를 막는 지점이다.
         */
        virtual void onPolled() {}
        /**
         * @brief 이번 프레임의 원시 이벤트를 모두 적용했습니다(`onPolled` 와 이벤트 적용 뒤, 프레임당 한 번 부릅니다).
         * @details 이벤트마다가 아니라 프레임에 모인 결과로 한 번 계산해야 하는 것(마우스 스무딩)을 여기서 한다.
         *          이벤트마다 계산하면 결과가 폴링 레이트에 따라 달라진다.
         */
        virtual void onEventsDispatched( float32 /*deltaTime*/ ) {}
        /** @brief 새 프레임을 시작할 때 이번 프레임의 임시 상태(Pressed/Released)를 준비합니다. */
        virtual void onFrameBegin( float32 deltaTime ) = 0;
        /** @brief 프레임을 마칠 때 정리합니다. */
        virtual void onFrameEnd() = 0;
        /** @brief 창 포커스를 잃는 등의 이유로 모든 눌림 상태를 강제로 초기화합니다. */
        virtual void resetState() = 0;
        /**
         * @brief 이번 프레임의 순간 값(눌림 · 뗌 · 이동 · 휠)을 따로 두고 비웁니다. 눌림 · 위치는 그대로입니다.
         * @details 배속 프레임의 둘째 게임 걸음부터 누름이 다시 발동하지 않게 `InputSubsystem::hideFrameEdges` 가 부른다. `restoreFrameEdges` 와 짝이고 그 사이에 이벤트를 적용하지 않는다.
         */
        virtual void hideFrameEdges() = 0;
        /** @brief `hideFrameEdges` 가 비운 값을 되돌립니다(걸음이 끝난 뒤 UI · 프레임 관찰자가 본다). */
        virtual void restoreFrameEdges() = 0;

        /** @brief 컨트롤이 현재 눌린 상태인지 반환합니다. */
        virtual bool isControlDown( uint16 controlIndex ) const = 0;
        /** @brief 컨트롤이 이번 프레임에 눌렸는지 반환합니다. */
        virtual bool wasControlPressed( uint16 controlIndex ) const = 0;
        /** @brief 컨트롤이 이번 프레임에 떼어졌는지 반환합니다. */
        virtual bool wasControlReleased( uint16 controlIndex ) const = 0;
    };

    /**
     * @struct InputUserDevices
     * @brief 로컬 멀티의 입력 사용자 한 명이 쓰는 장치 묶음입니다. `InputMap::setUserDevices` 에 넘기면 그 맵은 이 장치만 읽는다.
     * @details 유니티 Input System 의 `InputUser`(사용자마다 짝지은 장치 + 그 장치로 거른 액션)와 언리얼 `IPlatformInputDeviceMapper`(장치 → 플랫폼 사용자) 자리다.
     *          유니티처럼 짝은 사용자에게 남는다. 패드가 끊겼다 돌아와도 같은 사용자다(연결 순서로 다시 짝지으면 두 사람의 캐릭터가 뒤바뀐다).
     */
    struct SW_API InputUserDevices
    {
        optional<uint32> _padIndex;           ///< 짝지은 패드 번호. 없으면 아직 패드를 받지 못했다
        uint8            _bKeyboardMouse : 1; ///< 키보드 · 마우스 · 터치를 쓴다(사용자 0 만)

        InputUserDevices()
            : _padIndex{}
            , _bKeyboardMouse{ SW_FALSE }
        {
        }

        /**
         * @brief 짝이 없는 사용자에게 연결된 패드를 짝짓습니다 — 사용자 1 부터 먼저 받고, 남은 패드를 사용자 0(키보드 · 마우스)이 받는다.
         * @param inoutUsers 사용자 번호 순서. 이미 지은 짝은 패드가 끊겨도 그대로다.
         * @param connectedPads 지금 연결된 패드 번호(오름차순).
         */
        static void pairDevices( vector<InputUserDevices>& inoutUsers, const vector<uint32>& connectedPads );
    };

    class InputMap;

    /**
     * @struct InputGlyphResolver
     * @brief 액션 · 슬롯을 UI 프롬프트 문자열("[ E ]", PlayStation 이면 "[ Circle ]")로 바꿉니다. 액션의 첫 바인딩 중 그 장치로 보일 것이 있는 것을 고릅니다.
     * @details 맵의 공개 읽기 API(`InputMap::getBinding`)만 쓰는 상태 없는 조회라서 맵이 들고 있지 않다.
     *          언리얼 CommonInput 이 Enhanced Input 매핑과 따로 플랫폼별 키 아이콘을 고르는 것과 같은 나눔이다.
     */
    struct SW_API InputGlyphResolver
    {
        /** @brief 맵을 들고 있는 `InputSubsystem` 의 지금 활성 장치(없으면 키보드 · 마우스)로 액션의 표기를 반환합니다. 보일 바인딩이 없으면 "[ ? ]" 입니다. */
        static string findActionGlyph( const InputMap& map, const hashed_string& action );
        /** @brief 실제 장치와 상관없이 @p style 의 표기를 반환합니다(에디터 Glyph Previewer 가 플랫폼별 표기를 나란히 비교한다). */
        static string findActionGlyph( const InputMap& map, const hashed_string& action, InputGlyphStyle style );
        /** @brief 슬롯 하나의 표기(`[ Space ]`)를 반환합니다. 리바인딩 화면이 아직 적용하지 않은 키를 보일 때 씁니다. */
        static string makeSlotGlyph( const InputKey& slot, InputGlyphStyle style );
    };
} // namespace sw
