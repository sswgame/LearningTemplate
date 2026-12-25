#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Population/PopulationComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Population/PopulationViewer.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneSpot.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"

#include <utility>

namespace sw
{
    PopulationComponent::PopulationComponent( GameObject& owner )
        : Component{ owner }
        , _pCatalog{}
    {
    }

    void PopulationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _random.setSeed( _seed );
        _pCatalog = _populationDataPath.acquire();
        if ( _pCatalog == nullptr )
            SW_LOG_ERROR_ID( "Population.CatalogMissing", "'%#': 인구 카탈로그 '%#' 를 읽지 못했다 - 아무도 세우지 않는다", getOwnerName().c_str(), _populationDataPath.path().c_str() );
    }

    void PopulationComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            pManager->destroyGameObjects( _listCrowd );
            pManager->destroyGameObjects( _listTraffic );
        }
        Component::onEndPlay();
    }

    void PopulationComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _pCatalog == nullptr )
            return;
        _elapsed += context.getDeltaTime().count();
        if ( _elapsed < _pCatalog.get()->getParams()._interval.toSecondsFloat32() )
            return;
        _elapsed = 0.0f;
        context.deferPostTickOnComponent( *this, []( PopulationComponent& self, GameObjectManager& manager )
        { self.update( manager ); } );
    }

    void PopulationComponent::update( GameObjectManager& manager )
    {
        if ( GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, manager ) == false )
            return;
        const GameStateComponent* pState = GameStateComponent::findOpen( &manager );
        if ( pState == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "Population.ClockMissing", "'%#': 열린 판 상태가 없어 시각을 모른다 - 인구를 세우지 않는다", getOwnerName().c_str() );
            return;
        }
        vector<PopulationViewer> listViewer = PopulationViewer::collect( manager );
        if ( listViewer.empty() )
            return; // 리스폰 · 컷신 · 폰 교체 사이다. 카메라 앞의 사람과 차를 그대로 둔다
        const PopulationCatalog& catalog = *_pCatalog.get();
        const float32            hour    = pState->getClock().getHour();
        for ( PopulationViewer& viewer : listViewer )
        {
            viewer._zone = viewer.findZone( manager, catalog );
        }
        updateKind( manager, catalog, listViewer, PopulationKind::Crowd, hour );
        updateKind( manager, catalog, listViewer, PopulationKind::Traffic, hour );
        updateWander( manager, catalog.getParams() );
    }

    void PopulationComponent::updateKind( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, PopulationKind kind, float32 hour )
    {
        vector<GameObjectHandle>& listMember = kind == PopulationKind::Crowd ? _listCrowd : _listTraffic;
        vector<int32>             listExtraCount; // 플레이어마다 둘레의 수에서 목표 수를 뺀 값
        for ( const PopulationViewer& viewer : listViewer )
        {
            int32 count = 0;
            for ( const GameObjectHandle handle : listMember )
            {
                const GameObject* pMember = manager.resolveGameObject( handle );
                if ( pMember != nullptr && viewer.isAround( catalog.getParams(), *pMember ) )
                    ++count;
            }
            listExtraCount.push_back( count - catalog.computeTargetCount( kind, viewer._zone, hour ) );
        }
        removeExtra( manager, catalog.getParams(), listViewer, listExtraCount, listMember );
        for ( size_t index = 0; index < listViewer.size(); ++index )
        {
            if ( listExtraCount[index] >= 0 )
                continue;
            if ( kind == PopulationKind::Crowd )
                spawnCrowd( manager, catalog, listViewer, listViewer[index] );
            else
                spawnTraffic( manager, catalog, listViewer, listViewer[index] );
        }
    }

    void PopulationComponent::removeExtra( GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, vector<int32>& inoutListExtraCount,
                                           vector<GameObjectHandle>& inoutListMember )
    {
        vector<GameObjectHandle> listKept;
        for ( const GameObjectHandle handle : inoutListMember )
        {
            const GameObject*     pMember = manager.resolveGameObject( handle );
            const SceneComponent* pRoot   = pMember != nullptr ? pMember->getPrimarySceneComponent() : nullptr;
            if ( pRoot == nullptr )
                continue; // 게임이 지웠다(사고 · 전투)
            const float3            position = pRoot->getWorldPosition();
            const optional<float32> nearest  = PopulationViewer::computeNearestDistance( listViewer, position );
            // 둘레에 든 플레이어 모두에게 남을 때만 거둔다 — 한 사람에게 남아도 다른 사람 둘레에서는 모자랄 수 있다
            bool bExtra = nearest.has_value() && *nearest >= params._spawnInner;
            for ( size_t index = 0; index < listViewer.size(); ++index )
            {
                if ( listViewer[index].isAround( params, *pMember ) )
                    bExtra = bExtra && inoutListExtraCount[index] > 0;
            }
            // 보이지 않아야 거둘 후보만 시야선을 긋는다. 너무 먼 것은 보여도 거둔다
            const bool bHidden = ( bExtra || params.shouldRecycle( nearest, false ) ) && PopulationViewer::isSeen( manager, params.makeSight(), listViewer, position, handle.objectID() ) == false;
            if ( bHidden == false && params.shouldRecycle( nearest, true ) == false )
            {
                listKept.push_back( handle );
                continue;
            }
            for ( size_t index = 0; index < listViewer.size(); ++index )
            {
                if ( listViewer[index].isAround( params, *pMember ) )
                    --inoutListExtraCount[index];
            }
            manager.destroyGameObject( handle );
            ++_removedCount;
        }
        inoutListMember = std::move( listKept );
    }

    GameObject* PopulationComponent::spawnMember( GameObjectManager& manager, const PopulationCatalog& catalog, const PopulationViewer& viewer, PopulationKind kind )
    {
        const PopulationMember* pMember = catalog.pickMember( kind, viewer._zone, _random );
        return pMember != nullptr ? PrefabCache::spawnInScene( manager, pMember->_prefab.path(), SpawnLifetime::Derived, nullptr ) : nullptr; // 못 세운 까닭은 프리팹 캐시가 남긴다
    }

    void PopulationComponent::spawnCrowd( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, const PopulationViewer& viewer )
    {
        const optional<float3> point    = viewer.findWalkPoint( manager, catalog.getParams(), listViewer, _random );
        GameObject*            pSpawned = point.has_value() ? spawnMember( manager, catalog, viewer, PopulationKind::Crowd ) : nullptr;
        if ( pSpawned == nullptr )
            return;
        SceneComponent* pRoot = pSpawned->getPrimarySceneComponent();
        if ( pRoot == nullptr || pSpawned->getComponent<NavMeshAgentComponent>() == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "Population.CrowdPrefabUnusable", "인구 프리팹 '%#' 에 장면 루트나 NavMeshAgentComponent 가 없다 - 세우지 않는다", pSpawned->getName().c_str() );
            manager.destroyGameObject( pSpawned );
            return;
        }
        pRoot->setWorldPosition( *point );
        _listCrowd.push_back( pSpawned->getHandle() );
    }

    void PopulationComponent::spawnTraffic( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, const PopulationViewer& viewer )
    {
        const PopulationCatalogRootParams& params   = catalog.getParams();
        const vector<const GameObject*>    listRoad = TrafficLaneSpot::collectLanes( manager, viewer._position, params._spawnOuter );
        optional<TrafficLaneSpot>          found;
        for ( int32 attempt = 0; attempt < PopulationCatalogRootParams::kSpawnAttemptCount && listRoad.empty() == false; ++attempt )
        {
            const TrafficLaneSpot spot   = TrafficLaneSpot::pickNear( listRoad, viewer._position, params._spawnOuter, _random );
            const bool            bInner = float3::getHorizontalDistance( spot._position, viewer._position ) <= params._spawnOuter;
            const bool            bFree  = bInner && spot.isClear( manager, params._trafficSpacing );
            if ( bFree && PopulationViewer::canSpawnAt( manager, params, listViewer, spot._position ) )
            {
                found = spot;
                break;
            }
        }
        GameObject* pSpawned = found.has_value() ? spawnMember( manager, catalog, viewer, PopulationKind::Traffic ) : nullptr;
        if ( pSpawned == nullptr )
            return;
        TrafficVehicleComponent* pCar = pSpawned->getComponent<TrafficVehicleComponent>();
        if ( pCar == nullptr || pCar->placeOnLane( *found, _random.nextUint() ) == false ) // xorshift 상태는 0 이 되지 않아 그대로 씨앗이다
        {
            SW_LOG_ERROR_ONCE_ID( "Population.TrafficPrefabUnusable", "인구 프리팹 '%#' 에 장면 루트나 TrafficVehicleComponent 가 없다 - 세우지 않는다", pSpawned->getName().c_str() );
            manager.destroyGameObject( pSpawned );
            return;
        }
        _listTraffic.push_back( pSpawned->getHandle() );
    }

    void PopulationComponent::updateWander( GameObjectManager& manager, const PopulationCatalogRootParams& params )
    {
        const SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
        for ( const GameObjectHandle handle : _listCrowd )
        {
            GameObject*            pMember = manager.resolveGameObject( handle );
            NavMeshAgentComponent* pAgent  = pMember != nullptr ? pMember->getComponent<NavMeshAgentComponent>() : nullptr;
            const SceneComponent*  pRoot   = pMember != nullptr ? pMember->getPrimarySceneComponent() : nullptr;
            const bool             bReady  = pAgent != nullptr && pRoot != nullptr;
            if ( bReady == false || pAgent->getMoveStatus() == NavMoveStatus::Moving )
                continue;
            const float32 yaw    = _random.nextRange( -MathUtil::kPi, MathUtil::kPi );
            const float32 radius = _random.nextRange( params._wanderRadius * 0.5f, params._wanderRadius );
            NavLocation   location{};
            if ( navigation.tryGetNearestPoint( params._agentType, pRoot->getWorldPosition() + OrientationUtil::computeLookDirection( yaw, 0.0f ) * radius, location ) )
                pAgent->setDestination( location._position );
        }
    }
} // namespace sw
