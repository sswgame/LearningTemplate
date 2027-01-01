/**
 * @file CitySimulation.h
 * @brief 도시 한 판을 진행합니다. 땅, 도로, 건물 배치, 노동 배분, 순회 일꾼(서비스, 상인, 수레, 세리), 집 진화, 이민, 달마다 소비와 세금과 임금, 해마다 범람을 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/CityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class Wallet;

    /** @brief 건설과 도로 놓기의 결과입니다. */
    ENUM()
    enum class CityPlaceResult : uint8
    {
        Ok = 0,
        OutOfBounds,
        Occupied,
        BadTerrain, ///< 물이나 바위이거나, 그 건물이 요구하는 땅이 아니다
        NotEnoughMoney,
        UnknownBuilding,
    };

    /** @brief 일꾼의 종류입니다. */
    ENUM()
    enum class CityWalkerType : uint8
    {
        Service = 0, ///< 서비스 일꾼과 세리이다. 도로를 돌아다니다 돌아간다
        Trader,      ///< 시장 상인이다. 지나는 집에 물자를 판다
        Cart,        ///< 생산한 물자를 창고로 나른다
        Count,
    };

    struct CityStepTag;
    /** @brief 도시 시뮬레이션의 고정 걸음 수입니다. */
    using CityStepCount = StepCount<CityStepTag>;

    /** @brief 일꾼 하나입니다. 화면에 그리는 위치는 `_tile` 에서 `_nextTile` 사이의 `_progress` 지점입니다. */
    REFLECT( DevReflect )
    struct CityWalker
    {
        REFLECT_BODY( DevReflect );
        vector<int2>   _listPath{};    ///< 정해 둔 경로이다(수레와 돌아가는 일꾼이 쓴다). 맨 뒤가 다음 타일이다
        vector<int2>   _listVisited{}; ///< 돌아다니며 지난 타일이다(되도록 새 길로 가게 하려는 용도)
        hashed_string  _cargoGood{};
        int2           _tile{};
        int2           _previousTile{ constant::InvalidIndex::kInt32, constant::InvalidIndex::kInt32 };
        int2           _nextTile{};
        float32        _progress{ 0.0f };
        int32          _homeBuilding{ constant::InvalidIndex::kInt32 };
        int32          _targetBuilding{ constant::InvalidIndex::kInt32 };
        int32          _stepsLeft{ 0 };
        int32          _cargoAmount{ 0 };
        CityWalkerType _type{ CityWalkerType::Service };
        int32          _service{ constant::InvalidIndex::kInt32 }; ///< 서비스의 행 번호(없으면 -1)
        uint8          _bReturning{ SW_FALSE };
        uint8          _bAlive{ SW_TRUE };
    };

    /** @brief 게임에 알리는 이벤트(로그와 알림)입니다. */
    struct CityEvent
    {
        ENUM()
        enum class Type : uint8
        {
            MonthEnded = 0,
            HouseEvolved,
            HouseDevolved,
            Flood,
            GoodsDelivered,
            ZoneDeveloped,
            Disaster,
        };
        int32           _value{ 0 }; ///< 달 끝은 번 돈, 진화는 새 단계, 범람은 비옥함(%), 재난은 잃은 사람이다
        optional<int32> _building{};
        Type            _type{ Type::MonthEnded };
    };

    /**
     * @class CitySimulation
     * @brief 파라오와 시저 3 의 규칙을 줄인 도시입니다.
     * @details 고정 걸음(`_fixedStep`)마다 아래 순서로 처리한다.
     *          1. 노동: 인구 x `_workerRatio` 를 물, 식량 사슬, 나머지 서비스 순으로 건물에 나눈다. 효율은 받은 일꾼 수 / 필요한 일꾼 수이다.
     *          2. 건물: 반경 서비스(우물)는 둘레 집에 바로 주고, 순회 서비스와 시장은 간격마다 일꾼을 내보낸다. 생산자는 효율 x 비옥함만큼 만들어 수레로
     *             같은 도로망의 창고에 보내고, 시장은 같은 도로망의 창고에서 물자를 사 온다.
     *          3. 일꾼: 도로를 따라 걷는다. 순회 일꾼은 안 가 본 길을 먼저 고르고, 걸음을 다 쓰면 집으로 돌아간다. 지나는 셀 둘레의 집에 서비스와 물자를 준다.
     *          4. 집: 다음 단계의 서비스, 물자, 매력도 조건이 이어지면 단계가 오르고, 지금 단계의 조건을 잃으면 내려간다. 빈 자리가 있고 일자리가 남으면 사람이 들어온다.
     *
     *          달 결산(`settleMonth`)에서는 물자를 먹고(네 사람에 하나), 세리가 다녀간 집이 세금을 내고, 일꾼 임금을 낸다. 디렉터가 공유 시계의 달 넘김에 맞춰 `settleMonth` 를 호출한다.
     *          해가 바뀌면 범람이 범람원의 비옥함을 정한다.
     *          카탈로그는 빌려 쓴다. 시뮬레이션보다 오래 살아야 하고 바뀌지 않아야 한다.
     */
    REFLECT( Abstract )
    class SW_KIT_API CitySimulation
    {
    public:
        /** @brief 타일 하나입니다. */
        REFLECT( DevReflect )
        struct Tile
        {
            REFLECT_BODY( DevReflect );
            int32 _buildingIndex{ constant::InvalidIndex::kInt32 };
            int32 _roadComponent{ constant::InvalidIndex::kInt32 }; ///< 이어진 도로끼리 같은 번호를 가진다(도로가 아니면 -1)
            int16 _desirability{ 0 };
            uint8 _terrain{ 0 }; ///< 땅의 행 번호(`CityCatalog::getTerrainRows`)
            uint8 _bRoad{ SW_FALSE };
            uint8 _zone{ 0 }; ///< 0 은 구역 없음, 그 밖은 `CityCatalog::getZones` 의 행 번호 + 1
        };

        /** @brief 지은 건물 하나입니다(집 포함). */
        REFLECT( DevReflect )
        struct Building
        {
            REFLECT_BODY( DevReflect );
            ItemStackList                   _stock{};
            const CityBuildingDef*          _pDef{ nullptr };
            int2                            _origin{};
            int2                            _accessTile{ constant::InvalidIndex::kInt32, constant::InvalidIndex::kInt32 }; ///< 붙어 있는 도로 타일이다(없으면 -1)
            float32                         _efficiency{ 0.0f };                                                           ///< 배정된 일꾼 수 / 필요한 일꾼 수이다(일꾼이 필요 없는 건물은 길만 있으면 1)
            Countdown                       _walkerTimer{};                                                                ///< 다음 일꾼까지 남은 시간(일꾼 비율만큼 흐른다)
            float32                         _productionProgress{ 0.0f };
            float32                         _evolveTimer{ 0.0f };
            vector<optional<CityStepCount>> _listLastServed{}; ///< 서비스 행마다 마지막으로 받은 걸음(받은 적 없으면 비어 있다)
            float32                         _devolveTimer{ 0.0f };
            Countdown                       _immigrationTimer{}; ///< 다음 이민까지 남은 시간(이민을 받을 수 있을 때만 흐른다)
            int32                           _assignedWorkers{ 0 };
            int32                           _activeWalkerCount{ 0 };
            int32                           _level{ 0 }; ///< 집 단계
            int32                           _population{ 0 };
            int32                           _incomingCargo{ 0 }; ///< 이 창고로 오는 수레의 짐 합. 수레에서 나오는 값이라 적지 않는다(`restoreDerivedCounts`)
            uint8                           _bAlive{ SW_TRUE };

            bool hasRoadAccess() const { return _accessTile._x >= 0; }
            bool isHouse() const { return _pDef != nullptr && _pDef->_type == CityBuildingType::House; }
        };

        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "CITY" };

        /**
         * @brief 빈 도시를 엽니다. 돈은 빌린 지갑(@p wallet — 필수, 통화는 `CityRules::_currency`)에서 나가고 들어옵니다.
         * @details 카탈로그와 지갑 없는 도시는 형식으로 없다: 기본 생성자가 없고 리플렉션이 만들지 않는다(`Abstract`). 달 결산에서 돈이 모자라면 지갑이 빚(`Wallet::charge`)을 진다.
         * @return 규칙은 카탈로그의 `<Rules>`(`CityCatalog::getRules`)이다 — 게임이 C++ 값으로 주는 길은 없다(감사 K-4). 크기가 1 이상이고 규칙이 범위 안이면 도시이고, 밖이면 오류를 남기고 비어 있습니다(값을 조용히 맞추지 않는다).
         */
        [[nodiscard]] static optional<CitySimulation> make( const CityCatalog& catalog, int32 width, int32 height, Wallet& wallet );
        /** @brief 칸의 땅을 정합니다. @p terrainIndex 는 카탈로그의 땅 행 번호다(`findTerrainIndex` — 행 밖이면 단언). */
        void setTerrain( int32 x, int32 y, int32 terrainIndex );
        /** @brief 이 도시의 카탈로그에서 땅 @p id 의 행 번호입니다. 없으면 비어 있습니다. */
        optional<int32> findTerrainIndex( const hashed_string& id ) const;
        /**
         * @brief 공유 땅을 빌립니다. 도시 셀 (0, 0) 이 땅 셀 @p origin 에 해당합니다. 이후 도로와 건물은 놓기 전에 땅을 얻고(건물은 막힘, 도로는 막히지 않음) 허물면 반납합니다.
         * @details 지형(`setTerrain`)은 땅 테이블과 무관하다. 이미 놓인 도로와 건물은 땅을 얻지 않으므로 건설하기 전에 호출해야 한다.
         */
        void claimLand( LandRegistry& land, const int2& origin );

        /**
         * @brief 한 달을 결산합니다. 물자를 먹고, 세리가 다녀간 집이 세금을 내고, 일꾼 임금을 냅니다. 돈이 모자라면 지갑이 빚을 집니다. @p bNewYear 가 true 이면 범람이 다음 해의 비옥함을 정합니다.
         * @details 달력은 공유 시계가 가지고 있다. 디렉터가 시계 알림(달 넘김, 해 넘김)을 받아 이 함수를 호출하며, 시뮬레이션은 시간을 세지 않는다.
         */
        void settleMonth( bool bNewYear );

        /** @brief 닫힌 첫 거래를 엽니다. 모두 열려 있으면 모두 닫습니다. 거래가 없는 카탈로그면 false 입니다. */
        bool  stepTrade();
        int32 getOpenTradeCount() const { return static_cast<int32>( _listOpenTrade.size() ); }
        /** @brief 지금까지 거래로 옮긴 물자 수입니다. */
        int32 getTradeUnitCount() const { return _tradeUnitCount; }

        /** @brief 도로 한 셀을 깝니다. 공유 땅이 남의 것이면 `Occupied` 를 반환합니다. */
        CityPlaceResult placeRoad( int32 x, int32 y );
        /** @brief 두 지점 사이에 ㄱ 자 도로를 깝니다(먼저 X, 다음 Y). 깐 셀 수를 반환합니다. */
        int32 placeRoadLine( const int2& from, const int2& to );
        /** @brief 건물을 @p x, @p y(왼쪽 아래 셀)에 짓습니다. 건물 영역의 공유 땅이 한 셀이라도 남의 것이면 `Occupied` 를 반환합니다. */
        CityPlaceResult placeBuilding( const hashed_string& buildingID, int32 x, int32 y );
        /** @brief 빈 칸에 구역을 칠합니다(칸마다 구역의 `cost`). 도로 · 건물 · 같은 구역 · 모르는 구역은 거절합니다. 구역은 허물기로 지웁니다. */
        CityPlaceResult placeZone( const hashed_string& zoneID, int32 x, int32 y );
        /** @brief 구역 @p zoneIndex 의 지금 수요입니다. 0 보다 크면 달 결산에서 건물 하나가 섭니다. */
        int32 computeZoneDemand( int32 zoneIndex ) const;
        /** @brief 칠한 칸(구역 위에 건물이 섰어도 센다) 수입니다. */
        int32 getZonedTileCount() const;
        /** @brief 수요가 있는데 공급이 모자란 (도로망, 공급망) 쌍의 수입니다. */
        int32 getUtilityShortageCount() const { return _utilityShortageCount; }
        /** @brief 재난 @p disasterIndex 를 지금 일으킵니다(심시티의 재난 메뉴). 건물이 없거나 없는 번호면 false 입니다. */
        bool  strikeDisaster( int32 disasterIndex );
        int32 getDisasterCount() const { return _disasterCount; }
        /** @brief 마지막 달 결산의 순수입(세금 − 임금 + 거래)입니다. */
        int32 getMonthIncome() const { return _monthIncome; }
        int32 getCasualtyCount() const { return _casualtyCount; }

        /** @brief 그 셀의 건물이나 도로(둘 다 없으면 구역 칠)를 허뭅니다. 허물었으면 true 를 반환합니다. */
        bool demolish( int32 x, int32 y );

        /**
         * @brief 실제 프레임 시간 @p deltaTime 을 배속 @p timeScale 로 진행합니다. 내부에서는 고정 걸음으로 나눠 처리합니다.
         * @return 이번에 진행한 도시 시간(걸음 수 × 걸음)입니다. 도시와 같이 도는 시계는 이 값으로 돌려 어긋나지 않게 한다(감사 K-6).
         */
        float32 update( GameSeconds frameTime, float32 timeScale );
        /** @brief 쌓인 이벤트를 꺼내는 창구입니다. `claim` 으로 표를 받은 쪽만 꺼낼 수 있다 — 같은 월드를 붙인 화면 · 시스템이 서로의 이벤트를 가져가지 못한다. */
        NotificationPoller<CityEvent> makeEventPoller() { return NotificationPoller<CityEvent>{ _eventBuffer }; }

        const Tile*               findTile( int32 x, int32 y ) const;
        const vector<Building>&   getBuildings() const { return _listBuilding; }
        const vector<CityWalker>& getWalkers() const { return _listWalker; }
        const Building*           findBuildingAt( int32 x, int32 y ) const;
        /** @brief 일꾼을 그릴 위치를 셀 단위 실수로 반환합니다. 셀 가운데가 .5 입니다. */
        static float2 computeWalkerPosition( const CityWalker& walker );

        int32 getWidth() const { return _topology._width; }
        int32 getHeight() const { return _topology._height; }
        /** @brief 도시의 셀 격자를 반환합니다. 셀 번호와 좌표는 이것으로 바꾸고 `index % 너비` 를 손으로 적지 않습니다. */
        const GridTopology&  getTopology() const { return _topology; }
        const hashed_string& getCurrency() const { return _settings._currency; }
        int32                getPopulation() const;
        int32                getWorkforce() const { return _workforce; }
        int32                getEmployed() const { return _employed; }
        float32              getFloodFertility() const { return _floodFertility; }
        /** @brief 문화 서비스(`CityServiceDef::_bCulture` — 종교와 오락)를 모두 받은 집 사람의 비율(0..1)을 반환합니다. 파라오의 문화 평가에 해당합니다. */
        float32 computeCultureCoverage() const;
        /** @brief 집 단계의 인구 가중 평균을 반환합니다(번영 평가). */
        float32 computeAverageHouseLevel() const;

        /**
         * @brief 타일, 건물, 일꾼, 돈, 달력, 난수를 씁니다. 핫 리로드와 세이브에 쓰며 설정과 카탈로그는 쓰지 않습니다. 읽는 쪽에서 같은 설정과 카탈로그로 `make` 해야 합니다.
         *        건물과 물자는 카탈로그 id 로 적는다(포인터는 실행마다 다르기 때문이다).
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. `make` 한 도시에서 호출해야 하며 크기와 카탈로그가 같아야 합니다.
         *        @return 크기가 다르거나, 카탈로그에 없는 건물, 타일 · 건물 · 일꾼이 서로 맞지 않는 값, 범위 밖 값이 있거나 데이터가 깨졌으면 false 이며 상태는 그대로 둔다.
         */
        SW_DECLARE_STATE_IO();

    private:
        CitySimulation( const CityCatalog& catalog, int32 width, int32 height, Wallet& wallet );

        void stepFixed( StepSeconds step );
        void assignLabor();
        /** @brief 연 거래를 카탈로그 순서로 처리하고 지갑의 변화(번 돈 − 낸 돈)를 돌려줍니다. */
        int32 settleTrades();
        /** @brief 건물 발밑을 지을 수 있는지 봅니다(돈 · 공유 땅 주장은 보지 않는다 — 땅은 `isUsable` 로만). */
        CityPlaceResult validateFootprint( const CityBuildingDef& def, int32 x, int32 y ) const;
        /** @brief 확인한 발밑에 건물을 세우고 번호를 돌려줍니다. */
        int32 occupy( const CityBuildingDef& def, int32 x, int32 y );
        void  developZones();
        void  computeUtilities();
        void  rollDisasters();
        int32 computeJobCount() const;
        void  updateBuildings( float32 deltaTime );
        void  updateWalkers( float32 deltaTime );
        void  updateHouses( float32 deltaTime );
        void  computeRoadComponents();
        void  computeDesirability();
        void  refreshAccess( Building& building ) const;

        void spawnRoamer( int32 buildingIndex, CityWalkerType type );
        void spawnCart( int32 buildingIndex );
        void stepWalker( CityWalker& walker );
        void serveAround( CityWalker& walker );
        void startReturn( CityWalker& walker );
        void removeWalker( CityWalker& walker );
        /** @brief 도로 타일 사이의 가장 짧은 경로(너비 우선)를 구합니다. 갈 수 없으면 false 를 반환합니다. */
        [[nodiscard]] bool tryGetRoadPath( const int2& from, const int2& to, vector<int2>& outListPath ) const;
        /** @brief 그 물건을 @p amount 만큼 받을 수 있고 같은 도로망에 있는 가장 가까운 창고입니다. 없으면 비어 있습니다. */
        optional<int32> findStorageFor( const hashed_string& goodID, int32 roadComponent, const int2& from, int32 amount ) const;
        static int32    computeStorageFree( const Building& storage );
        /** @brief 읽은 타일 · 일꾼에서 도로 조각 수와 창고로 오는 짐을 다시 셉니다. */
        void  restoreDerivedCounts();
        bool  hasReachedHouseLevel( const Building& house, int32 level ) const;
        bool  isTerrainBlocked( const Tile& tile ) const;
        bool  isRoad( int32 x, int32 y ) const;
        int32 getRoadComponent( const int2& tile ) const;
        /** @brief 그 집의 도로망이 공급망 @p utilityIndex 를 받고 있는지 반환합니다. */
        bool isHouseSupplied( const Building& house, int32 utilityIndex ) const;
        /** @brief 그 집이 그 서비스를 지금 받고 있는지 반환합니다. */
        FUNCTION( TestCallable )
        bool isHouseServed( const Building& house, int32 serviceIndex ) const;

    private:
        PROPERTY( CustomSave )
        vector<Tile> _listTile;
        PROPERTY( CustomSave )
        vector<Building> _listBuilding;
        PROPERTY( CustomSave )
        vector<CityWalker> _listWalker;
        PROPERTY( NoSave )
        NotificationBuffer<CityEvent> _eventBuffer;
        PROPERTY( NoSave )
        mutable GridSearchScratch _roadSearch; ///< 일꾼 길 찾기(`tryGetRoadPath`)가 호출마다 재사용하는 스크래치이다
        const CityCatalog*        _pCatalog;
        Wallet*                   _pWallet; ///< 빌린 지갑
        PROPERTY( NoSave )
        CityRules _settings;
        PROPERTY( RuntimeState )
        FixedTimestep _timestep{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        CityStepCount _stepCount{};
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        float32 _floodFertility{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _wageDebt{ 0.0f };
        PROPERTY( CustomSave )
        GridTopology _topology;
        PROPERTY( NoSave )
        LandBinding _land; ///< 빌린 공유 땅(없으면 단독 동작)
        PROPERTY( RuntimeState )
        int32 _monthIncome{ 0 };
        PROPERTY( NoSave )
        int32 _roadComponentCount{ 0 };
        PROPERTY( RuntimeState )
        vector<hashed_string> _listOpenTrade{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _tradeUnitCount{ 0 };
        PROPERTY( RuntimeState )
        DeterministicRandom32 _disasterRandom{}; ///< 재난 전용 — 범람 · 갈림길의 난수열을 바꾸지 않는다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _disasterCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _casualtyCount{ 0 };
        PROPERTY( NoSave )
        vector<uint8> _listUtilityOk{}; ///< 도로 조각 × 공급망. 걸음마다 다시 센다
        PROPERTY( NoSave )
        vector<float32> _listUtilitySupply{}; ///< `computeUtilities` 의 스크래치(도로 조각 × 공급망)
        PROPERTY( NoSave )
        vector<float32> _listUtilityDemand{}; ///< `computeUtilities` 의 스크래치(도로 조각 × 공급망)
        PROPERTY( NoSave )
        vector<int32> _listOpenStorage{}; ///< 이번 걸음에 일하는 창고의 건물 번호(오름차순, `assignLabor` 가 채운다). 걸음 안에서만 쓴다
        PROPERTY( NoSave )
        int32 _utilityShortageCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _workforce{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = "_workforce" )
        int32 _employed{ 0 }; ///< 일할 수 있는 사람에서 나눠 준다(`assignLabor`)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRoadsDirty{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bDesirabilityDirty{ SW_FALSE };
    };
} // namespace sw
