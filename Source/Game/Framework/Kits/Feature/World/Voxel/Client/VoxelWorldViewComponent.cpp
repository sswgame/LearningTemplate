#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/AssetRef.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Catalog/VoxelBlockCatalog.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Client/VoxelChunkComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Presentation/SimulationViewSync.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class VoxelChunkComponent;
    class VoxelGameModeComponent;

    /**
     * @class VoxelWorldViewComponent
     * @brief 디렉터와 같은 오브젝트에 붙이는 청크 뷰의 주인입니다. 청크 프리팹의 스폰 · 정리, 다시 메싱 차례, 블록 머티리얼의 아틀라스 칸 검사를 맡습니다.
     * @details 스폰한 청크는 상태에서 다시 세우는 파생이라 상태에 들지 않는다(`SpawnLifetime::Derived`).
     *          블록 머티리얼의 아틀라스 칸이 카탈로그와 같다고 견주기 전 · 달랐으면 메싱을 요청하지 않는다(청크 프리팹의 메시는 숨겨져 있다 — 검사 없이 그리는 때가 없다).
     */
    REFLECT( Category = "Voxel", DisplayName = "Voxel World View",
             Tooltip = "Client side of a voxel world: spawns and rebuilds the chunk meshes around the body of the Voxel Game Mode on the same object" )
    class VoxelWorldViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        VoxelWorldViewComponent();
        ~VoxelWorldViewComponent() override;

        /** @brief 세운 청크를 걷습니다. */
        void onEndPlay() override;

    private:
        /** @brief 세운 모습을 모두 지웁니다(플레이 끝 · 다시 세울 때). 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void despawnViews();

        /** @brief 틱 뒤 게임 스레드: 그릴 범위의 올라온 청크만 보이게 맞추고(`SimulationViewSync`) 낡은 청크에 다시 메싱을 요청합니다. */
        void updateViews( GameObjectManager& manager, const VoxelGameModeComponent& director );
        /** @brief 청크 하나의 뷰를 세웁니다. 프리팹이 틀리면 한 번 오류를 남기고 더 세우지 않습니다(빈 핸들). */
        GameObjectHandle spawnChunk( GameObjectManager& manager, const VoxelGameModeComponent& director, int32 chunkX, int32 chunkZ );
        /** @brief 청크 뷰 하나의 블록 · 물 머티리얼이 준비됐는지 보고, 준비됐으면 아틀라스 칸을 카탈로그와 월드당 한 번 견줍니다. 다르면 오류 한 줄이 남습니다. */
        void updateAtlasGate( const GameObjectManager& manager, const VoxelGameModeComponent& director );
        /** @brief 세운 청크의 컴포넌트입니다. 오브젝트가 사라졌으면 nullptr 입니다. */
        static VoxelChunkComponent* findChunk( GameObjectManager& manager, GameObjectHandle object );

    private:
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Chunk Prefab", Tooltip = "Prefab with a VoxelChunkComponent and its opaque and water meshes" )
        AssetRef<PrefabAsset> _chunkPrefab{};
        PROPERTY( Category = "World", DisplayName = "Chunk Builds Per Frame", Tooltip = "Changed chunks handed out for meshing each frame, nearest to the body first", Min = 1 )
        int32 _chunkBuildsPerFrame{ 4 };

        PROPERTY( Transient )
        SimulationViewSync<int32> _chunkViews; ///< 청크 번호(z × 청크 수 X + x) → 그 번호를 지은 청크 수 X. 월드가 유한해 번호가 빽빽하다
        PROPERTY( Transient )
        VoxelAtlasGridGate _atlasGate; ///< 블록 머티리얼 아틀라스 칸 검사(월드당 한 번). 카탈로그가 정본이다
        PROPERTY( Transient )
        uint8                  _bPrefabInvalid : 1; ///< 청크 프리팹이 틀렸다고 이미 알렸다
        [[maybe_unused]] uint8 _reserved       : 7;
    };

    namespace
    {

        struct VoxelWorldViewComponentInternal
        {
            /** @brief 청크가 그릴 범위의 가운데에서 떨어진 체비쇼프 거리입니다. */
            static int32 computeDistance( const VoxelGameModeComponent& director, int32 chunkX, int32 chunkZ )
            {
                return MathUtil::max( MathUtil::abs( chunkX - director.getCenterChunkX() ), MathUtil::abs( chunkZ - director.getCenterChunkZ() ) );
            }

            /** @brief 월드 안 청크의 뷰 슬롯 번호(z × 청크 수 X + x)입니다. */
            static size_t computeChunkIndex( const VoxelWorld& world, int32 chunkX, int32 chunkZ ) { return MathUtil::multiplySize( chunkZ, world.getChunkCountX() ) + static_cast<size_t>( chunkX ); }
        };
    } // namespace

    VoxelWorldViewComponent::VoxelWorldViewComponent()
        : GameModeViewComponent( GameModeViewBinding::of<&VoxelWorldViewComponent::updateViews>() )
        , _chunkViews{}
        , _atlasGate{}
        , _bPrefabInvalid{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( true );
    }

    VoxelWorldViewComponent::~VoxelWorldViewComponent() = default;

    void VoxelWorldViewComponent::onEndPlay()
    {
        despawnViews();
        GameModeViewComponent::onEndPlay();
    }

    void VoxelWorldViewComponent::despawnViews()
    {
        GameObject* const        pOwner   = getOwner();
        GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager != nullptr )
            _chunkViews.destroyAll( *pManager );
        else
            _chunkViews.clear(); // 매니저가 먼저 닫혔다 — 오브젝트는 이미 없고, 다음 플레이가 모두 다시 세운다
    }

    void VoxelWorldViewComponent::updateViews( GameObjectManager& manager, const VoxelGameModeComponent& director )
    {
        // 그릴 범위 안의 올라온 청크만 보이게 한다. 범위를 벗어났거나 내려간 청크는 `endCollect` 가 비운다.
        const VoxelWorld& world   = director.getWorld();
        const int32       centerX = director.getCenterChunkX();
        const int32       centerZ = director.getCenterChunkZ();
        const int32       radius  = director.getViewChunkRadius();
        // 보일 id 는 번호를 지은 청크 수 X 다(1 이상이라 "없음" 과 다르다). 월드를 다른 너비로 다시 열면 같은 번호가 다른 청크라 다시 세운다.
        const int32 chunkCountX = world.getChunkCountX();
        _chunkViews.beginCollect();
        for ( int32 chunkZ = centerZ - radius; chunkZ <= centerZ + radius; ++chunkZ )
        {
            for ( int32 chunkX = centerX - radius; chunkX <= centerX + radius; ++chunkX )
            {
                if ( world.isChunkResident( chunkX, chunkZ ) )
                    _chunkViews.show( VoxelWorldViewComponentInternal::computeChunkIndex( world, chunkX, chunkZ ), chunkCountX );
            }
        }
        _chunkViews.endCollect();
        _chunkViews.flush( [&manager]( GameObjectHandle& inoutHandle )
        {
            manager.destroyGameObject( inoutHandle );
            inoutHandle = GameObjectHandle{};
        }, [this, &manager, &director]( size_t chunkIndex, int32 shownCountX )
        {
            const int32 index = static_cast<int32>( chunkIndex );
            return spawnChunk( manager, director, index % shownCountX, index / shownCountX );
        } );
        if ( _atlasGate.isPending() )
            updateAtlasGate( manager, director );
        if ( _atlasGate.canDraw() == false )
            return;

        // 몸에서 가까운 청크부터 본다 — 블록을 부순 곳이 먼저 다시 메싱된다. 처음 짓는 청크는 한도에 들지 않는다.
        const vector<SimulationViewSync<int32>::Slot>& listSlot     = _chunkViews.getSlots();
        int32                                          rebuiltCount = 0;
        for ( int32 ring = 0; ring <= radius; ++ring )
        {
            for ( int32 chunkZ = centerZ - ring; chunkZ <= centerZ + ring; ++chunkZ )
            {
                for ( int32 chunkX = centerX - ring; chunkX <= centerX + ring; ++chunkX )
                {
                    const bool              bOnRing = VoxelWorldViewComponentInternal::computeDistance( director, chunkX, chunkZ ) == ring;
                    const VoxelChunk* const pChunk  = bOnRing ? world.findChunk( chunkX, chunkZ ) : nullptr;
                    if ( pChunk == nullptr )
                        continue;
                    VoxelChunkComponent* const pViewChunk = findChunk( manager, listSlot[VoxelWorldViewComponentInternal::computeChunkIndex( world, chunkX, chunkZ )]._object ); // 올라온 청크는 위에서 보였다
                    if ( pViewChunk == nullptr )
                        continue;
                    const optional<uint32>& requested   = pViewChunk->findRequestedRevision();
                    const bool              bFirstBuild = requested.has_value() == false;
                    const bool              bUpToDate   = bFirstBuild == false && *requested == pChunk->_revision;
                    const bool              bOverBudget = bFirstBuild == false && rebuiltCount >= _chunkBuildsPerFrame;
                    if ( bUpToDate || bOverBudget )
                        continue;
                    pViewChunk->requestRebuild( pChunk->_revision );
                    if ( bFirstBuild == false )
                        ++rebuiltCount;
                }
            }
        }
    }

    GameObjectHandle VoxelWorldViewComponent::spawnChunk( GameObjectManager& manager, const VoxelGameModeComponent& director, int32 chunkX, int32 chunkZ )
    {
        AssetManager* const pAssets = game::findSubsystem<AssetManager>();
        if ( _bPrefabInvalid == SW_TRUE || pAssets == nullptr )
            return GameObjectHandle{};
        GameObject* const          pObject = pAssets->getAssetCache<PrefabCache>().spawn( &manager, _chunkPrefab.path(), SpawnLifetime::Derived, "VoxelChunk" );
        VoxelChunkComponent* const pChunk  = pObject != nullptr ? pObject->getComponent<VoxelChunkComponent>() : nullptr;
        MeshComponent* const       pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( pChunk == nullptr || pMesh == nullptr )
        {
            _bPrefabInvalid = SW_TRUE;
            SW_LOG_ERROR_ID( "VoxelWorldView.ChunkPrefabInvalid", "Voxel world view: chunk prefab '%#' did not spawn a VoxelChunkComponent with a MeshComponent - no chunk is drawn", _chunkPrefab.path() );
            if ( pObject != nullptr )
                manager.destroyGameObject( pObject );
            return GameObjectHandle{};
        }
        pMesh->setLocalPosition( manager.getWorldOrigin().toLocal( float3{ static_cast<float32>( chunkX * kVoxelChunkSize ), 0.0f, static_cast<float32>( chunkZ * kVoxelChunkSize ) } ) );
        pChunk->assignChunk( director.getOwner()->getHandle(), chunkX, chunkZ );
        return pObject->getHandle();
    }

    void VoxelWorldViewComponent::updateAtlasGate( const GameObjectManager& manager, const VoxelGameModeComponent& director )
    {
        // 서 있는 청크 뷰 하나면 된다 — 모든 청크가 같은 프리팹이다.
        const VoxelChunkComponent* pChunk = nullptr;
        for ( const SimulationViewSync<int32>::Slot& slot : _chunkViews.getSlots() )
        {
            const GameObject* const pObject = manager.resolveGameObject( slot._object );
            pChunk                          = pObject != nullptr ? pObject->getComponent<VoxelChunkComponent>() : nullptr;
            if ( pChunk != nullptr )
                break;
        }
        if ( pChunk == nullptr )
            return;
        MeshComponent* pOpaque = nullptr;
        MeshComponent* pWater  = nullptr;
        pChunk->findMeshes( pOpaque, pWater );
        const Material* const pOpaqueMaterial = pOpaque != nullptr ? pOpaque->getMaterial() : nullptr;
        const Material* const pWaterMaterial  = pWater != nullptr ? pWater->getMaterial() : nullptr;
        if ( pOpaqueMaterial == nullptr || pWaterMaterial == nullptr )
            return; // 아직 준비되지 않았다 — 다음 프레임에 다시 본다(그동안 청크는 그리지 않는다)
        // 프로퍼티는 게임 스레드 초기화(`Ready`)가 끝나야 채워진다 — 그 전에는 견줄 값이 없으니 다음 프레임에 다시 본다.
        const bool bMaterialsReady = pOpaqueMaterial->getInitState() == AsyncLoadState::Ready && pWaterMaterial->getInitState() == AsyncLoadState::Ready;
        (void)_atlasGate.update( *director.getWorld().getCatalog(), bMaterialsReady, static_cast<const float4*>( pOpaqueMaterial->getParameterData( "_atlasGrid" ) ),
                                 static_cast<const float4*>( pWaterMaterial->getParameterData( "_atlasGrid" ) ), pOpaque->getMaterialPath().c_str() ); // 결과는 `canDraw` 로 읽는다
    }

    VoxelChunkComponent* VoxelWorldViewComponent::findChunk( GameObjectManager& manager, GameObjectHandle object )
    {
        GameObject* const pObject = manager.resolveGameObject( object );
        return pObject != nullptr ? pObject->getComponent<VoxelChunkComponent>() : nullptr;
    }
} // namespace sw

#include "VoxelWorldViewComponent.cpp.gen.inl"
