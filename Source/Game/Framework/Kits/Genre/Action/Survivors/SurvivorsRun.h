/**
 * @file SurvivorsRun.h
 * @brief 서바이버 로그라이트 한 판의 규칙입니다. 자동 공격 무기 · 진화, 몰려드는 적 수천, 경험치 보석 흡수, 레벨 업 선택, 구간 사이의 갈림길, 죽음과 영구 강화를 고정 걸음으로 셉니다.
 * @details 적 · 보석은 `GameObject` 가 아니라 배열이다(언리얼 Mass · 뱀파이어 서바이버처럼 그리기만 인스턴스). 적끼리 겹침을 보지 않아 한 걸음이 적 수에 선형이다.
 *          선택지(축복 · 저주 · 합동 축복 · 무기 · 패시브 · 진화 · 난이도 조건 · 영구 강화 · 죽음 대사)는 `RunUpgradeCatalog`, 갈림길은 `RunMap` 이 맡는다.
 *          특이 요소: Hades 의 저주 뒤 축복 · 열기 · 죽음 대화, Vampire Survivors 의 진화 · 다시 뽑기 · 제외, Have a Nice Death 의 최대 체력이 깎이는 상처(쉼터만 되돌린다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RunAccountProgress;

    /** @brief 판이 지금 하는 일입니다. */
    ENUM()
    enum class SurvivorsPhase : uint8
    {
        Prepare = 0, ///< 난이도 조건 · 영구 강화를 고르고 시작한다
        Playing,     ///< 적이 몰려온다
        LevelUp,     ///< 선택지 하나를 고른다(다시 뽑기 · 제외 가능)
        Path,        ///< 다음 구간의 갈림길을 고른다
        Fallen,      ///< 쓰러졌다. 대사를 보고 준비로 돌아간다
        Victory,     ///< 마지막 구간을 버텼다
    };

    /** @brief 판이 읽는 선택지 능력치(`RunUpgradeCatalog` 의 `<Stats>`)의 이름입니다. 그 밖의 이름을 적은 카탈로그로는 판을 열지 않는다. */
    struct SurvivorsStat
    {
        static constexpr utf8 kDamage[]      = "damage"; ///< 여기부터 넷은 무기 하나의 값
        static constexpr utf8 kCooldown[]    = "cooldown";
        static constexpr utf8 kRange[]       = "range";
        static constexpr utf8 kCount[]       = "count";
        static constexpr utf8 kMight[]       = "might"; ///< 모든 무기의 피해 배율에 더한다
        static constexpr utf8 kHaste[]       = "haste";
        static constexpr utf8 kMaxHP[]       = "maxHP";
        static constexpr utf8 kSpeed[]       = "speed";
        static constexpr utf8 kMagnet[]      = "magnet";
        static constexpr utf8 kGoldBonus[]   = "greed";
        static constexpr utf8 kEnemyHealth[] = "enemyHealth";
        static constexpr utf8 kEnemySpeed[]  = "enemySpeed";
        static constexpr utf8 kEnemyDamage[] = "enemyDamage";
        static constexpr utf8 kSpawnRate[]   = "spawnRate";

        static constexpr const utf8* kArrName[] = { kDamage, kCooldown, kRange, kCount, kMight, kHaste, kMaxHP, kSpeed, kMagnet, kGoldBonus, kEnemyHealth, kEnemySpeed, kEnemyDamage, kSpawnRate };
    };

    /** @brief 판의 조절 값입니다. 값은 데이터(디렉터의 `_rules`)가 정하고 코드 기본값은 없다. */
    REFLECT()
    struct SW_KIT_API SurvivorsRules
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1.0 )
        float32 _playerHP{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _playerSpeed{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _arenaHalfExtent{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _contactRadius{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _pickupRadius{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _magnetRadius{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _gemSpeed{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _spawnRadius{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _spawnPerSecond{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _spawnGrowthPerSecond{ 0.0f }; ///< 판이 흐른 초마다 더하는 초당 적 수
        PROPERTY( Required, Min = 1 )
        int32 _maxEnemyCount{ 0 }; ///< 적과 바닥 보석 각각의 상한(뷰의 인스턴스 자리 수)
        PROPERTY( Required, Min = 0.0 )
        float32 _enemyHP{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _enemySpeed{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _enemyDamagePerSecond{ 0.0f };
        PROPERTY( Required, Min = 0 )
        int32 _gemXP{ 0 };
        PROPERTY( Required, Min = 0 )
        int32 _eliteCount{ 0 }; ///< 정예 갈림길이 세우는 정예 수
        PROPERTY( Required, Min = 1.0 )
        float32 _eliteScale{ 1.0f }; ///< 정예의 체력 · 보석 배수
        PROPERTY( Required, Min = 1.0 )
        float32 _hordeScale{ 1.0f }; ///< 무리 구간의 적 수 배수
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _woundRatio{ 0.0f }; ///< 받은 피해 가운데 최대 체력도 깎는 몫
        PROPERTY( Required, Min = 1.0 )
        float32 _segmentTime{ 1.0f }; ///< 한 구간을 버티는 시간(초)
        PROPERTY( Required, Min = 2 )
        int32 _floorCount{ 2 };
        PROPERTY( Required, Min = 1 )
        int32 _columnCount{ 1 };
        PROPERTY( Required, Min = 1 )
        int32 _pathCount{ 1 };
        PROPERTY( Required, Min = 0 )
        int32 _rerollCount{ 0 };
        PROPERTY( Required, Min = 0 )
        int32 _banishCount{ 0 };
        PROPERTY( Required, Min = 1 )
        int32 _killsPerGold{ 1 };
        PROPERTY( Required, Min = 0.0 )
        float32 _heatGoldBonus{ 0.0f }; ///< 열기 1 마다 금화에 더하는 몫
        PROPERTY( Required, Min = 0 )
        int32 _heatBountyGold{ 0 }; ///< 처음 넘긴 열기 1 마다 이긴 판이 더 주는 금화(Hades 의 열기 보상)
        PROPERTY( Required, Min = 0.0 )
        float32 _xpBase{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _xpLinear{ 0.0f };
        PROPERTY( Required, Min = 1 )
        int32 _maxLevel{ 1 };
        PROPERTY( Required )
        hashed_string _startWeaponID{};
    };

    /** @brief 적 하나입니다. */
    REFLECT()
    struct SurvivorsEnemy
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _position{};
        PROPERTY()
        float32 _hp{ 0.0f };
        PROPERTY()
        bool _bElite{ false };
    };

    /** @brief 떨어진 경험치 보석 하나입니다. */
    REFLECT()
    struct SurvivorsGem
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _position{};
        PROPERTY( Min = 0 )
        int32 _xp{ 0 };
    };

    /** @brief 무기 하나가 다음에 쏠 때까지 남은 시간입니다. */
    REFLECT()
    struct SurvivorsWeaponTimer
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        float32 _remaining{ 0.0f };
    };

    /**
     * @brief 한 판(죽음과 영구 강화를 넘어 이어지는)의 상태와 규칙입니다. 카탈로그 · 설정은 부르는 쪽이 넘깁니다.
     * @details 선택은 모두 `choose(자리)` 하나다: 준비는 [시작, 인연 장신구 …, 난이도 조건 …, 영구 강화 …, (산 것이 있으면) 환불], 레벨 업은 뽑은 선택지, 갈림길은 노드, 죽음 · 승리는 [계속].
     */
    REFLECT()
    class SW_KIT_API SurvivorsRun
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kStepSeconds      = constant::time::kDefaultFixedStepSeconds; ///< 고정 걸음
        static constexpr int32   kLevelChoiceCount = 3;                                        ///< 레벨 업에 보여 주는 선택지 수
        static constexpr int32   kStartSlot        = 0;                                        ///< 준비의 "시작" 자리

        /** @brief 준비 단계의 새 상태를 엽니다. 시작 무기가 카탈로그에 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool initialize( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, uint32 seed );
        /** @brief 지금 단계의 @p slot 번째 자리를 고릅니다. 고를 수 없으면 false 입니다. */
        [[nodiscard]] bool choose( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, int32 slot );
        /** @brief 레벨 업 선택지를 다시 뽑습니다(횟수 제한). */
        [[nodiscard]] bool reroll( const RunUpgradeCatalog& catalog );
        /** @brief 레벨 업의 @p slot 번째 선택지를 이 판에서 빼고 다시 뽑습니다(횟수 제한). */
        [[nodiscard]] bool banish( const RunUpgradeCatalog& catalog, int32 slot );
        /** @brief `Playing` 에서 흐른 시간만큼 고정 걸음을 돕니다. @p move 는 길이 1 이하의 이동 방향입니다. */
        void update( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, float32 deltaSeconds, const float2& move );
        /** @brief 적을 둡니다(데이터 배치 · 테스트). 상한을 넘으면 false 입니다. */
        [[nodiscard]] bool spawnEnemy( const SurvivorsRules& rules, const float2& position, bool bElite );

        SurvivorsPhase                getPhase() const { return _phase; }
        const vector<hashed_string>&  getChoices() const { return _listChoice; }
        const vector<SurvivorsEnemy>& getEnemies() const { return _listEnemy; }
        const vector<SurvivorsGem>&   getGems() const { return _listGem; }
        const float2&                 getPlayerPosition() const { return _playerPosition; }
        float32                       getPlayerHP() const { return _playerHP; }
        float32                       getPlayerMaxHP() const { return _playerMaxHP; }
        int32                         getEnemyCount() const { return static_cast<int32>( _listEnemy.size() ); }
        int32                         getGemCount() const { return static_cast<int32>( _listGem.size() ); }
        int32                         getKillCount() const { return _killCount; }
        int32                         getLevel() const { return _level.getLevel(); }
        int32                         getFloor() const;
        int32                         getGold() const { return _gold; }
        /** @brief 이 상태가 주운 보석 수입니다(누적). 저장하지 않는 값이라 뷰는 늘어난 만큼만 읽는다(흡수 효과). */
        int32 getCollectedGemCount() const { return _collectedGemCount; }
        /** @brief 금화를 더합니다(시나리오 · 확인용). */
        void addGold( int32 amount ) { _gold = MathUtil::max( 0, _gold + amount ); }
        /** @brief 레벨 업을 거치지 않고 강화 @p id 를 @p rankCount 번 얻습니다(시나리오 · 확인용). 판 밖이거나 하나라도 얻지 못하면 false 입니다. */
        [[nodiscard]] bool takeUpgrade( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, const hashed_string& id, int32 rankCount );
        /** @brief 지금 구간의 시간을 다 채웁니다(시나리오 · 확인용). 다음 걸음이 구간을 끝낸다. `Playing` 이 아니면 false 입니다. */
        [[nodiscard]] bool skipSegment( const SurvivorsRules& rules );
        /** @brief 플레이어의 체력을 깎습니다(시나리오 · 확인용). 0 이하면 다음 걸음이 판을 끝낸다. `Playing` 이 아니면 false 입니다. */
        [[nodiscard]] bool hurtPlayer( float32 damage );

        int32 getRerollLeft() const { return _rerollLeft; }
        int32 getBanishLeft() const { return _banishLeft; }
        /** @brief 지금 구간의 갈림길 종류입니다. 판을 시작하기 전이면 빈 값입니다. */
        hashed_string getNodeType() const;
        int32         getDeathCount() const { return _deathCount; }
        float32       getElapsed() const { return _runElapsed; }
        /** @brief 건 난이도 조건의 열기 합입니다. 조건은 준비에서만 바뀌고 판은 그 사본으로 돌므로, 준비에서는 고르는 대로 · 판에서는 그 판의 값이다. */
        int32           getHeat( const RunUpgradeCatalog& catalog ) const { return _conditions.computeHeat( catalog ); }
        const RunBuild& getBuild() const { return _build; }
        const RunBuild& getConditions() const { return _conditions; }
        const RunBuild& getPermanent() const { return _permanent; }
        /** @brief 지금 건 인연 장신구의 랭크입니다. 걸지 않았으면 0 입니다. */
        int32 getKeepsakeRank() const { return _bondBuild.getRank( _keepsakeID ); }

        /** @brief 죽음을 넘어 남는 것(영구 강화 · 난이도 조건 · 인연 · 금화 · 횟수)입니다. */
        RunAccountProgress captureProgress() const;
        /** @brief 저장한 진행을 얹습니다. `initialize` 뒤, 준비 단계에서 부릅니다. */
        void applyProgress( const RunUpgradeCatalog& catalog, const RunAccountProgress& progress );

        SW_DECLARE_STATE_IO();

    private:
        void step( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, const float2& move );
        /** @brief 새 판을 엽니다. 지도를 긋지 못하면 false 이고 준비 단계의 선택지와 값은 그대로입니다. */
        [[nodiscard]] bool startRun( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules );
        void               makePrepareChoices( const RunUpgradeCatalog& catalog );
        void               rollLevelChoices( const RunUpgradeCatalog& catalog );
        void               enterNode( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, int32 nodeIndex );
        void               endSegment( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules );
        void               fall( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules );
        void               computeStats( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules );
        void               attack( const RunUpgradeCatalog& catalog );
        void               spawnWave( const SurvivorsRules& rules );
        void               moveEnemies( const SurvivorsRules& rules );
        void               collectGems( const SurvivorsRules& rules );
        void               removeDeadEnemies( const SurvivorsRules& rules );
        /** @brief 판을 끝낼 때 처치 · 열기 · 탐욕으로 번 금화를 더하고 지닌 장신구의 인연을 올립니다. */
        void settleRun( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules );

    private:
        PROPERTY( RuntimeState )
        RunMap _map{};
        PROPERTY( RuntimeState )
        RunBuild _build{}; ///< 이번 판에 고른 것
        PROPERTY( RuntimeState )
        RunBuild _conditions{}; ///< 판마다 이어 쓰는 난이도 조건
        PROPERTY( RuntimeState )
        RunBuild _permanent{}; ///< 죽음을 넘는 영구 강화
        PROPERTY( RuntimeState )
        RunBuild _bondBuild{}; ///< 인연 장신구마다 쌓은 랭크
        PROPERTY( RuntimeState )
        hashed_string _keepsakeID{}; ///< 건 장신구(비면 없음)
        PROPERTY( RuntimeState )
        StatBlock _stats{}; ///< 고른 것 모두의 합(고를 때마다 다시 센다)
        PROPERTY( RuntimeState )
        LevelProgress _level{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        vector<SurvivorsEnemy> _listEnemy{};
        PROPERTY( RuntimeState )
        vector<SurvivorsGem> _listGem{};
        PROPERTY( RuntimeState )
        vector<SurvivorsWeaponTimer> _listWeaponTimer{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listChoice{};
        PROPERTY( RuntimeState )
        float2 _playerPosition{};
        PROPERTY( RuntimeState )
        float32 _playerHP{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _playerMaxHP{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _wound{ 0.0f }; ///< 깎인 최대 체력
        PROPERTY( RuntimeState )
        float32 _stepRemainder{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _segmentElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _runElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _spawnRemainder{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _segmentSpawnScale{ 1.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _pendingLevelCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _rerollLeft{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _banishLeft{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _killCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _gold{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _deathCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _heatCleared{ 0 }; ///< 이긴 판의 가장 높은 열기
        PROPERTY( RuntimeState )
        SurvivorsPhase _phase{ SurvivorsPhase::Prepare };
        PROPERTY( Transient )
        int32 _collectedGemCount{ 0 }; ///< 주운 보석 수(누적). 규칙이 읽지 않는 그림용 값이라 상태에 싣지 않는다
    };
} // namespace sw
