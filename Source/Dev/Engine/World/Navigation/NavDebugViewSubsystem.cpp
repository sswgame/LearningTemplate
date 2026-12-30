/**
 * @file NavDebugViewSubsystem.cpp
 * @brief 내비게이션 디버그 보기의 구현입니다. 내비메시 상태 표 · 군중 번호처럼 런타임이 밖에 열지 않는 칸은 `PrivateField` 로 읽는다.
 */
#include "pch.h"

#include "Dev/Engine/World/Navigation/NavDebugViewSubsystem.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshModifierComponent.h"
#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kNavDebugField{};
        template <>
        constexpr PrivateField<&SceneNavigationSubsystem::_stateTable> kNavDebugField<struct StateTable>{};
        template <>
        constexpr PrivateField<&NavMeshState::_routeReplanCount> kNavDebugField<struct RouteReplanCount>{};
        template <>
        constexpr PrivateField<&NavMeshAgentComponent::_pNavMeshState> kNavDebugField<struct AgentNavMeshState>{};
        template <>
        constexpr PrivateField<&NavMeshAgentComponent::_crowdAgentID> kNavDebugField<struct CrowdAgentID>{};

        struct NavDebugViewSubsystemInternal
        {
            /** @brief 비트 필드라 `PrivateField` 로 가리킬 수 없어 이름으로 읽는다. */
            static constexpr const utf8* kCarvedField            = "_bCarved";
            static constexpr float32     kAlternateTriangleShade = 0.8f;
            static constexpr float32     kLinkRibbonHalfWidth    = 0.06f;
            /** @brief 디버그 메시를 걷는 면 위로 띄우는 높이입니다(바닥과 겹쳐 깜빡이지 않게). */
            static constexpr float32 kViewLift = 0.04f;
            // 대략 그래프(`NavDebugDrawFlag::Cluster`)의 색 · 크기 — 타일 스트리밍 단계마다 색 하나, 먼 경로는 중간 목표 주황 · 대략 점 보라.
            static constexpr float4  kClusterLoadedColor{ 0.2f, 0.85f, 0.3f, 1.0f };
            static constexpr float4  kClusterLoadingColor{ 0.95f, 0.8f, 0.1f, 1.0f };
            static constexpr float4  kClusterUnloadedColor{ 0.5f, 0.5f, 0.5f, 1.0f };
            static constexpr float4  kClusterFailedColor{ 1.0f, 0.2f, 0.15f, 1.0f };
            static constexpr float4  kRouteTargetColor{ 1.0f, 0.55f, 0.05f, 1.0f };
            static constexpr float4  kRouteCoarseColor{ 0.75f, 0.35f, 0.95f, 1.0f };
            static constexpr float32 kClusterLift      = 0.3f; ///< 걷는 면 테두리와 겹치지 않게 띄운다
            static constexpr float32 kClusterMarkSize  = 0.4f; ///< 클러스터 십자의 반 길이
            static constexpr float32 kClusterEdgeAlpha = 0.5f;

            static const vector<unique_ptr<NavMeshState>>& getStates( const GameObjectManager& manager )
            {
                return kNavDebugField<StateTable>.read( manager.getSubsystem<SceneNavigationSubsystem>() ).getStates();
            }

            static float4 makeAreaColor( uint8 area, size_t triangleIndex )
            {
                const float4 kArrAreaColor[4] = {
                    {0.10f, 0.75f, 0.85f, 1.0f},
                    {0.35f, 0.80f, 0.25f, 1.0f},
                    {0.55f, 0.40f, 0.20f, 1.0f},
                    {0.15f, 0.30f, 0.90f, 1.0f},
                };
                const float4& base  = kArrAreaColor[area % 4];
                const float32 shade = ( triangleIndex / 2 ) % 2 == 0 ? 1.0f : kAlternateTriangleShade;
                return float4{ base._x * shade, base._y * shade, base._z * shade, 1.0f };
            }

            static MeshVertex makeVertex( const float3& position, const float4& color )
            {
                return MeshVertex::make( position, float3{ 0.0f, 1.0f, 0.0f }, float2{}, color );
            }

            /** @brief @p bWanted 면 @p handle 의 보기 오브젝트를 (없으면 세워) 원점에 맞추고 그 메시 컴포넌트를, 아니면 지우고 nullptr 를 냅니다. */
            static MeshComponent* syncViewMesh( GameObjectManager& manager, GameObjectHandle& handle, const hashed_string& name, bool bWanted )
            {
                GameObject* pView = manager.resolveGameObject( handle );
                if ( bWanted == false )
                {
                    if ( pView != nullptr )
                        manager.destroyGameObject( pView );
                    handle = GameObjectHandle{};
                    return nullptr;
                }
                if ( pView == nullptr )
                {
                    pView = manager.createGameObject( name );
                    pView->setTransient( true ); // 세운 쪽이 다시 세우는 파생 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
                    // 수정자를 메시보다 먼저 단다 — 뒤에 달면 상자 있는 메시의 타일을 다시 베이크하고, 베이크가 이 보기를 다시 만들어 고리가 된다.
                    pView->addComponent<NavMeshModifierComponent>()->setIgnoreFromBuild( true );
                    (void)pView->addComponent<MeshComponent>();
                    handle = pView->getHandle();
                }
                MeshComponent* pMeshComponent = pView->getComponent<MeshComponent>();
                // 정점은 내비메시의 절대 자리이고 오브젝트가 (절대 0 의 로컬 자리)에 선다 — 원점을 옮기면 루트와 함께 옮겨진다.
                if ( pMeshComponent != nullptr )
                    pMeshComponent->setZeroOriginPosition( float3{} );
                return pMeshComponent;
            }

            static void setViewMesh( MeshComponent& component, vector<MeshVertex>&& listVertex )
            {
                shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
                mesh->setVertices( std::move( listVertex ) );
                component.setMesh( std::move( mesh ) );
            }

            /** @brief 두 점을 잇는 폭 0.12 m 띠(위를 보는 사각형 둘 — 양면)를 더합니다. */
            static void appendRibbon( const float3& from, const float3& to, const float4& color, vector<MeshVertex>& outListVertex )
            {
                const float3  delta  = to - from;
                const float32 length = float3::getHorizontalDistance( from, to );
                if ( length < MathUtil::kCoarseEpsilon )
                    return;
                const float3 side{ -delta._z / length * kLinkRibbonHalfWidth, 0.0f, delta._x / length * kLinkRibbonHalfWidth };
                const float3 kLift{ 0.0f, 0.1f, 0.0f };
                const float3 arrCorner[4] = { from - side + kLift, from + side + kLift, to + side + kLift, to - side + kLift };
                const uint32 arrIndex[]   = { 0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2 };
                for ( const uint32 index : arrIndex )
                {
                    outListVertex.push_back( makeVertex( arrCorner[index], color ) );
                }
            }

            /** @brief 내비메시 · 군중이 내는 절대 자리의 선을 로컬로 옮겨 넘깁니다(디버그 선은 오브젝트와 같은 로컬 월드다). */
            class AbsoluteLineRenderer final : public IPhysicsDebugRenderer
            {
            public:
                AbsoluteLineRenderer( IPhysicsDebugRenderer& inner, const WorldOrigin& origin )
                    : _inner{ inner }
                    , _origin{ origin }
                {
                }
                void drawLine( const float3& from, const float3& to, const float4& color ) override { _inner.drawLine( _origin.toLocal( from ), _origin.toLocal( to ), color ); }

            private:
                IPhysicsDebugRenderer& _inner;
                const WorldOrigin&     _origin;
            };
        };
        using Internal = NavDebugViewSubsystemInternal;
    } // namespace

    SW_SCENE_SUBSYSTEM( NavDebugViewSubsystem, DestroyPost, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure } ) )

    NavDebugViewSubsystem::NavDebugViewSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _listSurfaceRevision{}
        , _surfaceObject{}
        , _pathObject{}
    {
    }

    void NavDebugViewSubsystem::update( GameSeconds /*deltaTime*/ )
    {
    }

    void NavDebugViewSubsystem::onSceneCleared()
    {
        _listSurfaceRevision.clear();
        _surfaceObject = GameObjectHandle{};
        _pathObject    = GameObjectHandle{};
    }

    void NavDebugViewSubsystem::drawLines( IPhysicsDebugRenderer& renderer, NavDebugDrawFlag flags ) const
    {
        const vector<unique_ptr<NavMeshState>>& listState = Internal::getStates( *_pManager );
        const WorldOrigin&                      origin    = _pManager->getWorldOrigin();
        Internal::AbsoluteLineRenderer          absoluteRenderer{ renderer, origin };
        if ( EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Cluster ) )
            drawClusterGraph( renderer );
        const float4 kMeshColor{ 0.1f, 0.85f, 0.9f, 1.0f };
        const float4 kObstacleColor{ 1.0f, 0.25f, 0.2f, 1.0f };
        for ( const unique_ptr<NavMeshState>& pState : listState )
        {
            if ( EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Mesh ) )
                pState->getNavMesh().drawDebug( absoluteRenderer, kMeshColor );
            const INavCrowd* pCrowd = pState->findCrowd();
            if ( pCrowd != nullptr && EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Path | NavDebugDrawFlag::Velocity ) )
                pCrowd->drawDebug( absoluteRenderer, EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Path ), EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Velocity ) );
        }
        if ( EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Obstacle ) == false )
            return;
        NavConvexVolume volume;
        for ( const NavMeshObstacleComponent* pObstacle : _pManager->getComponentRegistry().getAll<NavMeshObstacleComponent>() )
        {
            if ( ReflectedFieldRead::read<bool>( *pObstacle, Internal::kCarvedField ) == false || pObstacle->tryMakeVolume( volume ) == false )
                continue;
            for ( size_t pointIndex = 0; pointIndex < volume._listPoint.size(); ++pointIndex )
            {
                const float3& from = volume._listPoint[pointIndex];
                const float3& to   = volume._listPoint[( pointIndex + 1 ) % volume._listPoint.size()];
                renderer.drawLine( float3{ from._x, volume._minY, from._z }, float3{ to._x, volume._minY, to._z }, kObstacleColor );
                renderer.drawLine( float3{ from._x, volume._maxY, from._z }, float3{ to._x, volume._maxY, to._z }, kObstacleColor );
            }
        }
    }

    void NavDebugViewSubsystem::drawClusterGraph( IPhysicsDebugRenderer& renderer ) const
    {
        // 클러스터는 작은 십자, 간선은 중심 사이 선이다. 색은 그 클러스터 타일의 스트리밍 단계(오름 초록 · 읽는 중 노랑 · 내려감 회색 · 실패 빨강).
        const vector<unique_ptr<NavMeshState>>& listState = Internal::getStates( *_pManager );
        const WorldOrigin&                      origin    = _pManager->getWorldOrigin();
        const float3                            lift{ 0.0f, Internal::kClusterLift, 0.0f };
        const float3                            markX{ Internal::kClusterMarkSize, 0.0f, 0.0f };
        const float3                            markZ{ 0.0f, 0.0f, Internal::kClusterMarkSize };
        for ( const unique_ptr<NavMeshState>& pState : listState )
        {
            const vector<NavClusterGraph::Cluster>& listCluster = pState->getStreamTiles().getClusterGraph().getClusterList();
            const vector<NavClusterGraph::Edge>&    listEdge    = pState->getStreamTiles().getClusterGraph().getEdges();
            for ( const NavClusterGraph::Cluster& cluster : listCluster )
            {
                const optional<AsyncLoadState> tileState = pState->getStreamTiles().findTileState( cluster._tileX, cluster._tileZ );
                float4                         color     = Internal::kClusterUnloadedColor;
                if ( tileState == AsyncLoadState::Ready )
                    color = Internal::kClusterLoadedColor;
                else if ( tileState == AsyncLoadState::Pending )
                    color = Internal::kClusterLoadingColor;
                else if ( tileState == AsyncLoadState::Failed )
                    color = Internal::kClusterFailedColor;
                const float3 center = origin.toLocal( cluster._center ) + lift;
                const float4 edgeColor{ color._x, color._y, color._z, Internal::kClusterEdgeAlpha };
                renderer.drawLine( center - markX, center + markX, color );
                renderer.drawLine( center - markZ, center + markZ, color );
                for ( uint32 edgeIndex = cluster._firstEdge; edgeIndex < cluster._firstEdge + cluster._edgeCount; ++edgeIndex )
                {
                    renderer.drawLine( center, origin.toLocal( listCluster[listEdge[edgeIndex]._target]._center ) + lift, edgeColor );
                }
            }
        }
        // 먼 경로 — 자리 → 중간 목표(주황) → 대략 점들(보라). 가상 이동은 자리에서 바로 대략 점이다.
        for ( const NavMeshAgentComponent* pAgent : _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>() )
        {
            if ( pAgent->isFollowingCoarseRoute() == false && pAgent->isInVirtualMove() == false )
                continue;
            float3 from = pAgent->getAgentPosition() + lift;
            if ( pAgent->isFollowingCoarseRoute() )
            {
                renderer.drawLine( from, pAgent->getRouteTarget() + lift, Internal::kRouteTargetColor );
                from = pAgent->getRouteTarget() + lift;
            }
            for ( const float3& point : pAgent->getCoarseRoutePoints() )
            {
                renderer.drawLine( from, point + lift, Internal::kRouteCoarseColor );
                from = point + lift;
            }
        }
    }

    void NavDebugViewSubsystem::updateSolidView( bool bShown )
    {
        GameObjectManager&                      manager   = *_pManager;
        const vector<unique_ptr<NavMeshState>>& listState = Internal::getStates( *_pManager );
        const WorldOrigin&                      origin    = _pManager->getWorldOrigin();
        const bool                              bWanted   = bShown && listState.empty() == false;

        // 걷는 면은 내비메시 판이 바뀐 때만 다시 짓는다(프레임마다 지으면 타일 전체를 모아 다시 올린다. 언리얼도 바뀐 때만 짓는다).
        vector<BuiltRevision> listRevision;
        if ( bWanted )
        {
            for ( const unique_ptr<NavMeshState>& pState : listState )
            {
                listRevision.push_back( BuiltRevision{ &pState->getNavMesh(), pState->getNavMesh().getRevision() } );
            }
        }
        const bool     bSurfaceStale = manager.resolveGameObject( _surfaceObject ) == nullptr || listRevision != _listSurfaceRevision;
        MeshComponent* pSurface      = Internal::syncViewMesh( manager, _surfaceObject, hashed_string( "NavMeshDebugView" ), bWanted );
        _listSurfaceRevision         = std::move( listRevision );
        if ( pSurface != nullptr && bSurfaceStale )
        {
            vector<MeshVertex> listVertex;
            vector<float3>     listCorner;
            vector<uint8>      listArea;
            for ( const unique_ptr<NavMeshState>& pState : listState )
            {
                pState->getNavMesh().collectDebugTriangles( listCorner, listArea );
                for ( size_t triangleIndex = 0; triangleIndex < listArea.size(); ++triangleIndex )
                {
                    const float4 color = Internal::makeAreaColor( listArea[triangleIndex], triangleIndex );
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        listVertex.push_back( Internal::makeVertex( listCorner[triangleIndex * 3 + corner] + float3{ 0.0f, Internal::kViewLift, 0.0f }, color ) );
                    }
                }
            }
            Internal::setViewMesh( *pSurface, std::move( listVertex ) );
        }

        // 에이전트 경로 띠 — 자리 → 다음 모퉁이 → 목적지. 움직이므로 프레임마다 짓는다.
        vector<MeshVertex> listPathVertex;
        const float4       kPathColor{ 1.0f, 0.55f, 0.05f, 1.0f };
        if ( bWanted )
        {
            for ( const NavMeshAgentComponent* pAgent : manager.getComponentRegistry().getAll<NavMeshAgentComponent>() )
            {
                const bool bNotFollowingPath = kNavDebugField<CrowdAgentID>.read( *pAgent ) == NavCrowdAgentID{} || pAgent->hasDestination() == false ||
                                               pAgent->getMoveStatus() != NavMoveStatus::Moving;
                if ( bNotFollowingPath )
                    continue;
                const float3 corner = origin.toAbsolute( pAgent->getNextCorner() );
                Internal::appendRibbon( origin.toAbsolute( pAgent->getAgentPosition() ), corner, kPathColor, listPathVertex );
                Internal::appendRibbon( corner, origin.toAbsolute( pAgent->getDestination() ), kPathColor, listPathVertex );
            }
        }
        MeshComponent* pPath = Internal::syncViewMesh( manager, _pathObject, hashed_string( "NavMeshDebugPathView" ), listPathVertex.empty() == false );
        if ( pPath != nullptr )
            Internal::setViewMesh( *pPath, std::move( listPathVertex ) );
    }

    void NavDebugViewSubsystem::collectStreamStats( vector<NavStreamStats>& outListStats ) const
    {
        outListStats.clear();
        for ( const unique_ptr<NavMeshState>& pState : Internal::getStates( *_pManager ) )
        {
            const NavMeshState::StreamTileSet& streamTiles = pState->getStreamTiles();
            NavStreamStats&                    stats       = outListStats.emplace_back();
            stats._agentType                               = pState->getAgentType();
            stats._clusterCount                            = static_cast<uint32>( streamTiles.getClusterGraph().getClusterList().size() );
            stats._clusterEdgeCount                        = static_cast<uint32>( streamTiles.getClusterGraph().getEdges().size() );
            stats._streamTileCount                         = streamTiles.getTileCount();
            stats._loadedTileCount                         = streamTiles.countTiles( AsyncLoadState::Ready );
            stats._loadingTileCount                        = streamTiles.countTiles( AsyncLoadState::Pending );
            stats._failedTileCount                         = streamTiles.countTiles( AsyncLoadState::Failed );
            stats._replanCount                             = kNavDebugField<RouteReplanCount>.read( *pState );
            for ( const NavMeshAgentComponent* pAgent : _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>() )
            {
                if ( kNavDebugField<AgentNavMeshState>.read( *pAgent ) != pState.get() )
                    continue;
                stats._coarseRouteAgentCount += pAgent->isFollowingCoarseRoute() ? 1u : 0u;
                stats._virtualAgentCount += pAgent->isInVirtualMove() ? 1u : 0u;
            }
        }
    }
} // namespace sw
