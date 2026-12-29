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

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @class PadClaimTracker
     * @brief 패드 칸들이 함께 드는 하드웨어 표입니다(XInput 사용자 번호 · HID 장치). 한 패드를 두 칸이 쥐지 않게 하고, 초기화에 답하지 않은 HID 장치를 한동안 건너뛰며, 한 번에 한 칸만 패드를 찾게 합니다.
     * @details 입력을 폴링하는 스레드 하나만 쓴다(잠금 없음). HID 장치는 열 때 쓴 경로 글로, XInput 패드는 사용자 번호로 가린다.
     *          칸이 쥔 패드는 뽑힐 때까지 그 칸의 것이다 — 칸 번호를 XInput 사용자 번호에 묶으면 HID 패드가 쥔 칸과 같은 번호의 XInput 패드가 나중에 꽂힐 때
     *          HID 패드가 다른 칸으로 밀려 그 사람의 패드 번호가 바뀐다(SDL 의 조이스틱 인스턴스 id · 유니티 Input System 의 장치 id 도 연결된 동안 그대로다).
     *          찾기는 없는 XInput 사용자를 묻고 HID 장치마다 `CreateFile` 을 하므로 칸 넷이 저마다 찾지 않게 가장 낮은 빈 칸 하나만 찾는다 — 패드는 낮은 칸부터 찬다.
     */
    class SW_API PadClaimTracker
    {
    public:
        /** @brief 답하지 않은 장치(Joy-Con 이 빠진 충전 그립 칸 등)를 다시 열어 보기까지 건너뛰는 훑기 수입니다(훑기는 1 초 간격). */
        static constexpr uint32 kRejectedScanCount = 10;

        PadClaimTracker() = default;

        /**
         * @brief 빈 칸 @p slotIndex 가 지금 패드를 찾아도 됩니다. 더 낮은 칸이 패드를 찾는 중이면 false 입니다.
         * @details true 면 이 칸이 찾는 칸이 되고 건너뛰는 장치의 남은 훑기 수가 하나 줍니다. 패드를 얻으면 `stopSeeking` 으로 자리를 내줍니다.
         */
        [[nodiscard]] bool startScan( uint32 slotIndex );
        /** @brief @p slotIndex 칸이 패드(XInput 이든 HID 든)를 얻어 더 찾지 않습니다. */
        void stopSeeking( uint32 slotIndex );

        /**
         * @brief 꽂혀 있는 XInput 사용자(@p connectedUserMask 의 비트 번호가 사용자 번호) 가운데 어느 칸도 쥐지 않은 가장 낮은 번호를 쥡니다. 없으면 빈 값입니다.
         * @details 찾는 칸(`startScan`)이 부른다. 패드를 쥔 칸은 묻지 않으므로 그 칸과 같은 번호의 XInput 패드가 꽂혀도 쥔 패드를 놓지 않는다.
         */
        [[nodiscard]] optional<uint32> claimXInputUser( uint32 connectedUserMask );
        /**
         * @brief @p slotIndex 칸이 쥔 XInput 사용자 번호를 놓습니다(패드가 뽑혔다). 이 칸이 다시 패드를 찾습니다.
         * @details 놓는 순간 찾는 칸을 이 칸으로 내린다. 위의 빈 칸이 찾는 채로 두면 잠깐 끊긴 무선 패드를 그 칸이 쥐어 패드 번호가 바뀐다. 더 낮은 칸이 찾는 중이면 그대로다.
         */
        void releaseXInputUser( uint32 slotIndex, uint32 userIndex );

        /** @brief 다른 칸이 쥐지 않았고 건너뛰는 중도 아닌 HID 장치입니다. */
        bool isAvailable( const wstring& path ) const;
        void addClaim( const wstring& path );
        /** @brief @p slotIndex 칸이 쥔 HID 장치를 놓습니다. 찾는 칸은 `releaseXInputUser` 와 같이 이 칸으로 내려갑니다. */
        void removeClaim( uint32 slotIndex, const wstring& path );
        /** @brief 초기화에 답하지 않은 장치를 `kRejectedScanCount` 번의 훑기 동안 건너뛰게 합니다. */
        void addRejected( const wstring& path );

    private:
        /** @brief 건너뛰는 장치 하나입니다. */
        struct Rejected
        {
            wstring _path{};
            uint32  _remainingScanCount{ 0 };
        };

        /** @brief 패드를 놓은 @p slotIndex 칸이 다시 찾습니다. 더 낮은 칸이 찾는 중이면 그대로 둡니다. */
        void restartSeeking( uint32 slotIndex );

    private:
        vector<wstring>  _listClaimedPath{};
        vector<Rejected> _listRejected{};
        optional<uint32> _seekingSlot{};
        uint32           _claimedXInputUserMask{ 0 }; ///< 칸이 쥔 XInput 사용자 번호의 비트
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
        /** @param slotIndex 이 패드를 드는 패드 칸 번호입니다(놓을 때 그 칸이 다시 찾는다). */
        HidGamepad( uint32 slotIndex, shared_ptr<PadClaimTracker> pClaimTracker );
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

        /** @brief 실린 진동 · 방아쇠 명령을 입력을 읽지 않고 보냅니다(폴링을 쉬는 프레임). 입력을 내기 전(`isReady` 가 false)인 패드에는 아무것도 하지 않습니다. */
        void flushOutput( float32 deltaTime );
        /** @brief 모터 세기 [0, 1] 를 싣습니다. 다음 `read` · `flushOutput` 이 보냅니다. */
        bool setVibration( float32 lowFrequency, float32 highFrequency );
        /** @brief 방아쇠 한쪽의 적응형 효과를 싣습니다. 다음 `read` · `flushOutput` 이 보냅니다. DualSense 가 아니면 false 입니다. */
        bool setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect );

    private:
        static constexpr uint32 kMaxChannelCount = 2;

        ENUM()
        enum class Type : uint8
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
        shared_ptr<PadClaimTracker> _pClaimTracker;
        Channel                     _arrChannel[kMaxChannelCount];
        SonyPadProtocol             _sony;
        uint32                      _slotIndex;
        uint32                      _channelCount;
        Type                        _type;
        uint8                       _bSonyState         : 1; ///< Sony 입력 보고를 하나 받았다
        uint8                       _bOpenFailureLogged : 1; ///< 1 초마다 다시 열어 보므로 실패 로그는 한 번만 남긴다
        uint8                       _bLost              : 1; ///< 읽기 · 쓰기가 실패했다(뽑힘). 닫을 때 끄는 보고를 쓰지 않는다
    };
} // namespace sw
