#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerExpedition.h"

#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>
#include <utility>

namespace sw
{
    namespace
    {
        uint32 makeDaySeed( uint32 seed, int32 dayIndex, uint32 salt )
        {
            return RandomMix::hashCoord( dayIndex, static_cast<int32>( salt ), seed );
        }
    } // namespace
} // namespace sw

namespace sw
{
    ScavengerExpedition::ScavengerExpedition()
        : _listCrew{}
        , _eventBuffer{}
        , _pCatalog{ nullptr }
        , _pWeatherCatalog{ nullptr }
        , _pThreatTable{ nullptr }
        , _quota{}
        , _facility{}
        , _indoorDirector{}
        , _outdoorDirector{}
        , _shop{}
        , _random{}
        , _pShipStorage{ nullptr }
        , _pWallet{ nullptr }
        , _pClock{ nullptr }
        , _pWeather{ nullptr }
        , _pMoon{ nullptr }
    {
    }

    const hashed_string& ScavengerExpedition::getShipAreaID()
    {
        static const hashed_string name( "ship" );
        return name;
    }

    const hashed_string& ScavengerExpedition::getOutsideAreaID()
    {
        static const hashed_string name( "outside" );
        return name;
    }

    const hashed_string& ScavengerExpedition::getScrapValueWeatherName()
    {
        static const hashed_string name( "scrapValue" );
        return name;
    }

    const hashed_string& ScavengerExpedition::getThreatWeatherName()
    {
        static const hashed_string name( "threat" );
        return name;
    }

    bool ScavengerExpedition::initialize( const ScavengerExpeditionData& data, Wallet& wallet, WorldClock& clock, WeatherState& weather, GameFlags& flags, Inventory& shipStorage, uint32 seed, int32 crewCount )
    {
        if ( crewCount < 1 )
        {
            SW_LOG_ERROR_ID( "ScavengerExpedition.ScavengerExpeditionRefusedCrewCountNeeds", "ScavengerExpedition: refused - crewCount %# (needs 1 or more)", crewCount );
            return false;
        }
        const ScavengerCatalog& catalog = data._catalog;
        _pCatalog                       = &catalog;
        _pWeatherCatalog                = &data._weatherCatalog;
        _pThreatTable                   = &data._threatTable;
        _seed                           = seed;
        _random.setSeed( seed );
        _listShipScrap.clear();
        _eventBuffer.clear();
        // 앞 원정의 잠금 해제를 거둔 뒤 새로 연다. `clear` 는 지도(위성 · 시드)와 고유 번호를 남겨, 다른 카탈로그로 다시 열면 없는 위성의 지도가 세이브에 실려 읽히지 않는다.
        _facility.clear();
        _facility = ScavengerFacility{};
        _indoorDirector.initialize( nullptr, 1u );
        _outdoorDirector.initialize( nullptr, 1u );
        _pMoon          = nullptr;
        _hoursOnMoon    = 0.0f;
        _phase          = ScavengerPhase::InOrbit;
        _bDuskAnnounced = SW_FALSE;
        _pWallet        = &wallet;
        _pClock         = &clock;
        _pWeather       = &weather;
        _facility.initialize( catalog, flags );
        _shop.initialize( data._shopCatalog, data._itemCatalog );
        _pShipStorage = &shipStorage;
        _listCrew.clear();
        _listCrew.resize( static_cast<size_t>( crewCount ) );
        _quota.initialize( catalog.getQuotaSettings() );
        _pWallet->setBalance( catalog.getCurrency(), catalog.getQuotaSettings()._startCredits );
        if ( catalog.getMoons().empty() == false )
            _pMoon = &catalog.getMoons().front();
        HealthRules crewHealthMachine;
        crewHealthMachine._maxHealth = catalog.getCrewHealth();
        for ( ScavengerCrewMember& member : _listCrew )
        {
            if ( member._healthMachine.initialize( crewHealthMachine ) == false )
                return false;
        }
        resetCrew();
        return true;
    }

    ScavengerActionResult ScavengerExpedition::routeTo( const hashed_string& moonID )
    {
        if ( _phase != ScavengerPhase::InOrbit || _pCatalog == nullptr || isEnded() )
            return ScavengerActionResult::WrongPhase;
        const ScavengerMoonDef* pMoon = _pCatalog->findMoon( moonID );
        if ( pMoon == nullptr )
            return ScavengerActionResult::UnknownMoon;
        if ( pMoon == _pMoon )
            return ScavengerActionResult::Ok;
        if ( _pWallet->trySpend( _pCatalog->getCurrency(), pMoon->_routeCost ) == false )
            return ScavengerActionResult::NotEnoughCredits;
        _pMoon = pMoon;
        pushEvent( ScavengerEvent::Kind::Routed, nullopt, pMoon->_routeCost, pMoon->_id );
        return ScavengerActionResult::Ok;
    }

    ScavengerActionResult ScavengerExpedition::land()
    {
        if ( _phase != ScavengerPhase::InOrbit || _pMoon == nullptr || isEnded() )
            return ScavengerActionResult::WrongPhase;
        const ScavengerCatalog& catalog = *_pCatalog;
        _phase                          = ScavengerPhase::Landed;
        _hoursOnMoon                    = 0.0f;
        _bDuskAnnounced                 = SW_FALSE;
        const float32 arrivalHour       = catalog.getDaySettings()._arrivalHour;
        if ( MathUtil::abs( _pClock->getHour() - arrivalHour ) > 0.01f )
            _pClock->advanceToHour( arrivalHour ); // 아침이다. 이미 지났으면 다음 날로 넘긴다
        const int32 dayIndex = getDayIndex();
        // 위성은 날씨 테이블의 계절이다. 그날의 시드로 굴린 위성 날씨를 공유 날씨에 바로 적용한다.
        WeatherState moonWeather;
        moonWeather.initialize( _pWeatherCatalog, makeDaySeed( _seed, dayIndex, 0x57u ), _pMoon->_id );
        _pWeather->forceWeather( moonWeather.getCurrent(), Duration::fromSeconds( moonWeather.getRemaining() ), true ); // 날씨 줄이 없는 표면 그대로다

        const float32 valueScale = computeWeatherValue( getScrapValueWeatherName() );
        const uint32  layoutSeed = makeDaySeed( _seed ^ _pMoon->_id.getHash(), dayIndex, 0x46u );
        if ( _facility.createLayout( catalog, *_pMoon, layoutSeed, valueScale ) == false )
            SW_LOG_WARNING_ID( "ScavengerExpedition.FacilityLayoutFailedLoad", "facility layout for '%#' failed to load", _pMoon->_id.c_str() );

        _indoorDirector.initialize( nullptr, 1u );
        _outdoorDirector.initialize( nullptr, 1u );
        if ( _pMoon->_bCompany == false )
        {
            _indoorDirector.initialize( _pThreatTable, makeDaySeed( _seed, dayIndex, 0x49u ) );
            _indoorDirector.setAllowedTags( vector<TagID>{ TagRegistry::requireNative( "Indoor" ) } );
            _outdoorDirector.initialize( _pThreatTable, makeDaySeed( _seed, dayIndex, 0x4fu ) );
            _outdoorDirector.setAllowedTags( vector<TagID>{ TagRegistry::requireNative( "Outdoor" ) } );
        }
        resetCrew();
        pushEvent( ScavengerEvent::Kind::Landed, nullopt, _facility.computeGroundValue(), _pMoon->_id );
        return ScavengerActionResult::Ok;
    }

    ScavengerActionResult ScavengerExpedition::takeOff()
    {
        if ( _phase != ScavengerPhase::Landed )
            return ScavengerActionResult::WrongPhase;
        departShip( false );
        return ScavengerActionResult::Ok;
    }

    void ScavengerExpedition::update( GameSeconds frameTime )
    {
        const float32 deltaTime     = frameTime.count();
        const bool    bNotUpdatable = _phase != ScavengerPhase::Landed || deltaTime <= 0.0f || _pCatalog == nullptr;
        if ( bNotUpdatable )
            return;
        const ScavengerDayDef& day = _pCatalog->getDaySettings();
        _hoursOnMoon += deltaTime * 24.0f / day._dayLengthSeconds.toSecondsFloat32();
        const float32 hour = day._arrivalHour + _hoursOnMoon;

        for ( ScavengerCrewMember& member : _listCrew )
        {
            if ( member.isDead() == false )
                member._healthMachine.update( frameTime );
        }
        if ( _pMoon->_bCompany == false )
        {
            const float32 threatTime = deltaTime * computeThreatScale();
            (void)_indoorDirector.update( threatTime );
            collectThreatEvents( _indoorDirector, true );
            (void)_outdoorDirector.update( threatTime );
            collectThreatEvents( _outdoorDirector, false );
        }
        if ( _bDuskAnnounced == SW_FALSE && hour >= day._duskHour )
        {
            _bDuskAnnounced = SW_TRUE;
            pushEvent( ScavengerEvent::Kind::Dusk, nullopt, 0 );
        }
        if ( hour >= day._departHour )
            departShip( true );
    }

    ScavengerActionResult ScavengerExpedition::movePlayer( int32 player, const hashed_string& areaID )
    {
        if ( _phase != ScavengerPhase::Landed )
            return ScavengerActionResult::WrongPhase;
        if ( isValidPlayer( player ) == false || _listCrew[static_cast<size_t>( player )].isDead() )
            return ScavengerActionResult::InvalidPlayer;
        ScavengerCrewMember& member = _listCrew[static_cast<size_t>( player )];
        if ( _facility.canTraverse( member._areaID, areaID ) == false )
            return ScavengerActionResult::Blocked;
        member._areaID = areaID;
        return ScavengerActionResult::Ok;
    }

    ScavengerPickupResult ScavengerExpedition::pickUp( int32 player, uint32 uid )
    {
        const bool bPickupUnavailable = _phase != ScavengerPhase::Landed || isValidPlayer( player ) == false || _listCrew[static_cast<size_t>( player )].isDead();
        if ( bPickupUnavailable )
            return ScavengerPickupResult::Unavailable;
        ScavengerCrewMember&        member = _listCrew[static_cast<size_t>( player )];
        const ScavengerPickupResult result = member._carry.evaluatePickup();
        if ( result != ScavengerPickupResult::Ok )
            return result;
        ScavengerScrap scrap;
        if ( _facility.tryTakeScrap( uid, member._areaID, scrap ) == false )
            return ScavengerPickupResult::NotFound;
        return member._carry.add( scrap );
    }

    ScavengerActionResult ScavengerExpedition::dropItem( int32 player, uint32 uid )
    {
        if ( _phase != ScavengerPhase::Landed )
            return ScavengerActionResult::WrongPhase;
        if ( isValidPlayer( player ) == false || _listCrew[static_cast<size_t>( player )].isDead() )
            return ScavengerActionResult::InvalidPlayer;
        ScavengerCrewMember& member = _listCrew[static_cast<size_t>( player )];
        ScavengerScrap       scrap;
        if ( member._carry.tryRemove( uid, scrap ) == false )
            return ScavengerActionResult::InvalidItem;
        if ( member._areaID == getShipAreaID() )
        {
            if ( scrap.isBody() )
            {
                _listCrew[static_cast<size_t>( scrap._bodyOf )]._bBodyRecovered = SW_TRUE;
                pushEvent( ScavengerEvent::Kind::BodyRecovered, scrap._bodyOf, 0 );
                return ScavengerActionResult::Ok;
            }
            scrap._day = getDayIndex();
            _listShipScrap.push_back( scrap );
            return ScavengerActionResult::Ok;
        }
        (void)_facility.placeScrap( scrap, member._areaID );
        return ScavengerActionResult::Ok;
    }

    int32 ScavengerExpedition::depositToShip( int32 player )
    {
        if ( isValidPlayer( player ) == false || _listCrew[static_cast<size_t>( player )].isDead() )
            return 0;
        ScavengerCrewMember& member = _listCrew[static_cast<size_t>( player )];
        if ( member._areaID != getShipAreaID() )
            return 0;
        int32 count = 0;
        while ( member._carry.getCount() > 0 )
        {
            const uint32 uid = member._carry.getScraps().front()._uid;
            if ( dropItem( player, uid ) != ScavengerActionResult::Ok )
                break;
            ++count;
        }
        return count;
    }

    float32 ScavengerExpedition::applyDamage( int32 player, float32 amount )
    {
        if ( _phase != ScavengerPhase::Landed || isValidPlayer( player ) == false )
            return 0.0f;
        ScavengerCrewMember& member = _listCrew[static_cast<size_t>( player )];
        if ( member.isDead() )
            return 0.0f;
        const HealthDamageResult result = member._healthMachine.applyDamage( amount );
        if ( result._bDied == SW_TRUE )
            handleDeath( player, false );
        return result._healthDamage;
    }

    void ScavengerExpedition::killPlayer( int32 player )
    {
        const bool bCannotKill = _phase != ScavengerPhase::Landed || isValidPlayer( player ) == false || _listCrew[static_cast<size_t>( player )].isDead();
        if ( bCannotKill )
            return;
        _listCrew[static_cast<size_t>( player )]._healthMachine.kill();
        handleDeath( player, false );
    }

    void ScavengerExpedition::notifyThreatDespawned( bool bIndoor, uint32 spawnID )
    {
        (void)( bIndoor ? _indoorDirector : _outdoorDirector ).notifyDespawned( spawnID );
        ( bIndoor ? _indoorDirector : _outdoorDirector ).discardEvents();
    }

    int32 ScavengerExpedition::sellAllShipScrap( ScavengerActionResult& outResult )
    {
        outResult = ScavengerActionResult::Ok;
        if ( _phase != ScavengerPhase::Landed )
        {
            outResult = ScavengerActionResult::WrongPhase;
            return 0;
        }
        if ( _pMoon == nullptr || _pMoon->_bCompany == false )
        {
            outResult = ScavengerActionResult::NotCompany;
            return 0;
        }
        const int32 credits = computeSellValue();
        _listShipScrap.clear();
        if ( credits > 0 )
        {
            _pWallet->add( _pCatalog->getCurrency(), credits );
            _quota.addFulfilled( credits );
        }
        pushEvent( ScavengerEvent::Kind::ScrapSold, nullopt, credits );
        return credits;
    }

    int32 ScavengerExpedition::computeSellValue() const
    {
        if ( _pCatalog == nullptr )
            return 0;
        const float32 rate = _pCatalog->computeBuyRate( _quota.getDaysLeft() );
        return static_cast<int32>( static_cast<float32>( computeShipValue() ) * rate );
    }

    ShopResult ScavengerExpedition::buyFromTerminal( const hashed_string& itemID, int32 count )
    {
        if ( _pCatalog == nullptr || isEnded() )
            return ShopResult::UnknownShop;
        return _shop.buy( _pCatalog->getTerminalShopID(), itemID, count, *_pWallet, *_pShipStorage );
    }

    void ScavengerExpedition::pollEvents( vector<ScavengerEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    int64 ScavengerExpedition::getCredits() const
    {
        return _pCatalog != nullptr ? _pWallet->getBalance( _pCatalog->getCurrency() ) : 0;
    }

    int32 ScavengerExpedition::computeShipValue() const
    {
        int32 total = 0;
        for ( const ScavengerScrap& scrap : _listShipScrap )
        {
            total += scrap._value;
        }
        return total;
    }

    const ScavengerCrewMember* ScavengerExpedition::findCrewMember( int32 player ) const
    {
        return isValidPlayer( player ) ? &_listCrew[static_cast<size_t>( player )] : nullptr;
    }

    int32 ScavengerExpedition::countAlive() const
    {
        int32 count = 0;
        for ( const ScavengerCrewMember& member : _listCrew )
        {
            count += member.isDead() ? 0 : 1;
        }
        return count;
    }

    float32 ScavengerExpedition::computeThreatScale() const
    {
        if ( _pMoon == nullptr )
            return 0.0f;
        return _pMoon->_risk * computeWeatherValue( getThreatWeatherName() );
    }

    float32 ScavengerExpedition::computeWeatherValue( const hashed_string& name ) const
    {
        const float32 value = _pWeather->computeValue( name );
        return value > 0.0f ? value : 1.0f;
    }

    void ScavengerExpedition::handleDeath( int32 player, bool bLeftBehind )
    {
        ScavengerCrewMember& member = _listCrew[static_cast<size_t>( player )];
        // 든 것은 그 자리에 떨어지고 시신이 남는다. 우주선 안에서 죽으면 시신은 이미 실려 있다.
        vector<ScavengerScrap> listDropped;
        member._carry.takeAll( listDropped );
        const bool bOnShip = member._areaID == getShipAreaID();
        for ( ScavengerScrap& scrap : listDropped )
        {
            if ( bOnShip && scrap.isBody() == false )
            {
                scrap._day = getDayIndex();
                _listShipScrap.push_back( scrap );
            }
            else if ( bOnShip )
            {
                _listCrew[static_cast<size_t>( scrap._bodyOf )]._bBodyRecovered = SW_TRUE;
                pushEvent( ScavengerEvent::Kind::BodyRecovered, scrap._bodyOf, 0 );
            }
            else
            {
                (void)_facility.placeScrap( scrap, member._areaID );
            }
        }
        if ( bOnShip )
        {
            member._bBodyRecovered = SW_TRUE;
        }
        else if ( bLeftBehind == false && _pCatalog != nullptr )
        {
            ScavengerScrap body;
            body._scrapID    = hashed_string( "body" );
            body._weight     = _pCatalog->getCarrySettings()._bodyWeight;
            body._bodyOf     = player;
            body._bTwoHanded = SW_TRUE;
            (void)_facility.placeScrap( body, member._areaID );
        }
        pushEvent( ScavengerEvent::Kind::PlayerDied, player, bLeftBehind ? 1 : 0 );
        const bool bAutoDepartNeeded = bLeftBehind == false && countAlive() == 0 && _phase == ScavengerPhase::Landed;
        if ( bAutoDepartNeeded )
            departShip( true ); // 모두 죽었으므로 자동으로 이륙한다
    }

    void ScavengerExpedition::departShip( bool bAuto )
    {
        _phase = ScavengerPhase::InOrbit; // 남겨진 사람의 죽음이 다시 이륙을 부르지 않도록 먼저 바꾼다
        // 우주선 안의 사람이 든 것은 실리고, 밖에 남은 사람은 죽는다.
        for ( size_t index = 0; index < _listCrew.size(); ++index )
        {
            ScavengerCrewMember& member = _listCrew[index];
            if ( member.isDead() )
                continue;
            if ( member._areaID == getShipAreaID() )
            {
                vector<ScavengerScrap> listCarried;
                member._carry.takeAll( listCarried );
                for ( ScavengerScrap& scrap : listCarried )
                {
                    if ( scrap.isBody() )
                    {
                        _listCrew[static_cast<size_t>( scrap._bodyOf )]._bBodyRecovered = SW_TRUE;
                        pushEvent( ScavengerEvent::Kind::BodyRecovered, scrap._bodyOf, 0 );
                        continue;
                    }
                    scrap._day = getDayIndex();
                    _listShipScrap.push_back( scrap );
                }
                continue;
            }
            member._healthMachine.kill();
            handleDeath( static_cast<int32>( index ), true );
        }
        pushEvent( ScavengerEvent::Kind::ShipDeparted, nullopt, bAuto ? 1 : 0 );

        const ScavengerPenaltyDef& penalty   = _pCatalog->getPenaltySettings();
        float32                    fineRatio = 0.0f;
        for ( const ScavengerCrewMember& member : _listCrew )
        {
            if ( member.isDead() )
                fineRatio += member._bBodyRecovered == SW_TRUE ? penalty._recoveredFine : penalty._deathFine;
        }
        if ( countAlive() == 0 )
            loseScrapOnWipe();
        const int64 fine        = static_cast<int64>( static_cast<float32>( getCredits() ) * MathUtil::saturate( fineRatio ) );
        const bool  bCanPayFine = fine > 0 && _pWallet->trySpend( _pCatalog->getCurrency(), fine );
        if ( bCanPayFine )
            pushEvent( ScavengerEvent::Kind::FinePaid, nullopt, static_cast<int32>( fine ) );

        int32                         overtimeBonus = 0;
        const ScavengerDeadlineResult deadline      = _quota.finishDay( _random, overtimeBonus );
        if ( deadline == ScavengerDeadlineResult::QuotaMet )
        {
            if ( overtimeBonus > 0 )
                _pWallet->add( _pCatalog->getCurrency(), overtimeBonus );
            pushEvent( ScavengerEvent::Kind::QuotaMet, nullopt, _quota.getQuota() );
        }
        else if ( deadline == ScavengerDeadlineResult::QuotaMissed )
        {
            pushEvent( ScavengerEvent::Kind::QuotaMissed, nullopt, _quota.getFulfilled() );
        }
        _pClock->advanceToHour( _pCatalog->getDaySettings()._arrivalHour ); // 다음 날 아침이다
        _shop.advanceDay();
        _facility.clear();
        _indoorDirector.initialize( nullptr, 1u );
        _outdoorDirector.initialize( nullptr, 1u );
        if ( isEnded() == false )
            resetCrew();
    }

    void ScavengerExpedition::loseScrapOnWipe()
    {
        const ScavengerPenaltyDef& penalty   = _pCatalog->getPenaltySettings();
        const int32                total     = static_cast<int32>( _listShipScrap.size() );
        int32                      loseCount = static_cast<int32>( MathUtil::ceil( static_cast<float32>( total ) * penalty._allDeadLossRatio - MathUtil::kLooseEpsilon ) );
        if ( penalty._allDeadMaxKept > 0 )
            loseCount = MathUtil::min( loseCount, MathUtil::max( 0, total - penalty._allDeadMaxKept ) );
        loseCount = MathUtil::clamp( loseCount, 0, total );
        // 잃을 것을 시드로 고른다(섞은 앞쪽). 남는 것은 실은 순서를 지킨다.
        vector<int32> listOrder;
        for ( int32 index = 0; index < total; ++index )
        {
            listOrder.push_back( index );
        }
        for ( int32 index = total - 1; index > 0; --index )
        {
            std::swap( listOrder[static_cast<size_t>( index )], listOrder[static_cast<size_t>( _random.nextInt( 0, index ) )] );
        }
        vector<uint8> listLost( static_cast<size_t>( total ), SW_FALSE );
        for ( int32 index = 0; index < loseCount; ++index )
        {
            listLost[static_cast<size_t>( listOrder[static_cast<size_t>( index )] )] = SW_TRUE;
        }
        vector<ScavengerScrap> listKept;
        for ( int32 index = 0; index < total; ++index )
        {
            if ( listLost[static_cast<size_t>( index )] == SW_FALSE )
                listKept.push_back( _listShipScrap[static_cast<size_t>( index )] );
        }
        _listShipScrap.swap( listKept );
        pushEvent( ScavengerEvent::Kind::CrewWiped, nullopt, loseCount );
    }

    void ScavengerExpedition::resetCrew()
    {
        if ( _pCatalog == nullptr )
            return;
        for ( ScavengerCrewMember& member : _listCrew )
        {
            member._healthMachine.reset(); // 설정(최대 체력)은 initialize 가 이미 범위를 보고 받았다
            member._carry.initialize( _pCatalog->getCarrySettings() );
            member._areaID         = getShipAreaID();
            member._bBodyRecovered = SW_FALSE;
        }
    }

    void ScavengerExpedition::collectThreatEvents( SpawnDirector& director, bool bIndoor )
    {
        for ( const SpawnEvent& spawn : director.takeEvents() )
        {
            if ( spawn._kind != SpawnEvent::Kind::Spawned )
                continue;
            ScavengerEvent event;
            event._kind    = ScavengerEvent::Kind::ThreatSpawned;
            event._id      = spawn._entryID;
            event._value   = static_cast<int32>( spawn._spawnID );
            event._bIndoor = bIndoor ? SW_TRUE : SW_FALSE;
            _eventBuffer.push( event );
        }
    }

    void ScavengerExpedition::pushEvent( ScavengerEvent::Kind kind, optional<int32> player, int32 value, const hashed_string& id )
    {
        ScavengerEvent event;
        event._kind   = kind;
        event._player = std::move( player );
        event._value  = value;
        event._id     = id;
        _eventBuffer.push( event );
    }

    int32 ScavengerExpedition::getDayIndex() const
    {
        return _pClock != nullptr ? _pClock->getDay() : 0;
    }

    void ScavengerExpedition::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr ) == false )
            return;
        io.reflected( *this ); // 우주선 고철 · 시드 · 내린 시간 · 단계 · 해 질 녘 알림
        io.expect( static_cast<uint32>( _listCrew.size() ) );
        if ( io.isOk() == false )
            return;
        const int32 crewCount = static_cast<int32>( _listCrew.size() );
        for ( ScavengerCrewMember& member : _listCrew )
        {
            io.value( member._healthMachine );
            io.value( member._carry );
            io.value( member._areaID );
            io.flag( member._bBodyRecovered );
        }
        io.reference( _pMoon, [this]( const hashed_string& moonID )
        { return _pCatalog->findMoon( moonID ); } );
        io.value( _random );
        // 내린 시간이 NaN 이면 자정 비교가 늘 거짓이라 우주선이 뜨지 않는다 — 바닥 · NaN 은 칸이 거절하고, 내린 단계의 위성만 손으로 본다
        if ( io.check( _phase != ScavengerPhase::Landed || _pMoon != nullptr ) == false )
            return;
        // 위협 감독은 내려 있는 동안만 테이블을 가진다(궤도와 회사에서는 비어 있다). 같은 테이블로 열고 나머지를 읽는다.
        if ( io.isReading() )
        {
            const bool bThreatActive = _phase == ScavengerPhase::Landed && _pMoon->_bCompany == false;
            _indoorDirector.initialize( bThreatActive ? _pThreatTable : nullptr, 1u );
            _outdoorDirector.initialize( bThreatActive ? _pThreatTable : nullptr, 1u );
        }
        io.value( _quota );
        io.value( _facility );
        io.value( _indoorDirector );
        io.value( _outdoorDirector );
        io.value( _shop );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 시신 번호는 나중에 `_listCrew` 를 그대로 가리킨다. 사람 수 밖이면 시신을 싣는 순간 범위 밖을 쓴다.
        const auto validateBodies = [&]( const vector<ScavengerScrap>& listScrap )
        {
            for ( const ScavengerScrap& scrap : listScrap )
            {
                io.check( scrap._bodyOf < crewCount );
            }
        };
        validateBodies( _listShipScrap );
        validateBodies( _facility.getGroundScrap() );
        for ( const ScavengerCrewMember& member : _listCrew )
        {
            validateBodies( member._carry.getScraps() );
        }
        _eventBuffer.clear();
    }

} // namespace sw
