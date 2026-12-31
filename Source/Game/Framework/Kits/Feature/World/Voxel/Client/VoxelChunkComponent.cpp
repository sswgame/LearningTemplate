#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Client/VoxelChunkComponent.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Kits/Feature/World/Voxel/Client/VoxelMesher.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"

namespace sw
{
    namespace
    {
        struct VoxelChunkComponentInternal
        {
            /** @brief 표면 하나를 엔진 메시로 짓습니다(탄젠트 · 경계까지). 면이 없으면 nullptr 입니다. 새 메시만 만지므로 워커에서 부릅니다. */
            static shared_ptr<Mesh> makeMesh( VoxelChunkMesh::Surface&& surface )
            {
                if ( surface._listIndex.empty() )
                    return nullptr;
                shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
                (void)mesh->setGeometry( std::move( surface._listVertex ), std::move( surface._listIndex ) ); // 메셔가 방금 낸 정점 번호라 지지 않는다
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

    VoxelChunkComponent::VoxelChunkComponent( GameObject& owner )
        : GameComponent{ owner }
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
        if ( _bRebuildRequested == SW_FALSE || _bApplyScheduled == SW_TRUE )
            return;
        const VoxelGameModeComponent* pGameMode = findGameMode<VoxelGameModeComponent>();
        if ( pGameMode == nullptr || pGameMode->isStarted() == false )
            return;
        // 메싱은 월드를 읽기만 하므로 같은 그룹의 다른 청크와 나란히 실행됩니다. 블록은 틱이 끝난 뒤에만 바뀝니다.
        // 엔진 메시까지 여기서 짓는다 — 틱 뒤 게임 스레드는 다 된 메시를 갈아 끼우기만 한다.
        _bRebuildRequested       = SW_FALSE;
        VoxelChunkMesh chunkMesh = VoxelMesher::makeChunkMesh( pGameMode->getWorld(), _chunkX, _chunkZ );
        _builtOpaqueMesh         = VoxelChunkComponentInternal::makeMesh( std::move( chunkMesh._opaque ) );
        _builtWaterMesh          = VoxelChunkComponentInternal::makeMesh( std::move( chunkMesh._translucent ) );
        _bApplyScheduled         = SW_TRUE;
        context.deferPostTickOnComponent( *this, []( VoxelChunkComponent& chunk )
        { chunk.applyMeshes(); } );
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
