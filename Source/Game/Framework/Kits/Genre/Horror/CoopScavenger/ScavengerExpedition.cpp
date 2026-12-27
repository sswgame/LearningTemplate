#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerExpedition.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include <algorithm>
#include <utility>

namespace sw
{
    namespace
    {
        constexpr uint32  kWeatherSeedSalt      = 0x57u; ///< 하루 씨앗에서 갈래마다 다른 난수를 내는 값 — 날씨('W') · 시설 배치('F') · 실내 위협('I') · 실외 위협('O')
        constexpr uint32  kLayoutSeedSalt       = 0x46u;
        constexpr uint32  kIndoorSeedSalt       = 0x49u;
        constexpr uint32  kOutdoorSeedSalt      = 0x4fu;
        constexpr float32 kArrivalHourTolerance = 0.01f;
        constexpr float32 kScavengerHoursPerDay = 24.0f;

        uint32 makeDaySeed( uint32 seed, int32 dayIndex, uint32 salt )
        {
            return RandomMix::hashCoord( dayIndex, static_cast<int32>( salt ), seed );
        }

        /** @brief 이름 전부를 한 번에 intern 해 두는 표입니다(`hashed_string` 은 intern 표 번호라 constexpr 이 못 된다. 초기화 가드는 `get` 하나). */
        struct ScavengerExpeditionNames
        {
            hashed_string _scrapValue{ "scrapValue" };
            hashed_string _threat{ "threat" };

            static const ScavengerExpeditionNames& get()
            {
                static const ScavengerExpeditionNames s_names{};
                return s_names;
            }
        };
    } // namespace

    ScavengerExpedition::ScavengerExpedition( const ScavengerExpeditionData& data, Wallet& wallet, WorldClock& clock, WeatherState& weather, GameFlags& flags, Inventory& shipStorage, uint32 seed, int32 crewCount )
        : _listCrew{}
        , _eventBuffer{}
        , _pCatalog{ &data._catalog }
        , _pWeatherCatalog{ &data._weatherCatalog }
        , _pThreatTable{ &data._threatTable }
        , _indoorDirector{}
        , _outdoorDirector{}
        , _pShipStorage{ &shipStorage }
        , _pWallet{ &wallet }
        , _pClock{ &clock }
        , _pWeather{ &weather }
        , _pMoon{ nullptr }
        , _seed{ seed }
        , _facility{ data._catalog, flags }
        , _shop{ data._shopCatalog, data._itemCatalog }
    {
        _random.setSeed( seed );
        _indoorDirector.initialize( nullptr, 1u );
        _outdoorDirector.initialize( nullptr, 1u );
        _listCrew.resize( static_cast<size_t>( crewCount ) );
        _quota.initialize( data._catalog.getQuotaSettings() );
        if ( data._catalog.getMoons().empty() == false )
            _pMoon = &data._catalog.getMoons().front();
    }

    const hashed_string& ScavengerExpedition::getScrapValueWeatherName()
    {
        return ScavengerExpeditionNames::get()._scrapValue;
    }

    const hashed_string& ScavengerExpedition::getThreatWeatherName()
    {
        return ScavengerExpeditionNames::get()._threat;
    }

    optional<ScavengerExpedition> ScavengerExpedition::make( const ScavengerExpeditionData& data, Wallet& wallet, WorldClock& clock, WeatherState& weather, GameFlags& flags, Inventory& shipStorage, uint32 seed, int32 crewCount )
    {
        if ( crewCount < 1 )
        {
            SW_LOG_ERROR_ID( "ScavengerExpedition.ScavengerExpeditionRefusedCrewCountNeeds", "ScavengerExpedition: refused - crewCount %# (needs 1 or more)", crewCount );
            return nullopt;
        }
        // 없는 배율은 1 로 읽혀, 이름을 잘못 적은 날씨가 말없이 보통 날씨가 된다
        for ( const WeatherDef& weatherDef : data._weatherCatalog.getAll() )
        {
            for ( const hashed_string& valueName : { getScrapValueWeatherName(), getThreatWeatherName() } )
            {
                if ( weatherDef._values.getValue( valueName ) > 0.0f )
                    continue;
                SW_LOG_ERROR_ID( "ScavengerExpedition.WeatherValueMissing", "[Scavenger] 날씨 '%#' 의 값 '%#' 이 없거나 0 이하입니다 - 배율을 0 보다 크게 적으세요", weatherDef._id.c_str(), valueName.c_str() );
                return nullopt;
            }
        }
        const ScavengerCatalog& catalog = data._catalog;
        ScavengerExpedition     expedition( data, wallet, clock, weather, flags, shipStorage, seed, crewCount );
        HealthRules             crewHealthMachine;
        crewHealthMachine._maxHealth = catalog.getCrewHealth();
        for ( ScavengerCrewMember& member : expedition._listCrew )
        {
            if ( member._healthStateMachine.initialize( crewHealthMachine ) == false )
                return nullopt;
        }
        wallet.setBalance( catalog.getCurrency(), catalog.getQuotaSettings()._startCredits );
        expedition.resetCrew();
        return optional<ScavengerExpedition>( std::move( expedition ) );
    }

    ScavengerActionResult ScavengerExpedition::routeTo( const hashed_string& moonID )
    {
        if ( _phase != ScavengerPhase::InOrbit || isMatchEnded() )
            return ScavengerActionResult::WrongPhase;
        const ScavengerMoonDef* pMoon = _pCatalog->findMoon( moonID );
        if ( pMoon == nullptr )
            return ScavengerActionResult::UnknownMoon;
        if ( pMoon == _pMoon )
            return ScavengerActionResult::Ok;
        if ( _pWallet->trySpend( _pCatalog->getCurrency(), pMoon->_routeCost ) == false )
            return ScavengerActionResult::NotEnoughCredits;
        _pMoon = pMoon;
        pushEvent( ScavengerEvent::Type::Routed, nullopt, pMoon->_routeCost, pMoon->_id );
        return ScavengerActionResult::Ok;
    }

    ScavengerActionResult ScavengerExpedition::land()
    {
        const bool bOverMoon = _phase == ScavengerPhase::InOrbit && _pMoon != nullptr;
        if ( bOverMoon == false || isMatchEnded() )
            return ScavengerActionResult::WrongPhase;
        const ScavengerCatalog& catalog = *_pCatalog;
        _phase                          = ScavengerPhase::Landed;
        _hoursOnMoon                    = 0.0f;
        _bDuskAnnounced                 = SW_FALSE;
        const float32 arrivalHour       = catalog.getDaySettings()._arrivalHour;
        if ( MathUtil::abs( _pClock->getHour() - arrivalHour ) > kArrivalHourTolerance )
            _pClock->advanceToHour( arrivalHour ); // 아침이다. 이미 지났으면 다음 날로 넘긴다
        const int32 dayIndex = getDayIndex();
        // 위성은 날씨 테이블의 계절이다. 그날의 시드로 굴린 위성 날씨를 공유 날씨에 바로 적용한다.
        WeatherState moonWeather;
        moonWeather.initialize( _pWeatherCatalog, makeDaySeed( _seed, dayIndex, kWeatherSeedSalt ), _pMoon->_id );
        _pWeather->forceWeather( moonWeather.getCurrent(), Duration::fromSeconds( moonWeather.getRemaining() ), true ); // 날씨 줄이 없는 표면 그대로다

        const float32 valueScale = computeWeatherValue( getScrapValueWeatherName() );
        const uint32  layoutSeed = makeDaySeed( _seed ^ _pMoon->_id.getHash(), dayIndex, kLayoutSeedSalt );
        if ( _facility.createLayout( *_pMoon, layoutSeed, valueScale ) == false )
            SW_LOG_WARNING_ID( "ScavengerExpedition.FacilityLayoutFailedLoad", "facility layout for '%#' failed to load", _pMoon->_id.c_str() );

        _indoorDirector.initialize( nullptr, 1u );
        _outdoorDirector.initialize( nullptr, 1u );
        if ( _pMoon->_bCompany == false )
        {
            _indoorDirector.initialize( _pThreatTable, makeDaySeed( _seed, dayIndex, kIndoorSeedSalt ) );
            static constexpr HashedNameLiteral kIndoorTag{ "Indoor" };
            static constexpr HashedNameLiteral kOutdoorTag{ "Outdoor" };
            _indoorDirector.setAllowedTags( vector<TagID>{ TagRegistry::requireNative( kIndoorTag ) } );
            _outdoorDirector.initialize( _pThreatTable, makeDaySeed( _seed, dayIndex, kOutdoorSeedSalt ) );
            _outdoorDirector.setAllowedTags( vector<TagID>{ TagRegistry::requireNative( kOutdoorTag ) } );
        }
        resetCrew();
        pushEvent( ScavengerEvent::Type::Landed, nullopt, _facility.computeGroundValue(), _pMoon->_id );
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
        const bool    bNotUpdatable = _phase != ScavengerPhase::Landed || deltaTime <= 0.0f;
        if ( bNotUpdatable )
            return;
        const ScavengerDayDef& day = _pCatalog->getDaySettings();
        _hoursOnMoon += deltaTime * kScavengerHoursPerDay / day._dayLength.toSecondsFloat32();
        const float32 hour = day._arrivalHour + _hoursOnMoon;

        for ( ScavengerCrewMember& member : _listCrew )
        {
            if ( member.isDead() == false )
                member._healthStateMachine.update( frameTime );
            (void)member._warnRemaining.update( frameTime ); // 끝났는지는 읽는 쪽이 isActive 로 본다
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
            pushEvent( ScavengerEvent::Type::Dusk, nullopt, 0 );
        }
        if ( hour >= day._departHour )
            departShip( true );
    }

    ScavengerActionResult ScavengerExpedition::movePlayer( int32 player, const hashed_string& areaID )
    {
        if ( _phase != ScavengerPhase::Landed )
            return ScavengerActionResult::WrongPhase;
        ScavengerCrewMember* const pMember = findAliveMember( player );
        if ( pMember == nullptr )
            return ScavengerActionResult::InvalidPlayer;
        if ( _facility.canTraverse( pMember->_areaID, areaID ) == false )
            return ScavengerActionResult::Blocked;
        pMember->_areaID = areaID;
        return ScavengerActionResult::Ok;
    }

    const ScavengerSensesDef& ScavengerExpedition::getSensesSettings() const
    {
        return _pCatalog->getSensesSettings();
    }

    bool ScavengerCrewMember::isWatching( const ScavengerFacility& facility, const hashed_string& targetID ) const
    {
        static constexpr float32 kSightAlignment = 0.7f; // cos 45 도 남짓의 시야 반각
        const bool               bIndoorTarget   = targetID != ScavengerFacility::getShipAreaID() && targetID != ScavengerFacility::getOutsideAreaID();
        const bool               bDarkTarget     = bIndoorTarget && _bLightOn == SW_FALSE;
        if ( isDead() || bDarkTarget )
            return false;
        if ( _areaID == targetID )
            return true;
        const float2  direction = facility.computeDirection( _areaID, targetID );
        const float32 alignment = direction._x * _facing._x + direction._y * _facing._y;
        return facility.canTraverse( _areaID, targetID ) && alignment > kSightAlignment;
    }

    void ScavengerExpedition::setFacing( int32 player, const float2& facing )
    {
        ScavengerCrewMember* const pMember = findAliveMember( player );
        const float32              length  = facing.getLength();
        if ( pMember != nullptr && length > MathUtil::kEpsilon )
            pMember->_facing = float2{ facing._x / length, facing._y / length };
    }

    void ScavengerExpedition::toggleLight( int32 player )
    {
        if ( ScavengerCrewMember* const pMember = findAliveMember( player ) )
            pMember->_bLightOn = pMember->_bLightOn == SW_TRUE ? SW_FALSE : SW_TRUE;
    }

    int32 ScavengerExpedition::warnCrew( int32 speaker, const vector<hashed_string>& listThreatArea, bool bRadio )
    {
        const ScavengerCrewMember* const pSpeaker = findAliveMember( speaker );
        if ( pSpeaker == nullptr )
            return 0;
        const ScavengerSensesDef& senses = _pCatalog->getSensesSettings();
        int32                     heard  = 0;
        for ( int32 player = 0; player < getCrewCount(); ++player )
        {
            ScavengerCrewMember* const pListener = player == speaker ? nullptr : findAliveMember( player );
            if ( pListener == nullptr )
                continue;
            const AreaRoutes      routes      = _facility.computeRoutes( pListener->_areaID );
            const optional<int32> distance    = routes.findStepCount( pSpeaker->_areaID );
            const bool            bOutOfVoice = distance.has_value() == false || *distance > senses._voiceRange;
            if ( bRadio == false && bOutOfVoice )
                continue;
            ++heard;
            optional<int32> nearest;
            for ( const hashed_string& areaID : listThreatArea )
            {
                const optional<int32> separation = routes.findStepCount( areaID );
                if ( separation.has_value() == false )
                    continue;
                if ( nearest.has_value() && *separation >= *nearest )
                    continue;
                nearest                  = separation;
                pListener->_warnedAreaID = areaID;
                pListener->_warnRemaining.start( senses._warnTime );
            }
        }
        return heard;
    }

    optional<int32> ScavengerExpedition::computeWarningSteps( int32 player ) const
    {
        const ScavengerCrewMember* const pMember = findCrewMember( player );
        const bool                       bWarned = _phase == ScavengerPhase::Landed && pMember != nullptr && pMember->isDead() == false && pMember->_warnRemaining.isActive();
        if ( bWarned == false )
            return nullopt;
        return _facility.computeStepDistance( pMember->_areaID, pMember->_warnedAreaID );
    }

    int32 ScavengerExpedition::findNextLivingCrew( int32 after ) const
    {
        const int32 count = getCrewCount();
        for ( int32 offset = 1; offset <= count; ++offset )
        {
            const int32 player = ( after + offset ) % count;
            if ( findCrewMember( player )->isDead() == false )
                return player;
        }
        return after;
    }

    int32 ScavengerExpedition::findViewCrew( int32 viewer, int32 selected ) const
    {
        const ScavengerCrewMember* const pViewer   = findCrewMember( viewer );
        const ScavengerCrewMember* const pSelected = findCrewMember( selected );
        const bool                       bOther    = pSelected != nullptr && pSelected->isDead() == false;
        if ( pViewer == nullptr )
            return viewer;
        if ( pViewer->isDead() )
            return bOther ? selected : findNextLivingCrew( viewer );
        return bOther && pViewer->_areaID == ScavengerFacility::getShipAreaID() ? selected : viewer;
    }

    ScavengerPickupResult ScavengerExpedition::pickUp( int32 player, uint32 uid )
    {
        ScavengerCrewMember* const pMember = _phase == ScavengerPhase::Landed ? findAliveMember( player ) : nullptr;
        if ( pMember == nullptr )
            return ScavengerPickupResult::Unavailable;
        const ScavengerPickupResult result = pMember->_carry.evaluatePickup();
        if ( result != ScavengerPickupResult::Ok )
            return result;
        ScavengerScrap scrap;
        if ( _facility.tryTakeScrap( uid, pMember->_areaID, scrap ) == false )
            return ScavengerPickupResult::NotFound;
        return pMember->_carry.add( scrap );
    }

    ScavengerActionResult ScavengerExpedition::dropItem( int32 player, uint32 uid )
    {
        if ( _phase != ScavengerPhase::Landed )
            return ScavengerActionResult::WrongPhase;
        ScavengerCrewMember* const pMember = findAliveMember( player );
        if ( pMember == nullptr )
            return ScavengerActionResult::InvalidPlayer;
        ScavengerScrap scrap;
        if ( pMember->_carry.tryRemove( uid, scrap ) == false )
            return ScavengerActionResult::InvalidItem;
        if ( pMember->_areaID == ScavengerFacility::getShipAreaID() )
            loadOntoShip( scrap );
        else
            (void)_facility.placeScrap( scrap, pMember->_areaID );
        return ScavengerActionResult::Ok;
    }

    int32 ScavengerExpedition::depositToShip( int32 player )
    {
        const ScavengerCrewMember* const pMember = findAliveMember( player );
        if ( pMember == nullptr || pMember->_areaID != ScavengerFacility::getShipAreaID() )
            return 0;
        int32 count = 0;
        while ( pMember->_carry.getCount() > 0 )
        {
            const uint32 uid = pMember->_carry.getScraps().front()._uid;
            if ( dropItem( player, uid ) != ScavengerActionResult::Ok )
                break;
            ++count;
        }
        return count;
    }

    float32 ScavengerExpedition::applyDamage( int32 player, float32 amount )
    {
        ScavengerCrewMember* const pMember = _phase == ScavengerPhase::Landed ? findAliveMember( player ) : nullptr;
        if ( pMember == nullptr )
            return 0.0f;
        const HealthDamageResult result = pMember->_healthStateMachine.applyDamage( amount );
        if ( result._bDied == SW_TRUE )
            handleDeath( player, false );
        return result._healthDamage;
    }

    void ScavengerExpedition::killPlayer( int32 player )
    {
        ScavengerCrewMember* const pMember = _phase == ScavengerPhase::Landed ? findAliveMember( player ) : nullptr;
        if ( pMember == nullptr )
            return;
        pMember->_healthStateMachine.kill();
        handleDeath( player, false );
    }

    bool ScavengerExpedition::placeCrew( int32 player, const hashed_string& areaID )
    {
        ScavengerCrewMember* const pMember = _phase == ScavengerPhase::Landed ? findAliveMember( player ) : nullptr;
        if ( pMember == nullptr || _facility.getGraph().findArea( areaID ) == nullptr )
            return false;
        pMember->_areaID = areaID;
        return true;
    }

    bool ScavengerExpedition::skipToHour( float32 hour )
    {
        const ScavengerDayDef& day      = _pCatalog->getDaySettings();
        const bool             bForward = day._arrivalHour + _hoursOnMoon < hour && hour < day._departHour;
        if ( _phase != ScavengerPhase::Landed || bForward == false )
            return false;
        _hoursOnMoon = hour - day._arrivalHour;
        _pClock->advanceToHour( hour );
        return true;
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
        pushEvent( ScavengerEvent::Type::ScrapSold, nullopt, credits );
        return credits;
    }

    int32 ScavengerExpedition::computeSellValue() const
    {
        const float32 rate = _pCatalog->computeBuyRate( _quota.getDaysLeft() );
        return static_cast<int32>( static_cast<float32>( computeShipValue() ) * rate );
    }

    ShopResult ScavengerExpedition::buyFromTerminal( const hashed_string& itemID, int32 count )
    {
        if ( isMatchEnded() )
            return ShopResult::UnknownShop;
        return _shop.buy( _pCatalog->getTerminalShopID(), itemID, count, *_pWallet, *_pShipStorage );
    }

    void ScavengerExpedition::pollEvents( vector<ScavengerEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    int64 ScavengerExpedition::getCredits() const
    {
        return _pWallet->getBalance( _pCatalog->getCurrency() );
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
        return VectorUtil::findAt( _listCrew, player );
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
        return toWeatherScale( _pWeather->computeValue( name ) );
    }

    ScavengerCrewMember* ScavengerExpedition::findAliveMember( int32 player )
    {
        const bool bAlive = VectorUtil::isValidIndex( _listCrew, player ) && _listCrew[static_cast<size_t>( player )].isDead() == false;
        return bAlive ? &_listCrew[static_cast<size_t>( player )] : nullptr;
    }

    void ScavengerExpedition::loadOntoShip( ScavengerScrap scrap )
    {
        if ( scrap.isBody() )
        {
            _listCrew[static_cast<size_t>( scrap._bodyOf )]._bBodyRecovered = SW_TRUE;
            pushEvent( ScavengerEvent::Type::BodyRecovered, scrap._bodyOf, 0 );
            return;
        }
        scrap._day = getDayIndex();
        _listShipScrap.push_back( scrap );
    }

    void ScavengerExpedition::handleDeath( int32 player, bool bLeftBehind )
    {
        ScavengerCrewMember& member = _listCrew[static_cast<size_t>( player )];
        // 든 것은 그 자리에 떨어지고 시신이 남는다. 우주선 안에서 죽으면 시신은 이미 실려 있다.
        vector<ScavengerScrap> listDropped;
        member._carry.takeAll( listDropped );
        const bool bOnShip = member._areaID == ScavengerFacility::getShipAreaID();
        for ( const ScavengerScrap& scrap : listDropped )
        {
            if ( bOnShip )
                loadOntoShip( scrap );
            else
                (void)_facility.placeScrap( scrap, member._areaID );
        }
        if ( bOnShip )
        {
            member._bBodyRecovered = SW_TRUE;
        }
        else if ( bLeftBehind == false )
        {
            ScavengerScrap body;
            body._scrapID    = hashed_string( "body" );
            body._weight     = _pCatalog->getCarrySettings()._bodyWeight;
            body._bodyOf     = player;
            body._bTwoHanded = SW_TRUE;
            (void)_facility.placeScrap( body, member._areaID );
        }
        pushEvent( ScavengerEvent::Type::PlayerDied, player, bLeftBehind ? 1 : 0 );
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
            if ( member._areaID == ScavengerFacility::getShipAreaID() )
            {
                vector<ScavengerScrap> listCarried;
                member._carry.takeAll( listCarried );
                for ( const ScavengerScrap& scrap : listCarried )
                {
                    loadOntoShip( scrap );
                }
                continue;
            }
            member._healthStateMachine.kill();
            handleDeath( static_cast<int32>( index ), true );
        }
        pushEvent( ScavengerEvent::Type::ShipDeparted, nullopt, bAuto ? 1 : 0 );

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
            pushEvent( ScavengerEvent::Type::FinePaid, nullopt, static_cast<int32>( fine ) );

        int32                         overtimeBonus = 0;
        const ScavengerDeadlineResult deadline      = _quota.finishDay( _random, overtimeBonus );
        if ( deadline == ScavengerDeadlineResult::QuotaMet )
        {
            if ( overtimeBonus > 0 )
                _pWallet->add( _pCatalog->getCurrency(), overtimeBonus );
            pushEvent( ScavengerEvent::Type::QuotaMet, nullopt, _quota.getQuota() );
        }
        else if ( deadline == ScavengerDeadlineResult::QuotaMissed )
        {
            pushEvent( ScavengerEvent::Type::QuotaMissed, nullopt, _quota.getFulfilled() );
        }
        _pClock->advanceToHour( _pCatalog->getDaySettings()._arrivalHour ); // 다음 날 아침이다
        _shop.advanceDay();
        _facility.clear();
        _indoorDirector.initialize( nullptr, 1u );
        _outdoorDirector.initialize( nullptr, 1u );
        if ( isMatchEnded() == false )
            resetCrew();
    }

    void ScavengerExpedition::loseScrapOnWipe()
    {
        const ScavengerPenaltyDef& penalty   = _pCatalog->getPenaltySettings();
        const int32                total     = static_cast<int32>( _listShipScrap.size() );
        int32                      loseCount = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( static_cast<float32>( total ) * penalty._allDeadLossRatio - MathUtil::kLooseEpsilon ) );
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
        pushEvent( ScavengerEvent::Type::CrewWiped, nullopt, loseCount );
    }

    void ScavengerExpedition::resetCrew()
    {
        for ( ScavengerCrewMember& member : _listCrew )
        {
            member._healthStateMachine.reset(); // 설정(최대 체력)은 `make` 가 이미 범위를 보고 받았다
            member._carry.initialize( _pCatalog->getCarrySettings() );
            member._areaID         = ScavengerFacility::getShipAreaID();
            member._bBodyRecovered = SW_FALSE;
            member._bLightOn       = SW_FALSE;
            member._facing         = float2{ 0.0f, 1.0f };
            member._warnedAreaID   = hashed_string{};
            member._warnRemaining  = Countdown{};
        }
    }

    void ScavengerExpedition::collectThreatEvents( SpawnDirector& director, bool bIndoor )
    {
        for ( const SpawnEvent& spawn : director.takeEvents() )
        {
            if ( spawn._type != SpawnEvent::Type::Spawned )
                continue;
            ScavengerEvent event;
            event._type    = ScavengerEvent::Type::ThreatSpawned;
            event._id      = spawn._entryID;
            event._value   = static_cast<int32>( spawn._spawnID );
            event._bIndoor = bIndoor ? SW_TRUE : SW_FALSE;
            _eventBuffer.push( event );
        }
    }

    void ScavengerExpedition::pushEvent( ScavengerEvent::Type type, optional<int32> player, int32 value, const hashed_string& id )
    {
        ScavengerEvent event;
        event._type   = type;
        event._player = std::move( player );
        event._value  = value;
        event._id     = id;
        _eventBuffer.push( event );
    }

    int32 ScavengerExpedition::getDayIndex() const
    {
        return _pClock->getDay();
    }

    void ScavengerExpedition::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 우주선 고철 · 시드 · 내린 시간 · 단계 · 해 질 녘 알림 · 할당량 · 시설(지도는 읽은 뒤 다시 만든다) · 난수 · 가게
        io.expect( static_cast<uint32>( _listCrew.size() ) );
        if ( io.isOk() == false )
            return;
        const int32 crewCount = static_cast<int32>( _listCrew.size() );
        for ( ScavengerCrewMember& member : _listCrew )
        {
            io.value( member._healthStateMachine );
            io.value( member._carry );
            io.value( member._areaID );
            io.flag( member._bBodyRecovered );
            io.flag( member._bLightOn );
            io.value( member._facing._x );
            io.value( member._facing._y );
            io.value( member._warnedAreaID );
            io.value( member._warnRemaining );
        }
        io.reference( _pMoon, [this]( const hashed_string& moonID )
        { return _pCatalog->findMoon( moonID ); } );
        // 내린 시간이 NaN 이면 자정 비교가 늘 거짓이라 우주선이 뜨지 않는다 — 바닥 · NaN 은 칸이 거절하고, 내린 단계의 위성만 손으로 본다
        if ( io.validate( _phase != ScavengerPhase::Landed || _pMoon != nullptr ) == false )
            return;
        // 위협 감독은 내려 있는 동안만 테이블을 가진다(궤도와 회사에서는 비어 있다). 같은 테이블로 열고 나머지를 읽는다.
        if ( io.isReading() )
        {
            const bool bThreatActive = _phase == ScavengerPhase::Landed && _pMoon->_bCompany == false;
            _indoorDirector.initialize( bThreatActive ? _pThreatTable : nullptr, 1u );
            _outdoorDirector.initialize( bThreatActive ? _pThreatTable : nullptr, 1u );
        }
        io.value( _indoorDirector );
        io.value( _outdoorDirector );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 시신 번호는 나중에 `_listCrew` 를 그대로 가리킨다. 사람 수 밖이면 시신을 싣는 순간 범위 밖을 쓴다.
        const auto validateBodies = [&]( const vector<ScavengerScrap>& listScrap )
        {
            for ( const ScavengerScrap& scrap : listScrap )
            {
                io.validate( scrap._bodyOf < crewCount );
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
