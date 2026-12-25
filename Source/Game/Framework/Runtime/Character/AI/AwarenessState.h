/**
 * @file AwarenessState.h
 * @brief 잠입의 들킴 단계입니다(모름 → 의심 → 수색 → 발각). 보고 들은 것으로 의심이 쌓이고, 놓치면 수색했다가 가라앉습니다.
 * @details MGS · 고스트 오브 쓰시마 · 스나이퍼 엘리트의 단계 표시 자리다. 씬을 모르는 값이라 감각(`AIPerception`)이 낸 입력만 받는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 들킴 단계입니다. */
    ENUM()
    enum class AwarenessLevel : uint8
    {
        Unaware = 0, ///< 모른다(순찰)
        Suspicious,  ///< 무언가를 느꼈다(그쪽을 본다)
        Searching,   ///< 마지막으로 감지한 곳을 뒤진다
        Alerted      ///< 발각했다
    };

    /** @brief 들킴 단계의 조절 값입니다. */
    REFLECT()
    struct AwarenessSettings
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Sight Gain Rate", Min = 0.0, Tooltip = "Suspicion per second for a fully lit target at point blank" )
        float32 _sightGainRate{ 1.5f };
        PROPERTY( DisplayName = "Noise Gain", Min = 0.0, Tooltip = "Suspicion added per second of heard noise; noise alone never alerts" )
        float32 _noiseGain{ 1.0f };
        PROPERTY( DisplayName = "Decay Rate", Min = 0.0, Tooltip = "Suspicion lost per second while nothing is sensed" )
        float32 _decayRate{ 0.2f };
        PROPERTY( DisplayName = "Suspicious At", Min = 0.0, Max = 1.0 )
        float32 _suspiciousThreshold{ 0.2f };
        PROPERTY( DisplayName = "Search At", Min = 0.0, Max = 1.0 )
        float32 _searchThreshold{ 0.6f };
        PROPERTY( DisplayName = "Search Duration", Min = 0.0, Units = s )
        Duration _searchDuration{ Duration::fromSeconds( 8 ) };
        PROPERTY( DisplayName = "Lose Sight Delay", Min = 0.0, Units = s, Tooltip = "Alerted turns into searching after this long without sensing" )
        Duration _loseSightDelay{ Duration::fromSeconds( 3 ) };
        PROPERTY( DisplayName = "Caution Scale", Min = 1.0, Tooltip = "Sight gain multiplier once this observer has been alerted" )
        float32 _cautionScale{ 1.5f };
        PROPERTY( DisplayName = "Min Visibility", Min = 0.0, Max = 1.0, Tooltip = "Visibility of a target in full darkness" )
        float32 _minVisibility{ 0.25f };
    };

    /** @brief 이번 걸음에 감지한 것입니다. */
    struct AwarenessInput
    {
        float3  _position{};         ///< 감지한 자리(`_bSeen` · `_bHeard` 일 때만 읽는다)
        float32 _closeness{ 0.0f };  ///< 가까움(0 시야 끝 ~ 1 코앞)
        float32 _visibility{ 0.0f }; ///< 밝기에 따른 보임(0 ~ 1)
        uint8   _bSeen{ SW_FALSE };
        uint8   _bHeard{ SW_FALSE };
    };

    /**
     * @struct AwarenessState
     * @brief 관찰자 하나의 의심 게이지와 단계입니다. 시간은 `update` 로만 흐릅니다(결정적).
     */
    REFLECT()
    struct SW_GAME_API AwarenessState
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        float3 _lastKnownPosition{};
        PROPERTY( RuntimeState, Min = 0.0, Max = 1.0 )
        float32 _suspicion{ 0.0f };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _quietTime{ 0.0f }; ///< 마지막으로 감지한 뒤 지난 시간
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _searchTime{ 0.0f };
        PROPERTY( RuntimeState )
        AwarenessLevel _stage{ AwarenessLevel::Unaware };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bCautious{ SW_FALSE }; ///< 한 번 발각한 뒤에는 더 빨리 알아챈다(경계 태세)

        void update( const AwarenessSettings& settings, const AwarenessInput& input, float32 deltaTime );
        /** @brief 볼 것 없이 @p position 을 뒤지러 갑니다(동료의 경보, 시체 발견). 발각 중이면 자리만 바꿉니다. */
        void investigate( const AwarenessSettings& settings, const float3& position );

        /** @brief 단계 이름입니다(`Unaware` · `Suspicious` · `Searching` · `Alerted`). */
        hashed_string getStageName() const;

    private:
        void startSearch( const AwarenessSettings& settings );
    };
} // namespace sw
