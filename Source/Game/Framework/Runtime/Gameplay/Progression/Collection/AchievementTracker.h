/**
 * @file AchievementTracker.h
 * @brief 통계(`PlayerStats`)의 변화를 듣고 업적(`AchievementDef`)을 풀며, 푼 업적과 통계 값을 플랫폼 서비스(`IPlatformServices`)에 넘깁니다.
 * @details - 업적 정의는 통계 카탈로그에 함께 있다(`StatCatalog::getAchievements`). 조건 통계가 모두 문턱에 닿고 앞 단계(`previous`)가 풀렸으면 푼다 — 스팀의 "진행 통계" 업적, 언리얼
 *            `IOnlineAchievements` 의 진행률 100 % 와 같은 자리다(기억에 의존). 푼 업적은 다시 잠기지 않는다.
 *          - 값이 바뀐 통계마다 플랫폼에 정수 값을 넘긴다(`setStat`) — 플랫폼 쪽 진행 표시가 같은 통계를 본다. 시간 통계는 초를 버림한 값이다.
 *          - 상태(푼 업적 id)는 프로필과 함께 저장한다(`writeState` · `readState`). 읽은 뒤 `syncToPlatform` 으로 플랫폼에 다시 알린다(다른 기계 · 오프라인에서 푼 업적).
 *            읽기는 알림을 내지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    struct AchievementCondition;
    struct AchievementDef;
    struct StatChange;

    class IPlatformServices;
    class PlayerStats;
    class StatCatalog;

    /**
     * @class AchievementTracker
     * @brief 프로필 하나의 업적 상태입니다. 게임 스레드에서 씁니다.
     */
    class SW_GAME_API AchievementTracker
    {
    public:
        using UnlockDelegate = Delegate<void( const AchievementDef& achievement )>;

        /**
         * @brief 카탈로그 · 통계 · 플랫폼(모두 빌림, 이 객체보다 오래 산다)을 잇고 통계 변화를 듣습니다. 푼 업적은 비어 있습니다.
         * @details 기본 생성자가 없다: 카탈로그 없는 추적기를 형식으로 만들 수 없으므로 메서드가 널을 검사하지 않는다. 통계가 듣는 쪽 목록에 `this` 를 걸므로 옮기지 못하고 제자리에서 만든다(`optional::emplace`).
         *          @p catalog 는 먼저 `validate` 를 통과해야 한다.
         */
        AchievementTracker( const StatCatalog& catalog, PlayerStats& stats, IPlatformServices& platform );

        AchievementTracker( const AchievementTracker& )            = delete;
        AchievementTracker& operator=( const AchievementTracker& ) = delete;

        /** @return 업적이 카탈로그에 없는 통계 · 앞 단계를 보거나 앞 단계가 돌고 돌면 오류를 남기고 false 입니다(그 업적은 풀 수 없다). */
        [[nodiscard]] static bool validate( const StatCatalog& catalog );

        bool isUnlocked( const hashed_string& achievementID ) const;
        /** @brief 진행률(0 ~ 1)입니다. 조건마다의 비율의 평균이고 풀린 업적은 1 입니다. 최소 통계는 닿기 전까지 0 입니다. */
        float64 computeProgress( const AchievementDef& achievement ) const;
        uint32  getUnlockedCount() const { return static_cast<uint32>( _listUnlocked.size() ); }
        /** @brief 푼 업적을 모두 플랫폼에 다시 알립니다(읽은 뒤 · 플랫폼을 바꾼 뒤). */
        void syncToPlatform();
        /** @brief 업적을 풀 때 부를 델리게이트를 등록하고 그 구독을 돌려줍니다(알림 UI · 텔레메트리). */
        [[nodiscard]] Subscription registerUnlockListener( const UnlockDelegate& listener );

        /** @brief 푼 업적 id 목록입니다. 읽을 때 카탈로그에 없는 id 는 경고하고 버립니다(정의를 지운 업적이 풀린 채 남지 않고, 나머지는 잃지 않는다). */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        void onStatChanged( const StatChange& change );
        /** @brief 앞 단계가 풀렸고 조건이 모두 닿았으면 풉니다. */
        void tryUnlock( const AchievementDef& achievement );
        void unlock( const AchievementDef& achievement );
        /** @brief 조건의 통계 기록이 있고 문턱에 닿았으면 true 입니다. */
        bool isMet( const AchievementCondition& condition ) const;

    private:
        vector<hashed_string>                            _listUnlocked;
        unordered_map<hashed_string, vector<uint32>>     _mapWatchers; ///< 통계 id → 그 통계를 보는 업적의 카탈로그 순번(생성 때 한 번 만든다. 변화마다 업적 전부를 훑지 않는다)
        Subscription                                     _statSubscription;
        MulticastDelegate<void( const AchievementDef& )> _unlockMulticast;
        const StatCatalog&                               _catalog;
        const PlayerStats&                               _stats;
        IPlatformServices&                               _platform;
    };
} // namespace sw
