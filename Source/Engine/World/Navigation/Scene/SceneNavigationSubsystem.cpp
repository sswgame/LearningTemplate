#include "pch.h"

#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/ContentSource.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/World/Navigation/Component/NavMeshModifierComponent.h"
#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/World/Navigation/Component/NavMeshSurfaceComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/Scene/NavGeometryCollector.h"
#include "Engine/World/Navigation/Scene/NavGeometryContribution.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 리플레이 키의 내비게이션 상태 바이트입니다(에이전트 칸은 `NavMeshAgentComponent::SimulationState`). */
        constexpr StateFormatDesc kSimulationStateFormat{ "SWNS" };

        /** @brief 리플레이 키의 내비게이션 몫입니다. 에이전트는 주인 id 차례입니다. */
        struct NavSimulationState
        {
            struct Agent
            {
                uint64                                 _objectID{ 0 };
                NavMeshAgentComponent::SimulationState _state;
            };
            vector<Agent> _listAgent;

            SW_DECLARE_STATE_IO();
        };

        void NavSimulationState::serializeState( StateIO& io )
        {
            io.list( _listAgent, sizeof( uint64 ), [&io]( Agent& agent )
            {
                io.value( agent._objectID );
                io.value( agent._state );
            } );
            io.end();
        }

        struct SceneNavigationSubsystemInternal
        {
            static constexpr float32 kAlternateTriangleShade = 0.8f;
            static constexpr float32 kLinkRibbonHalfWidth    = 0.06f;

            /** @brief 플레이를 시작했고 켜져 있으며 지워지는 중이 아니고 주인이 계층에서 켜진 컴포넌트면 true 입니다(갱신이 다루는 대상). */
            static bool isLive( const Component& component )
            {
                return component.hasBegunPlay() && component.isActiveInHierarchy() && component.isPendingDestroy() == false && component.getOwner().isActiveInHierarchy();
            }

            /** @brief 경로 일입니다. 풀이는 절대 자리에서 한다 — 원점이 그 사이 옮겨져도 같은 길이다. */
            static NavPathSolver::Job makePathJob( const WorldOrigin& origin, const hashed_string& agentType, const float3& start, const float3& end )
            {
                NavPathSolver::Job job;
                job._agentType = agentType;
                job._start     = origin.toAbsolute( start );
                job._end       = origin.toAbsolute( end );
                return job;
            }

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

            /** @brief 런타임 베이크에 들어가는 입력(에이전트 값 · 기하 · 범위 · 덧칠 부피)의 해시입니다. */
            static uint64 computeBakeInputHash( const NavAgentTypeDef& agentType, const NavMeshGeometry& geometry, const AABB& bounds, const vector<NavConvexVolume>& listVolume )
            {
                Hasher hasher{ NavMeshSettings::computeAgentTypeHash( agentType ) };
                hasher.add( geometry.computeHash() );
                hasher.add( bounds._min );
                hasher.add( bounds._max );
                for ( const NavConvexVolume& volume : listVolume )
                {
                    for ( const float3& point : volume._listPoint )
                    {
                        hasher.add( point );
                    }
                    hasher.add( volume._minY );
                    hasher.add( volume._maxY );
                    hasher.add( volume._area );
                }
                return hasher.finish();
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
    } // namespace

    /**
     * @class NavMeshBakeCacheSubsystem
     * @brief 이 프로세스가 런타임에 구운 내비 타일을 (씬 경로, 에이전트 종류)마다 남깁니다. 같은 씬을 다시 켜면 입력(설정 · 기하 · 범위 · 덧칠 부피)의 해시가 같을 때 굽지 않고 끼웁니다.
     * @details 게임 스레드만 씁니다(`ensureState`). 디스크에 남기지 않아 굽는 코드가 바뀐 실행에 낡은 타일이 넘어가지 않습니다.
     */
    // shortcut: 항목을 비우지 않는다(수 = 구운 씬 × 에이전트 종류). 런타임에 씬을 지어 내는 게임이 생기면 바이트 상한과 LRU 를 둔다
    class NavMeshBakeCacheSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "NavMeshBakeCacheSubsystem", MemoryTag::Navigation );

        /** @brief @p key 를 같은 입력(@p inputHash)으로 구운 타일입니다. 없거나 입력이 다르면 nullptr 입니다. */
        const vector<NavTileData>* find( const string& key, uint64 inputHash ) const
        {
            const auto it     = _mapKeyToEntry.find( key );
            const bool bFound = it != _mapKeyToEntry.end() && it->second._inputHash == inputHash;
            if ( bFound )
                _stats.recordHit();
            else
                _stats.recordMiss();
            return bFound ? &it->second._listTile : nullptr;
        }

        /** @brief @p key 의 타일을 바꿔 남깁니다. */
        void store( const string& key, uint64 inputHash, vector<NavTileData> listTile ) { _mapKeyToEntry[key] = Entry{ inputHash, std::move( listTile ) }; }

    private:
        struct Entry
        {
            uint64              _inputHash{ 0 };
            vector<NavTileData> _listTile;
        };

        unordered_map<string, Entry> _mapKeyToEntry;
        CacheStatsHandle             _stats{ CacheStats::getOrCreate( "NavMeshBake" ) };

        SW_SUBSYSTEM_SLOT( NavMeshBakeCacheSubsystem, Optional, HostOnly );
    };

    SW_ENGINE_SUBSYSTEM( NavMeshBakeCacheSubsystem, Shared, engine::kDefaultSubsystemFactory );

    // 군중 진행(⑤)은 `Navigation` 단계 끝에 워커로 가고 `FlushPostAnimation` 본문 앞에서 마친다(⑥) — 그 사이 `Animation` 단계와 겹친다.
    // 그 일이 만지는 씬 데이터는 내비게이션(군중 · 에이전트 이동 상태)뿐이다. 오브젝트 자리 · 컨트롤러 속도는 ⑥ 이 게임 스레드에서 쓴다.
    SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB( SceneNavigationSubsystem, Navigation, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::Navigation, SceneDataType::Transform }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure } ), FlushPostAnimation, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::Navigation }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) )

    SceneNavigationSubsystem::DirtyAreaSet::DirtyAreaSet()
        : _listArea{}
        , _listObstacleArea{}
        , _areaLock{}
        , _bGeometryDirty{ false }
        , _bObstacleVolumeDirty{ SW_FALSE }
    {
    }

    void SceneNavigationSubsystem::DirtyAreaSet::add( const AABB& bounds, bool bGeometryChanged )
    {
        if ( bounds.isValid() == false )
            return;
        _areaLock.lock();
        _listArea.push_back( bounds );
        _bGeometryDirty = _bGeometryDirty || bGeometryChanged;
        _areaLock.unlock();
    }

    void SceneNavigationSubsystem::DirtyAreaSet::addObstacleArea( const AABB& bounds )
    {
        if ( bounds.isValid() )
            _listObstacleArea.push_back( bounds );
        _bObstacleVolumeDirty = SW_TRUE;
    }

    SceneNavigationSubsystem::DirtyAreaSet::Batch SceneNavigationSubsystem::DirtyAreaSet::take()
    {
        Batch batch;
        _areaLock.lock();
        batch._listArea.swap( _listArea );
        batch._bGeometryDirty = _bGeometryDirty;
        _bGeometryDirty       = false;
        _areaLock.unlock();
        batch._listObstacleArea.swap( _listObstacleArea );
        batch._bObstacleVolumeDirty = _bObstacleVolumeDirty == SW_TRUE;
        _bObstacleVolumeDirty       = SW_FALSE;
        return batch;
    }

    void SceneNavigationSubsystem::DirtyAreaSet::restore( const Batch& batch )
    {
        _areaLock.lock();
        _listArea.insert( _listArea.end(), batch._listArea.begin(), batch._listArea.end() );
        _bGeometryDirty = _bGeometryDirty || batch._bGeometryDirty;
        _areaLock.unlock();
        _listObstacleArea.insert( _listObstacleArea.end(), batch._listObstacleArea.begin(), batch._listObstacleArea.end() );
    }

    uint32 SceneNavigationSubsystem::DirtyAreaSet::getPendingCount() const
    {
        _areaLock.lock();
        const uint32 count = static_cast<uint32>( _listArea.size() );
        _areaLock.unlock();
        return count;
    }

    SceneNavigationSubsystem::SceneNavigationSubsystem( GameObjectManager& manager )
        : _settings{}
        , _sourcePath{}
        , _pCookedAsset{}
        , _stateTable{ _settings }
        , _listSurfaceAgentTypeScratch{}
        , _listGeometrySource{ "SceneNavigationSubsystem.GeometrySource", SW_DELEGATE_METHOD( RegistrationList<INavGeometrySource>::ReleaseFunction, &SceneNavigationSubsystem::releaseGeometrySource, this ) }
        , _listFailedAgentType{}
        , _listAreaCostOverride{}
        , _dirtyAreas{}
        , _rebakedTileCount{}
        , _debugView{}
        , _pathSolver{ _stateTable }
        , _pathQueue{ _pathSolver }
        , _listAgentTransformWrite{}
        , _listWrittenAgent{}
        , _listAgentWriteResult{}
        , _pManager{ &manager }
        , _waitingMeshCount{ 0 }
        , _crowdDeltaTime{ 0.0f }
        , _bSettingsLoaded{ SW_FALSE }
        , _bIgnoreCooked{ SW_FALSE }
        , _bHasRestoreSlot{ SW_FALSE }
        , _bFinishTileJobs{ SW_FALSE }
        , _crowdJob{ "NavCrowdUpdate" }
    {
    }

    SceneNavigationSubsystem::~SceneNavigationSubsystem()
    {
        releaseNavMeshes(); // 컴포넌트는 매니저의 `clear` 가 이미 뺐다
    }

    void SceneNavigationSubsystem::releaseNavMeshes()
    {
        // 워커가 군중 · 내비메시를 읽고 있다 — 놓기 전에 기다린다. 넘긴 군중 결과(⑥)와 경로 요청은 씬과 함께 버린다(옛 핸들은 `Unknown`).
        (void)_crowdJob.finish();
        (void)_pathQueue.clear(); // 내비메시를 놓는 것은 아래 줄이다 — 증표 없이 상태 표를 통째로 비운다
        _waitingMeshCount = 0;    // 미룬 마련은 씬과 함께 사라진다 — 남기면 자동화 사진이 영영 기다린다
        _stateTable.clear();
        (void)_dirtyAreas.take();
        _listAreaCostOverride.clear(); // 지역 프로필이 정한 비용은 그 씬의 것이다
    }

    void SceneNavigationSubsystem::onSceneCleared()
    {
        releaseNavMeshes();
        const ComponentRegistry& registry = _pManager->getComponentRegistry();
        for ( NavMeshAgentComponent* pAgent : registry.getAll<NavMeshAgentComponent>() )
        {
            pAgent->leaveCrowd();
        }
        for ( NavMeshObstacleComponent* pObstacle : registry.getAll<NavMeshObstacleComponent>() )
        {
            pObstacle->_bCarved = SW_FALSE;
        }
    }

    uint32 SceneNavigationSubsystem::getAgentCount() const
    {
        return static_cast<uint32>( _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>().size() );
    }

    bool SceneNavigationSubsystem::writeSimulationState( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        if ( _crowdJob.isPending() )
        {
            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.SimulationStateMidUpdate", "The navigation state cannot be captured while the crowd update is still running - capture it at the frame start" );
            return false;
        }
        // 같은 상태면 같은 바이트여야 키끼리 견줄 수 있어 등록 차례 대신 주인 id 차례로 적는다.
        vector<NavMeshAgentComponent*> listAgent;
        for ( NavMeshAgentComponent* pAgent : _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>() )
        {
            listAgent.push_back( pAgent );
        }
        VectorUtil::sort( listAgent, []( const NavMeshAgentComponent* pLhs, const NavMeshAgentComponent* pRhs )
        { return pLhs->getOwner().getObjectID() < pRhs->getOwner().getObjectID(); } );
        NavSimulationState state;
        state._listAgent.reserve( listAgent.size() );
        for ( const NavMeshAgentComponent* pAgent : listAgent )
        {
            NavSimulationState::Agent& entry = state._listAgent.emplace_back();
            entry._objectID                  = pAgent->getOwner().getObjectID();
            pAgent->captureSimulationState( entry._state );
        }
        Archive arch;
        arch.writeFormatHeader( kSimulationStateFormat );
        state.writeState( arch );
        if ( arch.isOk() == false )
        {
            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.SimulationStateNotWritten", "The navigation state of %# agents could not be written - the replay key is refused", listAgent.size() );
            return false;
        }
        arch.writeData( outBytes );
        restartCrowdPathSearches();
        _bFinishTileJobs = SW_TRUE;
        return true;
    }

    void SceneNavigationSubsystem::restartCrowdPathSearches() const
    {
        // 군중 경로 줄의 탐색 진행은 키에 실리지 않는다. 뜨는 쪽과 입히는 쪽이 다음 갱신에 같은 빈 줄에서 다시 세운다 — 에이전트가 없는 군중의 주인 잃은 탐색도 비운다.
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            const INavCrowd* pCrowd = pState->findCrowd();
            if ( pCrowd != nullptr )
                pCrowd->restartPathSearches();
        }
    }

    bool SceneNavigationSubsystem::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        const unordered_map<uint64, uint64>&          mapObjectID = context._mapObjectID;
        unordered_map<uint64, NavMeshAgentComponent*> mapAgent;
        for ( NavMeshAgentComponent* pAgent : _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>() )
        {
            mapAgent.emplace( pAgent->getOwner().getObjectID(), pAgent );
        }
        // 끝까지 읽고 에이전트를 모두 짝지은 뒤에만 입힌다 — 가운데 에이전트에서 깨지면 앞 에이전트만 바뀐 채 남는다.
        Archive arch( bytes.data(), bytes.size() );
        if ( arch.readFormatHeader( kSimulationStateFormat, "navigation state of the replay key" ) == false )
            return false;
        NavSimulationState state;
        if ( state.readState( arch ) == false )
        {
            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.SimulationStateUnread", "The navigation state of the replay key could not be read - the navigation is not restored" );
            return false;
        }
        struct MatchedAgent
        {
            NavMeshAgentComponent*                  _pAgent;
            NavMeshAgentComponent::SimulationState* _pState;
        };
        vector<MatchedAgent> listMatched;
        listMatched.reserve( state._listAgent.size() );
        for ( NavSimulationState::Agent& entry : state._listAgent )
        {
            const auto mappedIt = mapObjectID.find( entry._objectID );
            if ( mappedIt == mapObjectID.end() )
                continue; // 스냅숏이 싣지 않는 오브젝트(일시 오브젝트)라 다시 서지 않았다
            const auto agentIt = mapAgent.find( mappedIt->second );
            if ( agentIt == mapAgent.end() )
            {
                SW_LOG_ERROR_ID( "SceneNavigationSubsystem.SimulationStateAgentMissing", "The replay key carries a navmesh agent for object %# but the restored object has none - the navigation is not restored", mappedIt->second );
                return false;
            }
            listMatched.push_back( MatchedAgent{ agentIt->second, &entry._state } );
        }
        for ( const MatchedAgent& matched : listMatched )
        {
            releaseAgent( matched._pAgent ); // 군중에 든 채면 빼고, 다음 갱신이 다시 넣으며 상태를 입힌다
            if ( matched._pAgent->applySimulationState( std::move( *matched._pState ) ) )
                _bHasRestoreSlot = SW_TRUE;
        }
        restartCrowdPathSearches();
        _bFinishTileJobs = SW_TRUE;
        return true;
    }

    void SceneNavigationSubsystem::onWorldOriginShifted( const float3& delta )
    {
        const ComponentRegistry& registry = _pManager->getComponentRegistry();
        for ( NavMeshAgentComponent* pAgent : registry.getAll<NavMeshAgentComponent>() )
        {
            pAgent->applyWorldOffset( delta );
        }
        for ( NavMeshLinkComponent* pLink : registry.getAll<NavMeshLinkComponent>() )
        {
            if ( pLink->_reportedBounds.isValid() )
                pLink->_reportedBounds = AABB{ pLink->_reportedBounds._min + delta, pLink->_reportedBounds._max + delta };
        }
    }

    void SceneNavigationSubsystem::makePathLocal( NavPath& inoutPath ) const
    {
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        if ( origin.isZero() )
            return;
        for ( vector<float3>* pListPoint : { &inoutPath._listPoint, &inoutPath._listCoarsePoint } )
        {
            for ( float3& point : *pListPoint )
            {
                point = origin.toLocal( point );
            }
        }
    }

    void SceneNavigationSubsystem::setSettings( const NavMeshSettings& settings )
    {
        onSceneCleared();
        _settings        = settings;
        _bSettingsLoaded = SW_TRUE;
        _listFailedAgentType.clear();
    }

    const NavMeshSettings& SceneNavigationSubsystem::getSettings() const
    {
        if ( _bSettingsLoaded == false )
        {
            _bSettingsLoaded = SW_TRUE;
            _settings        = NavMeshSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() ); // 기동이 읽어 둔 엔진 기본 표(디스크를 읽지 않는다)
        }
        return _settings;
    }

    void SceneNavigationSubsystem::onAgentRegistered( const NavMeshAgentComponent& agent )
    {
        if ( agent._pendingCrowdSlot != NavCrowdAgentID{} )
            _bHasRestoreSlot = SW_TRUE; // 복원한 슬롯을 든 채 뺐다가 다시 건 에이전트
    }

    void SceneNavigationSubsystem::releaseAgent( NavMeshAgentComponent* pAgent )
    {
        if ( pAgent == nullptr || pAgent->_crowdAgentID == NavCrowdAgentID{} )
            return;
        waitCrowdUpdates(); // 군중 진행(⑤)이 워커에서 도는 중이면 끝난 뒤에 뺀다
        pAgent->_pNavMeshState->removeAgent( *pAgent );
    }

    void SceneNavigationSubsystem::onSurfaceRegistered( const NavMeshSurfaceComponent& surface )
    {
        // 표면이 없어 실패로 둔 종류는 나중에 온 표면(스트리밍 셀 · 스폰한 프리팹)이 맡으면 다시 마련한다(언리얼도 경계 볼륨이 들어오면 다시 짓는다).
        if ( _listFailedAgentType.empty() )
            return;
        const hashed_string defaultName = getSettings().getDefaultAgentTypeName();
        (void)VectorUtil::removeIf( _listFailedAgentType, [&surface, &defaultName]( const hashed_string& failed )
        { return surface.supportsAgentType( failed, defaultName ); } );
    }

    void SceneNavigationSubsystem::onSurfaceUnregistered( const NavMeshSurfaceComponent& surface )
    {
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            pState->clearSurface( surface );
        }
    }

    void SceneNavigationSubsystem::releaseObstacle( NavMeshObstacleComponent& obstacle )
    {
        if ( obstacle._bCarved == SW_FALSE )
            return;
        _dirtyAreas.addObstacleArea( obstacle._carvedBounds );
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            pState->getObstacleCache().remove( obstacle );
        }
        obstacle._bCarved = SW_FALSE;
    }

    Subscription SceneNavigationSubsystem::registerGeometrySource( INavGeometrySource* pSource )
    {
        // nullptr · 이미 등록한 소스는 목록이 거절한다(같은 소스가 두 번 들면 빼기가 하나만 지워 죽은 포인터가 남는다).
        return _listGeometrySource.subscribe( pSource, "Navigation geometry source" );
    }

    void SceneNavigationSubsystem::releaseGeometrySource( INavGeometrySource* pSource )
    {
        (void)_listGeometrySource.remove( pSource ); // 구독 하나가 등록 하나라 늘 있다
    }

    const NavMeshLinkComponent* SceneNavigationSubsystem::findLink( uint32 linkID ) const
    {
        if ( linkID == 0 )
            return nullptr;
        for ( const NavMeshLinkComponent* pLink : _pManager->getComponentRegistry().getAll<NavMeshLinkComponent>() )
        {
            if ( pLink->computeCurrentLinkID() == linkID )
                return pLink;
        }
        return nullptr;
    }

    void SceneNavigationSubsystem::applyLinkStates( const NavMeshWriteAccess& /*access*/ )
    {
        for ( NavMeshLinkComponent* pLink : _pManager->getComponentRegistry().getAll<NavMeshLinkComponent>() )
        {
            if ( pLink->_bEnabledDirty == SW_FALSE )
                continue;
            pLink->_bEnabledDirty = SW_FALSE;
            const uint32 linkID   = pLink->computeCurrentLinkID();
            for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
            {
                pState->getNavMesh().setOffMeshLinkEnabled( linkID, pLink->_bLinkEnabled );
            }
        }
    }

    void SceneNavigationSubsystem::invalidateArea( const AABB& bounds, bool bGeometryChanged )
    {
        _dirtyAreas.add( _pManager->getWorldOrigin().toAbsolute( bounds ), bGeometryChanged );
    }

    const NavAgentTypeDef* SceneNavigationSubsystem::resolveAgentType( const hashed_string& agentType )
    {
        const NavAgentTypeDef* pType = getSettings().findAgentType( agentType );
        if ( pType != nullptr )
            return pType;
        if ( VectorUtil::addUnique( _listFailedAgentType, agentType ) == false )
            return nullptr;
        SW_LOG_ERROR_ID( "SceneNavigationSubsystem.NavigationAgentTypeNot", "Navigation agent type '%#' is not in the navigation settings", agentType.c_str() );
        return nullptr;
    }

    bool SceneNavigationSubsystem::setAgentAreaCost( const hashed_string& agentType, const hashed_string& areaName, float32 cost, bool bAllowed )
    {
        const NavMeshSettings& settings  = getSettings();
        const NavAgentTypeDef* pType     = settings.findAgentType( agentType );
        const optional<uint8>  foundArea = settings.findAreaIndex( areaName );
        if ( pType == nullptr || foundArea.has_value() == false )
        {
            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.AreaCostUnknown", "setAgentAreaCost: agent type '%#' or area '%#' is not in the navigation settings", agentType.c_str(), areaName.c_str() );
            return false;
        }
        const uint8       areaIndex = *foundArea;
        AreaCostOverride* pExisting = VectorUtil::findIf( _listAreaCostOverride, [pType, areaIndex]( const AreaCostOverride& entry )
        { return entry._agentType == pType->_name && entry._areaIndex == areaIndex; } );
        if ( pExisting == nullptr )
        {
            _listAreaCostOverride.push_back( AreaCostOverride{ pType->_name, areaIndex, SW_TRUE, 1.0f } );
            pExisting = &_listAreaCostOverride.back();
        }
        pExisting->_cost     = MathUtil::max( cost, 1.0f ); // Recast 비용은 1 이상이다(보통 땅이 1)
        pExisting->_bAllowed = bAllowed ? SW_TRUE : SW_FALSE;
        if ( NavMeshState* pState = _stateTable.find( pType->_name ) )
        {
            NavQueryFilter filter = pState->getFilter();
            applyAreaCostOverrides( pType->_name, filter );
            waitCrowdUpdates(); // 군중은 진행 중이면 끝난 뒤에 바꾼다
            pState->setFilter( filter );
        }
        return true;
    }

    bool SceneNavigationSubsystem::tryGetAgentAreaCost( const hashed_string& agentType, const hashed_string& areaName, float32& outCost, bool& outbAllowed ) const
    {
        if ( _bSettingsLoaded == SW_FALSE )
            return false;
        const NavMeshSettings& settings  = _settings;
        const NavAgentTypeDef* pType     = settings.findAgentType( agentType );
        const optional<uint8>  foundArea = settings.findAreaIndex( areaName );
        if ( pType == nullptr || foundArea.has_value() == false )
            return false;
        const uint8    areaIndex = *foundArea;
        NavQueryFilter filter    = settings.makeDefaultFilter();
        applyAreaCostOverrides( pType->_name, filter );
        outCost     = filter._arrAreaCost[areaIndex];
        outbAllowed = ( filter._excludeAreaMask & static_cast<uint16>( 1u << areaIndex ) ) == 0;
        return true;
    }

    void SceneNavigationSubsystem::applyAreaCostOverrides( const hashed_string& agentType, NavQueryFilter& inoutFilter ) const
    {
        for ( const AreaCostOverride& entry : _listAreaCostOverride )
        {
            if ( entry._agentType != agentType )
                continue;
            inoutFilter._arrAreaCost[entry._areaIndex] = entry._cost;
            inoutFilter.setAreaAllowed( entry._areaIndex, entry._bAllowed == SW_TRUE );
        }
    }

    const NavMeshSurfaceComponent* SceneNavigationSubsystem::findSurface( const hashed_string& agentType ) const
    {
        const hashed_string defaultName = getSettings().getDefaultAgentTypeName();
        for ( const NavMeshSurfaceComponent* pSurface : _pManager->getComponentRegistry().getAll<NavMeshSurfaceComponent>() )
        {
            if ( pSurface->isActiveInHierarchy() && pSurface->supportsAgentType( agentType, defaultName ) )
                return pSurface;
        }
        return nullptr;
    }

    SceneNavigationSubsystem::CookedInstall SceneNavigationSubsystem::installCooked( NavMeshState& state, const NavAgentTypeDef& agentType, const shared_ptr<NavMeshGeometry>& pGeometry )
    {
        // 스트리밍 씬은 셀이 반경 안에서만 오르므로 지금 모은 기하가 씬 전체가 아니다 — 전체 입력 해시 대신 타일마다 그 영역의 입력 해시를 타일을 올릴 때 견준다
        // (`updateTileStreaming`). 머리만 읽어 타일을 원점 둘레로 올리고 내린다(언리얼 World Partition 의 내비 데이터 청크).
        const bool                     bStreamTiles = _pManager != nullptr && _pManager->getSubsystem<SceneStreamingSubsystem>().getHostGrid().isStreaming();
        const string                   cookedPath   = _pCookedAsset != nullptr ? string{ "(given)" } : NavMeshAsset::makeCookedPath( _sourcePath );
        shared_ptr<const NavMeshAsset> pAsset       = _pCookedAsset;
        // 쿠킹본만 읽는 실행은 런타임에 굽지 않는다(언리얼 `RequiresCookedData` 실행도 내비 데이터를 굽지 않는다). 소스 실행만 경고하고 굽는다.
        const auto reject = [&cookedPath, &agentType]( const utf8* pReason ) -> CookedInstall
        {
            if ( AssetIO::getContentSource() == ContentSource::Cooked )
            {
                SW_LOG_ERROR_ID( "SceneNavigationSubsystem.CookedNavmeshRefused", "Cooked navmesh '%#' (%#) %# - cooked content does not bake at runtime; cook again", cookedPath.c_str(), agentType._name.c_str(),
                                 pReason );
                return CookedInstall::Refused;
            }
            SW_LOG_WARNING_ID( "SceneNavigationSubsystem.CookedNavmeshBakedAtRuntime", "Cooked navmesh '%#' (%#) %# - baking at runtime", cookedPath.c_str(), agentType._name.c_str(), pReason );
            return CookedInstall::Bake;
        };
        // 여기 오는 종류는 표면이 맡는다(`ensureState`) — 쿠커도 그 종류를 굽는다(`SceneNavigationCooker::cookScene`). 쿠킹본이 없으면 다시 쿠킹하라는 오류다.
        if ( pAsset == nullptr )
        {
            if ( cookedPath.empty() || AssetIO::hasAsset( AssetID{ cookedPath } ) == false )
                return AssetIO::getContentSource() == ContentSource::Cooked ? reject( "is missing" ) : CookedInstall::Bake;
            shared_ptr<NavMeshAsset> pLoaded = make_shared<NavMeshAsset>();
            const bool               bLoaded = bStreamTiles ? pLoaded->loadHeadFromAsset( AssetID{ cookedPath } ) : pLoaded->loadFromAsset( AssetID{ cookedPath } );
            if ( bLoaded == false )
                return reject( "could not be read" );
            pAsset = std::move( pLoaded );
        }
        const NavMeshAssetEntry* pEntry = pAsset->findEntry( agentType._name );
        if ( pEntry == nullptr )
            return reject( "has no entry for this agent type" );
        if ( pEntry->_settingsHash != NavMeshSettings::computeAgentTypeHash( agentType ) )
            return reject( "does not match the scene or the settings" );
        // 전체 입력 해시는 정점 · 번호를 모두 훑는다 — 쿠킹본이 없거나 설정이 다르거나 스트리밍 씬이면 견줄 것이 없으니 재지 않는다(소스 실행의 매 기동 비용).
        // 세이브가 다른 구성(데이터 레이어 · 하위 레벨)을 얹으면 전체 해시가 다르다. 쿠킹본만 읽는 실행은 타일 해시로 가려 다른 타일만 굽고(스트리밍 타일과 같다), 소스 실행은
        // 지금 기하의 경계로 새로 굽는다 — 쿠킹 뒤에 넓힌 씬이 옛 경계에 잘리지 않게.
        bool bOtherInput = false;
        if ( bStreamTiles == false )
        {
            SW_PROFILE_SCOPE( "Nav.inputHash" );
            bOtherInput = pEntry->_inputHash != pGeometry->computeHash();
        }
        const bool bHasTileInputs = pEntry->_listTileInputHash.empty() == false && pEntry->_listTileInputHash.size() == pEntry->_listTile.size();
        const bool bTileByTile    = bHasTileInputs && AssetIO::getContentSource() == ContentSource::Cooked;
        if ( bOtherInput && bTileByTile == false )
            return reject( "does not match the scene or the settings" );
        if ( state.installCooked( agentType, _settings, pAsset, *pEntry, cookedPath, bStreamTiles ) == false )
            return reject( "could not be installed" );
        NavMeshState::TileBaker& tileBaker = state.getTileBaker();
        tileBaker.setGeometry( pGeometry );
        if ( bOtherInput )
        {
            tileBaker.addTilesWithOtherInput( *pEntry );
            state.warnGeometryOutside( *pGeometry );
            SW_LOG_INFO_ID( "SceneNavigationSubsystem.CookedNavmeshTilesRebaked", "내비메시 '%#': 씬 입력이 쿠킹 때와 달라 타일 %# 개를 다시 굽는다", agentType._name.c_str(), tileBaker.getPendingCount() );
        }
        return CookedInstall::Installed;
    }

    shared_ptr<NavMeshGeometry> SceneNavigationSubsystem::tryCollectGeometry( const NavMeshSurfaceComponent* pSurface, NavPendingMeshPolicy arrival, uint32& outPendingMeshCount ) const
    {
        shared_ptr<NavMeshGeometry> pGeometry = make_shared<NavMeshGeometry>();
        outPendingMeshCount                   = NavGeometryCollector::collectGeometry( SceneIterationKey{}, *_pManager, pSurface, _settings, _listGeometrySource.getItems(), arrival, *pGeometry );
        return outPendingMeshCount == 0 ? pGeometry : nullptr;
    }

    shared_ptr<const vector<NavConvexVolume>> SceneNavigationSubsystem::collectObstacleVolumes() const
    {
        // 뚫린 장애물의 부피는 `updateObstacles` 가 만들어 둔 것이다(컴포넌트의 `_volume`). 베이크 워커가 읽는 사본이라 베낀다.
        shared_ptr<vector<NavConvexVolume>> pListVolume = make_shared<vector<NavConvexVolume>>();
        for ( const NavMeshObstacleComponent* pObstacle : _pManager->getComponentRegistry().getAll<NavMeshObstacleComponent>() )
        {
            if ( pObstacle->_bCarved == SW_TRUE && pObstacle->_volume._listPoint.empty() == false )
                pListVolume->push_back( pObstacle->_volume );
        }
        return pListVolume;
    }

    NavMeshState* SceneNavigationSubsystem::ensureState( const hashed_string& agentType, NavPendingMeshPolicy arrival )
    {
        (void)getSettings(); // 빈 이름(기본 종류)은 설정을 읽은 뒤에야 풀린다
        NavMeshState* pExisting = _stateTable.find( agentType );
        if ( pExisting != nullptr )
            return pExisting;
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 틱 밖(에디터 굽기 · 경로 질의의 `ensureNavMesh`)에서도 부른다 — 내비메시는 이 서비스의 몫이다
        SW_PROFILE_SCOPE( "GT.Navigation.createNavMesh" );
        const NavAgentTypeDef* pType = resolveAgentType( agentType );
        if ( pType == nullptr || _pManager == nullptr )
            return nullptr;
        // 마련하다 실패한 종류는 다시 해 보지 않는다 — 갱신마다 기하를 모으고 오류를 남기게 된다.
        if ( VectorUtil::contains( _listFailedAgentType, pType->_name ) )
            return nullptr;

        // 소스 · 쿠킹 실행 모두 표면이 맡는 종류만 내비메시가 있다(언리얼 NavMeshBoundsVolume) — 쿠커가 표면 종류만 구우므로 두 실행이 같은 내비를 본다.
        const NavMeshSurfaceComponent* pSurface = findSurface( pType->_name );
        if ( pSurface == nullptr )
        {
            SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshNoSurface", "Agent type '%#' has no NavMeshSurfaceComponent in this scene - it has no navmesh", pType->_name.c_str() );
            _listFailedAgentType.push_back( pType->_name ); // 표면이 들어오면 `onSurfaceRegistered` 가 지운다
            return nullptr;
        }

        uint32                            pendingMeshCount = 0;
        const shared_ptr<NavMeshGeometry> pGeometry        = tryCollectGeometry( pSurface, arrival, pendingMeshCount );
        // 메시를 아직 읽는 중이다(쿠킹본의 입력 해시도 맞지 않는다). 실패가 아니라 다음 갱신이 다시 마련한다.
        if ( pGeometry == nullptr )
        {
            _waitingMeshCount += pendingMeshCount;
            return nullptr;
        }
        NavQueryFilter filter = _settings.makeDefaultFilter();
        applyAreaCostOverrides( pType->_name, filter );
        unique_ptr<NavMeshState> pState    = make_unique<NavMeshState>( *pType, pSurface, filter );
        INavMesh&                navMesh   = pState->getNavMesh();
        NavMeshState::TileBaker& tileBaker = pState->getTileBaker();
        // 장애물은 종류의 방식(`_obstacleMode`)대로 — 다시 베이크는 덧칠 부피로 타일에 베이크하고, 캐시는 베이크하지 않고 끼운 뒤 캐시 장애물로 넣는다.
        const bool                                      bObstacleCache = pType->_obstacleMode == NavObstacleMode::TileCache;
        const shared_ptr<const vector<NavConvexVolume>> pListVolume    = bObstacleCache ? make_shared<vector<NavConvexVolume>>() : collectObstacleVolumes();
        tileBaker.setVolumes( pListVolume );

        const CookedInstall cooked = _bIgnoreCooked == false ? installCooked( *pState, *pType, pGeometry ) : CookedInstall::Bake;
        if ( cooked == CookedInstall::Refused )
        {
            _listFailedAgentType.push_back( pType->_name );
            return nullptr;
        }
        const NavMeshBakeStats& stats = tileBaker.getStats();
        if ( cooked == CookedInstall::Installed )
        {
            // 쿠킹본에는 장애물이 없다 — 장애물 자리의 타일만 다시 베이크한다.
            for ( const NavConvexVolume& volume : *pListVolume )
            {
                tileBaker.addTilesOverlapping( volume.computeBounds() );
            }
            SW_LOG_INFO_ID( "SceneNavigationSubsystem.NavmeshLoadedCookedFile", "Navmesh '%#' loaded from the cooked file: %# tiles, %# polygons, %# ms", pType->_name.c_str(), stats._filledTileCount, stats._polygonCount,
                            stats._milliseconds );
        }
        else
        {
            if ( pGeometry->isEmpty() )
                SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshNoGeometryBake", "Navmesh '%#' has no geometry to bake (no visible static meshes or static bodies)", pType->_name.c_str() );
            const AABB bounds = NavGeometryCollector::computeBakeBounds( pSurface, *pGeometry );
            if ( pState->initializeGrid( *pType, _settings, bounds ) == false )
            {
                _listFailedAgentType.push_back( pType->_name );
                return nullptr;
            }
            // 같은 씬을 같은 입력으로 다시 켜면 구워 둔 타일을 끼운다. 다시 굽기(`_bIgnoreCooked`)는 남긴 것도 읽지 않는다.
            NavMeshBakeCacheSubsystem* const pBakeCache = _sourcePath.empty() ? nullptr : engine::EngineScopeUtil::findSubsystem<NavMeshBakeCacheSubsystem>();
            string                           bakeKey;
            uint64                           inputHash{ 0 };
            const vector<NavTileData>*       pListKeptTile = nullptr;
            if ( pBakeCache != nullptr )
            {
                bakeKey = _sourcePath;
                bakeKey += '|';
                bakeKey += pType->_name.c_str();
                inputHash = SceneNavigationSubsystemInternal::computeBakeInputHash( *pType, *pGeometry, bounds, *pListVolume );
                if ( _bIgnoreCooked == false )
                    pListKeptTile = pBakeCache->find( bakeKey, inputHash );
            }
            if ( pListKeptTile != nullptr && tileBaker.installTiles( *pListKeptTile ) )
            {
                tileBaker.setGeometry( pGeometry );
                SW_LOG_INFO_ID( "SceneNavigationSubsystem.NavmeshReusedBakedTiles", "내비메시 '%#' 는 앞서 구운 타일을 끼웠습니다: 타일 %#, 다각형 %#, %# ms", pType->_name.c_str(), stats._filledTileCount,
                                stats._polygonCount, stats._milliseconds );
            }
            else
            {
                // 못 구운 타일은 그 자리만 비운다 — 다시 굽기(`NavMeshState::TileBaker::applyFinished`)와 같은 정책이고 언리얼 · Recast 도 타일 하나의 실패로 내비메시를 버리지 않는다.
                // 몇 타일이 졌는지는 `NavMeshAsset::bakeAllTiles` 가 남기고 통계(`_failedTileCount`)에 든다. 쿠킹은 구멍 난 내비를 쓰지 않는다(`tryMakeCookedEntry`). 진 타일이 있으면 남기지 않아 다음에 다시 굽는다.
                vector<NavTileData> listBakedTile;
                const bool          bAllBaked = tileBaker.bakeAllTiles( pGeometry, pBakeCache != nullptr ? &listBakedTile : nullptr );
                if ( bAllBaked && pBakeCache != nullptr )
                    pBakeCache->store( bakeKey, inputHash, std::move( listBakedTile ) );
                // 빈 타일(삼각형 · 걸을 곳이 없어 바이트가 빈 것)은 실패가 아니다. 전체 수만 적으면 빈 타일이 진 타일로 읽힌다.
                const uint32 emptyCount = stats._tileCount - stats._filledTileCount - stats._failedTileCount;
                SW_LOG_INFO_ID( "SceneNavigationSubsystem.NavmeshBakedTilesPolygons", "Navmesh '%#' baked: %# tiles (%# with polygons, %# empty, %# failed), %# polygons, %# triangles in, %# ms", pType->_name.c_str(),
                                stats._tileCount, stats._filledTileCount, emptyCount, stats._failedTileCount, stats._polygonCount, pGeometry->getTriangleCount(), stats._milliseconds );
            }
        }
        // 캐시 방식 — 지금 뚫고 있는 장애물을 캐시에 넣는다(쿠킹본 · 런타임 베이크 모두 장애물 없는 층이다). 다음 갱신이 닿은 타일을 층에서 짓는다.
        for ( const NavMeshObstacleComponent* pObstacle : _pManager->getComponentRegistry().getAll<NavMeshObstacleComponent>() )
        {
            if ( pObstacle->_bCarved == SW_TRUE )
                pState->getObstacleCache().add( *pObstacle );
        }
        // 막힌 링크(닫힌 문)는 새 내비메시에도 막는다.
        for ( const NavMeshLinkComponent* pLink : _pManager->getComponentRegistry().getAll<NavMeshLinkComponent>() )
        {
            if ( pLink->_bLinkEnabled == false )
                navMesh.setOffMeshLinkEnabled( pLink->computeCurrentLinkID(), false );
        }
        pState->setCrowd( navMesh.createCrowd( pType->_maxCrowdAgentCount, MathUtil::max( 1.0f, pType->_radius * 2.0f ) ) );
        return &_stateTable.add( std::move( pState ) );
    }

    const INavMesh* SceneNavigationSubsystem::ensureNavMesh( const hashed_string& agentType )
    {
        // 도구 · 테스트 · 쿠킹이 "지금" 마련하는 길이다 — 결과를 그 자리에서 쓰므로 메시를 그 자리에서 읽는다(갱신은 `Defer` 로 기다리지 않는다).
        const NavMeshState* pState = ensureState( agentType, NavPendingMeshPolicy::Wait );
        return pState != nullptr ? &pState->getNavMesh() : nullptr;
    }

    void SceneNavigationSubsystem::collectSurfaceAgentTypes( vector<hashed_string>& outListAgentType ) const
    {
        outListAgentType.clear();
        for ( const NavMeshSurfaceComponent* pSurface : _pManager->getComponentRegistry().getAll<NavMeshSurfaceComponent>() )
        {
            if ( pSurface->isActiveInHierarchy() == false )
                continue;
            if ( pSurface->getAgentTypes().empty() )
                outListAgentType.push_back( hashed_string{} );
            for ( const hashed_string& agentType : pSurface->getAgentTypes() )
            {
                outListAgentType.push_back( agentType );
            }
        }
    }

    void SceneNavigationSubsystem::collectBakedAgentTypes( vector<hashed_string>& outListAgentType ) const
    {
        outListAgentType.clear();
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            outListAgentType.push_back( pState->getAgentType() );
        }
    }

    uint32 SceneNavigationSubsystem::rebakeAllNavMeshes()
    {
        SW_PROFILE_SCOPE( "GT.Navigation.rebakeAll" );
        vector<hashed_string> listAgentType;
        collectBakedAgentTypes( listAgentType );
        vector<hashed_string> listSurfaceAgentType;
        collectSurfaceAgentTypes( listSurfaceAgentType );
        listAgentType.insert( listAgentType.end(), listSurfaceAgentType.begin(), listSurfaceAgentType.end() );
        onSceneCleared();
        _listFailedAgentType.clear();
        _bIgnoreCooked = SW_TRUE;
        for ( const hashed_string& agentType : listAgentType )
        {
            (void)ensureNavMesh( agentType ); // 모르는 종류 · 기하 없음은 ensureNavMesh 가 이미 남긴다 — 센 수가 말해 준다
        }
        _bIgnoreCooked = SW_FALSE;
        return static_cast<uint32>( _stateTable.getStates().size() );
    }

    bool SceneNavigationSubsystem::tryMakeCookedEntry( const hashed_string& agentType, NavMeshAssetEntry& outEntry )
    {
        const NavMeshState* pState = ensureState( agentType, NavPendingMeshPolicy::Wait );
        if ( pState != nullptr )
            return pState->tryMakeCookedEntry( outEntry );
        outEntry = NavMeshAssetEntry{};
        return false;
    }

    const INavMesh* SceneNavigationSubsystem::findNavMesh( const hashed_string& agentType ) const
    {
        const NavMeshState* pState = _stateTable.find( agentType );
        return pState != nullptr ? &pState->getNavMesh() : nullptr;
    }

    INavCrowd* SceneNavigationSubsystem::findCrowd( const hashed_string& agentType ) const
    {
        const NavMeshState* pState = _stateTable.find( agentType );
        return pState != nullptr ? pState->findCrowd() : nullptr;
    }

    bool SceneNavigationSubsystem::isLoadedFromCooked( const hashed_string& agentType ) const
    {
        const NavMeshState* pState = _stateTable.find( agentType );
        return pState != nullptr && pState->isLoadedFromCooked();
    }

    NavPathStatus SceneNavigationSubsystem::findPath( const hashed_string& agentType, const float3& start, const float3& end, NavPath& outPath ) const
    {
        const NavMeshState* pState = _stateTable.find( agentType );
        if ( pState == nullptr )
        {
            outPath = NavPath{};
            return NavPathStatus::Failed;
        }
        const WorldOrigin&  origin = _pManager->getWorldOrigin();
        const NavPathStatus status = pState->getNavMesh().findPath( origin.toAbsolute( start ), origin.toAbsolute( end ), pState->getSearchExtent(), pState->getFilter(), outPath );
        makePathLocal( outPath );
        return status;
    }

    NavPathStatus SceneNavigationSubsystem::findStreamingPath( const hashed_string& agentType, const float3& start, const float3& end, NavPath& outPath ) const
    {
        const NavMeshState* pState = _stateTable.find( agentType );
        if ( pState == nullptr )
        {
            outPath = NavPath{};
            return NavPathStatus::Failed;
        }
        const WorldOrigin&  origin = _pManager->getWorldOrigin();
        const NavPathStatus status = pState->getStreamTiles().findPath( origin.toAbsolute( start ), origin.toAbsolute( end ), pState->getSearchExtent(), pState->getFilter(), outPath );
        makePathLocal( outPath );
        return status;
    }

    void SceneNavigationSubsystem::collectStreamStats( vector<NavStreamStats>& outListStats ) const
    {
        outListStats.clear();
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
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
            stats._replanCount                             = pState->getRouteReplanCount();
            for ( const NavMeshAgentComponent* pAgent : _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>() )
            {
                if ( pAgent->_pNavMeshState != pState.get() )
                    continue;
                stats._coarseRouteAgentCount += pAgent->isFollowingCoarseRoute() ? 1u : 0u;
                stats._virtualAgentCount += pAgent->isInVirtualMove() ? 1u : 0u;
            }
        }
    }

    NavPathHandle SceneNavigationSubsystem::requestPath( const hashed_string& agentType, const float3& start, const float3& end )
    {
        return _pathQueue.request( SceneNavigationSubsystemInternal::makePathJob( _pManager->getWorldOrigin(), agentType, start, end ) );
    }

    AsyncLoadState SceneNavigationSubsystem::takePathResult( NavPathHandle& inoutTicket, NavPath& outPath )
    {
        NavPathSolver::Job   job;
        const AsyncLoadState state = _pathQueue.takeResult( inoutTicket, job );
        if ( state == AsyncLoadState::Ready )
        {
            outPath = std::move( job._path );
            makePathLocal( outPath );
        }
        return state;
    }

    bool SceneNavigationSubsystem::tryGetNearestPoint( const hashed_string& agentType, const float3& position, NavLocation& outLocation ) const
    {
        const NavMeshState* pState = _stateTable.find( agentType );
        if ( pState == nullptr )
            return false;
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        if ( pState->getNavMesh().tryGetNearestPoint( origin.toAbsolute( position ), pState->getSearchExtent(), pState->getFilter(), outLocation ) == false )
            return false;
        outLocation._position = origin.toLocal( outLocation._position );
        return true;
    }

    bool SceneNavigationSubsystem::raycast( const hashed_string& agentType, const float3& start, const float3& end, NavRaycastHit& outHit ) const
    {
        const NavMeshState* pState = _stateTable.find( agentType );
        if ( pState == nullptr )
            return false;
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        if ( pState->getNavMesh().raycast( origin.toAbsolute( start ), origin.toAbsolute( end ), pState->getSearchExtent(), pState->getFilter(), outHit ) == false )
            return false;
        outHit._position = origin.toLocal( outHit._position );
        return true;
    }

    uint32 SceneNavigationSubsystem::getPendingTileCount() const
    {
        return countBakingTiles() + _dirtyAreas.getPendingCount();
    }

    void SceneNavigationSubsystem::update( GameSeconds deltaTime )
    {
        const ComponentRegistry& registry  = _pManager->getComponentRegistry();
        const bool               bAnything = registry.getAll<NavMeshAgentComponent>().empty() == false || registry.getAll<NavMeshObstacleComponent>().empty() == false ||
                                             registry.getAll<NavMeshSurfaceComponent>().empty() == false || registry.getAll<NavMeshLinkComponent>().empty() == false || _stateTable.getStates().empty() == false;
        _waitingMeshCount                  = 0; // 이번 갱신에 미룬 마련만 센다(사라진 표면 · 에이전트의 옛 기다림이 남지 않게)
        SW_PROFILE_SCOPE( "GT.Navigation.tick" );
        // ⓪ 지난 프레임에 넘긴 경로 질의를 수확한다 — 내비메시가 없어도 돈다(요청자는 `Failed` 결과를 받아야 기다림이 끝난다).
        const NavMeshWriteAccess access = completeNavMeshReads();
        if ( bAnything == false )
        {
            launchPathRequests();
            return;
        }
        // 이미 마련한 내비메시의 입력을 오르내린 것(데이터 레이어 묶음 · 하위 레벨 · 셀)에 맞춘다. 아래에서 새로 마련하는 것은 지금 기하로 서므로 그 앞에 둔다.
        refreshSceneContentGeometry();
        // 플레이 중이면 표면이 맡은 종류를 마련한다(처음 쓸 때 — 쿠킹본이 맞으면 읽고 아니면 베이크한다).
        if ( _pManager->hasBegunPlay() )
        {
            // 있게만 한다 — 모르는 종류 · 기하 없음은 ensureState 가 이미 남긴다. 메시를 읽는 중이면 다음 갱신이 다시 마련한다(게임 스레드가 디스크를 기다리지 않는다).
            collectSurfaceAgentTypes( _listSurfaceAgentTypeScratch );
            for ( const hashed_string& agentType : _listSurfaceAgentTypeScratch )
            {
                (void)ensureState( agentType, NavPendingMeshPolicy::Defer );
            }
        }
        // 순서에 뜻이 있다 — 끝난 타일 끼우기는 읽는 워커가 없는 이 자리(⓪ 의 증표)에서만, 새 일(베이크 · 경로 질의 · 군중)은 끼운 뒤에 넘긴다.
        updateObstacles();
        processDirtyAreas( NavPendingMeshPolicy::Defer );
        updateTileStreaming( access );
        if ( _bFinishTileJobs == SW_TRUE )
        {
            // 키를 뜨거나 입힌 뒤에는 재베이크 줄과 장애물 캐시 줄을 그 자리에서 비운다(`_bFinishTileJobs`). 메시를 읽느라 마련이 밀렸거나 영역이 남았으면 표시를 두고 다음 갱신이 다시 비운다.
            finishTileJobs( access, NavPendingMeshPolicy::Defer );
            _bFinishTileJobs = _waitingMeshCount > 0 || _dirtyAreas.getPendingCount() > 0 ? SW_TRUE : SW_FALSE;
        }
        else
        {
            for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
            {
                _rebakedTileCount.add( pState->getTileBaker().applyFinished( pState->getStreamTiles(), access ) );
                pState->getObstacleCache().update( deltaTime.count(), access ); // 캐시 방식은 장애물 요청을 층에서 바로 짓는다(끼우기와 같은 자리)
            }
        }
        applyLinkStates( access );
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            pState->getTileBaker().launch( _settings._maxConcurrentTileBakeCount );
        }
        syncAgentsIntoCrowds();
        launchPathRequests();
        launchCrowdUpdates( deltaTime );
    }

    void SceneNavigationSubsystem::launchPathRequests()
    {
        // 한 갱신의 경로 일은 설정의 상한까지다 — 몰린 요청이 한 프레임을 붙들지 않고 다음 갱신으로 넘어간다(요청 순서는 그대로).
        _pathQueue.launch( "NavPathQuery", engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? &engine::EngineScopeUtil::getSubsystem<TaskSubsystem>() : nullptr, getSettings()._maxPathRequestsPerUpdate );
    }

    NavMeshWriteAccess SceneNavigationSubsystem::completeNavMeshReads()
    {
        waitCrowdUpdates();
        return NavMeshWriteAccess{ _pathQueue.complete() };
    }

    void SceneNavigationSubsystem::updateObstacles()
    {
        const float32 moveThreshold = getSettings()._obstacleMoveThreshold;
        for ( NavMeshObstacleComponent* pObstacle : _pManager->getComponentRegistry().getAll<NavMeshObstacleComponent>() )
        {
            if ( SceneNavigationSubsystemInternal::isLive( *pObstacle ) == false )
            {
                releaseObstacle( *pObstacle );
                continue;
            }
            AABB releasedBounds;
            if ( pObstacle->tryCarve( moveThreshold, releasedBounds ) == false )
                continue;
            _dirtyAreas.addObstacleArea( releasedBounds );
            _dirtyAreas.addObstacleArea( pObstacle->_carvedBounds );
            // 캐시 방식 — 옛 장애물을 빼고 새 자세로 넣는다(타일은 다음 `ObstacleCache::update` 가 층에서 다시 짓는다).
            for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
            {
                pState->getObstacleCache().remove( *pObstacle );
                pState->getObstacleCache().add( *pObstacle );
            }
        }
    }

    void SceneNavigationSubsystem::processDirtyAreas( NavPendingMeshPolicy arrival )
    {
        const DirtyAreaSet::Batch               batch           = _dirtyAreas.take();
        const vector<unique_ptr<NavMeshState>>& listState       = _stateTable.getStates();
        const bool                              bNothingChanged = batch._listArea.empty() && batch._listObstacleArea.empty() && batch._bObstacleVolumeDirty == false;
        if ( listState.empty() || bNothingChanged )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.invalidate" );
        if ( batch._bObstacleVolumeDirty )
        {
            // 덧칠 부피는 다시 베이크 방식만 든다 — 캐시 방식은 장애물을 캐시로 받고 덧칠 부피를 받지 않는다(`INavMesh::bakeTile`).
            const shared_ptr<const vector<NavConvexVolume>> pListVolume = collectObstacleVolumes();
            for ( const unique_ptr<NavMeshState>& pState : listState )
            {
                if ( pState->getObstacleCache().isUsed() == false )
                    pState->getTileBaker().setVolumes( pListVolume );
            }
        }
        if ( batch._bGeometryDirty )
        {
            // 정적 기하가 바뀌었다(파괴 · 수정자) — 새 사본을 모은다. 베이크하는 중인 일은 옛 사본을 끝까지 읽는다.
            vector<shared_ptr<NavMeshGeometry>> listGeometry;
            for ( const unique_ptr<NavMeshState>& pState : listState )
            {
                uint32                      pendingMeshCount = 0;
                shared_ptr<NavMeshGeometry> pGeometry        = tryCollectGeometry( pState->findSurface(), arrival, pendingMeshCount );
                if ( pGeometry == nullptr )
                {
                    // 새로 놓인 메시를 아직 읽는 중이다 — 모든 종류의 옛 기하 · 타일을 그대로 두고 알린 것을 모두 다음 갱신으로 넘긴다.
                    _dirtyAreas.restore( batch );
                    return;
                }
                listGeometry.push_back( std::move( pGeometry ) );
            }
            for ( size_t stateIndex = 0; stateIndex < listState.size(); ++stateIndex )
            {
                listState[stateIndex]->getTileBaker().setGeometry( std::move( listGeometry[stateIndex] ) );
            }
        }
        for ( const unique_ptr<NavMeshState>& pState : listState )
        {
            NavMeshState::TileBaker& tileBaker = pState->getTileBaker();
            for ( const AABB& area : batch._listArea )
            {
                tileBaker.addTilesOverlapping( area );
            }
            if ( pState->getObstacleCache().isUsed() )
                continue;
            for ( const AABB& area : batch._listObstacleArea )
            {
                tileBaker.addTilesOverlapping( area );
            }
        }
    }

    void SceneNavigationSubsystem::refreshSceneContentGeometry()
    {
        // 셋 다 줄지 않는 번호라 합이 같으면 셋 다 그대로다.
        const uint64 contentSerial = _pManager->getSubsystem<SceneDataLayerSubsystem>().getGroupSerial() + _pManager->getSubsystem<SceneSubLevelSubsystem>().getContentSerial() +
                                     _pManager->getSubsystem<SceneStreamingSubsystem>().getChangeSerial();
        if ( contentSerial == _contentSerial )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.contentGeometry" );
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            if ( pState->getStreamTiles().isEmpty() == false )
                continue; // 스트리밍 타일은 `updateTileStreaming` 이 맞춘다
            uint32                      pendingMeshCount = 0;
            shared_ptr<NavMeshGeometry> pGeometry        = tryCollectGeometry( pState->findSurface(), NavPendingMeshPolicy::Defer, pendingMeshCount );
            if ( pGeometry == nullptr )
            {
                _waitingMeshCount += pendingMeshCount; // 오른 것의 메시를 아직 읽는 중이다. 번호를 따라가지 않아 다음 갱신이 다시 모은다
                return;
            }
            pState->warnGeometryOutside( *pGeometry );
            pState->getTileBaker().replaceGeometry( std::move( pGeometry ) );
        }
        _contentSerial = contentSerial;
    }

    void SceneNavigationSubsystem::updateTileStreaming( const NavMeshWriteAccess& access )
    {
        if ( _pManager == nullptr )
            return;
        const SceneStreamingSubsystem& streaming = _pManager->getSubsystem<SceneStreamingSubsystem>();
        if ( streaming.getHostGrid().isStreaming() == false )
            return;

        // 셀이 오르내렸으면 그 구역의 입력이 바뀌었다 — 기하를 다시 모으고 닿은 타일의 입력 해시를 다시 잰다(언리얼 내비 타일 무효화).
        vector<StreamingCellBounds> listChangedBounds;
        const uint64                changeSerial   = streaming.getChangeSerial();
        const uint64                subLevelSerial = _pManager->getSubsystem<SceneSubLevelSubsystem>().getContentSerial();
        if ( changeSerial != _streamingChangeSerial )
            streaming.collectBoundsChangedSince( _streamingChangeSerial, listChangedBounds );
        if ( subLevelSerial != _streamingSubLevelSerial ) // 하위 레벨 멤버는 셀에 들지 않아 경계를 모른다 — 모든 타일의 입력 해시를 다시 잰다
            listChangedBounds.push_back( StreamingCellBounds{ -MathUtil::kMaxFloat, -MathUtil::kMaxFloat, MathUtil::kMaxFloat, MathUtil::kMaxFloat } );
        bool bChangeConsumed = true;
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            NavMeshState::StreamTileSet& streamTiles = pState->getStreamTiles();
            if ( streamTiles.isEmpty() )
                continue;
            span<const StreamingCellBounds> listRefreshedBounds;
            if ( listChangedBounds.empty() == false )
            {
                uint32                      pendingMeshCount = 0;
                shared_ptr<NavMeshGeometry> pGeometry        = tryCollectGeometry( pState->findSurface(), NavPendingMeshPolicy::Defer, pendingMeshCount );
                if ( pGeometry == nullptr )
                {
                    bChangeConsumed = false; // 오른 셀의 메시를 아직 읽는 중이다 — 다음 갱신에 다시 모은다
                }
                else
                {
                    pState->getTileBaker().setGeometry( std::move( pGeometry ) );
                    listRefreshedBounds = listChangedBounds;
                }
            }
            streamTiles.update( streaming, _pManager->getWorldOrigin(), listRefreshedBounds, pState->getTileBaker(), access );
        }
        if ( bChangeConsumed )
        {
            _streamingChangeSerial   = changeSerial;
            _streamingSubLevelSerial = subLevelSerial;
        }
    }

    void SceneNavigationSubsystem::flushTileBakes()
    {
        const NavMeshWriteAccess access = completeNavMeshReads();
        updateObstacles();
        finishTileJobs( access, NavPendingMeshPolicy::Wait ); // 그 자리에서 끝내는 길이다(테스트 · 쿠킹). 메시를 기다려 영역도 남지 않는다
    }

    void SceneNavigationSubsystem::finishTileJobs( const NavMeshWriteAccess& access, NavPendingMeshPolicy arrival )
    {
        processDirtyAreas( arrival );
        // 영역은 세지 않는다. `Defer` 면 메시를 읽는 동안 영역이 남아 반복이 끝나지 않는다(남은 영역은 부른 쪽이 본다).
        while ( countBakingTiles() > 0 )
        {
            for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
            {
                pState->getTileBaker().launch( _settings._maxConcurrentTileBakeCount );
            }
            for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
            {
                pState->getTileBaker().wait();
                _rebakedTileCount.add( pState->getTileBaker().applyFinished( pState->getStreamTiles(), access ) );
            }
            processDirtyAreas( arrival );
        }
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            pState->getObstacleCache().finish( access ); // 장애물 캐시는 갱신마다 타일 하나를 짓는다(Detour 가 비용을 프레임에 나눈다). 다 지을 때까지 돈다
        }
    }

    uint32 SceneNavigationSubsystem::countBakingTiles() const
    {
        uint32 count = 0;
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            count += pState->getTileBaker().getPendingCount();
        }
        return count;
    }

    void SceneNavigationSubsystem::syncAgentsIntoCrowds()
    {
        const ComponentRegistry::View<NavMeshAgentComponent> viewAgent = _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>();
        if ( viewAgent.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.agents" );
        // 키 복원이 기록 쪽 슬롯에 다시 넣는 에이전트를 먼저 넣고(`NavMeshState::syncAgent`), 나머지는 등록 차례로 뒤에 넣는다.
        // 같은 갱신에 새로 든 에이전트가 빈 첫 슬롯을 받아 복원할 슬롯을 먼저 차지하지 않게 한다.
        // 슬롯을 기다리는 에이전트가 생긴 뒤(`_bHasRestoreSlot`)에만 훑는다 — 평소 프레임은 에이전트를 한 번만 돈다.
        bool bRestoredSlot = false;
        if ( _bHasRestoreSlot == SW_TRUE )
        {
            for ( const NavMeshAgentComponent* pAgent : viewAgent )
            {
                bRestoredSlot = bRestoredSlot || pAgent->_pendingCrowdSlot != NavCrowdAgentID{};
            }
            _bHasRestoreSlot = bRestoredSlot ? SW_TRUE : SW_FALSE;
        }
        vector<NavMeshAgentComponent*> listRestoreOrder;
        if ( bRestoredSlot )
        {
            for ( NavMeshAgentComponent* pAgent : viewAgent )
            {
                listRestoreOrder.push_back( pAgent );
            }
            VectorUtil::sort<SortStability::Stable>( listRestoreOrder, []( const NavMeshAgentComponent* pLhs, const NavMeshAgentComponent* pRhs )
            { return pLhs->computeCrowdRestoreOrder() < pRhs->computeCrowdRestoreOrder(); } );
        }
        for ( size_t agentIndex = 0; agentIndex < viewAgent.size(); ++agentIndex )
        {
            NavMeshAgentComponent& agent = *( bRestoredSlot ? listRestoreOrder[agentIndex] : viewAgent[agentIndex] );
            if ( SceneNavigationSubsystemInternal::isLive( agent ) == false )
            {
                releaseAgent( &agent );
                continue;
            }
            // 에이전트 종류를 바꿨다(코드 · 인스펙터) — 옛 군중에서 빼고 새 종류의 군중에 넣는다.
            if ( agent._pNavMeshState != nullptr && _stateTable.find( agent._agentType ) != agent._pNavMeshState )
                releaseAgent( &agent );
            NavMeshState* pState = agent._pNavMeshState != nullptr ? agent._pNavMeshState : ensureState( agent._agentType, NavPendingMeshPolicy::Defer );
            // 기하의 메시를 아직 읽는 중이라 마련을 미뤘다 — 실패로 두지 않고 다음 갱신에 다시 마련한다(목적지는 그대로 기다린다).
            if ( pState == nullptr && _waitingMeshCount > 0 )
                continue;
            if ( pState == nullptr || pState->findCrowd() == nullptr )
            {
                if ( agent._bHasDestination == SW_TRUE )
                    agent._moveStatus = NavMoveStatus::Failed;
                continue;
            }
            pState->syncAgent( agent );
        }
    }

    void SceneNavigationSubsystem::launchCrowdUpdates( GameSeconds deltaTime )
    {
        if ( _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>().empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.launchCrowd" );
        _crowdDeltaTime = deltaTime.count();
        // 종류 하나의 군중은 일 하나가 진행하고 에이전트별 단계를 그 안에서 작업 풀에 나눈다(`DetourNavCrowd`). 합류가 기다리는 시간은 이 일의 길이에서 그 사이의 애니메이션 단계를 뺀 만큼이다. 종류끼리는 서로 모르므로 같이 돈다. 결과는 스레드 수와 상관없다.
        // 띄움 · 합류 자리: 이번 틱의 목적지가 들어가야 해 더 일찍 못 띄우고, 결과(컨트롤러 속도)가 이번 물리에 들어야 해 더 늦게 못 합친다(미루면 한 프레임 지연 · 재생 상태에 비행 중 군중).
        for ( const unique_ptr<NavMeshState>& pState : _stateTable.getStates() )
        {
            pState->launchCrowdUpdate( _crowdJob, _crowdDeltaTime );
        }
    }

    void SceneNavigationSubsystem::waitCrowdUpdates()
    {
        SW_PROFILE_SCOPE( "GT.Navigation.waitCrowd" );
        _crowdJob.wait();
    }

    void SceneNavigationSubsystem::completeFrameJob()
    {
        waitCrowdUpdates(); // 워커를 기다린 시간(`GT.Navigation.waitCrowd`)은 아래 쓰기 구간에 넣지 않는다
        if ( _crowdJob.finish() == false )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.writeAgents" );
        _listAgentTransformWrite.clear();
        _listWrittenAgent.clear();
        // 에이전트마다 독립인 쓰기는 워커로 나눈다 — 본문은 군중(진행이 끝나 읽기만 한다)과 자기 에이전트의 트랜스폼을 읽고, 자기 에이전트 칸 ·
        // 자기 컨트롤러의 잠근 입력 칸(속도)과 `_listAgentWriteResult[index]` 에만 쓴다. 세터 · 군중 쓰기 · 링크 찾기와 쓰기 목록은 아래 반복이 등록 순서로 한다(결과는 직렬과 같다).
        const ComponentRegistry::View<NavMeshAgentComponent> viewAgent = _pManager->getComponentRegistry().getAll<NavMeshAgentComponent>();
        _listAgentWriteResult.resize( viewAgent.size() );
        EngineThreadAccess::parallelFor( span<NavAgentWriteResult>( _listAgentWriteResult ), ParallelSchedule::byCost(), [this, viewAgent]( uint32 index, NavAgentWriteResult& outResult )
        {
            NavMeshAgentComponent& agent = *viewAgent[index];
            outResult                    = NavAgentWriteResult{};
            if ( agent._pNavMeshState == nullptr )
                return;
            if ( agent._pNavMeshState->canWriteOnWorker( agent ) )
                outResult = agent._pNavMeshState->writeAgentResult( agent, _crowdDeltaTime );
            else
                outResult._bNeedsGameThread = true;
        } );
        for ( size_t agentIndex = 0; agentIndex < viewAgent.size(); ++agentIndex )
        {
            NavMeshAgentComponent& agent  = *viewAgent[agentIndex];
            NavAgentWriteResult&   result = _listAgentWriteResult[agentIndex];
            if ( result._bNeedsGameThread )
                result = agent._pNavMeshState->writeAgentResult( agent, _crowdDeltaTime );
            if ( result._bWritten == false )
                continue;
            agent._pNavMeshState->finishAgentResult( agent, result );
            if ( result._write.getValueMask() != SceneTransformPage::LocalValueBit::None )
                _listAgentTransformWrite.push_back( result._write );
            _listWrittenAgent.push_back( &agent );
        }
        // 부모 없는 에이전트의 자리 · 회전은 한 번에 적용하고 펼친다(물리 `ScenePhysicsSubsystem::applyPoseWrites` 와 같은 길) — 쓴 번호를 펼친 뒤 읽어 에이전트마다 월드를 따로 합성하지 않는다.
        if ( _listAgentTransformWrite.empty() == false )
            (void)_pManager->applyTransformBatch( _listAgentTransformWrite.data(), static_cast<uint32>( _listAgentTransformWrite.size() ) );
        if ( _listWrittenAgent.empty() == false && _pManager->hasDirtySceneTransforms() )
            _pManager->flushSceneTransforms();
        for ( NavMeshAgentComponent* pAgent : _listWrittenAgent )
        {
            pAgent->recordWrittenTransform();
        }
    }

    void SceneNavigationSubsystem::drawDebug( IPhysicsDebugRenderer& renderer, NavDebugDrawFlag flags ) const
    {
        NavDebugView::drawLines( renderer, flags, _pManager->getWorldOrigin(), _stateTable.getStates(), _pManager->getComponentRegistry() );
    }

    void SceneNavigationSubsystem::updateDebugView( bool bShown )
    {
        if ( _pManager == nullptr )
            return;
        _debugView.updateSolidView( *_pManager, bShown, _stateTable.getStates() );
    }

    void NavDebugView::drawLines( IPhysicsDebugRenderer& renderer, NavDebugDrawFlag flags, const WorldOrigin& origin, const vector<unique_ptr<NavMeshState>>& listState,
                                  const ComponentRegistry& registry )
    {
        SceneNavigationSubsystemInternal::AbsoluteLineRenderer absoluteRenderer{ renderer, origin };
        if ( EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Cluster ) )
            drawClusterGraph( renderer, origin, listState, registry );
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
        for ( const NavMeshObstacleComponent* pObstacle : registry.getAll<NavMeshObstacleComponent>() )
        {
            if ( pObstacle->_bCarved == SW_FALSE || pObstacle->tryMakeVolume( volume ) == false )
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

    void NavDebugView::drawClusterGraph( IPhysicsDebugRenderer& renderer, const WorldOrigin& origin, const vector<unique_ptr<NavMeshState>>& listState,
                                         const ComponentRegistry& registry )
    {
        // 클러스터는 작은 십자, 간선은 중심 사이 선이다. 색은 그 클러스터 타일의 스트리밍 단계(오름 초록 · 읽는 중 노랑 · 내려감 회색 · 실패 빨강).
        using Internal = SceneNavigationSubsystemInternal;
        const float3 lift{ 0.0f, Internal::kClusterLift, 0.0f };
        const float3 markX{ Internal::kClusterMarkSize, 0.0f, 0.0f };
        const float3 markZ{ 0.0f, 0.0f, Internal::kClusterMarkSize };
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
        for ( const NavMeshAgentComponent* pAgent : registry.getAll<NavMeshAgentComponent>() )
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

    void NavDebugView::updateSolidView( GameObjectManager& manager, bool bShown, const vector<unique_ptr<NavMeshState>>& listState )
    {
        using Internal             = SceneNavigationSubsystemInternal;
        const WorldOrigin& origin  = manager.getWorldOrigin();
        const bool         bWanted = bShown && listState.empty() == false;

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
                const bool bNotFollowingPath = pAgent->_crowdAgentID == NavCrowdAgentID{} || pAgent->_bHasDestination == SW_FALSE ||
                                               pAgent->_moveStatus != NavMoveStatus::Moving;
                if ( bNotFollowingPath )
                    continue;
                const float3 corner = origin.toAbsolute( pAgent->_nextCorner );
                Internal::appendRibbon( origin.toAbsolute( pAgent->_agentPosition ), corner, kPathColor, listPathVertex );
                Internal::appendRibbon( corner, origin.toAbsolute( pAgent->_destination ), kPathColor, listPathVertex );
            }
        }
        MeshComponent* pPath = Internal::syncViewMesh( manager, _pathObject, hashed_string( "NavMeshDebugPathView" ), listPathVertex.empty() == false );
        if ( pPath != nullptr )
            Internal::setViewMesh( *pPath, std::move( listPathVertex ) );
    }
} // namespace sw
