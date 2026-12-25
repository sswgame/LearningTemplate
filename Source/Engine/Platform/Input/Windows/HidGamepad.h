/**
 * @file HidGamepad.h
 * @brief XInput 이 내지 않는 패드(DualSense · DualShock 4 · Switch Pro · Joy-Con · 충전 그립)를 Windows HID 로 여는 형식입니다.
 * @details GameInput 의 모션 API 는 v0 에서만 있고 v1 에서 빠졌으며 새 판은 재배포 패키지를 함께 내야 해 HID 를 직접 읽는다.
 *          출처: https://learn.microsoft.com/en-gb/gaming/gdk/docs/reference/input/gameinput-v0/structs/gameinputmotionstate-v0
 *          열거 · 열기: https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/finding-and-opening-a-hid-collection
 *          읽기 · 쓰기: https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/obtaining-hid-reports
 *          좌우 Joy-Con 은 HID 장치 둘이라 칸 둘을 열어 패드 하나로 합친다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/Windows/ScopedWindowsHandle.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/HidPadState.h"
#include "Engine/Platform/Input/Core/SonyPadProtocol.h"
#include "Engine/Platform/Input/Core/SwitchPadProtocol.h"

namespace sw
{
    /**
     * @class HidPadClaimTracker
     * @brief 패드 칸들이 함께 드는 HID 장치 표입니다. 한 장치를 두 칸이 열지 않게 하고, 초기화에 답하지 않은 장치를 한동안 건너뛰며, 한 번에 한 칸만 HID 목록을 훑게 합니다.
     * @details 입력을 폴링하는 스레드 하나만 쓴다(잠금 없음). 장치는 열 때 쓴 경로 글로 가린다.
     *          훑기는 HID 장치마다 `CreateFile` 을 하므로 칸 넷이 저마다 훑지 않게 가장 낮은 빈 칸 하나만 훑는다 — 패드는 낮은 칸부터 찬다.
     */
    class SW_API HidPadClaimTracker
    {
    public:
        /** @brief 답하지 않은 장치(Joy-Con 이 빠진 충전 그립 칸 등)를 다시 열어 보기까지 건너뛰는 훑기 수입니다(훑기는 1 초 간격). */
        static constexpr uint32 kRejectedScanCount = 10;

        HidPadClaimTracker() = default;

        /**
         * @brief @p slotIndex 칸이 지금 HID 목록을 훑어도 됩니다. 더 낮은 칸이 패드를 찾는 중이면 false 입니다.
         * @details true 면 이 칸이 찾는 칸이 되고 건너뛰는 장치의 남은 훑기 수가 하나 줍니다. 패드를 얻으면 `stopSeeking` 으로 자리를 내줍니다.
         */
        [[nodiscard]] bool startScan( uint32 slotIndex );
        /** @brief @p slotIndex 칸이 패드(XInput 이든 HID 든)를 얻어 더 찾지 않습니다. */
        void stopSeeking( uint32 slotIndex );

        /** @brief 다른 칸이 쥐지 않았고 건너뛰는 중도 아닌 장치입니다. */
        bool isAvailable( const wstring& path ) const;
        void addClaim( const wstring& path );
        void removeClaim( const wstring& path );
        /** @brief 초기화에 답하지 않은 장치를 `kRejectedScanCount` 번의 훑기 동안 건너뛰게 합니다. */
        void addRejected( const wstring& path );

    private:
        /** @brief 건너뛰는 장치 하나입니다. */
        struct Rejected
        {
            wstring _path{};
            uint32  _remainingScanCount{ 0 };
        };

        vector<wstring>  _listClaimedPath{};
        vector<Rejected> _listRejected{};
        optional<uint32> _seekingSlot{};
    };

    /**
     * @class HidGamepad
     * @brief 다른 칸이 쥐지 않은 첫 지원 패드 하나(Joy-Con 은 좌우 한 쌍 · 충전 그립의 두 칸까지)를 겹친 I/O 로 열어 매 프레임 쌓인 보고를 기다리지 않고 읽습니다.
     * shortcut: Joy-Con 짝은 여는 순간에만 맞춘다(나중에 붙은 반대쪽은 다른 칸의 한 짝 패드가 된다). 짝을 다시 맞추는 요청이 오면 더한다.
     *           DualShock 4 진동은 모터 깃발만 켠다 — 라이트바를 함께 받아야 하는 서드파티 호환 패드에서 진동이 안 나면 라이트바 값을 함께 보낸다.
     */
    class HidGamepad
    {
    public:
        explicit HidGamepad( shared_ptr<HidPadClaimTracker> pClaimTracker );
        ~HidGamepad();

        HidGamepad( const HidGamepad& )            = delete;
        HidGamepad& operator=( const HidGamepad& ) = delete;

        /** @brief 꽂혀 있고 다른 칸이 쥐지 않은 지원 패드를 찾아 엽니다. HID 목록을 훑으므로 간격을 두고 부릅니다. */
        [[nodiscard]] bool open();
        /** @brief 장치를 닫고 쥔 표시를 풉니다. Sony 패드는 닫기 전에 진동 · 방아쇠 효과를 끕니다(패드는 마지막 값을 계속 낸다). */
        void close();
        bool isOpen() const { return _channelCount > 0; }
        /** @brief 입력을 내는 상태입니다. Sony 는 보고를 하나 받아야 하고 Switch 는 초기화가 끝나야 참입니다. */
        bool isReady() const;

        /**
         * @brief 쌓인 입력 보고를 모두 읽고 보낼 명령이 있으면 보냅니다. 스틱 · 버튼은 마지막 보고, 각속도는 읽은 보고의 평균입니다.
         * @return 읽기 · 쓰기가 실패하거나(뽑힘 · 동글의 패드가 꺼짐) 패드 초기화가 실패하면 false 입니다. 새 보고가 없으면 직전 상태를 그대로 줍니다.
         */
        [[nodiscard]] bool read( float32 deltaTime, HidPadState& outState );

        /** @brief 모터 세기 [0, 1] 를 싣습니다. 다음 `read` 가 보냅니다. */
        bool setVibration( float32 lowFrequency, float32 highFrequency );
        /** @brief 방아쇠 한쪽의 적응형 효과를 싣습니다. 다음 `read` 가 보냅니다. DualSense 가 아니면 false 입니다. */
        bool setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect );

    private:
        static constexpr uint32 kMaxChannelCount = 2;

        enum class Kind : uint8
        {
            Sony = 0,
            Switch,
        };

        /** @brief HID 장치 하나입니다. */
        struct Channel
        {
            ScopedWindowsHandle _device{};
            ScopedWindowsHandle _readEvent{};
            ScopedWindowsHandle _writeEvent{};
            OVERLAPPED          _overlapped{};
            OVERLAPPED          _writeOverlapped{};
            vector<uint8>       _buffer{};
            vector<uint8>       _writeBuffer{};
            wstring             _path{};
            SwitchPadProtocol   _switch{};
            HidPadState         _state{};
            bool                _bReadPending{ false };
            bool                _bWritePending{ false };
        };

        /** @brief 열 수 있는 지원 패드면 다음 칸에 엽니다. 첫 칸이 찼으면 그 짝(`SwitchPadProtocol::canPair`)만 받습니다. */
        void openPath( const wchar_t* pPath );
        /** @brief 더 열 것이 없습니다(칸 하나짜리 패드를 열었거나 Joy-Con 두 짝을 열었다). */
        bool isComplete() const;
        void closeChannel( Channel& channel );
        /** @brief 다음 보고의 읽기를 겁니다. 실패하면 false 입니다. */
        [[nodiscard]] static bool requestRead( Channel& channel );
        /** @brief @p bytes 를 장치의 출력 보고 길이로 채워 겹친 쓰기를 겁니다. 버퍼가 작거나 쓰기가 실패하면 false 입니다. */
        [[nodiscard]] static bool startWrite( Channel& channel, span<const uint8> bytes );
        /** @brief Switch 초기화 · 진동 명령이나 Sony 진동 · 방아쇠 보고를 보냅니다. 앞 쓰기가 끝나지 않았으면 다음 프레임에 봅니다. */
        [[nodiscard]] bool writeCommand( Channel& channel, float32 deltaTime );
        /** @brief Sony 패드의 진동 · 방아쇠 효과를 끄는 보고를 보내고 나가기를 잠깐 기다립니다. 출력 보고를 낸 적이 없으면 아무것도 하지 않습니다. */
        void               writeResetReport( Channel& channel );
        [[nodiscard]] bool readChannel( Channel& channel, float32 deltaTime, HidPadState& outState );
        void               logOpenFailureOnce( const utf8* pReason );

    private:
        shared_ptr<HidPadClaimTracker> _pClaimTracker;
        Channel                        _arrChannel[kMaxChannelCount];
        SonyPadProtocol                _sony;
        uint32                         _channelCount;
        Kind                           _kind;
        uint8                          _bSonyState         : 1; ///< Sony 입력 보고를 하나 받았다
        uint8                          _bOpenFailureLogged : 1; ///< 1 초마다 다시 열어 보므로 실패 로그는 한 번만 남긴다
        uint8                          _bLost              : 1; ///< 읽기 · 쓰기가 실패했다(뽑힘). 닫을 때 끄는 보고를 쓰지 않는다
    };
} // namespace sw
