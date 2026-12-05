/**
 * @file LinuxGamepadDevice.h
 * @brief Linux 커널 조이스틱 API(/dev/input/jsN) 기반 게임패드 구현입니다(GamepadDevice 상속).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Countdown.h"

#include "Engine/Input/Devices/GamepadDevice.h"

namespace sw
{
    /**
     * @class LinuxGamepadDevice
     * @brief Linux 커널 조이스틱 API(/dev/input/jsN)로 하드웨어 게임패드를 폴링하는 GamepadDevice 구현입니다.
     *
     * @note 버튼과 축 배치는 Xbox 호환 컨트롤러의 xpad 드라이버 규격을 기준으로 매핑합니다.
     *       다른 드라이버와 컨트롤러는 배치가 다를 수 있으므로(SDL 의 게임패드 매핑 DB 같은 보정이 없습니다)
     *       실제 하드웨어에서 확인한 뒤 필요하면 LinuxGamepadDevice.cpp 의 kAxisXxx 와 버튼 인덱스를 조정하십시오.
     * @note 커널 조이스틱 API 자체는 럼블(force feedback)을 지원하지 않습니다. setVibration() 은
     *       같은 물리 장치의 evdev(/dev/input/eventN) 노드를 sysfs 에서 찾아 EV_FF 로 시도하고,
     *       찾지 못하거나 실패하면 조용히 false 를 반환합니다.
     */
    class SW_API LinuxGamepadDevice : public GamepadDevice
    {
    public:
        explicit LinuxGamepadDevice( uint32 userIndex = 0 );
        virtual ~LinuxGamepadDevice() override;

        LinuxGamepadDevice( const LinuxGamepadDevice& )            = delete;
        LinuxGamepadDevice& operator=( const LinuxGamepadDevice& ) = delete;

        void poll( float32 deltaTime ) override;

        bool setVibration( float32 leftMotor, float32 rightMotor ) override;
        void stopVibration() override;

        /**
         * @brief joydev 버튼 맵(JSIOCGBTNMAP 의 커널 키 코드)이 게임패드나 조이스틱인지 판정합니다.
         * @details 조이스틱이나 게임패드 버튼(BTN_JOYSTICK 부터 BTN_DIGI 앞까지, BTN_TRIGGER_HAPPY 대역)이 하나라도 있어야 true 이다.
         *          joydev 는 절대 좌표 축만 있으면 마우스나 태블릿에도 jsN 을 만든다. 가상 머신의 절대 좌표 마우스(Hyper-V)는
         *          (0, 0) 에서 축이 -32767 로 고정되어 왼쪽 스틱이 늘 (-1, 1) 로 기운 패드가 된다. 그런 장치는 열지 않는다.
         */
        static bool isGamepadButtonMap( const uint16* pButtonCode, uint32 buttonCount );

        /** @brief non-blocking `read()` 한 번의 결과를 어떻게 다룰지입니다. */
        enum class JoystickReadResult : uint8
        {
            Event,        ///< js_event 하나를 통째로 읽었다
            Empty,        ///< 대기 중인 이벤트가 없다(EAGAIN)
            Interrupted,  ///< 신호에 끊겼다(EINTR). 다시 읽는다
            Disconnected, ///< 파일 끝(0) · 부분 읽기 · 그 밖의 오류(ENODEV 등). joydev 는 이벤트를 통째로만 주므로 셋 다 장치가 사라진 것이다
        };
        /** @brief `read()` 가 돌려준 @p bytesRead 와 그 직후의 @p errorCode(errno)로 결과를 가릅니다. */
        [[nodiscard]] static JoystickReadResult classifyJoystickRead( int64 bytesRead, int32 errorCode );

    protected:
        bool isHardwareConnected() const override { return _bConnected == SW_TRUE; }

    private:
        /** @brief /dev/input/js{_deviceIndex} 를 열어 봅니다. 실패하면 다음 poll 에서 재시도 타이머로 다시 시도합니다. */
        void tryOpenJoystick();
        /** @brief 열려 있는 조이스틱 fd를 닫고 연결 해제 상태로 전환합니다. */
        void closeJoystick();
        /** @brief non-blocking read 로 대기 중인 js_event 를 모두 꺼내며 버튼과 축 상태를 갱신합니다. */
        void pollJoystickEvents();
        /** @brief sysfs에서 같은 장치의 evdev 노드를 찾아 force-feedback fd를 엽니다. */
        void tryOpenForceFeedback();
        /** @brief force-feedback fd를 닫고 관련 상태를 리셋합니다. */
        void closeForceFeedback();

        /** @brief 끊긴 동안 다시 열어 보는 간격입니다(XInput 과 같다). */
        static constexpr Duration kReconnectInterval = Duration::fromSeconds( 1 );

    private:
        int32                  _fdJoystick;        /**< /dev/input/jsN 파일 디스크립터입니다. 연결 전이면 constant::invalid_index::kInt32(POSIX open() 실패 규약과 같은 -1)입니다. */
        int32                  _fdForceFeedback;   /**< 대응하는 /dev/input/eventN 파일 디스크립터입니다(럼블용). 없으면 constant::invalid_index::kInt32 입니다. */
        int16                  _ffEffectID;        /**< ioctl( EVIOCSFF ) 로 업로드한 FF_RUMBLE 이펙트 ID 입니다. 없으면 constant::invalid_index::kInt16 입니다. */
        uint16                 _ffStrongMagnitude; /**< 마지막으로 업로드한 강모터 세기입니다. 같은 값이면 다시 업로드하지 않습니다. */
        uint16                 _ffWeakMagnitude;   /**< 마지막으로 업로드한 약모터 세기입니다. */
        RealCountdown          _reconnectTimer;    /**< 연결되지 않은 상태에서 다시 열기까지 남은 시간입니다. XInput 과 같이 폴링 남발을 막습니다. */
        uint8                  _bConnected        : 1;
        uint8                  _bHasForceFeedback : 1; /**< _fdForceFeedback 이 유효하고 이펙트 업로드까지 성공했는지 나타냅니다. */
        [[maybe_unused]] uint8 _reservedPad       : 6;
    };
} // namespace sw
