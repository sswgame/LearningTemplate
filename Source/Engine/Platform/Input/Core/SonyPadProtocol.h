/**
 * @file SonyPadProtocol.h
 * @brief DualSense(PS5) · DualShock 4(PS4)의 HID 모션 보정 feature report 와 입력 보고를 읽습니다. 장치 없이 돌아 단위 테스트가 본다.
 * @details 배치와 보정식의 출처는 Linux `hid-playstation`(https://github.com/torvalds/linux/blob/master/drivers/hid/hid-playstation.c)입니다. 코드는 옮기지 않고 배치만 따랐다.
 *          블루투스 CRC32 · USB 무선 동글의 배치는 SDL 3.2.0(zlib) `SDL_hidapi_ps4.c` · `SDL_hidapi_ps5.c` 를 따랐습니다:
 *          https://github.com/libsdl-org/SDL/blob/release-3.2.0/src/joystick/hidapi/SDL_hidapi_ps4.c
 *          출력 보고(진동 · 적응형 방아쇠)의 배치 · 깃발 · 순번 · CRC 씨앗 0xA2 도 `hid-playstation` 의
 *          `dualsense_output_report_common` · `dualshock4_output_report_common` 을 따랐다. 방아쇠 효과 11 바이트가 놓이는 자리와 켜는 깃발은
 *          SDL 3.2.0 `test/testcontroller.c` 의 `DS5EffectsState_t`(https://github.com/libsdl-org/SDL/blob/release-3.2.0/test/testcontroller.c),
 *          효과 바이트의 뜻(0x21 · 0x25 · 0x26, 구역 10 개 · 세기 8 단계)은 https://gist.github.com/Nielk1/6d54cc2c00d2201ccb8c2720ad7538db (MIT)다.
 *          미확인: Sony 가 공개한 HID 출력 문서는 없다(PS5 SDK 는 계약이 든다). 위 셋은 커널 드라이버와 공개 분석이라 펌웨어가 바뀌면 다시 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HidPadState;

    /** @brief 패드 모델입니다. 모델마다 보고 배치가 다릅니다. */
    ENUM()
    enum class SonyPadModel : uint8
    {
        DualSense = 0,
        DualShock4,
    };

    /**
     * @struct SonyPadProtocol
     * @brief 패드 하나의 보고 해석기입니다. 연결 방식(USB · 블루투스)과 패드마다 다른 자이로 보정값을 듭니다.
     */
    REFLECT( DevReflect )
    struct SW_API SonyPadProtocol
    {
        REFLECT_BODY( DevReflect );
        static constexpr uint16 kVendorID                     = 0x054C;
        static constexpr uint16 kDualSenseProductID           = 0x0CE6;
        static constexpr uint16 kDualSenseEdgeProductID       = 0x0DF2;
        static constexpr uint16 kDualShock4ProductID          = 0x05C4;
        static constexpr uint16 kDualShock4V2ProductID        = 0x09CC;
        static constexpr uint16 kDualShock4DongleProductID    = 0x0BA0; ///< USB 무선 동글. 패드가 없어도 열거된다
        static constexpr uint32 kUsbReportSize                = 64;
        static constexpr uint32 kBluetoothReportSize          = 78;
        static constexpr uint32 kDualShock4UsbCalibrationSize = 37;
        static constexpr uint32 kCalibrationSize              = 41; ///< DualSense(USB · BT)와 DualShock 4 BT
        static constexpr uint8  kUsbReportID                  = 0x01;

        static constexpr uint8 kPairingReportID = 0x12; ///< 동글에 붙은 패드의 일련번호 feature report

        static constexpr uint8  kVersionReportID     = 0x20; ///< DualSense 펌웨어 정보 feature report
        static constexpr uint32 kVersionReportSize   = 64;
        static constexpr uint32 kMaxOutputReportSize = kBluetoothReportSize;
        static constexpr uint32 kTriggerEffectSize   = 11; ///< 방아쇠 한쪽의 효과 바이트 수(종류 1 + 인자 10)

        /** @brief 제품 번호의 모델입니다. 동글은 DualShock 4 이고 모르는 번호는 없음입니다. */
        [[nodiscard]] static optional<SonyPadModel> findModel( uint16 productID );

        /**
         * @brief 새 진동 방식(v2)을 쓰는 패드입니다. DualSense Edge 는 늘, DualSense 는 펌웨어 정보 보고(@p versionReport, 첫 바이트가 보고 ID)의 기능 판이 2.21 이상일 때입니다.
         * @details 보고를 못 읽었으면(빈 span) 옛 방식입니다 — 두 패드 모두 옛 방식도 받는다(`hid-playstation` 의 `use_vibration_v2` 주석).
         */
        static bool usesVibrationV2( uint16 productID, span<const uint8> versionReport );

        /** @brief 방아쇠 효과를 패드의 바이트(@p pOutEffect, `kTriggerEffectSize` 개)로 씁니다. 세기가 0 이거나(`Vibration` 은 주파수도) `Off` 면 끄는 값 `05 00 …` 입니다. */
        static void encodeTriggerEffect( const GamepadTriggerEffect& effect, uint8* pOutEffect );

        SonyPadModel         _model{ SonyPadModel::DualSense };
        bool                 _bBluetooth{ false };
        bool                 _bDongle{ false };      ///< DualShock 4 USB 무선 동글. 배치는 USB 이고 보정 값 순서는 블루투스와 같다
        bool                 _bVibrationV2{ false }; ///< `usesVibrationV2` 의 답(DualSense 만)
        bool                 _bOutputDirty{ false }; ///< 보내지 않은 진동 · 방아쇠 값이 있다
        bool                 _bOutputSent{ false };  ///< 출력 보고를 낸 적이 있다(`takeResetReport` 가 닫을 때 되돌린다)
        uint8                _outputSequence{ 0 };   ///< DualSense 블루투스 출력 보고마다 0 ~ 15 로 돈다
        float3               _gyroScale{};
        float32              _lowMotor{ 0.0f };
        float32              _highMotor{ 0.0f };
        GamepadTriggerEffect _arrTriggerEffect[2]{}; ///< `GamepadTrigger` 순서

        uint8  getCalibrationReportID() const;
        uint32 getCalibrationReportSize() const;

        /** @brief 보정 보고(@p report, 첫 바이트가 보고 ID)를 읽습니다. ID · 크기가 다르거나 범위가 0 이면 false 입니다. */
        [[nodiscard]] bool parseCalibration( span<const uint8> report );

        /**
         * @brief 입력 보고 하나를 읽습니다. 블루투스는 전체 보고(DualSense 0x31, DualShock 4 0x11)만 받습니다 —
         *        보정 보고를 읽기 전의 짧은 0x01 은 Windows 가 길이를 채워 주므로 USB 보고로 읽으면 안 된다.
         * @return 보고 ID · 크기가 다르거나, 블루투스 CRC32 가 틀리거나, 패드가 없는 동글의 보고면 false 입니다.
         */
        [[nodiscard]] bool parseInput( span<const uint8> report, HidPadState& outState ) const;

        /** @brief 동글의 입력 보고가 패드 없음을 알립니다(31 번째 바이트의 비트 2). 동글이 아니면 늘 false 입니다. */
        bool isPadAbsent( span<const uint8> report ) const;

        /** @brief `kPairingReportID` 보고에 붙은 패드의 일련번호가 있습니다(여섯 바이트 중 0 아닌 것). 빈 동글은 0 만 준다. */
        static bool hasPairedSerial( span<const uint8> report );

        /** @brief 두 모터 세기 [0, 1] 를 둡니다(@p low 는 왼쪽 저주파, @p high 는 오른쪽 고주파). `takeOutputReport` 가 냅니다. */
        void setVibration( float32 low, float32 high );
        /** @brief 방아쇠 한쪽의 효과를 둡니다. 적응형 방아쇠가 없는 모델이면 false 입니다. */
        [[nodiscard]] bool setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect );

        /**
         * @brief 보내지 않은 진동 · 방아쇠 값이 있으면 출력 보고 하나를 @p outBytes 에 씁니다. 패드는 받은 값을 다음 보고까지 유지하므로 바뀔 때만 냅니다.
         * @return 쓴 바이트 수(USB 는 DualSense 48 · DualShock 4 32, 블루투스는 78 이고 끝 4 바이트가 CRC32)이고 보낼 것이 없거나 @p outBytes 가 작으면 0 입니다.
         *         장치의 출력 보고 길이까지 0 으로 채우는 것은 부르는 쪽입니다.
         */
        [[nodiscard]] uint32 takeOutputReport( span<uint8> outBytes );

        /**
         * @brief 진동과 방아쇠 효과를 끄는 출력 보고를 씁니다. 출력 보고를 낸 적이 없으면 0 입니다.
         * @details 패드는 프로세스가 끝나도 마지막 값을 계속 내므로 장치를 닫기 전에 보낸다.
         */
        [[nodiscard]] uint32 takeResetReport( span<uint8> outBytes );

        /** @brief 블루투스 출력 보고의 CRC32 입니다. HIDP 머리 바이트 0xA2 와 보고 앞 74 바이트를 잇습니다. @p pReport 는 `kBluetoothReportSize` 바이트 이상입니다. */
        static uint32 computeOutputChecksum( const uint8* pReport );

    private:
        /** @brief 적응형 방아쇠가 있는 모델입니다(DualSense · DualSense Edge). */
        bool supportsTriggerEffect() const { return _model == SonyPadModel::DualSense; }
        FUNCTION( TestCallable )
        uint8 getInputReportID() const;
        /**
         * @brief 블루투스 입력 보고의 CRC32 입니다. HIDP 머리 바이트 0xA1 과 보고 앞 74 바이트를 잇고, 그 뒤 4 바이트(리틀 엔디언)와 견줍니다.
         * @details @p pReport 는 `kBluetoothReportSize` 바이트 이상입니다.
         */
        FUNCTION( TestCallable )
        static uint32 computeInputChecksum( const uint8* pReport );
    };
} // namespace sw
