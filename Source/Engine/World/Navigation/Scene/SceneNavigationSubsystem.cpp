#include "pch.h"

#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/ByteRange.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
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
#include "Engine/World/Navigation/Scene/NavAgentCrowdSync.h"
#include "Engine/World/Navigation/Scene/NavGeometryCollector.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Navigation/Scene/NavStreamRoute.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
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
        /** @brief 리플레이 키의 내비게이션 상태 바이트입니다(에이전트 칸은 `NavAgentSimulationState`). */
        constexpr StateFormatDesc kSimulationStateFormat{ "SWNS" };

        /** @brief 리플레이 키의 내비게이션 몫입니다. 에이전트는 주인 id 차례입니다. */
        struct NavSimulationState
        {
            struct Agent
            {
                uint64                  _objectID{ 0 };
                NavAgentSimulationState _state;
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
            static constexpr float32 kSearchReachRadiusScale = 4.0f;

            /** @brief 경로 일입니다. 풀이는 절대 자리에서 한다 — 원점이 그 사이 옮겨져도 같은 길이다. */
            static NavPathJob makePathJob( const WorldOrigin& origin, const hashed_string& agentType, const float3& start, const float3& end )
            {
                NavPathJob job;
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

            /** @brief 지금 기하가 내비메시 경계 밖이면 경고합니다 — 경계는 마련할 때 정해져 그 밖의 기하는 내비메시에 들지 못한다(표면에 경계 상자를 주면 지금 기하와 무관하게 선다). */
            static void warnGeometryOutside( const NavMeshState& runtime, const NavMeshGeometry& geometry )
            {
                const AABB wanted   = NavGeometryCollector::computeBakeBounds( runtime._pSurface, geometry );
                const bool bInsideX = runtime._bounds._min._x <= wanted._min._x && wanted._max._x <= runtime._bounds._max._x;
                const bool bInsideZ = runtime._bounds._min._z <= wanted._min._z && wanted._max._z <= runtime._bounds._max._z;
                const bool bInside  = geometry.isEmpty() || ( bInsideX && bInsideZ );
                if ( bInside == false )
                {
                    SW_LOG_WARNING_ID( "SceneNavigationSubsystem.SceneGeometryOutsideNavmesh", "내비메시 '%#': 지금 기하(데이터 레이어 · 하위 레벨 · 셀)가 경계 밖이라 들지 않는다 - 표면에 경계 상자를 준다",
                                       runtime._agentType.c_str() );
                }
            }

            /** @brief 쿠킹 타일의 입력 해시와 지금 기하가 다른 타일을 재베이크 줄에 넣습니다. 쿠킹본에 없는 타일은 그때 입력이 비었다. */
            static void addTilesWithOtherInput( NavMeshState& runtime, const NavMeshAssetEntry& entry, const NavMeshGeometry& geometry )
            {
                const NavTileGrid& grid      = runtime._pNavMesh->getTileGrid();
                const uint64       emptyHash = NavMeshGeometry{}.computeRegionHash( AABB{} );
                for ( int32 tileZ = 0; tileZ < grid._tileCountZ; ++tileZ )
                {
                    for ( int32 tileX = 0; tileX < grid._tileCountX; ++tileX )
                    {
                        const NavTileData* pTile      = VectorUtil::findIf( entry._listTile, [tileX, tileZ]( const NavTileData& tile )
                        { return tile._tileX == tileX && tile._tileZ == tileZ; } );
                        const uint64       cookedHash = pTile != nullptr ? entry._listTileInputHash[static_cast<size_t>( pTile - entry._listTile.data() )] : emptyHash;
                        if ( geometry.computeRegionHash( runtime._pNavMesh->computeTileBakeRegion( tileX, tileZ ) ) != cookedHash )
                            runtime.addDirtyTile( int2{ tileX, tileZ } );
                    }
                }
            }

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
     * @details 게임 스레드만 씁니다(`createRuntime`). 디스크에 남기지 않아 굽는 코드가 바뀐 실행에 낡은 타일이 넘어가지 않습니다.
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

    SW_ENGINE_SUBSYSTEM_SLOT( NavMeshBakeCacheSubsystem );
    SW_ENGINE_SUBSYSTEM( NavMeshBakeCacheSubsystem, Shared, engine::kDefaultSubsystemFactory );

    // 군중 진행(⑤)은 `Navigation` 단계 끝에 워커로 가고 `FlushPostAnimation` 본문 앞에서 마친다(⑥) — 그 사이 `Animation` 단계와 겹친다.
    // 그 일이 만지는 씬 데이터는 내비게이션(군중 · 에이전트 이동 상태)뿐이다. 오브젝트 자리 · 컨트롤러 속도는 ⑥ 이 게임 스레드에서 쓴다.
    SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB( SceneNavigationSubsystem, Navigation, SceneFrameAccess::make( SceneDataTypeSet{ SceneDataType::Navigation, SceneDataType::Transform }, SceneDataTypeSet{}, SceneDataTypeSet{ SceneDataType::Structure } ), FlushPostAnimation, SceneFrameAccess::make( SceneDataTypeSet{ SceneDataType::Navigation }, SceneDataTypeSet{}, SceneDataTypeSet{} ) )

    SceneNavigationSubsystem::SceneNavigationSubsystem( GameObjectManager& manager )
        : _settings{}
        , _sourcePath{}
        , _pCookedAsset{}
        , _listRuntime{}
        , _listAgent{}
        , _listSurface{}
        , _listObstacle{}
        , _listLink{}
        , _listGeometrySource{ "SceneNavigationSubsystem.GeometrySource", SW_DELEGATE_METHOD( RegistrationList<INavGeometrySource>::ReleaseFunction, &SceneNavigationSubsystem::releaseGeometrySource, this ) }
        , _listFailedAgentType{}
        , _listAreaCostOverride{}
        , _tileRebaker{}
        , _debugView{}
        , _pathSolver{ *this }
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
        SceneNavigationSubsystem::onSceneCleared(); // 소멸자 안이라 이 형식의 것을 이름으로 부른다(파생의 재정의는 이미 사라졌다)
    }

    void SceneNavigationSubsystem::onSceneCleared()
    {
        // 워커가 군중 · 내비메시를 읽고 있다 — 놓기 전에 기다린다. 넘긴 군중 결과(⑥)와 경로 요청은 씬과 함께 버린다(옛 핸들은 `Unknown`).
        (void)_crowdJob.finish();
        (void)_pathQueue.clear(); // 내비메시를 놓는 것은 아래 줄이다 — 증표 없이 런타임을 통째로 지운다
        NavTileRebaker::waitForAllBakes( _listRuntime );
        _waitingMeshCount = 0; // 미룬 마련은 씬과 함께 사라진다 — 남기면 자동화 사진이 영영 기다린다
        for ( NavMeshAgentComponent* pAgent : _listAgent )
        {
            pAgent->_crowdAgentID   = NavCrowdAgentID{};
            pAgent->_crowdIndex     = kNotRegistered;
            pAgent->_bOnNavMesh     = SW_FALSE;
            pAgent->_bOnOffMeshLink = SW_FALSE;
            NavStreamRoute::clearAgentRoute( *pAgent );
        }
        for ( NavMeshObstacleComponent* pObstacle : _listObstacle )
        {
            pObstacle->_bCarved = SW_FALSE;
        }
        _listRuntime.clear();
        _tileRebaker.clear();
        _listAreaCostOverride.clear(); // 지역 프로필이 정한 비용은 그 씬의 것이다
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
        vector<NavMeshAgentComponent*> listAgent = _listAgent;
        VectorUtil::sort( listAgent, []( const NavMeshAgentComponent* pLhs, const NavMeshAgentComponent* pRhs )
        { return pLhs->getOwner().getObjectID() < pRhs->getOwner().getObjectID(); } );
        NavSimulationState state;
        state._listAgent.reserve( listAgent.size() );
        for ( const NavMeshAgentComponent* pAgent : listAgent )
        {
            const INavCrowd*           pCrowd = pAgent->_crowdIndex < _listRuntime.size() ? _listRuntime[pAgent->_crowdIndex]->_pCrowd.get() : nullptr;
            NavSimulationState::Agent& entry  = state._listAgent.emplace_back();
            entry._objectID                   = pAgent->getOwner().getObjectID();
            NavAgentCrowdSync::captureAgentState( *pAgent, pCrowd, entry._state );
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
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            if ( pRuntime->_pCrowd != nullptr )
                pRuntime->_pCrowd->restartPathSearches();
        }
    }

    bool SceneNavigationSubsystem::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        const unordered_map<uint64, uint64>&          mapObjectID = context._mapObjectID;
        unordered_map<uint64, NavMeshAgentComponent*> mapAgent;
        for ( NavMeshAgentComponent* pAgent : _listAgent )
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
            NavMeshAgentComponent*   _pAgent;
            NavAgentSimulationState* _pState;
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
            if ( NavAgentCrowdSync::applyAgentState( *matched._pAgent, std::move( *matched._pState ) ) )
                _bHasRestoreSlot = SW_TRUE;
        }
        restartCrowdPathSearches();
        _bFinishTileJobs = SW_TRUE;
        return true;
    }

    void SceneNavigationSubsystem::onWorldOriginShifted( const float3& delta )
    {
        for ( NavMeshAgentComponent* pAgent : _listAgent )
        {
            pAgent->applyWorldOffset( delta );
        }
        for ( NavMeshLinkComponent* pLink : _listLink )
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

    template <typename TComponent>
    bool SceneNavigationSubsystem::addIndexed( vector<TComponent*>& list, TComponent* pItem )
    {
        if ( pItem == nullptr || pItem->_navIndex != kNotRegistered )
            return false;
        pItem->_navIndex = static_cast<uint32>( list.size() );
        list.push_back( pItem );
        return true;
    }

    template <typename TComponent>
    bool SceneNavigationSubsystem::isIndexed( const vector<TComponent*>& list, const TComponent* pItem )
    {
        return pItem != nullptr && pItem->_navIndex < list.size() && list[pItem->_navIndex] == pItem;
    }

    Subscription SceneNavigationSubsystem::registerAgent( NavMeshAgentComponent* pAgent )
    {
        if ( addIndexed( _listAgent, pAgent ) == false )
            return {};
        if ( pAgent->_pendingCrowdSlot != NavCrowdAgentID{} )
            _bHasRestoreSlot = SW_TRUE; // 복원한 슬롯을 든 채 뺐다가 다시 건 에이전트
        return _agentSubscriptions.issue( pAgent );
    }

    void SceneNavigationSubsystem::unregisterAgent( NavMeshAgentComponent* pAgent )
    {
        if ( isIndexed( _listAgent, pAgent ) == false )
            return;
        releaseAgent( pAgent );
        VectorUtil::removeAtSwapTracked( _listAgent, *pAgent, &NavMeshAgentComponent::_navIndex, kNotRegistered );
    }

    void SceneNavigationSubsystem::releaseAgent( NavMeshAgentComponent* pAgent )
    {
        if ( pAgent == nullptr || pAgent->_crowdAgentID == NavCrowdAgentID{} )
            return;
        waitCrowdUpdates(); // 군중 진행(⑤)이 워커에서 도는 중이면 끝난 뒤에 뺀다
        if ( pAgent->_crowdIndex < _listRuntime.size() && _listRuntime[pAgent->_crowdIndex]->_pCrowd != nullptr )
            _listRuntime[pAgent->_crowdIndex]->_pCrowd->removeAgent( pAgent->_crowdAgentID );
        pAgent->_crowdAgentID   = NavCrowdAgentID{};
        pAgent->_crowdIndex     = kNotRegistered;
        pAgent->_bOnNavMesh     = SW_FALSE;
        pAgent->_bOnOffMeshLink = SW_FALSE;
        pAgent->_velocity       = float3{};
        NavStreamRoute::clearAgentRoute( *pAgent ); // 가상 이동 · 중간 목표가 남으면 다시 든 에이전트가 옛 대략 점을 따라 걷는다
    }

    Subscription SceneNavigationSubsystem::registerSurface( NavMeshSurfaceComponent* pSurface )
    {
        // 표면은 내비 메시 하나에 하나라 씬에 많아야 수십 개이고 해제(선형)는 언로드 때만 온다 — 색인 구조를 두지 않는다. 등록은 컴포넌트의 onRegister 에서 한 번만 온다.
        if ( pSurface == nullptr )
            return {};
        _listSurface.push_back( pSurface );
        // 표면이 없어 실패로 둔 종류는 나중에 온 표면(스트리밍 셀 · 스폰한 프리팹)이 맡으면 다시 마련한다(언리얼도 경계 볼륨이 들어오면 다시 짓는다).
        if ( _listFailedAgentType.empty() == false )
        {
            const hashed_string defaultName = getSettings().getDefaultAgentTypeName();
            (void)VectorUtil::removeIf( _listFailedAgentType, [pSurface, &defaultName]( const hashed_string& failed )
            { return pSurface->supportsAgentType( failed, defaultName ); } );
        }
        return _surfaceSubscriptions.issue( pSurface );
    }

    void SceneNavigationSubsystem::unregisterSurface( NavMeshSurfaceComponent* pSurface )
    {
        (void)VectorUtil::removeSingleSwap( _listSurface, pSurface ); // 등록한 적 없는 표면이면 지울 것이 없다
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            if ( pRuntime->_pSurface == pSurface )
                pRuntime->_pSurface = nullptr;
        }
    }

    Subscription SceneNavigationSubsystem::registerObstacle( NavMeshObstacleComponent* pObstacle )
    {
        if ( addIndexed( _listObstacle, pObstacle ) == false )
            return {};
        return _obstacleSubscriptions.issue( pObstacle );
    }

    void SceneNavigationSubsystem::unregisterObstacle( NavMeshObstacleComponent* pObstacle )
    {
        if ( isIndexed( _listObstacle, pObstacle ) == false )
            return;
        _tileRebaker.untrackObstacle( *pObstacle, _listRuntime ); // 다시 베이크 종류는 그 자리를 알리고, 캐시 종류는 캐시 장애물을 뺀다
        VectorUtil::removeAtSwapTracked( _listObstacle, *pObstacle, &NavMeshObstacleComponent::_navIndex, kNotRegistered );
        pObstacle->_bCarved = SW_FALSE;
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

    Subscription SceneNavigationSubsystem::registerLink( NavMeshLinkComponent* pLink )
    {
        if ( addIndexed( _listLink, pLink ) == false )
            return {};
        return _linkSubscriptions.issue( pLink );
    }

    void SceneNavigationSubsystem::unregisterLink( NavMeshLinkComponent* pLink )
    {
        if ( isIndexed( _listLink, pLink ) )
            VectorUtil::removeAtSwapTracked( _listLink, *pLink, &NavMeshLinkComponent::_navIndex, kNotRegistered );
    }

    const NavMeshLinkComponent* SceneNavigationSubsystem::findLink( uint32 linkID ) const
    {
        if ( linkID == 0 )
            return nullptr;
        return VectorUtil::findBy<&NavMeshLinkComponent::computeCurrentLinkID>( _listLink, linkID );
    }

    void SceneNavigationSubsystem::applyLinkStates( const NavMeshWriteAccess& /*access*/ )
    {
        for ( NavMeshLinkComponent* pLink : _listLink )
        {
            if ( pLink->_bEnabledDirty == SW_FALSE )
                continue;
            pLink->_bEnabledDirty = SW_FALSE;
            const uint32 linkID   = pLink->computeCurrentLinkID();
            for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
            {
                pRuntime->_pNavMesh->setOffMeshLinkEnabled( linkID, pLink->_bLinkEnabled );
            }
        }
    }

    void SceneNavigationSubsystem::invalidateArea( const AABB& bounds, bool bGeometryChanged )
    {
        _tileRebaker.invalidateArea( _pManager->getWorldOrigin().toAbsolute( bounds ), bGeometryChanged );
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
        if ( NavMeshState* pRuntime = findRuntime( pType->_name ) )
        {
            // 이미 넘긴 경로 요청은 넘길 때의 거름 사본으로 끝난다(`NavPathJob::_filter`). 군중은 진행 중이면 끝난 뒤에 바꾼다.
            applyAreaCostOverrides( pType->_name, pRuntime->_filter );
            waitCrowdUpdates();
            if ( pRuntime->_pCrowd != nullptr )
                pRuntime->_pCrowd->setQueryFilter( pRuntime->_filter );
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

    NavMeshState* SceneNavigationSubsystem::findRuntime( const hashed_string& agentType ) const
    {
        // 빈 이름은 기본 종류 — 표의 `_defaultAgentType`, 그것도 비면 첫 종류(`NavMeshSettings::findAgentType` 과 같은 규칙).
        const NavAgentTypeDef* pType  = _settings.findAgentType( agentType );
        const hashed_string&   wanted = pType != nullptr ? pType->_name : agentType;
        return VectorUtil::findBy<&NavMeshState::_agentType>( _listRuntime, wanted );
    }

    const NavMeshSurfaceComponent* SceneNavigationSubsystem::findSurface( const hashed_string& agentType ) const
    {
        const hashed_string defaultName = getSettings().getDefaultAgentTypeName();
        for ( const NavMeshSurfaceComponent* pSurface : _listSurface )
        {
            if ( pSurface->isActiveInHierarchy() && pSurface->supportsAgentType( agentType, defaultName ) )
                return pSurface;
        }
        return nullptr;
    }

    SceneNavigationSubsystem::CookedInstall SceneNavigationSubsystem::installCooked( NavMeshState& runtime, const NavAgentTypeDef& agentType, NavMeshGeometry& geometry )
    {
        // 스트리밍 씬은 셀이 반경 안에서만 오르므로 지금 모은 기하가 씬 전체가 아니다 — 전체 입력 해시 대신 타일마다 그 영역의 입력 해시를 타일을 올릴 때 견준다
        // (`updateTileStreaming`). 머리만 읽어 타일을 원점 둘레로 올리고 내린다(언리얼 World Partition 의 내비 데이터 청크).
        const bool                     bStreamTiles = _pManager != nullptr && _pManager->getSubsystem<SceneStreamingSubsystem>().isStreaming();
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
        // 여기 오는 종류는 표면이 맡는다(`createRuntime`) — 쿠커도 그 종류를 굽는다(`SceneNavigationCooker::cookScene`). 쿠킹본이 없으면 다시 쿠킹하라는 오류다.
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
            bOtherInput = pEntry->_inputHash != geometry.computeHash();
        }
        const bool bHasTileInputs = pEntry->_listTileInputHash.empty() == false && pEntry->_listTileInputHash.size() == pEntry->_listTile.size();
        const bool bTileByTile    = bHasTileInputs && AssetIO::getContentSource() == ContentSource::Cooked;
        if ( bOtherInput && bTileByTile == false )
            return reject( "does not match the scene or the settings" );
        const Stopwatch stopwatch;
        if ( bStreamTiles )
        {
            if ( runtime._pNavMesh->initialize( agentType, _settings, pEntry->_bounds ) == false )
                return reject( "could not be installed" );
            // 걸을 곳이 있는 타일만 자리를 둔다 — 빈 타일은 끼울 것이 없다. 타일은 다음 갱신부터 원점 둘레로 오른다.
            runtime._listStreamTile.clear();
            for ( size_t tileIndex = 0; tileIndex < pEntry->_listTile.size(); ++tileIndex )
            {
                const NavTileData&  tile      = pEntry->_listTile[tileIndex];
                const NavTileRange& range     = pEntry->_listTileRange.size() == pEntry->_listTile.size() ? pEntry->_listTileRange[tileIndex] : NavTileRange{ 0, tile._bytes.size() };
                const bool          bWalkable = pAsset->hasTileBytes() ? tile._bytes.empty() == false : range._size != 0;
                if ( bWalkable == false )
                    continue;
                NavStreamTile streamTile{};
                streamTile._tileX           = tile._tileX;
                streamTile._tileZ           = tile._tileZ;
                streamTile._range           = range;
                streamTile._pMemoryBytes    = pAsset->hasTileBytes() ? &tile._bytes : nullptr;
                streamTile._cookedInputHash = tileIndex < pEntry->_listTileInputHash.size() ? pEntry->_listTileInputHash[tileIndex] : 0; // 0 — 모른다(그 타일은 다시 굽는다)
                runtime._listStreamTile.push_back( std::move( streamTile ) );
            }
            // (Z, X) 순 — 타일 자리 찾기(`NavMeshState::findStreamTile`)가 이분 찾기다. 장애물 캐시의 묶음 순서는 쿠킹본이 약속하지 않는다.
            VectorUtil::sort( runtime._listStreamTile, []( const NavStreamTile& lhs, const NavStreamTile& rhs )
            {
                return lhs._tileZ != rhs._tileZ ? lhs._tileZ < rhs._tileZ : lhs._tileX < rhs._tileX;
            } );
            runtime._clusterGraph         = pEntry->_clusterGraph;
            runtime._pStreamAsset         = std::move( pAsset );
            runtime._streamPath           = cookedPath;
            runtime._bounds               = pEntry->_bounds;
            runtime._bFromCooked          = SW_TRUE;
            runtime._bakeStats            = NavMeshBakeStats{};
            runtime._bakeStats._tileCount = static_cast<uint32>( runtime._pNavMesh->getTileGrid().getTileCount() );
            return CookedInstall::Installed;
        }
        if ( runtime._pNavMesh->initialize( agentType, _settings, pEntry->_bounds ) == false ||
             NavMeshAsset::installTiles( *runtime._pNavMesh, pEntry->_listTile ) == false )
            return reject( "could not be installed" );
        runtime._bounds                     = pEntry->_bounds;
        runtime._bFromCooked                = SW_TRUE;
        runtime._bakeStats                  = NavMeshBakeStats{};
        runtime._bakeStats._milliseconds    = static_cast<float64>( stopwatch.getElapsed().toMicroseconds() ) / constant::time::kMicrosecondsPerMillisecond;
        runtime._bakeStats._tileCount       = static_cast<uint32>( runtime._pNavMesh->getTileGrid().getTileCount() );
        runtime._bakeStats._filledTileCount = runtime._pNavMesh->getLoadedTileCount();
        runtime._bakeStats._polygonCount    = runtime._pNavMesh->getPolygonCount();
        if ( bOtherInput )
        {
            geometry.rebuildSpatialIndex( NavMeshGeometry::computeIndexCellSize( runtime._pNavMesh->getTileGrid()._tileWorldSize ) );
            SceneNavigationSubsystemInternal::addTilesWithOtherInput( runtime, *pEntry, geometry );
            SceneNavigationSubsystemInternal::warnGeometryOutside( runtime, geometry );
            SW_LOG_INFO_ID( "SceneNavigationSubsystem.CookedNavmeshTilesRebaked", "내비메시 '%#': 씬 입력이 쿠킹 때와 달라 타일 %# 개를 다시 굽는다", agentType._name.c_str(),
                            static_cast<uint32>( runtime._listDirtyTile.size() ) );
        }
        return CookedInstall::Installed;
    }

    NavMeshState* SceneNavigationSubsystem::createRuntime( const hashed_string& agentType, NavPendingMeshPolicy arrival )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 틱 밖(에디터 굽기 · 경로 질의의 `ensureNavMesh`)에서도 부른다 — 내비메시는 이 서비스의 몫이다
        SW_PROFILE_SCOPE( "GT.Navigation.createNavMesh" );
        const NavAgentTypeDef* pType = resolveAgentType( agentType );
        if ( pType == nullptr || _pManager == nullptr )
            return nullptr;
        NavMeshState* pExisting = findRuntime( pType->_name );
        if ( pExisting != nullptr )
            return pExisting;
        // 마련하다 실패한 종류는 다시 해 보지 않는다 — 갱신마다 기하를 모으고 오류를 남기게 된다.
        if ( VectorUtil::contains( _listFailedAgentType, pType->_name ) )
            return nullptr;

        // 소스 · 쿠킹 실행 모두 표면이 맡는 종류만 내비메시가 있다(언리얼 NavMeshBoundsVolume) — 쿠커가 표면 종류만 구우므로 두 실행이 같은 내비를 본다.
        const NavMeshSurfaceComponent* pSurface = findSurface( pType->_name );
        if ( pSurface == nullptr )
        {
            SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshNoSurface", "Agent type '%#' has no NavMeshSurfaceComponent in this scene - it has no navmesh", pType->_name.c_str() );
            _listFailedAgentType.push_back( pType->_name ); // 표면이 들어오면 `registerSurface` 가 지운다
            return nullptr;
        }

        unique_ptr<NavMeshState> pRuntime = make_unique<NavMeshState>();
        pRuntime->_agentType              = pType->_name;
        pRuntime->_pSurface               = pSurface;
        pRuntime->_filter                 = _settings.makeDefaultFilter();
        applyAreaCostOverrides( pType->_name, pRuntime->_filter );
        const float32 reach     = MathUtil::max( 1.0f, pType->_radius * SceneNavigationSubsystemInternal::kSearchReachRadiusScale );
        pRuntime->_searchExtent = float3{ reach, MathUtil::max( 1.0f, pType->_height ), reach };

        shared_ptr<NavMeshGeometry> pGeometry        = make_shared<NavMeshGeometry>();
        const uint32                pendingMeshCount = NavGeometryCollector::collectGeometry( SceneIterationKey{}, *_pManager, pRuntime->_pSurface, _settings, _listGeometrySource.getItems(), arrival, *pGeometry );
        // 메시를 아직 읽는 중이다 — 덜 모인 기하로 굽지 않는다(쿠킹본의 입력 해시도 맞지 않는다). 실패가 아니라 다음 갱신이 다시 마련한다.
        if ( pendingMeshCount > 0 )
        {
            _waitingMeshCount += pendingMeshCount;
            return nullptr;
        }
        // 장애물은 종류의 방식(`_obstacleMode`)대로 — 다시 베이크는 덧칠 부피로 타일에 베이크하고, 캐시는 베이크하지 않고 끼운 뒤 캐시 장애물로 넣는다.
        const bool                          bObstacleCache = pType->_obstacleMode == NavObstacleMode::TileCache;
        shared_ptr<vector<NavConvexVolume>> pVolume        = make_shared<vector<NavConvexVolume>>();
        if ( bObstacleCache == false )
            NavTileRebaker::collectObstacleVolumes( _listObstacle, *pVolume );
        pRuntime->_pNavMesh = NavMeshBackend::createNavMesh();

        const CookedInstall cooked = _bIgnoreCooked == false ? installCooked( *pRuntime, *pType, *pGeometry ) : CookedInstall::Bake;
        if ( cooked == CookedInstall::Refused )
        {
            _listFailedAgentType.push_back( pType->_name );
            return nullptr;
        }
        if ( cooked == CookedInstall::Installed )
        {
            // 쿠킹본에는 장애물이 없다 — 장애물 자리의 타일만 다시 베이크한다.
            pGeometry->rebuildSpatialIndex( NavMeshGeometry::computeIndexCellSize( pRuntime->_pNavMesh->getTileGrid()._tileWorldSize ) );
            vector<int2> listTile;
            for ( const NavConvexVolume& volume : *pVolume )
            {
                pRuntime->addDirtyTilesOverlapping( volume.computeBounds(), listTile );
            }
            SW_LOG_INFO_ID( "SceneNavigationSubsystem.NavmeshLoadedCookedFile", "Navmesh '%#' loaded from the cooked file: %# tiles, %# polygons, %# ms", pType->_name.c_str(), pRuntime->_bakeStats._filledTileCount,
                            pRuntime->_bakeStats._polygonCount, pRuntime->_bakeStats._milliseconds );
        }
        else
        {
            if ( pGeometry->isEmpty() )
                SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshNoGeometryBake", "Navmesh '%#' has no geometry to bake (no visible static meshes or static bodies)", pType->_name.c_str() );
            const AABB bounds = NavGeometryCollector::computeBakeBounds( pRuntime->_pSurface, *pGeometry );
            if ( pRuntime->_pNavMesh->initialize( *pType, _settings, bounds ) == false )
            {
                _listFailedAgentType.push_back( pType->_name );
                return nullptr;
            }
            pRuntime->_bounds = bounds;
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
                inputHash = SceneNavigationSubsystemInternal::computeBakeInputHash( *pType, *pGeometry, bounds, *pVolume );
                if ( _bIgnoreCooked == false )
                    pListKeptTile = pBakeCache->find( bakeKey, inputHash );
            }
            const Stopwatch stopwatch;
            if ( pListKeptTile != nullptr && NavMeshAsset::installTiles( *pRuntime->_pNavMesh, *pListKeptTile ) )
            {
                pGeometry->rebuildSpatialIndex( NavMeshGeometry::computeIndexCellSize( pRuntime->_pNavMesh->getTileGrid()._tileWorldSize ) );
                NavMeshBakeStats& stats = pRuntime->_bakeStats;
                stats._milliseconds     = static_cast<float64>( stopwatch.getElapsed().toMicroseconds() ) / constant::time::kMicrosecondsPerMillisecond;
                stats._tileCount        = static_cast<uint32>( pRuntime->_pNavMesh->getTileGrid().getTileCount() );
                stats._filledTileCount  = pRuntime->_pNavMesh->getLoadedTileCount();
                stats._polygonCount     = pRuntime->_pNavMesh->getPolygonCount();
                SW_LOG_INFO_ID( "SceneNavigationSubsystem.NavmeshReusedBakedTiles", "내비메시 '%#' 는 앞서 구운 타일을 끼웠습니다: 타일 %#, 다각형 %#, %# ms", pType->_name.c_str(), stats._filledTileCount,
                                stats._polygonCount, stats._milliseconds );
            }
            else
            {
                // 못 구운 타일은 그 자리만 비운다 — 다시 굽기(`NavTileRebaker::applyFinishedBakes`)와 같은 정책이고 언리얼 · Recast 도 타일 하나의 실패로 내비메시를 버리지 않는다.
                // 몇 타일이 졌는지는 `bakeAllTiles` 가 남기고 통계(`_failedTileCount`)에 든다. 쿠킹은 구멍 난 내비를 쓰지 않는다(`tryMakeCookedEntry`). 진 타일이 있으면 남기지 않아 다음에 다시 굽는다.
                vector<NavTileData> listBakedTile;
                const bool          bAllBaked = NavMeshAsset::bakeAllTiles( *pRuntime->_pNavMesh, *pGeometry, pVolume.get(), &pRuntime->_bakeStats, pBakeCache != nullptr ? &listBakedTile : nullptr );
                if ( bAllBaked && pBakeCache != nullptr )
                    pBakeCache->store( bakeKey, inputHash, std::move( listBakedTile ) );
                // 빈 타일(삼각형 · 걸을 곳이 없어 바이트가 빈 것)은 실패가 아니다. 전체 수만 적으면 빈 타일이 진 타일로 읽힌다.
                const NavMeshBakeStats& stats      = pRuntime->_bakeStats;
                const uint32            emptyCount = stats._tileCount - stats._filledTileCount - stats._failedTileCount;
                SW_LOG_INFO_ID( "SceneNavigationSubsystem.NavmeshBakedTilesPolygons", "Navmesh '%#' baked: %# tiles (%# with polygons, %# empty, %# failed), %# polygons, %# triangles in, %# ms", pType->_name.c_str(),
                                stats._tileCount, stats._filledTileCount, emptyCount, stats._failedTileCount, stats._polygonCount, pGeometry->getTriangleCount(), stats._milliseconds );
            }
        }
        // 캐시 종류 — 지금 뚫고 있는 장애물을 캐시에 넣는다(쿠킹본 · 런타임 베이크 모두 장애물 없는 층이다). 다음 갱신이 닿은 타일을 층에서 짓는다.
        if ( bObstacleCache )
            NavTileRebaker::addCarvedObstaclesToCache( *pRuntime, _listObstacle );
        // 막힌 링크(닫힌 문)는 새 내비메시에도 막는다.
        for ( const NavMeshLinkComponent* pLink : _listLink )
        {
            if ( pLink->_bLinkEnabled == false )
                pRuntime->_pNavMesh->setOffMeshLinkEnabled( pLink->computeCurrentLinkID(), false );
        }
        pRuntime->_pGeometry = std::move( pGeometry );
        pRuntime->_pVolume   = std::move( pVolume );
        pRuntime->_pCrowd    = pRuntime->_pNavMesh->createCrowd( pType->_maxCrowdAgentCount, MathUtil::max( 1.0f, pType->_radius * 2.0f ) );
        if ( pRuntime->_pCrowd != nullptr )
            pRuntime->_pCrowd->setQueryFilter( pRuntime->_filter );
        _listRuntime.push_back( std::move( pRuntime ) );
        return _listRuntime.back().get();
    }

    NavMeshState* SceneNavigationSubsystem::getOrCreateRuntime( const hashed_string& agentType, NavPendingMeshPolicy arrival )
    {
        NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr ? pRuntime : createRuntime( agentType, arrival );
    }

    const INavMesh* SceneNavigationSubsystem::ensureNavMesh( const hashed_string& agentType )
    {
        // 도구 · 테스트 · 쿠킹이 "지금" 마련하는 길이다 — 결과를 그 자리에서 쓰므로 메시를 그 자리에서 읽는다(갱신은 `Defer` 로 기다리지 않는다).
        NavMeshState* pRuntime = getOrCreateRuntime( agentType, NavPendingMeshPolicy::Wait );
        return pRuntime != nullptr ? pRuntime->_pNavMesh.get() : nullptr;
    }

    void SceneNavigationSubsystem::collectSurfaceAgentTypes( vector<hashed_string>& outListAgentType ) const
    {
        outListAgentType.clear();
        for ( const NavMeshSurfaceComponent* pSurface : _listSurface )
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
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            outListAgentType.push_back( pRuntime->_agentType );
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
        return static_cast<uint32>( _listRuntime.size() );
    }

    bool SceneNavigationSubsystem::tryMakeCookedEntry( const hashed_string& agentType, NavMeshAssetEntry& outEntry )
    {
        outEntry                            = NavMeshAssetEntry{};
        const INavMesh* pNavMesh            = ensureNavMesh( agentType );
        NavMeshState*   pRuntime            = findRuntime( agentType );
        const bool      bRuntimeUnavailable = pNavMesh == nullptr || pRuntime == nullptr || pRuntime->_pGeometry == nullptr;
        if ( bRuntimeUnavailable )
            return false;
        // 런타임은 못 구운 타일을 비운 채 쓰지만 쿠킹본은 배포본이 그대로 읽는다 — 구멍 난 쿠킹본을 쓰지 않는다(타일 수는 `bakeAllTiles` 가 남겼다).
        if ( pRuntime->_bakeStats._failedTileCount > 0 )
            return false;
        outEntry._agentType    = pRuntime->_agentType;
        outEntry._settingsHash = NavMeshSettings::computeAgentTypeHash( pNavMesh->getAgentType() );
        outEntry._inputHash    = pRuntime->_pGeometry->computeHash();
        outEntry._bounds       = pRuntime->_bounds;
        pNavMesh->collectTiles( outEntry._listTile );
        // 타일마다 그 베이크 영역의 입력 해시 — 스트리밍 씬이 타일을 올릴 때 런타임 기하와 견주어 다른 타일만 다시 굽는다.
        outEntry._listTileInputHash.reserve( outEntry._listTile.size() );
        for ( const NavTileData& tile : outEntry._listTile )
        {
            outEntry._listTileInputHash.push_back( pRuntime->_pGeometry->computeRegionHash( pNavMesh->computeTileBakeRegion( tile._tileX, tile._tileZ ) ) );
        }
        // 모든 타일이 끼워진 지금의 대략 그래프 — 스트리밍 씬이 오르지 않은 구역을 지나는 먼 경로를 이것으로 정한다(`NavStreamRoute`).
        return pNavMesh->collectClusterGraph( outEntry._clusterGraph );
    }

    const INavMesh* SceneNavigationSubsystem::findNavMesh( const hashed_string& agentType ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr ? pRuntime->_pNavMesh.get() : nullptr;
    }

    INavCrowd* SceneNavigationSubsystem::findCrowd( const hashed_string& agentType ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr ? pRuntime->_pCrowd.get() : nullptr;
    }

    bool SceneNavigationSubsystem::isLoadedFromCooked( const hashed_string& agentType ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr && pRuntime->_bFromCooked;
    }

    NavPathStatus SceneNavigationSubsystem::findPath( const hashed_string& agentType, const float3& start, const float3& end, NavPath& outPath ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
        {
            outPath = NavPath{};
            return NavPathStatus::Failed;
        }
        return findPath( agentType, start, end, pRuntime->_filter, outPath );
    }

    NavPathStatus SceneNavigationSubsystem::findPath( const hashed_string& agentType, const float3& start, const float3& end, const NavQueryFilter& filter,
                                                      NavPath& outPath ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
        {
            outPath = NavPath{};
            return NavPathStatus::Failed;
        }
        const WorldOrigin&  origin = _pManager->getWorldOrigin();
        const NavPathStatus status = pRuntime->_pNavMesh->findPath( origin.toAbsolute( start ), origin.toAbsolute( end ), pRuntime->_searchExtent, filter, outPath );
        makePathLocal( outPath );
        return status;
    }

    NavPathStatus SceneNavigationSubsystem::findStreamingPath( const hashed_string& agentType, const float3& start, const float3& end, NavPath& outPath ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
        {
            outPath = NavPath{};
            return NavPathStatus::Failed;
        }
        const WorldOrigin&  origin = _pManager->getWorldOrigin();
        const NavPathStatus status = NavStreamRoute::findPath( *pRuntime, origin.toAbsolute( start ), origin.toAbsolute( end ), pRuntime->_searchExtent, pRuntime->_filter, outPath );
        makePathLocal( outPath );
        return status;
    }

    void SceneNavigationSubsystem::collectStreamStats( vector<NavStreamStats>& outListStats ) const
    {
        outListStats.clear();
        for ( size_t runtimeIndex = 0; runtimeIndex < _listRuntime.size(); ++runtimeIndex )
        {
            const NavMeshState& runtime = *_listRuntime[runtimeIndex];
            NavStreamStats      stats{};
            stats._agentType        = runtime._agentType;
            stats._clusterCount     = static_cast<uint32>( runtime._clusterGraph.getClusterList().size() );
            stats._clusterEdgeCount = static_cast<uint32>( runtime._clusterGraph.getEdges().size() );
            stats._streamTileCount  = static_cast<uint32>( runtime._listStreamTile.size() );
            stats._replanCount      = runtime._routeReplanCount;
            for ( const NavStreamTile& tile : runtime._listStreamTile )
            {
                stats._loadedTileCount += tile._state == AsyncLoadState::Ready ? 1u : 0u;
                stats._loadingTileCount += tile._state == AsyncLoadState::Pending ? 1u : 0u;
                stats._failedTileCount += tile._state == AsyncLoadState::Failed ? 1u : 0u;
            }
            for ( const NavMeshAgentComponent* pAgent : _listAgent )
            {
                if ( pAgent->_crowdIndex != runtimeIndex )
                    continue;
                stats._coarseRouteAgentCount += pAgent->isFollowingCoarseRoute() ? 1u : 0u;
                stats._virtualAgentCount += pAgent->isInVirtualMove() ? 1u : 0u;
            }
            outListStats.push_back( stats );
        }
    }

    NavPathHandle SceneNavigationSubsystem::requestPath( const hashed_string& agentType, const float3& start, const float3& end )
    {
        return _pathQueue.request( SceneNavigationSubsystemInternal::makePathJob( _pManager->getWorldOrigin(), agentType, start, end ) );
    }

    NavPathHandle SceneNavigationSubsystem::requestPath( const hashed_string& agentType, const float3& start, const float3& end, const NavQueryFilter& filter )
    {
        NavPathJob job     = SceneNavigationSubsystemInternal::makePathJob( _pManager->getWorldOrigin(), agentType, start, end );
        job._filter        = filter;
        job._bCustomFilter = true;
        return _pathQueue.request( std::move( job ) );
    }

    AsyncLoadState SceneNavigationSubsystem::takePathResult( NavPathHandle& inoutTicket, NavPath& outPath )
    {
        NavPathJob           job;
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
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
            return false;
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        if ( pRuntime->_pNavMesh->tryGetNearestPoint( origin.toAbsolute( position ), pRuntime->_searchExtent, pRuntime->_filter, outLocation ) == false )
            return false;
        outLocation._position = origin.toLocal( outLocation._position );
        return true;
    }

    bool SceneNavigationSubsystem::raycast( const hashed_string& agentType, const float3& start, const float3& end, NavRaycastHit& outHit ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
            return false;
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        if ( pRuntime->_pNavMesh->raycast( origin.toAbsolute( start ), origin.toAbsolute( end ), pRuntime->_searchExtent, pRuntime->_filter, outHit ) == false )
            return false;
        outHit._position = origin.toLocal( outHit._position );
        return true;
    }

    uint32 SceneNavigationSubsystem::getPendingTileCount() const
    {
        uint32 count = 0;
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            count += static_cast<uint32>( pRuntime->_listDirtyTile.size() + pRuntime->_listJob.size() );
        }
        return count + _tileRebaker.getPendingAreaCount();
    }

    void SceneNavigationSubsystem::update( GameSeconds deltaTime )
    {
        const bool bAnything = _listAgent.empty() == false || _listObstacle.empty() == false || _listSurface.empty() == false || _listRuntime.empty() == false ||
                               _listLink.empty() == false;
        _waitingMeshCount    = 0; // 이번 갱신에 미룬 마련만 센다(사라진 표면 · 에이전트의 옛 기다림이 남지 않게)
        SW_PROFILE_SCOPE( "GT.Navigation.tick" );
        // ⓪ 지난 프레임에 넘긴 경로 질의를 수확한다 — 내비메시가 없어도 돈다(요청자는 `Failed` 결과를 받아야 기다림이 끝난다).
        const NavMeshWriteAccess access = completeNavMeshReads();
        if ( bAnything == false || _pManager == nullptr )
        {
            launchPathRequests();
            return;
        }
        // 이미 마련한 내비메시의 입력을 오르내린 것(데이터 레이어 묶음 · 하위 레벨 · 셀)에 맞춘다. 아래에서 새로 마련하는 것은 지금 기하로 서므로 그 앞에 둔다.
        refreshSceneContentGeometry();
        // 플레이 중이면 표면이 맡은 종류를 마련한다(처음 쓸 때 — 쿠킹본이 맞으면 읽고 아니면 베이크한다).
        if ( _pManager->hasBegunPlay() )
        {
            // 있게만 한다 — 모르는 종류 · 기하 없음은 createRuntime 이 이미 남긴다. 메시를 읽는 중이면 다음 갱신이 다시 마련한다(게임 스레드가 디스크를 기다리지 않는다).
            collectSurfaceAgentTypes( _listSurfaceAgentTypeScratch );
            for ( const hashed_string& agentType : _listSurfaceAgentTypeScratch )
            {
                (void)getOrCreateRuntime( agentType, NavPendingMeshPolicy::Defer );
            }
        }
        // 순서에 뜻이 있다 — 끝난 타일 끼우기는 읽는 워커가 없는 이 자리(⓪ 의 증표)에서만, 새 일(베이크 · 경로 질의 · 군중)은 끼운 뒤에 넘긴다.
        _tileRebaker.updateObstacles( _listRuntime, _listObstacle, getSettings()._obstacleMoveThreshold );
        processDirtyAreas( NavPendingMeshPolicy::Defer );
        updateTileStreaming( access );
        if ( _bFinishTileJobs == SW_TRUE )
        {
            // 키를 뜨거나 입힌 뒤에는 재베이크 줄과 장애물 캐시 줄을 그 자리에서 비운다(`_bFinishTileJobs`). 메시를 읽느라 마련이 밀렸거나 영역이 남았으면 표시를 두고 다음 갱신이 다시 비운다.
            finishTileJobs( access, NavPendingMeshPolicy::Defer );
            _bFinishTileJobs = _waitingMeshCount > 0 || _tileRebaker.getPendingAreaCount() > 0 ? SW_TRUE : SW_FALSE;
        }
        else
        {
            _tileRebaker.applyFinishedBakes( _listRuntime, access );
            NavTileRebaker::updateObstacleCaches( _listRuntime, deltaTime.count(), access ); // 캐시 종류는 장애물 요청을 층에서 바로 짓는다(끼우기와 같은 자리)
        }
        applyLinkStates( access );
        NavTileRebaker::launchTileBakes( _listRuntime, _settings._maxConcurrentTileBakeCount );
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

    void SceneNavigationSubsystem::processDirtyAreas( NavPendingMeshPolicy arrival )
    {
        _tileRebaker.processDirtyAreas( _listRuntime, _listObstacle, *_pManager, _settings, _listGeometrySource.getItems(), arrival );
    }

    void SceneNavigationSubsystem::refreshSceneContentGeometry()
    {
        // 셋 다 줄지 않는 번호라 합이 같으면 셋 다 그대로다.
        const uint64 contentSerial = _pManager->getSubsystem<SceneDataLayerSubsystem>().getGroupSerial() + _pManager->getSubsystem<SceneSubLevelSubsystem>().getContentSerial() +
                                     _pManager->getSubsystem<SceneStreamingSubsystem>().getChangeSerial();
        if ( contentSerial == _contentSerial )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.contentGeometry" );
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            NavMeshState& runtime = *pRuntime;
            if ( runtime._listStreamTile.empty() == false || runtime._pGeometry == nullptr )
                continue; // 스트리밍 타일은 `updateTileStreaming` 이 맞춘다
            shared_ptr<NavMeshGeometry> pGeometry        = make_shared<NavMeshGeometry>();
            const uint32                pendingMeshCount = NavGeometryCollector::collectGeometry( SceneIterationKey{}, *_pManager, runtime._pSurface, _settings, _listGeometrySource.getItems(),
                                                                                                  NavPendingMeshPolicy::Defer, *pGeometry );
            if ( pendingMeshCount > 0 )
            {
                _waitingMeshCount += pendingMeshCount; // 오른 것의 메시를 아직 읽는 중이다 — 덜 모인 기하로 견주지 않는다. 번호를 따라가지 않아 다음 갱신이 다시 모은다
                return;
            }
            SceneNavigationSubsystemInternal::warnGeometryOutside( runtime, *pGeometry );
            const NavTileGrid& grid = runtime._pNavMesh->getTileGrid();
            pGeometry->rebuildSpatialIndex( NavMeshGeometry::computeIndexCellSize( grid._tileWorldSize ) );
            for ( int32 tileZ = 0; tileZ < grid._tileCountZ; ++tileZ )
            {
                for ( int32 tileX = 0; tileX < grid._tileCountX; ++tileX )
                {
                    // 입력이 그대로인 타일은 굽지 않는다(스트리밍 타일의 `_geometryHash` 견주기와 같은 판정).
                    const AABB region = runtime._pNavMesh->computeTileBakeRegion( tileX, tileZ );
                    if ( runtime._pGeometry->computeRegionHash( region ) != pGeometry->computeRegionHash( region ) )
                        runtime.addDirtyTile( int2{ tileX, tileZ } );
                }
            }
            runtime._pGeometry = std::move( pGeometry ); // 다시 베이크는 이 지금 기하를 읽는다(옛 일은 옛 사본을 끝까지 읽는다)
        }
        _contentSerial = contentSerial;
    }

    void SceneNavigationSubsystem::updateTileStreaming( const NavMeshWriteAccess& /*access*/ )
    {
        if ( _pManager == nullptr )
            return;
        const SceneStreamingSubsystem& streaming = _pManager->getSubsystem<SceneStreamingSubsystem>();
        if ( streaming.isStreaming() == false )
            return;
        const span<const StreamingSource> listSource       = streaming.getActiveSources();
        const float32                     unloadMargin     = streaming.getUnloadMargin();
        const bool                        bFinishEachFrame = DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();

        // 셀이 오르내렸으면 그 구역의 입력이 바뀌었다 — 기하를 다시 모으고 닿은 타일의 입력 해시를 다시 잰다(언리얼 내비 타일 무효화).
        vector<StreamingCellBounds> listChangedBounds;
        const uint64                changeSerial   = streaming.getChangeSerial();
        const uint64                subLevelSerial = _pManager->getSubsystem<SceneSubLevelSubsystem>().getContentSerial();
        if ( changeSerial != _streamingChangeSerial )
            streaming.collectBoundsChangedSince( _streamingChangeSerial, listChangedBounds );
        if ( subLevelSerial != _streamingSubLevelSerial ) // 하위 레벨 멤버는 셀에 들지 않아 경계를 모른다 — 모든 타일의 입력 해시를 다시 잰다
            listChangedBounds.push_back( StreamingCellBounds{ -MathUtil::kMaxFloat, -MathUtil::kMaxFloat, MathUtil::kMaxFloat, MathUtil::kMaxFloat } );
        bool       bChangeConsumed     = true;
        const auto overlapsChangedCell = [&listChangedBounds]( const AABB& region )
        {
            for ( const StreamingCellBounds& bounds : listChangedBounds )
            {
                const bool bOverlapsX = bounds._minX <= region._max._x && bounds._maxX >= region._min._x;
                const bool bOverlapsZ = bounds._minZ <= region._max._z && bounds._maxZ >= region._min._z;
                if ( bOverlapsX && bOverlapsZ )
                    return true;
            }
            return false;
        };

        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            NavMeshState& runtime = *pRuntime;
            if ( runtime._listStreamTile.empty() )
                continue;
            const NavTileGrid& grid = runtime._pNavMesh->getTileGrid();

            bool bGeometryRefreshed = false;
            if ( listChangedBounds.empty() == false )
            {
                shared_ptr<NavMeshGeometry> pGeometry        = make_shared<NavMeshGeometry>();
                const uint32                pendingMeshCount = NavGeometryCollector::collectGeometry( SceneIterationKey{}, *_pManager, runtime._pSurface, _settings, _listGeometrySource.getItems(),
                                                                                                      NavPendingMeshPolicy::Defer, *pGeometry );
                if ( pendingMeshCount > 0 )
                {
                    bChangeConsumed = false; // 오른 셀의 메시를 아직 읽는 중이다 — 덜 모인 기하로 재지 않고 다음 갱신에 다시 모은다
                }
                else
                {
                    pGeometry->rebuildSpatialIndex( NavMeshGeometry::computeIndexCellSize( grid._tileWorldSize ) );
                    runtime._pGeometry = std::move( pGeometry ); // 다시 베이크는 이 지금 기하를 읽는다(옛 일은 옛 사본을 끝까지 읽는다)
                    bGeometryRefreshed = true;
                }
            }

            // 쿠킹본 타일을 구간으로 읽기 시작한다 — 메모리 쿠킹본이면 그 자리에서 결과를 채운다. IO 우선순위는 그 자리 셀의 우선순위다(셀 읽기와 같은 값).
            const auto startCookedRead = [&runtime]( NavStreamTile& tile, Priority priority ) -> bool
            {
                if ( tile._pMemoryBytes != nullptr )
                {
                    tile._pRead                   = make_shared<NavStreamTile::Read>();
                    tile._pRead->getValueToFill() = *tile._pMemoryBytes;
                    tile._pRead->publish( AsyncLoadState::Ready );
                    return true;
                }
                const shared_ptr<NavStreamTile::Read> pRead = make_shared<NavStreamTile::Read>();
                tile._readHandle                            = AssetIO::readBinaryAssetAsync( AssetID{ runtime._streamPath }, ByteRange{ tile._range._offset, tile._range._size }, priority,
                                                                                             SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [pRead]( bool bSuccess, vector<uint8>& bytes )
                {
                    if ( bSuccess )
                        pRead->getValueToFill().swap( bytes );
                    pRead->publish( bSuccess ? AsyncLoadState::Ready : AsyncLoadState::Failed );
                } ) );
                if ( tile._readHandle.isValid() == false )
                {
                    SW_LOG_ERROR_ID( "SceneNavigationSubsystem.NavTileReadNotStarted", "Navmesh '%#' could not start reading tile (%#, %#) from '%#' - it stays out", runtime._agentType.c_str(), tile._tileX,
                                     tile._tileZ, runtime._streamPath.c_str() );
                    return false;
                }
                tile._pRead = pRead;
                return true;
            };
            // 타일의 입력이 쿠킹 때와 같으면 쿠킹본 타일을 읽고, 다르면 그 타일만 지금 기하로 다시 굽는다(이웃 타일은 쿠킹본 그대로).
            const WorldOrigin& worldOrigin      = _pManager->getWorldOrigin();
            const auto         resolveTileInput = [&runtime, &startCookedRead, &streaming, &worldOrigin]( NavStreamTile& tile, const AABB& region )
            {
                const Priority priority = streaming.computePriorityAt( worldOrigin.toLocal( region.getCenter() ) ); // 타일은 절대, 묻는 자리는 로컬이다
                tile._geometryHash      = runtime._pGeometry != nullptr ? runtime._pGeometry->computeRegionHash( region ) : 0;
                if ( tile._cookedInputHash != 0 && tile._geometryHash == tile._cookedInputHash )
                {
                    tile._state = startCookedRead( tile, priority ) ? AsyncLoadState::Pending : AsyncLoadState::Failed;
                    return;
                }
                tile._state = AsyncLoadState::Ready; // 자리는 끼운 것으로 친다 — 다시 베이크 결과를 받는다
                runtime.addDirtyTile( int2{ tile._tileX, tile._tileZ } );
            };

            for ( NavStreamTile& tile : runtime._listStreamTile )
            {
                // 타일의 XZ 사각형과 원점 사이 거리를 원점마다 그 반경과 잰다 — 셀과 같은 재기(`StreamingCellGrid::computeCellDistanceSquared` · 원점 반경)다.
                const AABB tileBounds = grid.computeTileBounds( tile._tileX, tile._tileZ, 0.0f, 0.0f );
                bool       bInLoad    = false;
                bool       bInKeep    = false; // 어느 원점이든 (반경 + 여유) 안이면 내리지 않는다
                for ( const StreamingSource& source : listSource )
                {
                    const float32 dx              = MathUtil::max( MathUtil::max( tileBounds._min._x - source._position._x, 0.0f ), source._position._x - tileBounds._max._x );
                    const float32 dz              = MathUtil::max( MathUtil::max( tileBounds._min._z - source._position._z, 0.0f ), source._position._z - tileBounds._max._z );
                    const float32 distanceSquared = dx * dx + dz * dz;
                    const float32 keepRadius      = source._loadingRadius + unloadMargin;
                    bInLoad                       = bInLoad || distanceSquared <= source._loadingRadius * source._loadingRadius;
                    bInKeep                       = bInKeep || distanceSquared <= keepRadius * keepRadius;
                }
                const int2 tileCoord{ tile._tileX, tile._tileZ };
                if ( bInKeep == false )
                {
                    // 실패한 타일도 `Idle` 로 돌린다. 남겨 두면 반경에 다시 들어와도 `Idle && bInLoad` 에 걸리지 않아 그 세션 내내 다시 읽지 않는다.
                    // 끼우기가 실패하면 옛 타일이 남아 있을 수 있어(`INavMesh::replaceTile`) 실패한 자리도 뺀다.
                    if ( tile._state != AsyncLoadState::Idle )
                    {
                        if ( tile._state == AsyncLoadState::Pending )
                            (void)tile._readHandle.cancel(); // 결과는 완료 콜백이 쥔 사본과 함께 사라진다
                        tile._pRead.reset();
                        tile._readHandle = AsyncReadHandle{};
                        // 바이트가 빈 타일은 그 자리를 뺀다(`dtNavMesh::removeTile`) — 그 구역의 질의 · 군중은 "경로 없음" 이 된다. 끼운 적 없는 자리면 할 일이 없다.
                        NavTileData removal{};
                        removal._tileX = tile._tileX;
                        removal._tileZ = tile._tileZ;
                        if ( runtime._pNavMesh->replaceTile( removal ) == false )
                        {
                            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.NavTileNotUnloaded", "Navmesh '%#' could not unload tile (%#, %#) - the old tile stays in the navmesh", runtime._agentType.c_str(), tile._tileX,
                                             tile._tileZ );
                        }
                        tile._geometryHash = 0;
                        tile._state        = AsyncLoadState::Idle;
                    }
                    continue;
                }
                const AABB region        = runtime._pNavMesh->computeTileBakeRegion( tile._tileX, tile._tileZ );
                const bool bRefreshReady = tile._state == AsyncLoadState::Ready && bGeometryRefreshed;
                const bool bLoadIdle     = tile._state == AsyncLoadState::Idle && bInLoad;
                // 오르내린 셀이 이 타일 영역에 닿았다 — 입력이 바뀌었으면 다시 정한다(같으면 그대로 둔다). 해시는 앞 조건이 맞을 때만 센다.
                const bool bInputChanged = bLoadIdle == false && bRefreshReady && overlapsChangedCell( region ) && runtime._pGeometry->computeRegionHash( region ) != tile._geometryHash;
                if ( bLoadIdle || bInputChanged )
                    resolveTileInput( tile, region );
                if ( tile._state != AsyncLoadState::Pending )
                    continue;
                if ( bFinishEachFrame && tile._readHandle.isValid() )
                    tile._readHandle.wait();
                const AsyncLoadState readState = tile._pRead->getState();
                if ( readState == AsyncLoadState::Pending )
                    continue;
                NavTileData install{};
                install._tileX = tile._tileX;
                install._tileZ = tile._tileZ;
                install._bytes = std::move( tile._pRead->getValue() );
                tile._pRead.reset();
                tile._readHandle = AsyncReadHandle{};
                if ( readState != AsyncLoadState::Ready || runtime._pNavMesh->replaceTile( install ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneNavigationSubsystem.NavTileStreamFailed", "Navmesh '%#' could not stream in tile (%#, %#) - it stays out", runtime._agentType.c_str(), tile._tileX, tile._tileZ );
                    tile._state = AsyncLoadState::Failed;
                    continue;
                }
                tile._state = AsyncLoadState::Ready;
                // 읽는 동안 입력이 바뀌었으면 그 변화는 이미 소비돼 다시 오지 않는다 — 끼운 뒤 지금 기하와 견줘 다시 굽는다.
                const uint64 installedHash = runtime._pGeometry != nullptr ? runtime._pGeometry->computeRegionHash( region ) : 0;
                if ( installedHash != tile._geometryHash )
                {
                    tile._geometryHash = installedHash;
                    runtime.addDirtyTile( tileCoord );
                }
                // 쿠킹본에는 장애물이 없다 — 끼운 타일에 닿는 장애물이 있으면 그 타일을 다시 베이크한다(쿠킹본을 처음 끼울 때와 같다).
                if ( runtime._pVolume == nullptr )
                    continue;
                vector<int2> listTouched;
                for ( const NavConvexVolume& volume : *runtime._pVolume )
                {
                    runtime._pNavMesh->collectTilesOverlapping( volume.computeBounds(), listTouched );
                    for ( const int2& touched : listTouched )
                    {
                        if ( touched._x == tileCoord._x && touched._y == tileCoord._y )
                            runtime.addDirtyTile( tileCoord );
                    }
                }
            }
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
        _tileRebaker.updateObstacles( _listRuntime, _listObstacle, getSettings()._obstacleMoveThreshold );
        finishTileJobs( access, NavPendingMeshPolicy::Wait ); // 그 자리에서 끝내는 길이다(테스트 · 쿠킹). 메시를 기다려 영역도 남지 않는다
    }

    void SceneNavigationSubsystem::finishTileJobs( const NavMeshWriteAccess& access, NavPendingMeshPolicy arrival )
    {
        // 영역은 세지 않는다. `Defer` 면 메시를 읽는 동안 영역이 남아 반복이 끝나지 않는다(남은 영역은 부른 쪽이 본다).
        const auto countRuntimeTiles = [this]
        {
            size_t count = 0;
            for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
            {
                count += pRuntime->_listDirtyTile.size() + pRuntime->_listJob.size();
            }
            return count;
        };
        processDirtyAreas( arrival );
        while ( countRuntimeTiles() > 0 )
        {
            NavTileRebaker::launchTileBakes( _listRuntime, _settings._maxConcurrentTileBakeCount );
            NavTileRebaker::waitForAllBakes( _listRuntime );
            _tileRebaker.applyFinishedBakes( _listRuntime, access );
            processDirtyAreas( arrival );
        }
        NavTileRebaker::finishObstacleCaches( _listRuntime, access ); // 장애물 캐시는 갱신마다 타일 하나를 짓는다(Detour 가 비용을 프레임에 나눈다). 다 지을 때까지 돈다
    }

    void SceneNavigationSubsystem::syncAgentsIntoCrowds()
    {
        if ( _listAgent.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.agents" );
        // 키 복원이 기록 쪽 슬롯에 다시 넣는 에이전트를 먼저 넣고(`NavAgentCrowdSync::syncAgentIntoCrowd`), 나머지는 등록 차례로 뒤에 넣는다.
        // 같은 갱신에 새로 든 에이전트가 빈 첫 슬롯을 받아 복원할 슬롯을 먼저 차지하지 않게 한다.
        // 슬롯을 기다리는 에이전트가 생긴 뒤(`_bHasRestoreSlot`)에만 훑는다 — 평소 프레임은 에이전트를 한 번만 돈다.
        bool bRestoredSlot = false;
        if ( _bHasRestoreSlot == SW_TRUE )
        {
            for ( const NavMeshAgentComponent* pAgent : _listAgent )
            {
                bRestoredSlot = bRestoredSlot || pAgent->_pendingCrowdSlot != NavCrowdAgentID{};
            }
            _bHasRestoreSlot = bRestoredSlot ? SW_TRUE : SW_FALSE;
        }
        vector<NavMeshAgentComponent*> listRestoreOrder;
        if ( bRestoredSlot )
        {
            listRestoreOrder = _listAgent;
            VectorUtil::sort<SortStability::Stable>( listRestoreOrder, []( const NavMeshAgentComponent* pLhs, const NavMeshAgentComponent* pRhs )
            { return pLhs->computeCrowdRestoreOrder() < pRhs->computeCrowdRestoreOrder(); } );
        }
        const vector<NavMeshAgentComponent*>& listSync = bRestoredSlot ? listRestoreOrder : _listAgent;
        for ( NavMeshAgentComponent* const pAgent : listSync )
        {
            NavMeshAgentComponent& agent = *pAgent;
            if ( NavMeshState::isLive( agent ) == false )
            {
                releaseAgent( &agent );
                continue;
            }
            NavMeshState* pRuntime = agent._crowdIndex < _listRuntime.size() ? _listRuntime[agent._crowdIndex].get() : nullptr;
            // 에이전트 종류를 바꿨다(코드 · 인스펙터) — 옛 군중에서 빼고 새 종류의 군중에 넣는다.
            if ( pRuntime != nullptr && findRuntime( agent._agentType ) != pRuntime )
            {
                releaseAgent( &agent );
                pRuntime = nullptr;
            }
            if ( pRuntime == nullptr )
                pRuntime = getOrCreateRuntime( agent._agentType, NavPendingMeshPolicy::Defer );
            // 기하의 메시를 아직 읽는 중이라 마련을 미뤘다 — 실패로 두지 않고 다음 갱신에 다시 마련한다(목적지는 그대로 기다린다).
            if ( pRuntime == nullptr && _waitingMeshCount > 0 )
                continue;
            if ( pRuntime == nullptr || pRuntime->_pCrowd == nullptr )
            {
                if ( agent._bHasDestination == SW_TRUE )
                    agent._moveStatus = NavMoveStatus::Failed;
                continue;
            }
            NavAgentCrowdSync::syncAgentIntoCrowd( agent, *pRuntime, _listRuntime );
        }
    }

    void SceneNavigationSubsystem::launchCrowdUpdates( GameSeconds deltaTime )
    {
        if ( _listAgent.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.launchCrowd" );
        _crowdDeltaTime = deltaTime.count();
        // 종류 하나의 군중은 일 하나가 진행하고 에이전트별 단계를 그 안에서 작업 풀에 나눈다(`DetourNavCrowd`). 합류가 기다리는 시간은 이 일의 길이에서 그 사이의 애니메이션 단계를 뺀 만큼이다. 종류끼리는 서로 모르므로 같이 돈다. 결과는 스레드 수와 상관없다.
        // 띄움 · 합류 자리: 이번 틱의 목적지가 들어가야 해 더 일찍 못 띄우고, 결과(컨트롤러 속도)가 이번 물리에 들어야 해 더 늦게 못 합친다(미루면 한 프레임 지연 · 재생 상태에 비행 중 군중).
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            if ( pRuntime->_pCrowd == nullptr || pRuntime->_pCrowd->getActiveAgentCount() == 0 )
                continue;
            pRuntime->_crowdDeltaTime = deltaTime.count();
            _crowdJob.launch( SW_DELEGATE_METHOD( TaskDelegate, &NavMeshState::updateCrowd, pRuntime.get() ) );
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
        // 자기 컨트롤러의 잠근 입력 칸(속도)과 `_listAgentWriteResult[index]` 에만 쓴다. 세터 · 군중 쓰기 · 링크 찾기와 쓰기 목록은 아래 반복이 `_listAgent` 순서로 한다(결과는 직렬과 같다).
        _listAgentWriteResult.resize( _listAgent.size() );
        EngineThreadAccess::parallelFor( span<NavAgentWriteResult>( _listAgentWriteResult ), ParallelSchedule::byCost(), [this]( uint32 index, NavAgentWriteResult& outResult )
        {
            NavMeshAgentComponent& agent = *_listAgent[index];
            outResult                    = NavAgentWriteResult{};
            if ( agent._crowdAgentID == NavCrowdAgentID{} || agent._crowdIndex >= _listRuntime.size() )
                return;
            NavMeshState& runtime = *_listRuntime[agent._crowdIndex];
            if ( NavAgentCrowdSync::canWriteOnWorker( agent, *runtime._pCrowd ) )
                outResult = NavAgentCrowdSync::writeAgentResult( agent, runtime, _crowdDeltaTime );
            else
                outResult._bNeedsGameThread = true;
        } );
        for ( size_t agentIndex = 0; agentIndex < _listAgent.size(); ++agentIndex )
        {
            NavMeshAgentComponent& agent  = *_listAgent[agentIndex];
            NavAgentWriteResult&   result = _listAgentWriteResult[agentIndex];
            if ( result._bNeedsGameThread )
                result = NavAgentCrowdSync::writeAgentResult( agent, *_listRuntime[agent._crowdIndex], _crowdDeltaTime );
            if ( result._bWritten == false )
                continue;
            NavAgentCrowdSync::finishAgentResult( agent, *_listRuntime[agent._crowdIndex], result );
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
            NavAgentCrowdSync::recordWrittenTransform( *pAgent );
        }
    }

    void SceneNavigationSubsystem::drawDebug( IPhysicsDebugRenderer& renderer, NavDebugDrawFlag flags ) const
    {
        NavDebugView::drawLines( renderer, flags, _pManager->getWorldOrigin(), _listRuntime, _listObstacle, _listAgent );
    }

    void SceneNavigationSubsystem::updateDebugView( bool bShown )
    {
        if ( _pManager == nullptr )
            return;
        _debugView.updateSolidView( *_pManager, bShown, _listRuntime, _listAgent );
    }

    void NavDebugView::drawLines( IPhysicsDebugRenderer& renderer, NavDebugDrawFlag flags, const WorldOrigin& origin, const vector<unique_ptr<NavMeshState>>& listRuntime,
                                  const vector<NavMeshObstacleComponent*>& listObstacle, const vector<NavMeshAgentComponent*>& listAgent )
    {
        SceneNavigationSubsystemInternal::AbsoluteLineRenderer absoluteRenderer{ renderer, origin };
        if ( EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Cluster ) )
            drawClusterGraph( renderer, origin, listRuntime, listAgent );
        const float4 kMeshColor{ 0.1f, 0.85f, 0.9f, 1.0f };
        const float4 kObstacleColor{ 1.0f, 0.25f, 0.2f, 1.0f };
        for ( const unique_ptr<NavMeshState>& pRuntime : listRuntime )
        {
            if ( EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Mesh ) )
                pRuntime->_pNavMesh->drawDebug( absoluteRenderer, kMeshColor );
            if ( pRuntime->_pCrowd != nullptr && EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Path | NavDebugDrawFlag::Velocity ) )
                pRuntime->_pCrowd->drawDebug( absoluteRenderer, EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Path ), EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Velocity ) );
        }
        if ( EnumUtil::hasAnyFlag( flags, NavDebugDrawFlag::Obstacle ) == false )
            return;
        NavConvexVolume volume;
        for ( const NavMeshObstacleComponent* pObstacle : listObstacle )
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

    void NavDebugView::drawClusterGraph( IPhysicsDebugRenderer& renderer, const WorldOrigin& origin, const vector<unique_ptr<NavMeshState>>& listRuntime,
                                         const vector<NavMeshAgentComponent*>& listAgent )
    {
        // 클러스터는 작은 십자, 간선은 중심 사이 선이다. 색은 그 클러스터 타일의 스트리밍 단계(오름 초록 · 읽는 중 노랑 · 내려감 회색 · 실패 빨강).
        using Internal = SceneNavigationSubsystemInternal;
        const float3 lift{ 0.0f, Internal::kClusterLift, 0.0f };
        const float3 markX{ Internal::kClusterMarkSize, 0.0f, 0.0f };
        const float3 markZ{ 0.0f, 0.0f, Internal::kClusterMarkSize };
        for ( const unique_ptr<NavMeshState>& pRuntime : listRuntime )
        {
            const vector<NavCluster>&     listCluster = pRuntime->_clusterGraph.getClusterList();
            const vector<NavClusterEdge>& listEdge    = pRuntime->_clusterGraph.getEdges();
            for ( const NavCluster& cluster : listCluster )
            {
                const NavStreamTile* pTile = pRuntime->findStreamTile( cluster._tileX, cluster._tileZ );
                float4               color = Internal::kClusterUnloadedColor;
                if ( pTile != nullptr && pTile->_state == AsyncLoadState::Ready )
                    color = Internal::kClusterLoadedColor;
                else if ( pTile != nullptr && pTile->_state == AsyncLoadState::Pending )
                    color = Internal::kClusterLoadingColor;
                else if ( pTile != nullptr && pTile->_state == AsyncLoadState::Failed )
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
        for ( const NavMeshAgentComponent* pAgent : listAgent )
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

    void NavDebugView::updateSolidView( GameObjectManager& manager, bool bShown, const vector<unique_ptr<NavMeshState>>& listRuntime,
                                        const vector<NavMeshAgentComponent*>& listAgent )
    {
        using Internal             = SceneNavigationSubsystemInternal;
        const WorldOrigin& origin  = manager.getWorldOrigin();
        const bool         bWanted = bShown && listRuntime.empty() == false;

        // 걷는 면은 내비메시 판이 바뀐 때만 다시 짓는다(프레임마다 지으면 타일 전체를 모아 다시 올린다. 언리얼도 바뀐 때만 짓는다).
        vector<BuiltRevision> listRevision;
        if ( bWanted )
        {
            for ( const unique_ptr<NavMeshState>& pRuntime : listRuntime )
            {
                listRevision.push_back( BuiltRevision{ pRuntime->_pNavMesh.get(), pRuntime->_pNavMesh->getRevision() } );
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
            for ( const unique_ptr<NavMeshState>& pRuntime : listRuntime )
            {
                pRuntime->_pNavMesh->collectDebugTriangles( listCorner, listArea );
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
            for ( const NavMeshAgentComponent* pAgent : listAgent )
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
