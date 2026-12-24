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

namespace sw
{
    namespace
    {
        struct BattleRoyaleGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "BRGM", 1 }; ///< 1: 가방 슬롯에 강화 단계 · 어빌리티 칸. 옛 판은 읽지 않는다

            // 한 씨앗에서 갈래마다 다른 수열을 뽑는 소금이다.
            static constexpr uint32 kFlightSalt = 1;
            static constexpr uint32 kPersonSalt = 2;
            static constexpr uint32 kLootSalt   = 3;

            static constexpr uint32 kMinPersonBytes = 30; ///< 사람 하나(무기 상태 · 남은 시간을 뺀 최소): 시각(4) + 깃발(1) + 자리(12) + 땅 높이(4) + 단계(1) + 총(4) + 길 점 수(4)

            static constexpr float32 kAttackRangeRatio = 0.8f; ///< 컴퓨터는 사거리의 이 비율까지 다가간다(사거리 끝에서 멈칫거리지 않게)
            static constexpr float32 kMinDirection     = 1.0e-3f;
            static constexpr float32 kRouteReach       = 0.3f; ///< 길의 점에 닿았다고 보는 거리(m)

            /** @brief @p from 에서 @p to 쪽 방향(길이 1, 같은 자리면 0)입니다. */
            static float2 makeDirection( const float2& from, const float2& to ) { return ( to - from ).normalizeOr( float2{ 0.0f, 0.0f }, kMinDirection ); }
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
        , _commandMove{ 0.0f, 0.0f }
        , _bFireHeld{ SW_FALSE }
        , _bUseHeld{ SW_FALSE }
        , _bUseQueued{ SW_FALSE }
        , _bFireQueued{ SW_FALSE }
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
            vector<BattleRoyaleLootSpot> listSpot;
            for ( const float2& position : _listLootPosition )
            {
                listSpot.push_back( BattleRoyaleLootSpot{ position, _lootSpotKind } );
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
        _commandMove = float2{ 0.0f, 0.0f };
        _bFireHeld   = SW_FALSE;
        _bUseHeld    = SW_FALSE;
        _bUseQueued  = SW_FALSE;
        _bFireQueued = SW_FALSE;
        return true;
    }

    void BattleRoyaleGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "BattleRoyale.Started", "[BattleRoyale] %# squads of %# on the plane, %# item piles on the ground - the player input arrives as commands (move, fire, use)", _squadCount,
                        _squadSize, _listGroundItem.size() );
    }

    bool BattleRoyaleGameModeComponent::submitPlayerInput( const float2& move, bool bFireHeld, bool bUseHeld, bool bUsePressed )
    {
        if ( isAcceptingInput() == false )
            return false;
        if ( bFireHeld && _bFireHeld == SW_FALSE )
            _bFireQueued = SW_TRUE;
        const BattleRoyalePlayer* const pPlayer = requireMatch().findPlayer( kPlayer );
        const bool                      bDead   = pPlayer != nullptr && pPlayer->isDead();
        if ( bUsePressed && bDead )
        {
            const optional<int32> next = requireMatch().findSpectatorTarget( kPlayer, getCameraPerson() );
            if ( next.has_value() )
                _spectatorTarget = *next;
        }
        _commandMove = move;
        _bFireHeld   = bFireHeld ? SW_TRUE : SW_FALSE;
        _bUseHeld    = bUseHeld ? SW_TRUE : SW_FALSE;
        if ( bUsePressed )
            _bUseQueued = SW_TRUE;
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
        return pPlayer->_healthMachine.getHealthRatio();
    }

    bool BattleRoyaleGameModeComponent::isPlayerDowned() const
    {
        const BattleRoyalePlayer* const pPlayer = requireMatch().findPlayer( kPlayer );
        return pPlayer != nullptr && pPlayer->isDowned();
    }

    BattleRoyaleDropStage BattleRoyaleGameModeComponent::getPlayerDropStage() const
    {
        if ( _listPerson.empty() || _listPerson[kPlayer]._bJumped == SW_FALSE )
            return BattleRoyaleDropStage::OnPlane;
        return _listPerson[kPlayer]._skydiver.isLanded() ? BattleRoyaleDropStage::Landed : BattleRoyaleDropStage::Falling;
    }

    bool BattleRoyaleGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return answerCameraFocus( getPersonPosition( getCameraPerson() )._value, outFocusObject, outFocusPosition );
    }

    int32 BattleRoyaleGameModeComponent::getCameraPerson() const
    {
        if ( _match.has_value() == false )
            return kPlayer;
        const BattleRoyalePlayer* const pPlayer = requireMatch().findPlayer( kPlayer );
        if ( pPlayer == nullptr || pPlayer->isDead() == false )
            return kPlayer;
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
                const bool bWants    = bHuman ? _bUseQueued == SW_TRUE : _flightTime >= entry._jumpTime;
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
            float2                  steer    = bHuman ? _commandMove : Internal::makeDirection( float2{ position._x, position._z }, zone.getNextCenter() );
            if ( bHuman == false )
            {
                // 지금 조종대로 내리면 다음 구역 안이라는 예측이 나오면 더 흘러가지 않게 조종을 놓는다(낙하 속도 · 낙하산 고도는 그대로다).
                const float3 landing = entry._skydiver.predictLanding( steer );
                if ( float2::getDistance( float2{ landing._x, landing._z }, zone.getNextCenter() ) <= zone.getNextRadius() )
                    steer = float2{ 0.0f, 0.0f };
            }
            const SkydiveStage stageBefore = entry._skydiver.getStage();
            if ( bHuman && _bUseQueued == SW_TRUE )
                (void)entry._skydiver.tryOpenParachute(); // 이미 폈으면 할 일이 없다
            entry._skydiver.update( deltaTime, steer );
            const bool bOpened = stageBefore != SkydiveStage::Parachute && entry._skydiver.getStage() == SkydiveStage::Parachute;
            if ( person == kPlayer && bOpened )
                getSoundQueue().queueEvent( _parachuteSound );
            if ( entry._skydiver.isLanded() )
                landPerson( person );
        }
        _bUseQueued  = SW_FALSE;
        _bFireQueued = SW_FALSE;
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
        return findNearestPerson( person, range, [this, &self]( const BattleRoyalePlayer& other )
        {
            return other._team != self._team && other.isAlive() && _terrain.hasLineOfSight( self._position, other._position );
        } );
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
        (void)entry._routeHold.update( step ); // 끝났는지는 바로 아래에서 본다
        if ( entry._routeHold.isActive() == false )
        {
            _terrain.findRoute( position, goal, entry._listRoute );
            entry._routeHold.start( _botRouteInterval );
        }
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
        const float2  step     = direction * ( speed * deltaTime ); // 길이 1 이하다 — 사람은 입력 경계(`GameModeInput`)가 양자화하고 컴퓨터는 `makeDirection` 이 정규화한다
        const float2  position = _terrain.walk( requireMatch().findPlayer( person )->_position, step );
        requireMatch().setPlayerPosition( person, float2{ MathUtil::clamp( position._x, 0.0f, mapSize ), MathUtil::clamp( position._y, 0.0f, mapSize ) } );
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
        WeaponState& weapon = _listPerson[static_cast<size_t>( person )]._weapon;
        if ( weapon.isCoolingDown() || weapon.isReloading() )
            return;
        const optional<int32> target = findVisibleEnemy( person, weapon.getShot()._range );
        if ( target.has_value() == false )
            return;
        const float2  from     = requireMatch().findPlayer( person )->_position;
        const float2  to       = requireMatch().findPlayer( *target )->_position;
        const float32 distance = float2::getDistance( from, to );
        const float2  aim      = BattleRoyaleGameModeComponentInternal::makeDirection( from, to );
        Ray           ray;
        ray._origin    = float3{ from._x, _groundHeight + _eyeHeight, from._y };
        ray._direction = float3::fromHorizontal( aim );
        WeaponShot shot;
        if ( weapon.pullTrigger( ray, bTriggerJustPressed, shot ) != WeaponFireResult::Fired )
            return;
        for ( size_t pellet = 0; pellet < shot._listRay.size() && requireMatch().findPlayer( *target )->isAlive(); ++pellet )
        {
            if ( _random.nextChance( hitChance ) == false )
                continue;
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
            const bool            bAmmo       = bNeedsAmmo && item._itemID == weapon._ammoID.key() && player._inventory.hasRoomFor( item._itemID, item._count );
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
            const bool bRoom = player._inventory.hasRoomFor( item._itemID, item._count );
            if ( bRoom )
                (void)player._inventory.addItem( item._itemID, item._count ); // 자리를 봤다
            return bRoom;
        }
        // 같은 슬롯을 이미 채웠으면 남겨 둔다 — 뒤에 오는 사람이 줍는다.
        const BattleRoyaleArmorFragment* const pArmor = _pItemCatalog->findFragment<BattleRoyaleArmorFragment>( item._itemID );
        if ( pArmor == nullptr )
            return player._loadout.getBackpackID().empty() && player._loadout.tryEquipBackpack( item._itemID, player._inventory );
        const BattleRoyaleArmorSlot& slot = pArmor->_kind == BattleRoyaleArmorKind::Helmet ? player._loadout.getHelmet() : player._loadout.getVest();
        return slot.isEmpty() && player._loadout.tryEquipArmor( item._itemID );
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
        const bool bReviving        = requireMatch().findPlayer( kPlayer )->_revivingTarget >= 0;
        const bool bMoving          = _commandMove.getLength() >= BattleRoyaleGameModeComponentInternal::kMinDirection;
        const bool bReviveBroken    = bMoving || _bUseHeld == SW_FALSE;
        const bool bReviveRequested = _bUseHeld == SW_TRUE && bMoving == false;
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
        movePerson( kPlayer, _commandMove, _playerSpeed, deltaTime );
        if ( _bFireHeld == SW_TRUE )
            fire( kPlayer, _bFireQueued == SW_TRUE, _playerHitChance );
    }

    void BattleRoyaleGameModeComponent::stepBot( int32 person, StepSeconds step )
    {
        using Internal                         = BattleRoyaleGameModeComponentInternal;
        const BattleRoyalePlayer& self         = *requireMatch().findPlayer( person );
        const BattleRoyaleZone&   zone         = requireMatch().getZone();
        const bool                bOutside     = zone.isInside( self._position ) == false;
        const bool                bMustMoveOn  = zone.getStage() == BattleRoyaleZoneStage::Shrinking && float2::getDistance( self._position, zone.getNextCenter() ) > zone.getNextRadius();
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
            if ( requireMatch().findPlayer( person )->isAlive() == false )
                continue;
            updateWeapon( person, step );
            if ( person == kPlayer && bAutoPlay == false )
                stepPlayer( deltaTime );
            else
                stepBot( person, step );
            pickUpItems( person );
            queueWeaponSound( person );
        }
        _bUseQueued  = SW_FALSE;
        _bFireQueued = SW_FALSE;
        requireMatch().update( step );
    }

    void BattleRoyaleGameModeComponent::finishGame()
    {
        if ( _phase == BattleRoyalePhase::Ended )
            return;
        _phase          = BattleRoyalePhase::Ended;
        const bool bWon = requireMatch().getMatchState().getWinningTeam() == kPlayerSquad;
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
            if ( event._kind == BattleRoyaleEvent::Kind::PlayerDowned )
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
        const int32 stepCount = _timer.consume( frameTime );
        for ( int32 step = 0; step < stepCount && _phase != BattleRoyalePhase::Ended; ++step )
        {
            if ( _phase == BattleRoyalePhase::Drop )
                stepDrop( _timer.getStep() );
            else
                stepBattle( _timer.getStep() );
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
        if ( io.isReading() && io.check( makeFlightPath() ) == false )
            return;
        if ( io.valueMade( _match, [this]()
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
            // 총의 정의 · 탄은 표의 것이다 — 같은 총을 먼저 든 뒤 상태를 읽는다(무기 상태의 계약).
            if ( io.isReading() && io.check( equipWeapon( person, person._weaponIndex ) ) == false )
                return;
            io.value( person._weapon );
            // 컴퓨터의 길과 다시 구할 때까지 남은 시간은 다음 걸음이 읽는다. 비우면 복원 직후 길을 다시 구해 기록과 갈린다.
            io.list( person._listRoute );
            io.value( person._routeHold );
        } );
        io.check( io.isWriting() || static_cast<int32>( _listPerson.size() ) == requireMatch().getPlayerCount() );
        io.end();
        if ( io.isReading() && io.isOk() )
            ++_groundItemRevision;
    }
} // namespace sw
