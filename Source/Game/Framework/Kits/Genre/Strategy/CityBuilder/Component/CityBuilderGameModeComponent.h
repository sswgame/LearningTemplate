/**
 * @file CityBuilderGameModeComponent.h
 * @brief 도시 건설 키트(`Game_CityBuilder`)의 디렉터 바탕 — 도시(`CitySimulation`) 하나와 카탈로그 · 배속을 들고, 짓기 · 철거 · 시간 명령을 받고, 화면이 읽을 도시 · 알림을 냅니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 모습과 입력은 클라이언트 모듈(`Game_Client_CityBuilder`)이
 *          이 바탕의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          파생은 둘이다: 공유 땅 · 지갑 · 시계 위의 도시(`SharedCityGameModeComponent`)와, 자기 땅 · 금고 · 달력을 가진 디렉터(Hub 의 나일 도시 미니게임 `NileGameModeComponent`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/CityCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/CitySimulation.h"
#include "Game/Framework/Runtime/Base/Flow/GameSpeedControl.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Wallet;
    struct WorldClockEvent;

    /**
     * @class CityBuilderGameModeComponent
     * @brief 도시 하나를 돌리는 디렉터의 공통 몫입니다. 땅 · 금고 · 달력 · 상태 본문은 파생이 듭니다.
     */
    REFLECT( Abstract, Category = "CityBuilder", DisplayName = "City Builder Game Mode", Tooltip = "Base of the game modes that run one city" )
    class SW_KIT_API CityBuilderGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CityBuilderGameModeComponent ); ///< 개발 명령 `city.*` 가 씬의 디렉터를 찾는다(`findUnique`)

        explicit CityBuilderGameModeComponent( GameObject& owner );
        ~CityBuilderGameModeComponent() override;

        // ---- 명령(판이 열린 동안만 받는다, 게임 스레드) ----
        /** @brief 타일에 도로를 깝니다. 판이 열리기 전이면 `OutOfBounds` 입니다. */
        CityPlaceResult submitPlaceRoad( const int2& tile );
        /** @brief 타일을 왼쪽 위로 건물 @p buildingID 를 짓습니다. 판이 열리기 전이면 `OutOfBounds` 입니다. */
        CityPlaceResult submitPlaceBuilding( const hashed_string& buildingID, const int2& tile );
        /** @brief 타일의 건물 · 도로를 허뭅니다. 허물 것이 없거나 판이 열리기 전이면 false 입니다. */
        [[nodiscard]] bool submitDemolish( const int2& tile );
        /** @brief 이웃 거래를 하나 더 엽니다(모두 열려 있으면 닫는다). 판이 열리기 전이거나 거래가 없으면 false 입니다. */
        [[nodiscard]] bool submitTradeStep();
        /** @brief 타일에 구역 @p zoneID 를 칠합니다. 판이 열리기 전이면 `OutOfBounds` 입니다. */
        CityPlaceResult submitPlaceZone( const hashed_string& zoneID, const int2& tile );
        /** @brief 카탈로그의 재난을 차례로 하나 일으킵니다(심시티의 재난 메뉴). 판이 열리기 전이거나 재난 · 건물이 없으면 false 입니다. */
        [[nodiscard]] bool submitDisaster();
        /** @brief 카탈로그 id 가 @p disasterID 인 재난을 일으킵니다. 판이 열리기 전이거나 그 재난 · 건물이 없으면 false 입니다. */
        [[nodiscard]] bool submitDisaster( const hashed_string& disasterID );
        /** @brief 일시정지 · 빠르게 · 느리게 입력입니다. 판이 열리기 전이면 false 입니다. 시계를 다른 길로 미는 디렉터는 덮어 거절한다. */
        [[nodiscard]] virtual bool submitTimeInput( GameSpeedCommand command );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 열린 판의 도시입니다. 판을 열기 전에는 계약 위반입니다(`isStarted` 로 먼저 거른다). */
        const CitySimulation& getCity() const { return requireCity(); }
        /** @brief 도시가 묶인 카탈로그입니다(도시가 든 행 번호 · 정의 포인터와 같은 판). 판을 열기 전에는 nullptr 입니다. */
        const CityCatalog* findCatalog() const { return _pCatalog.get(); }
        /** @brief `findCatalog` 를 소유 포인터로 돌려줍니다 — 어느 판으로 모습을 지었는지 기억하는 뷰가 쥔다. */
        shared_ptr<const CityCatalog> getCatalogSnapshot() const { return _pCatalog.snapshot(); }
        /** @brief 도시가 쓰는 금고입니다. 없으면 nullptr 입니다. */
        virtual const Wallet* findCityWallet() const = 0;
        /** @brief 금고의 도시 통화 잔고입니다. 금고가 없으면 값이 없다. */
        FUNCTION( Watch = "City.Money", Tooltip = "Money in the city treasury" )
        optional<int64> findMoney() const;
        /** @brief 도시 현황을 로그로 남깁니다(현황 키). */
        void logStatus() const override;
        /** @brief 도시의 인구입니다. */
        FUNCTION( Watch = "City.Population", Tooltip = "Population of the city" )
        optional<int32> findPopulation() const { return _city.transform( &CitySimulation::getPopulation ); }
        FUNCTION( Watch = "City.OpenTrades", Tooltip = "Open trade deals with neighbour cities" )
        optional<int32> findOpenTradeCount() const { return _city.transform( &CitySimulation::getOpenTradeCount ); }
        FUNCTION( Watch = "City.TradeUnits", Tooltip = "Goods moved by trade deals" )
        optional<int32> findTradeUnitCount() const { return _city.transform( &CitySimulation::getTradeUnitCount ); }
        FUNCTION( Watch = "City.ZonedTiles", Tooltip = "Tiles painted with a zone" )
        optional<int32> findZonedTileCount() const { return _city.transform( &CitySimulation::getZonedTileCount ); }
        FUNCTION( Watch = "City.Disasters", Tooltip = "Disasters that struck" )
        optional<int32> findDisasterCount() const { return _city.transform( &CitySimulation::getDisasterCount ); }
        FUNCTION( Watch = "City.UtilityShortages", Tooltip = "Road networks short of a utility" )
        optional<int32> findUtilityShortageCount() const { return _city.transform( &CitySimulation::getUtilityShortageCount ); }
        FUNCTION( Watch = "City.ResidentialDemand", Tooltip = "Demand for residential zones" )
        optional<int32> findResidentialDemand() const { return findZoneDemand( CityZoneDemand::Residential ); }
        FUNCTION( Watch = "City.CommercialDemand", Tooltip = "Demand for commercial zones" )
        optional<int32> findCommercialDemand() const { return findZoneDemand( CityZoneDemand::Commercial ); }
        FUNCTION( Watch = "City.IndustrialDemand", Tooltip = "Demand for industrial zones" )
        optional<int32>   findIndustrialDemand() const { return findZoneDemand( CityZoneDemand::Industrial ); }
        const DevCounter& getBuildCount() const { return _buildCount; }       ///< 명령으로 깔거나 지은 수(성공만 — 감시 값만 읽는 개발 전용 칸)
        const DevCounter& getDemolishCount() const { return _demolishCount; } ///< 명령으로 허문 수(개발 전용 칸)

    protected:
        /** @brief 씬이 적은 도시 카탈로그를 받습니다. 비었거나 읽지 못하면 오류를 남기고 false 입니다(판을 열지 않는다). */
        [[nodiscard]] bool loadGameCatalog();
        /** @brief 만든 도시 @p city 를 이 판의 도시로 들이고 알림 소비자 표를 얻고 센 수 · 알림을 비웁니다. `startGame` 의 끝에 부른다. */
        [[nodiscard]] bool beginCity( CitySimulation&& city );
        /** @brief 이번 걸음의 도시 알림을 꺼냅니다. 걸음마다(시간이 멈춘 프레임도) 한 번 부른다 — 부르지 않으면 지난 알림이 남는다. */
        void collectStepEvents();
        /** @brief 도시가 열렸는지입니다(복원 · 저장은 열린 판만 한다). */
        bool                    hasCity() const { return _city.has_value(); }
        CitySimulation&         getMutableCity() { return requireCity(); }
        const GameSpeedControl& getSpeed() const { return _speed; }
        GameSpeedControl&       getMutableSpeed() { return _speed; }
        /** @brief 새 판의 시작 돈입니다(카탈로그 규칙의 통화). */
        int32 getStartingMoney() const { return _startingMoney; }
        // 도시 배치(건물 · 도로)의 판은 베이스의 판 번호다(`getViewRevision` — 놓거나 허물거나 복원할 때마다 오른다). 뷰는 그 값이 바뀐 때만 맞춘다.
        /** @brief 이번 걸음의 도시 알림입니다(달 끝 · 집 진화 · 범람). 디렉터가 한 번 꺼내 두고 파생의 규칙이 같은 목록을 읽는다. 알림의 소리는 디렉터가 낸다. */
        const vector<CityEvent>& getStepEvents() const { return _listStepEvent; }
        /**
         * @brief 시계 알림 @p listClockEvent 의 날 넘김마다 @p city 의 달을 결산합니다. 그 날 넘김 뒤, 다음 날 넘김 전에 해 넘김이 있으면 새 해 결산(범람)입니다.
         * @details 시계는 날 넘김을 해 넘김보다 먼저 알린다. 두 디렉터(공유 시계 · 자기 달력)가 이 함수로 결산해야 한쪽만 해 넘김을 놓치는 일이 없다.
         */
        static void settleMonths( CitySimulation& city, const vector<WorldClockEvent>& listClockEvent );

    private:
        friend struct CityBuilderGameModeComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 열린 도시입니다. 열기 전이면 계약 위반으로 멈춥니다. */
        const CitySimulation& requireCity() const { return _city.value( SW_FUNCTION_SIGNATURE ); }
        CitySimulation&       requireCity() { return _city.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 카탈로그 행 @p index 의 재난을 일으키고 배치가 바뀌었음을 알립니다. */
        [[nodiscard]] bool strikeDisaster( int32 index );
        /** @brief 종류 @p demand 의 첫 구역의 수요입니다. 구역이 없으면 비어 있습니다. */
        optional<int32> findZoneDemand( CityZoneDemand demand ) const;

    private:
        PROPERTY( Category = "Data", DisplayName = "City Data", Tooltip = "City catalog XML" )
        AssetRef<CityCatalog> _cityDataPath;
        PROPERTY( Category = "Economy", DisplayName = "Starting Money", Tooltip = "City money a fresh game starts with (the currency of the city catalog)", Min = 0 )
        int32 _startingMoney{ 0 };

        PROPERTY( Category = "Time", DisplayName = "Speed Range", Tooltip = "Slowest and fastest time scale and the factor of one step; required" )
        GameSpeedRange _speedRange{};
        PROPERTY( Category = "Sound", DisplayName = "Evolved Sound", Tooltip = "Sound event when a house evolves (once a step; empty is silent)" )
        hashed_string _evolvedSound{};

        BoundAssetRef<CityCatalog> _pCatalog;
        PROPERTY( CustomSave )
        optional<CitySimulation> _city;           ///< 열린 판에만 있다. 파생의 상태 본문(`serializeGameState`)이 싣는다
        ConsumerToken            _cityEventToken; ///< 도시 이벤트를 꺼내는 표(이 디렉터 하나만 꺼낸다)
        PROPERTY( NoSave )
        vector<CityEvent> _listStepEvent; ///< `getStepEvents`
        PROPERTY( RuntimeState )
        GameSpeedControl _speed{};       ///< 배속 · 일시정지(디렉터가 쥐고 도시 · 달력이 받는다). 읽은 배속의 범위는 그 형식의 읽기 검사가 본다. City 는 틱마다 빨리 감기 입력으로 다시 쓴다
        DevCounter       _buildCount;    ///< 감시 값 `City.BuildCount` — 저장하지 않는 이번 판 수
        DevCounter       _demolishCount; ///< 감시 값 `City.DemolishCount` — 저장하지 않는 이번 판 수
    };
} // namespace sw
