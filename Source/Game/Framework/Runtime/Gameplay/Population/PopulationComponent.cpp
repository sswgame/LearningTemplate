/**
 * @file PopulationComponent.cpp
 * @brief 플레이어 둘레의 보행자 · 통행 차 수를 데이터가 정한 만큼 유지합니다. 보이지 않는 곳에 세우고, 멀어지면 거둡니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Population/PopulationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Population/PopulationViewer.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneSpot.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <utility>

namespace sw
{
    /**
     * @class PopulationComponent
     * @brief 씬에 하나 두는 인구 관리자입니다. 목표 수는 플레이어가 든 구역과 판 시계의 시각이 정합니다(`PopulationCatalog`).
     * @details 수는 서버(단독 실행 포함)만 맞춘다. 세운 것은 파생 오브젝트라 세이브 · 상태 해시에 들지 않고, 난수 · 타이머도 싣지 않는다 — 불러온 판은 둘레를 새로 채운다.
     *          언리얼 City Sample 의 Mass Crowd · Mass Traffic 이 뷰어 둘레의 밀도로 하는 일을 오브젝트 수십 개 규모에서 한다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Population", Tooltip = "Keeps pedestrians and traffic cars around the players by hour and zone, spawning and removing them out of sight" )
    class PopulationComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit PopulationComponent( GameObject& owner );
        ~PopulationComponent() override = default;

        /** @brief 카탈로그를 받습니다. 읽지 못하면 오류를 남기고 아무도 세우지 않습니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 세운 것을 지웁니다. */
        void onEndPlay() override;

        FUNCTION( Watch = "Population.Crowd", Tooltip = "Pedestrians the Population component on target keeps now" )
        int32 getCrowdCount() const { return static_cast<int32>( _listCrowd.size() ); }
        FUNCTION( Watch = "Population.Traffic", Tooltip = "Traffic cars the Population component on target keeps now" )
        int32 getTrafficCount() const { return static_cast<int32>( _listTraffic.size() ); }

    private:
        /** @brief 한 주기의 일입니다(틱 뒤). 사라진 것을 빼고, 거두고, 모자라면 세우고, 멈춘 보행자를 다시 걷게 합니다. */
        void update( GameObjectManager& manager );
        /** @brief 종류 @p type 의 수를 맞춥니다. */
        void updateType( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, PopulationType type, float32 hour );
        /** @brief 멀어졌거나, 둘레의 모든 플레이어에게 남는 것을 거둡니다. @p inoutListExtraCount 는 플레이어마다 목표를 넘은 수이고, 거둔 만큼 줄입니다. */
        void removeExtra( GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, vector<int32>& inoutListExtraCount,
                          vector<GameObjectHandle>& inoutListMember );
        /** @brief @p viewer 의 구역에서 후보를 골라 스폰합니다. 자리는 부른 쪽이 정합니다. */
        GameObject* spawnMember( GameObjectManager& manager, const PopulationCatalog& catalog, const PopulationViewer& viewer, PopulationType type );
        /** @brief @p viewer 둘레의 보이지 않는 곳에 보행자 하나를 세웁니다. 자리를 찾지 못하면 다음 주기에 다시 봅니다. */
        void spawnCrowd( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, const PopulationViewer& viewer );
        /** @brief @p viewer 둘레의 보이지 않는 차로에 통행 차 하나를 올립니다. 자리를 찾지 못하면 다음 주기에 다시 봅니다. */
        void spawnTraffic( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, const PopulationViewer& viewer );
        /** @brief 걷고 있지 않은 보행자에게 둘레의 다음 목적지를 줍니다. */
        void updateWander( GameObjectManager& manager, const PopulationCatalogRootParams& params );

    private:
        PROPERTY( Category = "Population", DisplayName = "Population Data", Tooltip = "Population catalog (*.population.xml)" )
        AssetRef<PopulationCatalog> _populationDataPath{};
        PROPERTY( Category = "Population", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the spots, prefabs and walks" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };

        PROPERTY( NoSave )
        float32 _elapsed{ 0.0f }; ///< 지난 주기 뒤로 흐른 시간(초)
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listCrowd{};
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listTraffic{};
        PROPERTY( NoSave )
        DeterministicRandom32 _random{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( NoSave, ReadOnly, Watch = "Population.Removed", Tooltip = "Pedestrians and cars the Population component on target has removed so far" )
        int32 _removedCount{ 0 };

        SharedAssetRef<PopulationCatalog> _pCatalog;
    };

    PopulationComponent::PopulationComponent( GameObject& owner )
        : Component{ owner }
        , _pCatalog{}
    {
    }

    void PopulationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _random.setSeed( _seed );
        _pCatalog = _populationDataPath.load();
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
        if ( _elapsed < _pCatalog->getParams()._interval.toSecondsFloat32() )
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
        const PopulationCatalog& catalog = *_pCatalog;
        const float32            hour    = pState->getClock().getHour();
        for ( PopulationViewer& viewer : listViewer )
        {
            viewer._zone = viewer.findZone( manager, catalog );
        }
        updateType( manager, catalog, listViewer, PopulationType::Crowd, hour );
        updateType( manager, catalog, listViewer, PopulationType::Traffic, hour );
        updateWander( manager, catalog.getParams() );
    }

    void PopulationComponent::updateType( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, PopulationType type, float32 hour )
    {
        vector<GameObjectHandle>& listMember = type == PopulationType::Crowd ? _listCrowd : _listTraffic;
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
            listExtraCount.push_back( count - catalog.computeTargetCount( type, viewer._zone, hour ) );
        }
        removeExtra( manager, catalog.getParams(), listViewer, listExtraCount, listMember );
        for ( size_t index = 0; index < listViewer.size(); ++index )
        {
            if ( listExtraCount[index] >= 0 )
                continue;
            if ( type == PopulationType::Crowd )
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

    GameObject* PopulationComponent::spawnMember( GameObjectManager& manager, const PopulationCatalog& catalog, const PopulationViewer& viewer, PopulationType type )
    {
        const PopulationMember* pMember = catalog.pickMember( type, viewer._zone, _random );
        return pMember != nullptr ? PrefabCache::spawnInScene( manager, pMember->_prefab.path(), SpawnLifetime::Derived, nullptr ) : nullptr; // 못 세운 까닭은 프리팹 캐시가 남긴다
    }

    void PopulationComponent::spawnCrowd( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, const PopulationViewer& viewer )
    {
        const optional<float3> point    = viewer.findWalkPoint( manager, catalog.getParams(), listViewer, _random );
        GameObject*            pSpawned = point.has_value() ? spawnMember( manager, catalog, viewer, PopulationType::Crowd ) : nullptr;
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
        GameObject* pSpawned = found.has_value() ? spawnMember( manager, catalog, viewer, PopulationType::Traffic ) : nullptr;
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

#include "PopulationComponent.cpp.gen.inl"
