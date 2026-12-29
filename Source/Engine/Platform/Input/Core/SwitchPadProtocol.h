/**
 * @file SwitchPadProtocol.h
 * @brief Nintendo Switch Pro 컨트롤러 · Joy-Con 의 HID 초기화(핸드셰이크 · 보정 읽기 · IMU · 진동 켜기 · 전체 보고 방식), 입력 보고 해석, 진동 보고입니다. 장치 없이 돌아 단위 테스트가 가짜 패드로 본다.
 * @details 순서 · 배치의 출처는 Linux `hid-nintendo`(https://github.com/torvalds/linux/blob/master/drivers/hid/hid-nintendo.c)와
 *          SDL `SDL_hidapi_switch.c`(https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_switch.c)입니다. 코드는 옮기지 않고 배치만 따랐다.
 *          응답을 기다리며 멈추지 않는다 — 프레임마다 `takeCommand` 가 낼 것만 내고 `parseInput` 이 응답으로 다음 단계로 넘어간다.
 *          사용자 보정(SPI 0x8010 · 0x8026, 앞 2 바이트 B2 A1 이 있을 때 공장 보정을 덮는다)의 배치와 진동 진폭 식은
 *          https://github.com/dekuNukem/Nintendo_Switch_Reverse_Engineering (`spi_flash_notes.md` · `rumble_data_table.md`)의 사실을 따랐다.
 *          Joy-Con 한 짝의 버튼 · 스틱 · 자이로 방향은 SDL 3.2.0(zlib) `SDL_hidapi_switch.c` 를 따랐다.
 *          충전 그립(0x200E)은 Joy-Con 마다 HID 장치 하나를 내고 USB 핸드셰이크 뒤 장치 정보로 좌우를 읽는다(hid-nintendo `joycon_init` · `joycon_read_info`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Time/Duration.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HidPadState;

    /** @brief Switch 컨트롤러 종류입니다. */
    ENUM()
    enum class SwitchPadType : uint8
    {
        Pro = 0,
        JoyConLeft,
        JoyConRight,
        ChargingGrip, ///< USB 충전 그립의 한 칸(HID 장치 둘 가운데 하나). 초기화가 장치 정보를 읽어 `JoyConLeft` · `JoyConRight` 로 바꾼다
    };

    /** @class SwitchPadProtocol @brief Switch 컨트롤러 하나(Pro 또는 Joy-Con 한 짝)의 초기화 상태 기계이자 보고 해석기입니다. */
    REFLECT( DevReflect )
    class SW_API SwitchPadProtocol
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr uint16   kVendorID          = 0x057E;
        static constexpr uint16   kProductID         = 0x2009;
        static constexpr uint16   kJoyConLeftID      = 0x2006;
        static constexpr uint16   kJoyConRightID     = 0x2007;
        static constexpr uint16   kChargingGripID    = 0x200E;
        static constexpr Duration kVibrationInterval = Duration::fromSeconds( 0.03 ); ///< 진동 보고 사이의 최소 간격(SDL)
        static constexpr Duration kVibrationRefresh  = Duration::fromSeconds( 0.05 ); ///< 켜진 진동을 다시 보내는 간격(SDL)
        static constexpr uint32   kMaxCommandSize    = 16;
        static constexpr Duration kReplyTimeout      = Duration::fromSeconds( 0.1 );
        static constexpr uint32   kMaxAttempts       = 5;

        SwitchPadProtocol();

        /** @brief 제품 번호의 컨트롤러 종류입니다. 모르는 번호는 없음입니다. */
        [[nodiscard]] static optional<SwitchPadType> findType( uint16 productID );

        /**
         * @brief 두 HID 장치를 패드 하나로 묶을 수 있습니다. 블루투스 Joy-Con 은 좌우 한 짝, 충전 그립은 그립의 두 칸입니다.
         * @details 그립의 칸은 초기화 전에는 좌우를 모른다 — 답하지 않는 칸(Joy-Con 이 빠진 자리)은 초기화가 실패로 알린다.
         */
        static bool canPair( SwitchPadType first, SwitchPadType second );

        /**
         * @brief 처음부터 다시 초기화합니다(장치를 새로 열 때). 블루투스 Joy-Con 은 USB 핸드셰이크를 건너뛰고 가로로 쥔 것으로 읽습니다.
         * @details 충전 그립은 USB 핸드셰이크 뒤 장치 정보(부명령 0x02)로 좌우를 정하고 세로로 쥔 것으로 읽습니다. 핸드셰이크에 답이 없으면 실패입니다(hid-nintendo `joycon_init`).
         */
        void          reset( SwitchPadType type = SwitchPadType::Pro );
        SwitchPadType getType() const { return _type; }
        /** @brief Joy-Con 좌우 한 쌍으로 쓰면 false 로 둡니다(세로로 쥔 Pro 와 같은 자리). */
        void setSideways( bool bSideways ) { _bSideways = bSideways ? SW_TRUE : SW_FALSE; }

        /** @brief 두 모터 세기 [0, 1] 입니다(@p low 는 저주파, @p high 는 고주파). `takeCommand` 가 진동 보고로 냅니다. */
        void setVibration( float32 low, float32 high );

        /** @brief 좌우 Joy-Con 의 상태를 패드 하나로 합칩니다. 스틱 · 트리거는 제 쪽, 버튼은 합, 자이로는 오른쪽입니다(SDL). */
        static HidPadState mergeJoyConStates( const HidPadState& left, const HidPadState& right );
        /** @brief 전체 입력 보고를 읽을 수 있습니다. */
        bool isReady() const { return _step == Step::Ready; }
        /** @brief 응답이 없어 초기화를 그만뒀습니다. */
        bool hasFailed() const { return _step == Step::Failed; }

        /**
         * @brief 지금 보낼 출력 보고를 @p outBytes 에 씁니다. 응답을 기다리는 중이면 시간만 셉니다.
         * @return 쓴 바이트 수이고 보낼 것이 없으면 0 입니다. 장치의 출력 보고 길이까지 0 으로 채우는 것은 부르는 쪽입니다.
         */
        [[nodiscard]] uint32 takeCommand( float32 deltaSeconds, span<uint8> outBytes );

        /**
         * @brief 입력 보고 하나를 받습니다. 초기화 응답(0x81 · 0x21)은 다음 단계로 넘기고, 전체 보고(0x30)는 @p outState 에 씁니다.
         * @return @p outState 를 새로 썼으면 true 입니다.
         */
        [[nodiscard]] bool parseInput( span<const uint8> report, HidPadState& outState );

        /**
         * @brief 원시 IMU 축(evdev 모션 노드와 같은 순서)을 센서 좌표(+X 오른쪽 · +Y 위 · +Z 플레이어 쪽)로 바꿉니다(SDL `SendSensorUpdate`).
         */
        static float3 toSensorGyro( const float3& rawAxes ) { return float3{ -rawAxes._y, rawAxes._z, -rawAxes._x }; }

    private:
        ENUM()
        enum class Step : uint8
        {
            Handshake = 0,
            HighSpeed,
            HandshakeAgain,
            NoTimeout,
            ReadDeviceInfo, ///< 충전 그립만 거친다
            ReadGyroCalibration,
            ReadStickCalibration,
            ReadUserMotionCalibration,
            ReadUserStickCalibration,
            EnableMotion,
            EnableVibration,
            SetReportMode,
            Ready,
            Failed,
        };

        /** @brief 스틱 한 축의 원시 중심과 양쪽 폭입니다(12 비트). */
        struct StickAxis
        {
            float32 _center;
            float32 _above;
            float32 _below;

            float32 normalize( uint32 raw ) const;
        };

        /** @brief 답이 없어도 다음으로 넘어가는 단계입니다. */
        static bool isOptionalStep( Step step );
        void        advance();
        uint32      takeVibration( float32 deltaSeconds, span<uint8> outBytes );
        void        parseReply( span<const uint8> report );
        void        readGyroCalibration( const uint8* pData );
        void        readStick( uint32 stickIndex, const uint8* pData );
        void        readUserStickCalibration( const uint8* pData );
        /** @brief 진폭 [0, 1] 둘을 진동 4 바이트(한 쪽)로 씁니다. 0 · 0 은 쉬는 값 `00 01 40 40` 입니다. */
        FUNCTION( TestCallable )
        static void encodeVibration( float32 low, float32 high, uint8* pOutFour );

    private:
        float3        _gyroOffset;
        float3        _gyroScale;   ///< 원시 값에 곱하면 도/초
        StickAxis     _arrStick[4]; ///< 왼 X · Y, 오른 X · Y
        Duration      _waited;
        Duration      _sinceVibration;
        float32       _vibrationLow;
        float32       _vibrationHigh;
        uint32        _attempts;
        Step          _step;
        SwitchPadType _type;
        uint8         _packetNumber; ///< 출력 보고마다 0 ~ 15 로 돈다
        uint8         _bSideways       : 1;
        uint8         _bVibrationDirty : 1;
    };
} // namespace sw
