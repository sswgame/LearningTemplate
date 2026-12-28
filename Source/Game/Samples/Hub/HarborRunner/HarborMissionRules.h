/**
 * @file HarborMissionRules.h
 * @brief 항구 심부름꾼(`hub.minigames.xml` 의 `harborrunner`)의 순수 규칙 — 닿기(배달) · 미행 · 도주의 판정입니다. 씬을 모른다.
 * @details 판정은 거리 · 수배 단계 · 흐른 시간만 받는다. 값을 씬에서 읽고 결과를 일지 · 부활 흐름에 옮기는 것은 디렉터(`HarborRunnerGameModeComponent`)다.
 *          GTA 3 의 임무 셋(배달 · 미행 · 수배 떨치기)과 같은 자리이고, 수치는 씬의 디렉터 칸이다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 목표 하나를 한 걸음 본 결과입니다. */
    ENUM()
    enum class HarborMissionResult : uint8
    {
        Ongoing = 0, ///< 아직 하는 중이다
        Done,        ///< 목표를 이뤘다(일지에 센다)
        Failed       ///< 들켰거나 놓쳤거나 붙잡혔다(심부름을 그 시작 자리에서 다시 한다)
    };

    /** @brief 미행 중 너무 붙은 채 · 너무 떨어진 채 이어진 시간입니다. 띠 안으로 돌아오면 0 으로 돌아갑니다. */
    REFLECT()
    struct HarborTailTimer
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _tooCloseTime{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _tooFarTime{ 0.0f };
    };

    /** @brief 심부름 판정의 수치와 판정 함수입니다. */
    REFLECT()
    struct HarborMissionRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = m, Tooltip = "A spot counts as reached inside this distance" )
        float32 _reachRadius{ 5.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "An errand marker is taken on foot inside this distance" )
        float32 _acceptRadius{ 1.5f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "The tailed walker notices the runner closer than this" )
        float32 _detectDistance{ 4.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "The tailed walker is out of sight farther than this" )
        float32 _loseDistance{ 22.0f };
        PROPERTY( Min = 0.0, Units = s, Tooltip = "Time the runner may stay too close before the tail fails" )
        Duration _detectGrace{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0, Units = s, Tooltip = "Time the runner may stay too far before the tail fails" )
        Duration _loseGrace{ Duration::fromSeconds( 5 ) };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "A lawman this close arrests the wanted runner" )
        float32 _arrestDistance{ 1.5f };

        /** @brief 지점까지의 거리 @p spotDistance 로 닿았는지 봅니다. @p bNeedsVehicle 이면 몰고 있을 때(@p bDriving)만 닿은 것입니다(짐은 차에 실려 있다). 실패는 없습니다. */
        HarborMissionResult evaluateArrival( float32 spotDistance, bool bDriving, bool bNeedsVehicle ) const;
        /** @brief 심부름 표식까지의 거리 @p markerDistance 로 그 심부름을 받는지 봅니다. 차에 탄 채 지나가면 받지 않습니다(내려서 듣는다). */
        bool canAccept( float32 markerDistance, bool bDriving ) const { return bDriving == false && markerDistance <= _acceptRadius; }
        /**
         * @brief 미행 한 걸음입니다. 들킬 거리 안이나 놓칠 거리 밖에 유예보다 오래 머물면 실패이고, 대상이 길 끝에 닿았을 때 놓칠 거리 안이면 이룬 것입니다.
         * @details 대상이 닿았어도 놓칠 거리 밖이면 유예가 다하기 전에 따라붙어야 한다. 두 시간은 띠 안으로 돌아오면 0 부터 다시 센다 — 잠깐씩 벗어난 것을 쌓아 벌하지 않는다.
         */
        HarborMissionResult evaluateTail( HarborTailTimer& inoutTimer, float32 targetDistance, bool bTargetArrived, GameSeconds frameTime ) const;
        /** @brief 도주 한 걸음입니다. 수배가 풀렸으면 이룬 것이고, 수배 중에 보안관이 체포 거리 안이면 실패입니다. 가까운 보안관이 없으면 @p lawmanDistance 는 비어 있습니다. */
        HarborMissionResult evaluateEscape( int32 wantedLevel, optional<float32> lawmanDistance ) const;
        /** @brief 붙잡혔을 때 무는 벌금입니다 — 현상금 @p bounty 이고, 가진 돈 @p balance 보다 많으면 가진 만큼입니다(빚은 지지 않는다). */
        static int64 computeFine( int32 bounty, int64 balance );
    };
} // namespace sw
