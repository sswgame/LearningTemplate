#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    namespace
    {
        struct ScavengerGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "SCGM", 4 }; ///< 4: 가방 슬롯에 부옵션 · 강화 실패 누적. 옛 판은 읽지 않는다
            static constexpr int32      kPlayer = 0;               ///< 늘 사람이 잡는 승무원(카메라 · 감시 값의 주인)
            /** @brief 축 방향과 이웃 방향이 이만큼은 맞아야 그 이웃으로 본다(내적). */
            static constexpr float32 kNeighborAlignment = 0.5f;
            static constexpr float32 kPercent           = 100.0f;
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
        const ScavengerExpeditionData data{ *_pCatalog, *_pWeatherCatalog, *_pThreatTable, *_pShopCatalog, *_pItemCatalog };
        optional<ScavengerExpedition> made = ScavengerExpedition::make( data, _wallet, pState->getClock(), pState->getWeather(), _flags, *_storage, _seed, _crewCount );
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
        const expected<const ItemDef*> unlockItem = _pItemCatalog->require( _unlockItem );
        const expected<const ItemDef*> speedItem  = _pItemCatalog->require( _speedItem );
        const expected<const ItemDef*> radioItem  = _pItemCatalog->require( _radioItem );
        const bool                     bToolItems = unlockItem.has_value() && speedItem.has_value();
        if ( bToolItems && radioItem.has_value() )
            return true;
        SW_LOG_ERROR_ID( "Scavenger.UnknownItem", "Scavenger game mode: the item catalog lacks the unlock item '%#', the speed item '%#' or the radio item '%#' - the expedition does not open", _unlockItem.c_str(),
                         _speedItem.c_str(), _radioItem.c_str() );
        return false;
    }

    bool ScavengerGameModeComponent::startGame()
    {
        const bool bCatalogs = acquireBoundCatalog( _pCatalog ) && acquireBoundCatalog( _pItemCatalog ) && acquireRequired( _threatTable, _pThreatTable ) && acquireRequired( _shopCatalog, _pShopCatalog ) &&
                               acquireRequiredSnapshot( _weatherCatalog, _pWeatherCatalog );
        if ( bCatalogs == false || validateKeys() == false )
            return false;
        const ScavengerDayDef& day = _pCatalog->getDaySettings();
        GameStateDesc          settings;
        settings._clock._dayLength = day._dayLength;
        settings._clock._startHour = day._arrivalHour;
        settings._clock._duskHour  = day._duskHour;
        settings._pWeatherCatalog  = _pWeatherCatalog;
        settings._weatherSeed      = _seed;
        if ( GameStateComponent::openOnOwner( *this, settings ) == nullptr )
            return false; // 까닭은 월드 상태가 남겼다
        if ( initializeExpedition() == false )
            return false;
        updateClock();
        _listCommand.assign( static_cast<size_t>( _crewCount ), ScavengerCommand{} );
        _listStep.assign( static_cast<size_t>( _crewCount ), Countdown{} );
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
            _humanMask |= 1u << static_cast<uint32>( player );
        ScavengerCommand& pending = _listCommand[static_cast<size_t>( player )];
        pending._moveTo           = command._moveTo;
        if ( command._buyItemID.empty() == false )
            pending._buyItemID = command._buyItemID;
        if ( command._toggleDoorID.empty() == false )
            pending._toggleDoorID = command._toggleDoorID;
        if ( command._bUseTriggered == SW_TRUE )
            pending._bUseTriggered = SW_TRUE;
        if ( command._bLeverTriggered == SW_TRUE )
            pending._bLeverTriggered = SW_TRUE;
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

    void ScavengerGameModeComponent::setRemoteSeats( uint32 mask )
    {
        _humanMask &= ~( _remoteMask & ~mask ); // 나간 사람의 승무원은 봇이 이어받는다
        _remoteMask = mask;
    }

    bool ScavengerGameModeComponent::isHuman( int32 player ) const
    {
        if ( isAutoPlayOn() )
            return false;
        return player == ScavengerGameModeComponentInternal::kPlayer || ( ( _humanMask | _remoteMask ) & ( 1u << static_cast<uint32>( player ) ) ) != 0;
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
        const ScavengerCrewMember* const pFrom = requireExpedition().findCrewMember( from );
        const ScavengerCrewMember* const pTo   = requireExpedition().findCrewMember( to );
        if ( pFrom == nullptr || pTo == nullptr )
            return kNoPath;
        if ( pFrom->_areaID == pTo->_areaID )
            return 0;
        const ScavengerFacility& facility = requireExpedition().getFacility();
        vector<hashed_string>    listArea;
        const bool               bPath = facility.getGraph().findPath( pFrom->_areaID, pTo->_areaID, facility.getFlags(), listArea );
        return bPath ? static_cast<int32>( listArea.size() ) - 1 : kNoPath;
    }

    optional<int32> ScavengerGameModeComponent::findCrewSteps() const
    {
        if ( _expedition.has_value() == false || _expedition->findCrewMember( 1 ) == nullptr )
            return nullopt;
        return computeCrewSteps( ScavengerGameModeComponentInternal::kPlayer, 1 );
    }

    hashed_string ScavengerGameModeComponent::findNeighborToward( int32 player, const float2& direction ) const
    {
        const ScavengerCrewMember* const pMember = requireExpedition().findCrewMember( player );
        const float32                    length  = direction.getLength();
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

    hashed_string ScavengerGameModeComponent::findStepToward( int32 player, const hashed_string& targetID ) const
    {
        const ScavengerCrewMember* const pMember  = requireExpedition().findCrewMember( player );
        const ScavengerFacility&         facility = requireExpedition().getFacility();
        vector<hashed_string>            listArea;
        const bool                       bPath = pMember != nullptr && facility.getGraph().findPath( pMember->_areaID, targetID, facility.getFlags(), listArea );
        return bPath && listArea.size() > 1 ? listArea[1] : hashed_string{}; // 길의 첫 방은 지금 있는 곳이다
    }

    ScavengerCommand ScavengerGameModeComponent::decideBot( int32 player ) const
    {
        ScavengerCommand                 command;
        const ScavengerCrewMember* const pMember = requireExpedition().findCrewMember( player );
        if ( pMember == nullptr || pMember->isDead() )
            return command;
        const ScavengerFacility& facility = requireExpedition().getFacility();
        const hashed_string&     ship     = ScavengerFacility::getShipAreaID();
        const bool               bInShip  = pMember->_areaID == ship;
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
        const bool bCompany = requireExpedition().getMoon()->_bCompany;
        if ( bCompany )
        {
            command._moveTo          = bInShip ? hashed_string{} : findStepToward( player, ship );
            command._bUseTriggered   = bInShip && requireExpedition().getShipScrap().empty() == false && bMayPullLever ? SW_TRUE : SW_FALSE;
            command._bLeverTriggered = bInShip && requireExpedition().getShipScrap().empty() && bMayPullLever ? SW_TRUE : SW_FALSE;
            return command;
        }
        if ( pMember->_carry.evaluatePickup() != ScavengerPickupResult::Ok )
        {
            command._moveTo        = bInShip ? hashed_string{} : findStepToward( player, ship );
            command._bUseTriggered = bInShip ? SW_TRUE : SW_FALSE;
            return command;
        }
        // 지금 닿는 고철 가운데 가장 가까운(지나는 칸이 적은) 것으로 간다.
        vector<hashed_string> listArea;
        hashed_string         nearest{};
        size_t                nearestStep = 0;
        for ( const ScavengerScrap& scrap : facility.getGroundScrap() )
        {
            if ( facility.getGraph().findPath( pMember->_areaID, scrap._areaID, facility.getFlags(), listArea ) == false )
                continue;
            if ( nearest.empty() == false && listArea.size() >= nearestStep )
                continue;
            nearest     = scrap._areaID;
            nearestStep = listArea.size();
        }
        if ( nearest.empty() && canUnlockDoor() )
        {
            // 닿는 고철이 없다 — 남은 것이 잠긴 문 뒤면 그 문 앞으로 간다.
            for ( const AreaLink& link : facility.getGraph().getLinks() )
            {
                const bool bLocked = facility.getGroundScrap().empty() == false && facility.canTraverse( link._from, link._to ) == false;
                if ( bLocked && facility.getGraph().findPath( pMember->_areaID, link._from, facility.getFlags(), listArea ) )
                    nearest = link._from;
            }
        }
        if ( nearest.empty() == false )
        {
            command._bUseTriggered = pMember->_areaID == nearest ? SW_TRUE : SW_FALSE;
            command._moveTo        = findStepToward( player, nearest );
            return command;
        }
        command._moveTo          = bInShip ? hashed_string{} : findStepToward( player, ship );
        command._bUseTriggered   = bInShip && pMember->_carry.getCount() > 0 ? SW_TRUE : SW_FALSE;
        command._bLeverTriggered = bInShip && pMember->_carry.getCount() == 0 && countCarried() == 0 && bMayPullLever ? SW_TRUE : SW_FALSE;
        return command;
    }

    void ScavengerGameModeComponent::use( int32 player )
    {
        const ScavengerCrewMember& member   = *requireExpedition().findCrewMember( player );
        const ScavengerFacility&   facility = requireExpedition().getFacility();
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
        const ScavengerCrewMember& member = *requireExpedition().findCrewMember( player );
        if ( member._areaID == ScavengerFacility::getShipAreaID() )
            (void)requireExpedition().takeOff();
    }

    void ScavengerGameModeComponent::applyCommand( int32 player, const ScavengerCommand& command, GameSeconds frameTime )
    {
        const ScavengerCrewMember* const pMember = requireExpedition().findCrewMember( player );
        Countdown&                       step    = _listStep[static_cast<size_t>( player )];
        (void)step.update( frameTime ); // 끝난 걸음인지는 아래 isActive 로 본다
        if ( pMember == nullptr || pMember->isDead() )
            return;
        const bool bStep = command._moveTo.empty() == false && step.isActive() == false;
        if ( bStep && requireExpedition().movePlayer( player, command._moveTo ) == ScavengerActionResult::Ok )
            step.start( _step.scaledBy( ( _storage->hasItem( _speedItem.key() ) ? _speedItemStepScale : 1.0f ) / pMember->_carry.computeSpeedScale() ) );
        if ( command._buyItemID.empty() == false && requireExpedition().getPhase() == ScavengerPhase::InOrbit )
        {
            const ShopResult bought = requireExpedition().buyFromTerminal( command._buyItemID, 1 );
            getSoundQueue().queueEvent( bought == ShopResult::Ok ? _boughtSound : _refusedSound );
            SW_LOG_INFO_ID( "Scavenger.Terminal", "[Scavenger] the terminal %# '%#' (shop result %#) - credits %#", bought == ShopResult::Ok ? "sold" : "refused", command._buyItemID.c_str(),
                            static_cast<int32>( bought ), getCredits() );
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
            return;
        }
        const ScavengerFacility& facility = requireExpedition().getFacility();
        const hashed_string&     ship     = ScavengerFacility::getShipAreaID();
        const hashed_string&     outside  = ScavengerFacility::getOutsideAreaID();
        for ( ScavengerThreat& threat : _listThreat )
        {
            (void)threat._lifeRemaining.update( GameSeconds{ deltaTime } ); // 수명이 다한 위협은 아래에서 뺀다
            if ( threat._stepRemaining.updateRepeat( GameSeconds{ deltaTime }, _threatStep, true ) == false )
                continue;
            // 가장 가까운 산 승무원 쪽으로 한 칸 간다. 우주선에는 들지 않고, 실내 위협은 바깥으로, 실외 위협은 실내로 나가지 않는다.
            vector<hashed_string> listArea;
            hashed_string         next{};
            size_t                nearestStep = 0;
            for ( int32 player = 0; player < requireExpedition().getCrewCount(); ++player )
            {
                const ScavengerCrewMember& member      = *requireExpedition().findCrewMember( player );
                const bool                 bInFacility = member.isDead() == false && member._areaID != ship;
                if ( bInFacility == false || facility.getGraph().findPath( threat._areaID, member._areaID, facility.getFlags(), listArea ) == false )
                    continue;
                if ( nearestStep != 0 && listArea.size() >= nearestStep )
                    continue;
                nearestStep = listArea.size();
                next        = listArea.size() > 1 ? listArea[1] : threat._areaID;
            }
            const bool bStays = next.empty() || ( threat._bIndoor == SW_TRUE ) == ( next == outside );
            if ( bStays == false || next == threat._areaID )
                threat._areaID = next;
        }
        // 피해는 움직임이 끝난 뒤에 준다 — 모두 죽으면 원정이 떠나 위협 목록의 뜻이 바뀐다.
        for ( const ScavengerThreat& threat : _listThreat )
        {
            const bool bStepped = threat._stepRemaining.getRemaining() > _threatStep.toSecondsFloat32() - deltaTime;
            for ( int32 player = 0; bStepped && player < requireExpedition().getCrewCount(); ++player )
            {
                if ( requireExpedition().findCrewMember( player )->_areaID == threat._areaID )
                    (void)requireExpedition().applyDamage( player, _threatDamage ); // 죽은 사람 · 떠난 뒤에는 0 이다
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

    void ScavengerGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isReplica() )
            return; // 판은 서버가 돌리고 받은 상태를 읽는다
        const float32 deltaTime = frameTime.count();
        for ( int32 player = 0; player < requireExpedition().getCrewCount(); ++player )
        {
            const ScavengerCommand command              = isHuman( player ) ? _listCommand[static_cast<size_t>( player )] : decideBot( player );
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
        using Kind         = ScavengerEvent::Kind;
        MatchResult result = MatchResult::Ongoing;
        _listEvent.clear();
        requireExpedition().pollEvents( _listEvent );
        for ( const ScavengerEvent& event : _listEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._kind] );
            switch ( event._kind )
            {
                case Kind::ThreatSpawned:
                {
                    const vector<AreaDef>& listArea = requireExpedition().getFacility().getGraph().getAreas();
                    if ( listArea.empty() )
                        break; // 낸 뒤 같은 걸음에 떠났다
                    ScavengerThreat threat;
                    threat._areaID  = event._bIndoor == SW_TRUE ? listArea.back()._id : ScavengerFacility::getOutsideAreaID(); // 실내 위협은 가장 나중 방에서 나온다
                    threat._spawnID = static_cast<uint32>( event._value );
                    threat._stepRemaining.start( _threatStep );
                    threat._lifeRemaining.start( _threatLife );
                    threat._bIndoor = event._bIndoor;
                    _listThreat.push_back( threat );
                    break;
                }
                case Kind::Landed:
                {
                    SW_LOG_INFO_ID( "Scavenger.Landed", "[Scavenger] landed on '%#' - scrap worth %#", event._id.c_str(), event._value );
                    break;
                }
                case Kind::PlayerDied:
                {
                    SW_LOG_INFO_ID( "Scavenger.CrewDied", "[Scavenger] crew member %# died", event._player.value() );
                    break;
                }
                case Kind::ScrapSold:
                {
                    SW_LOG_INFO_ID( "Scavenger.Sold", "[Scavenger] sold for %# credits (quota %# of %#)", event._value, getFulfilled(), getQuota() );
                    break;
                }
                case Kind::QuotaMet:
                {
                    if ( requireExpedition().getQuota().getCycle() >= _cyclesToWin )
                        result = MatchResult::Win;
                    break;
                }
                case Kind::QuotaMissed:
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

    bool ScavengerGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        const ScavengerCrewMember* const pPlayer  = _expedition.has_value() ? _expedition->findCrewMember( ScavengerGameModeComponentInternal::kPlayer ) : nullptr; // 열기 전에는 초점이 없다
        const AbsolutePosition           position = pPlayer != nullptr ? computeAreaPosition( pPlayer->_areaID ) : AbsolutePosition{};
        return answerCameraFocus( position._value, outFocusObject, outFocusPosition );
    }

    bool ScavengerGameModeComponent::isPlayerInShip() const
    {
        const ScavengerCrewMember* const pPlayer = requireExpedition().findCrewMember( ScavengerGameModeComponentInternal::kPlayer );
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
        return pState != nullptr ? pState->getClock().getHourInt() : 0;
    }

    int32 ScavengerGameModeComponent::computeWeatherPercent( const hashed_string& valueName ) const
    {
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        const float32                   value  = pState != nullptr ? pState->getWeather().computeValue( valueName ) : 0.0f;
        return MathUtil::roundToInt<int32>( ScavengerExpedition::toWeatherScale( value ) * ScavengerGameModeComponentInternal::kPercent );
    }

    void ScavengerGameModeComponent::serializeGameState( StateIO& io )
    {
        using Internal = ScavengerGameModeComponentInternal;
        io.header( Internal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 원정은 지갑 · 깃발 · 창고를 빌린다 — 지역 사본에 읽으면 빌린 주소가 사본을 가리킨다. 새로 연 원정에 바로 읽는다(거절되면 베이스가 앞 상태로 되돌린다).
        if ( io.check( isStarted() ) == false ) // 카탈로그는 `startGame` 이 묶는다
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
        const size_t crewCount = static_cast<size_t>( requireExpedition().getCrewCount() );
        io.check( isStarted() == false || ( _listStep.size() == crewCount && _listCommand.size() == crewCount ) ); // 연 판의 걸음 · 받아 둔 명령은 승무원 번호로 짚는다(`startGame` 이 수를 맞춘다)
        io.end();
    }
} // namespace sw
