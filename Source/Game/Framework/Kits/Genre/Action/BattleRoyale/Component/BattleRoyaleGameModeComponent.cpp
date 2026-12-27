#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/Component/BattleRoyaleGameModeComponent.h"

#include "Core/Algorithm/NearestTracker.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/FlashbangComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        struct BattleRoyaleGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "BRGM" };

            // 한 씨앗에서 갈래마다 다른 수열을 뽑는 소금이다.
            static constexpr uint32 kFlightSalt = 1;
            static constexpr uint32 kPersonSalt = 2;
            static constexpr uint32 kLootSalt   = 3;
            // 4 는 위험 지대 · 차 난수다(`kFieldSalt`).

            static constexpr uint32 kMinPersonBytes = 30; ///< 사람 하나(무기 상태 · 남은 시간을 뺀 최소): 시각(4) + 깃발(1) + 자리(12) + 땅 높이(4) + 단계(1) + 총(4) + 길 점 수(4)

            static constexpr float32 kAttackRangeRatio = 0.8f; ///< 컴퓨터는 사거리의 이 비율까지 다가간다(사거리 끝에서 멈칫거리지 않게)
            static constexpr float32 kMinDirection     = MathUtil::kCoarseEpsilon;
            static constexpr float32 kRouteReach       = 0.3f; ///< 길의 점에 닿았다고 보는 거리(m)

            static constexpr uint32  kFieldSalt        = 4;     ///< 디렉터 씨앗의 갈래 소금(비행 1 · 사람 2 · 전리품 3 다음)
            static constexpr float32 kBlastFalloff     = 0.5f;  ///< 파편 · 폭격 피해는 가장자리에서 이만큼 준다
            static constexpr float32 kHeardHold        = 1.5f;  ///< 방향 표시가 남는 시간(초)
            static constexpr float32 kProneEyeHeight   = 0.4f;  ///< 엎드린 눈높이(m)
            static constexpr float32 kPingRange        = 30.0f; ///< 핑이 적 · 이동 지점을 고르는 거리(m)
            static constexpr float32 kLongShotDistance = 60.0f; ///< 상태 줄의 조준 배율을 재는 거리(m)
            static constexpr float32 kPercent          = 100.0f;
            static constexpr float32 kItemPingRange    = 6.0f;

            /** @brief @p from 에서 @p to 쪽 방향(길이 1, 같은 자리면 0)입니다. */
            static float2 makeDirection( const float2& from, const float2& to ) { return ( to - from ).normalizedOr( float2{ 0.0f, 0.0f }, kMinDirection ); }
        };
    } // namespace

    BattleRoyaleGameModeComponent::BattleRoyaleGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pWeaponCatalog{}
        , _pProjectileCatalog{}
        , _pItemCatalog{}
        , _pLootCatalog{}
        , _terrain{}
        , _match{}
        , _flightPath{}
        , _listPerson{}
        , _listEvent{}
        , _listZoneEvent{}
        , _groundItemRevision{ 0 }
        , _command{}
        , _bFireQueued{ SW_FALSE }
        , _bFirstPerson{ SW_FALSE }
        , _bHeardShot{ SW_FALSE }
        , _bBotHeld{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    BattleRoyaleGameModeComponent::~BattleRoyaleGameModeComponent() = default;

    optional<BattleRoyaleMatch> BattleRoyaleGameModeComponent::makeMatch() const
    {
        optional<BattleRoyaleMatch> match = BattleRoyaleMatch::make( *_pCatalog, *_pItemCatalog, _pLootCatalog.get(), _matchSeed, _terrain );
        if ( match.has_value() == false )
        {
            SW_LOG_ERROR_ID( "BattleRoyale.OpenFailed", "Battle royale game mode: the match refused the catalog (map size or supply drop loot) - the match does not open" );
            return nullopt;
        }
        for ( int32 squad = 0; squad < _squadCount; ++squad )
        {
            fixed_string<constant::buffer::kMax32> name;
            formatstring( name, "Squad%#", squad );
            const int32 team = match->addTeam( hashed_string( name.view() ) );
            for ( int32 member = 0; member < _squadSize; ++member )
            {
                if ( match->addPlayer( team ).has_value() )
                    continue;
                SW_LOG_ERROR_ID( "BattleRoyale.PersonRefused", "Battle royale game mode: the catalog player settings were refused - the match does not open" );
                return nullopt;
            }
        }
        return match;
    }

    bool BattleRoyaleGameModeComponent::makeFlightPath()
    {
        return BattleRoyaleFlightPath::tryMakeRandom( _pCatalog->getFlightSettings(), _pCatalog->getMapSize(), DeterministicRandom32::deriveSeed( _matchSeed, BattleRoyaleGameModeComponentInternal::kFlightSalt ), _flightPath );
    }

    bool BattleRoyaleGameModeComponent::prepareDrop()
    {
        using Internal = BattleRoyaleGameModeComponentInternal;
        if ( makeFlightPath() == false )
            return false; // 비행 설정이 범위 밖이면 키트가 오류를 남긴다
        _listPerson.clear();
        for ( int32 person = 0; person < requireMatch().getPlayerCount(); ++person )
        {
            Person entry;
            entry._jumpTime = _random.nextRange( _flightPath.computeJumpOpenTime(), _flightPath.computeJumpCloseTime() );
            if ( equipWeapon( entry, 0 ) == false )
                return false; // 총 목록은 여는 순간 이미 봤다
            entry._weapon.addReserveAmmo( _startReserveAmmo );
            _listPerson.push_back( std::move( entry ) );
        }
        _listGroundItem.clear();
        if ( _pLootCatalog != nullptr )
        {
            vector<BattleRoyaleLootSpawnPoint> listSpot;
            for ( const float2& position : _listLootPosition )
            {
                listSpot.push_back( BattleRoyaleLootSpawnPoint{ position, _lootSpotKind } );
            }
            (void)BattleRoyaleGroundItem::placeMapLoot( *_pCatalog, *_pLootCatalog, listSpot, DeterministicRandom32::deriveSeed( _matchSeed, Internal::kLootSalt ), _listGroundItem );
        }
        ++_groundItemRevision;
        return true;
    }

    bool BattleRoyaleGameModeComponent::startGame()
    {
        const bool bBound = acquireBoundCatalog( _pCatalog ) && acquireBoundCatalog( _pWeaponCatalog ) && acquireBoundCatalog( _pProjectileCatalog ) && acquireBoundCatalog( _pItemCatalog );
        if ( bBound == false || validateWeapons() == false )
            return false;
        const bool bNeedsLoot = _listLootPosition.empty() == false || _pCatalog->getSupplyDropSettings()._listTime.empty() == false;
        _pLootCatalog.reset();
        if ( bNeedsLoot && acquireRequired( _lootDataPath, _pLootCatalog ) == false )
            return false;
        if ( _listLootPosition.empty() == false && _pCatalog->findLootSpot( _lootSpotKind ) == nullptr )
        {
            SW_LOG_ERROR_ID( "BattleRoyale.UnknownLootSpot", "Battle royale game mode: loot spot '%#' is not in the catalog - the match does not open", _lootSpotKind.c_str() );
            return false;
        }
        _matchSeed                              = WorldSeed::makeForWorld( *this, _seed ).getValue(); // 다음 구역 · 비행 경로 · 전리품은 서버만 안다
        _random                                 = DeterministicRandom32( DeterministicRandom32::deriveSeed( _matchSeed, BattleRoyaleGameModeComponentInternal::kPersonSalt ) );
        const GameObjectManager* const pManager = findManager();
        SW_ASSERT( pManager != nullptr && "a game mode starts inside a scene" );
        _terrain.initialize( *pManager, BattleRoyaleBodyDesc{ _groundHeight, _bodyRadius, _eyeHeight } );
        _match.reset(); // 못 연 판은 앞 판을 남기지 않는다(사람 목록도 함께 비운다)
        _listPerson.clear();
        optional<BattleRoyaleMatch> opened = makeMatch();
        if ( opened.has_value() == false )
            return false;
        _match.emplace( std::move( *opened ) );
        if ( prepareDrop() == false )
            return false;
        _timer.reset();
        _command     = BattleRoyaleCommand{};
        _bFireQueued = SW_FALSE;
        resetField();
        return true;
    }

    void BattleRoyaleGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "BattleRoyale.Started", "[BattleRoyale] %# squads of %# on the plane, %# item piles on the ground - the player input arrives as commands (move, fire, use)", _squadCount,
                        _squadSize, _listGroundItem.size() );
    }

    bool BattleRoyaleGameModeComponent::submitPlayerInput( const BattleRoyaleCommand& command )
    {
        if ( isAcceptingInput() == false || command._move.isFinite() == false )
            return false;
        if ( command._bFireHeld && _command._bFireHeld == false )
            _bFireQueued = SW_TRUE;
        const BattleRoyalePlayer* const pPlayer = requireMatch().findPlayer( kPlayer );
        const bool                      bDead   = pPlayer != nullptr && pPlayer->isDead();
        if ( command._bUsePressed && bDead )
        {
            const optional<int32> next = requireMatch().findSpectatorTarget( kPlayer, getCameraPerson() );
            if ( next.has_value() )
                _spectatorTarget = *next;
        }
        if ( command._bViewPressed && _viewPolicy == BattleRoyaleViewPolicy::Any )
            _bFirstPerson = _bFirstPerson == SW_TRUE ? SW_FALSE : SW_TRUE;
        const BattleRoyaleCommand previous = _command;
        _command                           = command;
        _command._move                     = command._move.clampedToLength( 1.0f );
        _command._bUsePressed |= previous._bUsePressed;
        _command._bPronePressed |= previous._bPronePressed;
        _command._bThrowPressed |= previous._bThrowPressed;
        _command._bItemPressed |= previous._bItemPressed;
        _command._bSeatPressed |= previous._bSeatPressed;
        return true;
    }

    AbsolutePosition BattleRoyaleGameModeComponent::getPersonPosition( int32 person ) const
    {
        if ( person < 0 || person >= getPersonCount() )
            return AbsolutePosition{}; // 사람 목록은 판이 열린 뒤에만 찬다 — 열리기 전의 카메라 질의도 여기서 원점이다
        const BattleRoyalePlayer* const pPlayer = requireMatch().findPlayer( person );
        if ( pPlayer == nullptr )
            return AbsolutePosition{};
        const Person& entry = _listPerson[static_cast<size_t>( person )];
        if ( entry._bJumped == SW_FALSE )
        {
            const float2 plane = _flightPath.computePosition( _flightTime );
            return AbsolutePosition::fromGround( plane, _groundHeight + _flightPath._altitude );
        }
        if ( entry._skydiver.isLanded() == false )
            return AbsolutePosition{ entry._skydiver.getPosition() };
        return toAbsolute( pPlayer->_position );
    }

    float32 BattleRoyaleGameModeComponent::computePlayerHealthRatio() const
    {
        const BattleRoyalePlayer* const pPlayer = requireMatch().findPlayer( kPlayer );
        if ( pPlayer == nullptr || pPlayer->isAlive() == false )
            return 0.0f;
        return pPlayer->_healthStateMachine.getHealthRatio();
    }

    bool BattleRoyaleGameModeComponent::isPlayerDowned() const
    {
        const BattleRoyalePlayer* const pPlayer = requireMatch().findPlayer( kPlayer );
        return pPlayer != nullptr && pPlayer->isDowned();
    }

    BattleRoyaleDropPhase BattleRoyaleGameModeComponent::getPlayerDropPhase() const
    {
        if ( _listPerson.empty() || _listPerson[kPlayer]._bJumped == SW_FALSE )
            return BattleRoyaleDropPhase::OnPlane;
        return _listPerson[kPlayer]._skydiver.isLanded() ? BattleRoyaleDropPhase::Landed : BattleRoyaleDropPhase::Falling;
    }

    bool BattleRoyaleGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( getPersonPosition( getCameraPerson() )._value, outFocusObject, outFocusPosition );
    }

    int32 BattleRoyaleGameModeComponent::getCameraPerson() const
    {
        if ( _match.has_value() == false )
            return kPlayer;
        const BattleRoyalePlayer* const pPlayer = requireMatch().findPlayer( kPlayer );
        if ( pPlayer == nullptr || pPlayer->isDead() == false )
            return kPlayer;
        const optional<int32> killer = findDeathcamTarget();
        if ( killer.has_value() )
            return *killer;
        const BattleRoyalePlayer* const pTarget = requireMatch().findPlayer( _spectatorTarget );
        if ( pTarget != nullptr && pTarget->isDead() == false )
            return _spectatorTarget;
        const optional<int32> next = requireMatch().findSpectatorTarget( kPlayer, _spectatorTarget );
        return next.has_value() ? *next : kPlayer;
    }

    void BattleRoyaleGameModeComponent::landPerson( int32 person )
    {
        const float3  landing = _listPerson[static_cast<size_t>( person )]._skydiver.getPosition();
        const float32 mapSize = _pCatalog->getMapSize();
        const float2  inMap{ MathUtil::clamp( landing._x, 0.0f, mapSize ), MathUtil::clamp( landing._z, 0.0f, mapSize ) };
        requireMatch().setPlayerPosition( person, _terrain.findStandingSpot( inMap, mapSize ) );
    }

    void BattleRoyaleGameModeComponent::stepDrop( StepSeconds step )
    {
        const float32 deltaTime = step.count();
        using Internal          = BattleRoyaleGameModeComponentInternal;
        _flightTime += deltaTime;
        const bool  bAutoPlay   = isAutoPlayOn();
        const bool  bForced     = _flightTime >= _flightPath.computeJumpCloseTime();
        const bool  bJumpOpen   = _flightPath.canJump( _flightTime );
        int32       landedCount = 0;
        const int32 personCount = getPersonCount();
        for ( int32 person = 0; person < personCount; ++person )
        {
            Person&    entry  = _listPerson[static_cast<size_t>( person )];
            const bool bHuman = person == kPlayer && bAutoPlay == false;
            if ( entry._bJumped == SW_FALSE )
            {
                const bool bWants    = bHuman ? _command._bUsePressed : _flightTime >= entry._jumpTime;
                const bool bJumpsNow = bWants && bJumpOpen;
                if ( bForced == false && bJumpsNow == false )
                    continue;
                const float2 plane = _flightPath.computePosition( _flightTime );
                entry._bJumped     = SW_TRUE;
                if ( person == kPlayer )
                    getSoundQueue().queueEvent( _jumpSound );
                entry._skydiver.initialize( _pCatalog->getFallSettings(), float3( plane._x, _groundHeight + _flightPath._altitude, plane._y ), _groundHeight );
                continue;
            }
            if ( entry._skydiver.isLanded() )
            {
                ++landedCount;
                continue;
            }
            const float3            position = entry._skydiver.getPosition();
            const BattleRoyaleZone& zone     = requireMatch().getZone();
            float2                  steer    = bHuman ? _command._move : Internal::makeDirection( float2{ position._x, position._z }, zone.getNextCenter() );
            if ( bHuman == false )
            {
                // 지금 조종대로 내리면 다음 구역 안이라는 예측이 나오면 더 흘러가지 않게 조종을 놓는다(낙하 속도 · 낙하산 고도는 그대로다).
                const float3 landing = entry._skydiver.predictLanding( steer );
                if ( float2::getDistance( float2{ landing._x, landing._z }, zone.getNextCenter() ) <= zone.getNextRadius() )
                    steer = float2{ 0.0f, 0.0f };
            }
            const SkydivePhase stageBefore = entry._skydiver.getStage();
            if ( bHuman && _command._bUsePressed )
                (void)entry._skydiver.tryOpenParachute(); // 이미 폈으면 할 일이 없다
            entry._skydiver.update( deltaTime, steer );
            const bool bOpened = stageBefore != SkydivePhase::Parachute && entry._skydiver.getStage() == SkydivePhase::Parachute;
            if ( person == kPlayer && bOpened )
                getSoundQueue().queueEvent( _parachuteSound );
            if ( entry._skydiver.isLanded() )
                landPerson( person );
        }
        _command._bUsePressed = false;
        _bFireQueued          = SW_FALSE;
        if ( landedCount < personCount )
            return;
        _phase = BattleRoyalePhase::Battle;
        requireMatch().start();
        SW_LOG_INFO_ID( "BattleRoyale.BattleStarted", "[BattleRoyale] everyone landed - %# people, zone radius %#", requireMatch().countRemainingPlayers(), requireMatch().getZone().getRadius() );
    }

    template <typename TPredicate>
    optional<int32> BattleRoyaleGameModeComponent::findNearestPerson( int32 person, float32 range, TPredicate isCandidate ) const
    {
        const BattleRoyalePlayer&               self = *requireMatch().findPlayer( person );
        NearestTracker<int32, NearestTie::Last> nearest( range * range ); // 같은 거리면 번호가 큰 쪽
        for ( int32 other = 0; other < requireMatch().getPlayerCount(); ++other )
        {
            if ( other == person )
                continue;
            const BattleRoyalePlayer& candidate = *requireMatch().findPlayer( other );
            if ( isCandidate( candidate ) )
                nearest.offer( float2::getDistanceSquared( self._position, candidate._position ), other );
        }
        return nearest.getBest();
    }

    optional<int32> BattleRoyaleGameModeComponent::findNearestEnemy( int32 person ) const
    {
        const int32 team = requireMatch().findPlayer( person )->_team;
        return findNearestPerson( person, _pCatalog->getMapSize() * 2.0f, [team]( const BattleRoyalePlayer& other )
        { return other._team != team && other.isAlive(); } );
    }

    optional<int32> BattleRoyaleGameModeComponent::findVisibleEnemy( int32 person, float32 range ) const
    {
        const BattleRoyalePlayer& self = *requireMatch().findPlayer( person );
        optional<int32>           found{};
        float32                   bestSquared = range * range;
        for ( int32 other = 0; other < requireMatch().getPlayerCount(); ++other )
        {
            const BattleRoyalePlayer& candidate       = *requireMatch().findPlayer( other );
            const float32             distanceSquared = float2::getDistanceSquared( self._position, candidate._position );
            const bool                bCloser         = other != person && distanceSquared <= bestSquared;
            const bool                bStandingEnemy  = candidate._team != self._team && candidate.isAlive();
            if ( bCloser == false || bStandingEnemy == false )
                continue;
            if ( canSee( person, self._position, candidate, other ) == false )
                continue;
            bestSquared = distanceSquared;
            found       = other;
        }
        return found;
    }

    optional<int32> BattleRoyaleGameModeComponent::findDownedMate( int32 person, float32 range ) const
    {
        const int32 team = requireMatch().findPlayer( person )->_team;
        return findNearestPerson( person, range, [team]( const BattleRoyalePlayer& other )
        { return other._team == team && other.isDowned(); } );
    }

    void BattleRoyaleGameModeComponent::walkRoute( int32 person, const float2& goal, StepSeconds step )
    {
        const float32 deltaTime = step.count();
        using Internal          = BattleRoyaleGameModeComponentInternal;
        Person&      entry      = _listPerson[static_cast<size_t>( person )];
        const float2 position   = requireMatch().findPlayer( person )->_position;
        if ( entry._routeHold.updateRepeat( step, _botRouteInterval, true ) )
            _terrain.findRoute( position, goal, entry._listRoute );
        while ( entry._listRoute.size() > 1 && float2::getDistance( position, entry._listRoute.front() ) <= Internal::kRouteReach )
        {
            entry._listRoute.erase( entry._listRoute.begin() );
        }
        if ( entry._listRoute.empty() == false )
            movePerson( person, Internal::makeDirection( position, entry._listRoute.front() ), _botSpeed, deltaTime );
    }

    void BattleRoyaleGameModeComponent::movePerson( int32 person, const float2& direction, float32 speed, float32 deltaTime )
    {
        const float32 length = direction.getLength();
        if ( length < BattleRoyaleGameModeComponentInternal::kMinDirection )
            return;
        const float32 mapSize  = _pCatalog->getMapSize();
        const float2  step     = direction * ( speed * deltaTime ); // 길이 1 이하다 — 사람은 `submitPlayerInput` 이 자르고 컴퓨터는 `makeDirection` 이 정규화한다
        const float2  position = _terrain.walk( requireMatch().findPlayer( person )->_position, step );
        requireMatch().setPlayerPosition( person, float2{ MathUtil::clamp( position._x, 0.0f, mapSize ), MathUtil::clamp( position._y, 0.0f, mapSize ) } );
        reportStepNoise( person );
    }

    bool BattleRoyaleGameModeComponent::validateWeapons() const
    {
        bool bValid = _listWeaponID.empty() == false;
        for ( const CatalogKey<WeaponDef>& weaponID : _listWeaponID )
        {
            const WeaponDef* const     pWeapon     = _pWeaponCatalog->find( weaponID.key() );
            const ProjectileDef* const pProjectile = pWeapon != nullptr ? _pProjectileCatalog->find( pWeapon->_projectileID.key() ) : nullptr;
            const bool                 bUsable     = pProjectile != nullptr && pWeapon->canAccept( *pProjectile ) && _pItemCatalog->find( pWeapon->_itemID.key() ) != nullptr &&
                                                     _pItemCatalog->find( pWeapon->_ammoID.key() ) != nullptr;
            if ( bUsable == false )
            {
                SW_LOG_ERROR_ID( "BattleRoyale.WeaponRefused", "Battle royale game mode: weapon '%#' needs a projectile it accepts, an item and an ammo item in the tables - the match does not open",
                                 weaponID.c_str() );
            }
            bValid = bValid && bUsable;
        }
        if ( _listWeaponID.empty() )
            SW_LOG_ERROR_ID( "BattleRoyale.NoWeapon", "Battle royale game mode: the weapon list is empty - the match does not open" );
        return bValid;
    }

    bool BattleRoyaleGameModeComponent::equipWeapon( Person& inoutPerson, int32 weaponIndex ) const
    {
        if ( weaponIndex < 0 || static_cast<size_t>( weaponIndex ) >= _listWeaponID.size() )
            return false;
        const WeaponDef* const     pWeapon     = _pWeaponCatalog->find( _listWeaponID[static_cast<size_t>( weaponIndex )].key() );
        const ProjectileDef* const pProjectile = pWeapon != nullptr ? _pProjectileCatalog->find( pWeapon->_projectileID.key() ) : nullptr;
        if ( pProjectile == nullptr || inoutPerson._weapon.equip( *pWeapon, *pProjectile, 0, WorldSeed::makeForWorld( *this, 1u ) ) == false )
            return false;
        inoutPerson._weaponIndex = weaponIndex;
        for ( const hashed_string& attachmentID : inoutPerson._listAttachmentID )
        {
            const WeaponAttachmentDef* const pAttachment = _pWeaponCatalog->findAttachment( attachmentID );
            if ( pAttachment != nullptr )
                (void)inoutPerson._weapon.attach( *pAttachment ); // 새 총에 맞지 않는 부착물은 들고만 있는다
        }
        return true;
    }

    optional<int32> BattleRoyaleGameModeComponent::findWeaponIndex( const hashed_string& itemID ) const
    {
        for ( size_t weaponIndex = 0; weaponIndex < _listWeaponID.size(); ++weaponIndex )
        {
            const WeaponDef* const pWeapon = _pWeaponCatalog->find( _listWeaponID[weaponIndex].key() );
            if ( pWeapon != nullptr && pWeapon->_itemID.key() == itemID )
                return static_cast<int32>( weaponIndex );
        }
        return nullopt;
    }

    bool BattleRoyaleGameModeComponent::isAmmoItem( const hashed_string& itemID ) const
    {
        for ( const CatalogKey<WeaponDef>& weaponID : _listWeaponID )
        {
            const WeaponDef* const pWeapon = _pWeaponCatalog->find( weaponID.key() );
            if ( pWeapon != nullptr && pWeapon->_ammoID.key() == itemID )
                return true;
        }
        return false;
    }

    const ItemDef* BattleRoyaleGameModeComponent::findPlayerWeaponItem() const
    {
        return _listPerson.empty() ? nullptr : _pItemCatalog->find( _listPerson[kPlayer]._weapon.getDef()._itemID.key() );
    }

    int32 BattleRoyaleGameModeComponent::countSpareAmmo( int32 person ) const
    {
        const WeaponState& weapon = _listPerson[static_cast<size_t>( person )]._weapon;
        return weapon.getReserveAmmo() + requireMatch().findPlayer( person )->_inventory.getItemCount( weapon.getDef()._ammoID.key() );
    }

    void BattleRoyaleGameModeComponent::updateWeapon( int32 person, StepSeconds step )
    {
        WeaponState& weapon = _listPerson[static_cast<size_t>( person )]._weapon;
        weapon.update( step );
        BattleRoyalePlayer& player = *requireMatch().findPlayerMutable( person );
        if ( weapon.getMagazineAmmo() == 0 )
            (void)player._loadout.tryReload( weapon, player._inventory ); // 재장전 중이거나 탄이 없으면 그대로다
    }

    void BattleRoyaleGameModeComponent::fire( int32 person, bool bTriggerJustPressed, float32 hitChance )
    {
        Person&      entry       = _listPerson[static_cast<size_t>( person )];
        WeaponState& weapon      = entry._weapon;
        const bool   bWeaponBusy = weapon.isCoolingDown() || weapon.isReloading();
        if ( bWeaponBusy || entry._blind > 0.0f )
            return;
        if ( isDriver( person ) )
            return; // 운전석에서는 쏘지 못한다
        const optional<int32> target = findVisibleEnemy( person, weapon.getShot()._range );
        if ( target.has_value() == false )
            return;
        const float2  from     = requireMatch().findPlayer( person )->_position;
        const float2  to       = requireMatch().findPlayer( *target )->_position;
        const float32 distance = float2::getDistance( from, to );
        const float2  aim      = BattleRoyaleGameModeComponentInternal::makeDirection( from, to );
        Ray           ray;
        ray._origin                = float3{ from._x, _groundHeight + _eyeHeight, from._y };
        ray._direction             = float3::fromHorizontal( aim );
        const float32 scaledChance = hitChance * computeHitScale( person, *target, distance ); // 쏘면 퍼짐이 커지므로 당기기 전에 잰다
        WeaponShot    shot;
        if ( weapon.pullTrigger( ray, bTriggerJustPressed, shot ) != WeaponFireResult::Fired )
            return;
        entry._yaw = BattleRoyaleField::computeYaw( aim );
        reportShotNoise( person );
        const optional<int32> targetVehicle = findVehicleOf( *target );
        for ( size_t pellet = 0; pellet < shot._listRay.size() && requireMatch().findPlayer( *target )->isAlive(); ++pellet )
        {
            if ( _random.nextChance( scaledChance ) == false )
                continue;
            if ( targetVehicle.has_value() && _fieldRandom.nextChance( _pCatalog->getVehicleSettings()._coverChance ) )
            {
                _listVehicle[static_cast<size_t>( *targetVehicle )].applyHit( _pCatalog->getVehicleSettings(), weapon.getShot().computeDamage( distance, false ), _fieldRandom );
                continue;
            }
            BattleRoyaleHitZone hitZone = BattleRoyaleHitZone::Body;
            if ( _random.nextChance( _headChance ) )
                hitZone = BattleRoyaleHitZone::Head;
            else if ( _limbChance > 0.0f && _random.nextChance( _limbChance ) ) // 0 이면 뽑지 않아 난수열이 그대로다
                hitZone = BattleRoyaleHitZone::Limb;
            (void)requireMatch().applyDamage( *target, person, weapon.getShot().computeDamage( distance, hitZone == BattleRoyaleHitZone::Head ), hitZone ); // 결과는 알림으로 읽는다
        }
    }

    optional<float2> BattleRoyaleGameModeComponent::findWantedItem( int32 person, float32 range ) const
    {
        const BattleRoyalePlayer& player      = *requireMatch().findPlayer( person );
        const Person&             entry       = _listPerson[static_cast<size_t>( person )];
        const WeaponDef&          weapon      = entry._weapon.getDef();
        const bool                bNeedsAmmo  = countSpareAmmo( person ) < weapon._magazineSize;
        float32                   bestSquared = range * range;
        optional<float2>          best{};
        for ( const BattleRoyaleGroundItem& item : _listGroundItem )
        {
            const float32 distanceSquared = float2::getDistanceSquared( player._position, item._position );
            if ( distanceSquared > bestSquared )
                continue;
            const optional<int32> weaponIndex = findWeaponIndex( item._itemID );
            const bool            bBetter     = weaponIndex.has_value() && *weaponIndex > entry._weaponIndex;
            const bool            bAmmo       = bNeedsAmmo && item._itemID == weapon._ammoID.key() && player._inventory.hasRoomFor( item._itemID, item._count, item._quality );
            if ( bBetter == false && bAmmo == false )
                continue;
            bestSquared = distanceSquared;
            best        = item._position;
        }
        return best;
    }

    bool BattleRoyaleGameModeComponent::tryTakeItem( int32 person, const BattleRoyaleGroundItem& item )
    {
        BattleRoyalePlayer&   player      = *requireMatch().findPlayerMutable( person );
        Person&               entry       = _listPerson[static_cast<size_t>( person )];
        const optional<int32> weaponIndex = findWeaponIndex( item._itemID );
        if ( weaponIndex.has_value() )
        {
            if ( *weaponIndex <= entry._weaponIndex )
                return false;
            // 놓는 총의 탄은 챙긴다(자리가 모자라면 그만큼 버린다).
            // 새 총도 같은 부착물을 달아 본다(`equipWeapon`).
            const hashed_string oldAmmoID = entry._weapon.getDef()._ammoID.key();
            const int32         oldAmmo   = entry._weapon.getMagazineAmmo() + entry._weapon.getReserveAmmo();
            if ( equipWeapon( entry, *weaponIndex ) == false )
                return false;
            if ( oldAmmo > 0 )
                (void)player._inventory.addItem( oldAmmoID, oldAmmo );
            SW_LOG_INFO_ID( "BattleRoyale.WeaponTaken", "[BattleRoyale] person %# takes weapon '%#'", person, entry._weapon.getDef()._id.c_str() );
            return true;
        }
        if ( isAmmoItem( item._itemID ) )
        {
            const bool bRoom = player._inventory.hasRoomFor( item._itemID, item._count, item._quality );
            if ( bRoom )
                (void)player._inventory.addItem( item._itemID, item._count, item._quality ); // 자리를 봤다
            return bRoom;
        }
        if ( _pWeaponCatalog->findAttachment( item._itemID ) != nullptr )
            return attachItem( entry, item._itemID );
        if ( _pCatalog->findThrowable( item._itemID ) != nullptr || _pCatalog->findConsumable( item._itemID ) != nullptr )
        {
            const bool bRoom = player._inventory.hasRoomFor( item._itemID, item._count, item._quality );
            if ( bRoom )
                (void)player._inventory.addItem( item._itemID, item._count, item._quality );
            return bRoom;
        }
        // 같은 슬롯을 이미 채웠으면 남겨 둔다 — 뒤에 오는 사람이 줍는다.
        const BattleRoyaleArmorFragment* const pArmor = _pItemCatalog->findFragment<BattleRoyaleArmorFragment>( item._itemID );
        if ( pArmor == nullptr )
            return player._loadout.getBackpackID().empty() && player._loadout.tryEquipBackpack( item._itemID, player._inventory );
        const BattleRoyaleArmorSlot& slot = pArmor->_kind == BattleRoyaleArmorKind::Helmet ? player._loadout.getHelmet() : player._loadout.getVest();
        return slot.isEmpty() && player._loadout.tryEquipArmor( item._itemID, item._durability );
    }

    void BattleRoyaleGameModeComponent::pickUpItems( int32 person )
    {
        const float2 position     = requireMatch().findPlayer( person )->_position;
        const size_t before       = _listGroundItem.size();
        const int32  weaponBefore = _listPerson[static_cast<size_t>( person )]._weaponIndex;
        (void)VectorUtil::removeIf( _listGroundItem, [&]( const BattleRoyaleGroundItem& item )
        {
            return float2::getDistanceSquared( item._position, position ) <= _pickupRadius * _pickupRadius && tryTakeItem( person, item );
        } );
        if ( _listGroundItem.size() == before )
            return;
        ++_groundItemRevision;
        if ( person == kPlayer )
            getSoundQueue().queueEvent( weaponBefore != _listPerson[static_cast<size_t>( person )]._weaponIndex ? _weaponTakenSound : _itemTakenSound );
    }

    void BattleRoyaleGameModeComponent::stepPlayer( float32 deltaTime )
    {
        const float2 direction        = updateStance( deltaTime );
        const bool   bReviving        = requireMatch().findPlayer( kPlayer )->_revivingTarget >= 0;
        const bool   bMoving          = direction.getLength() >= BattleRoyaleGameModeComponentInternal::kMinDirection;
        const bool   bReviveBroken    = bMoving || _command._bUseHeld == false;
        const bool   bReviveRequested = _command._bUseHeld && bMoving == false;
        if ( bReviving && bReviveBroken )
        {
            requireMatch().endRevive( kPlayer );
        }
        else if ( bReviving == false && bReviveRequested )
        {
            const optional<int32> mate = findDownedMate( kPlayer, _reviveRange );
            if ( mate.has_value() )
                (void)requireMatch().beginRevive( kPlayer, *mate ); // 자리가 찼으면 다음 걸음에 다시 본다
        }
        handlePlayerActions();
        const optional<int32> vehicle = findVehicleOf( kPlayer );
        if ( vehicle.has_value() == false )
            movePerson( kPlayer, direction, computeMoveSpeed( kPlayer, _playerSpeed ), deltaTime );
        else if ( isDriver( kPlayer ) )
            driveVehicle( *vehicle, direction, deltaTime );
        if ( _command._bFireHeld )
            fire( kPlayer, _bFireQueued == SW_TRUE, _playerHitChance );
    }

    void BattleRoyaleGameModeComponent::stepBot( int32 person, StepSeconds step )
    {
        using Internal                         = BattleRoyaleGameModeComponentInternal;
        const BattleRoyalePlayer& self         = *requireMatch().findPlayer( person );
        const BattleRoyaleZone&   zone         = requireMatch().getZone();
        const bool                bOutside     = zone.isInside( self._position ) == false;
        const bool                bMustMoveOn  = zone.getPhase() == BattleRoyaleZonePhase::Shrinking && float2::getDistance( self._position, zone.getNextCenter() ) > zone.getNextRadius();
        const optional<int32>     enemyInRange = canShoot( person ) ? findVisibleEnemy( person, _listPerson[static_cast<size_t>( person )]._weapon.getShot()._range * Internal::kAttackRangeRatio ) : nullopt;
        const bool                bReviving    = self._revivingTarget >= 0;
        const optional<int32>     downedMate   = findDownedMate( person, _botRescueRange );
        const bool                bRescue      = downedMate.has_value() && enemyInRange.has_value() == false && bOutside == false;
        if ( bReviving )
        {
            if ( enemyInRange.has_value() == false )
                return; // 살리는 동안 서 있는다
            requireMatch().endRevive( person );
        }
        // 플레이어가 모는 차가 곁에 있으면 분대원이 타고, 플레이어가 내리면 따라 내린다.
        const optional<int32> playerVehicle = self._team == kPlayerSquad ? findVehicleOf( kPlayer ) : nullopt;
        const optional<int32> ownVehicle    = findVehicleOf( person );
        // 운전석에서는 쏘지 못하고 컴퓨터는 몰지 않는다. 빈 운전석의 차에 타면 플레이어의 자리를 뺏는다.
        const bool bDriven   = playerVehicle.has_value() && _listVehicle[static_cast<size_t>( *playerVehicle )]._driver != constant::invalid_index::kInt32;
        const bool bCanBoard = ownVehicle.has_value() == false && bDriven;
        if ( ownVehicle.has_value() && ownVehicle != playerVehicle )
            (void)_listVehicle[static_cast<size_t>( *ownVehicle )].leave( person );
        else if ( bCanBoard && findNearbyVehicle( self._position ) == playerVehicle )
            (void)_listVehicle[static_cast<size_t>( *playerVehicle )].board( person, _pCatalog->getVehicleSettings() ); // 자리가 없으면 걷는다
        if ( findVehicleOf( person ).has_value() )
        {
            if ( canShoot( person ) )
                fire( person, true, _botHitChance );
            return;
        }
        if ( bOutside || bMustMoveOn )
        {
            walkRoute( person, zone.getNextCenter(), step );
        }
        else if ( bRescue )
        {
            const float2 matePosition = requireMatch().findPlayer( *downedMate )->_position;
            if ( float2::getDistance( self._position, matePosition ) <= _reviveRange )
                (void)requireMatch().beginRevive( person, *downedMate ); // 자리가 찼으면 다음 걸음에 다시 본다
            else
                walkRoute( person, matePosition, step );
        }
        else if ( enemyInRange.has_value() == false )
        {
            const optional<float2> wantedItem = findWantedItem( person, _botLootRange );
            const optional<int32>  enemy      = findNearestEnemy( person );
            if ( wantedItem.has_value() )
                walkRoute( person, *wantedItem, step );
            else if ( enemy.has_value() )
                walkRoute( person, requireMatch().findPlayer( *enemy )->_position, step );
        }
        if ( canShoot( person ) )
            fire( person, true, _botHitChance );
    }

    void BattleRoyaleGameModeComponent::stepBattle( StepSeconds step )
    {
        const float32 deltaTime = step.count();
        const bool    bAutoPlay = isAutoPlayOn();
        for ( int32 person = 0; person < getPersonCount() && requireMatch().getMatchState().getPhase() == MatchPhase::InProgress; ++person )
        {
            const bool bAlive      = requireMatch().findPlayer( person )->isAlive();
            const bool bControlled = person == kPlayer && bAutoPlay == false && bAlive;
            if ( person == kPlayer && bControlled == false ) // 입력이 닿지 않는 동안(기절 · 자동 플레이)은 정조준을 푼다
            {
                Person& entry = _listPerson[kPlayer];
                entry._handling.update( GameSeconds{ deltaTime }, entry._weapon.getDef(), WeaponHandlingInput{} );
            }
            if ( bAlive == false )
                continue;
            updateWeapon( person, step );
            if ( bControlled )
                stepPlayer( deltaTime );
            else if ( _bBotHeld == SW_FALSE )
                stepBot( person, step );
            pickUpItems( person );
            queueWeaponSound( person );
        }
        _command._bUsePressed   = false;
        _command._bPronePressed = false;
        _command._bThrowPressed = false;
        _command._bItemPressed  = false;
        _command._bSeatPressed  = false;
        _bFireQueued            = SW_FALSE;
        stepField( step );
        requireMatch().update( step );
    }

    void BattleRoyaleGameModeComponent::finishGame()
    {
        if ( _phase == BattleRoyalePhase::Ended )
            return;
        _phase          = BattleRoyalePhase::Ended;
        const bool bWon = requireMatch().getMatchState().getWinningTeam() == kPlayerSquad;
        recordSeason( bWon );
        finishMatch( bWon ? MatchResult::Win : MatchResult::Lose );
        SW_LOG_INFO_ID( "BattleRoyale.Ended", "[BattleRoyale] the match ends for squad %# - winning team %# (-1 = still fought or draw), %# people left", kPlayerSquad,
                        requireMatch().getMatchState().getWinningTeam().value_or( constant::invalid_index::kInt32 ), requireMatch().countRemainingPlayers() );
    }

    void BattleRoyaleGameModeComponent::queuePersonSound( const hashed_string& eventName, int32 person )
    {
        if ( const GameObjectManager* const pManager = findManager() )
            getSoundQueue().queueEvent( eventName, pManager->getWorldOrigin().toLocal( getPersonPosition( person ) ) );
    }

    void BattleRoyaleGameModeComponent::queueWeaponSound( int32 person )
    {
        if ( const GameObjectManager* const pManager = findManager() )
            _listPerson[static_cast<size_t>( person )]._weapon.queueSound( getSoundQueue(), pManager->getWorldOrigin().toLocal( getPersonPosition( person ) ) );
    }

    void BattleRoyaleGameModeComponent::settle()
    {
        _listEvent.clear();
        requireMatch().pollEvents( _listEvent );
        bool bEnded = false;
        for ( const BattleRoyaleEvent& event : _listEvent )
        {
            if ( event._player.has_value() )
                queuePersonSound( _arrEventSound[event._kind], *event._player );
            if ( event._kind == BattleRoyaleEvent::Kind::PlayerKilled )
            {
                dropCrate( event._player.value() );
                if ( event._player == kPlayer )
                {
                    _killer = event._other.value_or( constant::invalid_index::kInt32 );
                    _deathcam.start( _deathcamTime );
                }
            }
            else if ( event._kind == BattleRoyaleEvent::Kind::PlayerDowned )
            {
                SW_LOG_INFO_ID( "BattleRoyale.Downed", "[BattleRoyale] person %# is down", event._player.value() );
            }
            else if ( event._kind == BattleRoyaleEvent::Kind::PlayerRevived )
            {
                SW_LOG_INFO_ID( "BattleRoyale.Revived", "[BattleRoyale] person %# is up again", event._player.value() );
            }
            else if ( event._kind == BattleRoyaleEvent::Kind::TeamEliminated )
            {
                SW_LOG_INFO_ID( "BattleRoyale.SquadEliminated", "[BattleRoyale] squad %# takes place %#", event._team.value(), event._value );
            }
            else if ( event._kind == BattleRoyaleEvent::Kind::SupplyDropLanded )
            {
                const vector<BattleRoyaleGroundItem>& listDropped = requireMatch().getSupplyDrops()[static_cast<size_t>( event._value )]._listItem;
                _listGroundItem.insert( _listGroundItem.end(), listDropped.begin(), listDropped.end() );
                ++_groundItemRevision;
                if ( const GameObjectManager* const pManager = findManager() )
                    getSoundQueue().queueEvent( _supplyDropSound, pManager->getWorldOrigin().toLocal( toAbsolute( event._position ) ) );
                SW_LOG_INFO_ID( "BattleRoyale.SupplyDrop", "[BattleRoyale] a supply drop landed with %# item piles", listDropped.size() );
            }
            const bool bSquadLost = event._kind == BattleRoyaleEvent::Kind::TeamEliminated && event._team == kPlayerSquad;
            bEnded                = bEnded || bSquadLost || event._kind == BattleRoyaleEvent::Kind::MatchEnded;
        }
        _listZoneEvent.clear();
        requireMatch().getZoneMutable().pollEvents( _listZoneEvent );
        for ( const BattleRoyaleZoneEvent& event : _listZoneEvent )
        {
            switch ( event._kind )
            {
                case BattleRoyaleZoneEvent::Kind::NextZoneRevealed:
                {
                    getSoundQueue().queueEvent( _zoneRevealedSound );
                    SW_LOG_INFO_ID( "BattleRoyale.ZoneRevealed", "[BattleRoyale] the next zone is known (phase %#, radius %#)", event._phase, event._radius );
                    break;
                }
                case BattleRoyaleZoneEvent::Kind::ShrinkStarted:
                {
                    getSoundQueue().queueEvent( _zoneShrinkSound );
                    SW_LOG_INFO_ID( "BattleRoyale.ZoneShrinks", "[BattleRoyale] the zone starts to shrink (phase %#)", event._phase );
                    break;
                }
                case BattleRoyaleZoneEvent::Kind::FinalZone:
                {
                    getSoundQueue().queueEvent( _finalZoneSound );
                    SW_LOG_INFO_ID( "BattleRoyale.FinalZone", "[BattleRoyale] the final zone stands at radius %#", event._radius );
                    break;
                }
            }
        }
        if ( bEnded )
            finishGame();
    }

    void BattleRoyaleGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        for ( const StepSeconds stepTime : _timer.consume( frameTime ) )
        {
            if ( _phase == BattleRoyalePhase::Ended )
                break;
            if ( _phase == BattleRoyalePhase::Drop )
                stepDrop( stepTime );
            else
                stepBattle( stepTime );
            settle();
        }
    }

    void BattleRoyaleGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( BattleRoyaleGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 씨앗 · 고정 걸음 타이머 · 난수 · 바닥 무더기는 상태 칸이라 이미 읽혀 있다(`GameModeComponent::serializeState`). 판 · 비행 경로는 그 씨앗으로 연다.
        // 서버 월드는 열 때마다 씨앗이 달라(`WorldSeed::makeForWorld`) 싣지 않으면 다시 읽은 판의 비행 경로 · 구역이 바뀐다. 읽다 어긋나면 씨앗도 되돌린다(`GameModeComponent::readState`). 입력 명령은 싣지 않는다.
        // 열린 판만 쓰고 읽는다. 열리지 않은 판은 카탈로그도 판도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _match ) == false )
            return;
        if ( io.isReading() && io.validate( makeFlightPath() ) == false )
            return;
        if ( io.optionalValue( _match, [this]
        { return makeMatch(); } ) == false )
            return;
        io.list( _listPerson, BattleRoyaleGameModeComponentInternal::kMinPersonBytes, [&]( Person& person )
        {
            io.value( person._jumpTime );
            io.flag( person._bJumped );
            // 낙하 수치는 카탈로그 것이다. 같은 수치를 넣은 뒤 위치 · 땅 높이 · 단계를 그대로 읽는다(단계를 위치에서 다시 셈하지 않는다).
            if ( io.isReading() )
                person._skydiver.initialize( _pCatalog->getFallSettings(), float3{}, _groundHeight );
            person._skydiver.serializeState( io );
            io.value( person._weaponIndex );
            io.reflected( person._handling );
            io.list( person._listAttachmentID );
            io.value( person._yaw );
            io.value( person._blind );
            io.value( person._boost );
            io.flag( person._bProne );
            // 총의 정의 · 탄은 표의 것이다 — 같은 총을 먼저 든 뒤 상태를 읽는다(무기 상태의 계약).

            if ( io.isReading() && io.validate( equipWeapon( person, person._weaponIndex ) ) == false )
                return;
            io.value( person._weapon );
            // 컴퓨터의 길과 다시 구할 때까지 남은 시간은 다음 걸음이 읽는다. 비우면 복원 직후 길을 다시 구해 기록과 갈린다.
            io.list( person._listRoute );
            io.value( person._routeHold );
        } );
        io.validate( io.isWriting() || static_cast<int32>( _listPerson.size() ) == requireMatch().getPlayerCount() );
        io.end();
        if ( io.isReading() && io.isOk() )
            ++_groundItemRevision;
    }

    void BattleRoyaleGameModeComponent::resetField()
    {
        _listHazard.clear();
        _listVehicle.clear();
        for ( const float2& position : _listVehiclePosition )
        {
            _listVehicle.push_back( BattleRoyaleVehicle::makeAt( _pCatalog->getVehicleSettings(), position ) );
        }
        _fieldRandom  = DeterministicRandom32( DeterministicRandom32::deriveSeed( _matchSeed, BattleRoyaleGameModeComponentInternal::kFieldSalt ) );
        _bombingIndex = 0;
        _bBotHeld     = SW_FALSE;
        applyViewPolicy();
        _killer     = constant::invalid_index::kInt32;
        _deathcam   = Countdown{};
        _heardHold  = Countdown{};
        _shotsHeard = 0;
        _stepsHeard = 0;
        _seasonXP   = 0;
        syncSeasonTier();
    }

    float2 BattleRoyaleGameModeComponent::updateStance( float32 deltaTime )
    {
        using Internal                      = BattleRoyaleGameModeComponentInternal;
        Person&                      entry  = _listPerson[kPlayer];
        const BattleRoyaleStanceDef& stance = _pCatalog->getStanceSettings();
        if ( _command._bPronePressed && findVehicleOf( kPlayer ).has_value() == false )
            entry._bProne = entry._bProne == SW_TRUE ? SW_FALSE : SW_TRUE;
        const float32       moveLength = _command._move.getLength();
        const float32       walkLength = _bFirstPerson == SW_TRUE ? MathUtil::abs( _command._move._y ) : moveLength; // 1인칭의 좌우 축은 제자리에서 돈다
        WeaponHandlingInput handlingInput;
        handlingInput._bAim        = _command._bAimHeld && isDriver( kPlayer ) == false; // 운전석에서는 쏘지 못하므로 겨누지도 못한다
        handlingInput._bHoldBreath = _command._bHoldBreathHeld;
        handlingInput._bMoving     = findVehicleOf( kPlayer ).has_value() == false && walkLength >= Internal::kMinDirection;
        handlingInput._bRested     = entry._bProne == SW_TRUE; // 엎드리면 땅에 받친다
        handlingInput._bLeanLeft   = _command._bLeanLeftHeld;
        handlingInput._bLeanRight  = _command._bLeanRightHeld;
        entry._handling.update( GameSeconds{ deltaTime }, entry._weapon.getDef(), handlingInput );
        if ( _bFirstPerson == SW_FALSE )
        {
            if ( moveLength >= Internal::kMinDirection ) // 차 안에서도 요는 돈다
                entry._yaw = BattleRoyaleField::computeYaw( _command._move );
            return _command._move;
        }
        // 1인칭: 좌우 축이 돌고 앞뒤 축이 보는 쪽으로 걷는다.
        entry._yaw += _command._move._x * stance._turnRate * deltaTime;
        return BattleRoyaleField::computeForward( entry._yaw ) * _command._move._y;
    }

    float32 BattleRoyaleGameModeComponent::computeMoveSpeed( int32 person, float32 baseSpeed ) const
    {
        const Person& entry = _listPerson[static_cast<size_t>( person )];
        if ( entry._bProne == SW_TRUE )
            return _pCatalog->getStanceSettings()._proneSpeed;
        if ( entry._boost <= 0.0f )
            return baseSpeed;
        const BattleRoyaleConsumableDef* const pBoost = VectorUtil::findBy<&BattleRoyaleConsumableDef::_kind>( _pCatalog->getConsumables(), BattleRoyaleConsumableKind::Boost );
        return pBoost != nullptr ? baseSpeed * pBoost->_speedScale : baseSpeed;
    }

    float32 BattleRoyaleGameModeComponent::computeHitScale( int32 shooter, int32 target, float32 distance ) const
    {
        const Person&      shooterEntry = _listPerson[static_cast<size_t>( shooter )];
        const WeaponState& weapon       = shooterEntry._weapon;
        const bool         bProne       = _listPerson[static_cast<size_t>( target )]._bProne == SW_TRUE;
        const float32      zeroStep     = weapon.getDef()._zeroStep;
        float32            zero         = weapon.getZeroDistance();
        for ( const hashed_string& attachmentID : shooterEntry._listAttachmentID )
        {
            // 조준경은 거리에 맞춰 영점을 잡는다(총에 영점 눈금이 있을 때).
            const WeaponAttachmentDef* const pAttachment = _pWeaponCatalog->findAttachment( attachmentID );
            const bool                       bAutoZero   = pAttachment != nullptr && pAttachment->_bAutoZero == SW_TRUE;
            if ( bAutoZero && zeroStep > 0.0f )
                zero = MathUtil::min( weapon.getDef()._zeroMax, MathUtil::floor( distance / zeroStep + 0.5f ) * zeroStep );
        }
        const float32 spread   = weapon.getCurrentSpread().radians() * shooterEntry._handling.getSpreadScale( weapon.getDef() );
        const Radians aimError = Radians::fromRadians( float2{ spread, computeAimSway( shooter ).getLength() }.getLength() );
        float32       scale    = BattleRoyaleField::computeBallisticScale( distance, weapon.getShot()._speed, weapon.getShot()._gravityScale, zero, aimError, bProne );
        if ( bProne ) // 작은 몸은 위의 허용 폭이 이미 셈했다. 곱하면 두 번 깎이므로 정확한 조준에도 남는 상한으로 쓴다
            scale = MathUtil::min( scale, _pCatalog->getStanceSettings()._proneHitScale );
        if ( findVehicleOf( shooter ).has_value() )
            scale *= _pCatalog->getVehicleSettings()._seatHitScale;
        return scale;
    }

    bool BattleRoyaleGameModeComponent::canSee( int32 viewer, const float2& from, const BattleRoyalePlayer& other, int32 otherIndex ) const
    {
        const bool bHiddenProne = _listPerson[static_cast<size_t>( otherIndex )]._bProne == SW_TRUE &&
                                  float2::getDistance( from, other._position ) > _pCatalog->getStanceSettings()._proneSightRange;
        if ( bHiddenProne || _listPerson[static_cast<size_t>( viewer )]._blind > 0.0f )
            return false;
        return BattleRoyaleField::isSightBlocked( _listHazard, from, other._position ) == false && _terrain.hasLineOfSight( from, other._position );
    }

    void BattleRoyaleGameModeComponent::handlePlayerActions()
    {
        if ( _command._bThrowPressed )
            throwItem( kPlayer );
        if ( _command._bItemPressed )
            useConsumable( kPlayer );
        if ( _command._bUsePressed && findDownedMate( kPlayer, _reviveRange ).has_value() == false )
            boardOrLeave( kPlayer );
        const optional<int32> vehicle = findVehicleOf( kPlayer );
        if ( _command._bSeatPressed && vehicle.has_value() )
            (void)_listVehicle[static_cast<size_t>( *vehicle )].switchSeat( kPlayer ); // 운전석이 차 있으면 그대로다
    }

    void BattleRoyaleGameModeComponent::throwItem( int32 person )
    {
        BattleRoyalePlayer& player = *requireMatch().findPlayerMutable( person );
        for ( const BattleRoyaleThrowableDef& throwable : _pCatalog->getThrowables() )
        {
            if ( player._inventory.consumeItem( throwable._id, 1 ) == false )
                continue;
            const optional<int32> enemy  = findVisibleEnemy( person, throwable._range );
            const float2          ahead  = player._position + BattleRoyaleField::computeForward( _listPerson[static_cast<size_t>( person )]._yaw ) * throwable._range;
            const float2          target = enemy.has_value() ? requireMatch().findPlayer( *enemy )->_position : ahead;
            _listHazard.push_back( BattleRoyaleField::makeThrown( throwable, target, person ) );
            SW_LOG_INFO_ID( "BattleRoyale.Thrown", "[BattleRoyale] %# 번이 '%#' 를 던진다", person, throwable._id.c_str() );
            return;
        }
    }

    void BattleRoyaleGameModeComponent::useConsumable( int32 person )
    {
        BattleRoyalePlayer& player = *requireMatch().findPlayerMutable( person );
        for ( const BattleRoyaleConsumableDef& consumable : _pCatalog->getConsumables() )
        {
            if ( player._inventory.getItemCount( consumable._id ) <= 0 )
                continue;
            if ( consumable._kind == BattleRoyaleConsumableKind::Flare )
            {
                if ( requireMatch().callSupplyDrop( player._position ) == false )
                    continue;
            }
            else if ( consumable._kind == BattleRoyaleConsumableKind::Boost )
            {
                _listPerson[static_cast<size_t>( person )]._boost = consumable._amount;
            }
            else
            {
                optional<int32> vehicle = findVehicleOf( person );
                if ( vehicle.has_value() == false )
                    vehicle = findNearbyVehicle( player._position );
                if ( vehicle.has_value() == false )
                    continue; // 넣을 차가 없으면 연료통은 남긴다
                _listVehicle[static_cast<size_t>( *vehicle )].addFuel( _pCatalog->getVehicleSettings(), consumable._amount );
            }
            (void)player._inventory.consumeItem( consumable._id, 1 ); // 개수를 위에서 봤다
            SW_LOG_INFO_ID( "BattleRoyale.ItemUsed", "[BattleRoyale] %# 번이 '%#' 를 쓴다", person, consumable._id.c_str() );
            return;
        }
    }

    void BattleRoyaleGameModeComponent::boardOrLeave( int32 person )
    {
        const optional<int32> current = findVehicleOf( person );
        if ( current.has_value() )
        {
            (void)_listVehicle[static_cast<size_t>( *current )].leave( person );
            return;
        }
        const optional<int32> nearby = findNearbyVehicle( requireMatch().findPlayer( person )->_position );
        if ( nearby.has_value() && _listVehicle[static_cast<size_t>( *nearby )].board( person, _pCatalog->getVehicleSettings() ) )
        {
            _listPerson[static_cast<size_t>( person )]._bProne = SW_FALSE;
            SW_LOG_INFO_ID( "BattleRoyale.Boarded", "[BattleRoyale] %# 번이 차 %# 에 탄다", person, *nearby );
        }
    }

    optional<int32> BattleRoyaleGameModeComponent::findVehicleOf( int32 person ) const
    {
        for ( size_t index = 0; index < _listVehicle.size(); ++index )
        {
            if ( _listVehicle[index].isOccupant( person ) )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    optional<int32> BattleRoyaleGameModeComponent::findNearbyVehicle( const float2& position ) const
    {
        const float32                            range = _pCatalog->getVehicleSettings()._enterRange;
        NearestTracker<int32, NearestTie::First> nearest( range * range );
        for ( size_t index = 0; index < _listVehicle.size(); ++index )
        {
            nearest.offer( float2::getDistanceSquared( position, _listVehicle[index]._position ), static_cast<int32>( index ) );
        }
        return nearest.getBest();
    }

    void BattleRoyaleGameModeComponent::driveVehicle( int32 vehicleIndex, const float2& direction, float32 deltaTime )
    {
        BattleRoyaleVehicle&          vehicle = _listVehicle[static_cast<size_t>( vehicleIndex )];
        const BattleRoyaleVehicleDef& def     = _pCatalog->getVehicleSettings();
        const float32                 speed   = vehicle.computeSpeed( def );
        if ( speed <= 0.0f || direction.getLength() < BattleRoyaleGameModeComponentInternal::kMinDirection )
            return;
        const float32 mapSize = _pCatalog->getMapSize();
        float2        moved   = _terrain.walk( vehicle._position, direction * ( speed * deltaTime ) );
        moved                 = float2{ MathUtil::clamp( moved._x, 0.0f, mapSize ), MathUtil::clamp( moved._y, 0.0f, mapSize ) };
        vehicle.consumeFuel( def, float2::getDistance( vehicle._position, moved ) );
        vehicle._position = moved;
        reportStepNoise( vehicle._driver );
    }

    void BattleRoyaleGameModeComponent::stepField( StepSeconds step )
    {
        const float32 deltaTime = step.count();
        (void)_deathcam.update( step );
        (void)_heardHold.update( step );

        // 사람마다의 시간: 섬광 · 음료
        const BattleRoyaleConsumableDef* const pBoost = VectorUtil::findBy<&BattleRoyaleConsumableDef::_kind>( _pCatalog->getConsumables(), BattleRoyaleConsumableKind::Boost );
        for ( int32 person = 0; person < getPersonCount(); ++person )
        {
            Person& entry = _listPerson[static_cast<size_t>( person )];
            entry._blind  = MathUtil::max( 0.0f, entry._blind - deltaTime );
            if ( entry._boost <= 0.0f )
                continue;
            entry._boost -= deltaTime;
            if ( pBoost != nullptr )
                (void)requireMatch().healPlayer( person, pBoost->_healPerSecond * deltaTime );
        }

        const BattleRoyaleBombingDef& bombing = _pCatalog->getBombingSettings();
        if ( static_cast<size_t>( _bombingIndex ) < bombing._listTime.size() && requireMatch().getTime() >= bombing._listTime[static_cast<size_t>( _bombingIndex )] )
        {
            ++_bombingIndex;
            float2 center{};
            if ( requireMatch().getZone().pickPointInside( _fieldRandom, center ) )
                (void)startBombing( center._x, center._y );
        }

        vector<BattleRoyaleBlast> listBlast;
        BattleRoyaleField::step( _listHazard, deltaTime, _fieldRandom, listBlast );
        for ( const BattleRoyaleBlast& blast : listBlast )
        {
            applyRadialDamage( blast );
        }

        const BattleRoyaleVehicleDef& vehicleDef = _pCatalog->getVehicleSettings();
        for ( BattleRoyaleVehicle& vehicle : _listVehicle )
        {
            if ( requireMatch().getZone().isInside( vehicle._position ) == false )
                vehicle.applyZoneDamage( vehicleDef, deltaTime, _fieldRandom );
            for ( int32 person = 0; person < getPersonCount(); ++person )
            {
                if ( vehicle.isOccupant( person ) == false )
                    continue;
                if ( requireMatch().findPlayer( person )->isAlive() == false )
                    (void)vehicle.leave( person );
                else
                    requireMatch().setPlayerPosition( person, vehicle._position );
            }
        }
    }

    void BattleRoyaleGameModeComponent::applyRadialDamage( const BattleRoyaleBlast& blast )
    {
        using Internal         = BattleRoyaleGameModeComponentInternal;
        const bool bBurst      = blast._kind == BattleRoyaleHazardKind::Frag || blast._kind == BattleRoyaleHazardKind::Bombing;
        const bool bHitsHealth = blast._kind != BattleRoyaleHazardKind::Flash;
        if ( bBurst )
        {
            if ( const GameObjectManager* const pManager = findManager() )
                getSoundQueue().queueEvent( _blastSound, pManager->getWorldOrigin().toLocal( toAbsolute( blast._position ) ) );
        }
        for ( int32 person = 0; person < getPersonCount(); ++person )
        {
            const BattleRoyalePlayer& player   = *requireMatch().findPlayer( person );
            const float32             distance = float2::getDistance( player._position, blast._position );
            if ( player.isDead() || distance > blast._radius )
                continue;
            if ( bHitsHealth )
            {
                const float32 falloff = bBurst ? 1.0f - Internal::kBlastFalloff * distance / blast._radius : 1.0f;
                (void)requireMatch().applyDamage( person, blast._owner, blast._damage * falloff, BattleRoyaleHitZone::Body );
                continue;
            }
            Person&       entry     = _listPerson[static_cast<size_t>( person )];
            const float2  forward   = BattleRoyaleField::computeForward( entry._yaw );
            const float2  toBlast   = ( blast._position - player._position ).normalizedOr( forward, Internal::kMinDirection );
            const float32 cosine    = forward._x * toBlast._x + forward._y * toBlast._y;
            const bool    bHidden   = _terrain.hasLineOfSight( blast._position, player._position ) == false;
            const float32 intensity = FlashbangComponent::computeScreenIntensity( distance, cosine, bHidden, 1.0f, blast._radius * 0.5f, blast._radius );
            entry._blind            = MathUtil::max( entry._blind, blast._duration.toSecondsFloat32() * intensity );
        }
        if ( bHitsHealth == false )
            return;
        for ( BattleRoyaleVehicle& vehicle : _listVehicle )
        {
            if ( float2::getDistance( vehicle._position, blast._position ) <= blast._radius )
                vehicle.applyHit( _pCatalog->getVehicleSettings(), blast._damage, _fieldRandom );
        }
    }

    void BattleRoyaleGameModeComponent::reportShotNoise( int32 shooter )
    {
        const BattleRoyalePlayer* const pListener = requireMatch().findPlayer( kPlayer );
        if ( shooter == kPlayer || pListener->isDead() )
            return;
        const float2  from     = requireMatch().findPlayer( shooter )->_position;
        const float32 distance = float2::getDistance( pListener->_position, from );
        if ( distance > _listPerson[static_cast<size_t>( shooter )]._weapon.getDef()._noiseRadius )
            return; // 소음기를 단 총은 반지름이 줄어 있다
        ++_shotsHeard;
        _bHeardShot    = SW_TRUE;
        _heardPosition = from;
        _heardHold.start( Duration::fromSeconds( BattleRoyaleGameModeComponentInternal::kHeardHold ) );
        if ( distance <= _pCatalog->getSenseSettings()._farShot )
            return;
        if ( const GameObjectManager* const pManager = findManager() )
            getSoundQueue().queueEvent( _farShotSound, pManager->getWorldOrigin().toLocal( toAbsolute( from ) ) );
    }

    void BattleRoyaleGameModeComponent::reportStepNoise( int32 walker )
    {
        const BattleRoyalePlayer* const pListener    = requireMatch().findPlayer( kPlayer );
        const bool                      bOtherWalker = walker != kPlayer && walker >= 0;
        if ( bOtherWalker == false || pListener->isDead() )
            return;
        const BattleRoyaleSenseDef& sense  = _pCatalog->getSenseSettings();
        const bool                  bProne = _listPerson[static_cast<size_t>( walker )]._bProne == SW_TRUE;
        const float32               radius = sense._footstepRadius * ( bProne ? sense._proneNoiseScale : 1.0f );
        const float2                from   = requireMatch().findPlayer( walker )->_position;
        if ( float2::getDistance( pListener->_position, from ) > radius )
            return;
        ++_stepsHeard;
        if ( _heardHold.isActive() && _bHeardShot == SW_TRUE )
            return; // 총성 표시가 남아 있으면 발소리로 덮지 않는다
        _bHeardShot    = SW_FALSE;
        _heardPosition = from;
        _heardHold.start( Duration::fromSeconds( BattleRoyaleGameModeComponentInternal::kHeardHold ) );
    }

    void BattleRoyaleGameModeComponent::formatHeard( fixed_string<constant::buffer::kMax64>& outText ) const
    {
        outText.clear();
        if ( _heardHold.isActive() == false || _match.has_value() == false )
            return;
        const float2 listener = requireMatch().findPlayer( kPlayer )->_position;
        formatTruncated( outText, "%# %# %#m", _bHeardShot == SW_TRUE ? "SHOT" : "STEPS", BattleRoyaleField::computeCompass( listener, _heardPosition ),
                         static_cast<int32>( float2::getDistance( listener, _heardPosition ) ) );
    }

    void BattleRoyaleGameModeComponent::formatStatus( fixed_string<constant::buffer::kMax128>& outText ) const
    {
        outText.clear();
        if ( _match.has_value() == false || _listPerson.empty() )
            return;
        const BattleRoyalePlayer& player     = *requireMatch().findPlayer( kPlayer );
        int32                     throwables = 0;
        int32                     items      = 0;
        for ( const BattleRoyaleThrowableDef& throwable : _pCatalog->getThrowables() )
        {
            throwables += player._inventory.getItemCount( throwable._id );
        }
        for ( const BattleRoyaleConsumableDef& consumable : _pCatalog->getConsumables() )
        {
            items += player._inventory.getItemCount( consumable._id );
        }
        const optional<int32> vehicle     = findVehicleOf( kPlayer );
        const int32           fuel        = vehicle.has_value() ? static_cast<int32>( _listVehicle[static_cast<size_t>( *vehicle )]._fuel ) : 0;
        const int32           brokenTires = vehicle.has_value() ? _listVehicle[static_cast<size_t>( *vehicle )].countBrokenTires( _pCatalog->getVehicleSettings() ) : 0;
        const int32           aim         = static_cast<int32>( getLongShotScale() * BattleRoyaleGameModeComponentInternal::kPercent );
        formatstring( outText, "%# %# G:%# H:%# FUEL:%# TIRE-:%# AIM60:%# BREATH:%#", isFirstPerson() ? "FPP" : "TPP", _listPerson[kPlayer]._bProne == SW_TRUE ? "PRONE" : "STAND", throwables, items, fuel,
                      brokenTires, aim, static_cast<int32>( getBreath() * BattleRoyaleGameModeComponentInternal::kPercent ) );
    }

    optional<int32> BattleRoyaleGameModeComponent::findDeathcamTarget() const
    {
        const bool bDeathcamRunning = _deathcam.isActive() && _match.has_value();
        if ( bDeathcamRunning == false )
            return nullopt;
        if ( _killer == kPlayer || requireMatch().findPlayer( _killer ) == nullptr )
            return nullopt;
        return _killer;
    }

    bool BattleRoyaleGameModeComponent::isPersonProne( int32 person ) const
    {
        const bool bValidPerson = 0 <= person && person < getPersonCount();
        return bValidPerson && _listPerson[static_cast<size_t>( person )]._bProne == SW_TRUE;
    }

    float32 BattleRoyaleGameModeComponent::computeBlindRatio( int32 person ) const
    {
        const bool bValidPerson = 0 <= person && person < getPersonCount();
        return bValidPerson ? MathUtil::saturate( _listPerson[static_cast<size_t>( person )]._blind ) : 0.0f;
    }

    AbsolutePosition BattleRoyaleGameModeComponent::getEyePosition( int32 person, float32& outYaw ) const
    {
        outYaw = 0.0f;
        if ( person < 0 || person >= getPersonCount() )
            return AbsolutePosition{};
        const Person& entry = _listPerson[static_cast<size_t>( person )];
        outYaw              = entry._yaw;
        const float2 side   = BattleRoyaleField::computeRight( entry._yaw ) * ( entry._handling.getLeanBlend() * _pCatalog->getStanceSettings()._leanOffset );
        float3       eye    = getPersonPosition( person )._value;
        eye._x += side._x;
        eye._y += entry._bProne == SW_TRUE ? BattleRoyaleGameModeComponentInternal::kProneEyeHeight : _eyeHeight;
        eye._z += side._y;
        return AbsolutePosition{ eye };
    }

    float2 BattleRoyaleGameModeComponent::computeAimSway( int32 person ) const
    {
        if ( person < 0 || person >= getPersonCount() )
            return float2{};
        const Person& entry = _listPerson[static_cast<size_t>( person )];
        return entry._handling.computeSway( entry._weapon.getDef() );
    }

    bool BattleRoyaleGameModeComponent::isDriver( int32 person ) const
    {
        const optional<int32> vehicle = findVehicleOf( person );
        return vehicle.has_value() && _listVehicle[static_cast<size_t>( *vehicle )]._driver == person;
    }

    int32 BattleRoyaleGameModeComponent::countCrateItems() const
    {
        int32 count = 0;
        for ( const BattleRoyaleGroundItem& item : _listGroundItem )
        {
            count += item._crate >= 0 ? 1 : 0;
        }
        return count;
    }

    void BattleRoyaleGameModeComponent::describePing( PingKind& outKind, float3& outPosition ) const
    {
        using Internal      = BattleRoyaleGameModeComponentInternal;
        const float2 origin = requireMatch().findPlayer( kPlayer )->_position;
        float2       target = origin + BattleRoyaleField::computeForward( _listPerson[kPlayer]._yaw ) * Internal::kPingRange;
        outKind             = PingKind::Move;

        const optional<int32> enemy = findVisibleEnemy( kPlayer, Internal::kPingRange );
        if ( enemy.has_value() )
        {
            outKind = PingKind::Enemy;
            target  = requireMatch().findPlayer( *enemy )->_position;
        }
        else
        {
            // 곁의 무더기 가운데 가장 가까운 것을 찍는다(목록 순서가 아니다. 같은 거리면 앞의 것).
            NearestTracker<float2, NearestTie::First> nearestItem( Internal::kItemPingRange * Internal::kItemPingRange );
            for ( const BattleRoyaleGroundItem& item : _listGroundItem )
            {
                nearestItem.offer( float2::getDistanceSquared( origin, item._position ), item._position );
            }
            if ( nearestItem.getBest().has_value() )
            {
                outKind = PingKind::Item;
                target  = *nearestItem.getBest();
            }
            for ( const BattleRoyaleHazard& hazard : _listHazard )
            {
                if ( hazard._kind != BattleRoyaleHazardKind::Bombing )
                    continue;
                outKind = PingKind::Danger;
                target  = hazard._position;
            }
        }
        outPosition = float3{ target._x, _groundHeight, target._y };
    }

    void BattleRoyaleGameModeComponent::dropCrate( int32 person )
    {
        BattleRoyalePlayer& player = *requireMatch().findPlayerMutable( person );
        Person&             entry  = _listPerson[static_cast<size_t>( person )];
        const float2        spot   = player._position;
        const auto          drop   = [this, spot, person]( const hashed_string& itemID, int32 count, float32 durability, int32 quality = 0 )
        {
            if ( itemID.empty() || count <= 0 )
                return;
            BattleRoyaleGroundItem item;
            item._position   = spot;
            item._itemID     = itemID;
            item._count      = count;
            item._quality    = quality;
            item._durability = durability;
            item._crate      = person;
            _listGroundItem.push_back( item );
        };
        const WeaponDef& weapon = entry._weapon.getDef();
        drop( weapon._itemID.key(), 1, -1.0f );
        drop( weapon._ammoID.key(), entry._weapon.getMagazineAmmo() + entry._weapon.getReserveAmmo(), -1.0f );
        for ( const hashed_string& attachmentID : entry._listAttachmentID )
        {
            drop( attachmentID, 1, -1.0f );
        }
        for ( int32 slot = 0; slot < player._inventory.getSlotCount(); ++slot )
        {
            const InventorySlot& stack = player._inventory.getSlot( slot );
            if ( stack.isEmpty() == false )
                drop( stack._itemID, stack._count, -1.0f, stack._quality ); // 품질이 다른 묶음은 따로 놓여 주운 사람의 가방에서도 다른 칸이다
        }
        player._inventory.clear();
        for ( const BattleRoyaleArmorSlot* pSlot : { &player._loadout.getHelmet(), &player._loadout.getVest() } )
        {
            if ( pSlot->isEmpty() == false )
                drop( pSlot->_itemID, 1, pSlot->_durability );
        }
        drop( player._loadout.getBackpackID(), 1, -1.0f );
        entry._listAttachmentID.clear();
        ++_groundItemRevision;
        SW_LOG_INFO_ID( "BattleRoyale.Crate", "[BattleRoyale] %# 번의 상자가 남는다", person );
    }

    void BattleRoyaleGameModeComponent::recordSeason( bool bWon )
    {
        const int32                  kills     = requireMatch().findPlayer( kPlayer )->_kills;
        const BattleRoyaleSeasonDef& season    = _pCatalog->getSeasonSettings();
        _seasonXP                              = static_cast<int32>( season.computeMatchXP( kills, bWon ) );
        PlayerStatsSubsystem* const pStats     = game::findSubsystem<PlayerStatsSubsystem>();
        const bool                  bStatsOpen = pStats != nullptr && pStats->isActive();
        if ( season.isDeclared() == false || bStatsOpen == false )
            return; // 시즌이 없는 카탈로그이거나 통계를 두지 않는 호스트(전용 서버 · 테스트)
        PlayerStats& stats = pStats->requireStats();
        (void)stats.increment( season._matchesStat, 1 );
        (void)stats.increment( season._winsStat, bWon ? 1 : 0 );
        (void)stats.increment( season._killsStat, kills );
        (void)stats.increment( season._xpStat, _seasonXP );
        syncSeasonTier();
        SW_LOG_INFO_ID( "BattleRoyale.Season", "[BattleRoyale] 시즌 경험치 +%#, 단계 %#", _seasonXP, _seasonTier );
    }

    void BattleRoyaleGameModeComponent::syncSeasonTier()
    {
        _seasonTier                             = 0;
        const BattleRoyaleSeasonDef& season     = _pCatalog->getSeasonSettings();
        PlayerStatsSubsystem* const  pStats     = game::findSubsystem<PlayerStatsSubsystem>();
        const bool                   bStatsOpen = pStats != nullptr && pStats->isActive();
        if ( season.isDeclared() == false || bStatsOpen == false )
            return; // 시즌이 없는 카탈로그이거나 통계를 두지 않는 호스트(전용 서버 · 테스트)
        PlayerStats& stats = pStats->requireStats();
        _seasonTier        = season.computeTier( stats.getCount( season._xpStat ) );
        if ( _seasonTier > 0 )
            (void)stats.submit( season._tierStat, static_cast<float64>( _seasonTier ) ); // 오르지 않았으면 그대로다
    }

    void BattleRoyaleGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        const BattleRoyaleSeasonDef& season = _pCatalog->getSeasonSettings();
        for ( const BattleRoyaleSeasonRewardDef& reward : season._listReward )
        {
            MinigameResultValue::addCumulative( outListValue, season._xpStat, reward._value, reward.computeTotalAmount( _seasonTier ) );
        }
    }

    bool BattleRoyaleGameModeComponent::attachItem( Person& inoutPerson, const hashed_string& itemID ) const
    {
        const WeaponAttachmentDef* const pAttachment    = _pWeaponCatalog->findAttachment( itemID );
        const bool                       bNewAttachment = pAttachment != nullptr && VectorUtil::contains( inoutPerson._listAttachmentID, itemID ) == false;
        if ( bNewAttachment == false || inoutPerson._weapon.attach( *pAttachment ) == false )
            return false;
        // 같은 자리의 앞 부착물은 밀려난다.
        (void)VectorUtil::removeIf( inoutPerson._listAttachmentID, [this, pAttachment]( const hashed_string& other )
        {
            const WeaponAttachmentDef* const pOther = _pWeaponCatalog->findAttachment( other );
            return pOther != nullptr && pOther->_slot == pAttachment->_slot;
        } );
        inoutPerson._listAttachmentID.push_back( itemID );
        return true;
    }

    bool BattleRoyaleGameModeComponent::giveItem( const hashed_string& itemID, int32 count )
    {
        const bool bAccepted = isAcceptingInput() && count > 0;
        if ( bAccepted == false || _pItemCatalog->find( itemID ) == nullptr )
            return false;
        if ( _pWeaponCatalog->findAttachment( itemID ) != nullptr )
            return attachItem( _listPerson[kPlayer], itemID );
        const optional<int32> weaponIndex = findWeaponIndex( itemID );
        if ( weaponIndex.has_value() )
            return equipWeapon( _listPerson[kPlayer], *weaponIndex );
        // 나머지는 바닥 무더기를 줍는 길 그대로다(방어구 · 가방은 입고, 자리가 없으면 거절).
        BattleRoyaleGroundItem item;
        item._itemID = itemID;
        item._count  = count;
        return tryTakeItem( kPlayer, item );
    }

    bool BattleRoyaleGameModeComponent::setViewPolicy( int32 policy )
    {
        const bool bValid = isAcceptingInput() && 0 <= policy && policy <= static_cast<int32>( BattleRoyaleViewPolicy::ThirdOnly );
        if ( bValid == false )
            return false;
        _viewPolicy = static_cast<BattleRoyaleViewPolicy>( policy );
        applyViewPolicy();
        return true;
    }

    optional<float32> BattleRoyaleGameModeComponent::findPlayerHealth() const
    {
        return _match.has_value() ? optional<float32>{ computePlayerHealthRatio() } : nullopt;
    }

    optional<float32> BattleRoyaleGameModeComponent::findPlayerArmor() const
    {
        const BattleRoyalePlayer* const pPlayer = _match.has_value() ? requireMatch().findPlayer( kPlayer ) : nullptr;
        if ( pPlayer == nullptr )
            return nullopt;
        return pPlayer->_loadout.getHelmet()._durability + pPlayer->_loadout.getVest()._durability;
    }

    optional<int32> BattleRoyaleGameModeComponent::findPlayerBagFree() const
    {
        const BattleRoyalePlayer* const pPlayer = _match.has_value() ? requireMatch().findPlayer( kPlayer ) : nullptr;
        if ( pPlayer == nullptr )
            return nullopt;
        int32 count = 0;
        for ( int32 slot = 0; slot < pPlayer->_inventory.getSlotCount(); ++slot )
        {
            count += pPlayer->_inventory.getSlot( slot ).isEmpty() ? 1 : 0;
        }
        return count;
    }

    optional<float32> BattleRoyaleGameModeComponent::findPlayerAltitude() const
    {
        return _listPerson.empty() ? nullopt : optional<float32>{ getPersonPosition( kPlayer )._value._y - _groundHeight };
    }

    optional<int32> BattleRoyaleGameModeComponent::findParachute() const
    {
        if ( _listPerson.empty() )
            return nullopt;
        const Person& player = _listPerson[kPlayer];
        return player._bJumped == SW_TRUE && player._skydiver.getStage() == SkydivePhase::Parachute ? 1 : 0;
    }

    optional<float32> BattleRoyaleGameModeComponent::findPlayerBlind() const
    {
        return _listPerson.empty() ? nullopt : optional<float32>{ _listPerson[kPlayer]._blind };
    }

    optional<float32> BattleRoyaleGameModeComponent::findPlayerBoost() const
    {
        return _listPerson.empty() ? nullopt : optional<float32>{ _listPerson[kPlayer]._boost };
    }

    optional<float32> BattleRoyaleGameModeComponent::findPlayerMoveSpeed() const
    {
        return _listPerson.empty() ? nullopt : optional<float32>{ computeMoveSpeed( kPlayer, _playerSpeed ) };
    }

    optional<int32> BattleRoyaleGameModeComponent::findEnemyVisible() const
    {
        const BattleRoyalePlayer* const pEnemy = _match.has_value() ? requireMatch().findPlayer( _squadSize ) : nullptr;
        if ( pEnemy == nullptr )
            return nullopt;
        return canSee( kPlayer, requireMatch().findPlayer( kPlayer )->_position, *pEnemy, _squadSize ) ? 1 : 0;
    }

    optional<float32> BattleRoyaleGameModeComponent::findEnemyHealth() const
    {
        const BattleRoyalePlayer* const pEnemy = _match.has_value() ? requireMatch().findPlayer( _squadSize ) : nullptr;
        return pEnemy != nullptr ? optional<float32>{ pEnemy->_healthStateMachine.getHealthRatio() } : nullopt;
    }

    bool BattleRoyaleGameModeComponent::placePerson( int32 person, float32 x, float32 y )
    {
        const bool bValidPerson = 0 <= person && person < getPersonCount();
        if ( _phase != BattleRoyalePhase::Battle || bValidPerson == false )
            return false;
        requireMatch().setPlayerPosition( person, float2{ x, y } );
        return true;
    }

    bool BattleRoyaleGameModeComponent::hurtPerson( int32 victim, int32 attacker, float32 damage )
    {
        const BattleRoyalePlayer* const pVictim = _match.has_value() ? requireMatch().findPlayer( victim ) : nullptr;
        if ( pVictim == nullptr )
            return false;
        // 이미 죽었으면 바라는 상태다. 시나리오는 기절 · 사망을 가리지 않고 두 번 때린다.
        if ( pVictim->isDead() )
            return true;
        return isAcceptingInput() && requireMatch().applyDamage( victim, attacker, damage, BattleRoyaleHitZone::Body ) > 0.0f;
    }

    bool BattleRoyaleGameModeComponent::parkVehicle( int32 vehicle, float32 x, float32 y )
    {
        if ( VectorUtil::isValidIndex( _listVehicle, vehicle ) == false )
            return false;
        _listVehicle[static_cast<size_t>( vehicle )]._position = float2{ x, y };
        return true;
    }

    float32 BattleRoyaleGameModeComponent::getFirstVehicleDamage() const
    {
        if ( _listVehicle.empty() )
            return 0.0f;
        float32 damage = _listVehicle.front()._engineDamage;
        for ( const float32 tireDamage : _listVehicle.front()._listTireDamage )
        {
            damage += tireDamage;
        }
        return damage;
    }

    float32 BattleRoyaleGameModeComponent::getLongShotScale() const
    {
        // 첫 적(분대 0 다음 번호)을 표적으로 삼는다. 거리를 고정해 위치와 무관하게 총 · 조준경 · 자리를 견준다.
        return getPersonCount() > _squadSize ? computeHitScale( kPlayer, _squadSize, BattleRoyaleGameModeComponentInternal::kLongShotDistance ) : 0.0f;
    }

    bool BattleRoyaleGameModeComponent::startBombing( float32 x, float32 y )
    {
        if ( _phase != BattleRoyalePhase::Battle )
            return false;
        _listHazard.push_back( BattleRoyaleField::makeBombing( _pCatalog->getBombingSettings(), float2{ x, y } ) );
        SW_LOG_INFO_ID( "BattleRoyale.Bombing", "[BattleRoyale] 폭격 구역이 (%#, %#) 에 잡힌다", x, y );
        return true;
    }
} // namespace sw
