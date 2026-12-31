#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Client/VoxelChunkComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/SimulationViewSync.h"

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
    private:
        /** @brief 월드 안 청크의 뷰 슬롯 번호(z × 청크 수 X + x)입니다. */
        static size_t computeChunkIndex( const VoxelWorld& world, int32 chunkX, int32 chunkZ ) { return MathUtil::multiplySize( chunkZ, world.getChunkCountX() ) + static_cast<size_t>( chunkX ); }

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit VoxelWorldViewComponent( GameObject& owner );
        ~VoxelWorldViewComponent() override;

        FUNCTION( Watch = "Voxel.PendingMeshes", Tooltip = "Chunks in view that are not loaded yet or whose mesh is older than the world" )
        int32 getPendingMeshCount() const { return _pendingMeshCount; }

    protected:
        /** @brief 플레이가 끝날 때 세운 청크를 모두 걷습니다. 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 그릴 범위의 올라온 청크만 보이게 맞추고(`SimulationViewSync`) 낡은 청크에 다시 메싱을 요청합니다. */
        void updateViews( GameObjectManager& manager, const VoxelGameModeComponent& director );
        /** @brief 청크 하나의 뷰를 세웁니다. 프리팹이 틀리면 한 번 오류를 남기고 더 세우지 않습니다(빈 핸들). */
        GameObjectHandle spawnChunk( GameObjectManager& manager, const VoxelGameModeComponent& director, int32 chunkX, int32 chunkZ );
        /** @brief 청크 뷰 하나의 블록 · 물 머티리얼이 준비됐는지 보고, 준비됐으면 아틀라스 칸을 카탈로그와 월드당 한 번 견줍니다. 다르면 오류 한 줄이 남습니다. */
        void updateAtlasGate( const GameObjectManager& manager, const VoxelGameModeComponent& director );
        /** @brief 살아 있는 몹마다 상자 하나를 세우고 몸 자리에 놓습니다. */
        void updateMobViews( GameObjectManager& manager, const VoxelGameModeComponent& director );
        void updateCartView( GameObjectManager& manager, const VoxelGameModeComponent& director );
        /** @brief 세운 청크의 컴포넌트입니다. 오브젝트가 사라졌으면 nullptr 입니다. */
        static VoxelChunkComponent* findChunk( GameObjectManager& manager, GameObjectHandle object );

    private:
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Chunk Prefab", Tooltip = "Prefab with a VoxelChunkComponent and its opaque and water meshes" )
        AssetRef<PrefabAsset> _chunkPrefab{};
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Mob Prefab", Tooltip = "Unit cube scaled to the mob body" )
        AssetRef<PrefabAsset> _mobPrefab{};
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Cart Prefab", Tooltip = "Unit cube scaled to the rail cart" )
        AssetRef<PrefabAsset> _cartPrefab{};
        PROPERTY( Category = "World", DisplayName = "Chunk Builds Per Frame", Tooltip = "Chunks meshed at the same time, nearest to the body first", Min = 1 )
        int32 _chunkBuildsPerFrame{ 4 };

        PROPERTY( NoSave )
        SimulationViewSync<int32> _chunkViews; ///< 청크 번호(z × 청크 수 X + x) → 그 번호를 지은 청크 수 X. 월드가 유한해 번호가 빽빽하다
        PROPERTY( NoSave )
        SimulationViewSync<uint32> _mobViews; ///< 몹 목록 번호 → 그 자리의 몹 번호(`spawnID`)
        PROPERTY( NoSave )
        SimulationViewSync<uint32> _cartViews; ///< 칸 0 이 수레다
        PROPERTY( NoSave )
        vector<const VoxelWorld::Chunk*> _listResidentChunk; ///< 이번 프레임 그릴 범위의 올라온 청크(없으면 nullptr, 칸은 z 행 × 한 변 + x). 다시 메싱 차례가 월드를 다시 찾지 않는다(용량 재사용)
        PROPERTY( NoSave )
        int32 _pendingMeshCount; ///< 마지막 걸음에 아직 새 메시를 얻지 못한 청크 수
        PROPERTY( NoSave )
        VoxelAtlasGridValidation _atlasGate; ///< 블록 머티리얼 아틀라스 칸 검사(월드당 한 번). 카탈로그가 정본이다
        PROPERTY( NoSave )
        uint8                  _bPrefabInvalid : 1; ///< 청크 프리팹이 틀렸다고 이미 알렸다
        [[maybe_unused]] uint8 _reserved       : 7;
    };

    VoxelWorldViewComponent::VoxelWorldViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&VoxelWorldViewComponent::updateViews>() )
        , _chunkViews{}
        , _mobViews{}
        , _cartViews{}
        , _listResidentChunk{}
        , _pendingMeshCount{ 0 }
        , _atlasGate{}
        , _bPrefabInvalid{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    VoxelWorldViewComponent::~VoxelWorldViewComponent() = default;

    void VoxelWorldViewComponent::destroyViews( GameObjectManager& manager )
    {
        _chunkViews.destroyAll( manager );
        _mobViews.destroyAll( manager );
        _cartViews.destroyAll( manager );
    }

    void VoxelWorldViewComponent::updateViews( GameObjectManager& manager, const VoxelGameModeComponent& director )
    {
        updateMobViews( manager, director );
        updateCartView( manager, director );
        // 그릴 범위 안의 올라온 청크만 보이게 한다. 범위를 벗어났거나 내려간 청크는 `endCollect` 가 비운다.
        const VoxelWorld& world   = director.getWorld();
        const int32       centerX = director.getCenterChunkX();
        const int32       centerZ = director.getCenterChunkZ();
        const int32       radius  = director.getViewChunkRadius();
        // 보일 id 는 번호를 지은 청크 수 X 다(1 이상이라 "없음" 과 다르다). 월드를 다른 너비로 다시 열면 같은 번호가 다른 청크라 다시 세운다.
        const int32 chunkCountX = world.getChunkCountX();
        const int32 side        = radius * 2 + 1;
        _listResidentChunk.clear();
        _pendingMeshCount = 0;
        _chunkViews.beginCollect();
        for ( int32 chunkZ = centerZ - radius; chunkZ <= centerZ + radius; ++chunkZ )
        {
            for ( int32 chunkX = centerX - radius; chunkX <= centerX + radius; ++chunkX )
            {
                const VoxelWorld::Chunk* const pChunk = world.findChunk( chunkX, chunkZ );
                _listResidentChunk.push_back( pChunk );
                if ( pChunk == nullptr )
                {
                    if ( world.isAwaitingChunk( chunkX * kVoxelChunkSize, chunkZ * kVoxelChunkSize ) )
                        ++_pendingMeshCount; // 워커가 아직 채우는 청크도 그려지지 않았다
                    continue;
                }
                _chunkViews.show( computeChunkIndex( world, chunkX, chunkZ ), chunkCountX );
                ++_pendingMeshCount; // 아래에서 새 메시를 이미 얻은 것을 뺀다
            }
        }
        _chunkViews.endCollect();
        _chunkViews.flush( getSpawnBudget(), manager, [this, &manager, &director]( size_t chunkIndex, int32 shownCountX )
        {
            const int32 index = static_cast<int32>( chunkIndex );
            return spawnChunk( manager, director, index % shownCountX, index / shownCountX );
        } );
        if ( _atlasGate.isPending() )
            updateAtlasGate( manager, director );
        if ( _atlasGate.canDraw() == false )
            return;

        // 몸에서 가까운 청크부터 본다 — 블록을 부순 곳이 먼저 다시 메싱된다.
        struct StaleChunk
        {
            VoxelChunkComponent* _pView{ nullptr };
            uint32               _revision{ 0 };
            bool                 _bFirstBuild{ false };
        };
        vector<StaleChunk>                             listStale; // 낡은 청크가 있는 프레임에만 채워진다
        const vector<SimulationViewSync<int32>::Slot>& listSlot   = _chunkViews.getSlots();
        int32                                          buildCount = 0; // 워커가 짓는 중인 것과 이번에 맡긴 것
        for ( int32 ring = 0; ring <= radius; ++ring )
        {
            VoxelWorld::forEachRingChunk( centerX, centerZ, ring, [&]( int32 chunkX, int32 chunkZ )
            {
                const VoxelWorld::Chunk* const pChunk = _listResidentChunk[MathUtil::multiplySize( chunkZ - ( centerZ - radius ), side ) + static_cast<size_t>( chunkX - ( centerX - radius ) )]; // 위 수집과 같은 칸 순서
                if ( pChunk == nullptr )
                    return true;
                VoxelChunkComponent* const pViewChunk = findChunk( manager, listSlot[computeChunkIndex( world, chunkX, chunkZ )]._object ); // 올라온 청크는 위에서 보였다
                if ( pViewChunk == nullptr )
                    return true;
                const optional<uint32> requested   = pViewChunk->findRequestedRevision();
                const bool             bFirstBuild = requested.has_value() == false;
                const bool             bUpToDate   = bFirstBuild == false && *requested == pChunk->_revision;
                if ( bUpToDate && pViewChunk->hasPendingMesh() == false )
                    --_pendingMeshCount;
                if ( pViewChunk->isBuilding() )
                    ++buildCount; // 그 사이 또 바뀌었으면 받은 뒤 다시 맡긴다
                else if ( bUpToDate == false )
                    listStale.push_back( StaleChunk{ pViewChunk, pChunk->_revision, bFirstBuild } );
                return true;
            } );
        }
        // 짓는 중인 수를 묶어 백그라운드 메싱이 워커를 다 차지하지 않게 한다. 결정적 실행은 처음 짓는 청크를 한도 없이 그 프레임에 짓는다.
        const bool bFirstBuildUnlimited = FrameCountLimit::fromCount( static_cast<uint32>( _chunkBuildsPerFrame ) ).isUnlimited();
        for ( const StaleChunk& stale : listStale )
        {
            const bool bUnlimited = stale._bFirstBuild && bFirstBuildUnlimited;
            if ( bUnlimited == false && buildCount >= _chunkBuildsPerFrame )
                continue;
            stale._pView->requestRebuild( director, stale._revision );
            if ( bUnlimited == false )
                ++buildCount;
        }
    }

    GameObjectHandle VoxelWorldViewComponent::spawnChunk( GameObjectManager& manager, const VoxelGameModeComponent& director, int32 chunkX, int32 chunkZ )
    {
        if ( _bPrefabInvalid == SW_TRUE )
            return GameObjectHandle{};
        GameObject* const          pObject = PrefabCache::spawnInScene( manager, _chunkPrefab.path(), SpawnLifetime::Derived, "VoxelChunk" );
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
        pMesh->setZeroOriginPosition( float3{ static_cast<float32>( chunkX * kVoxelChunkSize ), 0.0f, static_cast<float32>( chunkZ * kVoxelChunkSize ) } );
        pChunk->assignChunk( director.getOwner().getHandle(), chunkX, chunkZ );
        return pObject->getHandle();
    }

    void VoxelWorldViewComponent::updateMobViews( GameObjectManager& manager, const VoxelGameModeComponent& director )
    {
        const VoxelMobManager&  mobs    = director.getMobs();
        const vector<VoxelMob>& listMob = mobs.getMobs();
        _mobViews.beginCollect();
        for ( size_t index = 0; index < listMob.size(); ++index )
        {
            _mobViews.show( index, listMob[index]._spawnID );
        }
        _mobViews.endCollect();
        _mobViews.flush( getSpawnBudget(), manager, [this, &manager]( size_t, uint32 )
        {
            GameObject* const pObject = PrefabCache::spawnInScene( manager, _mobPrefab.path(), SpawnLifetime::Derived, "VoxelMob" );
            return pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
        } );
        const VoxelBodySettings& body = mobs.getRules()._body;
        const float3             scale{ body._halfWidth * 2.0f, body._height, body._halfWidth * 2.0f };
        for ( size_t index = 0; index < listMob.size(); ++index )
        {
            const float3 center = listMob[index]._body.getPosition() + float3{ 0.0f, body._height * 0.5f, 0.0f };
            placeRoot( manager, _mobViews.getSlots()[index]._object, AbsolutePosition{ center }, scale );
        }
    }

    void VoxelWorldViewComponent::updateCartView( GameObjectManager& manager, const VoxelGameModeComponent& director )
    {
        const VoxelRailCart& cart = director.getCart();
        _cartViews.beginCollect();
        if ( cart.isPlaced() )
            _cartViews.show( 0, 1u );
        _cartViews.endCollect();
        _cartViews.flush( getSpawnBudget(), manager, [this, &manager]( size_t, uint32 )
        {
            GameObject* const pObject = PrefabCache::spawnInScene( manager, _cartPrefab.path(), SpawnLifetime::Derived, "VoxelRailCart" );
            return pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
        } );
        if ( cart.isPlaced() == false )
            return;
        // 타는 사람의 눈을 가리지 않게 몸통은 낮게 그린다.
        const float3 scale{ VoxelRailCart::kHalfWidth * 2.0f, VoxelRailCart::kHeight * 0.5f, VoxelRailCart::kHalfWidth * 2.0f };
        const float3 center = cart.getPosition() + float3{ 0.0f, scale._y * 0.5f, 0.0f };
        placeRoot( manager, _cartViews.getSlots()[0]._object, AbsolutePosition{ center }, scale );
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
        const bool       bMaterialsReady = pOpaqueMaterial->getInitState() == AsyncLoadState::Ready && pWaterMaterial->getInitState() == AsyncLoadState::Ready;
        constexpr uint32 kGridBytes      = sizeof( float4 );
        (void)_atlasGate.update( *director.getWorld().getCatalog(), bMaterialsReady, static_cast<const float4*>( pOpaqueMaterial->getParameterData( "_atlasGrid", kGridBytes ) ),
                                 static_cast<const float4*>( pWaterMaterial->getParameterData( "_atlasGrid", kGridBytes ) ), pOpaque->getMaterialPath().c_str() ); // 결과는 `canDraw` 로 읽는다
    }

    VoxelChunkComponent* VoxelWorldViewComponent::findChunk( GameObjectManager& manager, GameObjectHandle object )
    {
        GameObject* const pObject = manager.resolveGameObject( object );
        return pObject != nullptr ? pObject->getComponent<VoxelChunkComponent>() : nullptr;
    }
} // namespace sw

#include "VoxelWorldViewComponent.cpp.gen.inl"
