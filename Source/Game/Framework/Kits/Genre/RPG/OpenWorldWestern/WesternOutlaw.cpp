#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternOutlaw.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternStore.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct WesternOutlawInternal
        {
            static constexpr int32   kCentsPerDollar = 100;
            static constexpr float64 kHoursPerDay    = 24.0;
            static constexpr int32   kMaxFouling     = 100;

            static float64 readClockHours( const WorldClock& clock ) { return static_cast<float64>( clock.getDay() ) * kHoursPerDay + static_cast<float64>( clock.getHour() ); }

            /** @brief 종류마다 갇힌 동안에도 되는지입니다(목록 `SW_WESTERN_INTERACTION_KIND_LIST` 의 셋째 칸, 종류 번호 차례). */
            static constexpr bool kArrAllowedInCell[] = {
#define SW_WESTERN_INTERACTION_ALLOWED_IN_CELL( id, componentID, bAllowedInCell ) bAllowedInCell,
                SW_WESTERN_INTERACTION_KIND_LIST( SW_WESTERN_INTERACTION_ALLOWED_IN_CELL )
#undef SW_WESTERN_INTERACTION_ALLOWED_IN_CELL
            };

            /** @brief 갇힌 동안에도 되는 행동이면 true 입니다. 열거 밖 값은 false 입니다. */
            static constexpr bool isAllowedInCell( WesternInteractionKind kind )
            {
                return static_cast<size_t>( kind ) < SW_COUNT_OF( kArrAllowedInCell ) && kArrAllowedInCell[static_cast<size_t>( kind )];
            }
        };
    } // namespace

    WesternOutlaw::WesternOutlaw( const WesternCatalog& catalog, const ItemCatalog& items, const LootCatalog* pLoot, Wallet& wallet, ReputationState& reputation, WorldClock& clock, GameFlags& flags,
                                  WeatherState& weather, Inventory* pInventory, const hashed_string& regionID, float32 regionBaseTemperature, const AIPerceptionSettings& sight,
                                  WesternSurvival&& survival )
        : _honor{ catalog, reputation }
        , _law{ catalog.getLawCatalog() }
        , _custody{ catalog.getLawCatalog() }
        , _lawEventBuffer{}
        , _survival{ std::move( survival ) }
        , _sight{ sight, nullptr }
        , _pWallet{ &wallet }
        , _pReputation{ &reputation }
        , _pClock{ &clock }
        , _pFlags{ &flags }
        , _pWeather{ &weather }
        , _pInventory{ pInventory }
        , _regionID{ regionID }
        , _pCatalog{ &catalog }
        , _pItemCatalog{ &items }
        , _pLoot{ pLoot }
        , _regionBaseTemperature{ regionBaseTemperature }
        , _bClockSeen{ SW_FALSE }
    {
    }

    optional<WesternOutlaw> WesternOutlaw::make( const WesternCatalog& catalog, const ItemCatalog& items, const LootCatalog* pLoot, Wallet& wallet, ReputationState& reputation, WorldClock& clock,
                                                 GameFlags& flags, WeatherState& weather, Inventory* pInventory, const hashed_string& regionID, float32 regionBaseTemperature,
                                                 const AIPerceptionSettings& sight )
    {
        if ( catalog.getLawCatalog().findRegion( regionID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternOutlaw.RegionNotInCatalog", "[Western] region '%#' is not in the western catalog", regionID.c_str() );
            return nullopt;
        }
        const WesternAnimalDef* const pLootAnimal      = catalog.findAnimalWithLoot();
        const bool                    bLootSinkMissing = pLoot == nullptr || pInventory == nullptr;
        if ( pLootAnimal != nullptr && bLootSinkMissing )
        {
            SW_LOG_ERROR_ID( "WesternOutlaw.LootWithoutCatalogOrBag", "[Western] animal '%#' names loot table '%#' but the outlaw has no loot catalog or bag - the outlaw does not start", pLootAnimal->_id.c_str(),
                             pLootAnimal->_lootTable.c_str() );
            return nullopt;
        }
        optional<WesternSurvival> survival = WesternSurvival::make( catalog, items );
        if ( survival.has_value() == false )
            return nullopt; // 까닭은 생존이 남겼다
        return WesternOutlaw{ catalog, items, pLoot, wallet, reputation, clock, flags, weather, pInventory, regionID, regionBaseTemperature, sight, std::move( *survival ) };
    }

    void WesternOutlaw::relinkCatalog( const WesternCatalog& catalog, const ItemCatalog& items )
    {
        _pCatalog     = &catalog;
        _pItemCatalog = &items;
        _honor        = WesternHonor{ catalog, *_pReputation };
    }

    float32 WesternOutlaw::computeAirTemperature() const
    {
        return WesternSurvival::computeAirTemperature( *_pWeather, _regionBaseTemperature );
    }

    int64 WesternOutlaw::getMoney() const
    {
        return _pWallet->getBalance( _pCatalog->getCurrency() );
    }

    void WesternOutlaw::update( GameSeconds frameTime, bool bMounted )
    {
        using Internal           = WesternOutlawInternal;
        const float64 clockHours = Internal::readClockHours( *_pClock );
        const float64 lastHours  = _bClockSeen == SW_TRUE ? _lastClockHours : clockHours;
        const float32 gameHours  = clockHours > lastHours ? static_cast<float32>( clockHours - lastHours ) : 0.0f; // 불러온 시계가 뒤로 가도 시간을 되돌리지 않는다
        const int32   dayCount   = static_cast<int32>( clockHours / Internal::kHoursPerDay ) - static_cast<int32>( lastHours / Internal::kHoursPerDay );
        _lastClockHours          = clockHours;
        _bClockSeen              = SW_TRUE;
        _frameGameHours          = gameHours;
        _frameDayCount           = dayCount;
        _frameMountDamage        = 0.0f;

        _survival.update( frameTime, MathUtil::max( 0.0f, gameHours - _fedHours ), computeAirTemperature() );
        _fedHours = 0.0f;
        // 쏘는 추적 단계의 보안관이 보는 동안 총알은 탄 말이 있으면 말이, 없으면 기수의 체력 코어가 맞는다(보는지는 디렉터가 프레임마다 `updateSeenByLaw` 로 알린다).
        const LawPursuitDef* const pPursuit      = _law.findPursuit( _regionID );
        const bool                 bShootOnSight = pPursuit != nullptr && pPursuit->_bShootOnSight;
        if ( bShootOnSight && _law.isSeenByLaw( _regionID ) )
        {
            const float32 shot = _pCatalog->getSurvival()._shotDamagePerSecond * frameTime.count();
            if ( bMounted )
                _frameMountDamage = shot;
            else
                _survival.setCore( WesternCore::Health, _survival.getCore( WesternCore::Health ) - shot );
        }
        for ( WesternCarcass& carcass : _listCarcass )
        {
            WesternCarcass::ageCarcass( carcass, gameHours );
        }
        // 썩은 사체는 손질도 팔기도 거절되므로 버린다(RDR2 도 썩은 사체는 사라진다). 남기면 사체 수 · HUD · 저장에 영원히 남는다.
        VectorUtil::removeIf( _listCarcass, [this]( const WesternCarcass& carcass )
        { return WesternCarcass::isRotten( *_pCatalog, carcass ); } );
        _law.update( frameTime );
        for ( int32 dayIndex = 0; dayIndex < dayCount; ++dayIndex )
        {
            _law.advanceDay();
        }
        if ( dayCount > 0 )
            payIncome();
        logLawEvents();
        _honor.applyDialogueFlags( *_pFlags );
    }

    int32 WesternOutlaw::getDay() const
    {
        return _pClock->getDay();
    }

    bool WesternOutlaw::surrender()
    {
        return _custody.arrest( kPlayerPrisoner, _regionID, _law ) > 0 && _custody.imprison( kPlayerPrisoner );
    }

    bool WesternOutlaw::serveSentence()
    {
        using Internal                   = WesternOutlawInternal;
        constexpr float32 kMinutesPerDay = static_cast<float32>( constant::time::kSecondsPerDay / constant::time::kSecondsPerMinute );
        const int32       days           = _custody.getRemainingDays( kPlayerPrisoner );
        if ( days <= 0 )
            return false;
        if ( _bClockSeen == SW_FALSE ) // 첫 `update` 전이면 여기서 시계를 잡아야 다음 `update` 가 형기를 흐른 시간으로 센다
        {
            _lastClockHours = Internal::readClockHours( *_pClock );
            _bClockSeen     = SW_TRUE;
        }
        // 시계만 넘긴다. 사체 · 현상금 · 가게 재입고 · 흔적 · 말은 다음 `update` 가 잠과 같은 길로 흘리고, 감옥은 먹여 주므로 그 몫만 코어에서 뺀다.
        _pClock->advanceMinutes( static_cast<float32>( days ) * kMinutesPerDay );
        (void)_custody.serveDays( kPlayerPrisoner, days );
        _fedHours += static_cast<float32>( days ) * static_cast<float32>( Internal::kHoursPerDay );
        return true;
    }

    bool WesternOutlaw::performInteraction( const WesternInteraction& deed, const vector<LawWitness>& listCandidate, WesternStore* pStore )
    {
        const bool bJailed = _custody.findStage( kPlayerPrisoner ) != CustodyPhase::Free;
        if ( bJailed && WesternOutlawInternal::isAllowedInCell( deed._kind ) == false )
            return false;
        switch ( deed._kind )
        {
            case WesternInteractionKind::Crime:
            {
                return commitCrime( deed, listCandidate );
            }
            case WesternInteractionKind::HonorAction:
            {
                if ( _pCatalog->findHonorAction( deed._id ) == nullptr )
                    return false;
                (void)_honor.applyAction( deed._id );
                return true;
            }
            case WesternInteractionKind::Hunt:
            {
                return hunt( deed );
            }
            case WesternInteractionKind::Skin:
            {
                return skinCarcasses();
            }
            case WesternInteractionKind::SellPelts:
            {
                return sellPelts();
            }
            case WesternInteractionKind::SellCarcasses:
            {
                return sellCarcasses();
            }
            case WesternInteractionKind::PayBounty:
            {
                return _law.payBounty( _regionID, *_pWallet ) == LawPayResult::Ok;
            }
            case WesternInteractionKind::Eat:
            {
                return _survival.eat( deed._id );
            }
            case WesternInteractionKind::ChangeClothes:
            {
                if ( _survival.setClothing( vector<hashed_string>{ deed._id } ) == false )
                    return false;
                _law.setDisguised( true );
                return true;
            }
            case WesternInteractionKind::SilenceWitness:
            {
                // 입막음은 지울 신고가 있을 때만 값을 치른다(신고 전의 목격자를 위협하는 것이다).
                if ( _pCatalog->findHonorAction( deed._id ) == nullptr || _law.silenceWitness( deed._targetID ) == false )
                    return false;
                (void)_honor.applyAction( deed._id );
                return true;
            }
            case WesternInteractionKind::Surrender:
            {
                if ( surrender() == false )
                    return false;
                if ( pStore != nullptr )
                    (void)pStore->performInteraction( WesternInteractionKind::ReturnGoods, hashed_string{} ); // 갇힌 채로는 절도가 성립하지 않으므로 장바구니를 비운다
                return true;
            }
            case WesternInteractionKind::ServeSentence:
            {
                return serveSentence();
            }
            case WesternInteractionKind::PayBail:
            {
                return _custody.payBail( kPlayerPrisoner, *_pWallet ) == CustodyBailResult::Ok;
            }
            case WesternInteractionKind::Escape:
            {
                if ( _custody.escape( kPlayerPrisoner, _law ) == false )
                    return false;
                _sighting = deed._position; // 탈옥은 목격 없이 법이 바로 안다(경보와 같다)
                return true;
            }
            case WesternInteractionKind::CleanWeapon:
            {
                return cleanWeapons();
            }
            case WesternInteractionKind::BuyProperty:
            {
                return buyProperty( deed._id );
            }
            case WesternInteractionKind::PickGoods:
            case WesternInteractionKind::ReturnGoods:
            case WesternInteractionKind::Checkout:
            case WesternInteractionKind::Cargo:
            {
                return pStore != nullptr && pStore->performInteraction( deed._kind, deed._id );
            }
        }
        return false;
    }

    void WesternOutlaw::updateSeenByLaw( const float3& position, const vector<LawWitness>& listCandidate )
    {
        _law.updateSeenByLaw( _regionID, position, listCandidate, _sight );
        if ( _law.isSeenByLaw( _regionID ) )
            _sighting = position;
    }

    bool WesternOutlaw::commitCrime( const WesternInteraction& deed, const vector<LawWitness>& listCandidate )
    {
        const bool   bAlarm     = deed._bAlarm == SW_TRUE;
        bool         bKnown     = bAlarm;
        const uint32 incidentID = bAlarm ? _law.reportCrime( deed._id, _regionID ) : _law.commitCrime( deed._id, _regionID, deed._position, listCandidate, _sight, _survival.isMasked(), &bKnown );
        if ( incidentID == 0 )
            return false;
        if ( bKnown )
            _sighting = deed._position;      // 아무도 못 본 범죄는 자리를 남기지 않는다
        (void)_honor.applyCrime( deed._id ); // 명예는 목격과 상관없이 바뀐다(양심의 문제다)
        return true;
    }

    bool WesternOutlaw::hunt( const WesternInteraction& deed )
    {
        if ( _pCatalog->findAnimal( deed._id ) == nullptr )
            return false;
        WesternKill kill;
        kill._animalID                      = deed._id;
        kill._weaponID                      = deed._weapon;
        kill._zoneID                        = deed._zone;
        kill._hitCount                      = deed._hitCount;
        WesternCarcass              carcass = WesternCarcass::makeCarcass( *_pCatalog, *_pItemCatalog, kill );
        const WesternWeaponCareDef& care    = _pCatalog->getWeaponCare();
        if ( deed._weapon.empty() == false && care._foulPerShot > 0 )
        {
            // 이번 사냥은 쏘기 전의 상태로 잡는다 — 때는 쏜 뒤에 쌓인다
            int32& fouling = NamedCount::edit( _listFouling, deed._weapon );
            if ( fouling >= care._dirtyAt )
                carcass._stars = MathUtil::max( 0, carcass._stars - care._starPenalty );
            const int32 shotCount = MathUtil::clamp( deed._hitCount, 1, WesternOutlawInternal::kMaxFouling );
            fouling               = MathUtil::min( WesternOutlawInternal::kMaxFouling, fouling + care._foulPerShot * shotCount );
        }
        // 사체를 옮기는 규칙이면 잡은 자리에 남는다 — 행동 자리가 꺼내 사체 몸에 넘기고, 말에 실어야 가진 것이 된다(`loadCarcass`).
        if ( _pCatalog->findHaul() != nullptr )
            _droppedCarcass = carcass;
        else
            _listCarcass.push_back( carcass );
        return true;
    }

    bool WesternOutlaw::loadCarcass( const WesternCarcass& carcass )
    {
        const WesternHaulDef* const pHaul  = _pCatalog->findHaul();
        const bool                  bKnown = _pCatalog->findAnimal( carcass._animalID ) != nullptr;
        const bool                  bRoom  = pHaul != nullptr && getCarcassCount() < pHaul->_capacity;
        if ( bKnown == false || bRoom == false )
            return false;
        _listCarcass.push_back( carcass );
        return true;
    }

    int32 WesternOutlaw::getWorstFouling() const
    {
        int32 worst = 0;
        for ( const NamedCount& entry : _listFouling )
        {
            worst = MathUtil::max( worst, entry._count );
        }
        return worst;
    }

    bool WesternOutlaw::cleanWeapons()
    {
        const int32 cost = _pCatalog->getWeaponCare()._cleanCost;
        if ( getWorstFouling() <= 0 || _pWallet->trySpend( _pCatalog->getCurrency(), cost ) == false )
            return false;
        _listFouling.clear();
        return true;
    }

    bool WesternOutlaw::buyProperty( const hashed_string& id )
    {
        const WesternBusinessDef* const pBusiness = _pCatalog->findBusiness( id );
        if ( pBusiness == nullptr || VectorUtil::findBy<&NamedCount::_id>( _listProperty, id ) != nullptr )
            return false;
        if ( pBusiness->_owner.empty() == false && pBusiness->_owner != _protagonist )
            return false;
        if ( _pWallet->trySpend( _pCatalog->getCurrency(), pBusiness->_price ) == false )
            return false;
        NamedCount::edit( _listProperty, id ) = getDay();
        return true;
    }

    void WesternOutlaw::payIncome()
    {
        const int32 today = getDay();
        for ( NamedCount& owned : _listProperty )
        {
            const WesternBusinessDef* const pBusiness = _pCatalog->findBusiness( owned._id );
            if ( pBusiness == nullptr )
                continue; // 다시 읽은 카탈로그에서 빠진 사업은 수입이 없다
            const int32 periodCount = ( today - owned._count ) / pBusiness->_periodDays;
            if ( periodCount <= 0 )
                continue;
            owned._count += periodCount * pBusiness->_periodDays;
            (void)_pWallet->add( _pCatalog->getCurrency(), static_cast<int64>( periodCount ) * pBusiness->_income );
        }
    }

    bool WesternOutlaw::switchProtagonist( const hashed_string& id )
    {
        const bool bSamePerson = id.empty() || id == _protagonist;
        const bool bHeld       = getWantedLevel() > 0 || _custody.findStage( kPlayerPrisoner ) != CustodyPhase::Free;
        const bool bBusy       = bHeld || _survival.isSlowAimActive();
        if ( bSamePerson || bBusy )
            return false;
        _protagonist = id;
        return true;
    }

    bool WesternOutlaw::skinCarcasses()
    {
        bool          bSkinned = false;
        ItemStackList listItem;
        // 사체의 전리품 테이블(고기 · 깃털)을 굴려 빌린 가방에 넣는다(RDR2 의 손질 → 가방과 같다).
        // 굴림 차례(뒤에서부터)가 결정적 결과이므로 그대로 두고, 손질한 사체는 표시했다가 한 번에 뺀다.
        vector<uint8> listSkinned( _listCarcass.size(), 0 );
        for ( size_t carcassIndex = _listCarcass.size(); carcassIndex > 0; --carcassIndex )
        {
            WesternPelt pelt;
            if ( WesternCarcass::skin( *_pCatalog, _listCarcass[carcassIndex - 1], _pInventory != nullptr ? _pLoot : nullptr, _random, pelt, listItem ) == false )
                continue;
            _listPelt.push_back( pelt );
            listSkinned[carcassIndex - 1] = 1;
            bSkinned                      = true;
        }
        VectorUtil::removeMarked( _listCarcass, listSkinned );
        for ( const ItemStack& stack : listItem.getItems() )
        {
            const int32 added = _pInventory->addItem( stack._itemID, stack._count );
            if ( added < stack._count )
                SW_LOG_WARNING_ID( "WesternOutlaw.BagFull", "[Western] the bag is full - %# of '%#' from skinning left behind", stack._count - added, stack._itemID.c_str() );
        }
        return bSkinned;
    }

    bool WesternOutlaw::sellPelts()
    {
        if ( _listPelt.empty() )
            return false;
        int32 cents = 0;
        for ( const WesternPelt& pelt : _listPelt )
        {
            cents += WesternCarcass::computePeltPrice( *_pCatalog, pelt );
        }
        payCents( cents );
        _listPelt.clear();
        return true;
    }

    bool WesternOutlaw::sellCarcasses()
    {
        if ( _listCarcass.empty() )
            return false;
        int32 cents = 0;
        for ( const WesternCarcass& carcass : _listCarcass )
        {
            cents += WesternCarcass::computeCarcassPrice( *_pCatalog, carcass );
        }
        payCents( cents );
        _listCarcass.clear();
        return true;
    }

    void WesternOutlaw::payCents( int32 cents )
    {
        using Internal = WesternOutlawInternal;
        // 할인 비율만큼 값을 더 쳐준다(음수 할인이면 깎는다). 값이 뒤집히지 않게 0 아래로는 내리지 않는다.
        // 남은 센트는 이미 배율을 받은 값이라 배율 뒤에 더한다. 앞에 더하면 팔 때마다 다시 곱해져 돈이 생기거나 사라진다.
        const float32 honorBonus = MathUtil::max( 0.0f, 2.0f - _honor.computePriceScale() );
        const int32   paid       = _centsCarry + MathUtil::roundToInt<int32>( static_cast<float32>( cents ) * honorBonus );
        const int32   dollars    = paid / Internal::kCentsPerDollar;
        _centsCarry              = paid - dollars * Internal::kCentsPerDollar;
        if ( dollars > 0 )
            _pWallet->add( _pCatalog->getCurrency(), dollars );
    }

    void WesternOutlaw::logLawEvents()
    {
        vector<LawEvent> listEvent;
        _law.pollEvents( listEvent );
        for ( const LawEvent& lawEvent : listEvent )
        {
            _lawEventBuffer.push( lawEvent );
            switch ( lawEvent._kind )
            {
                case LawEvent::Kind::Reported:
                {
                    SW_LOG_INFO_ID( "WesternOutlaw.CrimeReported", "[Western] %# was reported in %# - bounty %#", lawEvent._crimeID.c_str(), lawEvent._regionID.c_str(), lawEvent._value );
                    break;
                }
                case LawEvent::Kind::WantedRaised:
                {
                    SW_LOG_INFO_ID( "WesternOutlaw.WantedRaised", "[Western] wanted level %# in %#", lawEvent._value, lawEvent._regionID.c_str() );
                    break;
                }
                case LawEvent::Kind::WantedLowered:
                {
                    SW_LOG_INFO_ID( "WesternOutlaw.WantedLowered", "[Western] the law lost the trail - wanted level %# in %#", lawEvent._value, lawEvent._regionID.c_str() );
                    break;
                }
                case LawEvent::Kind::BountyPaid:
                {
                    SW_LOG_INFO_ID( "WesternOutlaw.BountyPaid", "[Western] paid a bounty of %# in %#", lawEvent._value, lawEvent._regionID.c_str() );
                    break;
                }
                case LawEvent::Kind::Witnessed:
                case LawEvent::Kind::Unwitnessed:
                case LawEvent::Kind::ReportPrevented:
                case LawEvent::Kind::PursuitChanged:
                case LawEvent::Kind::Count:
                {
                    break;
                }
            }
        }
    }

    void WesternOutlaw::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            optional<WesternSurvival> survival = WesternSurvival::make( *_pCatalog, *_pItemCatalog );
            if ( io.validate( survival.has_value() ) == false )
                return;
            _law      = LawState{ _pCatalog->getLawCatalog() };
            _custody  = CustodyState{ _pCatalog->getLawCatalog() };
            _survival = std::move( *survival );
            _sighting.reset(); // 복원 전에 본 자리는 버린다
            _droppedCarcass.reset();
        }
        // 법 · 구금 · 생존(위에서 카탈로그로 새로 연 것에 제자리로 읽는다, 카탈로그 검사는 각 형식의 `validateRead`) · 사체 · 가죽 · 센트와 전리품 난수 · 지난 `update` 의 시계와 그 뒤의 형기 시간. 난수 · 시계를 빼면 읽은 판이 다음 손질에서 다른 전리품을 굴리고, 마지막 `update` 뒤 흐른 시계 시간을 잃는다(결정성 테스트가 잡았다)
        io.reflected( *this );
        if ( io.isOk() )
        {
            _survival.remapObjectIDs( io ); // 데드아이 표시
            _law.remapObjectIDs( io );      // 신고 대기의 목격자
        }
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const WesternCarcass& carcass : _listCarcass )
        {
            io.validate( _pCatalog->findAnimal( carcass._animalID ) != nullptr ); // 카탈로그 검사만 손으로
        }
        for ( const WesternPelt& pelt : _listPelt )
        {
            io.validate( _pCatalog->findAnimal( pelt._animalID ) != nullptr );
        }
        for ( const NamedCount& owned : _listProperty )
        {
            io.validate( _pCatalog->findBusiness( owned._id ) != nullptr );
        }
    }

    WesternHonor::WesternHonor( const WesternCatalog& catalog, ReputationState& reputation )
        : _pReputation{ &reputation }
        , _pCatalog{ &catalog }
    {
    }

    int32 WesternHonor::applyAction( const hashed_string& actionID )
    {
        const WesternHonorActionDef* pAction = _pCatalog->findHonorAction( actionID );
        return pAction != nullptr ? changeValue( pAction->_delta ) : 0;
    }

    int32 WesternHonor::applyCrime( const hashed_string& crimeID )
    {
        const LawCrimeDef* pCrime = _pCatalog->getLawCatalog().findCrime( crimeID );
        return pCrime != nullptr ? changeValue( pCrime->_reputation ) : 0;
    }

    int32 WesternHonor::changeValue( int32 delta )
    {
        return _pReputation->changeValue( hashed_string( WesternCatalog::kHonorFactionID ), delta );
    }

    int32 WesternHonor::getValue() const
    {
        return _pReputation->getValue( hashed_string( WesternCatalog::kHonorFactionID ) );
    }

    hashed_string WesternHonor::getTierName() const
    {
        return _pReputation->getTierName( hashed_string( WesternCatalog::kHonorFactionID ) );
    }

    const WesternHonorTierDef* WesternHonor::findTier() const
    {
        return _pCatalog->findHonorTier( getTierName() );
    }

    float32 WesternHonor::computePriceScale() const
    {
        const WesternHonorTierDef* pTier = findTier();
        return pTier != nullptr ? MathUtil::max( 0.0f, 1.0f - pTier->_shopDiscount ) : 1.0f;
    }

    void WesternHonor::applyDialogueFlags( GameFlags& inoutFlags ) const
    {
        const hashed_string current = getTierName();
        const FactionDef*   pHonor  = _pCatalog->getHonorReputation().find( WesternCatalog::getHonorFactionKey() );
        if ( pHonor == nullptr )
            return;
        for ( const ReputationTier& tier : pHonor->_listTier )
        {
            const WesternHonorTierDef* pEffect = _pCatalog->findHonorTier( tier._name );
            if ( pEffect == nullptr || pEffect->_dialogueFlag.isValid() == false )
                continue;
            if ( tier._name == current )
                inoutFlags.setFlag( pEffect->_dialogueFlag, 1 );
            else
                (void)inoutFlags.clearFlag( pEffect->_dialogueFlag );
        }
    }
} // namespace sw
