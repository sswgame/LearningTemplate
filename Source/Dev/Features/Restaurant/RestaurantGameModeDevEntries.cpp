#include "pch.h"

#include "Dev/Engine/Data/Reflection/DevEntryExtension.h"
#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/Component/RestaurantGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRestaurantField{};
        template <>
        constexpr PrivateField<&RestaurantGameModeComponent::_simulation> kRestaurantField<struct Simulation>{};
        template <>
        constexpr PrivateField<&RestaurantGameModeComponent::_pCatalog> kRestaurantField<struct Catalog>{};
        template <>
        constexpr PrivateField<&RestaurantGameModeComponent::_shop> kRestaurantField<struct Shop>{};
    } // namespace

    /**
     * @struct RestaurantGameModeDevEntries
     * @brief `RestaurantGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct RestaurantGameModeDevEntries final : DevEntryExtension<RestaurantGameModeDevEntries, RestaurantGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 오늘 계산한 손님 수입니다. */
        FUNCTION( Watch = "Restaurant.Served", Tooltip = "Customers who paid today" )
        optional<int32> findServed() const
        {
            return getSimulation().transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._served; } );
        }
        /** @brief 오늘 온 손님 수입니다(예약 손님 포함). */
        FUNCTION( Watch = "Restaurant.ArrivalCount", Tooltip = "Customers who came today" )
        optional<int32> findArrivalCount() const
        {
            return getSimulation().transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._arrivals; } );
        }
        /** @brief 오늘 기다리다 떠난 손님 수입니다. */
        FUNCTION( Watch = "Restaurant.WalkoutCount", Tooltip = "Customers who ran out of patience today" )
        optional<int32> findWalkoutCount() const
        {
            return getSimulation().transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._walkouts; } );
        }
        /** @brief 오늘 살 만한 요리가 없어 그냥 나간 손님 수입니다. */
        FUNCTION( Watch = "Restaurant.NoChoiceCount", Tooltip = "Customers who found nothing to order today" )
        optional<int32> findNoChoiceCount() const
        {
            return getSimulation().transform( []( const RestaurantSimulation& simulation )
            { return simulation.getToday()._noChoice; } );
        }
        /** @brief 손님 평판(공유 평판의 세력 `_settings._reputationFaction`)입니다. */
        FUNCTION( Watch = "Restaurant.Reputation", Tooltip = "Reputation among the guests" )
        optional<int32> findReputation() const { return getSimulation().transform( &RestaurantSimulation::getReputation ); }
        /** @brief 요리사 가운데 가장 높은 레벨입니다. */
        FUNCTION( Watch = "Restaurant.BestCookLevel", Tooltip = "Highest level among the cooks" )
        optional<int32> findBestCookLevel() const { return getSimulation().transform( &RestaurantSimulation::findBestCookLevel ); }
        /** @brief 첫 요리의 조리 스테이션 수입니다(감시 값). 판이 열리기 전이면 0 입니다. */
        FUNCTION( Watch = "Restaurant.Stations", Tooltip = "Cooking stations for the first dish" )
        int32 getFirstStationCount() const
        {
            return getSimulation().has_value() ? getSimulation()->countStations( ReflectedMethod<hashed_string( int32 )>::call( getTarget(), "findDishStation", 0 ) ) : 0;
        }
        /** @brief 카탈로그의 첫 요리 가격입니다(감시 값). 판이 열리기 전이면 0 입니다. */
        FUNCTION( Watch = "Restaurant.MenuPrice", Tooltip = "Menu price of the first dish" )
        int32 getFirstMenuPrice() const
        {
            if ( getTarget().isStarted() == false || getCatalog()->getDishes().empty() )
                return 0;
            return static_cast<int32>( ReflectedMethod<const RestaurantSimulation&()>::call( getTarget(), "requireSimulation" ).getMenuPrice( getCatalog()->getDishes().front()._id ) );
        }
        /** @brief 첫 요리가 메뉴에 올라 있으면 1 입니다(감시 값). 판이 열리기 전이면 0 입니다. */
        FUNCTION( Watch = "Restaurant.FirstDishOnMenu", Tooltip = "1 while the first dish is on the menu" )
        int32 getFirstDishOnMenu() const
        {
            if ( getTarget().isStarted() == false || getCatalog()->getDishes().empty() )
                return 0;
            return ReflectedMethod<const RestaurantSimulation&()>::call( getTarget(), "requireSimulation" ).isDishOnMenu( getCatalog()->getDishes().front()._id ) ? 1 : 0;
        }
        /** @brief 일하는 직원 수입니다(감시 값). */
        FUNCTION( Watch = "Restaurant.StaffCount", Tooltip = "Hired staff of every role" )
        optional<int32> findStaffCount() const
        {
            if ( getSimulation().has_value() == false )
                return nullopt;
            return getSimulation()->countHiredStaff( StaffRole::Cook ) + getSimulation()->countHiredStaff( StaffRole::Server ) + getSimulation()->countHiredStaff( StaffRole::Cashier );
        }
        /** @brief 첫 재료의 오늘 사는 단가입니다(감시 값). 판이 열리기 전이거나 가게가 팔지 않으면 값이 없습니다. */
        FUNCTION( Watch = "Restaurant.BuyPrice", Tooltip = "Today's unit price of the first ingredient at the shop" )
        optional<int32> findFirstBuyPrice() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return getSimulation()->getMarket().computeBuyPrice( kRestaurantField<Shop>.read( getTarget() ), getTarget().getIngredients().front().key() ); // 열린 판은 재료가 하나 이상이다
        }
        /** @brief 첫 재료의 가장 이른 유통 기한(남은 날)입니다(감시 값). 창고에 상하는 배치가 없으면 값이 없습니다. */
        FUNCTION( Watch = "Restaurant.EarliestExpiry", Tooltip = "Days left of the earliest expiring batch of the first ingredient" )
        optional<int32> findFirstEarliestExpiry() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return getSimulation()->getStock().findEarliestExpiry( getTarget().getIngredients().front().key() );
        }

    private:
        const optional<RestaurantSimulation>&   getSimulation() const { return kRestaurantField<Simulation>.read( getTarget() ); }
        const BoundAssetRef<RestaurantCatalog>& getCatalog() const { return kRestaurantField<Catalog>.read( getTarget() ); }
    };
} // namespace sw

#include "RestaurantGameModeDevEntries.cpp.gen.inl"
