/**
 * @file SwitchPadProtocol.h
 * @brief Nintendo Switch Pro 컨트롤러의 HID 초기화(핸드셰이크 · 보정 읽기 · IMU 켜기 · 전체 보고 방식)와 입력 보고 해석입니다. 장치 없이 돌아 단위 테스트가 가짜 패드로 본다.
 * @details 순서 · 배치의 출처는 Linux `hid-nintendo`(https://github.com/torvalds/linux/blob/master/drivers/hid/hid-nintendo.c)와
 *          SDL `SDL_hidapi_switch.c`(https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_switch.c)입니다. 코드는 옮기지 않고 배치만 따랐다.
 *          응답을 기다리며 멈추지 않는다 — 프레임마다 `takeCommand` 가 낼 것만 내고 `parseInput` 이 응답으로 다음 단계로 넘어간다.
 * shortcut: 사용자 보정(SPI 0x8010 · 0x8026)은 읽지 않고 공장 보정만 쓴다. 조이콘 · 진동은 다루지 않는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"

#include "Engine/Platform/Input/Core/HidPadState.h"

namespace sw
{
    /** @class SwitchPadProtocol @brief Switch Pro 패드 하나의 초기화 상태 기계이자 보고 해석기입니다. */
    class SW_API SwitchPadProtocol
    {
    public:
        static constexpr uint16   kVendorID       = 0x057E;
        static constexpr uint16   kProductID      = 0x2009;
        static constexpr uint32   kMaxCommandSize = 16;
        static constexpr Duration kReplyTimeout   = Duration::fromSeconds( 0.1 );
        static constexpr uint32   kMaxAttempts    = 5;

        SwitchPadProtocol();

        /** @brief 처음부터 다시 초기화합니다(장치를 새로 열 때). */
        void reset();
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
        enum class Step : uint8
        {
            Handshake = 0,
            HighSpeed,
            HandshakeAgain,
            NoTimeout,
            ReadGyroCalibration,
            ReadStickCalibration,
            EnableMotion,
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

        void advance();
        void parseReply( span<const uint8> report );
        void readGyroCalibration( const uint8* pData );
        void readStickCalibration( const uint8* pData );

    private:
        float3    _gyroOffset;
        float3    _gyroScale;   ///< 원시 값에 곱하면 도/초
        StickAxis _arrStick[4]; ///< 왼 X · Y, 오른 X · Y
        Duration  _waited;
        uint32    _attempts;
        Step      _step;
        uint8     _packetNumber; ///< 부명령마다 0 ~ 15 로 돈다
    };
} // namespace sw
