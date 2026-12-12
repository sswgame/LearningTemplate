#include "pch.h"

#include "Engine/Visual/Component/InstancedMeshComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialCache.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Visual/MeshInstanceBatch.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    InstancedMeshComponent::InstancedMeshComponent()
        : _pBatch{}
        , _meshLoad{}
        , _listPartLoad{}
        , _pMaterial{ nullptr }
        , _acquiredMaterialPath{}
        , _pPrimitiveRegistry{ nullptr }
    {
    }

    InstancedMeshComponent::~InstancedMeshComponent()
    {
        releaseBatch();
    }

    float4x4 InstancedMeshComponent::makeLocalMatrix( const InstancedMeshTransform& transform )
    {
        return float4x4::makeScale( transform._scale ) * float4x4::makeFromYawPitchRoll( transform._rotation ) * float4x4::makeTranslation( transform._position );
    }

    void InstancedMeshComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _pPrimitiveRegistry = &manager.getPrimitiveRegistry();
        rebuildBatch();
    }

    void InstancedMeshComponent::onUnregister( GameObjectManager& manager )
    {
        releaseBatch();
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->removeAssetWaiter( this );
        _pPrimitiveRegistry = nullptr;
        SceneComponent::onUnregister( manager );
    }

    void InstancedMeshComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        // 배치는 게임 스레드에서만 짓는다(머티리얼 캐시 · 프리미티브 레지스트리) — 비동기 씬 로드는 이 함수를 워커에서 부른다(폴리지와 같은 규칙).
        const TaskSubsystem*     pTaskManager   = engine::findSubsystem<TaskSubsystem>(); // 선택: 작업 시스템 없는 호스트(테스트)는 한 스레드다
        GameObject*              pOwner         = getOwner();
        const GameObjectManager* pManager       = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const bool               bOffMainThread = pTaskManager != nullptr && pTaskManager->isMainThread() == false;
        if ( bOffMainThread && pManager != nullptr )
        {
            pManager->deferPostTickOnComponent( *this, []( InstancedMeshComponent& self )
            { self.rebuildBatch(); } );
            return;
        }
        rebuildBatch();
    }

    void InstancedMeshComponent::onPropertyChanged( hashed_string propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        if ( propertyName == getActivePropertyName() )
        {
            if ( _pBatch != nullptr )
                _pBatch->markAllEntriesDirty();
            return;
        }
        if ( isBatchProperty( propertyName ) )
            rebuildBatch();
    }

    bool InstancedMeshComponent::isBatchProperty( hashed_string propertyName ) const
    {
        // 이 형식이 제 손으로 밝힌 칸만 본다(SceneComponent 아래 기반 칸은 넣지 않는다).
        return StaticType()->findProperty( propertyName ) != nullptr;
    }

    void InstancedMeshComponent::onWorldTransformUpdated()
    {
        SceneComponent::onWorldTransformUpdated();
        writeEntryWorlds();
    }

    void InstancedMeshComponent::onOwnerActiveInHierarchyChanged()
    {
        SceneComponent::onOwnerActiveInHierarchyChanged();
        if ( _pBatch != nullptr )
            _pBatch->markAllEntriesDirty();
    }

    void InstancedMeshComponent::setInstances( string_view meshID, string_view materialPath, hashed_string sectionName, vector<InstancedMeshTransform> listInstance )
    {
        _meshID       = meshID;
        _materialPath = materialPath;
        _sectionName  = sectionName;
        _listInstance = std::move( listInstance );
        rebuildBatch();
    }

    bool InstancedMeshComponent::computeStreamingBounds( AABB& outBox ) const
    {
        const string&          meshID     = _meshID.path();
        const shared_ptr<Mesh> mesh       = MeshAssetFormat::isMeshAssetPath( meshID ) ? MeshCache::acquire( meshID, MeshCPUAccess::ReleaseAfterUpload ) : PrimitiveMeshBuilder::acquirePrimitive( meshID );
        const bool             bMeshEmpty = mesh == nullptr || mesh->getVertexCount() == 0;
        if ( bMeshEmpty || _listInstance.empty() )
            return false;
        const AABB     local{ mesh->getLocalBoundsMin(), mesh->getLocalBoundsMax() };
        const float4x4 world = getWorldMatrix();
        outBox               = AABB::empty();
        for ( const InstancedMeshTransform& transform : _listInstance )
        {
            outBox = outBox.unionWith( local.transformedBy( makeLocalMatrix( transform ) * world ) );
        }
        return true;
    }

    void InstancedMeshComponent::collectDrawnTransforms( vector<float4x4>& inoutListWorld ) const
    {
        const float4x4 world = getWorldMatrix();
        inoutListWorld.reserve( inoutListWorld.size() + _listInstance.size() );
        for ( const InstancedMeshTransform& transform : _listInstance )
        {
            inoutListWorld.push_back( makeLocalMatrix( transform ) * world );
        }
    }

    void InstancedMeshComponent::releaseBatch()
    {
        if ( _pBatch != nullptr && _pPrimitiveRegistry != nullptr )
        {
            PrimitiveBatch* const arrBatch[] = { _pBatch.get() };
            _pPrimitiveRegistry->removeInstanceBatches( vector_reference<PrimitiveBatch* const>( arrBatch, 1 ) );
        }
        _pBatch.reset();
        if ( _acquiredMaterialPath.empty() == false && engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().release( _acquiredMaterialPath.view() );
        _acquiredMaterialPath = hashed_string{};
        _pMaterial            = nullptr;
    }

    void InstancedMeshComponent::rebuildBatch()
    {
        releaseBatch();
        const bool bNothingToBatch = _pPrimitiveRegistry == nullptr || _listInstance.empty();
        if ( bNothingToBatch || engine::isEveryEngineSubsystemBound() == false )
            return;
        // 메시는 워커가 읽는다 — 다 올 때까지 배치 없이 두고 씬 프레임의 도착 단계가 다시 짓는다(언리얼 ISM 도 메시가 스트리밍되기 전에는 그리지 않는다).
        shared_ptr<Mesh>     mesh;
        const AsyncLoadState arrival = acquireMesh( mesh );
        if ( arrival == AsyncLoadState::Pending )
        {
            _pPrimitiveRegistry->addAssetWaiter( this, &InstancedMeshComponent::updateMeshArrival );
            return;
        }
        if ( arrival == AsyncLoadState::Failed )
            return;

        // 머티리얼은 메시 컴포넌트와 같은 규칙이다 — 빈 경로는 씬 기본, 없는 파일은 경고 뒤 씬 기본.
        const string& materialPath = _materialPath.path();
        if ( materialPath.empty() == false )
        {
            MaterialCache& cache = engine::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
            _pMaterial           = AssetIO::hasAsset( AssetID{ materialPath } ) ? cache.acquire( materialPath ) : nullptr;
            if ( _pMaterial != nullptr )
            {
                _acquiredMaterialPath = hashed_string( materialPath.c_str() );
                cache.requestInitialize( materialPath );
            }
            else
            {
                SW_LOG_WARNING_ID( "InstancedMeshComponent.MaterialNotAcquired", "Instanced mesh material '%#' could not be acquired - the scene default material is used", materialPath );
            }
        }

        _pBatch = make_unique<MeshInstanceBatch>( mesh, _pMaterial, shared_ptr<MaterialInstance>{}, static_cast<uint32>( _listInstance.size() ), ProcessorKind::CPU );
        _pBatch->setOwnerComponent( this, _renderFlags );
        _pBatch->setDrawSection( _sectionName );
        writeEntryWorlds();
        _pPrimitiveRegistry->addInstanceBatch( _pBatch.get() );
    }

    bool InstancedMeshComponent::appendPart( const HLODMeshPart& part, const Mesh& mesh, vector<MeshVertex>& inoutListVertex, vector<uint32>& inoutListIndex )
    {
        const MeshCPUView         view            = mesh.getCPUView();
        const vector<MeshVertex>& listVertex      = view.getVertices();
        const vector<MeshVertex>& listLODVertex   = view.getLODVertices();
        const uint32              baseIndexCount  = mesh.getIndexCount();
        const uint32              baseVertexCount = static_cast<uint32>( listVertex.size() );
        const MeshLOD*            pLOD            = mesh.getLODs().empty() ? nullptr : &mesh.getLODs().back();

        // 그릴 인덱스 흐름(LOD 0 뒤에 낮은 단계)에서 읽을 구간이다.
        uint32 firstIndex = pLOD != nullptr ? pLOD->_firstIndex : 0;
        uint32 indexCount = pLOD != nullptr ? pLOD->_indexCount : baseIndexCount;
        if ( part._sectionName.empty() == false )
        {
            const optional<uint32> section = mesh.findSectionIndex( part._sectionName );
            if ( section.has_value() == false )
                return false;
            const MeshLODSectionRange* pRange = pLOD != nullptr ? pLOD->findSectionRange( *section ) : nullptr;
            if ( pLOD != nullptr && pRange == nullptr )
                return false; // 단계에 이 구간의 범위가 없다 — LOD 0 범위로 바꿔 읽으면 단계 흐름이 아닌 곳을 합친다
            firstIndex = pRange != nullptr ? pRange->_firstIndex : mesh.getSections()[*section]._firstIndex;
            indexCount = pRange != nullptr ? pRange->_indexCount : mesh.getSections()[*section]._indexCount;
        }
        if ( baseVertexCount == 0 || indexCount < 3 )
            return false;

        InstancedMeshTransform transform;
        transform._position   = part._position;
        transform._rotation   = part._rotation;
        transform._scale      = part._scale;
        const float4x4 matrix = makeLocalMatrix( transform );
        // 노멀은 회전 × 스케일의 역이다(비균일 스케일에서 면에 수직으로 남는다).
        const float3   inverseScale{ part._scale._x != 0.0f ? 1.0f / part._scale._x : 0.0f, part._scale._y != 0.0f ? 1.0f / part._scale._y : 0.0f, part._scale._z != 0.0f ? 1.0f / part._scale._z : 0.0f };
        const float4x4 normalMatrix = float4x4::makeScale( inverseScale ) * float4x4::makeFromYawPitchRoll( part._rotation );
        const bool     bMirrored    = part._scale._x * part._scale._y * part._scale._z < 0.0f;

        // 쓰는 정점만 한 번씩 옮긴다(낮은 단계 · 구간 하나면 나머지는 쓰지 않는다).
        vector<uint32> listRemap( static_cast<size_t>( baseVertexCount ) + listLODVertex.size(), constant::invalid_index::kUint32 );
        const size_t   firstOut = inoutListIndex.size();
        for ( uint32 offset = 0; offset < indexCount; ++offset )
        {
            const uint32 streamIndex = firstIndex + offset;
            const uint32 sourceIndex = streamIndex < baseIndexCount ? mesh.getIndices()[streamIndex] : mesh.getLODIndices()[streamIndex - baseIndexCount];
            uint32&      remapped    = listRemap[sourceIndex];
            if ( remapped == constant::invalid_index::kUint32 )
            {
                MeshVertex   vertex    = sourceIndex < baseVertexCount ? listVertex[sourceIndex] : listLODVertex[sourceIndex - baseVertexCount];
                const float3 position  = float3::transform( float3{ vertex._arrPosition[0], vertex._arrPosition[1], vertex._arrPosition[2] }, matrix );
                const float3 normal    = float3::transformVector( float3{ vertex._arrNormal[0], vertex._arrNormal[1], vertex._arrNormal[2] }, normalMatrix ).normalize();
                vertex._arrPosition[0] = position._x;
                vertex._arrPosition[1] = position._y;
                vertex._arrPosition[2] = position._z;
                vertex._arrNormal[0]   = normal._x;
                vertex._arrNormal[1]   = normal._y;
                vertex._arrNormal[2]   = normal._z;
                remapped               = static_cast<uint32>( inoutListVertex.size() );
                inoutListVertex.push_back( vertex );
            }
            inoutListIndex.push_back( remapped );
        }
        if ( bMirrored )
        {
            for ( size_t index = firstOut; index + 2 < inoutListIndex.size(); index += 3 )
            {
                std::swap( inoutListIndex[index + 1], inoutListIndex[index + 2] );
            }
        }
        return true;
    }

    bool InstancedMeshComponent::isMeshPending() const
    {
        if ( _meshLoad.isLoading() )
            return true;
        for ( const MeshHandle& load : _listPartLoad )
        {
            if ( load.isLoading() )
                return true;
        }
        return false;
    }

    AsyncLoadState InstancedMeshComponent::acquireMergedMesh( shared_ptr<Mesh>& outMesh )
    {
        // 부품마다 요청한다 — 이미 쥔 메시는 바로 오고, 하나라도 읽는 중이면 다 올 때까지 합치지 않는다(반쯤 빠진 대리를 그리지 않는다).
        // 앞서 받은 핸들은 새 핸들을 다 받은 뒤에 놓는다 — 캐시는 약한 참조라 먼저 놓으면 막 온 메시를 다시 읽는다.
        vector<MeshHandle> listLoad( _listPart.size() );
        for ( size_t partIndex = 0; partIndex < _listPart.size(); ++partIndex )
        {
            const string& meshID = _listPart[partIndex]._meshID.path();
            if ( MeshAssetFormat::isMeshAssetPath( meshID ) )
                listLoad[partIndex] = MeshCache::request( meshID, MeshCPUAccess::Keep );
        }
        _listPartLoad = std::move( listLoad );
        if ( isMeshPending() )
            return AsyncLoadState::Pending;

        vector<MeshVertex> listVertex;
        vector<uint32>     listIndex;
        uint32             mergedCount = 0;
        for ( size_t partIndex = 0; partIndex < _listPart.size(); ++partIndex )
        {
            const HLODMeshPart& part   = _listPart[partIndex];
            const MeshHandle&   load   = _listPartLoad[partIndex];
            const bool          bAsset = MeshAssetFormat::isMeshAssetPath( part._meshID.path() );
            shared_ptr<Mesh>    mesh   = bAsset ? ( load.isValid() ? load.get() : nullptr ) : PrimitiveMeshBuilder::acquirePrimitive( part._meshID.path() );
            if ( mesh != nullptr && appendPart( part, *mesh, listVertex, listIndex ) )
            {
                ++mergedCount;
            }
            else
            {
                SW_LOG_WARNING_ID( "InstancedMeshComponent.PartNotMerged", "HLOD mesh part '%#' (section '%#') could not be read - it is left out of the merged mesh", part._meshID.path(),
                                   part._sectionName.c_str() );
            }
        }
        _listPartLoad.clear(); // 합친 것은 사본이다 — 부품 메시를 쥐지 않는다
        if ( mergedCount == 0 )
            return AsyncLoadState::Failed;
        shared_ptr<Mesh> merged = Mesh::create( MeshCPUAccess::Keep );
        if ( merged->setGeometry( std::move( listVertex ), std::move( listIndex ) ) == false )
            return AsyncLoadState::Failed; // 까닭은 메시가 남겼다
        outMesh = std::move( merged );
        return AsyncLoadState::Ready;
    }

    AsyncLoadState InstancedMeshComponent::acquireMesh( shared_ptr<Mesh>& outMesh )
    {
        if ( isMerged() )
            return acquireMergedMesh( outMesh );
        const string& meshID = _meshID.path();
        if ( MeshAssetFormat::isMeshAssetPath( meshID ) )
        {
            _meshLoad = MeshCache::request( meshID, MeshCPUAccess::ReleaseAfterUpload );
            if ( _meshLoad.isLoading() )
                return AsyncLoadState::Pending;
            outMesh = _meshLoad.isValid() ? _meshLoad.get() : nullptr;
        }
        else
        {
            _meshLoad = MeshHandle{};
            outMesh   = PrimitiveMeshBuilder::acquirePrimitive( meshID );
        }
        if ( outMesh != nullptr )
            return AsyncLoadState::Ready;
        SW_LOG_WARNING_ID( "InstancedMeshComponent.MeshNotAcquired", "Instanced mesh '%#' could not be acquired - its %# instances are not drawn", meshID, static_cast<uint32>( _listInstance.size() ) );
        return AsyncLoadState::Failed;
    }

    void InstancedMeshComponent::writeEntryWorlds()
    {
        if ( _pBatch == nullptr )
            return;
        const float4x4 world  = getWorldMatrix();
        const Mesh*    pMesh  = _pBatch->getRawMesh();
        const float32  radius = pMesh != nullptr ? pMesh->getBoundingRadius() + pMesh->getLocalBoundsCenter().getLength() : 0.0f; // 원점 둘레 반지름 — 항목 바운드는 원점 중심이다
        for ( uint32 index = 0; index < static_cast<uint32>( _listInstance.size() ); ++index )
        {
            const InstancedMeshTransform& transform = _listInstance[index];
            const float32                 maxScale  = MathUtil::max( MathUtil::abs( transform._scale._x ), MathUtil::max( MathUtil::abs( transform._scale._y ), MathUtil::abs( transform._scale._z ) ) );
            _pBatch->setWorld( index, makeLocalMatrix( transform ) * world );
            _pBatch->setBoundsRadius( index, radius * maxScale );
        }
    }

    bool InstancedMeshComponent::updateMeshArrival( Component& component, GameSeconds /*deltaTime*/ )
    {
        // 이 함수를 거는 것은 이 컴포넌트 자신뿐이다(`rebuildBatch`).
        InstancedMeshComponent& self = static_cast<InstancedMeshComponent&>( component );
        if ( self.isMeshPending() )
            return true;
        self.rebuildBatch();
        return self.isMeshPending();
    }
} // namespace sw
