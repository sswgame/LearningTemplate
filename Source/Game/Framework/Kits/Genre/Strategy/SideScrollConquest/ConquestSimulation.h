/**
 * @file ConquestSimulation.h
 * @brief 횡스크롤 정복 한 판을 진행합니다. 1차원 전선(x 레인) 위의 거점, 건물, 일꾼, 생산, 병력 훈련을 다루고,
 *        지휘관이 이끄는 부대(따라오기, 대기, 돌격, 진형 간격, 자동 전투, 지휘관 근처 사기)와 공성(성문, 성벽, 충차, 사다리)을 처리합니다.
 *        점령으로 영토와 수입이 생기고, 시간과 영토에 비례하는 반격 웨이브가 옵니다.
 * @details 시간은 고정 걸음(`FixedStepTimer`)으로만 흐르고, 유닛은 항상 같은 순서로 처리하며, 난수를 쓰지 않는다. 그래서 같은 입력이면 같은 판이 나온다.
 *          플레이어는 왼쪽(작은 x)에서 오른쪽으로, 적은 오른쪽에서 왼쪽으로 진행한다. 성문은 거점의 점령 구역 바깥 가장자리(공격하는 쪽)에 있고,
 *          서 있는 동안 상대편은 지나지 못한다. 단, 그 성문에 자기편 사다리가 걸쳐 있으면 넘어간다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/ConquestCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnFlow.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /** @brief 부대 명령입니다. */
    ENUM()
    enum class ConquestOrder : uint8
    {
        Follow = 0, ///< 지휘관 뒤의 진형 슬롯에 서서, 지휘관에게서 끈 길이 안의 적만 쫓는다
        Hold,       ///< 명령한 위치에서 진형을 유지하고, 사거리 안의 적만 때린다
        Charge,     ///< 가장 가까운 적에게 가고, 적이 없으면 앞쪽의 가장 가까운 남의 거점으로 가서 점령한다
        Count,
    };

    /** @brief 건설, 배정, 훈련의 결과입니다. */
    ENUM()
    enum class ConquestActionResult : uint8
    {
        Ok = 0,
        UnknownDef,
        InvalidBuilding,
        SiteNotOwned,
        NoBuildSlot,
        NotEnoughResources,
        PopulationCap,
        CannotTrainHere,
        NoFreeWorkers,
    };

    /** @brief 거점의 현재 상태입니다. */
    struct ConquestSite
    {
        const ConquestSiteDef* _pDef{ nullptr };
        float32                _gateHealth{ 0.0f };
        float32                _wallHealth{ 0.0f };
        float32                _captureProgress{ 0.0f };
        int32                  _owner{ kNoTeam };
        int32                  _captureTeam{ kNoTeam }; ///< 지금 점령 중인 편
    };

    /** @brief 지은 건물 하나입니다. */
    struct ConquestBuilding
    {
        const ConquestBuildingDef* _pDef{ nullptr };
        vector<hashed_string>      _listQueue{}; ///< 훈련 대기열이다(비용은 넣을 때 냈다)
        RateAccumulator            _cycle{};     ///< 생산 주기의 몫(주기 단위, 0 이상 1 미만 — 상태 코덱이 밖의 값 · NaN 을 거절한다)
        float32                    _trainProgress{ 0.0f };
        int32                      _siteIndex{ constant::invalid_index::kInt32 };
        int32                      _workers{ 0 };
    };

    /** @brief 병사 하나입니다. */
    struct ConquestUnit
    {
        static constexpr uint32 kNoUnit = 0; ///< 병사 번호 없음. 번호는 1 부터 나간다

        const ConquestUnitDef* _pDef{ nullptr };
        float32                _x{ 0.0f };
        float32                _health{ 0.0f };
        Countdown              _attackCooldown{};
        float32                _holdX{ 0.0f }; ///< 대기 명령을 받은 위치이다
        float32                _damageDealt{ 0.0f };
        uint32                 _unitID{ kNoUnit };
        int32                  _squadSlot{ constant::invalid_index::kInt32 }; ///< 지휘관 부대 안의 슬롯 번호이다(0 은 바로 뒤). 부대가 아니면 -1
        int32                  _team{ kNoTeam };
        ConquestOrder          _order{ ConquestOrder::Follow };
        uint8                  _bAlive{ SW_TRUE };
        uint8                  _bPlanted{ SW_FALSE }; ///< 사다리가 성벽에 걸쳤다
    };

    /** @brief 지휘관(플레이어)입니다. 부활은 공통 `RespawnFlow`(팀 거점 = 본진, 대기 = `commanderRespawn`)가 정합니다. 체력 상한 · 생사와 부활 단계의 대조는 `ConquestSimulation::isStateConsistent` 가 봅니다. */
    REFLECT()
    struct SW_KIT_API ConquestCommander
    {
        REFLECT_BODY();
        PROPERTY( RuntimeState )
        float32 _x{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _health{ 0.0f };
        PROPERTY( RuntimeState )
        Countdown _attackCooldown{};
        PROPERTY( RuntimeState )
        RespawnFlow _respawn{}; ///< 규칙은 판을 열 때 걸고, 읽기는 제자리에서 상태만 덮는다
        PROPERTY( RuntimeState )
        float32 _moveAxis{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _facing{ 1.0f }; ///< +1 이면 오른쪽을 본다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bAlive{ SW_TRUE };
    };

    /** @brief `ConquestEvent` 의 종류입니다(`ConquestEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class ConquestEventType : uint8
    {
        UnitTrained = 0,  ///< `_id` 는 병종, `_unitID` 는 병사 번호이다
        UnitDied,         ///< `_id` 는 병종, `_unitID` 는 병사 번호이다
        ResourceProduced, ///< `_id` 는 자원, `_value` 는 양이다
        IncomePaid,       ///< `_value` 는 수입을 낸 거점 수이다
        GateBroken,       ///< `_id` 는 거점이다
        WallBroken,
        SiteCaptured, ///< `_id` 는 거점, `_team` 은 새 주인이다
        WaveSpawned,  ///< `_value` 는 병사 수이다
        CommanderDied,
        CommanderRespawned,
        Victory,
        Defeat,
        Count,
    };

    /** @brief 한 판에서 일어난 일을 알리는 이벤트입니다. */
    struct ConquestEvent
    {
        using Type = ConquestEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `ConquestEventType` 이다

        Type             _type{ Type::UnitTrained };
        hashed_string    _id{};
        int32            _value{ 0 }; ///< 양 · 수(병사 번호는 `_unitID`)
        int32            _team{ kNoTeam };
        optional<uint32> _unitID{}; ///< 병사 번호(`ConquestUnit::_unitID`). 병사와 상관없는 일은 없음
    };

    /**
     * @class ConquestSimulation
     * @brief 한 판의 상태를 가집니다. 카탈로그는 빌려 씁니다.
     * @details 걸음마다 아래 순서로 처리한다. 지휘관(이동, 공격, 부활), 병사(명령에 따라 움직이고 가장 가까운 적을 때린다, 번호 순),
     *          죽은 병사 정리와 부대 슬롯 다시 매기기, 점령, 생산과 훈련과 수입, 반격 웨이브, 승패 순이다.
     *          사기: 지휘관이 살아 있고 `_moraleRadius` 안이면 플레이어 병사의 피해가 늘어난다.
     *          성벽이 서 있는 거점의 점령 구역 안 수비대는 `_wallProtection` 만큼 피해를 덜 받는다. 충차는 성문(부서지면 성벽)만 공격하고, 사다리는 싸우지 않는다.
     */
    REFLECT( Abstract )
    class SW_KIT_API ConquestSimulation
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 새 판을 엽니다. 거점, 주둔군, 시작 자원을 두고, 지휘관을 첫 플레이어 거점(가장 왼쪽)에 놓습니다.
         *        카탈로그 없는 판은 형식으로 없다: 기본 생성자가 없고, 리플렉션이 만들지 않는다(`Abstract`).
         * @return 주둔군의 병종이 카탈로그에 없거나 지휘관의 부활 규칙이 틀렸으면 오류를 남기고 비어 있다.
         */
        [[nodiscard]] static optional<ConquestSimulation> make( const ConquestCatalog& catalog );
        /** @brief 프레임 시간을 받아 고정 걸음으로 진행합니다. */
        void update( GameSeconds frameTime );

        /** @brief 지휘관의 이동 입력(-1..1)을 정합니다. 다음 입력이 올 때까지 유지됩니다. */
        void setCommanderMove( float32 axis );
        /** @brief 부대 전체에 명령합니다. 대기 명령은 그때의 지휘관 위치를 기준으로 진형 슬롯을 정합니다. */
        void issueOrder( ConquestOrder order );

        ConquestActionResult placeBuilding( const hashed_string& buildingID, const hashed_string& siteID );
        /** @brief 건물의 일꾼 수를 정합니다(0부터 슬롯 수까지). 늘리는 만큼 남는 일꾼이 있어야 합니다. */
        ConquestActionResult assignWorkers( int32 buildingIndex, int32 workerCount );
        /** @brief 건물에서 병종을 훈련합니다. 비용은 지금 내고, 인구 한도는 대기열까지 센 값으로 확인합니다. */
        ConquestActionResult trainUnit( int32 buildingIndex, const hashed_string& unitID );
        /**
         * @brief 병사를 바로 생성합니다(스크립트와 테스트용). 플레이어 병사는 지휘관 부대에 들어갑니다.
         * @return 병사 번호이다. 모르는 병종이면 비어 있다.
         */
        optional<uint32> spawnUnit( const hashed_string& unitID, int32 team, float32 x, ConquestOrder order );
        /** @brief @p team 의 병사를 뒤에 나온 것부터 @p count 명까지 없앱니다(개발 명령과 테스트용, 사건은 내지 않는다). 없앤 수를 반환합니다. */
        int32 removeUnits( int32 team, int32 count );
        /** @brief 반격 웨이브 하나를 지금 내보냅니다(간격 타이머가 부르는 것과 같다). 병종이 없거나 적 거점이 없으면 false 입니다. */
        [[nodiscard]] bool spawnWave();
        /** @brief 자원을 더합니다. 음수이면 오류를 남기고 더하지 않습니다(쓰기는 비용으로만 합니다 — 음수 자원은 세이브가 거절합니다). */
        void addResource( const hashed_string& resource, float32 amount );

        /** @brief 이벤트를 꺼내는 창구입니다. `claim` 으로 표를 받은 쪽만 꺼낼 수 있다 — 같은 월드를 붙인 화면 · 시스템이 서로의 이벤트를 가져가지 못한다. */
        NotificationPoller<ConquestEvent> makeEventPoller() { return NotificationPoller<ConquestEvent>{ _eventBuffer }; }

        /**
         * @brief 거점(정의 id, 성문, 성벽, 점령), 건물(정의 id, 대기열, 진행, 슬롯, 일꾼), 병사, 자원, 지휘관, 고정 걸음, 지난 시간, 수입, 웨이브 타이머,
         *        다음 병사 번호, 승패를 씁니다. 정의는 id 로 저장하고 읽을 때 카탈로그에서 찾습니다. 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 같은 카탈로그로 `make` 한 판에 호출해야 합니다. 데이터가 깨졌거나 없는 정의가 있거나 값이 범위 밖이면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        int32 getResource( const hashed_string& resource ) const;
        int32 computePopulation() const;
        int32 computePopulationCap() const;
        int32 computeFreeWorkers() const;
        /** @brief @p team 의 산 병사 수를 반환합니다. */
        int32 computeUnitCount( int32 team ) const;
        /** @brief 지휘관의 사기 버프를 받는 병사 수를 반환합니다. */
        int32 computeMoraleBuffCount() const;
        /** @brief 플레이어 거점 수를 반환합니다. */
        int32               computeTerritory() const;
        const ConquestSite* findSite( const hashed_string& siteID ) const;
        /** @brief @p x 에서 가장 가까운 플레이어 거점입니다(없으면 nullptr, 같으면 먼저 나온 거점). 건설 명령이 서는 자리를 정한다. */
        const ConquestSite* findNearestOwnedSite( float32 x ) const;
        /** @brief @p unitID 를 훈련하는 플레이어 거점의 건물 중 대기열이 가장 짧은 것의 번호입니다(같으면 먼저 지은 것). 훈련할 곳이 없으면 비어 있다. */
        optional<int32>                 findTrainerIndex( const hashed_string& unitID ) const;
        const ConquestUnit*             findUnit( uint32 unitID ) const;
        int32                           getSquadSize() const;
        const vector<ConquestSite>&     getSites() const { return _listSite; }
        const vector<ConquestBuilding>& getBuildings() const { return _listBuilding; }
        const vector<ConquestUnit>&     getUnits() const { return _listUnit; }
        const ConquestCommander&        getCommander() const { return _commander; }
        float32                         getElapsed() const { return _elapsed; }
        /** @brief 판의 결과입니다. 적 거점이 없으면 `Win`, 플레이어 거점이 없으면 `Lose`, 그 전에는 `Ongoing` 입니다. */
        MatchResult getResult() const { return _result; }

    private:
        friend struct ConquestSimulationTestAccess; ///< 테스트만 비공개 멤버를 본다

        explicit ConquestSimulation( const ConquestCatalog& catalog );
        /** @brief 거점 · 주둔군 · 지휘관을 둡니다. 주둔군이나 부활 규칙이 틀렸으면 false 입니다. */
        [[nodiscard]] bool populate();

        /** @brief 노릴 대상입니다. 병사, 지휘관, 거점 구조물(성문과 성벽) 중 하나입니다. */
        struct Target
        {
            float32 _x{ 0.0f };
            int32   _unitIndex{ constant::invalid_index::kInt32 };
            int32   _siteIndex{ constant::invalid_index::kInt32 };
            uint8   _bCommander{ SW_FALSE };

            bool isValid() const { return _unitIndex >= 0 || _siteIndex >= 0 || _bCommander == SW_TRUE; }
        };

        void step( StepSeconds step );
        void stepCommander( StepSeconds step );
        void stepUnit( int32 unitIndex, StepSeconds step );
        void stepCapture( float32 deltaTime );
        void stepEconomy( float32 deltaTime );
        void stepWaves( float32 deltaTime );
        void refreshSquadSlots();
        /** @brief 거점을 잃어 일꾼이 모자라면 뒤에 지은 건물부터 모자란 만큼 일꾼을 뺍니다. */
        void releaseExcessWorkers();
        /** @brief 읽은 상태 전체가 서로 맞는지입니다(건물 슬롯 · 일꾼 · 병사 번호 · 음수 자원 · 지휘관). 칸 하나로 볼 수 없는 것을 여기서 봅니다. */
        [[nodiscard]] bool isStateConsistent() const;
        void               refreshResult();
        /** @brief 걸음 머리와 죽은 병사를 지운 뒤에 병사 색인(`_listOrderX` · `_listLadder`)을 다시 짓습니다. 병사 번호가 밀리거나 늘면 색인이 낡는다. */
        void rebuildUnitIndex();
        /** @brief 병사의 x 를 바꾸고 색인의 자리를 이웃과 맞바꿔 바로잡습니다(걸음이 작아 몇 칸만 움직인다). 병사의 x 를 쓰는 곳은 이 함수 하나다. */
        void moveUnitX( int32 unitIndex, float32 x );
        /** @brief (팀, x, 번호) 순으로 @p first 가 @p second 보다 앞인지입니다. */
        bool isOrderedBefore( int32 first, int32 second ) const;
        /** @brief 적대 팀 병사 중 @p x 에서 가장 가까운 산 병사의 번호입니다. 거리가 같으면 번호가 작은 쪽이고, @p maxDistance 밖이면 비어 있다(목록을 번호 순으로 훑던 때와 같은 결과). */
        [[nodiscard]] optional<int32> findNearestUnitIndex( int32 team, float32 x, float32 maxDistance ) const;
        /** @brief 색인에서 (팀, x) 가 (@p team, @p key) 이상인 첫 자리입니다. */
        [[nodiscard]] int32 findOrderPosition( int32 team, float32 key ) const;
        /** @brief @p team 의 병사가 @p x 에서 @p radius 이내에 하나라도 있는지입니다(색인 이분 탐색, 병사 목록을 훑지 않는다). */
        [[nodiscard]] bool            hasUnitWithin( int32 team, float32 x, float32 radius ) const;
        Target                        findNearestTarget( int32 team, float32 x, float32 maxDistance, bool bUnits, bool bStructures ) const;
        float32                       computeGateX( const ConquestSite& site, int32 attacker ) const;
        bool                          isLaddered( int32 siteIndex, int32 attacker ) const;
        float32                       clampMove( int32 team, float32 fromX, float32 toX ) const;
        float32                       computeFormationX( const ConquestUnit& unit ) const;
        [[nodiscard]] bool            hasMoraleBuff( int32 team, float32 x ) const;
        float32                       computeMoraleScale( int32 team, float32 x ) const;
        void                          applyAttack( int32 attacker, float32 baseDamage, float32 structureScale, const Target& target, float32& inoutDealt );
        [[nodiscard]] optional<int32> findHomeSiteIndex() const;
        void                          pushEvent( ConquestEvent::Type type, const hashed_string& id, int32 value = 0, int32 team = kNoTeam, const optional<uint32>& unitID = nullopt );
        /** @brief 지금 웨이브가 오면 몇 명인지 반환합니다(기본 수 + 지난 분 x 분당 증가 + (영토 - 1) x 거점당 증가). */
        int32 computeWaveSize() const;

    private:
        PROPERTY( CustomSave )
        vector<ConquestSite> _listSite;
        PROPERTY( CustomSave )
        vector<ConquestBuilding> _listBuilding;
        PROPERTY( CustomSave )
        vector<ConquestUnit> _listUnit;
        PROPERTY( NoSave )
        NotificationBuffer<ConquestEvent> _eventBuffer;
        PROPERTY( NoSave )
        vector<int32> _listOrderX; ///< 걸음 머리에 산 병사 번호를 (팀, x, 번호) 순으로 놓은 색인. `findNearestUnitIndex` 가 이분 탐색한다
        PROPERTY( NoSave )
        vector<int32> _listOrderSlot; ///< 병사 번호 → `_listOrderX` 의 자리(색인에 없으면 -1)
        PROPERTY( NoSave )
        vector<int32> _listLadder; ///< 산 사다리 병사 번호(`isLaddered` 가 병사 전체 대신 이것만 훑는다)
        PROPERTY( NoSave )
        vector<RespawnSpawnPoint> _listHomePoint; ///< 지휘관이 죽어 있는 동안 걸음마다 채우는 부활 자리 그릇(걸음마다 새로 만들지 않는다)
        const ConquestCatalog*    _pCatalog;
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState )
        Countdown _incomeTimer{}; ///< 다음 수입까지 남은 시간
        PROPERTY( RuntimeState )
        Countdown _waveTimer{}; ///< 다음 반격 웨이브까지 남은 시간
        PROPERTY( RuntimeState )
        uint32 _nextUnitID{ 1 }; ///< 리플렉션 상태 칸이라 `IDAllocator` 대신 값으로 둔다(GridInventory 와 같다)
        PROPERTY( RuntimeState )
        MatchResult _result{ MatchResult::Ongoing };
        PROPERTY( RuntimeState )
        StatBlock _resource{}; ///< 음수 자원은 `isStateConsistent` 가 거절한다
        PROPERTY( RuntimeState )
        ConquestCommander _commander{};
    };
} // namespace sw
