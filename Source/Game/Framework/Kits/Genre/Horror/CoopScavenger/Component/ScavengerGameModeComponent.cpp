#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerGameModeComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/GameMode/SeatMaskUtil.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    namespace
    {
        struct ScavengerGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "SCGM" };
            static constexpr int32           kPlayer = 0; ///< 늘 사람이 잡는 승무원(카메라 · 감시 값의 주인)
            /** @brief 축 방향과 이웃 방향이 이만큼은 맞아야 그 이웃으로 본다(내적). */
            static constexpr float32 kNeighborAlignment = 0.5f;
        };
    } // namespace

    ScavengerGameModeComponent::ScavengerGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pThreatTable{}
        , _pShopCatalog{}
        , _pItemCatalog{}
        , _pWeatherCatalog{}
        , _wallet{}
        , _flags{}
        , _storage{}
        , _expedition{}
        , _listEvent{}
    {
        constexpr uint32 kKitDefaultSeed = 11; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    ScavengerGameModeComponent::~ScavengerGameModeComponent() = default;

    bool ScavengerGameModeComponent::initializeExpedition()
    {
        _wallet.clear();
        _flags.clear();
        _expedition.reset();
        GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr )
            return false;
        _storage.emplace( *_pItemCatalog, _storageSlotCount ); // 원정은 아직 없어 빌린 주소가 없다. 슬롯 수의 범위는 `PROPERTY( Min )` 가 거른다
        const ScavengerExpedition::Data data{ *_pCatalog, *_pWeatherCatalog, *_pThreatTable, *_pShopCatalog, *_pItemCatalog };
        optional<ScavengerExpedition>   made = ScavengerExpedition::make( data, _wallet, pState->getClock(), pState->getWeather(), _flags, *_storage, getSeed(), _crewCount );
        if ( made.has_value() == false )
            return false;
        _expedition.emplace( std::move( *made ) );
        return true;
    }

    bool ScavengerGameModeComponent::validateKeys() const
    {
        const ScavengerMoonDef* const pCompany = _pCatalog->findMoon( _companyMoon.key() );
        if ( pCompany == nullptr || pCompany->_bCompany == false )
        {
            SW_LOG_ERROR_ID( "Scavenger.NoCompanyMoon", "Scavenger game mode: moon '%#' is not a company moon of the catalog - the expedition does not open", _companyMoon.c_str() );
            return false;
        }
        if ( findTerminal() == nullptr )
        {
            SW_LOG_ERROR_ID( "Scavenger.NoTerminal", "Scavenger game mode: '%#' has no shop '%#' - the expedition does not open", _shopCatalog.c_str(), _pCatalog->getTerminalShopID().c_str() );
            return false;
        }
        const expected<const ItemDef*> unlockItem = _pItemCatalog->validateKey( _unlockItem );
        const expected<const ItemDef*> speedItem  = _pItemCatalog->validateKey( _speedItem );
        if ( unlockItem.has_value() == false || speedItem.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Scavenger.UnknownItem", "Scavenger game mode: the item catalog lacks the unlock item '%#' or the speed item '%#' - the expedition does not open", _unlockItem.c_str(), _speedItem.c_str() );
            return false;
        }
        for ( const CatalogKey<ItemDef>* pItem : { &_lightItem, &_weaponItem, &_radioItem } )
        {
            if ( _pItemCatalog->validateKey( *pItem ).has_value() )
                continue;
            SW_LOG_ERROR_ID( "Scavenger.UnknownGear", "Scavenger game mode: the item catalog lacks the crew gear '%#' - the expedition does not open", pItem->c_str() );
            return false;
        }
        // 위협 표의 항목마다 괴물 종류(`<Threat>`)가 있어야 한다. 모르는 괴물을 기본값으로 돌리지 않는다.
        for ( const SpawnEntryDef& entry : _pThreatTable->getEntries() )
        {
            if ( _pCatalog->findThreat( entry._id ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "Scavenger.UnknownThreat", "Scavenger game mode: the scavenger catalog has no <Threat> '%#' for the spawn table entry - the expedition does not open", entry._id.c_str() );
            return false;
        }
        return true;
    }

    bool ScavengerGameModeComponent::startGame()
    {
        const bool bCatalogs = followBoundCatalog( _pCatalog ) && followBoundCatalog( _pItemCatalog ) && loadRequired( _threatTable, _pThreatTable ) && loadRequired( _shopCatalog, _pShopCatalog ) &&
                               loadRequiredSnapshot( _weatherCatalog, _pWeatherCatalog );
        if ( bCatalogs == false || validateKeys() == false )
            return false;
        const ScavengerDayDef& day = _pCatalog->getDaySettings();
        GameStateDesc          settings;
        settings._clock._dayLength = day._dayLength;
        settings._clock._startHour = day._arrivalHour;
        settings._clock._duskHour  = day._duskHour;
        settings._pWeatherCatalog  = _pWeatherCatalog;
        settings._weatherSeed      = getSeed();
        if ( GameStateComponent::openOnOwner( *this, settings ) == nullptr )
            return false; // 까닭은 월드 상태가 남겼다
        if ( initializeExpedition() == false )
            return false;
        updateClock();
        _listCommand.assign( static_cast<size_t>( _crewCount ), ScavengerCommand{} );
        _listStep.assign( static_cast<size_t>( _crewCount ), Countdown{} );
        _listThreat.clear();
        _listNoise.clear();
        _fine            = 0;
        _threatKillCount = 0;
        return true;
    }

    void ScavengerGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Scavenger.Started", "[Scavenger] crew of %#, quota %# in %# days - pull the lever to land", requireExpedition().getCrewCount(), getQuota(), getDaysLeft() );
    }

    bool ScavengerGameModeComponent::submitCrewCommand( int32 player, const ScavengerCommand& command )
    {
        const bool bKnown = VectorUtil::isValidIndex( _listCommand, player );
        if ( isAcceptingInput() == false || bKnown == false )
            return false;
        if ( player != ScavengerGameModeComponentInternal::kPlayer && command.isIdle() == false )
            SeatMaskUtil::claim( _humanMask, player );
        ScavengerCommand& pending = _listCommand[static_cast<size_t>( player )];
        pending._moveTo           = command._moveTo;
        if ( command._buyItemID.empty() == false )
            pending._buyItemID = command._buyItemID;
        if ( command._toggleDoorID.empty() == false )
            pending._toggleDoorID = command._toggleDoorID;
        if ( command._routeMoonID.empty() == false )
            pending._routeMoonID = command._routeMoonID;
        if ( command._bUseTriggered == SW_TRUE )
            pending._bUseTriggered = SW_TRUE;
        if ( command._bLeverTriggered == SW_TRUE )
            pending._bLeverTriggered = SW_TRUE;
        // 돌기는 한 프레임의 누름이라, 쓰이기 전의 다음 입력(0)이 지우지 않는다.
        const bool bFaces = command._face._x != 0.0f || command._face._y != 0.0f;
        if ( bFaces )
            pending._face = command._face;
        if ( command._bLightTriggered == SW_TRUE )
            pending._bLightTriggered = SW_TRUE;
        if ( command._bHitTriggered == SW_TRUE )
            pending._bHitTriggered = SW_TRUE;
        if ( command._bTalkTriggered == SW_TRUE )
            pending._bTalkTriggered = SW_TRUE;
        return true;
    }

    ScavengerCommand ScavengerGameModeComponent::takeCrewCommand( int32 player )
    {
        if ( VectorUtil::isValidIndex( _listCommand, player ) == false )
            return ScavengerCommand{};
        const ScavengerCommand command              = _listCommand[static_cast<size_t>( player )];
        _listCommand[static_cast<size_t>( player )] = ScavengerCommand{};
        return command;
    }

    void ScavengerGameModeComponent::releaseCrew( int32 player )
    {
        if ( player == ScavengerGameModeComponentInternal::kPlayer || VectorUtil::isValidIndex( _listCommand, player ) == false )
            return;
        if ( SeatMaskUtil::releaseLocal( _humanMask, _remoteMask, player ) )
            _listCommand[static_cast<size_t>( player )] = ScavengerCommand{};
    }

    void ScavengerGameModeComponent::setRemoteSeats( uint32 mask )
    {
        SeatMaskUtil::setRemote( _humanMask, _remoteMask, mask ); // 나간 사람의 승무원은 봇이 이어받는다
    }

    bool ScavengerGameModeComponent::isHuman( int32 player ) const
    {
        if ( isAutoPlayOn() )
            return false;
        return player == ScavengerGameModeComponentInternal::kPlayer || SeatMaskUtil::has( _humanMask | _remoteMask, player );
    }

    bool ScavengerGameModeComponent::isReplica() const
    {
        const ScavengerNetSessionComponent* const pSession = getOwner().getComponent<ScavengerNetSessionComponent>();
        return pSession != nullptr && pSession->isReplica();
    }

    int32 ScavengerGameModeComponent::getLocalCrew() const
    {
        const ScavengerNetSessionComponent* const pSession = getOwner().getComponent<ScavengerNetSessionComponent>();
        return pSession != nullptr ? pSession->getLocalSeat() : ScavengerGameModeComponentInternal::kPlayer;
    }

    int32 ScavengerGameModeComponent::computeCrewSteps( int32 from, int32 to ) const
    {
        const ScavengerExpedition::CrewMember* const pFrom = requireExpedition().findCrewMember( from );
        const ScavengerExpedition::CrewMember* const pTo   = requireExpedition().findCrewMember( to );
        if ( pFrom == nullptr || pTo == nullptr )
            return kNoPath;
        return requireExpedition().getFacility().computeStepDistance( pFrom->_areaID, pTo->_areaID ).value_or( kNoPath );
    }

    optional<int32> ScavengerGameModeComponent::findCrewSteps() const
    {
        if ( _expedition.has_value() == false || _expedition->findCrewMember( 1 ) == nullptr )
            return nullopt;
        return computeCrewSteps( ScavengerGameModeComponentInternal::kPlayer, 1 );
    }

    hashed_string ScavengerGameModeComponent::findNeighborToward( int32 player, const float2& direction ) const
    {
        const ScavengerExpedition::CrewMember* const pMember = requireExpedition().findCrewMember( player );
        const float32                                length  = direction.getLength();
        if ( pMember == nullptr || length <= MathUtil::kEpsilon )
            return hashed_string{};
        const float3  from = computeAreaPosition( pMember->_areaID )._value;
        hashed_string best{};
        float32       bestAlignment = ScavengerGameModeComponentInternal::kNeighborAlignment;
        for ( const AreaLink& link : requireExpedition().getFacility().getGraph().getLinks() )
        {
            if ( link._from != pMember->_areaID && link._to != pMember->_areaID )
                continue;
            const hashed_string& other     = link._from == pMember->_areaID ? link._to : link._from;
            const float3         delta     = computeAreaPosition( other )._value - from;
            const float32        distance  = delta.getLength();
            const float32        alignment = distance > MathUtil::kEpsilon ? ( delta._x * direction._x + delta._z * direction._y ) / ( distance * length ) : 0.0f;
            if ( alignment <= bestAlignment )
                continue;
            bestAlignment = alignment;
            best          = other;
        }
        return best;
    }

    AbsolutePosition ScavengerGameModeComponent::computeAreaPosition( const hashed_string& areaID ) const
    {
        const AreaDef* const pArea = requireExpedition().getFacility().getGraph().findArea( areaID );
        return pArea != nullptr ? AbsolutePosition{
                                      float3{ pArea->_x * _areaSpacing, 0.0f, pArea->_y * _areaSpacing }
        }
                                : AbsolutePosition{};
    }

    ScavengerCommand ScavengerGameModeComponent::makeBotCommand( int32 player ) const
    {
        ScavengerCommand                             command;
        const ScavengerExpedition::CrewMember* const pMember = requireExpedition().findCrewMember( player );
        if ( pMember == nullptr || pMember->isDead() )
            return command;
        // 레버는 승무원 0 만 당긴다(자동 플레이일 때만 봇이 승무원 0 이다).
        const bool bMayPullLever = player == ScavengerGameModeComponentInternal::kPlayer;
        if ( requireExpedition().getPhase() != ScavengerPhase::Landed )
        {
            // 자물쇠 따개가 없고 살 돈이 있으면 먼저 산다.
            const hashed_string unlockItemID = _unlockItem.key();
            const bool          bBuy         = bMayPullLever && canUnlockDoor() == false && requireExpedition().getShop().evaluateBuy( _pCatalog->getTerminalShopID(), unlockItemID, 1, _wallet, *_storage ) == ShopResult::Ok;
            command._buyItemID               = bBuy ? unlockItemID : hashed_string{};
            command._bLeverTriggered         = bMayPullLever && bBuy == false ? SW_TRUE : SW_FALSE;
            return command;
        }
        const ScavengerFacility& facility = requireExpedition().getFacility();
        const hashed_string&     ship     = ScavengerFacility::getShipAreaID();
        const bool               bInShip  = pMember->_areaID == ship;
        const AreaRoutes         routes   = facility.computeRoutes( pMember->_areaID );
        // 손전등은 시설에서 켜고, 삽은 곁의 괴물에게 쓰며, 보면 멈추는 괴물은 마주 본다.
        const bool bIndoor       = bInShip == false && pMember->_areaID != ScavengerFacility::getOutsideAreaID();
        const bool bWantsLight   = bIndoor && pMember->_bLightOn == SW_FALSE;
        command._bLightTriggered = bWantsLight && _storage->hasItem( _lightItem.key() ) ? SW_TRUE : SW_FALSE;
        for ( const ScavengerThreat& threat : _listThreat )
        {
            const ScavengerThreatDef& def      = *_pCatalog->findThreat( threat._entryID ); // 낼 때 · 읽을 때 본 id 다
            const bool                bInReach = def._health > 0 && threat._areaID == pMember->_areaID;
            if ( bInReach && _storage->hasItem( _weaponItem.key() ) )
                command._bHitTriggered = SW_TRUE;
            if ( def._bFreezeWatched && routes.findStepCount( threat._areaID ) == 1 )
                command._face = facility.computeDirection( pMember->_areaID, threat._areaID );
        }
        // 우주선에 남은 봇은 무전기가 있으면 위협 자리를 알린다(지도 · 카메라 안내).
        const bool bGuide = bInShip && _listThreat.empty() == false && _storage->hasItem( _radioItem.key() );
        // 들은 이가 없으면 경고가 남지 않으므로, 우주선에서 낸 소리가 남은 동안은 되풀이하지 않는다.
        const bool bSpoke       = ContainerUtil::containsIf( _listNoise, [&ship]( const ScavengerNoise& noise )
        { return noise._areaID == ship; } );
        const bool bSilent      = bSpoke == false && countWarned() == 0;
        command._bTalkTriggered = bGuide && bSilent ? SW_TRUE : SW_FALSE;
        const bool bCompany     = requireExpedition().getMoon()->_bCompany;
        if ( bCompany )
        {
            command._moveTo          = routes.findNextArea( ship );
            command._bUseTriggered   = bInShip && requireExpedition().getShipScrap().empty() == false && bMayPullLever ? SW_TRUE : SW_FALSE;
            command._bLeverTriggered = bInShip && requireExpedition().getShipScrap().empty() && bMayPullLever ? SW_TRUE : SW_FALSE;
            return command;
        }
        if ( pMember->_carry.evaluatePickup() != ScavengerPickupResult::Ok )
        {
            command._moveTo        = routes.findNextArea( ship );
            command._bUseTriggered = bInShip ? SW_TRUE : SW_FALSE;
            return command;
        }
        // 지금 닿는 고철 가운데 가장 가까운(지나는 칸이 적은) 것으로 간다.
        hashed_string   nearest{};
        optional<int32> nearestStep;
        for ( const ScavengerScrap& scrap : facility.getGroundScrap() )
        {
            const optional<int32> step = routes.findStepCount( scrap._areaID );
            if ( step.has_value() == false )
                continue;
            if ( nearestStep.has_value() && *step >= *nearestStep )
                continue;
            nearest     = scrap._areaID;
            nearestStep = step;
        }
        if ( nearest.empty() && canUnlockDoor() )
        {
            // 닿는 고철이 없다 — 남은 것이 잠긴 문 뒤면 그 문 앞으로 간다.
            for ( const AreaLink& link : facility.getGraph().getLinks() )
            {
                const bool bLocked = facility.getGroundScrap().empty() == false && facility.canTraverse( link._from, link._to ) == false;
                if ( bLocked && routes.findStepCount( link._from ).has_value() )
                    nearest = link._from;
            }
        }
        if ( nearest.empty() == false )
        {
            command._bUseTriggered = pMember->_areaID == nearest ? SW_TRUE : SW_FALSE;
            command._moveTo        = routes.findNextArea( nearest );
            return command;
        }
        command._moveTo          = routes.findNextArea( ship );
        command._bUseTriggered   = bInShip && pMember->_carry.getCount() > 0 ? SW_TRUE : SW_FALSE;
        command._bLeverTriggered = bInShip && pMember->_carry.getCount() == 0 && countCarried() == 0 && bMayPullLever ? SW_TRUE : SW_FALSE;
        return command;
    }

    void ScavengerGameModeComponent::use( int32 player )
    {
        const ScavengerExpedition::CrewMember& member   = *requireExpedition().findCrewMember( player );
        const ScavengerFacility&               facility = requireExpedition().getFacility();
        if ( member._areaID == ScavengerFacility::getShipAreaID() )
        {
            if ( requireExpedition().depositToShip( player ) > 0 )
            {
                getSoundQueue().queueEvent( _loadedSound );
                return;
            }
            ScavengerActionResult result = ScavengerActionResult::Ok;
            (void)requireExpedition().sellAllShipScrap( result ); // 회사가 아니면 거절한다
            return;
        }
        for ( const ScavengerScrap& scrap : facility.getGroundScrap() )
        {
            if ( scrap._areaID != member._areaID )
                continue;
            const uint32 uid = scrap._uid;
            if ( requireExpedition().pickUp( player, uid ) == ScavengerPickupResult::Ok ) // 손이 찼으면 거절한다
                getSoundQueue().queueEvent( _pickupSound );
            return;
        }
        for ( const AreaLink& link : facility.getGraph().getLinks() )
        {
            if ( canUnlockDoor() == false )
                return; // 자물쇠 따개가 없다
            const bool bBeside = link._from == member._areaID || link._to == member._areaID;
            if ( bBeside && facility.canTraverse( link._from, link._to ) == false )
            {
                const hashed_string roomID = link._to; // 잠금은 들어가는 방의 것이다
                if ( requireExpedition().unlockDoor( roomID ) )
                    getSoundQueue().queueEvent( _unlockedSound );
                return;
            }
        }
    }

    void ScavengerGameModeComponent::pullLever( int32 player )
    {
        if ( requireExpedition().getPhase() == ScavengerPhase::InOrbit )
        {
            if ( getDaysLeft() == 0 )
                (void)requireExpedition().routeTo( _companyMoon.key() ); // 마감 날은 회사로 간다 — 비용이 모자라면 지금 위성에 내린다
            (void)requireExpedition().land();
            return;
        }
        const ScavengerExpedition::CrewMember& member = *requireExpedition().findCrewMember( player );
        if ( member._areaID == ScavengerFacility::getShipAreaID() )
            (void)requireExpedition().takeOff();
    }

    void ScavengerGameModeComponent::applyCommand( int32 player, const ScavengerCommand& command, GameSeconds frameTime )
    {
        const ScavengerExpedition::CrewMember* const pMember = requireExpedition().findCrewMember( player );
        Countdown&                                   step    = _listStep[static_cast<size_t>( player )];
        (void)step.update( frameTime ); // 끝난 걸음인지는 아래 isActive 로 본다
        if ( pMember == nullptr || pMember->isDead() )
            return;
        // 삽질은 걸음 하나와 같은 시간이 들어 누른 프레임마다 치지 못한다. 걷기보다 먼저 봐야 봇의 걸음이 삽질을 막지 않는다.
        const bool bCanHit = command._bHitTriggered == SW_TRUE && step.isActive() == false;
        if ( bCanHit && hit( player ) )
            step.start( _step );
        // 무전을 들은 봇은 경고가 남은 곳에 들어서지 않는다(무전기를 산 판만 — 가까운 말만으로는 걸음을 바꾸지 않는다).
        const bool          bAvoid = isHuman( player ) == false && _storage->hasItem( _radioItem.key() ) && command._moveTo == pMember->_warnedAreaID && pMember->_warnRemaining.isActive();
        const bool          bStep  = command._moveTo.empty() == false && step.isActive() == false && bAvoid == false;
        const hashed_string fromID = pMember->_areaID;
        if ( bStep && requireExpedition().movePlayer( player, command._moveTo ) == ScavengerActionResult::Ok )
        {
            step.start( _step.scaledBy( ( _storage->hasItem( _speedItem.key() ) ? _speedItemStepScale : 1.0f ) / pMember->_carry.computeSpeedScale() ) );
            requireExpedition().setFacing( player, requireExpedition().getFacility().computeDirection( fromID, command._moveTo ) );
            emitNoise( command._moveTo, _pCatalog->getSensesSettings()._stepNoise );
        }
        requireExpedition().setFacing( player, command._face ); // 0 벡터면 걸은 쪽이 남는다
        if ( command._bLightTriggered == SW_TRUE && _storage->hasItem( _lightItem.key() ) )
        {
            requireExpedition().toggleLight( player );
            getSoundQueue().queueEvent( _lightSound );
        }
        if ( command._bTalkTriggered == SW_TRUE )
            talk( player );
        if ( command._buyItemID.empty() == false && requireExpedition().getPhase() == ScavengerPhase::InOrbit )
        {
            const ShopResult bought = requireExpedition().buyFromTerminal( command._buyItemID, 1 );
            getSoundQueue().queueEvent( bought == ShopResult::Ok ? _boughtSound : _refusedSound );
            SW_LOG_INFO_ID( "Scavenger.Terminal", "[Scavenger] the terminal %# '%#' (shop result %#) - credits %#", bought == ShopResult::Ok ? "sold" : "refused", command._buyItemID.c_str(),
                            static_cast<int32>( bought ), getCredits() );
        }
        if ( command._routeMoonID.empty() == false && requireExpedition().getPhase() == ScavengerPhase::InOrbit )
        {
            const bool bRouted = requireExpedition().routeTo( command._routeMoonID ) == ScavengerActionResult::Ok;
            getSoundQueue().queueEvent( bRouted ? _boughtSound : _refusedSound );
            SW_LOG_INFO_ID( "Scavenger.Route", "[Scavenger] route to '%#' %# - credits %#", command._routeMoonID.c_str(), bRouted ? "set" : "refused", getCredits() );
        }
        if ( command._bUseTriggered == SW_TRUE && requireExpedition().getPhase() == ScavengerPhase::Landed )
            use( player );
        // 문 조작은 우주선에 남은 사람만 한다(리썰 컴퍼니의 터미널 역할).
        const bool bAtConsole   = pMember->_areaID == ScavengerFacility::getShipAreaID() && requireExpedition().getPhase() == ScavengerPhase::Landed;
        const bool bDoorCommand = bAtConsole && command._toggleDoorID.empty() == false;
        if ( bDoorCommand && requireExpedition().toggleDoor( command._toggleDoorID ) )
            getSoundQueue().queueEvent( _unlockedSound );
        if ( command._bLeverTriggered == SW_TRUE )
            pullLever( player );
    }

    void ScavengerGameModeComponent::emitNoise( const hashed_string& areaID, int32 reach )
    {
        ScavengerNoise noise;
        noise._areaID = areaID;
        noise._reach  = reach;
        noise._remaining.start( _pCatalog->getSensesSettings()._noiseTime );
        _listNoise.push_back( noise );
    }

    bool ScavengerGameModeComponent::hit( int32 player )
    {
        const ScavengerExpedition::CrewMember& member = *requireExpedition().findCrewMember( player );
        if ( _storage->hasItem( _weaponItem.key() ) == false )
            return false;
        optional<ScavengerThreat> killed;
        if ( ScavengerThreat::strike( _listThreat, *_pCatalog, member._areaID, killed ) == false )
            return false;
        getSoundQueue().queueEvent( _hitSound );
        emitNoise( member._areaID, _pCatalog->getSensesSettings()._hitNoise );
        if ( killed.has_value() )
        {
            ++_threatKillCount;
            getSoundQueue().queueEvent( _killSound );
            requireExpedition().notifyThreatDespawned( killed->_bIndoor == SW_TRUE, killed->_spawnID );
        }
        return true;
    }

    void ScavengerGameModeComponent::talk( int32 player )
    {
        const ScavengerExpedition&                   expedition = requireExpedition();
        const ScavengerExpedition::CrewMember* const pSpeaker   = expedition.findCrewMember( player );
        const bool                                   bMonitor   = pSpeaker->_areaID == ScavengerFacility::getShipAreaID();
        const AreaRoutes                             routes     = expedition.getFacility().computeRoutes( pSpeaker->_areaID );
        vector<hashed_string>                        listArea;
        for ( const ScavengerThreat& threat : _listThreat )
        {
            const optional<int32> separation = routes.findStepCount( threat._areaID );
            const bool            bNearby    = separation.has_value() && *separation <= 1;
            if ( bMonitor || bNearby )
                listArea.push_back( threat._areaID );
        }
        const bool bRadio = _storage->hasItem( _radioItem.key() );
        (void)requireExpedition().warnCrew( player, listArea, bRadio );
        getSoundQueue().queueEvent( bRadio ? _radioSound : _talkSound );
        emitNoise( pSpeaker->_areaID, _pCatalog->getSensesSettings()._talkNoise );
    }

    bool ScavengerGameModeComponent::isPlayerLightOn() const
    {
        const ScavengerExpedition::CrewMember* const pPlayer = requireExpedition().findCrewMember( ScavengerGameModeComponentInternal::kPlayer );
        return pPlayer != nullptr && pPlayer->_bLightOn == SW_TRUE;
    }

    int32 ScavengerGameModeComponent::countWarned() const
    {
        int32 count = 0;
        for ( int32 player = 0; player < requireExpedition().getCrewCount(); ++player )
        {
            const ScavengerExpedition::CrewMember& member = *requireExpedition().findCrewMember( player );
            count += member.isDead() == false && member._warnRemaining.isActive() ? 1 : 0;
        }
        return count;
    }

    optional<int32> ScavengerGameModeComponent::findPlayerWarningSteps() const
    {
        if ( _expedition.has_value() == false )
            return nullopt;
        return _expedition->computeWarningSteps( ScavengerGameModeComponentInternal::kPlayer );
    }

    hashed_string ScavengerGameModeComponent::findRemoteDoor() const
    {
        const ScavengerFacility& facility = requireExpedition().getFacility();
        for ( const ScavengerThreat& threat : _listThreat )
        {
            if ( facility.isSecurityDoor( threat._areaID ) )
                return threat._areaID;
        }
        return facility.getFirstSecurityDoor();
    }

    void ScavengerGameModeComponent::updateThreats( float32 deltaTime )
    {
        if ( requireExpedition().getPhase() != ScavengerPhase::Landed )
        {
            _listThreat.clear(); // 떠났다 — 원정의 감독도 비었다
            _listNoise.clear();
            return;
        }
        uint32 movingMask = 0;
        for ( size_t player = 0; player < _listStep.size(); ++player )
        {
            movingMask |= _listStep[player].isActive() ? 1u << static_cast<uint32>( player ) : 0u;
        }
        for ( ScavengerNoise& noise : _listNoise )
        {
            (void)noise._remaining.update( GameSeconds{ deltaTime } );
        }
        VectorUtil::removeIf( _listNoise, []( const ScavengerNoise& noise )
        { return noise._remaining.isActive() == false; } );
        vector<const ScavengerThreat*> listStepped; // 이번 프레임에 걸음을 마친 위협 — 걸음마다 한 번 해친다
        for ( ScavengerThreat& threat : _listThreat )
        {
            const ScavengerThreatDef& def = *_pCatalog->findThreat( threat._entryID ); // 낼 때 · 읽을 때 본 id 다
            (void)threat._lifeRemaining.update( GameSeconds{ deltaTime } );            // 수명이 다한 위협은 아래에서 뺀다
            if ( threat._stepRemaining.updateRepeat( GameSeconds{ deltaTime }, def._step, true ) == false )
                continue;
            threat._areaID = threat.computeNextArea( def, requireExpedition(), _listNoise, movingMask );
            listStepped.push_back( &threat );
        }
        // 피해는 움직임이 끝난 뒤에 준다 — 모두 죽으면 원정이 떠나 위협 목록의 뜻이 바뀐다.
        for ( const ScavengerThreat* const pThreat : listStepped )
        {
            const ScavengerThreatDef& def = *_pCatalog->findThreat( pThreat->_entryID );
            for ( int32 player = 0; player < requireExpedition().getCrewCount(); ++player )
            {
                if ( pThreat->canDamage( def, requireExpedition(), _listNoise, movingMask, player ) )
                    (void)requireExpedition().applyDamage( player, def._damage ); // 떠난 뒤에는 0 이다
            }
        }
        for ( const ScavengerThreat& threat : _listThreat )
        {
            if ( threat._lifeRemaining.isActive() == false )
                requireExpedition().notifyThreatDespawned( threat._bIndoor == SW_TRUE, threat._spawnID );
        }
        VectorUtil::removeIf( _listThreat, []( const ScavengerThreat& threat )
        { return threat._lifeRemaining.isActive() == false; } );
    }

    void ScavengerGameModeComponent::addThreat( const hashed_string& typeID, const hashed_string& areaID, uint32 spawnID, bool bIndoor )
    {
        const ScavengerThreatDef& def = *_pCatalog->findThreat( typeID ); // 판을 열 때 표의 모든 항목을 봤고, 개발 명령은 부르기 전에 본다
        ScavengerThreat           threat;
        threat._areaID  = areaID;
        threat._spawnID = spawnID;
        threat._entryID = typeID;
        threat._health  = def._health;
        threat._stepRemaining.start( def._step );
        threat._lifeRemaining.start( _threatLife );
        threat._bIndoor = bIndoor ? SW_TRUE : SW_FALSE;
        _listThreat.push_back( threat );
    }

    bool ScavengerGameModeComponent::placeCrew( int32 player, const hashed_string& areaID )
    {
        return isAcceptingInput() && requireExpedition().placeCrew( player, areaID );
    }

    bool ScavengerGameModeComponent::spawnThreat( const hashed_string& typeID, const hashed_string& areaID )
    {
        if ( isAcceptingInput() == false || _pCatalog->findThreat( typeID ) == nullptr )
            return false;
        const bool bArea = requireExpedition().getFacility().getGraph().findArea( areaID ) != nullptr; // 궤도의 지도는 비어 있다
        if ( bArea == false || areaID == ScavengerFacility::getShipAreaID() )
            return false;
        addThreat( typeID, areaID, 0, areaID != ScavengerFacility::getOutsideAreaID() ); // 감독의 번호는 1 부터라 0 은 사라져도 감독의 셈을 바꾸지 않는다
        return true;
    }

    bool ScavengerGameModeComponent::hurtCrew( int32 player, float32 damage )
    {
        return isAcceptingInput() && requireExpedition().applyDamage( player, damage ) > 0.0f;
    }

    bool ScavengerGameModeComponent::skipToHour( float32 hour )
    {
        return isAcceptingInput() && requireExpedition().skipToHour( hour );
    }

    optional<bool> ScavengerGameModeComponent::findThreatFrozen( const hashed_string& typeID ) const
    {
        const ScavengerThreat* const pThreat = VectorUtil::findBy<&ScavengerThreat::_entryID>( _listThreat, typeID );
        if ( pThreat == nullptr )
            return nullopt;
        return pThreat->isFrozen( *_pCatalog->findThreat( typeID ), requireExpedition() );
    }

    float32 ScavengerGameModeComponent::getPlayerHealth() const
    {
        return requireExpedition().findCrewMember( ScavengerGameModeComponentInternal::kPlayer )->_healthStateMachine.getHealth(); // 승무원은 한 명 이상이다(`ScavengerExpedition::make`)
    }

    float32 ScavengerGameModeComponent::getPlayerSpeedScale() const
    {
        return requireExpedition().findCrewMember( ScavengerGameModeComponentInternal::kPlayer )->_carry.computeSpeedScale();
    }

    hashed_string ScavengerGameModeComponent::getWeather() const
    {
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        return pState != nullptr ? pState->getWeather().getCurrent() : hashed_string{};
    }

    void ScavengerGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isReplica() )
            return; // 판은 서버가 돌리고 받은 상태를 읽는다
        const float32 deltaTime = frameTime.count();
        for ( int32 player = 0; player < requireExpedition().getCrewCount(); ++player )
        {
            const ScavengerCommand command              = isHuman( player ) ? _listCommand[static_cast<size_t>( player )] : makeBotCommand( player );
            _listCommand[static_cast<size_t>( player )] = ScavengerCommand{}; // 쓴 명령이다(클라이언트가 다음 프레임에 다시 넣는다)
            applyCommand( player, command, frameTime );
        }
        requireExpedition().update( frameTime );
        updateThreats( deltaTime );
        settle();
        updateClock();
    }

    void ScavengerGameModeComponent::updateClock()
    {
        if ( GameStateComponent* const pState = GameStateComponent::findOnOwner( *this ) )
            pState->getClock().setPaused( requireExpedition().getPhase() != ScavengerPhase::Landed || isMatchEnded() );
    }

    void ScavengerGameModeComponent::settle()
    {
        using Type         = ScavengerEvent::Type;
        MatchResult result = MatchResult::Ongoing;
        _listEvent.clear();
        requireExpedition().pollEvents( _listEvent );
        for ( const ScavengerEvent& event : _listEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._type] );
            switch ( event._type )
            {
                case Type::ThreatSpawned:
                {
                    const vector<AreaDef>& listArea = requireExpedition().getFacility().getGraph().getAreas();
                    if ( listArea.empty() )
                        break; // 낸 뒤 같은 걸음에 떠났다
                    const bool bIndoor = event._bIndoor == SW_TRUE;
                    addThreat( event._id, bIndoor ? listArea.back()._id : ScavengerFacility::getOutsideAreaID(), static_cast<uint32>( event._value ), bIndoor ); // 실내 위협은 가장 나중 방에서 나온다
                    break;
                }
                case Type::Landed:
                {
                    SW_LOG_INFO_ID( "Scavenger.Landed", "[Scavenger] landed on '%#' - scrap worth %#", event._id.c_str(), event._value );
                    break;
                }
                case Type::PlayerDied:
                {
                    SW_LOG_INFO_ID( "Scavenger.CrewDied", "[Scavenger] crew member %# died", event._player.value() );
                    break;
                }
                case Type::FinePaid:
                {
                    _fine = event._value;
                    break;
                }
                case Type::ScrapSold:
                {
                    SW_LOG_INFO_ID( "Scavenger.Sold", "[Scavenger] sold for %# credits (quota %# of %#)", event._value, getFulfilled(), getQuota() );
                    break;
                }
                case Type::QuotaMet:
                {
                    if ( requireExpedition().getQuota().getCycle() >= _cyclesToWin )
                        result = MatchResult::Win;
                    break;
                }
                case Type::QuotaMissed:
                {
                    result = requireExpedition().getQuota().getResult();
                    break;
                }
                default:
                {
                    break;
                }
            }
        }
        if ( result == MatchResult::Ongoing )
            return;
        finishMatch( result );
        SW_LOG_INFO_ID( "Scavenger.Ended", "[Scavenger] %# - credits %#", result == MatchResult::Win ? "quota met" : "quota missed", getCredits() );
    }

    void ScavengerGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        MinigameResultValue::addMoney( outListValue, requireExpedition().getCredits() - _pCatalog->getQuotaSettings()._startCredits );
    }

    bool ScavengerGameModeComponent::isPlayerInShip() const
    {
        const ScavengerExpedition::CrewMember* const pPlayer = requireExpedition().findCrewMember( ScavengerGameModeComponentInternal::kPlayer );
        return pPlayer != nullptr && pPlayer->_areaID == ScavengerFacility::getShipAreaID();
    }

    int32 ScavengerGameModeComponent::countCarried() const
    {
        int32 count = 0;
        for ( int32 player = 0; player < requireExpedition().getCrewCount(); ++player )
        {
            count += requireExpedition().findCrewMember( player )->_carry.getCount();
        }
        return count;
    }

    float32 ScavengerGameModeComponent::computeDayRatio() const
    {
        const ScavengerDayDef& day = requireBound( _pCatalog ).getDaySettings();
        return MathUtil::saturate( requireExpedition().getHoursOnMoon() / ( day._departHour - day._arrivalHour ) );
    }

    const ShopDef* ScavengerGameModeComponent::findTerminal() const
    {
        return requireBound( _pShopCatalog ).find( requireBound( _pCatalog ).getTerminalShopID() );
    }

    int32 ScavengerGameModeComponent::computeTerminalPrice( const hashed_string& itemID ) const
    {
        return requireExpedition().getShop().computeBuyPrice( requireBound( _pCatalog ).getTerminalShopID(), itemID ).value_or( 0 );
    }

    int32 ScavengerGameModeComponent::getHour() const
    {
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        return pState != nullptr ? pState->getClock().getWholeHour() : 0;
    }

    int32 ScavengerGameModeComponent::computeWeatherPercent( const hashed_string& valueName ) const
    {
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        const float32                   value  = pState != nullptr ? pState->getWeather().computeValue( valueName ) : 0.0f;
        return MathUtil::roundToInt<int32>( ScavengerExpedition::toWeatherScale( value ) * constant::ratio::kPercent<float32> );
    }

    void ScavengerGameModeComponent::serializeGameState( StateIO& io )
    {
        using Internal = ScavengerGameModeComponentInternal;
        io.header( Internal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 원정은 지갑 · 깃발 · 창고를 빌린다 — 지역 사본에 읽으면 빌린 주소가 사본을 가리킨다. 새로 연 원정에 바로 읽는다(거절되면 베이스가 앞 상태로 되돌린다).
        if ( io.validate( isStarted() ) == false ) // 카탈로그는 `startGame` 이 묶는다
            return;
        if ( io.isReading() && initializeExpedition() == false )
        {
            SW_LOG_ERROR_ID( "Scavenger.StateNeedsCatalog", "Scavenger game mode: the expedition refused to open for the state read" );
            io.fail();
            return;
        }
        if ( io.validateFilled( _expedition ) == false )
            return;
        io.value( _wallet );
        io.value( _flags );
        io.value( *_storage );    // 원정이 있으면 창고도 있다(`initializeExpedition`)
        io.value( *_expedition ); // 위협 · 사람 비트 · 받아 둔 명령 · 승무원 걸음 · 결과는 상태 칸이다(`GameModeComponent::serializeState`)
        for ( const ScavengerThreat& threat : _listThreat )
        {
            io.validate( io.isReading() == false || _pCatalog->findThreat( threat._entryID ) != nullptr ); // 모르는 괴물은 걸음에서 정의를 못 찾는다
        }
        const size_t crewCount = static_cast<size_t>( requireExpedition().getCrewCount() );
        io.validate( isStarted() == false || ( _listStep.size() == crewCount && _listCommand.size() == crewCount ) ); // 연 판의 걸음 · 받아 둔 명령은 승무원 번호로 짚는다(`startGame` 이 수를 맞춘다)
        io.end();
    }
} // namespace sw
