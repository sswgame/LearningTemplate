/**
 * @file HeroShooterDemoComponent.h
 * @brief 히어로 슈터 · 루트 슈터 · 동행 규칙의 시연입니다. 영웅 교체와 궁극기(`HeroRoster`), 공동 이벤트(`PublicEvent`), 전술 일시정지(`PauseOrders` ·
 *        `GameSpeedControl`), 낯선 플레이어 동행(`StrangerBond`), 시즌 등급(`PeriodicProgress`), 레이드 보스의 체간 일격(`StrikeState`)과 쓰러진 영웅의 부활 · 회생
 *        (`HealthStateMachine`), 전투 강도에 따르는 겹 음악(`AIDirectorIntensityModel`)을 개발 명령으로 몹니다.
 * @details 일시정지 중에는 궁극기 · 이벤트 시한 · 동행 충전 · 체력 · 전투 강도가 멈추고 명령만 모입니다. 체간 일격 · 회생은 세키로, 동료 부활은 히어로 슈터의 것이고,
 *          음악의 강도 네 단계(탐색 0 · 산발 1 · 중간 2 · 격전 3)는 둠의 겹 음악 갈래를 빌렸다. 시나리오: `dev/game/automation/gameplay/hero_shooter.scenario.xml`.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/Flow/GameSpeedControl.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorIntensityModel.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"
#include "Game/Framework/Runtime/Gameplay/Match/HeroRoster.h"
#include "Game/Framework/Runtime/Gameplay/Match/PublicEvent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PauseOrders.h"
#include "Game/Framework/Runtime/Gameplay/Party/StrangerBond.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 자리 하나의 목숨입니다 — 영웅 체력과 남은 회생 표식. */
    REFLECT()
    struct HeroSeatLife
    {
        REFLECT_BODY();
        PROPERTY( RuntimeState )
        HealthStateMachine _health{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _reviveCharge{ 0 };
    };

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
        /** @brief 자리 @p seatIndex 가 레이드 보스를 칩니다. 체간(경직 게이지)이 0 이 되면 무너져 일격 처치가 열립니다. */
        void strikeBoss( int32 seatIndex, float32 damage, float32 poiseDamage );
        /**
         * @brief 체간이 무너진 보스를 일격 처치합니다(세키로의 인살). 표식이 남았으면 보스가 체력을 채워 다시 서고, 마지막 표식이면 죽습니다. 못 하면 false 입니다.
         * @details 처치한 자리는 궁극기 몫(`_executionUltimateHits`)과 회생 표식 하나를 얻습니다(상한 `_maxReviveCharges`).
         */
        bool executeBoss( int32 seatIndex );
        /**
         * @brief 자리 @p attackerSeat 의 영웅이 상대 팀 @p targetSeat 의 영웅을 칩니다. 피해에 역할 상성(`HeroRosterRules::_listRoleDamage`)을 곱하고 때린 자리의 궁극기를 채웁니다.
         * @return 같은 팀이거나, 어느 쪽이든 영웅이 없거나 서 있지 않으면 false 입니다.
         */
        [[nodiscard]] bool strikeHero( int32 attackerSeat, int32 targetSeat, float32 damage );
        /** @brief 자리 @p seatIndex 의 영웅을 쓰러뜨립니다(기절 — 일으킬 때까지 누워 있다). */
        void downHero( int32 seatIndex );
        /**
         * @brief @p reviverSeat 가 쓰러진 @p targetSeat 를 일으키기 시작합니다(끝나면 일으킨 자리가 궁극기 몫 `_reviveUltimateHits` 를 얻는다).
         *        같은 자리면 회생 표식 하나를 써서 그 자리에서 바로 일어납니다(세키로의 회생). 쓰러지지 않았거나 일으킬 수 없으면 false 입니다.
         */
        bool reviveHero( int32 reviverSeat, int32 targetSeat );

        const string& getHeroText() const { return _heroText; }
        const string& getEventText() const { return _eventText; }
        const string& getSeasonText() const { return _seasonText; }
        const string& getBossText() const { return _bossText; }
        const string& getLifeText() const { return _lifeText; }
        const string& getOpponentText() const { return _opponentText; }
        int32         getMusicIntensity() const { return _musicIntensity; }

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        /** @brief 상태 복원이 영웅 체력 목록을 다시 세웠을 때 데이터의 체력 설정(상태에 싣지 않는다)을 다시 줍니다. */
        void onGameStarted() override;
        void updateGame( GameSeconds frameTime ) override;

    private:
        /** @brief 규칙 상태를 문자열 칸에 옮깁니다. 음악 강도 파라미터도 여기서 바꿉니다. */
        void refreshState();
        /** @brief 이벤트가 끝났으면 내 보상 등급만큼 시즌 점수를 한 번 줍니다. */
        void grantEventReward();
        /** @brief 이번 걸음에 끝난 부활마다 일으킨 자리의 궁극기를 채웁니다. */
        void grantReviveRewards();
        bool isValidSeat( int32 seatIndex ) const { return 0 <= seatIndex && seatIndex < static_cast<int32>( _listSeatLife.size() ); }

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
        PROPERTY( Category = "Hero Shooter", Min = 0, Tooltip = "Seats of the opposing team; they come after the seats of my team" )
        int32 _opponentSeatCount{ 0 };
        PROPERTY( Category = "Hero Shooter", Tooltip = "Adaptive music; its layers follow hero.intensity (0 exploration, 1 incidental, 2 medium, 3 high combat)" )
        AssetRef<AudioMusicAsset> _music{};
        PROPERTY( Category = "Hero Shooter", Tooltip = "Health of the raid boss; its poise is the posture gauge" )
        HealthRules _bossHealthRules{};
        PROPERTY( Category = "Hero Shooter", Tooltip = "Deathblow marks and damage scales of the raid boss" )
        StrikeRules _bossStrikeRules{};
        PROPERTY( Category = "Hero Shooter", Tooltip = "Health of every hero; a downed hero waits for a revive" )
        HealthRules _heroHealthRules{};
        PROPERTY( Category = "Hero Shooter", Min = 0, Tooltip = "Hits credited to the ultimate of the hero who lands a deathblow" )
        int32 _executionUltimateHits{ 2 };
        PROPERTY( Category = "Hero Shooter", Min = 0, Tooltip = "Hits credited to the ultimate of the hero who finishes reviving a teammate" )
        int32 _reviveUltimateHits{ 1 };
        PROPERTY( Category = "Hero Shooter", Min = 0, Tooltip = "Resurrection marks a hero can hold; a deathblow earns one" )
        int32 _maxReviveCharges{ 1 };
        PROPERTY( Category = "Hero Shooter", Tooltip = "Cap and decay of the combat intensity that drives the music" )
        AIDirectorIntensityDef _intensityRules{};
        PROPERTY( Category = "Hero Shooter", Tooltip = "Signals of the combat intensity: hit, execution (impulses), event, downed (levels)" )
        vector<AIDirectorSignalDef> _listIntensitySignal{};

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
        HealthStateMachine _bossHealth{};
        PROPERTY( RuntimeState )
        StrikeState _bossStrike{};
        PROPERTY( RuntimeState )
        vector<HeroSeatLife> _listSeatLife{}; ///< 자리마다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _executionCount{ 0 };
        PROPERTY( RuntimeState )
        AIDirectorIntensityModel _combat{}; ///< 음악의 전투 강도. 정의는 `startGame` 이 상태를 읽기 앞에 묶는다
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
        PROPERTY( RuntimeState )
        string _bossText{}; ///< "상태 hp 체력 posture 체간 deathblows 처치 수"
        PROPERTY( RuntimeState )
        string _lifeText{}; ///< 자리마다 "상태:회생 표식"
        PROPERTY( RuntimeState )
        string _opponentText{}; ///< 상대 팀 자리마다 "영웅:상태:체력"
        PROPERTY( RuntimeState, Min = 0 )
        int32 _musicIntensity{ 0 }; ///< 전투 강도의 단계(0 탐색 · 1 산발 · 2 중간 · 3 격전)
    };
} // namespace sw
