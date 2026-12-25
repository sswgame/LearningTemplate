/**
 * @file HeroShooterDemoComponent.h
 * @brief 히어로 슈터 · 루트 슈터 · 동행 규칙의 시연입니다. 영웅 교체와 궁극기(`HeroRoster`), 공동 이벤트(`PublicEvent`), 전술 일시정지(`PauseOrders` ·
 *        `GameSpeedControl`), 낯선 플레이어 동행(`StrangerBond`), 시즌 등급(`PeriodicProgress`), 겹 음악을 개발 명령으로 몹니다.
 * @details 일시정지 중에는 궁극기 · 이벤트 시한 · 동행 충전이 멈추고 명령만 모입니다. 시나리오: `dev/game/automation/gameplay/hero_shooter.scenario.xml`.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/Flow/GameSpeedControl.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HeroRoster.h"
#include "Game/Framework/Runtime/Gameplay/Match/PublicEvent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PauseOrders.h"
#include "Game/Framework/Runtime/Gameplay/Party/StrangerBond.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class HeroShooterDemoComponent
     * @brief 자리 0 이 플레이어입니다. 상태는 문자열 칸(`_heroText` 등)으로 보입니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Hero Shooter Demo", Tooltip = "Hero swap, public event, tactical pause, stranger companion, season track and layered music" )
    class HeroShooterDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit HeroShooterDemoComponent( GameObject& owner );
        ~HeroShooterDemoComponent() override;

        HeroPickResult pickHero( int32 seatIndex, const hashed_string& hero, bool bInSpawn );
        void           hitEnemy( int32 seatIndex, int32 hitCount );
        bool           useUltimate( int32 seatIndex );
        void           startEvent();
        void           contribute( int32 participant, int32 amount );
        void           advanceBonus( int32 amount );
        void           togglePause();
        void           issueOrder( int32 member, const hashed_string& action, int32 target );
        /** @brief 낯선 사람을 나에게서 @p distance m 에 둡니다. */
        void moveStranger( float32 distance );
        void ping( int32 sender );
        /** @brief 내 에너지를 써서 짧게 납니다. 모자라면 false 입니다. */
        bool dash( float32 cost );
        /** @brief 오른 시즌 등급의 보상을 하나 받습니다. */
        bool claimSeasonReward();

        const string& getHeroText() const { return _heroText; }
        const string& getEventText() const { return _eventText; }
        const string& getSeasonText() const { return _seasonText; }

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        /** @brief 규칙 상태를 문자열 칸에 옮깁니다. 음악 강도 파라미터도 여기서 바꿉니다. */
        void refreshState();
        /** @brief 이벤트가 끝났으면 내 보상 등급만큼 시즌 점수를 한 번 줍니다. */
        void grantEventReward();

    private:
        PROPERTY( Category = "Hero Shooter" )
        HeroRosterRules _rosterRules{};
        PROPERTY( Category = "Hero Shooter" )
        PublicEventRules _eventRules{};
        PROPERTY( Category = "Hero Shooter" )
        StrangerBondRules _bondRules{};
        PROPERTY( Category = "Hero Shooter" )
        PeriodicProgressRules _liveRules{};
        PROPERTY( Category = "Hero Shooter", Tooltip = "Time scale range of the tactical pause" )
        GameSpeedRange _speedRange{};
        PROPERTY( Category = "Hero Shooter", Min = 0, Tooltip = "Day number the demo plays on (no wall clock, so the run is repeatable)" )
        int64 _seasonDay{ 0 };
        PROPERTY( Category = "Hero Shooter", Min = 1 )
        int32 _seatCount{ 2 };
        PROPERTY( Category = "Hero Shooter", Tooltip = "Adaptive music; the layer driven by hero.intensity plays while an event runs" )
        AssetRef<AudioMusicAsset> _music{};

        PROPERTY( RuntimeState )
        HeroRoster _roster{};
        PROPERTY( RuntimeState )
        PublicEvent _publicEvent{};
        PROPERTY( RuntimeState )
        PauseOrders _orders{};
        PROPERTY( RuntimeState )
        StrangerBond _bond{};
        PROPERTY( RuntimeState )
        GameSpeedControl _speed{};
        PROPERTY( RuntimeState )
        PeriodicProgress _progress{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _strangerDistance{ 20.0f };
        PROPERTY( RuntimeState )
        uint8 _bRewardGranted : 1;

        PROPERTY( RuntimeState )
        string _heroText{}; ///< 자리마다 "영웅:궁극기%"
        PROPERTY( RuntimeState )
        string _eventText{}; ///< "단계 진행 보상등급"
        PROPERTY( RuntimeState )
        string _orderText{}; ///< "대기 n / 실행 ..."
        PROPERTY( RuntimeState )
        string _executedText{};
        PROPERTY( RuntimeState )
        string _bondText{}; ///< "내 에너지 상대 에너지 신호 수"
        PROPERTY( RuntimeState )
        string _seasonText{}; ///< "등급 마지막 받은 보상"
        PROPERTY( RuntimeState )
        string _seasonReward{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _musicIntensity{ 0 };
    };
} // namespace sw
