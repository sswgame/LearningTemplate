#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/RestaurantSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/RestaurantCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct RestaurantSimulationInternal
        {
            static constexpr float32 kStarSpan          = 4.0f; ///< 별점 1 ~ 5 의 폭 — 만족도 평균(0 ~ 1)을 여기에 편다
            static constexpr float32 kMaxRating         = 5.0f;
            static constexpr float32 kMinDemandScale    = 0.1f;
            static constexpr float32 kMinMarketModifier = 0.1f;

            static constexpr uint32  kMenuEntryStateMinBytes = 13; ///< 메뉴 항목 하나의 최소 바이트 — 이름(4) + 가격(8) + 켜짐(1)
            static constexpr float32 kMinDemand              = 0.05f;

            static bool isSeated( const RestaurantCustomer& customer )
            {
                return customer._state == CustomerState::WaitingFood || customer._state == CustomerState::Eating || customer._state == CustomerState::WaitingCheckout;
            }

            static bool isGone( const RestaurantCustomer& customer )
            {
                return customer._state == CustomerState::Paid || customer._state == CustomerState::Left;
            }

            /** @brief 주문 후보 하나입니다. 요리와, 그 손님이 고를 가중치(양수만 담습니다)를 가집니다. */
            struct DishChoice
            {
                const DishDef* _pDish{ nullptr };
                float32        _weight{ 0.0f };
            };

            static float32 getChoiceWeight( const DishChoice& choice )
            {
                return choice._weight;
            }

            /** @brief 읽은 결산의 돈과 사람 수가 음수가 아닌지 봅니다(이익만 음수가 될 수 있습니다). */
            static bool isDaySummaryValid( const RestaurantDaySummary& today )
            {
                const bool bMoneyValid  = 0 <= today._revenue && 0 <= today._tips && 0 <= today._ingredientCost && 0 <= today._wages && 0 <= today._spoilageCost;
                const bool bPeopleValid = 0 <= today._arrivals && 0 <= today._served && 0 <= today._walkouts && 0 <= today._noChoice && 0 <= today._unservedAtClose;
                return bMoneyValid && bPeopleValid && 0.0f <= today._rating && today._rating <= kMaxRating;
            }

            /** @brief 재료의 유통 기한 날 수입니다. 열기 전이거나 `RestaurantIngredient` 조각이 없는 아이템은 0(상하지 않는다)입니다. */
            static int32 findShelfLife( const ItemCatalog& itemCatalog, const hashed_string& itemID )
            {
                const RestaurantIngredientFragment* pIngredient = itemCatalog.findFragment<RestaurantIngredientFragment>( itemID );
                return pIngredient != nullptr ? pIngredient->_shelfLife : 0;
            }
        };
    } // namespace

    RestaurantSimulation::RestaurantSimulation( const RestaurantCatalog& catalog, const RecipeCatalog& recipeCatalog, const ItemCatalog& itemCatalog, const ShopCatalog& shopCatalog, Wallet& wallet,
                                                ReputationState& reputation, const WorldClock& clock, Inventory& pantry, const RestaurantRules& settings )
        : _listMenu{}
        , _eventBuffer{}
        , _listSpoilageScratch{}
        , _listSeatTaken{}
        , _crafter{ recipeCatalog }
        , _market{ shopCatalog, itemCatalog }
        , _settings{ settings }
        , _pCatalog{ &catalog }
        , _pPantry{ &pantry }
        , _pWallet{ &wallet }
        , _pReputation{ &reputation }
        , _pClock{ &clock }
        , _pRecipeCatalog{ &recipeCatalog }
        , _pItemCatalog{ &itemCatalog }
        , _pShopCatalog{ &shopCatalog }
        , _pStaffCurve{ catalog.findStaffCurve() }
    {
        _stock.initialize( pantry );
        _random.setSeed( settings._randomSeed );
        for ( const DishDef& dish : catalog.getDishes() )
        {
            _listMenu.push_back( MenuEntry{ dish._id, dish._basePrice, SW_TRUE } );
        }
        rollMarketPrices();
    }

    void RestaurantSimulation::setStationCount( const hashed_string& station, int32 count )
    {
        StationSlot* pSlot = VectorUtil::findBy<&StationSlot::_station>( _listStation, station );
        if ( pSlot != nullptr )
        {
            pSlot->_count = MathUtil::max( 0, count );
            return;
        }
        _listStation.push_back( StationSlot{ station, MathUtil::max( 0, count ) } );
    }

    int32 RestaurantSimulation::hireStaff( const hashed_string& name, StaffRole role, int64 dailyWage, int32 level )
    {
        StaffMember staff;
        staff._name      = name;
        staff._role      = role;
        staff._dailyWage = MathUtil::max<int64>( 0, dailyWage );
        if ( _pStaffCurve != nullptr )
            staff._level.setLevel( *_pStaffCurve, MathUtil::max( 1, level ) );
        _listStaff.push_back( staff );
        return static_cast<int32>( _listStaff.size() ) - 1;
    }

    bool RestaurantSimulation::fireStaff( int32 staffIndex )
    {
        StaffMember* const pStaff             = VectorUtil::findAt( _listStaff, staffIndex );
        const bool         bInvalidStaffIndex = pStaff == nullptr || pStaff->_bHired == SW_FALSE;
        if ( bInvalidStaffIndex )
            return false;
        StaffMember& staff = *pStaff;
        for ( KitchenOrder& order : _listOrder )
        {
            if ( order._cook == staffIndex )
                order._cook = constant::invalid_index::kInt32; // 남은 시간은 다음 요리사가 이어받는다
        }
        const optional<int32> customerIndex = findCustomerIndex( staff._taskCustomer );
        if ( customerIndex.has_value() && staff._role != StaffRole::Cook )
        {
            RestaurantCustomer& customer = _listCustomer[static_cast<size_t>( *customerIndex )];
            customer._bServing           = SW_FALSE;
            customer._bCheckingOut       = SW_FALSE;
        }
        staff._bHired       = SW_FALSE;
        staff._taskCustomer = RestaurantCustomer::kNoCustomer;
        staff._busyMinutes  = 0.0f;
        return true;
    }

    bool RestaurantSimulation::setMenuPrice( const hashed_string& dishID, int64 price )
    {
        MenuEntry* pEntry = VectorUtil::findBy<&MenuEntry::_dishID>( _listMenu, dishID );
        if ( pEntry == nullptr )
            return false;
        pEntry->_price = MathUtil::max<int64>( 1, price );
        return true;
    }

    bool RestaurantSimulation::setDishOnMenu( const hashed_string& dishID, bool bOnMenu )
    {
        MenuEntry* pEntry = VectorUtil::findBy<&MenuEntry::_dishID>( _listMenu, dishID );
        if ( pEntry == nullptr )
            return false;
        pEntry->_bOnMenu = bOnMenu ? SW_TRUE : SW_FALSE;
        return true;
    }

    ShopResult RestaurantSimulation::buyIngredient( const hashed_string& shopID, const hashed_string& itemID, int32 count )
    {
        int64            spent  = 0;
        const ShopResult result = _market.buy( shopID, itemID, count, *_pWallet, *_pPantry, &spent );
        if ( result != ShopResult::Ok )
            return result;
        _stock.recordBatch( itemID, count, RestaurantSimulationInternal::findShelfLife( *_pItemCatalog, itemID ), spent / count );
        return ShopResult::Ok;
    }

    int32 RestaurantSimulation::addIngredient( const hashed_string& itemID, int32 count, int64 unitCost )
    {
        return _stock.addFresh( itemID, count, RestaurantSimulationInternal::findShelfLife( *_pItemCatalog, itemID ), unitCost );
    }

    void RestaurantSimulation::openDay( const hashed_string& weatherID )
    {
        _bOpen     = SW_TRUE;
        _weatherID = weatherID;
        _minutes   = 0.0f;
        _arrival.reset();
        _today               = RestaurantDaySummary{};
        _today._spoilageCost = _pendingSpoilageCost;
        _pendingSpoilageCost = 0;
        _stepTimer.reset();
        _listCustomer.clear();
        _listOrder.clear();
        for ( StaffMember& staff : _listStaff )
        {
            staff._busyMinutes  = 0.0f;
            staff._taskCustomer = RestaurantCustomer::kNoCustomer;
        }
    }

    void RestaurantSimulation::update( GameSeconds frameTime, float32 minutesPerSecond )
    {
        constexpr int32 kMaxStepsPerFrame = static_cast<int32>( constant::time::kMinutesPerDay / kStepMinutes ); // 한 프레임에 하루까지
        const int32     stepCount         = _stepTimer.consumeScaled( frameTime, minutesPerSecond, kMaxStepsPerFrame ).getCount();
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            stepFixed();
        }
    }

    optional<uint32> RestaurantSimulation::admitCustomer( const hashed_string& typeID )
    {
        const CustomerTypeDef* pType = _pCatalog->findCustomerType( typeID );
        if ( pType == nullptr )
            return nullopt;
        RestaurantCustomer customer;
        customer._typeID   = typeID;
        customer._id       = _nextCustomerID++;
        customer._patience = pType->_patience;
        _listCustomer.push_back( customer );
        ++_today._arrivals;
        _eventBuffer.push( RestaurantEvent{ typeID, 0, customer._id, RestaurantEvent::Type::CustomerArrived } );
        return customer._id;
    }

    void RestaurantSimulation::closeDay( RestaurantDaySummary& outSummary )
    {
        for ( RestaurantCustomer& customer : _listCustomer )
        {
            if ( customer._state == CustomerState::Eating || customer._state == CustomerState::WaitingCheckout )
            {
                settlePayment( customer ); // 다 먹은 것으로 치고 계산한다
            }
            else if ( customer._state == CustomerState::Queued || customer._state == CustomerState::WaitingFood )
            {
                customer._state = CustomerState::Left;
                customer._seat  = constant::invalid_index::kInt32;
                ++_today._unservedAtClose;
            }
        }
        _listOrder.clear();
        const hashed_string currency = getCurrency();
        for ( StaffMember& staff : _listStaff )
        {
            staff._busyMinutes  = 0.0f;
            staff._taskCustomer = RestaurantCustomer::kNoCustomer;
            if ( staff._bHired == SW_FALSE )
                continue;
            _today._wages += staff._dailyWage;
            if ( _pWallet->trySpend( currency, staff._dailyWage ) == false )
            {
                const int64 balance = _pWallet->getBalance( currency );
                if ( balance > 0 && _pWallet->trySpend( currency, balance ) == false )
                    SW_LOG_WARNING_ID( "RestaurantSimulation.CouldNotPayRemaining", "could not pay the remaining balance %# to '%#'", balance, staff._name.c_str() );
                SW_LOG_WARNING_ID( "RestaurantSimulation.WageShort", "wage for '%#' is short by %#", staff._name.c_str(), staff._dailyWage - balance );
            }
        }
        _today._profit = _today._revenue + _today._tips - _today._ingredientCost - _today._wages - _today._spoilageCost;
        _today._rating = computeRating();
        _bOpen         = SW_FALSE;
        outSummary     = _today;
    }

    void RestaurantSimulation::advanceDay()
    {
        _listSpoilageScratch.clear();
        _stock.advanceDay( _listSpoilageScratch );
        for ( const IngredientSpoilage& spoilage : _listSpoilageScratch )
        {
            _pendingSpoilageCost += spoilage._cost;
            _eventBuffer.push( RestaurantEvent{ spoilage._itemID, spoilage._count, nullopt, RestaurantEvent::Type::IngredientSpoiled } );
        }
        _market.advanceDay();
        rollMarketPrices();
    }

    void RestaurantSimulation::pollEvents( vector<RestaurantEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void RestaurantSimulation::serializeState( StateIO& io )
    {
        // 직원 · 손님 · 주문 · 스테이션 · 만족 · 결산 · 날씨 · 시각 · 버린 재료 · 다음 손님 번호 · 영업 · 조리 · 시장 · 재고 · 걸음 타이머 · 난수 · 도착 누적은 리플렉션 상태 칸이다(칸마다의 범위는 `PROPERTY( Min · Max )`).
        io.reflected( *this );
        // 메뉴는 카탈로그의 요리마다 하나이다 — 저장한 항목은 요리 id 로 짝짓는다(감사 A-6: 요리를 더하거나 순서를 바꾼 패치 뒤에도 가격 · 켜짐이 남는다).
        // 카탈로그에서 빠진 요리의 항목은 버리고(아이템이 아니라 그 요리의 설정이다), 새 요리는 지금 값 그대로다. 이름(4) + 가격(8) + 켜짐(1)
        vector<MenuEntry>  listSavedMenu;
        vector<MenuEntry>& listMenu = io.isWriting() ? _listMenu : listSavedMenu;
        io.list( listMenu, RestaurantSimulationInternal::kMenuEntryStateMinBytes, [&]( MenuEntry& entry )
        {
            io.value( entry._dishID );
            io.value( entry._price );
            io.flag( entry._bOnMenu );
            // `setMenuPrice` 처럼 가격은 1 이상이다. 음수 가격은 손님이 낼 때 지갑에서 돈을 뺀다.
            io.validate( 1 <= entry._price );
        } );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            vector<hashed_string> listSeenDish;
            for ( const MenuEntry& saved : listSavedMenu )
            {
                if ( io.validate( VectorUtil::addUnique( listSeenDish, saved._dishID ) ) == false )
                    return;
                for ( MenuEntry& entry : _listMenu )
                {
                    if ( entry._dishID == saved._dishID )
                        entry = saved;
                }
            }
        }
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 설정 · 칸 사이 검사만 손으로
        const int32 staffCount = static_cast<int32>( _listStaff.size() );
        for ( const StaffMember& staff : _listStaff )
        {
            io.validate( staff._level.getXP() <= staff._level.getTotalXP() ); // 레벨은 안쪽 구조체 칸이라 그 형식의 칸 사이 검사를 여기서 한다
        }
        for ( const RestaurantCustomer& customer : _listCustomer )
        {
            // 앉은 손님만 자리를 가진다(`leaveCustomer`, `settlePayment` 가 비운다).
            io.validate( customer._seat < _settings._seatCount && RestaurantSimulationInternal::isSeated( customer ) == ( customer._seat >= 0 ) );
        }
        for ( const KitchenOrder& order : _listOrder )
        {
            // 기다리는 주문과 조리 중인 주문의 남은 시간은 음수가 아니다. 다 된 주문만 걸음만큼 넘긴 값이 남는다. 다 되면 요리사를 풀어 준다.
            const bool bProgressValid = order._bReady == SW_FALSE ? 0.0f <= order._remaining : order._cook < 0;
            io.validate( order._cook < staffCount && bProgressValid );
        }
        for ( const StationSlot& slot : _listStation )
        {
            io.validate( slot._station.empty() == false );
        }
        io.validate( RestaurantSimulationInternal::isDaySummaryValid( _today ) && isEveryLinkValid() );
        _eventBuffer.clear();
        _listSpoilageScratch.clear();
    }

    bool RestaurantSimulation::isEveryLinkValid() const
    {
        // 메뉴와 스테이션은 요리와 이름마다 한 줄이다. 찾기는 앞의 것만 돌려주어 뒤의 줄은 쓰이지 않는다.
        for ( const MenuEntry& entry : _listMenu )
        {
            if ( _pCatalog->findDish( entry._dishID ) == nullptr )
                return false;
        }
        const bool bRepeatedLine = VectorUtil::findDuplicateBy<&MenuEntry::_dishID>( _listMenu ) != nullptr || VectorUtil::findDuplicateBy<&StationSlot::_station>( _listStation ) != nullptr;
        // 별점 창보다 많은 만족도는 `pushSatisfaction` 이 남기지 않는다.
        const bool bTooManySatisfaction = _listSatisfaction.size() > static_cast<size_t>( _pCatalog->getRatingWindow() );
        // 손님 id 는 엄격한 오름차순이다(중복도 걸러지고, `findCustomerIndex` 의 이분 탐색이 기댄다).
        const bool bCustomerOrderBroken = std::adjacent_find( _listCustomer.begin(), _listCustomer.end(), []( const RestaurantCustomer& left, const RestaurantCustomer& right )
        { return left._id >= right._id; } ) != _listCustomer.end();
        const bool bListsInvalid        = bRepeatedLine || bTooManySatisfaction || bCustomerOrderBroken;
        if ( bListsInvalid )
            return false;

        vector<uint8> listSeatTaken( static_cast<size_t>( MathUtil::max( 0, _settings._seatCount ) ), SW_FALSE );
        for ( const RestaurantCustomer& customer : _listCustomer )
        {
            const DishDef* pDish      = customer._dishID.empty() ? nullptr : _pCatalog->findDish( customer._dishID );
            const bool     bDishKnown = customer._dishID.empty() || pDish != nullptr;
            const bool     bTypeKnown = _pCatalog->findCustomerType( customer._typeID ) != nullptr;
            // 품질은 그 요리의 최대를 넘지 못하고, 앉은 손님은 고른 요리가 있다(`placeOrder`).
            const bool bQualityValid      = pDish != nullptr ? customer._quality <= pDish->getMaxQuality() : customer._quality == 0;
            const bool bSeated            = RestaurantSimulationInternal::isSeated( customer );
            const bool bSeatedWithoutDish = bSeated && pDish == nullptr;
            const bool bCustomerValid     = customer._id < _nextCustomerID && bDishKnown && bTypeKnown && bQualityValid && bSeatedWithoutDish == false;
            if ( bCustomerValid == false )
                return false;
            if ( bSeated == false )
                continue;
            if ( customer._seat < 0 || static_cast<size_t>( customer._seat ) >= listSeatTaken.size() )
                return false; // 읽기 쪽 io.check 는 실패만 표시하고 이 검사까지 온다 — 깨진 자리 번호로 표를 넘어 읽지 않는다
            uint8& bTaken = listSeatTaken[static_cast<size_t>( customer._seat )];
            if ( bTaken != SW_FALSE )
                return false; // 앉은 손님 둘이 한 자리에 있으면 그 자리가 비어도 빈 줄 모른다
            bTaken = SW_TRUE;
        }
        for ( const StaffMember& staff : _listStaff )
        {
            // 맡은 일이 있는 직원은 고용 중이고 그 손님이 있다(`fireStaff` 가 풀어 준다). 레벨은 곡선 안이다.
            const bool bTaskValid  = staff._taskCustomer == RestaurantCustomer::kNoCustomer || ( staff._bHired != SW_FALSE && findCustomerIndex( staff._taskCustomer ).has_value() );
            const bool bLevelValid = _pStaffCurve == nullptr || staff._level.getLevel() <= _pStaffCurve->getMaxLevel();
            if ( bTaskValid == false || bLevelValid == false )
                return false;
        }
        for ( const KitchenOrder& order : _listOrder )
        {
            // 주문은 요리를 기다리는 손님의 것이다. 계산이 끝난 손님의 주문은 나르면 먹기로 되돌아가 또 계산한다.
            const optional<int32> customerIndex = findCustomerIndex( order._customerID );
            if ( customerIndex.has_value() == false || _listCustomer[static_cast<size_t>( *customerIndex )]._state != CustomerState::WaitingFood )
                return false;
            const DishDef* pDish = _pCatalog->findDish( order._dishID );
            if ( pDish == nullptr || order._quality > pDish->getMaxQuality() )
                return false;
            if ( order._cook < 0 )
                continue;
            if ( static_cast<size_t>( order._cook ) >= _listStaff.size() )
                return false; // 자리 번호와 같이 — 이 검사는 읽기 쪽 io.check 결과에 기대지 않고 스스로 범위를 막는다
            const StaffMember& cook = _listStaff[static_cast<size_t>( order._cook )];
            if ( cook._bHired == SW_FALSE || cook._role != StaffRole::Cook )
                return false;
        }
        return true;
    }

    bool RestaurantSimulation::canServe( const hashed_string& dishID ) const
    {
        const MenuEntry* pEntry           = findMenuEntry( dishID );
        const DishDef*   pDish            = _pCatalog->findDish( dishID );
        const bool       bDishUnavailable = pEntry == nullptr || pEntry->_bOnMenu == SW_FALSE || pDish == nullptr;
        if ( bDishUnavailable )
            return false;
        const RecipeDef* pRecipe = findRecipe( *pDish );
        if ( pRecipe == nullptr )
            return false;
        if ( pRecipe->_station.empty() == false && countStations( pRecipe->_station ) <= 0 )
            return false;
        return _crafter.evaluate( pRecipe->_id, *_pPantry, pRecipe->_station, findBestCookLevel() ) == CraftResult::Ok;
    }

    int64 RestaurantSimulation::getMenuPrice( const hashed_string& dishID ) const
    {
        const MenuEntry* pEntry = findMenuEntry( dishID );
        return pEntry != nullptr ? pEntry->_price : 0;
    }

    bool RestaurantSimulation::isDishOnMenu( const hashed_string& dishID ) const
    {
        const MenuEntry* pEntry = findMenuEntry( dishID );
        return pEntry != nullptr && pEntry->_bOnMenu != SW_FALSE;
    }

    int32 RestaurantSimulation::countHiredStaff( StaffRole role ) const
    {
        int32 hiredCount = 0;
        for ( const StaffMember& staff : _listStaff )
        {
            if ( staff._bHired != SW_FALSE && staff._role == role )
                ++hiredCount;
        }
        return hiredCount;
    }

    float32 RestaurantSimulation::computePriceDemandScale() const
    {
        float32 ratioSum   = 0.0f;
        int32   entryCount = 0;
        for ( const MenuEntry& entry : _listMenu )
        {
            const DishDef* pDish = _pCatalog->findDish( entry._dishID );
            if ( entry._bOnMenu == SW_FALSE || pDish == nullptr )
                continue;
            ratioSum += static_cast<float32>( entry._price ) / static_cast<float32>( pDish->_basePrice );
            ++entryCount;
        }
        if ( entryCount == 0 )
            return 0.0f;
        const float32 averageRatio = ratioSum / static_cast<float32>( entryCount );
        return MathUtil::clamp( 1.0f - _settings._priceElasticity * ( averageRatio - 1.0f ), RestaurantSimulationInternal::kMinDemandScale, 2.0f );
    }

    float32 RestaurantSimulation::computeArrivalRate() const
    {
        const int32   hour            = getCurrentHour();
        const float32 reputationScale = MathUtil::max( 0.0f, 1.0f + static_cast<float32>( getReputation() ) * _settings._reputationArrivalScale );
        return _pCatalog->getArrivalRate( hour ) * reputationScale * _pCatalog->findWeatherScale( _weatherID ) * computePriceDemandScale();
    }

    float32 RestaurantSimulation::computeRating() const
    {
        if ( _listSatisfaction.empty() )
            return 0.0f;
        float32 total = 0.0f;
        for ( const float32 satisfaction : _listSatisfaction )
        {
            total += satisfaction;
        }
        return 1.0f + RestaurantSimulationInternal::kStarSpan * total / static_cast<float32>( _listSatisfaction.size() );
    }

    int32 RestaurantSimulation::countCooking() const
    {
        return VectorUtil::countBy<&KitchenOrder::isCooking>( _listOrder, true );
    }

    int32 RestaurantSimulation::getCurrentHour() const
    {
        return _pCatalog->getOpenHour() + static_cast<int32>( _minutes ) / constant::time::kMinutesPerHour;
    }

    bool RestaurantSimulation::isPastClosing() const
    {
        const int32 openMinutes = ( _pCatalog->getCloseHour() - _pCatalog->getOpenHour() ) * constant::time::kMinutesPerHour;
        return _minutes >= static_cast<float32>( openMinutes );
    }

    int32 RestaurantSimulation::countOccupiedSeats() const
    {
        int32 count = 0;
        for ( const RestaurantCustomer& customer : _listCustomer )
        {
            if ( RestaurantSimulationInternal::isSeated( customer ) )
                ++count;
        }
        return count;
    }

    void RestaurantSimulation::stepFixed()
    {
        finishStaffJob();
        updatePatience();
        if ( _bOpen != SW_FALSE && isPastClosing() == false )
            spawnArrivals();
        seatCustomers();
        startCooking();
        assignServers();
        assignCheckouts();
        // 나간 손님을 남기면 걸음 비용 · 상태 바이트가 하루에 온 손님 수를 따라 는다. 주문 · 직원은 나갈 때 이미 풀렸다.
        VectorUtil::removeIf( _listCustomer, &RestaurantSimulationInternal::isGone );
        _minutes += kStepMinutes;
    }

    void RestaurantSimulation::finishStaffJob()
    {
        // 조리: 주문의 남은 시간이 요리사의 시계이다.
        for ( KitchenOrder& order : _listOrder )
        {
            if ( order._cook < 0 || order._bReady != SW_FALSE )
                continue;
            StaffMember& cook = _listStaff[static_cast<size_t>( order._cook )];
            order._remaining -= kStepMinutes;
            cook._busyMinutes = MathUtil::max( 0.0f, order._remaining );
            if ( order._remaining > 0.0f )
                continue;
            order._bReady      = SW_TRUE;
            cook._taskCustomer = RestaurantCustomer::kNoCustomer;
            _eventBuffer.push( RestaurantEvent{ order._dishID, order._quality, order._customerID, RestaurantEvent::Type::DishCooked } );
            addXP( cook, _settings._cookXP );
            order._cook = constant::invalid_index::kInt32;
        }

        // 손님이 먹는다.
        for ( RestaurantCustomer& customer : _listCustomer )
        {
            if ( customer._state != CustomerState::Eating )
                continue;
            customer._eatRemaining -= kStepMinutes;
            if ( customer._eatRemaining <= 0.0f )
                customer._state = CustomerState::WaitingCheckout;
        }

        // 서빙과 계산.
        for ( StaffMember& staff : _listStaff )
        {
            const bool bNoPendingStaffTask = staff._bHired == SW_FALSE || staff._role == StaffRole::Cook || staff._taskCustomer == RestaurantCustomer::kNoCustomer;
            if ( bNoPendingStaffTask )
                continue;
            staff._busyMinutes -= kStepMinutes;
            if ( staff._busyMinutes > 0.0f )
                continue;
            const optional<int32> customerIndex = findCustomerIndex( staff._taskCustomer );
            staff._taskCustomer                 = RestaurantCustomer::kNoCustomer;
            staff._busyMinutes                  = 0.0f;
            if ( customerIndex.has_value() == false )
                continue;
            RestaurantCustomer& customer = _listCustomer[static_cast<size_t>( *customerIndex )];
            if ( customer._bServing != SW_FALSE )
            {
                customer._bServing                = SW_FALSE;
                const optional<size_t> orderIndex = VectorUtil::findIndexIf( _listOrder, [&customer]( const KitchenOrder& order )
                { return order._customerID == customer._id && order._bReady != SW_FALSE; } );
                if ( orderIndex.has_value() )
                {
                    customer._quality = _listOrder[*orderIndex]._quality;
                    VectorUtil::removeAt( _listOrder, *orderIndex );
                }
                const CustomerTypeDef* pType = _pCatalog->findCustomerType( customer._typeID );
                customer._eatRemaining       = pType != nullptr ? pType->_eatMinutes : 0.0f;
                customer._state              = customer._eatRemaining > 0.0f ? CustomerState::Eating : CustomerState::WaitingCheckout;
                addXP( staff, _settings._serveXP );
            }
            else if ( customer._bCheckingOut != SW_FALSE )
            {
                customer._bCheckingOut = SW_FALSE;
                settlePayment( customer );
                addXP( staff, _settings._checkoutXP );
            }
        }
    }

    void RestaurantSimulation::updatePatience()
    {
        for ( RestaurantCustomer& customer : _listCustomer )
        {
            const bool bWaiting = customer._state == CustomerState::Queued || ( customer._state == CustomerState::WaitingFood && customer._bServing == SW_FALSE );
            if ( bWaiting == false )
                continue;
            if ( customer._wait.advance( kStepMinutes, customer._patience ) )
                leaveCustomer( customer, true );
        }
    }

    void RestaurantSimulation::spawnArrivals()
    {
        const vector<CustomerTypeDef>& listType  = _pCatalog->getCustomerTypes();
        auto                           getWeight = []( const CustomerTypeDef& customerType )
        { return customerType._weight; };
        _arrival.add( computeArrivalRate() * kStepMinutes / static_cast<float32>( constant::time::kMinutesPerHour ) );
        while ( _arrival.takeOne() )
        {
            const optional<int32> typeIndex = _random.pickWeightedIndex( listType, getWeight );
            if ( typeIndex.has_value() == false )
            {
                _arrival.reset(); // 올 수 있는 성향이 없다 — 쌓아 두지 않는다(누적은 1 아래라는 규칙을 지킨다)
                return;
            }
            (void)admitCustomer( listType[static_cast<size_t>( *typeIndex )]._id );
        }
    }

    void RestaurantSimulation::seatCustomers()
    {
        bool bSeatsMarked = false;
        for ( RestaurantCustomer& customer : _listCustomer )
        {
            if ( customer._state != CustomerState::Queued )
                continue;
            if ( bSeatsMarked == false )
            {
                // 앉은 손님을 한 번만 훑어 자리별 표를 만든다 — 줄이 없는 걸음(거의 전부)은 훑지 않는다.
                bSeatsMarked = true;
                _listSeatTaken.clear();
                _listSeatTaken.resize( static_cast<size_t>( _settings._seatCount ), uint8{ 0 } );
                for ( const RestaurantCustomer& other : _listCustomer )
                {
                    const bool bSeatInRange = 0 <= other._seat && other._seat < _settings._seatCount;
                    if ( bSeatInRange && RestaurantSimulationInternal::isSeated( other ) )
                        _listSeatTaken[static_cast<size_t>( other._seat )] = 1;
                }
            }
            int32 freeSeat = constant::invalid_index::kInt32;
            for ( int32 seat = 0; seat < _settings._seatCount && freeSeat < 0; ++seat )
            {
                if ( _listSeatTaken[static_cast<size_t>( seat )] == 0 )
                    freeSeat = seat;
            }
            if ( freeSeat < 0 )
                return; // 줄은 들어온 순서이므로, 앞 손님이 못 앉으면 뒤 손님도 못 앉는다
            customer._seat = freeSeat;
            if ( placeOrder( customer ) == false )
            {
                leaveCustomer( customer, false );
                continue;
            }
            _listSeatTaken[static_cast<size_t>( freeSeat )] = 1; // 주문이 받아져 앉았다
        }
    }

    void RestaurantSimulation::startCooking()
    {
        for ( KitchenOrder& order : _listOrder )
        {
            if ( order._cook >= 0 || order._bReady != SW_FALSE )
                continue;
            // 쉬는 요리사가 없으면 스테이션을 세지 않는다 — 밀린 주문마다 모든 주문을 훑게 된다.
            const optional<int32> foundCook = findIdleStaff( StaffRole::Cook );
            if ( foundCook.has_value() == false )
                return;
            if ( order._station.empty() == false && countCookingAt( order._station ) >= countStations( order._station ) )
                continue; // 그 스테이션이 다 찼으므로, 다른 스테이션의 주문은 먼저 시작해도 된다
            const int32    cookIndex = *foundCook;
            StaffMember&   cook      = _listStaff[static_cast<size_t>( cookIndex )];
            const DishDef* pDish     = _pCatalog->findDish( order._dishID );
            const int32    level     = cook._level.getLevel();
            order._cook              = cookIndex;
            order._quality           = pDish != nullptr ? pDish->computeQuality( level ) : 1;
            if ( order._remaining <= 0.0f )
            {
                const RecipeDef* pRecipe   = pDish != nullptr ? findRecipe( *pDish ) : nullptr;
                const float32    timeScale = MathUtil::max( _settings._minCookTimeScale,
                                                            1.0f - _settings._cookSpeedPerLevel * static_cast<float32>( level - 1 ) );
                order._remaining           = MathUtil::max( kStepMinutes, ( pRecipe != nullptr ? pRecipe->_time : 0.0f ) * timeScale );
            }
            cook._busyMinutes  = order._remaining;
            cook._taskCustomer = order._customerID;
        }
    }

    void RestaurantSimulation::assignServers()
    {
        for ( const KitchenOrder& order : _listOrder )
        {
            if ( order._bReady == SW_FALSE )
                continue;
            const optional<int32> foundCustomer = findCustomerIndex( order._customerID );
            if ( foundCustomer.has_value() == false || _listCustomer[static_cast<size_t>( *foundCustomer )]._bServing != SW_FALSE )
                continue;
            const int32           customerIndex = *foundCustomer;
            const optional<int32> serverIndex   = findIdleStaff( StaffRole::Server );
            if ( serverIndex.has_value() == false )
                return;
            StaffMember& server                                           = _listStaff[static_cast<size_t>( *serverIndex )];
            server._taskCustomer                                          = order._customerID;
            server._busyMinutes                                           = _settings._serveMinutes;
            _listCustomer[static_cast<size_t>( customerIndex )]._bServing = SW_TRUE;
        }
    }

    void RestaurantSimulation::assignCheckouts()
    {
        for ( RestaurantCustomer& customer : _listCustomer )
        {
            if ( customer._state != CustomerState::WaitingCheckout || customer._bCheckingOut != SW_FALSE )
                continue;
            optional<int32> staffIndex = findIdleStaff( StaffRole::Cashier );
            if ( staffIndex.has_value() == false )
                staffIndex = findIdleStaff( StaffRole::Server );
            if ( staffIndex.has_value() == false )
                return;
            StaffMember& staff     = _listStaff[static_cast<size_t>( *staffIndex )];
            staff._taskCustomer    = customer._id;
            staff._busyMinutes     = _settings._checkoutMinutes;
            customer._bCheckingOut = SW_TRUE;
        }
    }

    bool RestaurantSimulation::placeOrder( RestaurantCustomer& customer )
    {
        const CustomerTypeDef* pType = _pCatalog->findCustomerType( customer._typeID );
        if ( pType == nullptr )
            return false;
        vector<RestaurantSimulationInternal::DishChoice> listChoice;
        for ( const MenuEntry& entry : _listMenu )
        {
            const DishDef* pDish = _pCatalog->findDish( entry._dishID );
            if ( pDish == nullptr || canServe( entry._dishID ) == false )
                continue;
            const float32 ratio = static_cast<float32>( entry._price ) / static_cast<float32>( pDish->_basePrice );
            if ( ratio > pType->_budget )
                continue; // 지불 의사를 넘는다
            float32 weight = computeDishDemand( *pDish, entry._price );
            if ( VectorUtil::contains( pType->_listCategory, pDish->_category ) )
                weight *= _settings._preferredWeight;
            if ( weight <= 0.0f )
                continue; // 고를 가중치가 없는 요리는 후보가 아니다. 모두 0 이면 시킬 것이 없어 나간다
            listChoice.push_back( RestaurantSimulationInternal::DishChoice{ pDish, weight } );
        }
        const optional<int32> pickIndex = _random.pickWeightedIndex( listChoice, &RestaurantSimulationInternal::getChoiceWeight );
        if ( pickIndex.has_value() == false )
            return false;
        const DishDef*   pDish   = listChoice[static_cast<size_t>( *pickIndex )]._pDish;
        const RecipeDef* pRecipe = findRecipe( *pDish );
        int64            cost    = 0;
        if ( pRecipe == nullptr || _stock.consumeItems( pRecipe->_inputs, 1, cost ) == false )
            return false;
        _today._ingredientCost += cost;
        customer._dishID = pDish->_id;
        customer._price  = getMenuPrice( pDish->_id );
        customer._state  = CustomerState::WaitingFood;
        KitchenOrder order;
        order._dishID     = pDish->_id;
        order._station    = pRecipe->_station;
        order._customerID = customer._id;
        _listOrder.push_back( order );
        _eventBuffer.push( RestaurantEvent{ pDish->_id, customer._price, customer._id, RestaurantEvent::Type::OrderPlaced } );
        return true;
    }

    void RestaurantSimulation::settlePayment( RestaurantCustomer& customer )
    {
        const CustomerTypeDef* pType        = _pCatalog->findCustomerType( customer._typeID );
        const DishDef*         pDish        = _pCatalog->findDish( customer._dishID );
        const float32          quality      = pDish != nullptr ? static_cast<float32>( customer._quality ) / static_cast<float32>( pDish->getMaxQuality() ) : 0.0f;
        const float32          waitRatio    = customer._wait.computeWaitRatio( customer._patience );
        const float32          tipRate      = pType != nullptr ? pType->_tipRate : 0.0f;
        const int64            tip          = MathUtil::roundToInt<int64>( static_cast<float32>( customer._price ) * tipRate * quality * ( 1.0f - waitRatio ) );
        const float32          satisfaction = MathUtil::saturate( _settings._qualityWeight * quality + ( 1.0f - _settings._qualityWeight ) * ( 1.0f - waitRatio ) );
        _today._revenue += customer._price;
        _today._tips += tip;
        ++_today._served;
        _pWallet->add( getCurrency(), customer._price + tip );
        customer._state = CustomerState::Paid;
        customer._seat  = constant::invalid_index::kInt32;
        pushSatisfaction( satisfaction );
        const int32 reputationDelta = MathUtil::roundToInt<int32>( ( satisfaction * 2.0f - 1.0f ) * static_cast<float32>( _settings._reputationPerServe ) );
        if ( reputationDelta != 0 )
            (void)_pReputation->changeValue( _settings._reputationFaction, reputationDelta );
        _eventBuffer.push( RestaurantEvent{ customer._dishID, customer._price + tip, customer._id, RestaurantEvent::Type::CustomerPaid } );
    }

    void RestaurantSimulation::leaveCustomer( RestaurantCustomer& customer, bool bWalkout )
    {
        // 꺼낸 재료는 버린다(원가는 이미 반영했다)
        VectorUtil::removeIf( _listOrder, [&customer]( const KitchenOrder& order )
        { return order._customerID == customer._id; } );
        for ( StaffMember& staff : _listStaff )
        {
            if ( staff._taskCustomer == customer._id )
            {
                staff._taskCustomer = RestaurantCustomer::kNoCustomer;
                staff._busyMinutes  = 0.0f;
            }
        }
        if ( bWalkout )
        {
            ++_today._walkouts;
            pushSatisfaction( 0.0f );
            (void)_pReputation->changeValue( _settings._reputationFaction, -_settings._walkoutPenalty );
        }
        else
        {
            ++_today._noChoice;
        }
        customer._state = CustomerState::Left;
        customer._seat  = constant::invalid_index::kInt32;
        _eventBuffer.push( RestaurantEvent{ customer._typeID, bWalkout ? 1 : 0, customer._id, RestaurantEvent::Type::CustomerLeft } );
    }

    void RestaurantSimulation::pushSatisfaction( float32 satisfaction )
    {
        _listSatisfaction.push_back( satisfaction );
        VectorUtil::keepLast( _listSatisfaction, _pCatalog->getRatingWindow() );
    }

    void RestaurantSimulation::addXP( StaffMember& staff, int64 amount )
    {
        if ( _pStaffCurve == nullptr || amount <= 0 )
            return;
        if ( staff._level.addXP( *_pStaffCurve, amount ) > 0 )
            _eventBuffer.push( RestaurantEvent{ staff._name, staff._level.getLevel(), nullopt, RestaurantEvent::Type::StaffLevelUp } );
    }

    void RestaurantSimulation::rollMarketPrices()
    {
        const vector<ShopDef>& listShop = _pShopCatalog->getAll();
        const int32            day      = _pClock->getDay();
        for ( int32 shopIndex = 0; shopIndex < static_cast<int32>( listShop.size() ); ++shopIndex )
        {
            const float32 unit     = RandomMix::toUnitFloat( RandomMix::hashCoord( day, shopIndex, _settings._randomSeed ) );
            const float32 modifier = MathUtil::max( RestaurantSimulationInternal::kMinMarketModifier, 1.0f + _settings._marketVolatility * ( unit * 2.0f - 1.0f ) );
            if ( _market.setPriceModifier( listShop[static_cast<size_t>( shopIndex )]._id, modifier, 1.0f ) == false )
                SW_LOG_ERROR_ID( "RestaurantSimulation.RestaurantSimulationMarketCouldNot", "RestaurantSimulation: the market could not price shop %#", static_cast<int32>( shopIndex ) );
        }
    }

    optional<int32> RestaurantSimulation::findCustomerIndex( uint32 customerID ) const
    {
        // 손님은 id 오름차순으로만 쌓이고(`_nextCustomerID` 가 늘기만 한다) 읽을 때도 그 순서를 검사하므로 이분 탐색이다.
        const RestaurantCustomer* const pCustomer = VectorUtil::findSortedBy<&RestaurantCustomer::_id>( _listCustomer, customerID );
        if ( pCustomer == nullptr )
            return nullopt;
        return static_cast<int32>( pCustomer - _listCustomer.data() );
    }

    optional<int32> RestaurantSimulation::findIdleStaff( StaffRole role ) const
    {
        for ( int32 staffIndex = 0; staffIndex < static_cast<int32>( _listStaff.size() ); ++staffIndex )
        {
            const StaffMember& staff           = _listStaff[static_cast<size_t>( staffIndex )];
            const bool         bStaffAvailable = staff._bHired != SW_FALSE && staff._role == role && staff._taskCustomer == RestaurantCustomer::kNoCustomer;
            if ( bStaffAvailable )
                return staffIndex;
        }
        return nullopt;
    }

    int32 RestaurantSimulation::findBestCookLevel() const
    {
        int32 bestLevel = 0;
        for ( const StaffMember& staff : _listStaff )
        {
            if ( staff._bHired != SW_FALSE && staff._role == StaffRole::Cook )
                bestLevel = MathUtil::max( bestLevel, staff._level.getLevel() );
        }
        return bestLevel;
    }

    int32 RestaurantSimulation::countStations( const hashed_string& station ) const
    {
        const StationSlot* pSlot = VectorUtil::findBy<&StationSlot::_station>( _listStation, station );
        return pSlot != nullptr ? pSlot->_count : 0;
    }

    int32 RestaurantSimulation::countCookingAt( const hashed_string& station ) const
    {
        int32 count = 0;
        for ( const KitchenOrder& order : _listOrder )
        {
            if ( order.isCooking() && order._station == station )
                ++count;
        }
        return count;
    }

    const MenuEntry* RestaurantSimulation::findMenuEntry( const hashed_string& dishID ) const
    {
        return VectorUtil::findBy<&MenuEntry::_dishID>( _listMenu, dishID );
    }

    const RecipeDef* RestaurantSimulation::findRecipe( const DishDef& dish ) const
    {
        return _pRecipeCatalog->find( dish._recipeID );
    }

    float32 RestaurantSimulation::computeDishDemand( const DishDef& dish, int64 price ) const
    {
        const float32 ratio = static_cast<float32>( price ) / static_cast<float32>( dish._basePrice );
        return MathUtil::max( RestaurantSimulationInternal::kMinDemand, 1.0f - _settings._priceElasticity * ( ratio - 1.0f ) );
    }

    int32 RestaurantSimulation::getReputation() const
    {
        return _pReputation->getValue( _settings._reputationFaction );
    }
} // namespace sw
