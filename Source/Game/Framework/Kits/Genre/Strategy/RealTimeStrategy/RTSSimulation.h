/**
 * @file RTSSimulation.h
 * @brief RTS 한 판의 규칙을 담습니다. 플레이어, 유닛, 명령 대기열, 채취, 건설, 생산, 테크, 전투, 전장의 안개, 승패와 유닛 이웃 탐색 버킷(`RTSSimulation::UnitSpatialGrid`)을 다룹니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/deque.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Navigation/PathRequestQueue.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSUnitID.h"
#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/FogOfWar.h"
#include "Game/Framework/Runtime/Character/Navigation/FlowField.h"
#include "Game/Framework/Runtime/Character/Navigation/GridPathfinder.h"
#include "Game/Framework/Runtime/Character/Navigation/NavAgent.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RTSCommand;

    class Archive;
    class Wallet;

    /** @brief 명령 종류입니다. */
    ENUM()
    enum class RTSOrderType : uint8
    {
        Move = 0,
        AttackMove, ///< 이동 중 적을 만나면 싸운다
        Attack,     ///< 지정한 유닛을 공격한다
        Gather,     ///< 자원(광물, 정제소)을 캐서 본진으로 나르는 일을 반복한다
        Build,      ///< 일꾼이 그 위치에 건물을 짓는다. 이미 놓인 건물이면 이어서 짓는다
        Hold,       ///< 제자리를 지키며 사거리 안의 적만 공격한다
        Patrol,     ///< 두 지점을 공격 이동으로 오간다(끝나지 않는다)
        Enter,      ///< 건물 · 수송에 탄다. 공병 · 첩보원이면 적 건물에 들어가 일한다
        Count,
    };

    /** @brief 유닛의 태세입니다(AoE 의 공격 · 방어 · 공격 안 함). 제자리 지키기는 `RTSOrderType::Hold` 다. */
    ENUM()
    enum class RTSStance : uint8
    {
        Aggressive = 0, ///< 시야 안의 적을 쫓는다
        Defensive,      ///< 사거리 안의 적만 친다(쫓지 않는다)
        Passive,        ///< 스스로 고르거나 반격하지 않는다(명령한 공격은 한다)
        Count,
    };

    /** @brief 명령 하나입니다. */
    struct RTSOrder
    {
        hashed_string    _buildID{};
        float3           _target{};
        int2             _buildCell{ constant::InvalidIndex::kInt32, constant::InvalidIndex::kInt32 };
        RTSUnitID        _targetUnit{};
        float32          _arriveRadius{ 0.0f };  ///< 무리 이동에 쓴다. 목표에서 이 거리 안이면 도착한 것으로 본다(모두가 한 점에 설 수는 없다)
        const FlowField* _pFlowField{ nullptr }; ///< 무리 이동에 쓴다. 월드가 빌려 준 흐름장이며 명령이 끝나면 돌려준다
        RTSOrderType     _type{ RTSOrderType::Move };
        float3           _origin{}; ///< 순찰의 반대쪽 끝(도착할 때마다 `_target` 과 바꾼다)
    };

    /** @brief 명령과 생산의 결과입니다. */
    ENUM()
    enum class RTSCommandResult : uint8
    {
        Ok = 0,
        InvalidUnit,
        NotOwner,
        CannotDo, ///< 그 유닛이 할 수 없는 일이다(일꾼이 아니거나 그 건물이 만들 수 없는 유닛 등)
        NotEnoughResources,
        NotEnoughSupply,
        TechRequired,
        QueueFull,
        InvalidPlacement,
    };

    /** @brief 일꾼의 채취 단계입니다. */
    ENUM()
    enum class RTSGatherPhase : uint8
    {
        ToResource = 0,
        Waiting, ///< 다른 일꾼이 캐는 중이라 기다린다
        Harvesting,
        Returning,
        Count,
    };

    /** @brief 유닛, 건물, 자원 하나입니다. */
    struct RTSUnit
    {
        /** @brief 유닛 하나에 듣는 연구 · 진영 보너스의 합입니다(`RTSUnitDef` 의 Research 칸). */
        struct ResearchBonus
        {
            float32 _damage{ 0.0f };
            float32 _armor{ 0.0f };
            float32 _range{ 0.0f };
            float32 _sight{ 0.0f };
            float32 _speed{ 0.0f }; ///< 이동 속도에 더하는 비율
        };

        NavAgent                                 _agent{};
        deque<RTSOrder>                          _listOrder{};      ///< 맨 앞이 현재 명령이다(쉬프트 입력은 뒤에 붙인다)
        deque<hashed_string>                     _listProduction{}; ///< 생산 대기열이다(비용은 넣을 때 낸다)
        const RTSUnitDef*                        _pDef{ nullptr };
        float3                                   _position{};
        float3                                   _rallyPoint{};
        float3                                   _moveGoal{};                                                             ///< 지금 다가가는 위치(경로를 다시 구할지 판단하는 기준)
        int2                                     _cell{ constant::InvalidIndex::kInt32, constant::InvalidIndex::kInt32 }; ///< 건물과 자원이 쓴다. 왼쪽 아래 셀이다
        RTSUnitID                                _id{};
        RTSUnitID                                _attackTarget{};   ///< 지금 공격하는 유닛(명령이나 자동 선택)
        RTSUnitID                                _harvester{};      ///< 자원과 정제소가 쓴다. 지금 캐고 있는 일꾼
        RTSUnitID                                _builder{};        ///< 건설 중인 건물이 쓴다. 짓고 있는 일꾼
        RTSUnitID                                _linkedResource{}; ///< 정제소가 쓴다. 아래에 있는 간헐천
        float32                                  _charge{ 0.0f };   ///< 초무기 건물의 충전 시간(초)
        PathRequestQueue<GridPathSolver>::Handle _pathRequest{};    ///< 이번 걸음에 세운 땅 경로 요청(걸음 끝 `applyPathResults` 가 받는다 — 걸음을 넘겨 남지 않아 저장하지 않는다)
        float32                                  _hp{ 0.0f };
        Countdown                                _cooldown{};            ///< 다음 공격까지 남은 시간
        float32                                  _buildProgress{ 1.0f }; ///< 0..1 범위이고 1이면 건설이 끝난 것이다
        float32                                  _productionTimer{ 0.0f };
        float32                                  _gatherTimer{ 0.0f };
        Countdown                                _repathTimer{};
        int32                                    _owner{ constant::InvalidIndex::kInt32 }; ///< -1 이면 주인이 없다(자원)
        int32                                    _resourceLeft{ 0 };
        int32                                    _cargoAmount{ 0 };
        int32                                    _supplyReserved{ 0 }; ///< 건물이 쓴다. 생산 중인 유닛이 쓸 보급
        int32                                    _kills{ 0 };          ///< 죽인 적 유닛 · 건물 수. 계급은 `RTSRules::computeVeteranRank`
        hashed_string                            _cargoResource{};     ///< 나르는 자원(빈 손이면 빈 이름)
        RTSGatherPhase                           _gatherPhase{ RTSGatherPhase::ToResource };
        uint8                                    _bAlive{ SW_TRUE };
        uint8                                    _bHasRally{ SW_FALSE };
        uint8                                    _bOrderStarted{ SW_FALSE }; ///< 맨 앞 명령의 경로를 이미 구했다
        uint8                                    _bSupplyBlocked{ SW_FALSE };
        RTSStance                                _stance{ RTSStance::Aggressive };
        uint8                                    _bOpen{ SW_FALSE }; ///< 성문이 열려 있다
        RTSUnitID                                _container{};       ///< 타고 있는 건물 · 수송. 있으면 판 위에 없다(고를 수 · 맞을 수 · 볼 수 없다)
        // 아래 둘은 저장하지 않는 캐시다(`restoreUnits` 가 다시 만든다).
        ResearchBonus     _bonus{};         ///< 주인의 연구가 바뀌거나 주인이 바뀔 때만 다시 더한다(`applyResearch`)
        vector<RTSUnitID> _listPassenger{}; ///< 태우고 있는 유닛(슬롯 순서). `_container` 의 반대쪽이고 `setContainer` 만 바꾼다

        bool isContained() const { return _container.isValid(); }
        bool isConstructed() const { return _buildProgress >= 1.0f; }
        bool isBuilding() const { return _pDef != nullptr && _pDef->_type == RTSUnitType::Building; }
        bool isResource() const { return _pDef != nullptr && _pDef->_type == RTSUnitType::Resource; }
        bool isMobile() const { return _pDef != nullptr && _pDef->isMobile(); }
        bool isGroundUnit() const { return _pDef != nullptr && _pDef->_bAir == SW_FALSE && _pDef->_bNaval == SW_FALSE; }
        /** @brief 일꾼이 아니고 공격할 수 있는 움직이는 유닛(군대)이면 true 입니다. */
        bool isArmy() const { return isMobile() && _pDef->_bWorker == SW_FALSE && _pDef->canAttack(); }
        /** @brief 판 위에 살아 있는 움직이는 유닛이면 true 입니다(탄 유닛은 판 위에 없다). */
        bool            canMove() const { return _bAlive != SW_FALSE && isMobile() && isContained() == false; }
        bool            isIdle() const { return _listOrder.empty(); }
        const RTSOrder* findOrder() const { return _listOrder.empty() ? nullptr : &_listOrder.front(); }
        // 주인의 연구 보너스를 더한 값
        float32 computeDamage() const { return _pDef->_damage + _bonus._damage; }
        float32 computeArmor() const { return _pDef->_armor + _bonus._armor; }
        float32 computeSpeed() const { return _pDef->_speed * ( 1.0f + _bonus._speed ); }
        float32 computeRange() const { return _pDef->_range + _bonus._range; }
        float32 computeSight() const { return _pDef->_sight + _bonus._sight; }
    };

    struct RTSStepTag;
    /** @brief RTS 월드의 고정 걸음 수입니다. */
    using RTSStepCount = StepCount<RTSStepTag>;

    /** @brief 게임에 알리는 이벤트입니다. */
    struct RTSEvent
    {
        ENUM()
        enum class Type : uint8
        {
            UnitCreated = 0, ///< 생산, 소환, 건설 시작
            UnitDied,
            ConstructionComplete,
            ProductionComplete,
            ResourceDepleted,
            ResourcesDeposited, ///< _value 가 양이다
            SupplyBlocked,
            UnderAttack,
            PlayerDefeated,      ///< 한 플레이어의 탈락이다. 판의 끝은 알림이 아니라 상태(`RTSSimulation::isMatchEnded` · `getWinningTeam`)이고, 디렉터가 그것을 보고 `finishMatch` 한다
            Promoted,            ///< 유닛이 진급했다. `_value` 가 새 계급이다
            ResearchComplete,    ///< 연구 · 시대 발전이 끝났다(`_defID`). `_value` 는 플레이어의 시대다
            SuperweaponReady,    ///< 초무기 충전이 끝났다(모두에게 알린다)
            SuperweaponLaunched, ///< 초무기를 쐈다. `_position` 이 착탄점이다(모두에게 알린다)
            Captured,            ///< 건물을 빼앗겼다. `_player` 는 빼앗긴 쪽, `_unit` 은 건물
            Infiltrated,         ///< 첩보원이 일했다. `_player` 는 당한 쪽, `_value` 는 훔친 광물
        };
        hashed_string   _defID{};
        float3          _position{};
        RTSUnitID       _unit{};
        RTSUnitID       _other{};  ///< 죽음 이벤트에서 죽인 유닛
        optional<int32> _player{}; ///< 주인 없는 유닛(자원)의 일이면 없음
        int32           _value{ 0 };
        Type            _type{ Type::UnitCreated };
    };

    /**
     * @class RTSSimulation
     * @brief 스타크래프트 규칙을 줄인 RTS 한 판을 진행합니다. 화면과 입력은 게임이 맡고, 이 클래스는 규칙만 돌립니다.
     * @details 고정 걸음(`_fixedStep`)마다 아래 순서로 처리한다.
     *          1. 보급: 다 지은 건물이 주는 양(상한 `supplyMax`)과, 살아 있거나 생산 중인 유닛이 쓰는 양을 다시 센다.
     *          2. 명령: 유닛마다 맨 앞 명령을 처리한다. 이동은 `NavAgent`(A*)가 맡고, 여럿을 한 곳으로 보내면 흐름장 하나를 나눠 쓴다.
     *             공격, 채취, 건설은 목표의 가장자리까지 다가가 멈춘다. 할 일이 없거나 공격 이동이나 제자리 상태이면 시야(제자리는 사거리) 안에서 가장 가까운 적을 고른다.
     *          3. 채취: 자원으로 가서 캐고(자원 하나에 일꾼 하나), 가장 가까운 본진에 내려놓고, 다시 돌아가는 일을 반복한다. 다 캔 광물은 사라지고 일꾼은 근처 다른 광물로 간다.
     *          4. 건설과 생산: 일꾼이 붙어 있는 동안 건물이 올라가고(체력도 함께 오른다), 생산은 대기열 맨 앞부터 보급이 허락하면 시작한다.
     *          5. 전투: 피해는 max(최소 피해, 공격 - 방어)이다. 맞은 쪽 주인에게는 "공격받고 있다" 를 간격을 두고 알린다.
     *          6. 이동: 명령 · 전투가 모두 끝난 뒤 모든 유닛이 같은 이동 전 자리를 읽고 함께 옮긴다(리그 오브 레전드 방식). 워커 수와 상관없이 같은 비트이고 유닛 순서가 미는 결과에 들지 않는다.
     *          7. 안개: 팀마다 시야를 칠한다(본 셀은 Explored 로 남는다). 건물이 남지 않은 플레이어는 진다.
     *
     *          판 전체가 함께 보는 것(격자 · 유닛 · 플레이어 · 알림 · 시계)과 걸음의 순서는 이 클래스가 쥐고, 규칙은 다섯 부분 객체가 나눠 쥔다.
     *          명령과 이동은 `OrderController`, 생산과 경제는 `Economy`, 전투는 `Combat`, 탑승 · 성문 · 점령 · 첩보는 `Garrison`, 시야는 `TeamVision` 이다. 공개 명령 · 조회 함수는 맡은 부분 객체로 넘긴다.
     *
     *          카탈로그는 빌려 쓴다. 월드보다 오래 살아야 하고, 다시 읽힌 판으로는 `relinkCatalog` 뒤에 상태를 다시 읽어 옮긴다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API RTSSimulation
    {
    public:
        /** @brief 플레이어 하나입니다. */
        struct Player
        {
            Wallet*                _pWallet{ nullptr }; ///< 빌린 지갑이다(`addPlayer` 뒤 늘 있다). `RTSRules` 의 통화(광물, 가스)를 담는다. 지역 플레이어는 공유 지갑을 쓰고, AI 의 지갑은 게임이 가지고 있다
            float3                 _startPosition{};
            int32                  _supplyUsed{ 0 };
            int32                  _supplyCap{ 0 };
            int32                  _powerProduced{ 0 }; ///< 걸음 시작에 `computeSupply` 가 다시 센다(저장하지 않는다)
            int32                  _powerUsed{ 0 };     ///< 위와 같다
            int32                  _team{ 0 };
            optional<RTSStepCount> _lastUnderAttackAlert{}; ///< "공격받고 있다" 를 마지막으로 알린 걸음(알린 적 없으면 비어 있다)
            vector<RTSUnitID>      _listDepot{};            ///< 걸음 시작에 `computeSupply` 가 모은 본진 후보(슬롯 순서). 저장하지 않는 캐시다
            vector<RTSUnitID>      _listHero{};             ///< `_listDepot` 처럼 걸음 시작에 모은 영웅. 저장하지 않는 캐시다
            vector<hashed_string>  _listResearch{};         ///< 끝낸 연구 · 시대 · 진영 보너스 id(끝낸 순서)
            hashed_string          _faction{};              ///< 진영 id(비면 진영 없음)
            Countdown              _blackout{};             ///< 첩보원이 끊은 전력이 돌아오기까지
            uint8                  _bDefeated{ SW_FALSE };
            uint8                  _bHadBuilding{ SW_FALSE }; ///< 건물을 가진 적이 있다(시작 전에는 패배하지 않는다)

            bool hasResearched( const hashed_string& researchID ) const { return VectorUtil::contains( _listResearch, researchID ); }
            /** @brief 쓰는 전력이 내는 전력보다 많거나 첩보원이 전력을 끊었으면 true 입니다. 전력은 마지막 걸음 시작에 센 값입니다. */
            bool isLowPower() const { return _powerUsed > _powerProduced || _blackout.isActive(); }
        };

        REFLECT_BODY( DevReflect );

        static constexpr int32 kNoOwner = constant::InvalidIndex::kInt32;

        /**
         * @brief 카탈로그와 격자 크기로 빈 판을 엽니다. 규칙은 카탈로그의 `<Rules>`(`RTSCatalog::getRules`)이다 — 게임이 C++ 값으로 주는 길은 없다(감사 K-4).
         * @details 카탈로그 없는 판은 형식으로 없다(기본 생성자 없음). 경로 풀이가 같은 객체의 격자를 참조해 옮기거나 복사할 수 없으므로, 틀릴 수 있는 입력(규칙 범위 · 크기)을 거르는 `tryEmplace` 로 `optional` 자리에 바로 짓는다.
         *          생성자를 직접 부르는 쪽은 `tryEmplace` 가 거르는 입력(규칙이 범위 안, 크기 1 이상)을 보장해야 한다.
         */
        RTSSimulation( const RTSCatalog& catalog, int32 width, int32 height );
        RTSSimulation( const RTSSimulation& )            = delete;
        RTSSimulation& operator=( const RTSSimulation& ) = delete;

        /** @brief 왼쪽 아래 칸 · 한 변 크기로 적은 정사각 발자국 둘이 겹치면 true 입니다. */
        static bool overlapsFootprint( const int2& cellA, int32 sizeA, const int2& cellB, int32 sizeB )
        {
            const bool bAcrossX = cellA._x < cellB._x + sizeB && cellB._x < cellA._x + sizeA;
            const bool bAcrossY = cellA._y < cellB._y + sizeB && cellB._y < cellA._y + sizeA;
            return bAcrossX && bAcrossY;
        }
        /** @brief 발자국과 그 둘레 한 칸 중에 @p predicate( x, y ) 가 참인 칸이 있으면 true 입니다(해안 판정). */
        template <typename Predicate>
        static bool hasCellAround( const int2& cell, int32 footprint, Predicate&& predicate )
        {
            for ( int32 y = cell._y - 1; y <= cell._y + footprint; ++y )
            {
                for ( int32 x = cell._x - 1; x <= cell._x + footprint; ++x )
                {
                    if ( predicate( x, y ) )
                        return true;
                }
            }
            return false;
        }

        /**
         * @brief @p outWorld 자리에 판을 짓습니다(앞 판은 먼저 지운다).
         * @return 규칙이 범위 밖이거나 크기가 1 보다 작거나 격자로 못 쓰는 크기이면 오류를 남기고 false 이며 @p outWorld 는 빈다(1 로 올려 받지 않는다).
         */
        [[nodiscard]] static bool tryEmplace( optional<RTSSimulation>& outWorld, const RTSCatalog& catalog, int32 width, int32 height );
        /** @brief 빌린 카탈로그만 @p catalog 로 바꿉니다. 유닛 · 명령의 정의는 이어 읽는 `readState` 가 id 로 다시 찾는다 — 읽기 앞에서만 부른다. 규칙 수치(고정 걸음)는 연 판의 것이다. */
        void relinkCatalog( const RTSCatalog& catalog ) { _pCatalog = &catalog; }
        /** @brief 지형이 막힌 곳(절벽, 물)을 지정합니다. 유닛을 놓기 전에 칠합니다. */
        void setTerrainBlocked( int32 x, int32 y, bool bBlocked );
        /** @brief 지형이 막힌 칸(절벽 · 물)이면 true 입니다 — 건물 · 남의 땅은 세지 않는다. 격자 밖은 false 입니다(뷰가 절벽을 놓는 자리). */
        bool isTerrainBlocked( int32 x, int32 y ) const;
        /** @brief 물 칸을 지정합니다. 해상 유닛만 다니고 땅 유닛 · 건물은 놓을 수 없습니다. 유닛을 놓기 전에 칠합니다. */
        void setWater( int32 x, int32 y );
        /** @brief 물 칸이면 true 입니다. 격자 밖은 false 입니다. */
        bool isWater( int32 x, int32 y ) const;
        /**
         * @brief 공유 땅을 빌립니다. 월드 셀 (0, 0) 이 땅 셀 @p origin 에 해당합니다. 이후 건물은 놓을 때 땅을 얻고(막힘) 부서지면 반납합니다.
         * @details 다른 키트가 막아 둔 땅은 땅 격자에서 막힌 곳이다. 땅 리비전이 바뀌면 `update` 머리에서 땅 격자를 다시 칠한다(하늘 격자는 그대로 둔다).
         *          막히지 않은 남의 땅(도로)에도 건물을 짓지 못한다. 이미 놓인 건물은 땅을 얻지 않으므로 건물을 놓기 전에 호출해야 한다.
         */
        void claimLand( LandRegistry& land, const int2& origin );
        /** @brief 플레이어를 추가하고 플레이어 번호를 반환합니다. 자원은 빌린 지갑 @p pWallet 에서 쓰며, 지갑은 월드보다 오래 살아야 합니다. nullptr 이면 아무것도 살 수 없습니다. */
        int32 addPlayer( int32 team, Wallet& wallet, const float3& startPosition, const hashed_string& faction = {} );
        /** @brief 연구 · 진영 보너스 @p researchID 를 바로 끝낸 것으로 만듭니다(생산 대기열의 끝 · 진영 시작 · 임무 보상). 카탈로그의 Research 가 아니면 false 입니다. */
        bool grantResearch( int32 player, const hashed_string& researchID ) { return _economy.grantResearch( player, researchID ); }
        /** @brief 끝낸 시대 연구 수입니다(0 = 첫 시대). */
        int32 computeAge( int32 player ) const { return _economy.computeAge( player ); }
        /** @brief 유닛, 건물(건설이 끝난 상태), 자원을 놓습니다. 건물과 자원은 @p position 이 속한 셀이 왼쪽 아래가 됩니다. 놓을 수 없으면 무효 id 를 반환합니다. */
        RTSUnitID spawnUnit( const hashed_string& defID, int32 owner, const float3& position );

        // 명령. @p bQueue 가 true 이면 명령 대기열 뒤에 붙인다(쉬프트 입력).
        RTSCommandResult issueAttackMove( RTSUnitID unitID, const float3& target, bool bQueue = false ) { return _orderController.issueAttackMove( unitID, target, bQueue ); }
        RTSCommandResult issueGather( RTSUnitID unitID, RTSUnitID assetID, bool bQueue = false ) { return _orderController.issueGather( unitID, assetID, bQueue ); }
        /** @brief 일꾼이 @p cell(왼쪽 아래)에 @p buildingID 를 짓게 합니다. 비용은 그 위치에 도착해 건설을 시작할 때 냅니다. */
        RTSCommandResult issueBuild( RTSUnitID workerID, const hashed_string& buildingID, const int2& cell, bool bQueue = false ) { return _orderController.issueBuild( workerID, buildingID, cell, bQueue ); }
        /**
         * @brief 여러 유닛에게 같은 이동이나 공격 이동을 시킵니다. 무리가 크면 흐름장 하나를 함께 씁니다. 명령을 받은 유닛 수를 반환합니다.
         * @details @p bFormation 이면 목표 둘레에 대형 자리를 나눠 준다(사거리가 짧은 유닛이 앞줄, 흐름장 대신 유닛마다 경로).
         */
        int32 issueGroupMove( const vector<RTSUnitID>& listUnit, const float3& target, bool bAttackMove, bool bQueue = false, bool bFormation = false ) { return _orderController.issueGroupMove( listUnit, target, bAttackMove, bQueue, bFormation ); }
        /** @brief 지금 자리와 @p target 사이를 오가게 합니다. 두 곳이 한 칸보다 가까우면 `CannotDo` 입니다. */
        RTSCommandResult issuePatrol( RTSUnitID unitID, const float3& target, bool bQueue = false ) { return _orderController.issuePatrol( unitID, target, bQueue ); }

        /** @brief 건물의 생산 대기열에 유닛을 넣습니다. 비용(광물, 가스)은 지금 내고, 보급은 생산을 시작할 때 확인합니다. */
        RTSCommandResult train( RTSUnitID buildingID, const hashed_string& unitID ) { return _economy.train( buildingID, unitID ); }
        /**
         * @brief 플레이어 @p player 가 낸 명령(`RTSCommand`) 하나를 적용합니다. 화면이 바로 내리는 명령과 락스텝이 나눈 명령이 같은 길로 들어옵니다.
         * @details 명령의 유닛 가운데 @p player 의 살아 있는 유닛만 받는다(망을 건너온 입력이 남의 유닛을 움직이지 못한다). 받은 유닛 수를 반환합니다.
         */
        int32 applyCommand( int32 player, const RTSCommand& command );

        /**
         * @brief 실제 프레임 시간 @p deltaTime 을 배속 @p timeScale 로 진행합니다. 내부에서는 고정 걸음으로 나눠 처리합니다.
         * @return 이번에 진행한 월드 시간(걸음 수 × 걸음)입니다. 월드와 같이 도는 것(AI · 시계)은 이 값으로 돌려 월드와 어긋나지 않게 한다(감사 K-6).
         */
        float32 update( GameSeconds frameTime, float32 timeScale );
        /**
         * @brief `update` 를 걸음 하나씩 나눠 돌릴 때 씁니다. 땅 격자를 맞추고 이번 프레임에 돌 걸음 수를 냅니다. 걸음은 `stepOnce` 로 그 수만큼 돈다.
         * @details 걸음마다 판정할 쪽(교전 매치의 AI · 사냥)이 쓴다. 프레임 끝에 한 번 판정하면 배속 · 히치에서 한 프레임 안의 걸음이 판정 없이 지나간다.
         */
        [[nodiscard]] int32 beginFrame( GameSeconds frameTime, float32 timeScale );
        void                stepOnce();
        /** @brief 고정 걸음 하나의 길이입니다. */
        StepSeconds getStep() const { return _timestep.getStep(); }
        /** @brief 이벤트를 꺼내는 창구입니다. `claim` 으로 표를 받은 쪽만 꺼낼 수 있다 — 같은 월드를 붙인 화면 · 시스템이 서로의 이벤트를 가져가지 못한다. */
        NotificationPoller<RTSEvent> makeEventPoller() { return NotificationPoller<RTSEvent>{ _eventBuffer }; }

        // 조회
        const RTSUnit* findUnit( RTSUnitID unitID ) const;
        const Player*  findPlayer( int32 player ) const;
        int32          getPlayerCount() const { return static_cast<int32>( _listPlayer.size() ); }
        /** @brief 그 플레이어 지갑의 광물과 가스를 반환합니다. 지갑이 없으면 0 입니다. */
        int64 getBalance( int32 player, const hashed_string& resource ) const;
        /** @brief 살아 있는 유닛마다 @p function 을 호출합니다. */
        template <typename TFunction>
        void forEachUnit( TFunction&& function ) const
        {
            for ( const RTSUnit& unit : _listUnit )
            {
                if ( unit._bAlive )
                    function( unit );
            }
        }
        /** @brief @p predicate 를 채우는 살아 있는 유닛의 id 를 @p outListUnit 에 담습니다(앞 내용은 비운다). */
        template <typename TPredicate>
        void collectUnits( TPredicate&& predicate, vector<RTSUnitID>& outListUnit ) const
        {
            outListUnit.clear();
            forEachUnit( [&]( const RTSUnit& unit )
            {
                if ( predicate( unit ) )
                    outListUnit.push_back( unit._id );
            } );
        }
        /** @brief 그 위치를 덮는 유닛을 반환합니다. 건물과 자원은 셀, 유닛은 몸 기준이며 클릭 선택에 씁니다. */
        RTSUnitID pickUnit( const float3& position ) const;
        int32     countUnits( int32 player, const hashed_string& defID, bool bIncludeUnfinished ) const;
        /** @brief 생산 대기열과 건설 중인 것까지 센 수를 반환합니다. AI 가 같은 것을 두 번 시키지 않게 하려는 용도입니다. */
        int32 countPlanned( int32 player, const hashed_string& defID ) const;

        /** @brief 그 플레이어가 지금 @p def 를 짓거나 만들 수 있는지(진영 · 선행 조건 · 자원)입니다. 건설 · 생산 명령이 거절하는 이유와 같습니다. 자리 찾기처럼 비싼 일 앞에서 먼저 묻습니다. */
        RTSCommandResult evaluateCost( int32 player, const RTSUnitDef& def ) const { return _economy.evaluateCost( player, def ); }
        /** @brief @p nearPosition 둘레에서 건물을 놓을 자리를 찾습니다. 건물 둘레 한 셀은 비워 둡니다(AI 와 자동 배치용). 정제소는 가까운 빈 간헐천을 고릅니다. */
        [[nodiscard]] bool tryGetBuildSite( const hashed_string& buildingID, const float3& nearPosition, int32 minRadius, int32 maxRadius, int2& outCell ) const;
        /** @brief @p position 에서 가장 가까운 그 종류의 자원을 반환합니다. @p maxDistance 밖이면 무효 id 입니다. */
        RTSUnitID findNearestResource( const float3& position, const hashed_string& resource, float32 maxDistance ) const;
        /** @brief 가장 많은 자원(팔 양 이상)을 팔아 가장 적은 자원을 사는 거래를 고릅니다. 고를 것이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetTradeOffer( int32 player, hashed_string& outSell, hashed_string& outBuy ) const { return _economy.tryGetTradeOffer( player, outSell, outBuy ); }

        FogVisibility getVisibility( int32 player, const int2& cell ) const { return _vision.getVisibility( player, cell ); }
        /** @brief 그 플레이어(팀)가 지금 그 유닛을 볼 수 있는지 반환합니다. */
        bool isVisibleTo( int32 player, const RTSUnit& unit ) const { return _vision.isVisibleTo( player, unit ); }
        /** @brief 두 플레이어가 서로 적인지 반환합니다. 팀이 다르면 적이며(`TeamAttitudeInfo::isHostileTeam`), 주인 없음 같은 없는 플레이어는 누구와도 적이 아닙니다. */
        bool isEnemy( int32 playerA, int32 playerB ) const;
        /** @brief 남은 팀이 하나면 그 팀을 반환합니다. 판이 아직 이어지거나 무승부면 없습니다. */
        optional<int32> getWinningTeam() const;
        /** @brief 임무 목표를 이룬 팀이 이깁니다(캠페인 트리거). 이미 끝난 판은 그대로입니다. */
        void declareWinner( int32 team );
        /** @brief 남은 팀이 하나 이하라 판이 끝났으면 true 입니다. 마지막 팀들이 같은 걸음에 함께 탈락하면 이긴 팀 없이 끝난다(무승부). */
        bool isMatchEnded() const { return _bMatchOver != SW_FALSE; }

        const NavGrid&    getGrid() const { return _grid; }
        const RTSCatalog& getCatalog() const { return *_pCatalog; }
        const RTSRules&   getSettings() const { return _settings; }
        /** @brief 판을 연 뒤 지난 게임 시간입니다(걸음 수 × 걸음). 로그 · 화면용입니다. */
        GameSeconds getElapsed() const { return _stepCount.getElapsed( _timestep.getStep() ); }

        /**
         * @brief 땅, 유닛(위치, 명령, 생산, 채취), 플레이어, 안개, 시간을 씁니다. 핫 리로드와 세이브에 쓰며 설정과 카탈로그는 쓰지 않습니다.
         *        정의는 카탈로그 id 로, 유닛 참조는 세대를 포함한 id 로 적는다. 경로와 흐름장은 쓰지 않으므로, 읽은 쪽에서 맨 앞 명령의 경로를 다시 구한다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. `initialize` 를 먼저 호출해야 하며 크기와 카탈로그가 같아야 합니다.
         *        격자는 땅과 서 있는 건물, 자원의 발자국으로 다시 칠한다. 이동 중이던 유닛은 맨 앞 명령을 처음부터 다시 진행하고, 흐름장을 쓰던 무리 이동은 흐름장을 다시 빌린다.
         *        @return 크기가 다르거나, 카탈로그에 없는 유닛이 있거나, 데이터가 깨졌으면 false 이며 상태는 그대로 둔다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        /**
         * @class UnitSpatialGrid
         * @brief 버킷마다 첫 슬롯(`_listHead`)과 슬롯마다 다음 슬롯(`_listNext`)을 듭니다. 할당 없이 걸음마다 다시 짓습니다(`rebuild`).
         * @details 유닛 슬롯 번호만 알고 유닛 모양은 모른다 — 위치를 주는 쪽(`RTSSimulation`)이 넣고 거른다. 훑는 순서는 버킷 행 · 열, 버킷 안은 나중에 넣은 슬롯부터다
         *          (결정적 시뮬레이션이라 순서가 결과에 들어간다). 해시 격자(`SpatialHashGrid2D`)는 맵 크기가 정해진 판에 비해 무겁고 결과를 정렬해 순서가 달라진다.
         */
        class SW_KIT_API UnitSpatialGrid
        {
        public:
            /** @brief 격자 크기와 버킷 한 변(셀 수)으로 비웁니다. */
            void initialize( int32 gridWidth, int32 gridHeight, int32 bucketSize )
            {
                _bucketSize = bucketSize;
                _topology   = GridTopology{ ( gridWidth + bucketSize - 1 ) / bucketSize, ( gridHeight + bucketSize - 1 ) / bucketSize };
                _listHead.assign( static_cast<size_t>( _topology.getCellCount() ), constant::InvalidIndex::kInt32 );
                _listNext.clear();
            }

            /** @brief 비우고 슬롯 @p slotCount 개를 받을 준비를 합니다. 이어서 살아 있는 슬롯마다 `insert` 를 부릅니다. */
            void beginRebuild( size_t slotCount )
            {
                std::fill( _listHead.begin(), _listHead.end(), constant::InvalidIndex::kInt32 );
                _listNext.assign( slotCount, constant::InvalidIndex::kInt32 );
            }
            /** @brief 슬롯 @p slot 을 @p cell(격자 셀)이 속한 버킷에 넣습니다. 격자 밖 셀은 가장자리 버킷에 넣습니다. */
            void insert( int32 slot, const int2& cell )
            {
                const int32  bucketX                   = MathUtil::clamp( cell._x / _bucketSize, 0, _topology._width - 1 );
                const int32  bucketY                   = MathUtil::clamp( cell._y / _bucketSize, 0, _topology._height - 1 );
                const size_t bucket                    = static_cast<size_t>( _topology.toIndex( bucketX, bucketY ) );
                _listNext[static_cast<size_t>( slot )] = _listHead[bucket];
                _listHead[bucket]                      = slot;
            }

            /** @brief @p center 둘레 @p reach(월드 거리) 사각형에 걸린 버킷의 슬롯마다 @p function( slot ) 을 부릅니다. 걸러 내기는 부르는 쪽이 합니다. */
            template <typename TFunction>
            void forEachSlotNear( const NavGrid& grid, const float3& center, float32 reach, TFunction&& function ) const
            {
                if ( _listHead.empty() )
                    return;
                const float32 bucketLength = grid.getCellSize() * static_cast<float32>( _bucketSize );
                const int32   lastBucketX  = _topology._width - 1;
                const int32   lastBucketY  = _topology._height - 1;
                const int32   minBucketX   = MathUtil::clamp( static_cast<int32>( ( center._x - reach - grid.getOrigin()._x ) / bucketLength ), 0, lastBucketX );
                const int32   maxBucketX   = MathUtil::clamp( static_cast<int32>( ( center._x + reach - grid.getOrigin()._x ) / bucketLength ), 0, lastBucketX );
                const int32   minBucketY   = MathUtil::clamp( static_cast<int32>( ( center._z - reach - grid.getOrigin()._z ) / bucketLength ), 0, lastBucketY );
                const int32   maxBucketY   = MathUtil::clamp( static_cast<int32>( ( center._z + reach - grid.getOrigin()._z ) / bucketLength ), 0, lastBucketY );
                for ( int32 bucketY = minBucketY; bucketY <= maxBucketY; ++bucketY )
                {
                    for ( int32 bucketX = minBucketX; bucketX <= maxBucketX; ++bucketX )
                    {
                        for ( int32 slot = _listHead[static_cast<size_t>( _topology.toIndex( bucketX, bucketY ) )]; slot >= 0; slot = _listNext[static_cast<size_t>( slot )] )
                        {
                            function( slot );
                        }
                    }
                }
            }

        private:
            vector<int32> _listHead;        ///< 버킷마다 첫 슬롯(-1 이면 끝)
            vector<int32> _listNext;        ///< 슬롯마다 다음 슬롯
            GridTopology  _topology{};      ///< 버킷 격자
            int32         _bucketSize{ 1 }; ///< 버킷 한 변의 셀 수
        };

        /**
         * @class OrderController
         * @brief 명령 대기열과 이동을 맡습니다. 명령을 받아 붙이고, 걸음마다 맨 앞 명령을 진행하고, 경로 요청과 흐름장을 쥡니다.
         * @details 유닛이 경로 표(`RTSUnit::_pathRequest`)를 쥐고 `PathRequestQueue` 는 남은 표가 없어야 사라질 수 있어, 이 객체를 유닛 목록보다 먼저 선언한다.
         */
        class SW_KIT_API OrderController
        {
        public:
            explicit OrderController( RTSSimulation& simulation );
            OrderController( const OrderController& )            = delete;
            OrderController& operator=( const OrderController& ) = delete;

            RTSCommandResult issueMove( RTSUnitID unitID, const float3& target, bool bQueue );
            RTSCommandResult issueAttackMove( RTSUnitID unitID, const float3& target, bool bQueue );
            RTSCommandResult issueAttack( RTSUnitID unitID, RTSUnitID targetID, bool bQueue );
            RTSCommandResult issueGather( RTSUnitID unitID, RTSUnitID assetID, bool bQueue );
            RTSCommandResult issueBuild( RTSUnitID workerID, const hashed_string& buildingID, const int2& cell, bool bQueue );
            RTSCommandResult issuePatrol( RTSUnitID unitID, const float3& target, bool bQueue );
            RTSCommandResult issueStance( RTSUnitID unitID, RTSStance stance );
            RTSCommandResult issueEnter( RTSUnitID unitID, RTSUnitID targetID, bool bQueue );
            RTSCommandResult issueHold( RTSUnitID unitID );
            RTSCommandResult issueStop( RTSUnitID unitID );
            int32            issueGroupMove( const vector<RTSUnitID>& listUnit, const float3& target, bool bAttackMove, bool bQueue, bool bFormation );

            RTSCommandResult pushOrder( RTSUnit& unit, const RTSOrder& order, bool bQueue );
            void             finishOrder( RTSUnit& unit );
            /** @brief 명령마다 잡은 경로 · 흐름장을 놓고 명령 목록을 비웁니다. 다음 명령은 시작하지 않는다. */
            void releaseAllOrders( RTSUnit& unit );
            void clearOrders( RTSUnit& unit );

            void updateOrder( RTSUnit& unit, float32 deltaTime );
            /** @brief 슬롯 @p unitCount 개까지의 움직이는 유닛을 한 걸음 옮깁니다. 모두 이동 전 자리를 읽어 워커에서 계산하고, 다 끝난 뒤 자리를 바꿉니다. 걸음마다 명령 · 전투 뒤에 한 번입니다. */
            void updateMovement( size_t unitCount, float32 deltaTime );
            /** @brief 목표 쪽으로 걷습니다. 목표가 움직이면 간격을 두고 경로를 다시 구합니다. */
            void approach( RTSUnit& unit, const float3& target, bool bForce );
            void snapToWalkable( RTSUnit& unit );
            /** @brief 이번 걸음의 땅 경로 요청을 워커로 풀고 유닛 순서로 적용합니다(경로를 따라가거나, 갈 수 없으면 걸을 수 있는 칸으로 민다). 걸음마다 유닛 갱신 뒤에 한 번입니다. */
            void applyPathResults();
            /** @brief 땅 격자가 바뀌었으면 쓰고 있는 흐름장을 다시 구합니다. */
            void refreshFlowField();
            void clearFlowField() { _flowParams.clear(); }
            /** @brief 읽어 들인 무리 이동 명령에 흐름장을 다시 빌립니다. */
            void restoreFlowField( RTSOrder& order );

        private:
            void beginOrder( RTSUnit& unit );
            void releaseOrder( RTSUnit& unit, RTSOrder& order );
            /** @brief 지점 명령(이동 · 공격 이동)을 붙입니다. 못 쏘는 유닛의 공격 이동은 이동이 됩니다. */
            RTSCommandResult issuePointOrder( RTSUnitID unitID, RTSOrderType type, const float3& target, bool bQueue );
            /** @brief 판정을 통과한 대상 명령(공격 · 채집 · 타기)을 붙입니다. */
            RTSCommandResult pushTargetOrder( RTSUnit& unit, RTSOrderType type, const RTSUnit& target, bool bQueue );
            /** @brief 길이 끊겨(성벽) 자동 목표에 닿지 못하면 길 끝에 가장 가까운 적 성벽 · 성문을 목표로 바꿉니다. */
            void retargetBlockingWall( RTSUnit& unit, const float3& pathEnd );
            /** @brief 이웃을 모아 @p unit 의 행위자만 한 걸음 진행합니다. 워커가 부른다 — `_position` 은 바꾸지 않고, 목록 둘은 부르는 쪽이 유닛마다 다시 쓰는 그릇입니다. */
            void updateAgent( RTSUnit& unit, float32 deltaTime, vector<RTSUnitID>& outListNear, vector<float3>& outListNeighbor ) const;

        private:
            RTSSimulation&                   _simulation;
            FlowFieldCache                   _flowParams;      ///< 무리 이동이 목적지마다 나눠 쓰는 흐름장(땅 격자)
            GridPathfinder                   _waterPathfinder; ///< 해상 유닛은 수가 적어 요청 줄 없이 그 자리에서 경로를 구한다
            GridPathSolver                   _pathSolver;      ///< 땅 격자 경로 풀이(레인마다 탐색기) — `_pathQueue` 보다 먼저 선언한다
            PathRequestQueue<GridPathSolver> _pathQueue;       ///< 이번 걸음의 땅 경로 요청 — 걸음 끝에 한 번 워커로 풀고 요청 순서대로 적용한다
            vector<RTSUnitID>                _listQueryScratch;
        };

        /**
         * @class Economy
         * @brief 생산과 경제를 맡습니다. 보급 · 전력을 세고, 채취 · 건설 · 생산을 진행하고, 비용 · 연구 · 교역을 판정합니다.
         */
        class SW_KIT_API Economy
        {
        public:
            explicit Economy( RTSSimulation& simulation );
            Economy( const Economy& )            = delete;
            Economy& operator=( const Economy& ) = delete;

            RTSCommandResult   train( RTSUnitID buildingID, const hashed_string& unitID );
            bool               cancelTrain( RTSUnitID buildingID );
            void               setRallyPoint( RTSUnitID buildingID, const float3& position );
            RTSCommandResult   trade( RTSUnitID marketID, const hashed_string& sell, const hashed_string& buy );
            [[nodiscard]] bool tryGetTradeOffer( int32 player, hashed_string& outSell, hashed_string& outBuy ) const;
            RTSCommandResult   evaluateCost( int32 player, const RTSUnitDef& def ) const;

            bool  grantResearch( int32 player, const hashed_string& researchID );
            int32 computeAge( int32 player ) const;
            /** @brief 주인의 연구에서 보너스를 다시 더합니다(놓기 · 복원 · 연구 완료 · 점령). 이동 속도는 `updateAgent` 가 걸음마다 읽습니다. */
            void applyResearch( RTSUnit& unit );
            /** @brief 전력을 쓰지 않거나 전력이 모자라지 않으면 true 입니다(방어 · 충전 조건). */
            bool isPowered( const RTSUnit& unit ) const;

            /** @brief 플레이어마다 보급 · 전력과 본진 · 영웅 후보를 다시 셉니다. 걸음 시작에 한 번입니다. */
            void computeSupply();
            void updateGather( RTSUnit& unit, RTSOrder& order, float32 deltaTime );
            void updateBuild( RTSUnit& unit, RTSOrder& order, float32 deltaTime );
            void updateProduction( RTSUnit& building, float32 deltaTime );

        private:
            /** @brief 선행 조건(`requires`)이 끝났는지입니다 — 끝낸 연구이거나 다 지은 건물입니다. */
            bool hasRequirement( int32 player, const hashed_string& requiredID ) const;
            void payCost( Player& player, const RTSUnitDef& def ) const;
            void refundCost( Player& player, const RTSUnitDef& def ) const;
            /** @brief 그 플레이어의 가장 가까운, 건설이 끝난 본진을 반환합니다. */
            RTSUnitID findNearestDepot( int32 player, const float3& position ) const;
            /** @brief 실은 자원을 가까운 저장소로 가져가 지갑에 넣습니다(채취의 `Returning` 단계). */
            void returnCargo( RTSUnit& unit );
            /** @brief 채취 시간이 차면 @p source 에서 캐 싣고 돌아가는 단계로 넘깁니다. @p target 은 일꾼이 붙은 유닛(광물이나 정제소)입니다. */
            void updateHarvest( RTSUnit& unit, RTSUnit& target, RTSUnit& source, float32 deltaTime );
            void startConstruction( RTSUnit& worker, RTSOrder& order );
            void completeProduction( RTSUnit& building );

        private:
            RTSSimulation&    _simulation;
            vector<RTSUnitID> _listQueryScratch;
        };

        /**
         * @class Combat
         * @brief 전투를 맡습니다. 칠 수 있는지 판정하고, 목표를 고르고, 피해를 주고, 초무기를 충전해 쏩니다.
         */
        class SW_KIT_API Combat
        {
        public:
            explicit Combat( RTSSimulation& simulation );
            Combat( const Combat& )            = delete;
            Combat& operator=( const Combat& ) = delete;

            RTSCommandResult launchSuperweapon( RTSUnitID buildingID, const float3& target );
            bool             canAttack( const RTSUnit& attacker, const RTSUnit& target ) const;
            /**
             * @brief 반경 안의 가장 먼저 칠 목표입니다. 후보는 `_listQueryScratch` 에 모은다(프레임마다 유닛마다 불려 지역 목록이면 그만큼 할당한다).
             * @details 이 유닛이 찾을 걸음이 아니면(`RTSRules::_autoTargetInterval`) 무효 id 입니다. 부르는 쪽은 목표가 없는 것과 똑같이 다룬다.
             */
            RTSUnitID selectAutoTarget( const RTSUnit& unit, float32 radius );
            void      updateCombat( RTSUnit& unit );
            void      dealDamage( RTSUnit& attacker, RTSUnit& target );
            void      updateCharge( RTSUnit& building, float32 deltaTime );

        private:
            /** @brief 이미 계산한 피해를 넣고 알림 · 반격 · 처치 수 · 진급을 처리합니다. */
            void applyDamage( RTSUnit& attacker, RTSUnit& target, float32 damage );
            /** @brief @p unit 둘레의 아군 영웅이 주는 피해 비율 가산(가장 큰 것 하나, 영웅 자신은 제외)입니다. */
            float32 computeAuraBonus( const RTSUnit& unit ) const;

        private:
            RTSSimulation&    _simulation;
            vector<RTSUnitID> _listQueryScratch;
        };

        /**
         * @class Garrison
         * @brief 건물 · 수송에 드나드는 일을 맡습니다. 타기 · 내리기 · 성문 여닫기와, 공병 · 첩보원이 적 건물에 들어가서 하는 점령 · 첩보입니다.
         */
        class SW_KIT_API Garrison
        {
        public:
            explicit Garrison( RTSSimulation& simulation );
            Garrison( const Garrison& )            = delete;
            Garrison& operator=( const Garrison& ) = delete;

            int32            unloadAll( RTSUnitID containerID );
            RTSCommandResult toggleGate( RTSUnitID gateID );
            /** @brief @p unit 이 @p target 에 들어갈 수 있는지(태우기 · 점령 · 첩보)입니다. */
            bool canEnter( const RTSUnit& unit, const RTSUnit& target ) const;
            /** @brief 유닛을 @p containerID(무효 id 면 판 위)로 옮기고 태운 쪽 목록을 함께 맞춥니다. */
            void setContainer( RTSUnit& passenger, RTSUnitID containerID );
            void updateEnter( RTSUnit& unit, RTSOrder& order );
            void updateContained( RTSUnit& unit );

        private:
            [[nodiscard]] bool unload( RTSUnit& passenger, const RTSUnit& container );
            void               captureBuilding( RTSUnit& building, int32 newOwner );
            void               infiltrate( RTSUnit& building, int32 spyOwner );

        private:
            RTSSimulation& _simulation;
        };

        /**
         * @class TeamVision
         * @brief 팀마다의 시야(안개)를 맡습니다. 간격마다 유닛의 시야로 다시 칠하고, 칸과 유닛이 보이는지 답합니다.
         */
        class SW_KIT_API TeamVision
        {
        public:
            explicit TeamVision( RTSSimulation& simulation );
            TeamVision( const TeamVision& )            = delete;
            TeamVision& operator=( const TeamVision& ) = delete;

            void          reset( int32 width, int32 height ) { _fog.reset( width, height ); }
            void          ensureTeamCount( int32 teamCount ) { _fog.ensureTeamCount( teamCount ); }
            int32         getTeamCount() const { return _fog.getTeamCount(); }
            FogVisibility getVisibility( int32 player, const int2& cell ) const;
            bool          isVisibleTo( int32 player, const RTSUnit& unit ) const;
            /** @brief 다시 칠할 때(`RTSRules::_visionInterval`)가 됐으면 살아 있는 유닛의 시야로 안개를 다시 칠합니다. */
            void update( StepSeconds step );

            /** @brief 저장할 안개입니다. 읽은 안개는 검사를 마친 뒤 `setFog` 로 바꿉니다. */
            const FogOfWar& getFog() const { return _fog; }
            void            setFog( FogOfWar&& fog ) { _fog = std::move( fog ); }

        private:
            RTSSimulation& _simulation;
            FogOfWar       _fog; ///< 팀 시야(안개)와 다시 칠하기 타이머
        };

        RTSUnit* findUnitMutable( RTSUnitID unitID );
        void     freeDeadUnits();
        float32  computeRectDistance( const float3& position, const int2& cell, int32 footprint ) const;
        /** @brief @p position 에서 @p target 의 가장자리(유닛은 반지름, 건물은 발자국)까지 거리입니다. */
        float32   computeGap( const float3& position, const RTSUnit& target ) const;
        RTSUnitID allocateUnit();
        void      stepFixed( StepSeconds step );
        void      rebuildBuckets();
        /** @brief 읽은 뒤 저장하지 않는 칸(연구 보너스 · 탄 유닛 목록 · 길찾기 에이전트)을 다시 만들고, 흐름장을 쓰던 명령(@p listFlowFieldOrder, 유닛 · 명령 순서)에 흐름장을 다시 빌립니다. */
        void    restoreUnits( const vector<uint8>& listFlowFieldOrder );
        void    updateUnit( RTSUnit& unit, StepSeconds step );
        void    updateDefeat();
        bool    isWithinReach( const RTSUnit& unit, const RTSUnit& target, float32 reach ) const;
        float32 computeEdgeDistance( const RTSUnit& unit, const RTSUnit& target ) const;
        /** @brief `queryUnits` 의 몸통입니다. @p maxExtent 는 찾을 상대의 몸 크기 상한이라 그만큼 떨어진 버킷까지 봅니다(더 큰 상대는 빠질 수 있다). */
        void collectUnitsNear( const float3& center, float32 radius, float32 maxExtent, vector<RTSUnitID>& outListUnit ) const;
        void killUnit( RTSUnit& unit, RTSUnitID killerID );
        void placeFootprint( const RTSUnit& unit, bool bBlocked );
        /** @brief 땅 격자를 지형, 남이 막은 땅, 서 있는 건물과 자원의 발자국으로 다시 칠합니다. */
        void rebuildGrid();
        /** @brief 건물 발자국이 격자 안의 빈 땅이고 필요한 물가에 닿았는지입니다. 유닛 · 열린 성문은 보지 않습니다. */
        [[nodiscard]] bool isGroundFree( const hashed_string& buildingID, const int2& cell, int32 footprint ) const;
        /** @brief 땅 유닛이 서 있거나 열린 성문이 있어 건물을 놓지 못하는 칸을 SW_TRUE 로 채웁니다(격자 크기). 자리를 여럿 볼 때 자리마다 유닛을 훑지 않게 한다. */
        void               collectOccupiedCells( vector<uint8>& outListOccupied ) const;
        [[nodiscard]] bool tryGetSpawnPosition( const RTSUnit& building, const NavGrid& grid, float3& outPosition ) const;
        /** @brief 정의가 다니는 격자(땅 · 하늘 · 물)입니다. */
        const NavGrid& getDomainGrid( const RTSUnitDef& def ) const;
        /** @brief 해상 유닛을 만드는 건물이면 발자국 둘레에 물이 있어야 합니다. 그 밖은 늘 true 입니다. */
        bool hasRequiredCoast( const hashed_string& buildingID, const int2& cell, int32 footprint ) const;
        /** @brief 열린 성문과 겹치는 자리인지 봅니다. 그 칸은 걸을 수 있지만 건물은 놓지 못합니다. */
        bool overlapsOpenGate( const int2& cell, int32 footprint ) const;
        void pushEvent( RTSEvent::Type type, int32 player, RTSUnitID unitID, const hashed_string& defID, int32 value = 0, RTSUnitID otherID = RTSUnitID{} );
        /** @brief 그 셀을 왼쪽 아래로 하는 건물의 가운데 위치를 반환합니다. */
        float3 computeFootprintCenter( const int2& cell, int32 footprint ) const;
        /** @brief 충전이 끝난 초무기 건물로 @p target 을 칩니다. 반지름 안의 자원이 아닌 모든 것이 방어를 무시한 피해를 받습니다(아군 포함). */
        FUNCTION( TestCallable )
        RTSCommandResult launchSuperweapon( RTSUnitID buildingID, const float3& target ) { return _combat.launchSuperweapon( buildingID, target ); }
        FUNCTION( TestCallable )
        RTSCommandResult issueMove( RTSUnitID unitID, const float3& target, bool bQueue = false ) { return _orderController.issueMove( unitID, target, bQueue ); }
        FUNCTION( TestCallable )
        RTSCommandResult issueAttack( RTSUnitID unitID, RTSUnitID targetID, bool bQueue = false ) { return _orderController.issueAttack( unitID, targetID, bQueue ); }
        /**
         * @brief 오른쪽 클릭에 해당하는 명령을 내립니다.
         * @details 적이면 공격하고, 자원이나 내 정제소면 채취하고(일꾼), 내가 덜 지은 건물이면 이어 짓고(일꾼), 그 밖에는 이동한다.
         * @param targetID 클릭한 유닛이다. 없으면 무효 id 이다.
         */
        FUNCTION( TestCallable )
        RTSCommandResult issueSmart( RTSUnitID unitID, const float3& position, RTSUnitID targetID, bool bQueue = false );
        FUNCTION( TestCallable )
        RTSCommandResult issueStance( RTSUnitID unitID, RTSStance stance ) { return _orderController.issueStance( unitID, stance ); }
        /** @brief 내 건물 · 수송에 타거나, 공병 · 첩보원이 적 건물에 들어갑니다. */
        FUNCTION( TestCallable )
        RTSCommandResult issueEnter( RTSUnitID unitID, RTSUnitID targetID, bool bQueue = false ) { return _orderController.issueEnter( unitID, targetID, bQueue ); }
        /** @brief 태운 유닛을 모두 내립니다. 태운 것이 없으면 0 입니다. */
        FUNCTION( TestCallable )
        int32 unloadAll( RTSUnitID containerID ) { return _garrison.unloadAll( containerID ); }
        /** @brief 성문을 여닫습니다. 닫을 자리에 유닛이 서 있으면 `CannotDo` 입니다. */
        FUNCTION( TestCallable )
        RTSCommandResult toggleGate( RTSUnitID gateID ) { return _garrison.toggleGate( gateID ); }
        /** @brief 대기열의 마지막 항목을 빼고 비용을 돌려받습니다. */
        FUNCTION( TestCallable )
        bool cancelTrain( RTSUnitID buildingID ) { return _economy.cancelTrain( buildingID ); }
        FUNCTION( TestCallable )
        void setRallyPoint( RTSUnitID buildingID, const float3& position ) { _economy.setRallyPoint( buildingID, position ); }
        /** @brief @p center 둘레 @p radius 안(몸 가장자리 기준)에 있는 살아 있는 유닛을 모읍니다. */
        FUNCTION( TestCallable )
        void queryUnits( const float3& center, float32 radius, vector<RTSUnitID>& outListUnit ) const;
        /** @brief 건물을 그 셀에 놓을 수 있는지 반환합니다. 격자, 다른 건물, 땅 위의 유닛, 정제소는 간헐천 위인지, 빌린 공유 땅이 남의 것이 아닌지를 확인합니다. @p ignoreUnit 은 건설 중인 일꾼입니다. */
        FUNCTION( TestCallable )
        bool canPlaceBuilding( const hashed_string& buildingID, const int2& cell, RTSUnitID ignoreUnit = RTSUnitID{} ) const;
        /** @brief 교역소 @p marketID 에서 @p sell 을 정한 양만큼 팔고 @p buy 를 받습니다. */
        FUNCTION( TestCallable )
        RTSCommandResult trade( RTSUnitID marketID, const hashed_string& sell, const hashed_string& buy ) { return _economy.trade( marketID, sell, buy ); }

    private:
        NavGrid                                 _grid;
        NavGrid                                 _airGrid;         ///< 하늘 격자이다. 모두 열려 있고 크기는 같으며, 공중 유닛은 지형과 건물을 넘는다
        NavGrid                                 _waterGrid;       ///< 물 격자이다. 물 칸만 열려 있고 해상 유닛이 다닌다
        OrderController                         _orderController; ///< 유닛이 이 객체의 경로 요청 줄에 표를 쥔다 — `_grid` 뒤, `_listUnit` 앞에 선언한다
        PagedArray<RTSUnit, PagedArraySequence> _listUnit;        ///< 슬롯 번호가 id 의 index 이다(주소가 고정된 줄이라 걸음 중에 유닛이 생겨도 다른 유닛 참조가 유지된다)
        vector<uint32>                          _listGeneration;  ///< 슬롯마다의 세대
        IDAllocator<uint32, IDPolicy::Reuse>    _freeSlot;
        vector<Player>                          _listPlayer;
        NotificationBuffer<RTSEvent>            _eventBuffer;
        vector<uint8>                           _listTerrainBlocked;
        vector<uint8>                           _listWater; ///< 칸마다 물이면 SW_TRUE
        Economy                                 _economy;
        Combat                                  _combat;
        Garrison                                _garrison;
        TeamVision                              _vision;
        UnitSpatialGrid                         _buckets;                  ///< 이웃 탐색 버킷(버킷 하나는 `_settings._bucketSize` 셀)
        vector<int32>                           _listBuildingCountScratch; ///< `updateDefeat` 가 걸음마다 쓰는 플레이어별 건물 수
        const RTSCatalog*                       _pCatalog;
        RTSRules                                _settings;
        FixedTimestep                           _timestep;
        PROPERTY( NoSave )
        RTSStepCount _stepCount;    ///< 판을 연 뒤 돈 고정 걸음 수(테스트가 반사 칸으로 읽는다)
        LandBinding  _land;         ///< 빌린 공유 땅(없으면 단독 동작)
        int32        _winningTeam;  ///< 판이 이어지거나 무승부면 팀 정본의 `kNoTeam`(`TeamAttitude.h`)
        uint32       _landRevision; ///< 마지막으로 땅 격자를 칠한 땅 리비전
        float32      _mobileExtent; ///< 이동 유닛끼리의 이웃 조회에 더하는 거리(`rebuildBuckets` 가 카탈로그에서 구한다)
        uint8        _bMatchOver;   ///< 판이 끝났다. 이긴 팀이 없으면 무승부다
    };
} // namespace sw
