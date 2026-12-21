/**
 * @file RestaurantSimulation.h
 * @brief 식당의 하루를 진행합니다. 손님 도착(시간대, 평판, 날씨, 가격), 자리, 주문, 조리 대기열(요리사와 스테이션 수만큼 병렬), 서빙, 계산, 팁, 인내 초과 이탈,
 *        직원(고용, 급여, 숙련), 시장 시세, 재료 신선도, 별점 이동 평균, 일 결산을 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/deque.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/RestaurantSim/IngredientStock.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Progression/LevelProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DishDef;

    class Archive;
    class Inventory;
    class ItemCatalog;
    class ReputationState;
    class RestaurantCatalog;
    class Wallet;
    class WorldClock;

    /** @brief 식당 규칙의 수치입니다. 시간 단위는 게임 분입니다. 디렉터가 씬 데이터로 정합니다(`RestaurantGameModeComponent::_settings`). */
    REFLECT()
    struct RestaurantRules
    {
        REFLECT_BODY();

        PROPERTY( DefaultName )
        hashed_string _reputationFaction{ "restaurant.guests" }; ///< 빌린 평판의 세력 id 이다(키트 접두어를 붙인 `<키트>.<이름>` 형식)
        PROPERTY( Min = 0.0 )
        float32 _serveMinutes{ 2.0f }; ///< 서버가 요리 하나를 나르는 시간(분)
        PROPERTY( Min = 0.0 )
        float32 _checkoutMinutes{ 1.0f }; ///< 계산 하나에 걸리는 시간(분)
        PROPERTY( Min = 0.0 )
        float32 _priceElasticity{ 1.0f }; ///< 가격 / 기본 가격이 1 오를 때 줄어드는 수요 비율
        PROPERTY( Min = 0.0 )
        float32 _preferredWeight{ 3.0f }; ///< 좋아하는 분류의 요리를 고르는 배율이다(0 이면 그 분류는 시키지 않는다)
        PROPERTY()
        float32 _reputationArrivalScale{ 0.001f }; ///< 평판 1 당 손님 배율 증가량
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _minCookTimeScale{ 0.3f }; ///< 숙련도가 올라도 조리 시간이 레시피 시간의 이 비율 아래로는 줄지 않는다
        PROPERTY( Min = 0.0 )
        float32 _cookSpeedPerLevel{ 0.1f }; ///< 요리사 레벨 1 당 조리 시간 감소 비율이다(최소 30 %)
        PROPERTY( Min = 0.0 )
        float32 _marketVolatility{ 0.2f }; ///< 날마다 시장의 사는 값이 이만큼씩 위아래로 흔들린다
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _qualityWeight{ 0.6f }; ///< 만족도 = 품질 비율 x 이 값 + (1 - 기다림 비율) x (1 - 이 값)
        PROPERTY( Min = 0 )
        int32 _reputationPerServe{ 10 }; ///< 만족도가 1 이면 이 값만큼 오르고, 0 이면 이 값만큼 내린다
        PROPERTY( Min = 0 )
        int32 _walkoutPenalty{ 15 }; ///< 기다리다 떠나면 평판에서 이만큼 뺀다
        PROPERTY( Min = 1 )
        int32 _seatCount{ 4 };
        PROPERTY( Min = 0 )
        int64 _cookXP{ 10 };
        PROPERTY( Min = 0 )
        int64 _serveXP{ 5 };
        PROPERTY( Min = 0 )
        int64 _checkoutXP{ 5 };
        PROPERTY( Min = 1 )
        uint32 _randomSeed{ 5150u }; ///< 손님 성향, 요리 고르기, 시세에 쓰는 난수 시드
    };
} // namespace sw

namespace sw
{
    /** @brief 직원의 역할입니다. */
    ENUM()
    enum class StaffRole : uint8
    {
        Cook = 0,
        Server,
        Cashier ///< 없으면 쉬는 서버가 계산한다
    };

    /** @brief 직원 하나입니다. */
    REFLECT()
    struct StaffMember
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _name{};
        PROPERTY()
        LevelProgress _level{};
        PROPERTY( Min = 0 )
        float32 _busyMinutes{ 0.0f }; ///< 지금 일이 끝나기까지 남은 시간(분)
        PROPERTY( Min = 0 )
        int64 _dailyWage{ 0 };
        PROPERTY()
        uint32 _taskCustomer{ 0 }; ///< 맡은 손님 id 이다(`RestaurantCustomer::kNoCustomer` 면 쉬는 중)
        PROPERTY()
        StaffRole _role{ StaffRole::Cook };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bHired{ SW_TRUE };
    };
} // namespace sw

namespace sw
{
    /** @brief 손님의 상태입니다. */
    ENUM()
    enum class CustomerState : uint8
    {
        Queued = 0,  ///< 문 앞에서 자리를 기다린다(인내가 줄어든다)
        WaitingFood, ///< 주문했다(인내가 줄어든다)
        Eating,
        WaitingCheckout,
        Paid,
        Left ///< 기다리다 떠났거나 고를 요리가 없었다
    };

    /** @brief 손님 하나입니다. */
    REFLECT()
    struct RestaurantCustomer
    {
        REFLECT_BODY();

        static constexpr uint32 kNoCustomer = 0; ///< 손님 id 없음. id 는 1 부터 나간다

        PROPERTY()
        hashed_string _typeID{};
        PROPERTY()
        hashed_string _dishID{};
        PROPERTY( Min = 0 )
        float32 _waited{ 0.0f }; ///< 자리나 요리를 기다린 시간(분)
        PROPERTY( Min = 0 )
        float32 _patience{ 30.0f };
        PROPERTY()
        float32 _eatRemaining{ 0.0f };
        PROPERTY( Min = 0 )
        int64 _price{ 0 }; ///< 주문할 때의 메뉴 가격
        PROPERTY( Min = 1 )
        uint32 _id{ kNoCustomer };
        PROPERTY( Min = -1 )
        int32 _seat{ constant::invalid_index::kInt32 }; ///< 자리 수 상한은 설정이라 시뮬레이션 본문이 본다
        PROPERTY( Min = 0 )
        int32 _quality{ 0 }; ///< 받은 요리의 품질이다(0 이면 아직 받지 못함)
        PROPERTY()
        CustomerState _state{ CustomerState::Queued };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bServing{ SW_FALSE }; ///< 서버가 나르는 중이다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCheckingOut{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 주방 주문 하나입니다. */
    REFLECT()
    struct KitchenOrder
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _dishID{};
        PROPERTY()
        hashed_string _station{}; ///< 레시피의 조리 스테이션이다(비어 있으면 아무 데서나 한다)
        PROPERTY()
        float32 _remaining{ 0.0f };
        PROPERTY( Min = 1 )
        uint32 _customerID{ RestaurantCustomer::kNoCustomer };
        PROPERTY( Min = -1 )
        int32 _cook{ constant::invalid_index::kInt32 }; ///< 맡은 요리사이다(-1 이면 기다리는 중)
        PROPERTY( Min = 0 )
        int32 _quality{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReady{ SW_FALSE };

        /** @brief 요리사가 맡아 아직 다 되지 않은 주문인지입니다. */
        bool isCooking() const { return _cook >= 0 && _bReady == SW_FALSE; }
    };
} // namespace sw

namespace sw
{
    /** @brief 메뉴의 한 줄입니다. 가격은 바꿀 수 있습니다. */
    struct MenuEntry
    {
        hashed_string _dishID{};
        int64         _price{ 0 };
        uint8         _bOnMenu{ SW_TRUE };
    };
} // namespace sw

namespace sw
{
    /** @brief 하루 결산입니다. 이익 = 매출 + 팁 - 재료비 - 급여 - 버린 재료입니다. */
    REFLECT()
    struct RestaurantDaySummary
    {
        REFLECT_BODY();

        PROPERTY()
        int64 _revenue{ 0 };
        PROPERTY()
        int64 _tips{ 0 };
        PROPERTY()
        int64 _ingredientCost{ 0 }; ///< 오늘 쓴 재료의 원가
        PROPERTY()
        int64 _wages{ 0 };
        PROPERTY()
        int64 _spoilageCost{ 0 }; ///< 오늘 아침(지난 `advanceDay`)에 버린 재료
        PROPERTY()
        int64 _profit{ 0 };
        PROPERTY()
        float32 _rating{ 0.0f }; ///< 닫을 때의 별점
        PROPERTY()
        int32 _arrivals{ 0 };
        PROPERTY()
        int32 _served{ 0 };
        PROPERTY()
        int32 _walkouts{ 0 }; ///< 기다리다 떠난 손님 수이다(평판이 줄어든다)
        PROPERTY()
        int32 _noChoice{ 0 }; ///< 살 만한 요리가 없어 그냥 나간 손님 수
        PROPERTY()
        int32 _unservedAtClose{ 0 }; ///< 닫을 때 아직 기다리던 손님 수이다(평판은 그대로이다)
    };
} // namespace sw

namespace sw
{
    /** @brief `RestaurantEvent` 의 종류입니다(`RestaurantEvent::Kind`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class RestaurantEventKind : uint8
    {
        CustomerArrived = 0, ///< `_id` 는 성향이다
        OrderPlaced,         ///< `_id` 는 요리이다
        DishCooked,          ///< `_id` 는 요리, `_value` 는 품질이다
        CustomerPaid,        ///< `_id` 는 요리, `_value` 는 낸 돈이다(팁 포함)
        CustomerLeft,        ///< `_id` 는 성향이다
        StaffLevelUp,        ///< `_id` 는 직원 이름, `_value` 는 새 레벨이다
        IngredientSpoiled,   ///< `_id` 는 재료, `_value` 는 개수이다
        Count
    };

    /** @brief 식당에서 일어난 일을 알리는 이벤트입니다. */
    struct RestaurantEvent
    {
        using Kind = RestaurantEventKind; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `RestaurantEventKind` 이다
        hashed_string    _id{};
        int64            _value{ 0 };
        optional<uint32> _customerID{}; ///< 손님과 상관없는 일(재료 상함 · 직원 레벨 업)은 없음
        Kind             _kind{ Kind::CustomerArrived };
    };
} // namespace sw

namespace sw
{
    /**
     * @class RestaurantSimulation
     * @brief 셰프 RPG 류의 식당 경영을 구현합니다. 시드와 고정 1분 걸음을 쓰므로 결과가 결정적입니다.
     * @details 1분마다 아래 순서로 처리한다.
     *          1. 일이 끝난 직원을 풀어 준다(조리 완료는 나를 요리, 서빙 완료는 먹기 시작, 계산 완료는 돈, 팁, 만족도, 평판 반영).
     *          2. 기다리는 손님(문 앞과 요리)의 인내를 줄이고, 다 쓰면 떠난다(주문은 취소하고 평판은 `_walkoutPenalty` 만큼 내린다).
     *          3. 영업 중이면 손님이 온다. 시간당 수 x (1 + 평판 x `_reputationArrivalScale`) x 날씨 배율 x 가격 수요 배율을 쌓아 1 이 찰 때마다 한 명이 온다.
     *          4. 빈자리에 앉히고 주문을 받는다. 지불 의사 안의 요리 중에서 (좋아하는 분류 x `_preferredWeight`) x 가격 수요로 고르고, 재료는 이때 꺼낸다. 가중치가 0 인 요리는 후보가 아니며, 모두 0 이면 시키지 않고 나간다(`_noChoice`).
     *          5. 주방: 기다리는 주문을 들어온 순서로 처리하며, 쉬는 요리사와 그 스테이션의 빈 자리가 있으면 시작한다(요리사와 스테이션 수만큼 병렬이다).
     *          6. 다 된 요리는 쉬는 서버가, 다 먹은 손님은 쉬는 계산원(없으면 서버)이 맡는다.
     *          팁 = 가격 x 성향 팁 비율 x 품질 비율 x (1 - 기다림 비율)이고, 별점 = 1 + 4 x 최근 N 손님 만족도 평균이다(떠난 손님은 0).
     *          카탈로그는 빌려 쓰므로 시뮬레이션보다 오래 살아야 한다.
     */
    REFLECT( Abstract )
    class SW_KIT_API RestaurantSimulation
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kStepMinutes = 1.0f;

        /**
         * @brief 새 식당을 짓습니다. 돈은 빌린 지갑을, 평판은 빌린 평판(세력 `_reputationFaction`)을 씁니다. 날은 빌린 시계를 따르며(디렉터가 날이 넘어갈 때 `advanceDay` 를 호출합니다), 재료는 빌린 창고(@p pantry)에 보관합니다. 빌린 것은 모두 식당보다 오래 살아야 합니다. 직원이 자라는지는 카탈로그의 `<ExperienceCurve>` 가 정합니다. 여러 장르가 섞인 게임이 플레이어 가방을 넘기면 "밭에서 식탁까지" 가 그대로 이어집니다.
         */
        RestaurantSimulation( const RestaurantCatalog& catalog, const RecipeCatalog& recipeCatalog, const ItemCatalog& itemCatalog, const ShopCatalog& shopCatalog, Wallet& wallet,
                              ReputationState& reputation, const WorldClock& clock, Inventory& pantry, const RestaurantRules& settings );
        /** @brief 조리 스테이션 수를 정합니다(예: "Stove" 2개, "Oven" 1개). */
        void setStationCount( const hashed_string& station, int32 count );
        /** @brief 직원을 고용하고 직원 index 를 반환합니다. */
        int32 hireStaff( const hashed_string& name, StaffRole role, int64 dailyWage, int32 level = 1 );
        /** @brief 직원을 내보냅니다(맡은 일이 있으면 그 일은 다시 기다립니다). 없는 직원이면 false 를 반환합니다. */
        bool fireStaff( int32 staffIndex );
        /** @brief 메뉴 가격을 바꿉니다. 메뉴에 없는 요리이면 false 를 반환합니다. */
        bool setMenuPrice( const hashed_string& dishID, int64 price );
        bool setDishOnMenu( const hashed_string& dishID, bool bOnMenu );

        /** @brief 시장에서 재료를 사서 신선도 배치로 넣습니다(단가는 그날의 시세입니다). */
        ShopResult buyIngredient( const hashed_string& shopID, const hashed_string& itemID, int32 count );
        /** @brief 재료를 그냥 넣습니다(텃밭, 선물, 테스트용). */
        int32 addIngredient( const hashed_string& itemID, int32 count, int64 unitCost );

        /** @brief 문을 엽니다. 그날의 날씨와 집계를 새로 정합니다. */
        void openDay( const hashed_string& weatherID );
        /**
         * @brief 게임 시간 @p frameTime 에 @p minutesPerSecond(게임 초당 가게 분)를 곱한 만큼 진행합니다. 닫는 시각이 지나도 안에 있는 손님은 계속 받습니다.
         * @details 걸음 상한은 곱하기 전의 프레임 시간에 건다(`FixedStepTimer::consumeScaled`).
         */
        void update( GameSeconds frameTime, float32 minutesPerSecond );
        /** @brief 손님 하나를 바로 들입니다(예약과 테스트용). 손님 id 를 반환하고, 모르는 성향이면 -1 입니다. */
        optional<uint32> admitCustomer( const hashed_string& typeID );
        /** @brief 닫습니다. 남은 손님을 정리하고 급여를 낸 뒤 결산을 @p outSummary 에 적습니다. */
        void closeDay( RestaurantDaySummary& outSummary );
        /** @brief 밤을 넘깁니다. 재료가 하루 늙어 상한 것은 버리고(다음 결산에 반영됩니다), 시세와 평판이 바뀝니다. */
        void advanceDay();
        void pollEvents( vector<RestaurantEvent>& outListEvent );

        /**
         * @brief 직원(레벨 포함), 손님, 주문, 메뉴, 스테이션, 만족도, 재료 배치, 조리(`Crafter`), 시세(`ShopManager`), 오늘 결산, 걸음, 난수, 날씨 id, 분,
         *        도착 누적, 미룬 폐기비, 다음 손님 번호, 영업 중 여부를 씁니다. 카탈로그, 설정, 빌린 지갑, 시계, 평판, 주방 창고는 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 같은 카탈로그와 설정으로 지은 식당에 호출해야 합니다. 데이터가 깨졌거나, 메뉴 수가 다르거나, 음수 · 범위 밖 값, 없는 손님 · 요리 · 직원, 겹친 줄이나 자리가 있으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 지금 주문할 수 있는 요리인지 반환합니다(메뉴, 레시피, 스테이션, 레벨, 재료를 확인합니다). */
        bool  canServe( const hashed_string& dishID ) const;
        int64 getMenuPrice( const hashed_string& dishID ) const;
        /** @brief 요리가 메뉴에 올라 있는지 반환합니다(메뉴에 없는 요리 id 이면 false). */
        bool isDishOnMenu( const hashed_string& dishID ) const;
        /** @brief 일하는(내보내지 않은) 직원 가운데 @p role 인 수를 반환합니다. */
        int32 countHiredStaff( StaffRole role ) const;
        /** @brief 지금 가격이 손님 도착에 주는 배율을 반환합니다(메뉴 평균 가격의 비율로 계산합니다). */
        float32 computePriceDemandScale() const;
        /** @brief 지금의 손님 도착률(시간당)을 반환합니다. */
        float32 computeArrivalRate() const;
        /** @brief 최근 N 손님의 별점(1..5)을 반환합니다. 아직 손님이 없으면 0 입니다. */
        float32 computeRating() const;
        int32   getReputation() const;
        /** @brief 조리 중인 주문 수를 반환합니다. */
        int32 countCooking() const;
        /** @brief 지금 시각(시)입니다. 여는 시각에 지난 분을 시로 더합니다. */
        int32 getCurrentHour() const;
        /** @brief 영업 시간(닫는 시각 - 여는 시각)이 다 지났는지입니다. 그 뒤로는 손님을 받지 않습니다. */
        bool  isPastClosing() const;
        int32 countOccupiedSeats() const;
        /** @brief 조리 스테이션 @p station 의 수입니다(두지 않은 종류면 0). */
        int32 countStations( const hashed_string& station ) const;
        /** @brief 요리사 가운데 가장 높은 레벨입니다(요리사가 없으면 0). */
        int32                             findBestCookLevel() const;
        const vector<StaffMember>&        getStaff() const { return _listStaff; }
        const vector<RestaurantCustomer>& getCustomers() const { return _listCustomer; }
        const deque<KitchenOrder>&        getOrders() const { return _listOrder; }
        const RestaurantDaySummary&       getToday() const { return _today; }
        const IngredientStock&            getStock() const { return _stock; }
        const ShopManager&                getMarket() const { return _market; }
        hashed_string                     getCurrency() const { return Wallet::getDefaultCurrency(); }
        float32                           getMinutes() const { return _minutes; }
        bool                              isOpen() const { return _bOpen != SW_FALSE; }

        /** @brief 조리 스테이션 종류 하나의 수입니다(리플렉션 상태 칸의 원소). */
        REFLECT()
        struct StationSlot
        {
            REFLECT_BODY();

            PROPERTY()
            hashed_string _station{};
            PROPERTY( Min = 0 )
            int32 _count{ 0 };
        };

    private:
        void stepFixed();
        void finishStaffJob();
        void updatePatience();
        void spawnArrivals();
        void seatCustomers();
        void startCooking();
        void assignServers();
        void assignCheckouts();
        /** @brief 손님 @p customer 에게 요리를 고르고 재료를 꺼냅니다. 고를 것이 없으면 false 를 반환합니다. */
        bool placeOrder( RestaurantCustomer& customer );
        void settlePayment( RestaurantCustomer& customer );
        void leaveCustomer( RestaurantCustomer& customer, bool bWalkout );
        void pushSatisfaction( float32 satisfaction );
        void addXP( StaffMember& staff, int64 amount );
        void rollMarketPrices();
        /** @brief 읽은 상태의 손님, 주문, 직원, 메뉴, 자리가 서로와 카탈로그에 맞는지 반환합니다. `readState` 가 사본에 부릅니다. */
        [[nodiscard]] bool isEveryLinkValid() const;

        [[nodiscard]] optional<int32> findCustomerIndex( uint32 customerID ) const;
        optional<int32>               findIdleStaff( StaffRole role ) const;
        int32                         countCookingAt( const hashed_string& station ) const;
        const MenuEntry*              findMenuEntry( const hashed_string& dishID ) const;
        const RecipeDef*              findRecipe( const DishDef& dish ) const;
        float32                       computeDishDemand( const DishDef& dish, int64 price ) const;

    private:
        PROPERTY( RuntimeState )
        vector<StaffMember> _listStaff{};
        PROPERTY( RuntimeState )
        vector<RestaurantCustomer> _listCustomer{};
        PROPERTY( RuntimeState )
        deque<KitchenOrder> _listOrder{};
        PROPERTY( CustomState )
        vector<MenuEntry> _listMenu; ///< 카탈로그 요리마다 하나 — 저장한 항목을 요리 id 로 짝짓는 손 본문이 싣는다
        PROPERTY( RuntimeState )
        vector<StationSlot> _listStation{};
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        vector<float32> _listSatisfaction{}; ///< 최근 N 손님이며 오래된 것이 앞이다
        PROPERTY( Transient )
        NotificationBuffer<RestaurantEvent> _eventBuffer;
        PROPERTY( Transient )
        vector<IngredientSpoilage> _listSpoilageScratch;
        PROPERTY( Transient )
        vector<uint8> _listSeatTaken; ///< `seatCustomers` 가 걸음마다 채우는 자리별 앉음 표(손님 목록을 자리마다 훑지 않는다)
        PROPERTY( RuntimeState )
        Crafter _crafter; ///< 값 코덱(`Crafter::serializeState`)이 싣는다 — 생성자가 묶은 레시피 카탈로그는 자리에서 읽어 남는다
        PROPERTY( RuntimeState )
        ShopManager _market; ///< 값 코덱(`ShopManager::serializeState`)이 싣는다 — 생성자가 카탈로그로 세운 가게 목록에 짝지어 읽는다
        PROPERTY( Transient )
        RestaurantRules _settings; ///< 생성자가 받는 설정이라 싣지 않는다
        PROPERTY( RuntimeState )
        RestaurantDaySummary _today{};
        PROPERTY( RuntimeState )
        hashed_string            _weatherID{};
        const RestaurantCatalog* _pCatalog;    ///< 빌린 카탈로그(아래 빌림도 같다)
        Inventory*               _pPantry;     ///< 주방 창고(빌림)
        Wallet*                  _pWallet;     ///< 빌린 지갑
        ReputationState*         _pReputation; ///< 빌린 평판이다(공유 상태의 주인이 날이 넘어갈 때 갱신한다)
        const WorldClock*        _pClock;      ///< 빌린 시계이다(날이 시세를 굴리는 시드가 된다)
        const RecipeCatalog*     _pRecipeCatalog;
        const ItemCatalog*       _pItemCatalog; ///< 재료의 유통 기한(`RestaurantIngredientFragment`)
        const ShopCatalog*       _pShopCatalog;
        const ExperienceCurve*   _pStaffCurve; ///< 카탈로그의 직원 곡선(적지 않은 식당이면 nullptr)
        PROPERTY( RuntimeState, Min = 0 )
        float32 _minutes{ 0.0f }; ///< 문을 연 뒤 지난 분
        PROPERTY( RuntimeState, Min = 0 )
        int64 _pendingSpoilageCost{ 0 };
        PROPERTY( RuntimeState, Min = 1 )
        uint32 _nextCustomerID{ 1 }; ///< 저장 칸이라 `IDAllocator` 대신 값으로 든다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bOpen{ SW_FALSE };
        PROPERTY( RuntimeState )
        IngredientStock _stock{}; ///< 빌린 창고를 가리키는 채로 배치만 읽는다
        PROPERTY( RuntimeState )
        FixedStepTimer _stepTimer{ kStepMinutes, static_cast<float32>( constant::time::kMinutesPerDay ) };
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        RateAccumulator _arrival{}; ///< 손님 도착(명)
    };
} // namespace sw
