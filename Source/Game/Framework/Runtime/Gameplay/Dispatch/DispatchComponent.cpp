#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchStationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Population/PopulationViewer.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneSpot.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"

namespace sw
{
    namespace
    {
        struct DispatchComponentInternal
        {
            static constexpr float32 kRepathDistance    = 1.0f; ///< 목적지가 이만큼 옮겨져야 길을 다시 찾는다(m)
            static constexpr float32 kCrewSpacing       = 1.2f; ///< 거점에서 나란히 나오는 간격(m)
            static constexpr int32   kBlockAttemptCount = 4;    ///< 막힌 봉쇄 자리에서 앞으로 물려 보는 횟수

            /** @brief 쓰러져 더 일하지 못하면 true 입니다(`LawWitnessComponent::collect` 와 같은 판정). */
            static bool isFallen( const GameObject& unit ) { return unit.getTags().hasTag( TargetFilter::getDeadTag(), TagMatch::Exact ); }

            /** @brief 사람 @p handle 을 @p goal 로 걷게 합니다. @p arriveDistance 안이면 세웁니다. 쓰러졌거나 길이 없으면 `Failed` 입니다. */
            static ActionResult walkTo( GameObjectManager& manager, GameObjectHandle handle, const float3& goal, float32 arriveDistance )
            {
                GameObject*            pUnit   = manager.resolveGameObject( handle );
                NavMeshAgentComponent* pAgent  = pUnit != nullptr ? pUnit->getComponent<NavMeshAgentComponent>() : nullptr;
                const SceneComponent*  pRoot   = pUnit != nullptr ? pUnit->getPrimarySceneComponent() : nullptr;
                const bool             bUsable = pAgent != nullptr && pRoot != nullptr;
                if ( bUsable == false || isFallen( *pUnit ) )
                    return ActionResult::Failed;
                if ( float3::getHorizontalDistance( pRoot->getWorldPosition(), goal ) <= arriveDistance )
                {
                    if ( pAgent->hasDestination() )
                        pAgent->stop();
                    return ActionResult::Succeeded;
                }
                const bool bSameGoal = pAgent->getMoveStatus() != NavMoveStatus::Idle && float3::getHorizontalDistance( pAgent->getDestination(), goal ) <= kRepathDistance;
                if ( bSameGoal == false )
                {
                    pAgent->setDestination( goal );
                    return ActionResult::Running;
                }
                if ( pAgent->getMoveStatus() == NavMoveStatus::Failed )
                    return ActionResult::Failed;
                return pAgent->getMoveStatus() == NavMoveStatus::Arrived ? ActionResult::Succeeded : ActionResult::Running; // 내비메시 끝까지 갔다 — 더 다가갈 수 없다
            }

            /** @brief @p position 에 가장 가까운, @p serviceID 를 맡는 거점의 자리입니다. 거리가 같으면 오브젝트 id 가 작은 쪽입니다. */
            static optional<float3> findStation( const GameObjectManager& manager, const hashed_string& serviceID, const float3& position )
            {
                optional<float3> found;
                float32          nearest   = 0.0f;
                uint64           nearestID = 0;
                for ( const DispatchStationComponent* pStation : manager.getComponentRegistry().getAll<DispatchStationComponent>() )
                {
                    const SceneComponent* pRoot   = pStation->getOwner().getPrimarySceneComponent();
                    const bool            bUsable = pRoot != nullptr && pStation->isPendingDestroy() == false;
                    if ( bUsable == false || VectorUtil::contains( pStation->getServices(), serviceID ) == false )
                        continue;
                    const float32 distance = float3::getHorizontalDistance( pRoot->getWorldPosition(), position );
                    const uint64  objectID = pStation->getOwner().getObjectID();
                    const bool    bNearer  = distance < nearest || ( distance == nearest && objectID < nearestID );
                    if ( found.has_value() && bNearer == false )
                        continue;
                    found     = pRoot->getWorldPosition();
                    nearest   = distance;
                    nearestID = objectID;
                }
                return found;
            }

            /** @brief 차로 @p road 에서 사건 @p target 앞의 빈자리입니다. 막혔으면 조금씩 앞으로 물려 봅니다. */
            static optional<TrafficLaneSpot> findBlockSpot( const GameObjectManager& manager, const DispatchCatalogRootParams& params, const GameObject& road, const float3& target )
            {
                for ( int32 attempt = 0; attempt < kBlockAttemptCount; ++attempt )
                {
                    const float32                   ahead = params._blockAhead + static_cast<float32>( attempt ) * params._blockSpacing;
                    const optional<TrafficLaneSpot> spot  = TrafficLaneSpot::findAhead( manager, road, target, ahead );
                    if ( spot.has_value() && spot->isClear( manager, params._blockSpacing ) )
                        return spot;
                }
                return nullopt;
            }

            /** @brief 봉쇄 차가 사건 @p target 둘레에서 고를 수 있는 가장 먼 자리보다도 멀면 true 입니다(추적이 옮겨 갔다). */
            static bool isLeftBehind( const DispatchCatalogRootParams& params, const GameObject& car, const float3& target )
            {
                const SceneComponent* pRoot = car.getPrimarySceneComponent();
                const float32         reach = params._blockRadius + params._blockAhead + params._blockSpacing * static_cast<float32>( kBlockAttemptCount );
                return pRoot != nullptr && float3::getHorizontalDistance( pRoot->getWorldPosition(), target ) > reach;
            }
        };
    } // namespace

    DispatchComponent::DispatchComponent( GameObject& owner )
        : Component{ owner }
        , _pCatalog{}
    {
    }

    void DispatchComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _pCatalog = _dispatchDataPath.load();
        if ( _pCatalog == nullptr )
            SW_LOG_ERROR_ID( "Dispatch.CatalogMissing", "'%#': 출동 카탈로그 '%#' 를 읽지 못했다 - 신고를 받지 않는다", getOwnerName().c_str(), _dispatchDataPath.path().c_str() );
    }

    void DispatchComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            for ( DispatchIncident& incident : _listIncident )
            {
                for ( const DispatchResponder& responder : incident._listResponder )
                {
                    pManager->destroyGameObject( responder._unit );
                }
                for ( const DispatchBlock& block : incident._listBlock )
                {
                    pManager->destroyGameObject( block._car );
                }
            }
            pManager->destroyGameObjects( _listLeaving );
        }
        _listIncident.clear();
        Component::onEndPlay();
    }

    void DispatchComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _frameSeconds = context.getDeltaTime().count();
        if ( _pCatalog == nullptr || _frameSeconds <= 0.0f )
            return;
        context.deferPostTickOnComponent( *this, []( DispatchComponent& self, GameObjectManager& manager )
        { self.update( manager, self._frameSeconds ); } );
    }

    bool DispatchComponent::canDispatch( const GameObjectManager& manager ) const
    {
        return _pCatalog != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, manager );
    }

    bool DispatchComponent::report( const hashed_string& serviceID, const float3& position, int32 severity )
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr && canDispatch( *pManager ) && addIncident( *pManager, serviceID, position, severity ) != nullptr;
    }

    void DispatchComponent::updatePursuit( const LawPursuitDef* pPursuit, const float3& targetPosition, bool bSeen )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr || canDispatch( *pManager ) == false )
            return;
        const hashed_string& lawService = _pCatalog->getParams()._lawService;
        DispatchIncident*    pIncident  = VectorUtil::findBy<&DispatchIncident::_bHeld>( _listIncident, true );
        if ( pPursuit == nullptr || lawService.empty() )
        {
            if ( pIncident != nullptr && pIncident->withdraw() )
                startReturn( *pManager, *pIncident );
            return;
        }
        if ( pIncident == nullptr )
        {
            pIncident = addIncident( *pManager, lawService, targetPosition, pPursuit->_level );
            if ( pIncident == nullptr )
                return;
            pIncident->_bHeld = true;
        }
        if ( bSeen )
            pIncident->_position = pManager->getWorldOrigin().toAbsolute( targetPosition );
        pIncident->setDemand( pPursuit->_level, pPursuit->_lawmen );
    }

    DispatchIncident* DispatchComponent::addIncident( const GameObjectManager& manager, const hashed_string& serviceID, const float3& position, int32 severity )
    {
        if ( _pCatalog->find( serviceID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "Dispatch.UnknownService", "'%#': 출동 카탈로그에 서비스 '%#' 가 없다", getOwnerName().c_str(), serviceID.c_str() );
            return nullptr;
        }
        if ( DispatchComponentInternal::findStation( manager, serviceID, position ).has_value() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "Dispatch.StationMissing", "'%#': 서비스 '%#' 를 맡는 거점(DispatchStationComponent)이 씬에 없다 - 신고를 받지 않는다", getOwnerName().c_str(), serviceID.c_str() );
            return nullptr;
        }
        DispatchIncident incident;
        incident._serviceID = serviceID;
        incident._position  = manager.getWorldOrigin().toAbsolute( position );
        incident._severity  = severity;
        _listIncident.push_back( incident );
        speak( serviceID, DispatchRadioEvent::Called );
        return &_listIncident.back();
    }

    void DispatchComponent::update( GameObjectManager& manager, float32 deltaSeconds )
    {
        if ( canDispatch( manager ) == false )
            return;
        _radio.advance( GameSeconds{ deltaSeconds } );
        _onSceneCount        = 0;
        const bool bInterval = _untilInterval.updateRepeat( GameSeconds{ deltaSeconds }, _pCatalog->getParams()._interval, true );
        for ( DispatchIncident& incident : _listIncident )
        {
            updateIncident( manager, incident, deltaSeconds, bInterval );
        }
        (void)VectorUtil::removeIf( _listIncident, []( const DispatchIncident& incident )
        { return incident._phase == DispatchPhase::Returning && incident._listResponder.empty(); } );
        if ( bInterval )
            removeLeaving( manager );
    }

    void DispatchComponent::updateIncident( GameObjectManager& manager, DispatchIncident& inoutIncident, float32 deltaSeconds, bool bInterval )
    {
        using Internal = DispatchComponentInternal;
        if ( inoutIncident._phase == DispatchPhase::Returning )
        {
            updateReturn( manager, inoutIncident );
            return;
        }
        const DispatchServiceDef* const pService = _pCatalog->find( inoutIncident._serviceID );
        if ( pService == nullptr )
            return; // 접수가 이미 걸렀다
        const size_t lostCount = VectorUtil::removeIf( inoutIncident._listResponder, [this, &manager]( const DispatchResponder& responder )
        {
            const GameObject* pUnit = manager.resolveGameObject( responder._unit );
            if ( pUnit != nullptr && Internal::isFallen( *pUnit ) == false )
                return false;
            _listLeaving.push_back( responder._unit ); // 쓰러진 몸은 그 자리에 남는다
            return true;
        } );
        if ( lostCount > 0 )
            inoutIncident.reportLoss( *pService );
        const float3 target       = manager.getWorldOrigin().toLocal( inoutIncident._position );
        int32        activeCount  = 0;
        int32        arrivedCount = 0;
        for ( const DispatchResponder& responder : inoutIncident._listResponder )
        {
            const ActionResult result = Internal::walkTo( manager, responder._unit, target, pService->_arriveDistance );
            if ( result != ActionResult::Failed )
                ++activeCount;
            if ( result == ActionResult::Succeeded )
                ++arrivedCount;
        }
        _onSceneCount += arrivedCount;
        if ( inoutIncident.advance( *pService, deltaSeconds, activeCount, arrivedCount ) )
        {
            if ( inoutIncident._phase == DispatchPhase::EnRoute )
                speak( inoutIncident._serviceID, DispatchRadioEvent::Assigned );
            else if ( inoutIncident._phase == DispatchPhase::OnScene )
                speak( inoutIncident._serviceID, DispatchRadioEvent::Arrived );
            else
                startReturn( manager, inoutIncident );
        }
        if ( inoutIncident.isDispatched() == false )
            return;
        sendCrew( manager, inoutIncident );
        if ( bInterval )
            updateBlocks( manager, inoutIncident, *pService );
    }

    void DispatchComponent::updateReturn( GameObjectManager& manager, DispatchIncident& inoutIncident )
    {
        using Internal                           = DispatchComponentInternal;
        const DispatchServiceDef* const pService = _pCatalog->find( inoutIncident._serviceID );
        vector<DispatchResponder>       listWalking;
        for ( const DispatchResponder& responder : inoutIncident._listResponder )
        {
            const float3       home   = manager.getWorldOrigin().toLocal( responder._home );
            const ActionResult result = pService != nullptr ? Internal::walkTo( manager, responder._unit, home, pService->_arriveDistance ) : ActionResult::Failed;
            if ( result == ActionResult::Running )
                listWalking.push_back( responder );
            else
                _listLeaving.push_back( responder._unit );
        }
        inoutIncident._listResponder = std::move( listWalking );
    }

    void DispatchComponent::sendCrew( GameObjectManager& manager, DispatchIncident& inoutIncident )
    {
        if ( inoutIncident.takeRosterChange() == false )
            return;
        const vector<const DispatchUnitDef*> listUnit = _pCatalog->collectUnits( inoutIncident._serviceID, inoutIncident._severity, inoutIncident._crew, false );
        for ( size_t index = 0; index < listUnit.size(); ++index )
        {
            const int32 rosterIndex = static_cast<int32>( index );
            if ( VectorUtil::containsBy<&DispatchResponder::_rosterIndex>( inoutIncident._listResponder, rosterIndex ) == false )
                spawnResponder( manager, inoutIncident, *listUnit[index], rosterIndex );
        }
    }

    void DispatchComponent::spawnResponder( GameObjectManager& manager, DispatchIncident& inoutIncident, const DispatchUnitDef& unit, int32 rosterIndex )
    {
        const float3           target  = manager.getWorldOrigin().toLocal( inoutIncident._position );
        const optional<float3> station = DispatchComponentInternal::findStation( manager, inoutIncident._serviceID, target );
        GameObject*            pUnit   = station.has_value() ? PrefabCache::spawnInScene( manager, unit._prefab.path(), SpawnLifetime::Derived, nullptr ) : nullptr;
        if ( pUnit == nullptr )
            return; // 못 세운 까닭은 프리팹 캐시가 남긴다. 거점이 그새 사라졌으면 보낼 곳이 없다
        SceneComponent*              pRoot  = pUnit->getPrimarySceneComponent();
        const NavMeshAgentComponent* pAgent = pUnit->getComponent<NavMeshAgentComponent>();
        if ( pRoot == nullptr || pAgent == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "Dispatch.UnitPrefabUnusable", "출동 프리팹 '%#' 에 장면 루트나 NavMeshAgentComponent 가 없다 - 보내지 않는다", pUnit->getName().c_str() );
            manager.destroyGameObject( pUnit );
            return;
        }
        const float3 door = *station + float3{ static_cast<float32>( rosterIndex ) * DispatchComponentInternal::kCrewSpacing, 0.0f, 0.0f };
        NavLocation  location{};
        const bool   bOnNavMesh = manager.getSubsystem<SceneNavigationSubsystem>().tryGetNearestPoint( pAgent->getAgentType(), door, location );
        const float3 start      = bOnNavMesh ? location._position : door;
        pRoot->setWorldPosition( start );
        DispatchResponder responder;
        responder._unit        = pUnit->getHandle();
        responder._home        = manager.getWorldOrigin().toAbsolute( start );
        responder._rosterIndex = rosterIndex;
        inoutIncident._listResponder.push_back( responder );
    }

    void DispatchComponent::updateBlocks( GameObjectManager& manager, DispatchIncident& inoutIncident, const DispatchServiceDef& service )
    {
        using Internal                             = DispatchComponentInternal;
        const DispatchCatalogRootParams& params    = _pCatalog->getParams();
        const float3                     target    = manager.getWorldOrigin().toLocal( inoutIncident._position );
        const size_t                     lostCount = VectorUtil::removeIf( inoutIncident._listBlock, [&manager, &inoutIncident]( const DispatchBlock& block )
        {
            const bool bRefill = inoutIncident._bHeld && block._bRefused == false; // 붙들지 않은 신고는 잃은 차를 다시 세우지 않는다
            return bRefill && manager.resolveGameObject( block._car ) == nullptr;
        } );
        if ( lostCount > 0 )
            inoutIncident.reportLoss( service );
        (void)VectorUtil::removeIf( inoutIncident._listBlock, [&]( const DispatchBlock& block )
        {
            const GameObject* pCar = manager.resolveGameObject( block._car );
            if ( pCar == nullptr || Internal::isLeftBehind( params, *pCar, target ) == false )
                return false;
            releaseBlock( manager, block );
            return true;
        } );

        const vector<const DispatchUnitDef*> listUnit = _pCatalog->collectUnits( inoutIncident._serviceID, inoutIncident._severity, 0, true );
        DispatchBlock                        block;
        while ( VectorUtil::containsBy<&DispatchBlock::_rosterIndex>( inoutIncident._listBlock, block._rosterIndex ) )
        {
            ++block._rosterIndex;
        }
        const size_t index = static_cast<size_t>( block._rosterIndex );
        if ( index >= listUnit.size() || inoutIncident._refill.isActive() )
            return;
        optional<TrafficLaneSpot> found;
        for ( const GameObject* pRoad : TrafficLaneSpot::collectLanes( manager, target, params._blockRadius ) )
        {
            if ( VectorUtil::containsBy<&DispatchBlock::_road>( inoutIncident._listBlock, pRoad->getHandle() ) )
                continue;
            found       = Internal::findBlockSpot( manager, params, *pRoad, target );
            block._road = pRoad->getHandle();
            if ( found.has_value() )
                break;
        }
        if ( found.has_value() == false )
            return;
        GameObject*              pBlock = PrefabCache::spawnInScene( manager, listUnit[index]->_prefab.path(), SpawnLifetime::Derived, nullptr );
        TrafficVehicleComponent* pCar   = pBlock != nullptr ? pBlock->getComponent<TrafficVehicleComponent>() : nullptr;
        if ( pCar != nullptr && pCar->placeOnLane( *found, DeterministicRandom32::kDefaultSeed ) )
        {
            pCar->setStopped( true );
            block._car = pBlock->getHandle();
            inoutIncident._listBlock.push_back( block );
            speak( inoutIncident._serviceID, DispatchRadioEvent::Blocked );
            return;
        }
        block._road     = GameObjectHandle{};
        block._bRefused = true;
        inoutIncident._listBlock.push_back( block );
        if ( pBlock == nullptr )
            return; // 못 세운 까닭은 프리팹 캐시가 남긴다
        SW_LOG_ERROR_ONCE_ID( "Dispatch.BlockPrefabUnusable", "봉쇄 프리팹 '%#' 에 장면 루트나 TrafficVehicleComponent 가 없다 - 세우지 않는다", pBlock->getName().c_str() );
        manager.destroyGameObject( pBlock );
    }

    void DispatchComponent::startReturn( GameObjectManager& manager, DispatchIncident& inoutIncident )
    {
        for ( const DispatchBlock& block : inoutIncident._listBlock )
        {
            releaseBlock( manager, block );
        }
        inoutIncident._listBlock.clear();
        speak( inoutIncident._serviceID, DispatchRadioEvent::Cleared );
    }

    void DispatchComponent::releaseBlock( GameObjectManager& manager, const DispatchBlock& block )
    {
        GameObject*              pBlock = manager.resolveGameObject( block._car );
        TrafficVehicleComponent* pCar   = pBlock != nullptr ? pBlock->getComponent<TrafficVehicleComponent>() : nullptr;
        if ( pCar == nullptr )
            return; // 세우지 않은 자리이거나 게임이 지웠다
        pCar->setStopped( false );
        _listLeaving.push_back( block._car );
    }

    void DispatchComponent::removeLeaving( GameObjectManager& manager )
    {
        if ( _listLeaving.empty() )
            return;
        const vector<PopulationViewer> listViewer = PopulationViewer::collect( manager );
        if ( listViewer.empty() )
            return;
        const DispatchCatalogRootParams& params = _pCatalog->getParams();
        const PopulationSight            sight{ params._viewHalfAngle, params._removeDistance, params._eyeHeight };
        (void)VectorUtil::removeIf( _listLeaving, [&]( GameObjectHandle handle )
        {
            const GameObject*     pObject = manager.resolveGameObject( handle );
            const SceneComponent* pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr && PopulationViewer::isSeen( manager, sight, listViewer, pRoot->getWorldPosition(), handle.objectID() ) )
                return false;
            manager.destroyGameObject( handle );
            return true;
        } );
    }

    void DispatchComponent::speak( const hashed_string& serviceID, DispatchRadioEvent radioEvent )
    {
        GameplayContext context;
        PlayerConditions::fillForActions( getOwner(), findMutableManager(), context ); // 무전 조건은 월드 플래그 · 수배를 읽는다
        const BarkLineDef* const pLine = _radio.request( _pCatalog->getLines(), DispatchCatalog::makeRadioEvent( serviceID, radioEvent ), context );
        if ( pLine == nullptr )
            return;
        ISubtitleSink* const pSubtitles = GameInstanceSubsystem::findSubsystem<ISubtitleSink>();
        if ( pSubtitles != nullptr )
            (void)pSubtitles->postSubtitle( pLine->_speaker.c_str(), pLine->_lineID.c_str(), pLine->_length ); // 읽기 시간 안에 사라져 내릴 일이 없다
    }

    void DispatchIncident::setDemand( int32 severity, int32 crew )
    {
        if ( _severity == severity && _crew == crew )
            return;
        if ( severity > _severity || crew > _crew )
            _refill.clear(); // 증원은 잃은 자리를 채우는 대기에 걸리지 않는다
        _severity     = severity;
        _crew         = crew;
        _bRosterDirty = true;
    }

    void DispatchIncident::reportLoss( const DispatchServiceDef& service )
    {
        if ( _bHeld == false || _bRosterDirty )
            return; // 이미 다시 모을 참이면 그때 이 자리도 찬다
        _bRosterDirty = true;
        _refill.start( service._refillDelay );
    }

    bool DispatchIncident::takeRosterChange()
    {
        if ( _bRosterDirty == false || _refill.isActive() )
            return false;
        _bRosterDirty = false;
        return true;
    }

    bool DispatchIncident::advance( const DispatchServiceDef& service, float32 deltaSeconds, int32 activeCount, int32 arrivedCount )
    {
        _elapsed += deltaSeconds;
        _refill.update( GameSeconds{ deltaSeconds } );
        const bool bAbandoned = _bHeld == false && activeCount == 0; // 모두 쓰러졌거나 길이 없다
        switch ( _phase )
        {
            case DispatchPhase::Called:
            {
                return _elapsed >= service._callDelay.toSecondsFloat32() && enter( DispatchPhase::EnRoute );
            }
            case DispatchPhase::EnRoute:
            {
                if ( arrivedCount > 0 )
                    return enter( DispatchPhase::OnScene );
                return bAbandoned && withdraw();
            }
            case DispatchPhase::OnScene:
            {
                const bool bDone = _bHeld == false && _elapsed >= service._stay.toSecondsFloat32();
                return ( bDone || bAbandoned ) && withdraw();
            }
            case DispatchPhase::Returning:
            {
                return false;
            }
        }
        return false;
    }

    bool DispatchIncident::withdraw()
    {
        _bHeld = false;
        return _phase != DispatchPhase::Returning && enter( DispatchPhase::Returning );
    }

    bool DispatchIncident::enter( DispatchPhase phase )
    {
        _phase   = phase;
        _elapsed = 0.0f;
        return true;
    }
} // namespace sw
