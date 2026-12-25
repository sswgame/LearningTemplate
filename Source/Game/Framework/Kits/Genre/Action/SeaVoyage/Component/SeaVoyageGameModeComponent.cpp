#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Component/SeaVoyageGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Environment/Water/BoatComponent.h"
#include "Engine/World/Environment/Water/BuoyancyComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"

namespace sw
{
    namespace
    {
        struct SeaVoyageGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "SEAV" };
            static constexpr float32         kMaxShipSpeed = 64.0f; ///< `SeaShipSnapshot::_speed` 의 범위(m/s)

            /** @brief `NetPoseTrack` 의 칸입니다. 배 둘, 갑판마다의 플레이어(건너가면 새 칸이라 두 갑판의 자리를 잇지 않는다), 그 뒤로 선원 목록 셋을 번갈아 둔다. */
            static constexpr size_t kPlayerSlot       = 2;
            static constexpr size_t kFighterSlot      = 4;
            static constexpr size_t kFighterListCount = 3; ///< 내 선원 · 적 선원 · 건너간 쪽
            static constexpr size_t kBoarderList      = 2;

            static size_t computeShipSlot( int32 ship ) { return static_cast<size_t>( ship ); }
            static size_t computePlayerSlot( int32 deckShip ) { return kPlayerSlot + static_cast<size_t>( deckShip ); }
            static size_t computeFighterSlot( size_t list, size_t index ) { return kFighterSlot + index * kFighterListCount + list; }

            static float32 computeYaw( const float2& forward ) { return OrientationUtil::computeYaw( float3{ forward._x, 0.0f, forward._y } ); }

            /** @brief `NetSelfPose` 가 부를 갑판 걷기입니다. @p simulation 은 돌려준 것보다 오래 살아야 합니다. */
            static auto makeWalk( const SeaVoyageSimulation& simulation )
            {
                return [&simulation]( const float2& position, const float2& move, float32 seconds )
                {
                    SeaFighter fighter;
                    fighter._deck = position;
                    simulation.walk( fighter, move, seconds );
                    return fighter._deck;
                };
            }
        };
    } // namespace

    SeaVoyageGameModeComponent::SeaVoyageGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _bReady{ SW_FALSE }
        , _bAnchorToggled{ SW_FALSE }
        , _bAnchored{ SW_FALSE }
        , _bInputServed{ SW_FALSE }
        , _bOtherWalking{ SW_FALSE }
    {
    }

    SeaVoyageGameModeComponent::~SeaVoyageGameModeComponent() = default;

    bool SeaVoyageGameModeComponent::startGame()
    {
        _bReady        = SW_FALSE;
        _walk          = float2{};
        _helm          = float2{};
        _bAnchored     = SW_FALSE;
        _bInputServed  = SW_FALSE;
        _bOtherWalking = SW_FALSE;
        _predictedDeck = SeaVoyageSimulation::kPlayerShip;
        _listCrewSeat.clear();
        _hostTrack.clear();
        _selfPose.reset();
        clearCrewRequests();
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        const SeaShipDef* pPlayer = _pCatalog->findShip( _playerShipKind );
        const SeaShipDef* pEnemy  = _pCatalog->findShip( _enemyShipKind );
        if ( pPlayer == nullptr || pEnemy == nullptr )
        {
            SW_LOG_ERROR_ID( "SeaVoyage.UnknownShip", "[SeaVoyage] ship kind '%#' or '%#' is not in the catalog", _playerShipKind.c_str(), _enemyShipKind.c_str() );
            return false;
        }
        _sim.initialize( *pPlayer, *pEnemy, _pCatalog->getCurrency(), _pCatalog->getSites(), _pCatalog->getIslands(), _pCatalog->getUpgrades() );
        // 바다는 지형이 없어 규칙의 섬을 물가 원으로 알려야 섬 둘레가 얕은 색 · 거품이 된다(깊이 식은 `SeaVoyageSimulation::computeDepth` 와 같다).
        const GameObjectManager* const pManager = getOwner().getManager();
        WaterBodyComponent* const      pSea     = pManager != nullptr ? WaterBodyComponent::findWaterAt( *pManager, 0.0f, 0.0f ) : nullptr;
        if ( pSea != nullptr )
        {
            vector<float4> listCircle;
            for ( const SeaIslandDef& island : _sim.getIslands() )
            {
                // 섬은 절대 자리, 바다의 원은 지금 원점 기준 자리다.
                const float3 center = pManager->getWorldOrigin().toLocal( float3{ island._x, 0.0f, island._z } );
                listCircle.push_back( float4{ center._x, center._z, island._radius, island._slope } );
            }
            pSea->setShoreCircle( listCircle );
        }
        _bReady = SW_TRUE;
        return true;
    }

    void SeaVoyageGameModeComponent::adjustSailTrim( float32 delta )
    {
        _sailTrim  = MathUtil::saturate( _sailTrim + delta );
        _trimDelta = MathUtil::clamp( _trimDelta + delta, -1.0f, 1.0f );
    }

    void SeaVoyageGameModeComponent::releaseCrew( int32 crewID )
    {
        (void)VectorUtil::removeSingleBy<&SeaCrewSeat::_crewID>( _listCrewSeat, crewID );
    }

    const SeaCrewSeat* SeaVoyageGameModeComponent::findWalkingCrew() const
    {
        for ( const SeaCrewSeat& seat : _listCrewSeat )
        {
            if ( SeaCrewInput::isStickHeld( seat._walk ) )
                return &seat;
        }
        return nullptr;
    }

    float2 SeaVoyageGameModeComponent::computeCrewHelm() const
    {
        for ( const SeaCrewSeat& seat : _listCrewSeat )
        {
            if ( SeaCrewInput::isStickHeld( seat._helm ) )
                return seat._helm;
        }
        return float2{};
    }

    void SeaVoyageGameModeComponent::writeCrewReply( int32 crewID, SeaVoyageSnapshot& inoutSnapshot ) const
    {
        const SeaCrewSeat* const pSeat    = VectorUtil::findBy<&SeaCrewSeat::_crewID>( _listCrewSeat, crewID );
        const SeaCrewSeat* const pWalking = findWalkingCrew();
        const bool               bCrew    = pWalking != nullptr && pWalking != pSeat;
        inoutSnapshot._inputAck           = pSeat != nullptr ? pSeat->_ack.computeTick() : 0u;
        inoutSnapshot._bOtherWalking      = SeaCrewInput::isStickHeld( _walk ) || bCrew ? SW_TRUE : SW_FALSE;
    }

    void SeaVoyageGameModeComponent::applyCrewInput( int32 crewID, const SeaCrewInput& input )
    {
        SeaCrewSeat* pSeat = VectorUtil::findBy<&SeaCrewSeat::_crewID>( _listCrewSeat, crewID );
        if ( pSeat == nullptr )
        {
            _listCrewSeat.push_back( SeaCrewSeat{} );
            pSeat          = &_listCrewSeat.back();
            pSeat->_crewID = crewID;
        }
        pSeat->_walk = input.computeWalk();
        pSeat->_helm = SeaCrewInput::clampStick( input.getHelm() );
        pSeat->_ack.receive( input._tick );
        if ( input._trimDelta != 0.0f )
            _sailTrim = MathUtil::saturate( _sailTrim + MathUtil::clamp( input._trimDelta, -1.0f, 1.0f ) );
        if ( input._bAttack )
            requestAttack();
        if ( input._bFire )
            requestFire();
        if ( input._bDock )
            requestDock();
        if ( input._bDive )
            requestDive();
        if ( input._bFish )
            requestFish();
        if ( input._bUpgrade )
            requestUpgrade();
        if ( input._bAnchor )
            toggleAnchor();
    }

    SeaCrewInput SeaVoyageGameModeComponent::makeCrewInput() const
    {
        const float2 walk = SeaCrewInput::clampStick( _walk );
        const float2 helm = SeaCrewInput::clampStick( _helm );
        SeaCrewInput input;
        input._tick      = _selfPose.getTick();
        input._walkX     = walk._x;
        input._walkY     = walk._y;
        input._helmX     = helm._x;
        input._helmY     = helm._y;
        input._trimDelta = _trimDelta;
        input._bAttack   = _orders._bAttack;
        input._bFire     = _orders._bFire;
        input._bDock     = _orders._bDock;
        input._bDive     = _orders._bDive;
        input._bFish     = _orders._bFish;
        input._bUpgrade  = _orders._bUpgrade;
        input._bAnchor   = _bAnchorToggled;
        return input;
    }

    void SeaVoyageGameModeComponent::clearCrewRequests()
    {
        _orders         = SeaVoyageCommand{};
        _bAnchorToggled = SW_FALSE;
        _trimDelta      = 0.0f;
    }

    optional<SeaShipFrame> SeaVoyageGameModeComponent::findShipFrame( const GameObjectManager& manager, int32 ship ) const
    {
        const GameObject* const     pObject = manager.resolveGameObject( getShipHandle( ship ) );
        const SceneComponent* const pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr )
            return nullopt;
        float3     scale;
        quaternion rotation;
        float3     translation;
        if ( pRoot->getWorldMatrix().decomposeLossy( scale, rotation, translation ) == false )
            return nullopt;
        SeaShipFrame frame;
        frame._origin  = manager.getWorldOrigin().toAbsolute( translation );
        frame._right   = rotation.getRightVector();
        frame._up      = rotation.getUpVector();
        frame._forward = rotation.getForwardVector();
        return optional<SeaShipFrame>{ frame };
    }

    bool SeaVoyageGameModeComponent::readShips( const GameObjectManager& manager )
    {
        for ( const int32 ship : { SeaVoyageSimulation::kPlayerShip, SeaVoyageSimulation::kEnemyShip } )
        {
            const optional<SeaShipFrame> frame   = findShipFrame( manager, ship );
            const GameObject* const      pObject = manager.resolveGameObject( getShipHandle( ship ) );
            const BoatComponent* const   pBoat   = pObject != nullptr ? pObject->getComponent<BoatComponent>() : nullptr;
            const bool                   bUsable = frame.has_value() && pBoat != nullptr;
            if ( bUsable == false )
                return false;
            const float32 length = MathUtil::sqrt( frame->_forward._x * frame->_forward._x + frame->_forward._z * frame->_forward._z );
            SeaPose       pose;
            pose._position = float2{ frame->_origin._x, frame->_origin._z };
            pose._forward  = length > MathUtil::kEpsilon ? float2{ frame->_forward._x / length, frame->_forward._z / length } : float2{ 0.0f, 1.0f };
            pose._speed    = pBoat->getForwardSpeed();
            _sim.setPose( ship, pose );
        }
        return true;
    }

    void SeaVoyageGameModeComponent::writeShips( GameObjectManager& manager )
    {
        for ( const int32 ship : { SeaVoyageSimulation::kPlayerShip, SeaVoyageSimulation::kEnemyShip } )
        {
            GameObject* const    pObject = manager.resolveGameObject( getShipHandle( ship ) );
            BoatComponent* const pBoat   = pObject != nullptr ? pObject->getComponent<BoatComponent>() : nullptr;
            if ( pBoat == nullptr )
                continue;
            const SeaShip& state = _sim.getShip( ship );
            BoatHelmInput  helm;
            // 원격 선원이 조타를 잡으면 자동 조타보다 그것이 앞선다.
            const float2 crewHelm         = computeCrewHelm();
            const float2 manualHelm       = SeaCrewInput::mergeStick( isAutoPlayOn() ? float2{} : _helm, crewHelm );
            const bool   bCrewHelm        = SeaCrewInput::isStickHeld( crewHelm );
            const bool   bSteeredByPlayer = ship == SeaVoyageSimulation::kPlayerShip && ( isAutoPlayOn() == false || bCrewHelm );
            helm._rudder                  = bSteeredByPlayer ? manualHelm._x : state._rudder;
            helm._throttle                = bSteeredByPlayer ? manualHelm._y : state._throttle;
            const bool bNoHelm            = state.isSunk() || ( ship == SeaVoyageSimulation::kEnemyShip && _sim.isCaptured() );
            // 얹히면 돛을 접는다(돛이 계속 밀지 않게). 사람은 후진만 되고, AI 는 규칙(`SeaVoyageSimulation::steerOffShoal`)이 빼낸다.
            const bool bAground = _sim.isAground( ship );
            if ( bAground && bSteeredByPlayer )
                helm._throttle = MathUtil::min( helm._throttle, 0.0f );
            pBoat->setSailReef( bAground ? 1.0f : 0.0f );
            pBoat->setHelmInput( bNoHelm ? BoatHelmInput{} : helm );
            if ( ship == SeaVoyageSimulation::kPlayerShip )
            {
                pBoat->setSailTrim( _sailTrim );
                pBoat->setAnchorDown( _sim.doesAnchorHold() );
            }
        }
        writeFlood( manager );
    }

    void SeaVoyageGameModeComponent::writeFlood( GameObjectManager& manager ) const
    {
        for ( const int32 ship : { SeaVoyageSimulation::kPlayerShip, SeaVoyageSimulation::kEnemyShip } )
        {
            GameObject* const        pObject   = manager.resolveGameObject( getShipHandle( ship ) );
            BuoyancyComponent* const pBuoyancy = pObject != nullptr ? pObject->getComponent<BuoyancyComponent>() : nullptr;
            if ( pBuoyancy == nullptr )
                continue;
            const SeaShip& state = _sim.getShip( ship );
            for ( uint32 section = 0; section < SeaShip::kSectionCount; ++section )
            {
                pBuoyancy->setPontoonFlood( section, state._arrWater[section] );
            }
        }
    }

    bool SeaVoyageGameModeComponent::applyHostSnapshot( const SeaVoyageSnapshot& snapshot, Duration sendInterval )
    {
        if ( hasVoyage() == false || _sim.applySnapshot( snapshot ) == false )
            return false;
        GameObjectManager& manager = *getOwner().getMutableManager();
        if ( _hostTrack.beginSample( snapshot._serverTick, sendInterval ) )
        {
            observeHostPoses();
            _bInputServed  = snapshot._inputAck != 0 ? SW_TRUE : SW_FALSE;
            _bOtherWalking = snapshot._bOtherWalking;
            if ( _predictedDeck != _sim.getPlayerDeck() )
            {
                _predictedDeck = _sim.getPlayerDeck();
                _selfPose.clearPrediction();
            }
            if ( _bInputServed == SW_TRUE )
                (void)_selfPose.reconcile( snapshot._inputAck, _sim.getPlayer()._deck, SeaVoyageGameModeComponentInternal::makeWalk( _sim ) );
        }
        SceneNetContextSubsystem& link = manager.getSubsystem<SceneNetContextSubsystem>();
        if ( link.isBound() )
            _hostTrack.follow( link.getServerClock() );
        for ( const int32 ship : { SeaVoyageSimulation::kPlayerShip, SeaVoyageSimulation::kEnemyShip } )
        {
            GameObject* const            pObject = manager.resolveGameObject( getShipHandle( ship ) );
            SceneComponent* const        pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            const optional<NetTrackPose> pose    = _hostTrack.findPose( SeaVoyageGameModeComponentInternal::computeShipSlot( ship ) );
            const bool                   bPlaced = pRoot != nullptr && pose.has_value();
            if ( bPlaced == false )
                continue;
            // 수평 자리와 선수 방향만 호스트를 따른다. 높이 · 흔들림은 이쪽 파도와 부력이 낸다.
            float3 local = manager.getWorldOrigin().toLocal( AbsolutePosition{ pose->_position } );
            local._y     = pRoot->getWorldPosition()._y;
            pRoot->setWorldPosition( local );
            pRoot->setLocalRotation( float3{ 0.0f, pose->_yaw, 0.0f } );
        }
        writeFlood( manager );
        finishIfDecided();
        return true;
    }

    void SeaVoyageGameModeComponent::observeHostPoses()
    {
        using Internal             = SeaVoyageGameModeComponentInternal;
        const auto observeFighters = [this]( size_t list, const vector<SeaFighter>& listFighter )
        {
            for ( size_t index = 0; index < listFighter.size(); ++index )
            {
                const SeaFighter& fighter = listFighter[index];
                _hostTrack.observe( Internal::computeFighterSlot( list, index ), float3{ fighter._deck._x, 0.0f, fighter._deck._y }, Internal::computeYaw( fighter._facing ), SeaVoyageSimulation::kWalkSpeed );
            }
        };
        for ( const int32 ship : { SeaVoyageSimulation::kPlayerShip, SeaVoyageSimulation::kEnemyShip } )
        {
            const SeaShip& state = _sim.getShip( ship );
            _hostTrack.observe( Internal::computeShipSlot( ship ), float3{ state._pose._position._x, 0.0f, state._pose._position._y }, Internal::computeYaw( state._pose._forward ), Internal::kMaxShipSpeed );
            observeFighters( static_cast<size_t>( ship ), state._listCrew );
        }
        observeFighters( Internal::kBoarderList, _sim.getBoarders() );
        // 플레이어의 높이 칸에는 잠수 깊이를 싣는다. 걷기와 함께 움직이지 않아 거리 문턱에 섞이지 않는다.
        const SeaFighter& player = _sim.getPlayer();
        _hostTrack.observe( Internal::computePlayerSlot( _sim.getPlayerDeck() ), float3{ player._deck._x, _sim.getDiveDepth(), player._deck._y }, Internal::computeYaw( player._facing ),
                            SeaVoyageSimulation::kWalkSpeed );
    }

    SeaFighter SeaVoyageGameModeComponent::makeShownFighter( size_t slot, const SeaFighter& fighter ) const
    {
        SeaFighter                   shown = fighter;
        const optional<NetTrackPose> pose  = _hostTrack.findPose( slot );
        if ( pose.has_value() )
        {
            shown._deck   = float2{ pose->_position._x, pose->_position._z };
            shown._facing = float2{ MathUtil::sin( pose->_yaw ), MathUtil::cos( pose->_yaw ) };
        }
        return shown;
    }

    SeaFighter SeaVoyageGameModeComponent::makeTrackedPlayer() const
    {
        return makeShownFighter( SeaVoyageGameModeComponentInternal::computePlayerSlot( _sim.getPlayerDeck() ), _sim.getPlayer() );
    }

    void SeaVoyageGameModeComponent::predictPlayer( GameSeconds frameTime, const SeaCrewInput& sent )
    {
        const float2     move     = sent.computeWalk();
        const SeaFighter tracked  = makeTrackedPlayer();
        const bool       bCanWalk = hasVoyage() && isMatchEnded() == false && _sim.canWalk();
        // 호스트가 내 조작을 받기 전에는 견줄 확인이 없으므로 내가 걷는 동안만 예측한다
        const bool bMine = _bOtherWalking == SW_FALSE && ( _bInputServed == SW_TRUE || SeaCrewInput::isStickHeld( move ) );
        if ( _selfPose.isPredicted() == false )
            _predictedPlayer = tracked;
        _selfPose.update( frameTime, bCanWalk && bMine, tracked._deck, _sim.getPlayer()._deck, move, SeaVoyageGameModeComponentInternal::makeWalk( _sim ) );
        // 속도 · 방향도 이쪽 걷기에서 낸다. 표본의 것은 몸보다 늦어 선 채로 미끄러진다
        _predictedPlayer._deck = _selfPose.computeShown( tracked._deck );
        SeaFighter probe       = _predictedPlayer;
        _sim.walk( probe, move, NetClock::kTickStep );
        _predictedPlayer._velocity = probe._velocity;
        _predictedPlayer._facing   = probe._facing;
    }

    SeaFighter SeaVoyageGameModeComponent::makeShownPlayer() const
    {
        SeaFighter shown = makeTrackedPlayer();
        if ( _hostTrack.findPose( SeaVoyageGameModeComponentInternal::computePlayerSlot( _sim.getPlayerDeck() ) ).has_value() == false )
            return shown; // 스스로 돌리는 판이다
        shown._deck = _selfPose.computeShown( shown._deck );
        if ( _selfPose.isPredicted() )
        {
            shown._velocity = _predictedPlayer._velocity;
            shown._facing   = _predictedPlayer._facing;
        }
        return shown;
    }

    SeaFighter SeaVoyageGameModeComponent::makeShownCrew( int32 ship, size_t index ) const
    {
        return makeShownFighter( SeaVoyageGameModeComponentInternal::computeFighterSlot( static_cast<size_t>( ship ), index ), _sim.getShip( ship )._listCrew[index] );
    }

    SeaFighter SeaVoyageGameModeComponent::makeShownBoarder( size_t index ) const
    {
        using Internal = SeaVoyageGameModeComponentInternal;
        return makeShownFighter( Internal::computeFighterSlot( Internal::kBoarderList, index ), _sim.getBoarders()[index] );
    }

    float32 SeaVoyageGameModeComponent::computeShownDiveDepth() const
    {
        const optional<NetTrackPose> pose = _hostTrack.findPose( SeaVoyageGameModeComponentInternal::computePlayerSlot( _sim.getPlayerDeck() ) );
        return pose.has_value() ? pose->_position._y : _sim.getDiveDepth();
    }

    void SeaVoyageGameModeComponent::finishIfDecided()
    {
        if ( _sim.isCaptured() || _sim.getShip( SeaVoyageSimulation::kEnemyShip ).isSunk() )
            finishMatch( MatchResult::Win );
        else if ( _sim.getShip( SeaVoyageSimulation::kPlayerShip ).isSunk() || _sim.getPlayer()._health <= 0.0f )
            finishMatch( MatchResult::Lose );
    }

    void SeaVoyageGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        for ( SeaCrewSeat& seat : _listCrewSeat )
        {
            seat._ack.advance( frameTime ); // 잠수 중에도 센다 — 클라이언트의 예측 틱도 쉬지 않는다
        }
        _hostTrack.clear();                                           // 규칙을 이쪽이 돌린다 — 앞서 받은 자세로 그리지 않는다
        GameObjectManager& manager = *getOwner().getMutableManager(); // 규칙은 틱 뒤 게임 스레드에서 돈다(`GameModeComponent::deferRules`)
        const bool         bShips  = hasVoyage() && readShips( manager );
        if ( bShips == false )
            return;
        SeaVoyageCommand         orders   = _orders;
        const SeaCrewSeat* const pWalking = findWalkingCrew();
        orders._move                      = SeaCrewInput::mergeStick( _walk, pWalking != nullptr ? pWalking->_walk : float2{} );
        _orders                           = SeaVoyageCommand{};
        if ( _bAnchorToggled == SW_TRUE )
        {
            _bAnchorToggled = SW_FALSE;
            _bAnchored      = _bAnchored == SW_TRUE ? SW_FALSE : SW_TRUE;
        }
        if ( isAutoPlayOn() )
        {
            orders._bFire   = SW_TRUE;
            orders._bAttack = SW_TRUE;
        }
        _sim.setAnchorDown( _bAnchored == SW_TRUE );
        _sim.step( orders, frameTime.count() );
        writeShips( manager );
        finishIfDecided();
    }

    optional<int32> SeaVoyageGameModeComponent::findInPort() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.isInPort() ? 1 : 0 };
    }

    optional<int32> SeaVoyageGameModeComponent::findDockCount() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.getDockCount() };
    }

    optional<int32> SeaVoyageGameModeComponent::findUpgradeCount() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.getUpgradeCount() };
    }

    optional<int32> SeaVoyageGameModeComponent::findHitCount() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.getHitCount() };
    }

    optional<float32> SeaVoyageGameModeComponent::findEnemyHull() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<float32>{ _sim.getShip( SeaVoyageSimulation::kEnemyShip ).computeHull() };
    }

    optional<float32> SeaVoyageGameModeComponent::findPlayerFlood() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<float32>{ _sim.getShip( SeaVoyageSimulation::kPlayerShip ).computeFlood() };
    }

    optional<int32> SeaVoyageGameModeComponent::findChartedCount() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.getChartedCount() };
    }

    optional<int32> SeaVoyageGameModeComponent::findBoarding() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.isBoarding() ? 1 : 0 };
    }

    optional<int32> SeaVoyageGameModeComponent::findGold() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.getGold() };
    }

    optional<int32> SeaVoyageGameModeComponent::findFishCount() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.getFishCount() };
    }

    optional<int32> SeaVoyageGameModeComponent::findBiting() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.isBiting() ? 1 : 0 };
    }

    optional<float32> SeaVoyageGameModeComponent::findDeckForward() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<float32>{ _sim.getPlayer()._deck._y };
    }

    optional<float32> SeaVoyageGameModeComponent::findDepth() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<float32>{ _sim.computeDepth( _sim.getShip( SeaVoyageSimulation::kPlayerShip )._pose._position ) };
    }

    optional<int32> SeaVoyageGameModeComponent::findGrounded() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.isAground( SeaVoyageSimulation::kPlayerShip ) ? 1 : 0 };
    }

    optional<float32> SeaVoyageGameModeComponent::findPlayerHealth() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<float32>{ _sim.getPlayer()._health };
    }

    optional<int32> SeaVoyageGameModeComponent::findPlayerDeck() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.getPlayerDeck() };
    }

    optional<int32> SeaVoyageGameModeComponent::findDiving() const
    {
        if ( hasVoyage() == false )
            return nullopt;
        return optional<int32>{ _sim.isDiving() ? 1 : 0 };
    }

    bool SeaVoyageGameModeComponent::devFlood( float32 water )
    {
        if ( hasVoyage() == false || isMatchEnded() )
            return false;
        _sim.setPlayerFlood( water );
        return true;
    }

    void SeaVoyageGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( SeaVoyageGameModeComponentInternal::kStateFormat );
        // 판(`_sim`) · 돛 · 닻은 상태 칸이라 이미 읽혀 있다(`GameModeComponent::serializeState`). 배 정의 · 지점 · 강화 목록은 `startGame` 이 카탈로그에서 묶은 것이라,
        // 읽은 값이 그 판과 맞는지 보고 산 강화의 값을 다시 세운다. 열리지 않은 판에는 읽지 않는다.
        if ( io.isReading() && io.isOk() )
            io.validate( hasVoyage() && _sim.acceptReadState() );
        io.end();
    }
} // namespace sw
