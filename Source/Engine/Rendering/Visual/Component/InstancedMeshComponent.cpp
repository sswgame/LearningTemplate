#include "pch.h"

#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /**
     * @struct InstancedMeshComponent::MergeBuild
     * @brief 부품 메시들을 합쳐 대리 메시 하나로 짓는 일입니다. 게임 스레드가 입력을 채워 내고 끝나면 배치가 가져간다(`loadMergedMesh`).
     * @details 부품 수백 개의 정점 옮기기 · 탄젠트 · GPU 버퍼가 셀을 올린 프레임에 몰리지 않게 워커가 한다. 버려도 태스크가 자기 참조를 쥐어 끝까지 돈다.
     */
    struct InstancedMeshComponent::MergeBuild
    {
        vector<HLODMeshPart>              _listPart{};
        vector<shared_ptr<Mesh>>          _listMesh{}; ///< `_listPart` 와 같은 자리의 메시. 얻지 못했으면 nullptr
        AsyncLoadResult<shared_ptr<Mesh>> _result{};   ///< 합친 메시. 합칠 부품이 하나도 없으면 `Failed`

        void run()
        {
            SW_PROFILE_SCOPE( "InstancedMesh.MergeBuild" );
            vector<MeshVertex> listVertex;
            vector<uint32>     listIndex;
            for ( size_t partIndex = 0; partIndex < _listPart.size(); ++partIndex )
            {
                const HLODMeshPart& part  = _listPart[partIndex];
                const Mesh* const   pMesh = _listMesh[partIndex].get();
                if ( pMesh != nullptr && appendPart( part, *pMesh, listVertex, listIndex ) )
                    continue;
                SW_LOG_WARNING_ID( "InstancedMeshComponent.PartNotMerged", "HLOD mesh part '%#' (section '%#') could not be read - it is left out of the merged mesh", part._meshID.path(),
                                   part._sectionName.c_str() );
            }
            _listMesh.clear(); // 합친 것은 사본이다 — 부품 메시를 쥐지 않는다
            if ( listIndex.empty() )
            {
                _result.publish( AsyncLoadState::Failed );
                return;
            }
            shared_ptr<Mesh> merged = Mesh::create( MeshCPUAccess::Keep );
            if ( merged->setGeometry( std::move( listVertex ), std::move( listIndex ) ) == false )
            {
                _result.publish( AsyncLoadState::Failed ); // 까닭은 메시가 남겼다
                return;
            }
            MeshCache::initRHIOnWorker( *merged );
            _result.getValueToFill() = std::move( merged );
            _result.publish( AsyncLoadState::Ready );
        }
    };

    InstancedMeshComponent::InstancedMeshComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _materialHandle{}
        , _pBatch{}
        , _meshLoad{}
        , _listPartLoad{}
        , _mergeBuild{}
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
        _mergeBuild.reset();
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->removeAssetWaiter( this );
        _pPrimitiveRegistry = nullptr;
        SceneComponent::onUnregister( manager );
    }

    void InstancedMeshComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        // 배치는 게임 스레드에서만 짓는다(머티리얼 캐시 · 프리미티브 레지스트리) — 비동기 씬 로드는 이 함수를 워커에서 부른다(폴리지와 같은 규칙).
        const TaskSubsystem*     pTaskManager   = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>(); // 선택: 작업 시스템 없는 호스트(테스트)는 한 스레드다
        const GameObjectManager* pManager       = findManager();
        const bool               bOffMainThread = pTaskManager != nullptr && pTaskManager->isMainThread() == false;
        if ( bOffMainThread && pManager != nullptr )
        {
            pManager->deferPostTickOnComponent( *this, []( InstancedMeshComponent& self )
            {
                self._mergeBuild.reset();
                self.rebuildBatch();
            } );
            return;
        }
        _mergeBuild.reset(); // 읽은 부품이 앞의 것과 다를 수 있다
        rebuildBatch();
    }

    void InstancedMeshComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        if ( propertyName == getActivePropertyName() )
        {
            if ( _pBatch != nullptr )
                _pBatch->markAllEntriesDirty();
            return;
        }
        if ( isBatchProperty( propertyName ) == false )
            return;
        _mergeBuild.reset(); // 바뀐 칸이 부품일 수 있다
        rebuildBatch();
    }

    bool InstancedMeshComponent::isBatchProperty( PropertyName propertyName ) const
    {
        // 이 형식이 제 손으로 밝힌 칸만 본다(SceneComponent 아래 기반 칸은 넣지 않는다).
        return StaticType()->findProperty( propertyName.get(), TypeInfo::Scope::Own ) != nullptr;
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

    void InstancedMeshComponent::setInstances( string_view meshID, string_view materialPath, const hashed_string& sectionName, vector<InstancedMeshTransform> listInstance )
    {
        _meshID       = meshID;
        _materialPath = materialPath;
        _sectionName  = sectionName;
        _listInstance = std::move( listInstance );
        rebuildBatch();
    }

    void InstancedMeshComponent::moveInstancesPadded( vector<InstancedMeshTransform> listInstance, size_t capacity )
    {
        InstancedMeshTransform hidden;
        hidden._scale = float3{ 0.0f, 0.0f, 0.0f };
        listInstance.resize( capacity, hidden );
        moveInstances( std::move( listInstance ) );
    }

    void InstancedMeshComponent::moveInstances( vector<InstancedMeshTransform> listInstance )
    {
        const bool bSameCount = listInstance.size() == _listInstance.size();
        _listInstance         = std::move( listInstance );
        if ( bSameCount )
            writeEntryWorlds(); // 배치가 아직 없으면(메시를 읽는 중) 도착 단계가 지금 목록으로 짓는다
        else
            rebuildBatch();
    }

    bool InstancedMeshComponent::tryComputeStreamingBounds( AABB& outBox ) const
    {
        const string&          meshID     = _meshID.path();
        const shared_ptr<Mesh> mesh       = MeshCache::loadAssetOrPrimitive( meshID, MeshCPUAccess::ReleaseAfterUpload );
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
        _materialHandle.reset();
    }

    bool InstancedMeshComponent::rebuildBatch()
    {
        releaseBatch();
        const bool bNothingToBatch = _pPrimitiveRegistry == nullptr || _listInstance.empty();
        if ( bNothingToBatch || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return false;
        // 메시는 워커가 읽는다 — 다 올 때까지 배치 없이 두고 씬 프레임의 도착 단계가 다시 짓는다(언리얼 ISM 도 메시가 스트리밍되기 전에는 그리지 않는다).
        shared_ptr<Mesh>     mesh;
        const AsyncLoadState arrival = loadMesh( mesh );
        if ( arrival == AsyncLoadState::Pending )
        {
            _pPrimitiveRegistry->addAssetWaiter( this, &InstancedMeshComponent::updateMeshLoadCompletion );
            return true;
        }
        if ( arrival == AsyncLoadState::Failed )
            return false;

        _materialHandle = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().acquire( _materialPath.path(), MaterialCache::AcquireMode::Draw );
        _pBatch         = make_unique<MeshInstanceBatch>( mesh, _materialHandle.get(), shared_ptr<MaterialInstance>{}, static_cast<uint32>( _listInstance.size() ), ProcessorType::CPU );
        _pBatch->setOwnerComponent( this, _renderFlags );
        _pBatch->setDrawSection( _sectionName );
        writeEntryWorlds();
        _pPrimitiveRegistry->addInstanceBatch( _pBatch.get() );
        return false;
    }

    bool InstancedMeshComponent::appendPart( const HLODMeshPart& part, const Mesh& mesh, vector<MeshVertex>& inoutListVertex, vector<uint32>& inoutListIndex )
    {
        const Mesh::CPUView       view            = mesh.getCPUView();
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
        vector<uint32> listRemap( static_cast<size_t>( baseVertexCount ) + listLODVertex.size(), constant::InvalidIndex::kUint32 );
        const size_t   firstOut = inoutListIndex.size();
        for ( uint32 offset = 0; offset < indexCount; ++offset )
        {
            const uint32 streamIndex = firstIndex + offset;
            const uint32 sourceIndex = streamIndex < baseIndexCount ? mesh.getIndices()[streamIndex] : mesh.getLODIndices()[streamIndex - baseIndexCount];
            uint32&      remapped    = listRemap[sourceIndex];
            if ( remapped == constant::InvalidIndex::kUint32 )
            {
                MeshVertex   vertex   = sourceIndex < baseVertexCount ? listVertex[sourceIndex] : listLODVertex[sourceIndex - baseVertexCount];
                const float3 position = float3::transform( vertex.getPosition(), matrix );
                const float3 normal   = float3::transformVector( vertex.getNormal(), normalMatrix ).normalized();
                vertex.setPosition( position );
                vertex.setNormal( normal );
                remapped = static_cast<uint32>( inoutListVertex.size() );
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
        const bool bMerging = _mergeBuild != nullptr && _mergeBuild->_result.getState() == AsyncLoadState::Pending;
        if ( bMerging || _meshLoad.isLoading() )
            return true;
        return ContainerUtil::containsIf( _listPartLoad, []( const MeshHandle& load )
        { return load.isLoading(); } );
    }

    AsyncLoadState InstancedMeshComponent::loadMergedMesh( shared_ptr<Mesh>& outMesh )
    {
        if ( _mergeBuild == nullptr && startMergeBuild() == false )
            return AsyncLoadState::Pending;
        const AsyncLoadState state = _mergeBuild->_result.getState();
        if ( state == AsyncLoadState::Pending )
            return state;
        outMesh = std::move( _mergeBuild->_result.getValue() );
        _mergeBuild.reset();
        return state;
    }

    bool InstancedMeshComponent::startMergeBuild()
    {
        // 부품마다 요청한다 — 이미 쥔 메시는 바로 오고, 하나라도 읽는 중이면 다 올 때까지 합치지 않는다(반쯤 빠진 대리를 그리지 않는다).
        // 앞서 받은 핸들은 새 핸들을 다 받은 뒤에 놓는다 — 캐시는 약한 참조라 먼저 놓으면 막 온 메시를 다시 읽는다.
        vector<MeshHandle> listLoad( _listPart.size() );
        for ( size_t partIndex = 0; partIndex < _listPart.size(); ++partIndex )
        {
            const string& meshID = _listPart[partIndex]._meshID.path();
            if ( MeshAssetFormat::isMeshAssetPath( meshID ) )
                listLoad[partIndex] = MeshCache::requestDrawnSource( meshID ); // 대리가 물러나면 셀이 같은 메시를 그린다
        }
        _listPartLoad = std::move( listLoad );
        if ( isMeshPending() )
            return false;

        const shared_ptr<MergeBuild> build = make_shared<MergeBuild>();
        build->_listPart                   = _listPart;
        for ( size_t partIndex = 0; partIndex < _listPart.size(); ++partIndex )
        {
            build->_listMesh.push_back( MeshCache::resolveRequested( _listPartLoad[partIndex], _listPart[partIndex]._meshID.path() ) );
        }
        _listPartLoad.clear(); // 이제 짓는 일이 부품 메시를 쥔다
        _mergeBuild = build;
        // 파일 메시를 읽으므로 로드 그룹에 넣는다. 핫 리로드가 메시를 제자리에서 바꾸기 전에 이 그룹을 기다린다. 결정적 실행은 낸 자리에서 끝난다.
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "InstancedMeshMerge", SW_DELEGATE_LAMBDA( TaskDelegate, [build]()
        { build->run(); } ) );
        return true;
    }

    AsyncLoadState InstancedMeshComponent::loadMesh( shared_ptr<Mesh>& outMesh )
    {
        if ( isMerged() )
            return loadMergedMesh( outMesh );
        const string& meshID = _meshID.path();
        _meshLoad            = MeshCache::requestAssetPath( meshID, MeshCPUAccess::ReleaseAfterUpload );
        if ( _meshLoad.isLoading() )
            return AsyncLoadState::Pending;
        outMesh = MeshCache::resolveRequested( _meshLoad, meshID );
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
            _pBatch->setWorld( index, makeLocalMatrix( _listInstance[index] ) * world );
            _pBatch->setLocalBoundsRadius( index, radius );
        }
    }

    bool InstancedMeshComponent::updateMeshLoadCompletion( Component& component, GameSeconds /*deltaTime*/ )
    {
        // 이 함수를 거는 것은 이 컴포넌트 자신뿐이다(`rebuildBatch`).
        InstancedMeshComponent& self = static_cast<InstancedMeshComponent&>( component );
        if ( self.isMeshPending() )
            return true;
        return self.rebuildBatch(); // 다시 묻지 않는다 — 그 사이 워커가 끝내면 배치 없이 기다리기를 놓는다
    }
} // namespace sw
