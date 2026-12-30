/**
 * @file MicrophoneDevice.h
 * @brief 마이크 입력의 세기 · 표본을 읽는 장치와, 그 세기에서 입김을 가려내는 판정입니다.
 * @details 입력은 플레이어가 설정에서 동의했고 게임이 켜 달라고 할 때만 연다(개인 정보 — 상용 콘솔도 마이크는 명시적으로 켠다). 장치는 표본을 저장하지 않는다.
 *          표본을 받는 쪽은 음성 채팅으로 같은 판의 사람에게 보낼 수 있고(동의 문구가 그렇게 말한다) 파일에 쓰지 않는다.
 *          연령 제한은 게임 층의 콘텐츠 규칙(`ContentRulesComponent::isMicrophoneAllowed`)이 더 건다.
 *          Windows(waveIn) · Linux(ALSA) · Android(AAudio, 처음 열 때 RECORD_AUDIO 권한을 한 번 묻는다) · 웹(getUserMedia)이다.
 *          Android 는 허락 전에 `open` 이 false 이고, 웹은 권한 대화가 비동기라 `open` 이 true 여도 허락 전에는 표본이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 입김으로 보는 조건입니다. */
    REFLECT()
    struct BreathRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "RMS level of full scale that counts as blowing" )
        float32 _level{ 0.2f };
        PROPERTY( Min = 0.0, Units = s, Tooltip = "The level must hold this long" )
        Duration _holdTime{ Duration::fromMilliseconds( 150 ) };
    };

    /**
     * @class BreathDetector
     * @brief 세기가 문턱을 넘은 채 `_holdTime` 이 지나면 한 번 true 입니다. 문턱 아래로 내려가야 다시 셉니다.
     */
    class SW_API BreathDetector
    {
    public:
        [[nodiscard]] bool update( const BreathRules& rules, GameSeconds frameTime, float32 level );

    private:
        Duration _heldTime{};
        bool     _bFired{ false }; ///< NOLINT(sw-bool-flag): 선언 기본값이 필요한 한 칸이다
    };

    class IMicrophoneBackend;

    /**
     * @class MicrophoneDevice
     * @brief 기본 녹음 장치 하나입니다. 게임 스레드에서 열고, 프레임마다 `pollLevel` 로 읽습니다(콜백 · 스레드 없음).
     */
    class SW_API MicrophoneDevice final
    {
    public:
        MicrophoneDevice();
        ~MicrophoneDevice();

        MicrophoneDevice( const MicrophoneDevice& )            = delete;
        MicrophoneDevice& operator=( const MicrophoneDevice& ) = delete;

        /** @brief 플레이어가 녹음에 동의했는지(`privacy.microphone`, 기본 꺼짐)입니다. */
        static bool hasConsent();

        /** @brief 기본 녹음 장치를 16 kHz 모노로 엽니다. 동의 · 장치 · OS 권한 · 구현이 없으면 false 입니다. 이미 열려 있으면 true 입니다. */
        [[nodiscard]] bool open();
        void               close();
        bool               isOpen() const;
        /**
         * @brief 지난 호출 뒤에 들어온 표본의 RMS(0 ~ 1)입니다. 닫혀 있거나 새 표본이 없으면 앞 값(닫혔으면 0)입니다.
         * @param pOutListSample 주면 그 표본(16 kHz 모노)을 녹음 순서대로 끝에 붙입니다. 세기와 표본은 같은 한 번의 읽기에서 나온다.
         */
        float32 pollLevel( vector<int16>* pOutListSample = nullptr );

    private:
        unique_ptr<IMicrophoneBackend> _pBackend;
        float32                        _level; ///< 마지막으로 읽은 세기(`pollLevel`)
    };
} // namespace sw
