#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchStationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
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

            enum class WalkResult : uint8
            {
                Walking = 0,
                Reached,
                Lost, ///< 쓰러졌거나 길이 없다
            };

            /** @brief 사람 @p handle 을 @p goal 로 걷게 합니다. @p arriveDistance 안이면 세웁니다. */
            static WalkResult walkTo( GameObjectManager& manager, GameObjectHandle handle, const float3& goal, float32 arriveDistance )
            {
                GameObject*            pUnit  = manager.resolveGameObject( handle );
                NavMeshAgentComponent* pAgent = pUnit != nullptr ? pUnit->getComponent<NavMeshAgentComponent>() : nullptr;
                const SceneComponent*  pRoot  = pUnit != nullptr ? pUnit->getPrimarySceneComponent() : nullptr;
                if ( pAgent == nullptr || pRoot == nullptr )
                    return WalkResult::Lost;
                if ( float3::getHorizontalDistance( pRoot->getWorldPosition(), goal ) <= arriveDistance )
                {
                    if ( pAgent->hasDestination() )
                        pAgent->stop();
                    return WalkResult::Reached;
                }
                const bool bSameGoal = pAgent->getMoveStatus() != NavMoveStatus::Idle && float3::getHorizontalDistance( pAgent->getDestination(), goal ) <= kRepathDistance;
                if ( bSameGoal == false )
                {
                    pAgent->setDestination( goal );
                    return WalkResult::Walking;
                }
                if ( pAgent->getMoveStatus() == NavMoveStatus::Failed )
                    return WalkResult::Lost;
                return pAgent->getMoveStatus() == NavMoveStatus::Arrived ? WalkResult::Reached : WalkResult::Walking; // 내비메시 끝까지 갔다 — 더 다가갈 수 없다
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
        _pCatalog = _dispatchDataPath.acquire();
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
                pManager->destroyGameObjects( incident._listBlock );
            }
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
        pIncident->_severity = pPursuit->_level;
        pIncident->_crew     = pPursuit->_lawmen;
    }

    int32 DispatchComponent::countBlocks() const
    {
        int32 count = 0;
        for ( const DispatchIncident& incident : _listIncident )
        {
            for ( const GameObjectHandle handle : incident._listBlock )
            {
                if ( incident.isDispatched() && handle.isValid() )
                    ++count;
            }
        }
        return count;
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
        _onSceneCount = 0;
        for ( DispatchIncident& incident : _listIncident )
        {
            updateIncident( manager, incident, deltaSeconds );
        }
        for ( DispatchIncident& incident : _listIncident )
        {
            if ( incident._phase == DispatchPhase::Returning && incident._listResponder.empty() )
                manager.destroyGameObjects( incident._listBlock );
        }
        (void)VectorUtil::removeIf( _listIncident, []( const DispatchIncident& incident )
        { return incident._phase == DispatchPhase::Returning && incident._listResponder.empty(); } );
    }

    void DispatchComponent::updateIncident( GameObjectManager& manager, DispatchIncident& inoutIncident, float32 deltaSeconds )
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
        const size_t missingCount = VectorUtil::removeIf( inoutIncident._listResponder, [&manager]( const DispatchResponder& responder )
        { return manager.resolveGameObject( responder._unit ) == nullptr; } );
        if ( inoutIncident._bHeld )
            inoutIncident._sentCount -= static_cast<int32>( missingCount ); // 빈자리를 거점이 다시 채운다
        const float3 target       = manager.getWorldOrigin().toLocal( inoutIncident._position );
        int32        activeCount  = 0;
        int32        arrivedCount = 0;
        for ( const DispatchResponder& responder : inoutIncident._listResponder )
        {
            const Internal::WalkResult result = Internal::walkTo( manager, responder._unit, target, pService->_arriveDistance );
            if ( result != Internal::WalkResult::Lost )
                ++activeCount;
            if ( result == Internal::WalkResult::Reached )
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
        sendBlocks( manager, inoutIncident );
    }

    void DispatchComponent::updateReturn( GameObjectManager& manager, DispatchIncident& inoutIncident )
    {
        using Internal                           = DispatchComponentInternal;
        const DispatchServiceDef* const pService = _pCatalog->find( inoutIncident._serviceID );
        vector<DispatchResponder>       listWalking;
        for ( const DispatchResponder& responder : inoutIncident._listResponder )
        {
            const float3               home   = manager.getWorldOrigin().toLocal( responder._home );
            const Internal::WalkResult result = pService != nullptr ? Internal::walkTo( manager, responder._unit, home, pService->_arriveDistance ) : Internal::WalkResult::Lost;
            if ( result == Internal::WalkResult::Walking )
                listWalking.push_back( responder );
            else
                manager.destroyGameObject( responder._unit );
        }
        inoutIncident._listResponder = listWalking;
    }

    void DispatchComponent::sendCrew( GameObjectManager& manager, DispatchIncident& inoutIncident )
    {
        const vector<const DispatchUnitDef*> listUnit = _pCatalog->collectUnits( inoutIncident._serviceID, inoutIncident._severity, inoutIncident._crew, false );
        while ( inoutIncident._sentCount < static_cast<int32>( listUnit.size() ) )
        {
            const DispatchUnitDef& unit = *listUnit[static_cast<size_t>( inoutIncident._sentCount )];
            const float32          side = static_cast<float32>( inoutIncident._sentCount ) * DispatchComponentInternal::kCrewSpacing;
            ++inoutIncident._sentCount; // 세우지 못한 자리도 센다 — 틀린 프리팹을 프레임마다 다시 세우지 않는다
            const float3           target  = manager.getWorldOrigin().toLocal( inoutIncident._position );
            const optional<float3> station = DispatchComponentInternal::findStation( manager, inoutIncident._serviceID, target );
            GameObject*            pUnit   = station.has_value() ? PrefabCache::spawnInScene( manager, unit._prefab.path(), SpawnLifetime::Derived, nullptr ) : nullptr;
            if ( pUnit == nullptr )
                continue; // 못 세운 까닭은 프리팹 캐시가 남긴다. 거점이 그새 사라졌으면 보낼 곳이 없다
            SceneComponent*              pRoot  = pUnit->getPrimarySceneComponent();
            const NavMeshAgentComponent* pAgent = pUnit->getComponent<NavMeshAgentComponent>();
            if ( pRoot == nullptr || pAgent == nullptr )
            {
                SW_LOG_ERROR_ONCE_ID( "Dispatch.UnitPrefabUnusable", "출동 프리팹 '%#' 에 장면 루트나 NavMeshAgentComponent 가 없다 - 보내지 않는다", pUnit->getName().c_str() );
                manager.destroyGameObject( pUnit );
                continue;
            }
            const float3 door = *station + float3{ side, 0.0f, 0.0f };
            NavLocation  location{};
            const bool   bOnNavMesh = manager.getSubsystem<SceneNavigationSubsystem>().tryGetNearestPoint( pAgent->getAgentType(), door, location );
            const float3 start      = bOnNavMesh ? location._position : door;
            pRoot->setWorldPosition( start );
            DispatchResponder responder;
            responder._unit = pUnit->getHandle();
            responder._home = manager.getWorldOrigin().toAbsolute( start );
            inoutIncident._listResponder.push_back( responder );
        }
    }

    void DispatchComponent::sendBlocks( GameObjectManager& manager, DispatchIncident& inoutIncident )
    {
        const vector<const DispatchUnitDef*> listUnit = _pCatalog->collectUnits( inoutIncident._serviceID, inoutIncident._severity, 0, true );
        if ( inoutIncident._listBlock.size() >= listUnit.size() )
            return;
        const DispatchCatalogRootParams& params   = _pCatalog->getParams();
        const float3                     target   = manager.getWorldOrigin().toLocal( inoutIncident._position );
        const vector<const GameObject*>  listRoad = TrafficLaneSpot::collectLanes( manager, target, params._blockRadius );
        const size_t                     index    = inoutIncident._listBlock.size(); // 한 프레임에 한 대, 가까운 차로부터 한 대씩
        if ( index >= listRoad.size() )
            return;
        optional<TrafficLaneSpot> found;
        for ( int32 attempt = 0; attempt < DispatchComponentInternal::kBlockAttemptCount && found.has_value() == false; ++attempt )
        {
            const float32                   ahead = params._blockAhead + static_cast<float32>( attempt ) * params._blockSpacing;
            const optional<TrafficLaneSpot> spot  = TrafficLaneSpot::findAhead( manager, *listRoad[index], target, ahead );
            if ( spot.has_value() && spot->isClear( manager, params._blockSpacing ) )
                found = spot;
        }
        if ( found.has_value() == false )
            return;
        GameObject*              pBlock = PrefabCache::spawnInScene( manager, listUnit[index]->_prefab.path(), SpawnLifetime::Derived, nullptr );
        TrafficVehicleComponent* pCar   = pBlock != nullptr ? pBlock->getComponent<TrafficVehicleComponent>() : nullptr;
        if ( pCar != nullptr && pCar->placeOnLane( *found, DeterministicRandom32::kDefaultSeed ) )
        {
            pCar->setStopped( true );
            inoutIncident._listBlock.push_back( pBlock->getHandle() );
            speak( inoutIncident._serviceID, DispatchRadioEvent::Blocked );
            return;
        }
        inoutIncident._listBlock.push_back( GameObjectHandle{} ); // 틀린 프리팹을 프레임마다 다시 세우지 않는다
        if ( pBlock == nullptr )
            return; // 못 세운 까닭은 프리팹 캐시가 남긴다
        SW_LOG_ERROR_ONCE_ID( "Dispatch.BlockPrefabUnusable", "봉쇄 프리팹 '%#' 에 장면 루트나 TrafficVehicleComponent 가 없다 - 세우지 않는다", pBlock->getName().c_str() );
        manager.destroyGameObject( pBlock );
    }

    void DispatchComponent::startReturn( GameObjectManager& manager, const DispatchIncident& incident )
    {
        for ( const GameObjectHandle handle : incident._listBlock )
        {
            GameObject*              pBlock = manager.resolveGameObject( handle );
            TrafficVehicleComponent* pCar   = pBlock != nullptr ? pBlock->getComponent<TrafficVehicleComponent>() : nullptr;
            if ( pCar != nullptr )
                pCar->setStopped( false );
        }
        speak( incident._serviceID, DispatchRadioEvent::Cleared );
    }

    void DispatchComponent::speak( const hashed_string& serviceID, DispatchRadioEvent radioEvent )
    {
        const BarkLineDef* const pLine = _radio.request( _pCatalog->getLines(), DispatchCatalog::makeRadioEvent( serviceID, radioEvent ) );
        if ( pLine == nullptr )
            return;
        ISubtitleSink* const pSubtitles = game::findSubsystem<ISubtitleSink>();
        if ( pSubtitles != nullptr )
            (void)pSubtitles->postSubtitle( pLine->_speaker.c_str(), pLine->_lineID.c_str(), pLine->_length ); // 읽기 시간 안에 사라져 내릴 일이 없다
    }
} // namespace sw
