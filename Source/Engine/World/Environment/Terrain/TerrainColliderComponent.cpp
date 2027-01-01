#include "pch.h"

#include "Engine/World/Environment/Terrain/TerrainColliderComponent.h"

#include "Core/Log/LogOnce.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Environment/Terrain/TerrainMeshBuilder.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    /**
     * @brief 게임 스레드가 높이장에서 베낀 청크 하나의 높이 · 구멍입니다. 워커는 이 사본만 읽어 높이 쓰기 · 다시 읽기가 굽기를 기다리지 않습니다.
     * @details 점 · 인덱스는 워커가 만든다(`tryMakeMesh`) — 게임 스레드에 남는 것은 줄마다의 복사뿐이다.
     */
    struct TerrainColliderComponent::ChunkGeometry
    {
        vector<float32> _listHeight{}; ///< 청크의 샘플 (칸 + 1)²(행 우선). 범위 밖이면 비어 있다
        vector<uint8>   _listHole{};   ///< 청크의 칸마다 0 이 아니면 구멍. 지형에 구멍이 없으면 비어 있다
        float3          _origin{};
        float2          _cellSize{};
        uint32          _cellMinX{ 0 };
        uint32          _cellMinZ{ 0 };
        uint32          _cellCount{ 0 }; ///< 한 변의 칸 수
        uint32          _chunkIndex{ 0 };
        uint32          _generation{ 0 }; ///< 베낄 때의 청크 세대

        static ChunkGeometry capture( const TerrainHeightfield& heightfield, const TerrainChunkLayout& layout, uint32 chunkIndex, uint32 generation )
        {
            ChunkGeometry geometry;
            geometry._chunkIndex  = chunkIndex;
            geometry._generation  = generation;
            geometry._origin      = heightfield.getOrigin();
            geometry._cellSize    = heightfield.getCellSize();
            geometry._cellCount   = layout._chunkCells;
            geometry._cellMinX    = layout.getChunkX( chunkIndex ) * layout._chunkCells;
            geometry._cellMinZ    = layout.getChunkZ( chunkIndex ) * layout._chunkCells;
            const uint32 cellEndX = geometry._cellMinX + geometry._cellCount;
            const uint32 cellEndZ = geometry._cellMinZ + geometry._cellCount;
            const uint32 samples  = heightfield.getResolution();
            const bool   bInside  = heightfield.isValid() && cellEndX < samples && cellEndZ < samples;
            if ( geometry._cellCount == 0 || bInside == false )
                return geometry;

            const vector<float32>& listHeight = heightfield.getHeightSamples();
            const size_t           columns    = static_cast<size_t>( geometry._cellCount ) + 1; // 샘플 한 줄의 수
            geometry._listHeight.reserve( columns * columns );
            for ( uint32 sampleZ = geometry._cellMinZ; sampleZ <= cellEndZ; ++sampleZ )
            {
                const vector<float32>::const_iterator row = listHeight.begin() + static_cast<ptrdiff_t>( static_cast<size_t>( sampleZ ) * samples + geometry._cellMinX );
                geometry._listHeight.insert( geometry._listHeight.end(), row, row + static_cast<ptrdiff_t>( columns ) );
            }
            if ( heightfield.getHoleCells().empty() )
                return geometry;
            geometry._listHole.reserve( static_cast<size_t>( geometry._cellCount ) * geometry._cellCount );
            for ( uint32 cellZ = geometry._cellMinZ; cellZ < cellEndZ; ++cellZ )
            {
                for ( uint32 cellX = geometry._cellMinX; cellX < cellEndX; ++cellX )
                {
                    geometry._listHole.push_back( heightfield.isHoleCell( cellX, cellZ ) ? SW_TRUE : SW_FALSE );
                }
            }
            return geometry;
        }

        /**
         * @brief 청크를 삼각형 메시 셰이프(`PhysicsShapeType3D::TriangleMesh`)로 만듭니다. 렌더 메시(LOD 0)와 높이 질의(`tryGetHeightAt`)와 같은 삼각형입니다.
         * @details 점은 그 청크의 샘플만이고 샘플 (0, 0) 기준의 로컬 위치다(바디는 `getOrigin()` 에 둔다). 셀은 대각선 (x, z)–(x+1, z+1) 로 나눈
         *          삼각형 둘이며, 구멍 셀은 삼각형을 내지 않는다. 감김은 `(b−a)×(c−a)` 가 위(+Y)를 향한다(Jolt · Recast 가 같은 식으로 앞면을 정한다).
         *          Jolt `HeightFieldShape` 는 구멍을 샘플 단위로만 받아 이웃 셀까지 뚫리므로, 셀 단위 구멍을 정확히 옮기는 이 메시를 쓴다.
         * @return 청크가 범위 밖이거나 모두 구멍이면 false 이고 @p outShape 는 비어 있습니다.
         */
        bool tryMakeMesh( PhysicsShapeDesc3D& outShape ) const
        {
            outShape       = PhysicsShapeDesc3D{};
            outShape._type = PhysicsShapeType3D::TriangleMesh;
            if ( _listHeight.empty() )
                return false;

            const uint32 columns = _cellCount + 1;
            outShape._listPoint.reserve( _listHeight.size() );
            for ( uint32 row = 0; row < columns; ++row )
            {
                for ( uint32 column = 0; column < columns; ++column )
                {
                    // 월드 자리를 거쳐 원점을 뺀다 — 이웃 청크가 나눠 갖는 샘플이 같은 값이고 `getSamplePosition` 과 어긋나지 않는다.
                    const float3 world{ _origin._x + static_cast<float32>( _cellMinX + column ) * _cellSize._x, _listHeight[static_cast<size_t>( row ) * columns + column],
                                        _origin._z + static_cast<float32>( _cellMinZ + row ) * _cellSize._y };
                    outShape._listPoint.push_back( world - _origin );
                }
            }

            outShape._listIndex.reserve( static_cast<size_t>( _cellCount ) * _cellCount * 6 );
            for ( uint32 row = 0; row < _cellCount; ++row )
            {
                for ( uint32 column = 0; column < _cellCount; ++column )
                {
                    const bool bHole = _listHole.empty() == false && _listHole[static_cast<size_t>( row ) * _cellCount + column] != SW_FALSE;
                    if ( bHole )
                        continue;
                    // a = (x, z), b = (x+1, z), c = (x, z+1), d = (x+1, z+1). 대각선 a–d 로 나눠 (a, d, b) · (a, c, d) — 둘 다 (b−a)×(c−a) 가 +Y 다.
                    const uint32 a = row * columns + column;
                    const uint32 b = a + 1;
                    const uint32 c = a + columns;
                    const uint32 d = c + 1;
                    outShape._listIndex.push_back( a );
                    outShape._listIndex.push_back( d );
                    outShape._listIndex.push_back( b );
                    outShape._listIndex.push_back( a );
                    outShape._listIndex.push_back( c );
                    outShape._listIndex.push_back( d );
                }
            }
            if ( outShape._listIndex.empty() )
            {
                outShape._listPoint.clear();
                return false;
            }
            return true;
        }
    };

    /** @brief 구운 청크 셰이프 하나입니다. */
    struct TerrainColliderComponent::ChunkShape
    {
        shared_ptr<const MeshCollisionAsset> _pMesh{}; ///< 모두 구멍이거나 점이 쓸 수 없는 값이면 nullptr
        uint32                               _chunkIndex{ 0 };
        uint32                               _generation{ 0 };
        uint32                               _triangleCount{ 0 }; ///< 0 이면 모두 구멍이라 바디가 없다

        /** @brief @p geometry 의 삼각 메시를 만들어 굽습니다. 워커 여럿이 나란히 부릅니다(읽는 것은 제 청크의 사본, 쓰는 것은 돌려주는 값뿐). */
        static ChunkShape cook( const ChunkGeometry& geometry )
        {
            ChunkShape shape;
            shape._chunkIndex = geometry._chunkIndex;
            shape._generation = geometry._generation;
            PhysicsShapeDesc3D source;
            if ( geometry.tryMakeMesh( source ) == false )
                return shape;
            shape._triangleCount = static_cast<uint32>( source._listIndex.size() / 3 );
            // 점 검사는 바디 만들기의 공통 입구와 같다(구운 셰이프에는 점 칸이 없어 거기서는 보지 못한다). 틀리면 메시 없이 두어 셰이프 만들기가 실패한다.
            if ( PhysicsBodyDesc3D::validateShapes( span<const PhysicsShapeDesc3D>{ &source, 1 } ) )
                shape._pMesh = make_shared<const MeshCollisionAsset>( MeshCollisionAsset::makeTriangleMesh( source._listPoint, source._listIndex ) );
            return shape;
        }
    };

    /**
     * @brief 프레임을 넘겨 굽고 거는 청크 셰이프 묶음입니다. 한 번에 하나만 돌고, 도는 사이 낡은 청크는 다음 묶음이 굽습니다.
     * @details 구운 셰이프를 물리 셰이프로 되살리는 일은 프레임 예산만큼씩 나누고(`_listPrepared`), 바디에는 묶음이 다 준비된 프레임에 한꺼번에 건다 —
     *          묶음은 한 순간의 높이라 일부만 걸면 이웃 청크의 경계가 어긋나 그 틈으로 물체가 빠진다.
     */
    struct TerrainColliderComponent::CollisionBuild
    {
        using Input  = vector<ChunkGeometry>;
        using Output = vector<ChunkShape>;

        SnapshotFrameJob<Input, Output> _job{ "TerrainColliderCook", &CollisionBuild::cook };
        const Output*                   _pListCooked{ nullptr }; ///< 거둔 묶음(`_job` 의 출력). 준비 중이 아니면 nullptr
        vector<PhysicsShapeHandle>      _listPrepared{};         ///< `_pListCooked` 차례로 준비한 셰이프. 모두 구멍이거나 실패한 청크는 무효 핸들

        /** @brief 준비한 셰이프 핸들을 놓습니다. 바디에 건 셰이프는 바디가 붙들어 산다. */
        void releasePrepared( IPhysicsScene3D& scene )
        {
            for ( const PhysicsShapeHandle& shape : _listPrepared )
            {
                if ( shape.isValid() )
                    scene.destroyShape( shape );
            }
            _listPrepared.clear();
        }

        static void cook( const Input& listGeometry, Output& outListShape )
        {
            outListShape.clear();
            outListShape.reserve( listGeometry.size() );
            for ( const ChunkGeometry& geometry : listGeometry )
            {
                outListShape.push_back( ChunkShape::cook( geometry ) );
            }
        }
    };

    TerrainColliderComponent::TerrainColliderComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Body }
        , _listBody{}
        , _listBuiltGeneration{}
        , _pBuild{}
        , _listTriangleCount{}
        , _triangleCount{ 0 }
    {
    }

    TerrainColliderComponent::~TerrainColliderComponent() = default;

    void TerrainColliderComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&TerrainColliderComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
    }

    void TerrainColliderComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        SW_PROFILE_SCOPE( "GT.TerrainCollider.onPhysicsFrameBegin" );
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            return;
        }
        IPhysicsScene3D* pScene = physics.getScene3D();
        if ( pScene == nullptr )
            return;
        if ( consumeRebuild() )
            releasePhysics( physics );
        (void)consumeTeleport(); // 지형은 오너의 순간이동이 아니라 다시 읽기(세대)로 옮겨 간다

        const TerrainComponent* pTerrain = getOwner().getComponent<TerrainComponent>();
        if ( pTerrain == nullptr || pTerrain->getHeightfield().isValid() == false )
        {
            releasePhysics( physics );
            return;
        }
        // 청크 배치가 바뀌었으면(다시 읽기로 해상도 · 청크 크기가 달라짐) 모두 버리고 새로 만든다.
        const vector<uint32>& listGeneration = pTerrain->getChunkGenerations();
        if ( _listBody.size() != listGeneration.size() )
        {
            releasePhysics( physics );
            _listBody.resize( listGeneration.size() );
            _listBuiltGeneration.assign( listGeneration.size(), 0u );
            _listTriangleCount.assign( listGeneration.size(), 0u );
        }

        const TerrainHeightfield& heightfield = pTerrain->getHeightfield();
        const TerrainChunkLayout& layout      = pTerrain->getChunkLayout();
        const optional<uint8>     layer       = physics.resolveLayer( _layer );
        if ( layer.has_value() == false )
            return; // 청크 바디 없이 남는다 — 다음 물리 프레임이 다시 본다(`resolveLayer` 가 알렸다)
        PhysicsBodyDesc3D desc = makeChunkBodyDesc( *layer, heightfield.getOrigin() );
        bool              bBuiltAny{ false };
        bool              bFailed{ false };

        // 워커가 다 구운 묶음을 먼저 건다. 그 사이 결정적 실행으로 바뀌었으면 기다려 이 프레임에 끝낸다.
        const bool bBackground = FrameJob::isBackgroundAvailable();
        if ( _pBuild != nullptr )
        {
            const bool bCollect = _pBuild->_pListCooked == nullptr && ( bBackground == false || _pBuild->_job.isDone() );
            if ( bCollect )
                _pBuild->_pListCooked = _pBuild->_job.finish();
            if ( _pBuild->_pListCooked != nullptr )
                bBuiltAny = tryApplyBuild( *pScene, desc, listGeneration, bFailed );
        }

        // 넘긴 묶음을 아직 바디에 다 걸지 않았으면 새로 넘기지 않는다.
        const bool            bCanLaunch = _pBuild == nullptr || ( _pBuild->_pListCooked == nullptr && _pBuild->_job.getFrameJob()->isPending() == false );
        vector<ChunkGeometry> listNow;   // 지킬 옛 셰이프가 없는 청크 — 이 프레임에 굽는다
        vector<ChunkGeometry> listLater; // 옛 셰이프로 버티는 청크 — 워커가 굽는다
        for ( uint32 chunkIndex = 0; chunkIndex < listGeneration.size(); ++chunkIndex )
        {
            const PhysicsBodyHandle body      = _listBody[chunkIndex];
            const bool              bBodyGood = body.isValid() == false || pScene->isBodyValid( body ); // 모두 구멍인 청크는 바디 없이도 최신이다
            const bool              bUpToDate = _listBuiltGeneration[chunkIndex] != 0 && _listBuiltGeneration[chunkIndex] == listGeneration[chunkIndex];
            if ( bUpToDate && bBodyGood )
                continue;
            const bool bKeepsOldShape = bBackground && bBodyGood && _listBuiltGeneration[chunkIndex] != 0;
            if ( bKeepsOldShape && bCanLaunch == false )
                continue; // 앞 묶음이 끝난 뒤의 프레임이 넘긴다
            vector<ChunkGeometry>& listGeometry = bKeepsOldShape ? listLater : listNow;
            listGeometry.push_back( ChunkGeometry::capture( heightfield, layout, chunkIndex, listGeneration[chunkIndex] ) );
        }

        if ( listNow.empty() == false )
        {
            vector<ChunkShape> listShape( listNow.size() );
            EngineThreadAccess::parallelFor( span<ChunkShape>( listShape ), ParallelSchedule::byCost(), [&listNow]( uint32 index, ChunkShape& outShape )
            { outShape = ChunkShape::cook( listNow[index] ); } );
            for ( const ChunkShape& shape : listShape )
            {
                const PhysicsShapeHandle prepared = prepareChunkShape( *pScene, desc, shape );
                applyChunkShape( *pScene, desc, shape, prepared, bFailed );
                if ( prepared.isValid() )
                    pScene->destroyShape( prepared );
            }
            bBuiltAny = true;
        }
        if ( listLater.empty() == false )
        {
            if ( _pBuild == nullptr )
                _pBuild = make_unique<CollisionBuild>();
            _pBuild->_job.launchBackground( [&listLater]( CollisionBuild::Input& outInput, CollisionBuild::Output& )
            {
                outInput = std::move( listLater );
                return true;
            } );
        }

        const bool bNoSolidCell = bBuiltAny && _triangleCount == 0;
        if ( bNoSolidCell && bFailed == false )
            SW_LOG_WARNING_ID( "TerrainColliderComponent.TerrainColliderTerrainNo", "Terrain collider on '%#': the terrain has no solid cells", getOwnerName().c_str() );
    }

    bool TerrainColliderComponent::tryApplyBuild( IPhysicsScene3D& scene, PhysicsBodyDesc3D& desc, const vector<uint32>& listGeneration, bool& outFailed )
    {
        SW_PROFILE_SCOPE( "GT.TerrainCollider.applyBuild" );
        const vector<ChunkShape>&      listCooked   = *_pBuild->_pListCooked;
        vector<PhysicsShapeHandle>&    listPrepared = _pBuild->_listPrepared;
        const GameObjectManager* const pManager     = findManager();
        const bool                     bBudgeted    = pManager != nullptr && FrameJob::isBackgroundAvailable();
        const FrameTimeBudget          budget       = bBudgeted ? pManager->makeStartPieceBudget() : FrameTimeBudget{};
        while ( listPrepared.size() < listCooked.size() )
        {
            listPrepared.push_back( prepareChunkShape( scene, desc, listCooked[listPrepared.size()] ) );
            if ( budget.isExhausted() )
                break; // 하나는 늘 나아간다
        }
        if ( listPrepared.size() < listCooked.size() )
            return false; // 다음 물리 프레임이 잇는다 — 그때까지 바디는 모두 옛 셰이프다

        for ( size_t index = 0; index < listCooked.size(); ++index )
        {
            // 굽는 사이 또 쓴 청크도 건다(지금 바디보다 새 것이다) — 붓질이 이어지는 동안 충돌이 멈춰 있지 않는다. 남은 차이는 다음 묶음이 굽는다.
            // 그 사이 바디를 잃어 지금 높이로 이미 구운 청크는 옛 결과로 덮지 않는다.
            const uint32 chunkIndex = listCooked[index]._chunkIndex;
            if ( _listBuiltGeneration[chunkIndex] != listGeneration[chunkIndex] )
                applyChunkShape( scene, desc, listCooked[index], listPrepared[index], outFailed );
        }
        _pBuild->releasePrepared( scene );
        _pBuild->_pListCooked = nullptr;
        _pBuild->_job.reset(); // 사본 · 셰이프를 놓는다
        return true;
    }

    PhysicsShapeHandle TerrainColliderComponent::prepareChunkShape( IPhysicsScene3D& scene, PhysicsBodyDesc3D& desc, const ChunkShape& shape ) const
    {
        if ( shape._triangleCount == 0 )
            return PhysicsShapeHandle{};
        desc._listShape[0]._type       = PhysicsShapeType3D::TriangleMesh;
        desc._listShape[0]._pBuiltMesh = shape._pMesh;
        return scene.createShape( span<const PhysicsShapeDesc3D>{ desc._listShape.data(), desc._listShape.size() }, _material );
    }

    void TerrainColliderComponent::applyChunkShape( IPhysicsScene3D& scene, PhysicsBodyDesc3D& desc, const ChunkShape& shape, PhysicsShapeHandle prepared, bool& outFailed )
    {
        const uint32       chunkIndex = shape._chunkIndex;
        PhysicsBodyHandle& body       = _listBody[chunkIndex];
        _triangleCount -= _listTriangleCount[chunkIndex];
        _listTriangleCount[chunkIndex]   = 0;
        _listBuiltGeneration[chunkIndex] = shape._generation;
        _chunkBuildCount.add();

        const bool bSolid = shape._triangleCount > 0;
        // 높이를 고친 청크는 바디를 두고 셰이프만 간다 — 다시 만들면 그 청크에 서 있던 쌍마다 끝 → 시작이 난다(감사 S-4). 레이어 · 재질이 바뀌면
        // 속성 변경(`consumeRebuild`)이 바디를 먼저 놓아 이 길에 오지 않는다.
        const bool bReshaped = prepared.isValid() && body.isValid() && scene.isBodyValid( body ) && scene.setBodySharedShape( body, prepared, _material, 0.0f );
        if ( bReshaped )
        {
            scene.setBodyTransform( body, desc._position, desc._rotation ); // 다시 읽기로 원점이 옮겨졌을 수 있다
        }
        else
        {
            if ( body.isValid() )
                scene.destroyBody( body );
            desc._sharedShape = prepared;
            body              = prepared.isValid() ? scene.createBody( desc ) : PhysicsBodyHandle{};
        }
        if ( body.isValid() == false )
        {
            if ( bSolid )
            {
                outFailed                        = true;
                _listBuiltGeneration[chunkIndex] = 0; // 다음 물리 프레임이 다시 만든다
                SW_LOG_ERROR_ONCE_ID( "TerrainColliderComponent.ChunkBodyFailed", "Terrain collider on '%#': chunk %# body could not be created", getOwnerName().c_str(), chunkIndex );
            }
            return;
        }
        _listTriangleCount[chunkIndex] = shape._triangleCount;
        _triangleCount += shape._triangleCount;
    }

    PhysicsBodyDesc3D TerrainColliderComponent::makeChunkBodyDesc( const uint8 layer, const float3& origin ) const
    {
        PhysicsBodyDesc3D desc;
        desc._position = origin;
        desc._rotation = quaternion{};
        desc._userData = getOwner().getObjectID();
        desc._material = _material;
        desc._type     = PhysicsBodyType::Static;
        desc._layer    = layer;
        desc._listShape.resize( 1 );
        return desc;
    }

    void TerrainColliderComponent::appendStaticBodies3D( const ScenePhysicsSubsystem& physics, vector<PhysicsBodyDesc3D>& outListBody ) const
    {
        const TerrainComponent* pTerrain = getOwner().getComponent<TerrainComponent>();
        if ( pTerrain == nullptr || pTerrain->getHeightfield().isValid() == false )
            return;
        const TerrainHeightfield& heightfield = pTerrain->getHeightfield();
        const TerrainChunkLayout& layout      = pTerrain->getChunkLayout();
        const uint32              chunkCount  = layout.getChunkCount();
        const optional<uint8>     layer       = physics.resolveLayer( _layer );
        if ( layer.has_value() == false )
            return; // 프로필 이름이 없거나 틀렸다(`resolveLayer` 가 알렸다)
        PhysicsBodyDesc3D desc = makeChunkBodyDesc( *layer, heightfield.getOrigin() );
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            if ( ChunkGeometry::capture( heightfield, layout, chunkIndex, 0 ).tryMakeMesh( desc._listShape[0] ) )
                outListBody.push_back( desc );
        }
    }

    void TerrainColliderComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        IPhysicsScene3D* pScene = physics.findScene3D();
        if ( _pBuild != nullptr && pScene != nullptr )
            _pBuild->releasePrepared( *pScene );
        _pBuild.reset(); // 굽는 중이면 기다리고 버린다 — 놓은 바디에 걸 셰이프가 없다
        _triangleCount = 0;
        for ( PhysicsBodyHandle& body : _listBody )
        {
            if ( body.isValid() && pScene != nullptr )
                pScene->destroyBody( body );
            body = PhysicsBodyHandle{};
        }
        _listBuiltGeneration.assign( _listBuiltGeneration.size(), 0u );
        _listTriangleCount.assign( _listTriangleCount.size(), 0u );
    }
} // namespace sw
