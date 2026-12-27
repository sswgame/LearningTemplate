/**
 * @file RestaurantGameModeComponent.h
 * @brief 식당 경영 키트(`Game_Restaurant`)의 디렉터 — 정한 날 수 동안 장을 보고 문을 열어 목표 이익을 남기는 한 판을 진행합니다. 키트의 식당(`RestaurantSimulation`)을 씬 데이터로 열고 명령으로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈
 *          (`Game_Client_Restaurant` 의 `RestaurantCounterComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          하루는 준비(장보기 · 가격) → 영업(`_minutesPerSecond` 로 흐르는 시간, 손님이 다 나가면 닫는다) → 결산이다. 지갑 · 창고는 이 판의 것이다(디렉터 계약 ③).
 *          마지막 날의 결산 뒤 이익 합이 목표 이상이면 승리, 아니면 패배이고 `_resultHold` 뒤 미니게임을 끝내며 번 이익을 결과 값으로 낸다.
 *          장르 완결 루프 시나리오: `dev/game/automation/restaurant_sim/restaurant_sim_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/RestaurantCatalog.h"
#include "Game/Framework/Kits/Genre/Simulation/Restaurant/RestaurantSimulation.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 식당 판의 진행 단계입니다(감시 값 `Restaurant.Phase` 의 수). 마지막 날을 닫으면 목표 이익에 닿았는지가 베이스의 결과(`getMatchResult`)다. */
    ENUM()
    enum class RestaurantPhase : uint8
    {
        Prepare = 0, ///< 장을 보고 가격을 정한다
        Open,        ///< 영업 중이다
        Closed,      ///< 하루 결산을 보인다
    };

    /**
     * @class RestaurantGameModeComponent
     * @brief 준비 → 영업 → 결산을 정한 날 수만큼 명령과 시간으로 진행하고 이익 합으로 승패를 정합니다.
     */
    REFLECT( Category = "Restaurant", DisplayName = "Restaurant Game Mode", Tooltip = "Runs a few Restaurant business days: shopping and prices from commands, the open hours by time, the profit target at the end" )
    class SW_KIT_API RestaurantGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit RestaurantGameModeComponent( GameObject& owner );
        ~RestaurantGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 씬의 재료 @p ingredientIndex 를 `_buyCount` 개 삽니다. 준비 · 영업 중이 아니거나 없는 재료이거나 돈 · 자리가 모자라면 false 입니다. */
        [[nodiscard]] bool submitBuy( int32 ingredientIndex );
        /** @brief 카탈로그의 @p dishIndex 번째 요리 가격을 @p steps × `_priceStep` 만큼 바꿉니다(1 아래로 내려가지 않는다). 준비 중이 아니거나 없는 요리이면 false 입니다. */
        [[nodiscard]] bool submitPriceChange( int32 dishIndex, int32 steps );
        /** @brief 카탈로그의 @p dishIndex 번째 요리를 만드는 조리 스테이션을 하나 더 들입니다(`_stationPrice`). 준비 중이 아니거나 스테이션이 없는 요리이거나 돈이 모자라면 false 입니다. */
        [[nodiscard]] bool submitAddStation( int32 dishIndex );
        /** @brief 문을 엽니다. 준비 중이 아니면 false 입니다. */
        [[nodiscard]] bool submitOpen();
        /** @brief 카탈로그의 @p dishIndex 번째 요리를 메뉴에서 빼거나 다시 올립니다. 준비 중이 아니거나 없는 요리이면 false 입니다. */
        [[nodiscard]] bool submitToggleDish( int32 dishIndex );
        /** @brief 요리사를 하나 더 고용합니다(일당 `_dailyWage`, 결산에 나간다). 준비 중이 아니면 false 입니다. */
        [[nodiscard]] bool submitHire();
        /** @brief 가장 나중에 고용한 직원을 내보냅니다. 준비 중이 아니거나 그 역할의 마지막 직원이면 false 입니다. */
        [[nodiscard]] bool submitFire();
        /** @brief 손님 성향(카탈로그의 @p typeIndex 번째)의 예약 손님을 바로 들입니다. 영업 중이 아니거나 없는 성향이면 false 입니다. */
        [[nodiscard]] bool submitReserve( int32 typeIndex );
        /** @brief 보급에서 재료 @p ingredientIndex 를 `_supplyCount` 개 받습니다(하루 한 번, 준비 중). 이미 받았거나 없는 재료이거나 창고가 모자라면 false 입니다. */
        [[nodiscard]] bool submitSupply( int32 ingredientIndex );
        /** @brief 결산을 덮고 다음 날 준비로 넘어갑니다(재료가 하루 늙는다). 결산 중이 아니면 false 입니다. */
        [[nodiscard]] bool submitNextDay();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 카탈로그입니다. 열기 전이면 nullptr 입니다. */
        const RestaurantCatalog* findCatalog() const { return _pCatalog.get(); }
        /** @brief 열린 판의 식당입니다. 판이 열리기 전에 부르면 계약 위반으로 멈춘다. */
        const RestaurantSimulation& getSimulation() const { return requireSimulation(); }
        /** @brief 열린 판의 창고입니다. 판이 열리기 전에 부르면 계약 위반으로 멈춘다. */
        const Inventory&                   requirePantry() const { return _pantry.value( SW_FUNCTION_SIGNATURE ); }
        const RestaurantRules&             getSettings() const { return _settings; }
        const vector<CatalogKey<ItemDef>>& getIngredients() const { return _listIngredient; }
        FUNCTION( Watch = "Restaurant.Phase", Tooltip = "RestaurantPhase name of the restaurant" )
        RestaurantPhase getPhase() const { return _phase; }
        /** @brief 오늘이 몇째 날인지입니다(1 부터). */
        int32 getDay() const { return _day; }
        int32 getDayCount() const { return _dayCount; }
        FUNCTION( Watch = "Restaurant.Gold", Tooltip = "Gold of the restaurant" )
        int32 getGold() const;
        /** @brief 오늘 계산한 손님 수입니다. */
        FUNCTION( Watch = "Restaurant.Served", Tooltip = "Customers who paid today" )
        optional<int32> findServed() const
        {
            return _simulation.transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._served; } );
        }
        /** @brief 오늘 온 손님 수입니다(예약 손님 포함). */
        FUNCTION( Watch = "Restaurant.ArrivalCount", Tooltip = "Customers who came today" )
        optional<int32> findArrivalCount() const
        {
            return _simulation.transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._arrivals; } );
        }
        /** @brief 오늘 기다리다 떠난 손님 수입니다. */
        FUNCTION( Watch = "Restaurant.WalkoutCount", Tooltip = "Customers who ran out of patience today" )
        optional<int32> findWalkoutCount() const
        {
            return _simulation.transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._walkouts; } );
        }
        /** @brief 오늘 살 만한 요리가 없어 그냥 나간 손님 수입니다. */
        FUNCTION( Watch = "Restaurant.NoChoiceCount", Tooltip = "Customers who found nothing to order today" )
        optional<int32> findNoChoiceCount() const
        {
            return _simulation.transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._noChoice; } );
        }
        /** @brief 지난 결산까지의 이익 합입니다. */
        FUNCTION( Watch = "Restaurant.TotalProfit", Tooltip = "Profit of the closed days" )
        int32 getTotalProfit() const { return static_cast<int32>( _totalProfit ); }
        int32 getTargetProfit() const { return _targetProfit; }
        /** @brief 손님 평판(공유 평판의 세력 `_settings._reputationFaction`)입니다. */
        FUNCTION( Watch = "Restaurant.Reputation", Tooltip = "Reputation among the guests" )
        optional<int32> findReputation() const { return _simulation.transform( &RestaurantSimulation::getReputation ); }
        /** @brief 요리사 가운데 가장 높은 레벨입니다. */
        FUNCTION( Watch = "Restaurant.BestCookLevel", Tooltip = "Highest level among the cooks" )
        optional<int32> findBestCookLevel() const { return _simulation.transform( &RestaurantSimulation::findBestCookLevel ); }
        /** @brief 첫 요리의 조리 스테이션 수입니다(감시 값). 판이 열리기 전이면 0 입니다. */
        FUNCTION( Watch = "Restaurant.Stations", Tooltip = "Cooking stations for the first dish" )
        int32 getFirstStationCount() const;
        /** @brief 카탈로그의 첫 요리 가격입니다(감시 값). 판이 열리기 전이면 0 입니다. */
        FUNCTION( Watch = "Restaurant.MenuPrice", Tooltip = "Menu price of the first dish" )
        int32 getFirstMenuPrice() const;
        /** @brief 첫 요리가 메뉴에 올라 있으면 1 입니다(감시 값). 판이 열리기 전이면 0 입니다. */
        FUNCTION( Watch = "Restaurant.FirstDishOnMenu", Tooltip = "1 while the first dish is on the menu" )
        int32 getFirstDishOnMenu() const;
        /** @brief 일하는 직원 수입니다(감시 값). */
        FUNCTION( Watch = "Restaurant.StaffCount", Tooltip = "Hired staff of every role" )
        optional<int32> findStaffCount() const;
        /** @brief 첫 재료의 오늘 사는 단가입니다(감시 값). 판이 열리기 전이거나 가게가 팔지 않으면 값이 없습니다. */
        FUNCTION( Watch = "Restaurant.BuyPrice", Tooltip = "Today's unit price of the first ingredient at the shop" )
        optional<int32> findFirstBuyPrice() const;
        /** @brief 첫 재료의 가장 이른 유통 기한(남은 날)입니다(감시 값). 창고에 상하는 배치가 없으면 값이 없습니다. */
        FUNCTION( Watch = "Restaurant.EarliestExpiry", Tooltip = "Days left of the earliest expiring batch of the first ingredient" )
        optional<int32> findFirstEarliestExpiry() const;
        /** @brief 남긴 이익 합을 돈으로 냅니다. */
        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 이 판의 카탈로그 · 지갑 · 평판 · 시계 · 창고를 빌리고 @p currency 로 사고파는 새 식당을 짓습니다(직원은 고용하지 않는다). */
        [[nodiscard]] RestaurantSimulation        makeSimulation( const hashed_string& currency );
        [[nodiscard]] RestaurantSimulation&       requireSimulation() { return _simulation.value( SW_FUNCTION_SIGNATURE ); }
        [[nodiscard]] const RestaurantSimulation& requireSimulation() const { return _simulation.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 카탈로그의 @p dishIndex 번째 요리를 만드는 스테이션입니다. 없는 요리이거나 아무 데서나 만드는 요리면 비어 있습니다. */
        hashed_string findDishStation( int32 dishIndex ) const;
        /** @brief 영업 시간이 지났고 남은 손님이 없으면 true 입니다. */
        bool isDayOver() const;
        /** @brief 문을 닫고 결산합니다. 마지막 날이면 승패를 정합니다. */
        void closeDay();
        /** @brief 쌓인 식당 알림을 로그로 냅니다. */
        void reportEvents();

    private:
        PROPERTY( Category = "Market", DisplayName = "Shops", Tooltip = "Shop catalog the ingredients are bought from (required)" )
        AssetRef<ShopCatalog> _shops;
        PROPERTY( Category = "Market", DisplayName = "Shop", Tooltip = "Shop id in the shop catalog" )
        hashed_string _shop{};
        PROPERTY( Category = "Market", DisplayName = "Ingredients", Tooltip = "Item ids the player can buy, in the order they are chosen" )
        vector<CatalogKey<ItemDef>> _listIngredient{};
        PROPERTY( Category = "Market", DisplayName = "Buy Count", Tooltip = "Items bought per purchase", Min = 1 )
        int32 _buyCount{ 5 };
        PROPERTY( Category = "Market", DisplayName = "Pantry Slots", Min = 1 )
        int32 _pantrySlotCount{ 40 };
        PROPERTY( Category = "Market", DisplayName = "Start Gold", Min = 0 )
        int32 _startGold{ 200 };
        PROPERTY( Category = "Kitchen", DisplayName = "Stations", Tooltip = "Cooking stations of the kitchen, one entry per station (list a kind twice for two)" )
        vector<hashed_string> _listStation{};
        PROPERTY( Category = "Kitchen", DisplayName = "Station Price", Tooltip = "Gold for one more station of a kind", Min = 0 )
        int32 _stationPrice{ 0 };
        PROPERTY( Category = "Business", DisplayName = "Reputation", Tooltip = "Faction catalog of the guests' reputation; empty = reputation without tiers" )
        AssetRef<ReputationCatalog> _reputationCatalog;
        PROPERTY( Category = "Staff", DisplayName = "Cooks", Min = 1 )
        int32 _cookCount{ 1 };
        PROPERTY( Category = "Staff", DisplayName = "Servers", Min = 1 )
        int32 _serverCount{ 1 };
        PROPERTY( Category = "Staff", DisplayName = "Daily Wage", Min = 0 )
        int32 _dailyWage{ 15 };
        PROPERTY( Category = "Market", DisplayName = "Supply Count", Tooltip = "Free items of one ingredient the supply gives per day", Min = 1 )
        int32 _supplyCount{ 3 };
        PROPERTY( Category = "Business", DisplayName = "Settings" )
        RestaurantRules _settings{};
        PROPERTY( Category = "Business", DisplayName = "Weather", Tooltip = "Weather id (catalog) of every day; empty = plain" )
        hashed_string _weather{};
        PROPERTY( Category = "Business", DisplayName = "Price Step", Min = 1 )
        int32 _priceStep{ 5 };
        PROPERTY( Category = "Business", DisplayName = "Minutes Per Second", Tooltip = "Game minutes that pass per second while open", Min = 0.1 )
        float32 _minutesPerSecond{ 10.0f };
        PROPERTY( Category = "Business", DisplayName = "Days", Min = 1 )
        int32 _dayCount{ 2 };
        PROPERTY( Category = "Business", DisplayName = "Target Profit", Min = 0 )
        int32 _targetProfit{ 100 };
        PROPERTY( Required, Category = "Sound", DisplayName = "RestaurantEventType Sounds", Tooltip = "Sound event per RestaurantEventType; an empty value is silent (every key must be written)" )
        EnumArray<RestaurantEventType, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Buy Sound" )
        hashed_string _buySound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Station Sound" )
        hashed_string _stationSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Open Sound" )
        hashed_string _openSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Close Sound" )
        hashed_string _closeSound;

        BoundAssetRef<RestaurantCatalog> _pCatalog;
        BoundAssetRef<RecipeCatalog>     _pRecipes;
        BoundAssetRef<ShopCatalog>       _pShops;
        BoundAssetRef<ItemCatalog>       _pItemCatalog;
        PROPERTY( RuntimeState )
        WorldClock                       _clock{};            ///< 이 판의 날(식당이 빌린다 — 시세의 시드). 하루를 덮을 때 다음 날로 넘긴다
        BoundAssetRef<ReputationCatalog> _pReputationCatalog; ///< 단계를 적지 않은 판이면 비었다
        PROPERTY( CustomState )
        optional<ReputationState> _reputation; ///< 손님 평판(식당이 빌린다). `startGame` 이 채운다 — 식당(`_simulation`)이 있으면 차 있다
        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 이 판의 돈(식당이 빌린다) — 결과 값으로만 바탕 판에 나간다
        PROPERTY( CustomState )
        optional<Inventory> _pantry; ///< 이 판의 창고(식당이 빌린다). 판을 열 때 만든다
        PROPERTY( CustomState )
        optional<RestaurantSimulation> _simulation; ///< 판을 열 때 짓는다
        PROPERTY( Transient )
        vector<RestaurantEvent> _listEvent;
        PROPERTY( RuntimeState )
        int64 _totalProfit{ 0 };
        PROPERTY( RuntimeState, Min = 1, Watch = "Restaurant.Day", Tooltip = "Business day (1 = first)" )
        int32 _day{ 1 };
        PROPERTY( RuntimeState )
        RestaurantPhase _phase{ RestaurantPhase::Prepare };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _supplyDay{ 0 }; ///< 보급에서 마지막으로 받은 날(0 은 아직 없다 — 날은 1 부터)
    };
} // namespace sw
