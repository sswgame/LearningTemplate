#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Client/VoxelChunkComponent.h"

#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Kits/Feature/World/Voxel/Client/VoxelMesher.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    namespace
    {
        struct VoxelChunkComponentInternal
        {
            /** @brief 표면 하나를 엔진 메시로 짓습니다(탄젠트 · 경계, 워커면 GPU 버퍼까지). 면이 없으면 nullptr 입니다. 새 메시만 만지므로 워커에서 부릅니다. */
            static shared_ptr<Mesh> makeMesh( VoxelChunkMesh::Surface&& surface )
            {
                if ( surface._listIndex.empty() )
                    return nullptr;
                shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
                (void)mesh->setGeometry( std::move( surface._listVertex ), std::move( surface._listIndex ) ); // 메셔가 방금 낸 정점 번호라 지지 않는다
                MeshCache::initRHIOnWorker( *mesh );
                return mesh;
            }

            /** @brief 지은 메시를 답니다. nullptr 이면 숨긴다. */
            static void applyMesh( MeshComponent* pMeshComponent, shared_ptr<Mesh>&& mesh )
            {
                if ( pMeshComponent == nullptr )
                    return;
                const bool bVisible = mesh != nullptr;
                if ( bVisible )
                    pMeshComponent->setMesh( std::move( mesh ) );
                pMeshComponent->setVisible( bVisible );
            }
        };
    } // namespace

    /**
     * @struct VoxelChunkMeshJob
     * @brief 프레임을 넘겨 백그라운드 워커가 짓는 청크 메시 하나입니다. 태스크와 컴포넌트가 `shared_ptr` 로 나눠 듭니다.
     * @details 읽는 블록을 스스로 갖는다. 그 사이 블록이 바뀌거나 청크 · 디렉터가 사라져도 남의 것을 읽지 않는다.
     */
    struct VoxelChunkMeshJob
    {
        /** @brief 지은 메시입니다. 면이 없는 쪽은 nullptr 입니다. */
        struct Output
        {
            shared_ptr<Mesh> _opaqueMesh{};
            shared_ptr<Mesh> _waterMesh{};
        };

        VoxelWorld                          _world;      ///< 청크와 여덟 이웃의 사본(`VoxelWorld::copyNeighborChunks`)
        shared_ptr<const VoxelBlockCatalog> _pCatalog{}; ///< `_world` 가 빌린 카탈로그 판
        int32                               _chunkX{ 0 };
        int32                               _chunkZ{ 0 };
        AsyncLoadResult<Output>             _result;

        void run()
        {
            VoxelChunkMesh chunkMesh = VoxelMesher::makeChunkMesh( _world, _chunkX, _chunkZ );
            Output&        output    = _result.getValueToFill();
            output._opaqueMesh       = VoxelChunkComponentInternal::makeMesh( std::move( chunkMesh._opaque ) );
            output._waterMesh        = VoxelChunkComponentInternal::makeMesh( std::move( chunkMesh._translucent ) );
            _result.publish( AsyncLoadState::Ready );
        }
    };

    VoxelChunkComponent::VoxelChunkComponent( GameObject& owner )
        : GameComponent{ owner }
        , _pMeshJob{}
        , _builtOpaqueMesh{}
        , _builtWaterMesh{}
        , _requestedRevision{}
        , _bRebuildRequested{ SW_FALSE }
        , _bApplyScheduled{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    VoxelChunkComponent::~VoxelChunkComponent() = default;

    void VoxelChunkComponent::assignChunk( GameObjectHandle gameMode, int32 chunkX, int32 chunkZ )
    {
        linkGameMode( gameMode );
        _chunkX = chunkX;
        _chunkZ = chunkZ;
    }

    void VoxelChunkComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const bool bHasRequest = _bRebuildRequested == SW_TRUE || isBuilding();
        if ( bHasRequest == false || _bApplyScheduled == SW_TRUE )
            return;
        if ( isBuilding() )
        {
            if ( _pMeshJob->_result.getState() == AsyncLoadState::Pending )
                return;
            VoxelChunkMeshJob::Output& output = _pMeshJob->_result.getValue();
            _builtOpaqueMesh                  = std::move( output._opaqueMesh );
            _builtWaterMesh                   = std::move( output._waterMesh );
            _pMeshJob.reset();
        }
        else
        {
            const VoxelGameModeComponent* pGameMode = findGameMode<VoxelGameModeComponent>();
            if ( pGameMode == nullptr || pGameMode->isStarted() == false )
                return;
            // 메싱은 월드를 읽기만 하므로 같은 그룹의 다른 청크와 나란히 실행됩니다. 블록은 틱이 끝난 뒤에만 바뀝니다.
            _bRebuildRequested       = SW_FALSE;
            VoxelChunkMesh chunkMesh = VoxelMesher::makeChunkMesh( pGameMode->getWorld(), _chunkX, _chunkZ );
            _builtOpaqueMesh         = VoxelChunkComponentInternal::makeMesh( std::move( chunkMesh._opaque ) );
            _builtWaterMesh          = VoxelChunkComponentInternal::makeMesh( std::move( chunkMesh._translucent ) );
        }
        _bApplyScheduled = SW_TRUE;
        context.deferPostTickOnComponent( *this, []( VoxelChunkComponent& chunk )
        { chunk.applyMeshes(); } );
    }

    void VoxelChunkComponent::requestRebuild( const VoxelGameModeComponent& gameMode, uint32 revision )
    {
        SW_ASSERT( isBuilding() == false );
        _requestedRevision                      = revision;
        const bool           bFinishThisFrame   = DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();
        TaskSubsystem* const pTasks             = bFinishThisFrame ? nullptr : GameInstanceSubsystem::findSubsystem<TaskSubsystem>();
        const bool           bBackgroundWorkers = pTasks != nullptr && pTasks->getWorkerCount() > 0;
        if ( bBackgroundWorkers == false )
        {
            _bRebuildRequested = SW_TRUE;
            return;
        }
        SW_PROFILE_SCOPE( "GT.Voxel.requestMesh" ); // 게임 스레드 몫은 이웃 사본 뜨기뿐이다. 메싱은 `Voxel.fillChunkMesh`(워커)
        const shared_ptr<VoxelChunkMeshJob> pJob = make_shared<VoxelChunkMeshJob>();
        gameMode.getWorld().copyNeighborChunks( _chunkX, _chunkZ, pJob->_world );
        pJob->_pCatalog = gameMode.getCatalogSnapshot();
        pJob->_chunkX   = _chunkX;
        pJob->_chunkZ   = _chunkZ;
        SW_ASSERT( pJob->_pCatalog.get() == pJob->_world.getCatalog() ); // 다른 판을 쥐면 사본이 빌린 카탈로그가 먼저 사라질 수 있다
        TaskHandle task = pTasks->emplaceTask( "VoxelChunkMesh", SW_DELEGATE_LAMBDA( TaskDelegate, [pJob]()
        { pJob->run(); } ) );
        if ( task.isValid() == false )
        {
            _bRebuildRequested = SW_TRUE; // 작업 풀이 멈추는 중이다
            return;
        }
        task.setPriority( Priority::Low ); // 프레임의 합류(틱 · 병렬 for)는 Low 줄을 돕지 않아 게임 스레드가 이 일을 집지 않는다
        _pMeshJob = pJob;
        task.submit();
    }

    void VoxelChunkComponent::findMeshes( MeshComponent*& pOutOpaque, MeshComponent*& pOutWater ) const
    {
        pOutOpaque = getOwner().getComponent<MeshComponent>();
        pOutWater  = findWaterMesh();
        if ( pOutOpaque == pOutWater )
            pOutOpaque = nullptr; // 물 메시만 있으면 불투명은 없다
    }

    void VoxelChunkComponent::applyMeshes()
    {
        _bApplyScheduled       = SW_FALSE;
        MeshComponent* pOpaque = nullptr;
        MeshComponent* pWater  = nullptr;
        findMeshes( pOpaque, pWater );
        VoxelChunkComponentInternal::applyMesh( pOpaque, std::move( _builtOpaqueMesh ) );
        VoxelChunkComponentInternal::applyMesh( pWater, std::move( _builtWaterMesh ) );
        _builtOpaqueMesh.reset(); // 달 곳이 없던 메시도 놓는다
        _builtWaterMesh.reset();
    }

    MeshComponent* VoxelChunkComponent::findWaterMesh() const
    {
        const GameObject& owner = getOwner();
        return owner.findComponentByName<MeshComponent>( _waterMeshName );
    }
} // namespace sw
