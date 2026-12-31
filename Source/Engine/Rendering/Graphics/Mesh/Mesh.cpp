#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Spatial/PositionWelder.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetCache.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"

namespace sw
{
    namespace
    {
        /** @brief 강체 스킨 원본 표의 정책입니다(키: 원본의 내용 토큰. 표가 들고 있어 지운 원본의 주소가 새 원본의 키로 다시 쓰이지 않는다). 표는 에셋 매니저가 내장 캐시로 만들어 소유한다(`Mesh::getOrCreateRigidSkinSource`). */
        struct RigidSkinMeshCachePolicy
        {
            using KeyType                                    = IdentityToken;
            using ValueType                                  = Mesh;
            static constexpr const utf8*      kAssetTypeName = "RigidSkinMesh";
            static constexpr AssetCacheSource kSource        = AssetCacheSource::Built;
            static constexpr MemoryTag        kMemoryTag     = MemoryTag::Mesh;
        };

        /**
         * @struct MeshInternal
         * @brief `Mesh` 의 도우미입니다 — 인덱스 · 뼈 번호 · 구간 범위의 검사와 삼각형 넓이 합입니다.
         */
        struct MeshInternal
        {
            static constexpr uint32 kMatrixElementCount = 16;

            /** @brief 인덱스가 온전한 삼각형이고 번호가 모두 @p vertexCount 안인가입니다(LOD 0 · 낮은 단계 기하). */
            static bool isTriangleList( const vector<uint32>& listIndex, const uint32 vertexCount )
            {
                if ( listIndex.size() % 3 != 0 )
                    return false;
                for ( const uint32 index : listIndex )
                {
                    if ( index >= vertexCount )
                        return false;
                }
                return true;
            }

            /** @brief 뼈 번호가 모두 @p boneCount 안인가입니다(스킨 · 낮은 단계 스킨). */
            static bool areBoneIndicesInRange( const vector<MeshSkinVertex>& listSkin, const uint32 boneCount )
            {
                for ( const MeshSkinVertex& skin : listSkin )
                {
                    for ( const uint16 joint : skin._arrJoint )
                    {
                        if ( joint >= boneCount )
                            return false;
                    }
                }
                return true;
            }

            /** @brief 가중치를 준 관절 번호를 오름차순으로 모읍니다. */
            static vector<uint16> collectWeightedBones( const vector<MeshSkinVertex>& listSkin )
            {
                vector<uint8> listUsed; // 칸이 관절 번호 — 쓴 가장 큰 번호까지만 는다
                for ( const MeshSkinVertex& skin : listSkin )
                {
                    for ( uint32 slot = 0; slot < MeshSkinVertex::kMaxInfluence; ++slot )
                    {
                        if ( skin._arrWeight[slot] <= 0.0f )
                            continue;
                        const size_t joint = skin._arrJoint[slot];
                        if ( listUsed.size() <= joint )
                            listUsed.resize( joint + 1, SW_FALSE );
                        listUsed[joint] = SW_TRUE;
                    }
                }
                vector<uint16> listJoint;
                for ( size_t joint = 0; joint < listUsed.size(); ++joint )
                {
                    if ( listUsed[joint] == SW_TRUE )
                        listJoint.push_back( static_cast<uint16>( joint ) );
                }
                return listJoint;
            }

            /** @brief [@p first, +@p count) 가 @p indexCount 안의 온전한 삼각형인가입니다(구간 · 낮은 단계 구간 범위). */
            static bool isTriangleRange( const uint32 first, const uint32 count, const uint32 indexCount )
            {
                return first % 3 == 0 && count % 3 == 0 && ByteReader::isRangeInside( first, count, indexCount );
            }

            /** @brief 삼각형 넓이 합입니다(UV 밀도 · 평균 변 길이가 한 번의 순회로 함께 읽는다). */
            struct TriangleAreaSum
            {
                float64 _doubleArea{ 0.0 };   ///< 메시 공간 넓이 × 2 의 합
                float64 _doubleUVArea{ 0.0 }; ///< UV 넓이 × 2 의 합
                size_t  _triangleCount{ 0 };

                static TriangleAreaSum compute( const vector<MeshVertex>& listVertex, const vector<uint32>& listIndex )
                {
                    TriangleAreaSum sum;
                    for ( size_t index = 0; index + 2 < listIndex.size(); index += 3 )
                    {
                        const MeshVertex& v0 = listVertex[listIndex[index]];
                        const MeshVertex& v1 = listVertex[listIndex[index + 1]];
                        const MeshVertex& v2 = listVertex[listIndex[index + 2]];
                        const float3      p0 = v0.getPosition();
                        sum._doubleArea += static_cast<float64>( ( v1.getPosition() - p0 ).cross( v2.getPosition() - p0 ).getLength() );
                        const float2 uvEdge1 = v1.getUV() - v0.getUV();
                        const float2 uvEdge2 = v2.getUV() - v0.getUV();
                        sum._doubleUVArea += MathUtil::abs( static_cast<float64>( uvEdge1._x ) * uvEdge2._y - static_cast<float64>( uvEdge1._y ) * uvEdge2._x );
                        ++sum._triangleCount;
                    }
                    return sum;
                }

                /** @brief UV 밀도(`Mesh::getUVDensity`)입니다. 면적 가중이라 작은 삼각형 하나가 평균을 흔들지 않는다. UV 를 펼치지 않은 메시(모든 UV 가 한 점)는 텍스처를 읽지 않으므로 0 이다. */
                float32 toUVDensity() const { return _doubleUVArea <= 0.0 ? 0.0f : static_cast<float32>( MathUtil::sqrt( _doubleArea / _doubleUVArea ) ); }

                /** @brief 평균 넓이 정삼각형의 변(`Mesh::getMeanEdgeLength`)입니다. 정삼각형의 넓이 = √3 / 4 × 변² 를 넓이의 두 배로 풀면 변² = 두 배 넓이 × 2 / √3 이다. */
                float32 toMeanEdgeLength() const
                {
                    constexpr float64 kEdgeSquaredPerDoubleArea = 1.1547005383792515;
                    return _triangleCount == 0 ? 0.0f : static_cast<float32>( MathUtil::sqrt( _doubleArea / static_cast<float64>( _triangleCount ) * kEdgeSquaredPerDoubleArea ) );
                }
            };

            /** @brief @p listPoint 의 원소마다 @p getPosition 이 낸 자리의 경계입니다(`MeshBounds::compute` 둘의 몸통). */
            template <typename TPoint, typename TGetPosition>
            static MeshBounds computeBounds( const vector<TPoint>& listPoint, TGetPosition&& getPosition )
            {
                if ( listPoint.empty() )
                    return MeshBounds{};
                AABB box = AABB::empty();
                for ( const TPoint& point : listPoint )
                {
                    box = box.unionWith( getPosition( point ) );
                }
                const float3 center           = box.getCenter();
                float32      maxLengthSquared = 0.0f;
                for ( const TPoint& point : listPoint )
                {
                    maxLengthSquared = MathUtil::max( maxLengthSquared, ( getPosition( point ) - center ).getLengthSquared() );
                }
                return MeshBounds{ center, box._min, box._max, MathUtil::sqrt( maxLengthSquared ) };
            }
        };
    } // namespace

    SW_BUILT_IN_ASSET_CACHE( RigidSkinMeshCache, AssetCache<RigidSkinMeshCachePolicy> );

    MeshBounds MeshBounds::compute( const vector<MeshVertex>& listVertex )
    {
        return MeshInternal::computeBounds( listVertex, []( const MeshVertex& vertex )
        { return vertex.getPosition(); } );
    }

    MeshBounds MeshBounds::compute( const vector<float3>& listPosition, const float4x4& positionToMesh )
    {
        return MeshInternal::computeBounds( listPosition, [&positionToMesh]( const float3& position )
        { return float3::transform( position, positionToMesh ); } );
    }

    MeshWeldTable MeshWeldTable::make( const vector<MeshVertex>& listVertex, const vector<MeshMorphTarget>& listMorphTarget )
    {
        MeshWeldTable  table;
        PositionWelder welder;
        table._listVertexToWelded.reserve( listVertex.size() );
        for ( const MeshVertex& vertex : listVertex )
        {
            table._listVertexToWelded.push_back( welder.weld( vertex.getPosition() ) );
        }
        table.collectMorphFirstDeltas( welder.getPointCount(), listMorphTarget );
        return table;
    }

    void MeshWeldTable::collectMorphFirstDeltas( uint32 weldedCount, const vector<MeshMorphTarget>& listMorphTarget )
    {
        vector<uint8> listReached; // 형상 정점마다 이 타깃의 차이가 이미 닿았는가
        _listMorphFirstDelta.assign( listMorphTarget.size(), vector<uint32>{} );
        for ( size_t targetIndex = 0; targetIndex < listMorphTarget.size(); ++targetIndex )
        {
            const vector<MeshMorphTarget::Delta>& listDelta = listMorphTarget[targetIndex]._listDelta;
            listReached.assign( weldedCount, SW_FALSE );
            for ( size_t deltaIndex = 0; deltaIndex < listDelta.size(); ++deltaIndex )
            {
                if ( listDelta[deltaIndex]._vertexIndex >= _listVertexToWelded.size() )
                    continue; // 쓰는 파일의 틀린 번호는 읽기가 거절한다
                uint8& reached = listReached[_listVertexToWelded[listDelta[deltaIndex]._vertexIndex]];
                if ( reached == SW_TRUE )
                    continue;
                reached = SW_TRUE;
                _listMorphFirstDelta[targetIndex].push_back( static_cast<uint32>( deltaIndex ) );
            }
        }
    }

    void Mesh::inheritWeldTable( const Mesh& source, const vector<uint32>& listNewIndex )
    {
        _weldTable                             = MeshWeldTable{};
        const vector<uint32>& listSourceWelded = source._weldTable._listVertexToWelded;
        if ( listSourceWelded.empty() )
            return;
        SW_ASSERT( listNewIndex.size() == listSourceWelded.size() );
        vector<uint32> listVertexToWelded( getVertexCount(), constant::InvalidIndex::kUint32 );
        for ( size_t sourceVertex = 0; sourceVertex < listNewIndex.size(); ++sourceVertex )
        {
            if ( listNewIndex[sourceVertex] != constant::InvalidIndex::kUint32 )
                listVertexToWelded[listNewIndex[sourceVertex]] = listSourceWelded[sourceVertex];
        }
        // 번호를 이 메시의 정점 순서로 처음 나온 차례로 다시 매긴다(`weldMesh` 가 그 순서에 기댄다). 원본 형상 번호는 원본 정점 수보다 작다.
        vector<uint32> listRenumber( listSourceWelded.size(), constant::InvalidIndex::kUint32 );
        uint32         weldedCount = 0;
        for ( uint32& welded : listVertexToWelded )
        {
            SW_ASSERT( welded != constant::InvalidIndex::kUint32 ); // 이 메시의 정점은 모두 원본에서 왔다
            if ( listRenumber[welded] == constant::InvalidIndex::kUint32 )
                listRenumber[welded] = weldedCount++;
            welded = listRenumber[welded];
        }
        _weldTable._listVertexToWelded = std::move( listVertexToWelded );
        _weldTable.collectMorphFirstDeltas( weldedCount, _listMorphTarget );
    }

    Mesh::CPUVertices::CPUVertices( MeshCPUAccess access, AssetID sourceAsset ) noexcept
        : _sourceAsset{ std::move( sourceAsset ) }
        , _sourceAssetHash{ _sourceAsset.isEmpty() ? 0u : Hash::compute( _sourceAsset.view(), TextCase::IgnoreCase ) }
        , _access{ access }
    {
    }

    void Mesh::CPUVertices::setVertices( vector<MeshVertex>&& listVertex )
    {
        _listVertex  = std::move( listVertex );
        _vertexCount = static_cast<uint32>( _listVertex.size() );
        _bHeld.store( SW_TRUE, std::memory_order_release );
    }

    void Mesh::CPUVertices::clearVertices()
    {
        _listVertex.clear();
        _vertexCount = 0;
    }

    void Mesh::CPUVertices::appendLODVertices( const vector<MeshVertex>& listVertex )
    {
        _listLODVertex.insert( _listLODVertex.end(), listVertex.begin(), listVertex.end() );
        _lodVertexCount = static_cast<uint32>( _listLODVertex.size() );
    }

    void Mesh::CPUVertices::clearLODVertices()
    {
        _listLODVertex.clear();
        _lodVertexCount = 0;
    }

    bool Mesh::CPUVertices::tryRetain()
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( isHeld() == false )
            return false;
        _access.store( MeshCPUAccess::Keep, std::memory_order_release );
        return true;
    }

    bool Mesh::CPUVertices::tryRetainFor( const utf8* pWhy )
    {
        if ( tryRetain() )
            return true;
        SW_LOG_ERROR_ID( "Mesh.CPUVerticesNeeded", "Mesh '%#': %# needs CPU vertices but the mesh already released them - request it with MeshCPUAccess::Keep", _sourceAsset.str(), pWhy );
        return false;
    }

    bool Mesh::CPUVertices::retain()
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( isHeld() == false && reload() == false )
            return false;
        _access.store( MeshCPUAccess::Keep, std::memory_order_release ); // 정점을 채운 뒤다 — 토큰을 얻은 스레드는 채운 정점을 본다
        return true;
    }

    bool Mesh::CPUVertices::ensureLoaded()
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        return isHeld() || reload();
    }

    void Mesh::CPUVertices::release()
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( getAccess() == MeshCPUAccess::Keep )
            return;
        _bHeld.store( SW_FALSE, std::memory_order_release );
        _listVertex    = vector<MeshVertex>{}; // 용량까지 놓는다
        _listLODVertex = vector<MeshVertex>{};
    }

    bool Mesh::CPUVertices::reload()
    {
        MeshAssetData data{};
        if ( MeshAssetFormat::loadFromAsset( _sourceAsset, data ) == false )
        {
            SW_LOG_ERROR_ID( "Mesh.CPUVerticesUnreadable", "Mesh '%#': the released CPU vertices could not be read again from the file", _sourceAsset.str() );
            return false;
        }
        vector<MeshVertex> listLODVertex;
        for ( MeshLODLevel& level : data._listLOD )
        {
            listLODVertex.insert( listLODVertex.end(), std::make_move_iterator( level._listVertex.begin() ), std::make_move_iterator( level._listVertex.end() ) );
        }
        if ( data._listVertex.size() != _vertexCount || listLODVertex.size() != _lodVertexCount )
        {
            SW_LOG_ERROR_ID( "Mesh.CPUVerticesChanged", "Mesh '%#': the file has %# + %# vertices but the loaded mesh has %# + %# - reload the mesh", _sourceAsset.str(), data._listVertex.size(),
                             listLODVertex.size(), _vertexCount, _lodVertexCount );
            return false;
        }
        _listVertex    = std::move( data._listVertex );
        _listLODVertex = std::move( listLODVertex );
        _bHeld.store( SW_TRUE, std::memory_order_release );
        return true;
    }

    void Mesh::LODChain::start( uint32 firstVertex, uint32 firstIndex )
    {
        clear();
        _nextVertex = firstVertex;
        _nextIndex  = firstIndex;
    }

    void Mesh::LODChain::clear()
    {
        _listLevel.clear();
        _listIndex.clear();
        _listSkinVertex.clear();
        _nextVertex = 0;
        _nextIndex  = 0;
    }

    bool Mesh::LODChain::tryAppend( MeshLODLevel& inoutLevel )
    {
        const uint32 vertexCount = static_cast<uint32>( inoutLevel._listVertex.size() );
        const uint32 indexCount  = static_cast<uint32>( inoutLevel._listIndex.size() );
        const bool   bTriangles  = vertexCount > 0 && indexCount > 0 && MeshInternal::isTriangleList( inoutLevel._listIndex, vertexCount );
        // 거친 단계일수록 오차가 작아지지 않아야 `selectLOD` 가 첫 초과에서 멈출 수 있다(임포트가 앞 단계 오차와의 최대를 적는다).
        const bool bThreshold = MathUtil::isFinite( inoutLevel._error ) && getLastError() <= inoutLevel._error;
        if ( bTriangles == false || bThreshold == false )
            return false;
        MeshLOD lod{ _nextIndex, indexCount, _nextVertex, vertexCount, inoutLevel._error, {}, MeshInternal::collectWeightedBones( inoutLevel._listSkinVertex ) };
        for ( const MeshLODSectionRange& range : inoutLevel._listSectionRange )
        {
            lod._listSectionRange.push_back( MeshLODSectionRange{ _nextIndex + range._firstIndex, range._indexCount } );
        }
        _listLevel.push_back( std::move( lod ) );
        // 단계의 번호는 그 단계 정점 안이다 — 정점 흐름 번호로 옮겨 싣는다(드로우의 baseVertex 가 0 이다).
        for ( const uint32 index : inoutLevel._listIndex )
        {
            _listIndex.push_back( _nextVertex + index );
        }
        _listSkinVertex.insert( _listSkinVertex.end(), std::make_move_iterator( inoutLevel._listSkinVertex.begin() ), std::make_move_iterator( inoutLevel._listSkinVertex.end() ) );
        _nextVertex += vertexCount;
        _nextIndex += indexCount;
        return true;
    }

    void Mesh::LODChain::clearSectionRanges()
    {
        for ( MeshLOD& lod : _listLevel )
        {
            lod._listSectionRange.clear();
        }
    }

    void Mesh::LODChain::bindToSingleBone( size_t lodVertexCount )
    {
        _listSkinVertex.assign( lodVertexCount, MeshSkinVertex{} ); // 기본 영향이 본 0 에 가중치 1 이다
        for ( MeshLOD& lod : _listLevel )
        {
            lod._listJoint.assign( 1u, uint16{ 0 } );
        }
    }

    // `FrameJob` 을 쓰지 않는다 — 월드 층이라 여기서 include 할 수 없고, 기다리는 스레드가 하나여야 한다(수집의 병렬 본문 여럿이 한 메시의 경계를 함께 읽는다).
    struct Mesh::DynamicGeometry::UpdateJob
    {
        static constexpr const utf8* kName = "Mesh.updateDynamicVertices";

        TaskGroupHandle                 _taskGroup{};
        shared_ptr<MeshDynamicVertices> _pTarget{};             ///< 정점을 채워 넘긴 벌. 워커가 탄젠트 · 경계를 구해 지금 벌로 끼운다
        const vector<uint32>*           _pListIndex{ nullptr }; ///< 첫 기하의 인덱스. 동적이 된 뒤 바뀌지 않으므로 빌려 읽는다
        MeshTangentBuilder::Scratch     _tangentScratch{};
        uint8                           _bComputeTangents{ SW_FALSE };
        atomic<uint8>                   _bRunning{ SW_FALSE }; ///< 넘긴 갱신이 아직 벌을 바꾸지 않았다. 워커가 맨 끝에 내린다
    };

    Mesh::DynamicGeometry::DynamicGeometry() = default;
    Mesh::DynamicGeometry::~DynamicGeometry()
    { wait(); }

    void Mesh::DynamicGeometry::wait() const
    {
        // 끝난 일이면 작업 풀을 찾지 않는다 — 엔진이 내려간 뒤 놓이는 메시도 이 길이다.
        if ( _job != nullptr && _job->_bRunning.load( std::memory_order_acquire ) == SW_TRUE )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().joinTaskGroup( _job->_taskGroup, UpdateJob::kName );
    }

    const shared_ptr<const MeshDynamicVertices>& Mesh::DynamicGeometry::getVertices() const
    {
        wait();
        return _pVertices;
    }

    void Mesh::DynamicGeometry::start( const vector<MeshVertex>& listVertex, const MeshBounds& bounds )
    {
        _job       = make_unique<UpdateJob>();
        _pVertices = sw::make_shared<MeshDynamicVertices>( MeshDynamicVertices{ listVertex, bounds, {}, {} } );
        _bActive   = SW_TRUE;
    }

    const shared_ptr<MeshDynamicVertices>& Mesh::DynamicGeometry::getOrCreateReusableVertices()
    {
        size_t slot = 0;
        while ( slot < _listReusableVertices.size() && _listReusableVertices[slot].use_count() != 1 )
        {
            ++slot;
        }
        if ( slot == _listReusableVertices.size() )
            _listReusableVertices.push_back( sw::make_shared<MeshDynamicVertices>() );
        // 이 목록만 쥐었으니 더 늘어날 수 없다. 렌더 스레드가 놓기 전에 읽은 것과 순서를 맞춘다(`SharedVectorPool` 과 같다).
        std::atomic_thread_fence( std::memory_order_acquire );
        return _listReusableVertices[slot];
    }

    void Mesh::DynamicGeometry::launchUpdate( const vector<MeshVertex>& listVertex, const vector<uint32>& listIndex, const bool bComputeTangents )
    {
        wait(); // 앞 갱신이 벌과 작업 목록을 쓴다
        _job->_pTarget              = getOrCreateReusableVertices();
        _job->_pTarget->_listVertex = listVertex;
        _job->_pTarget->_listSourcePosition.clear(); // 위치 갱신이 쓰던 벌일 수 있다
        _job->_pListIndex       = &listIndex;
        _job->_bComputeTangents = bComputeTangents ? SW_TRUE : SW_FALSE;
        _job->_bRunning.store( SW_TRUE, std::memory_order_relaxed ); // 제출이 앞 쓰기를 워커에 보인다
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
            TaskHandle     task        = taskManager.emplaceTask( UpdateJob::kName, SW_DELEGATE_METHOD( TaskDelegate, &DynamicGeometry::runUpdate, this ) );
            if ( task.isValid() )
            {
                taskManager.addToTaskGroup( _job->_taskGroup, task, UpdateJob::kName );
                task.submit();
                return;
            }
        }
        runUpdate(); // 작업 풀이 없거나(도구 · 테스트) 내려가는 중이다
    }

    void Mesh::DynamicGeometry::updatePositions( const vector<float3>& listPosition, const float4x4& sourceToMesh )
    {
        wait(); // 앞 갱신이 벌을 쓴다
        const shared_ptr<MeshDynamicVertices>& pVertices = getOrCreateReusableVertices();
        pVertices->_listVertex.clear(); // 정점 갱신이 쓰던 벌일 수 있다
        // 경계만은 CPU 가 구한다 — 게임 스레드의 컬링 · LOD · 레이 피킹이 같은 프레임에 읽는다(`Mesh::setDynamicPositions`).
        pVertices->_bounds             = MeshBounds::compute( listPosition, sourceToMesh );
        pVertices->_listSourcePosition = listPosition;
        pVertices->_sourceToMesh       = sourceToMesh;
        _pVertices                     = pVertices;
    }

    void Mesh::DynamicGeometry::runUpdate()
    {
        MeshDynamicVertices& vertices = *_job->_pTarget;
        if ( _job->_bComputeTangents == SW_TRUE )
            MeshTangentBuilder::computeTangentsAndReuseOrder( vertices._listVertex, *_job->_pListIndex, _job->_tangentScratch );
        vertices._bounds = MeshBounds::compute( vertices._listVertex );
        _pVertices       = std::move( _job->_pTarget );
        _job->_bRunning.store( SW_FALSE, std::memory_order_release ); // 맨 끝이다. 이 뒤로 메시를 만지지 않는다
    }

    Mesh::Mesh( const CreateKey&, MeshCPUAccess cpuAccess, AssetID sourceAsset ) noexcept
        : _cpuVertices{ cpuAccess, std::move( sourceAsset ) }
        , _renderData{ make_unique<MeshRenderData>( *this ) }
    {
    }

    Mesh::~Mesh() = default;

    const shared_ptr<const MeshDynamicVertices>& Mesh::getDynamicVertices() const
    {
        return _dynamic.getVertices();
    }

    bool Mesh::isSameContentList( const vector<Mesh*>& listMesh, const vector<IdentityToken>& listContentID )
    {
        // 주소가 아니라 내용 토큰을 본다 — 지워진 자리의 새 메시 · 정점을 바꾼 메시는 토큰이 다르다(토큰은 살아 있는 메시 하나의 것이다).
        if ( listContentID.size() != listMesh.size() )
            return false;
        for ( size_t index = 0; index < listMesh.size(); ++index )
        {
            const Mesh* pMesh = listMesh[index];
            if ( pMesh == nullptr || listContentID[index] != pMesh->_contentID )
                return false;
        }
        return true;
    }

    void Mesh::collectContentIDs( const vector<Mesh*>& listMesh, vector<IdentityToken>& outListContentID )
    {
        outListContentID.clear();
        for ( const Mesh* pMesh : listMesh )
        {
            outListContentID.push_back( pMesh != nullptr ? pMesh->_contentID : IdentityToken{} );
        }
    }

    Mesh::CPUView Mesh::getCPUView() const
    {
        if ( getCPUAccess() == MeshCPUAccess::Keep )
            return CPUView{ CreateKey{}, this };
        SW_LOG_ERROR_ID( "Mesh.CPUVerticesReleased", "Mesh '%#': CPU vertices were read from a mesh that releases them after upload - request it with MeshCPUAccess::Keep", getSourceAsset().str() );
        return CPUView{ CreateKey{}, nullptr };
    }

    bool Mesh::tryRetainCPUVertices()
    {
        return _cpuVertices.tryRetain();
    }

    bool Mesh::retainCPUVertices()
    {
        return _cpuVertices.retain();
    }

    const vector<MeshVertex>& Mesh::CPUView::getVertices() const
    {
        static const vector<MeshVertex> s_listEmpty;
        return _pMesh != nullptr ? _pMesh->_cpuVertices.getVertices() : s_listEmpty;
    }

    const vector<MeshVertex>& Mesh::CPUView::getCurrentVertices( vector<MeshVertex>& scratch ) const
    {
        const MeshDynamicVertices* const pDynamic = _pMesh != nullptr ? _pMesh->getDynamicVertices().get() : nullptr;
        if ( pDynamic == nullptr )
            return getVertices();
        if ( pDynamic->hasSourcePositions() == false )
            return pDynamic->_listVertex;
        scratch = getVertices();
        for ( size_t index = 0; index < scratch.size(); ++index )
        {
            const float3 position          = pDynamic->getVertexPosition( index );
            scratch[index]._arrPosition[0] = position._x;
            scratch[index]._arrPosition[1] = position._y;
            scratch[index]._arrPosition[2] = position._z;
        }
        return scratch;
    }

    const vector<MeshVertex>& Mesh::CPUView::getLODVertices() const
    {
        static const vector<MeshVertex> s_listEmpty;
        return _pMesh != nullptr ? _pMesh->_cpuVertices.getLODVertices() : s_listEmpty;
    }

    shared_ptr<Mesh> Mesh::create( MeshCPUAccess cpuAccess )
    {
        // 되읽을 파일이 없는 메시가 정점을 놓으면 장치가 바뀔 때 되살릴 수 없다.
        SW_LOG_ASSERT( cpuAccess == MeshCPUAccess::Keep, "A mesh without a source file cannot release its CPU vertices - use Mesh::createForAsset" );
        // Material 과 MaterialInstance 와 같은 규칙이다. 제어 블록(소멸 코드)이 Engine.dll 에 있어야
        // 게임 모듈이 만든 메시를 엔진이 마지막까지 보관할 수 있다. 도형을 채우는 것은 PrimitiveMeshBuilder 의 일이다.
        return sw::make_shared<Mesh>( CreateKey{}, cpuAccess, AssetID{} );
    }

    shared_ptr<Mesh> Mesh::createForAsset( const AssetID& sourceAsset, MeshCPUAccess cpuAccess )
    {
        SW_LOG_ASSERT( sourceAsset.isEmpty() == false, "A mesh asset needs its source id - it is read again after the CPU vertices are released" );
        return sw::make_shared<Mesh>( CreateKey{}, cpuAccess, sourceAsset );
    }

    shared_ptr<Mesh> Mesh::createFromAssetData( const AssetID& sourceAsset, MeshAssetData&& data, MeshCPUAccess cpuAccess )
    {
        shared_ptr<Mesh> loaded = createForAsset( sourceAsset, cpuAccess );
        // 구간 · LOD 가 정점과 맞지 않으면 파일이 깨진 것이다. 구간 · LOD 없는 메시로 두지 않고 읽기 실패로 알린다.
        if ( loaded->replaceContent( std::move( data ) ) == false )
            loaded = nullptr;
        return loaded;
    }

    bool Mesh::replaceContent( MeshAssetData&& data )
    {
        // 읽기가 인덱스 범위를 이미 봤다. 실패는 깨진 파일 하나뿐이고 아래 판정이 함께 진다. 스킨 · 모프가 있으면 메시가 저절로 `Keep` 이 된다.
        // 빈 스킨 · 모프도 넘긴다. 그래야 제자리 교체에서 옛 값이 지워진다.
        const bool bGeometry = setGeometryWithTangents( std::move( data._listVertex ), std::move( data._listIndex ) );
        const bool bSkin     = setSkin( std::move( data._listSkinVertex ), std::move( data._skinBinding ) );
        const bool bMorph    = setMorphTargets( std::move( data._listMorphTarget ) );
        _weldTable           = std::move( data._weldTable ); // 기하 · 모프 설정이 표를 비우므로 그 뒤에 건다
        setImpostor( data._impostor );
        return bGeometry && bSkin && bMorph && setSections( std::move( data._listSection ) ) && setLODs( std::move( data._listLOD ) );
    }

    shared_ptr<Mesh> Mesh::getOrCreateRigidSkinSource( const Mesh& source )
    {
        // 표는 에셋 매니저가 소유하는 내장 캐시다(내장 도형과 같은 길) — 함수 안 static 표였을 때는 프로세스 끝까지 살아, 다 쓴 원본의 make_shared 블록을
        // 만료된 weak_ptr 가 붙들어 종료 누수 보고에 찍혔다. 엔진 수명이면 종료와 재초기화가 다른 캐시와 같이 비운다.
        return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<AssetCache<RigidSkinMeshCachePolicy>>().getOrCreate( source._contentID, [&source]( const IdentityToken& )
        { return createRigidSkinSource( source ); } );
    }

    shared_ptr<Mesh> Mesh::createRigidSkinSource( const Mesh& source )
    {
        const vector<MeshVertex>& listSourceVertex = source._cpuVertices.getVertices();
        shared_ptr<Mesh>          rigid            = create( MeshCPUAccess::Keep );
        (void)rigid->setGeometryWithTangents( vector<MeshVertex>( listSourceVertex ), vector<uint32>( source._listIndex ) );
        // 기본 영향이 본 0 에 가중치 1 이다(`MeshSkinVertex`).
        (void)rigid->setSkin( vector<MeshSkinVertex>( listSourceVertex.size() ), MeshSkinBinding::makeIdentity( 1u ) ); // 정점마다 본 0 이라 맞는다
        (void)rigid->setMorphTargets( source._listMorphTarget );                                                        // 원본이 이미 검사를 지났다
        (void)rigid->setSections( source._listSection );                                                                // 원본이 이미 검사를 지났다
        // 단계도 따라온다 — 원본이 `setLODs` 검사를 지난 단계이고 정점 · 인덱스 수가 같아 그릴 흐름 번호가 그대로다. 스킨만 본 0 가중치 1 로 채운다.
        if ( source.getLODs().empty() == false )
        {
            rigid->_contentID = IdentityToken::make();
            rigid->_lods      = source._lods;
            rigid->_lods.bindToSingleBone( source._cpuVertices.getLODVertices().size() );
            rigid->_cpuVertices.appendLODVertices( source._cpuVertices.getLODVertices() );
        }
        return rigid;
    }

    void Mesh::setVertices( vector<MeshVertex>&& listVertex )
    {
        MeshTangentBuilder::computeTangents( listVertex );
        vector<uint32> listIndex = MeshTangentBuilder::makeTriangleListIndices( static_cast<uint32>( listVertex.size() ) );
        // 번호가 모두 정점 안이라 검사가 지지 않는다(마지막 덜 찬 삼각형은 인덱스가 없다).
        (void)setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) );
    }

    bool Mesh::setGeometry( vector<MeshVertex>&& listVertex, vector<uint32>&& listIndex )
    {
        MeshTangentBuilder::computeTangents( listVertex, listIndex );
        return setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) );
    }

    bool Mesh::setDynamicVertices( const vector<MeshVertex>& listVertex, vector<uint32>&& listFirstIndex )
    {
        const bool bFirst = isDynamic() == false;
        // 위상은 첫 호출이 정한다 — 인덱스를 주지 않으면 삼각형 목록이다. 뒤 갱신은 정점 수만 본다.
        const bool bIndexed       = listFirstIndex.empty() == false;
        const bool bBadTopology   = bFirst && ( bIndexed ? MeshInternal::isTriangleList( listFirstIndex, static_cast<uint32>( listVertex.size() ) ) == false : listVertex.size() % 3 != 0 );
        const bool bCountMismatch = bFirst == false && listVertex.size() != getVertexCount();
        // 놓을 수 있는 CPU 정점 · 스킨 메시는 동적이 될 수 없다 — 렌더 스레드가 LOD 0 정점을 읽고, 모프 풀의 스킨 표는 처음 정점에 맞춘 것이다.
        const bool bStaticOnly        = getCPUAccess() != MeshCPUAccess::Keep || _listSkinVertex.empty() == false;
        const bool bCannotTurnDynamic = bFirst && bStaticOnly;
        const bool bRefused           = listVertex.empty() || bBadTopology || bCountMismatch || bCannotTurnDynamic;
        if ( bRefused )
            return false;
        if ( bFirst )
        {
            // LOD 0 정점 · 인덱스는 여기서 한 번 만들고 다시 바꾸지 않는다 — 렌더 스레드가 읽는 값이다.
            // 탄젠트 방향은 모프 컴퓨트가 다시 구하므로, 손잡이 · 이음매 표시(w, 채우지 않은 정점은 0)를 받은 메시는 구하지 않는다.
            const bool bTangentGiven = bIndexed && _bGPUNormalRebuild != SW_FALSE && VectorUtil::allOf( listVertex, []( const MeshVertex& vertex )
            { return vertex._arrTangent[3] != 0.0f; } );
            if ( bTangentGiven )
                (void)setGeometryWithTangents( vector<MeshVertex>( listVertex ), std::move( listFirstIndex ) ); // 위에서 검사한 인덱스라 지지 않는다
            else if ( bIndexed )
                (void)setGeometry( vector<MeshVertex>( listVertex ), std::move( listFirstIndex ) ); // 위에서 검사한 인덱스라 지지 않는다
            else
                setVertices( vector<MeshVertex>( listVertex ) );
            _dynamic.start( _cpuVertices.getVertices(), _bounds );
            return true;
        }
        _dynamic.launchUpdate( listVertex, _listIndex, _bGPUNormalRebuild == SW_FALSE );
        return true;
    }

    bool Mesh::setDynamicPositions( const vector<float3>& listPosition, const float4x4& positionToMesh )
    {
        // 노멀을 GPU 가 구하지 않는 동적 메시는 정점 풀의 정점을 그대로 그린다 — 위치만 받으면 옛 모양이 그려진다.
        const bool bRefused = isGPUNormalRebuild() == false || listPosition.empty() || getVertexCount() % listPosition.size() != 0;
        if ( bRefused )
            return false;
        _dynamic.updatePositions( listPosition, positionToMesh );
        return true;
    }

    bool Mesh::setGeometryWithTangents( vector<MeshVertex>&& listVertex, vector<uint32>&& listIndex )
    {
        if ( rejectDynamicChange( "geometry" ) ) // 동적 메시의 기하는 `setDynamicVertices` 로만 바꾼다
            return false;
        _renderData->releaseBuffers();
        // 낮은 단계는 옛 LOD 0 에서 만든 것이다 — 정점이 바뀌면 맞지 않으므로 뗀다(읽기는 정점 뒤에 `setLODs` 로 다시 건다).
        clearLODs();
        _weldTable               = MeshWeldTable{};
        _contentID               = IdentityToken::make();
        const uint32 vertexCount = static_cast<uint32>( listVertex.size() );
        const bool   bValid      = MeshInternal::isTriangleList( listIndex, vertexCount );
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "Mesh.MeshIndicesOutOfRange", "Mesh indices (%#) are not whole triangles or name a vertex past %# - the mesh is empty", listIndex.size(), vertexCount );
            listVertex.clear();
            listIndex.clear();
        }
        // 스킨 · 모프는 정점 번호로, 구간은 인덱스 범위로 옛 기하를 가리킨다. 수가 바뀌면(실패로 비운 메시 포함) 범위 밖을 읽으므로 뗀다.
        // 수가 같으면 정점 값만 고친 갱신이라 둔다(번호 · 범위가 그대로 안이다).
        if ( listVertex.size() != getVertexCount() )
        {
            _listSkinVertex.clear();
            _skinBinding = MeshSkinBinding{};
            _listMorphTarget.clear();
        }
        if ( listIndex.size() != _listIndex.size() )
            _listSection.clear();
        if ( bValid )
            _cpuVertices.setVertices( std::move( listVertex ) );
        else
            _cpuVertices.clearVertices();
        _listIndex                                  = std::move( listIndex );
        const vector<MeshVertex>& listStoredVertex  = _cpuVertices.getVertices();
        _bounds                                     = MeshBounds::compute( listStoredVertex );
        const MeshInternal::TriangleAreaSum areaSum = MeshInternal::TriangleAreaSum::compute( listStoredVertex, _listIndex );
        _uvDensity                                  = areaSum.toUVDensity();
        _meanEdgeLength                             = areaSum.toMeanEdgeLength();
        return bValid;
    }

    void Mesh::setTriangleListWelded( vector<MeshVertex> listTriangleVertex )
    {
        MeshTangentBuilder::computeTangents( listTriangleVertex );
        vector<MeshVertex> listVertex;
        vector<uint32>     listIndex;
        MeshTangentBuilder::weldTriangleList( listTriangleVertex, listVertex, listIndex );
        (void)setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) ); // 번호는 방금 만든 고유 정점 안이다
    }

    void Mesh::clearLODs()
    {
        _lods.clear();
        _cpuVertices.clearLODVertices();
    }

    bool Mesh::rejectDynamicChange( const utf8* pWhat ) const
    {
        if ( isDynamic() == false )
            return false;
        SW_LOG_ERROR_ID( "Mesh.DynamicMeshRefusesChange", "Mesh '%#': %# cannot be set on a dynamic mesh (setDynamicVertices) - the mesh is unchanged", getSourceAsset().str(), pWhat );
        return true;
    }

    bool Mesh::setLODs( vector<MeshLODLevel> listLevel )
    {
        if ( rejectDynamicChange( "LODs" ) )
            return false;
        _renderData->releaseBuffers();
        clearLODs();
        _contentID = IdentityToken::make();
        if ( listLevel.empty() )
            return true;
        if ( _cpuVertices.isHeld() == false )
        {
            SW_LOG_ERROR_ID( "Mesh.MeshLODsNeedCPUVertices", "Mesh '%#': LODs were set after the CPU vertices were released - set the geometry again first - the mesh keeps LOD 0 only", getSourceAsset().str() );
            return false;
        }
        if ( _vertexAnimation != nullptr )
        {
            SW_LOG_ERROR_ID( "Mesh.MeshLODsNeedMesh", "Mesh LODs need a mesh without vertex animation - the mesh keeps LOD 0 only" );
            return false;
        }
        const bool bSkinned = hasSkin();
        _lods.start( getVertexCount(), getIndexCount() );
        for ( size_t levelIndex = 0; levelIndex < listLevel.size(); ++levelIndex )
        {
            MeshLODLevel& level       = listLevel[levelIndex];
            const uint32  vertexCount = static_cast<uint32>( level._listVertex.size() );
            const uint32  indexCount  = static_cast<uint32>( level._listIndex.size() );
            // 스킨드 메시의 단계는 정점마다 스킨이 있고 뼈 번호가 스켈레톤 안이어야 하며, 스킨 없는 메시의 단계는 스킨이 없어야 한다.
            const bool bSkinMatches = ( bSkinned ? level._listSkinVertex.size() == level._listVertex.size() : level._listSkinVertex.empty() ) &&
                                      MeshInternal::areBoneIndicesInRange( level._listSkinVertex, getSkinBoneCount() );
            // 구간 있는 메시의 단계는 구간마다 범위가 하나씩(LOD 0 구간 순서) 이 단계 인덱스 안의 온전한 삼각형이다.
            bool bSectionsMatch = level._listSectionRange.size() == _listSection.size();
            for ( size_t sectionIndex = 0; bSectionsMatch && sectionIndex < level._listSectionRange.size(); ++sectionIndex )
            {
                const MeshLODSectionRange& range = level._listSectionRange[sectionIndex];
                bSectionsMatch                   = MeshInternal::isTriangleRange( range._firstIndex, range._indexCount, indexCount );
            }
            if ( bSectionsMatch == false )
            {
                SW_LOG_ERROR_ID( "Mesh.MeshLODSectionRanges", "Mesh LOD %# has %# section ranges for %# sections, or a range that is not whole in-range triangles - the mesh keeps LOD 0 only",
                                 levelIndex + 1, static_cast<uint32>( level._listSectionRange.size() ), static_cast<uint32>( _listSection.size() ) );
                clearLODs();
                return false;
            }
            if ( bSkinMatches == false || _lods.tryAppend( level ) == false )
            {
                SW_LOG_ERROR_ID( "Mesh.MeshLODVerticesError",
                                 "Mesh LOD %# has %# vertices, %# indices and error %# - it needs whole in-range triangles, a finite error of at least %# and (skinned meshes) one in-range skin per vertex - the mesh keeps LOD 0 only",
                                 levelIndex + 1, vertexCount, indexCount, level._error, _lods.getLastError() );
                clearLODs();
                return false;
            }
            _cpuVertices.appendLODVertices( level._listVertex );
        }
        return true;
    }

    void Mesh::setImpostor( const MeshImpostor& impostor )
    {
        const bool bEmpty = impostor._framesPerAxis == 0u; // 빈 서술은 떼기다(임포스터 없는 `.mesh` 를 다시 읽었다)
        if ( bEmpty == false && impostor.isValid() == false )
        {
            SW_LOG_ERROR_ID( "Mesh.ImpostorInvalid", "Mesh '%#': impostor with %# frames per axis, %# px frames and radius %# is out of range - the mesh has no impostor", getSourceAsset().str(),
                             impostor._framesPerAxis, impostor._frameResolution, impostor._radius );
            _impostor = MeshImpostor{};
            return;
        }
        _impostor = bEmpty ? MeshImpostor{} : impostor;
    }

    bool MeshSkinBinding::hasSameBone( const MeshSkinBinding& other, size_t boneIndex ) const
    {
        for ( uint32 element = 0; element < MeshInternal::kMatrixElementCount; ++element )
        {
            if ( MathUtil::abs( _listInverseBind[boneIndex].data()[element] - other._listInverseBind[boneIndex].data()[element] ) > MathUtil::kCoarseEpsilon )
                return false;
        }
        return true;
    }

    bool MeshSkinBinding::hasSameLayout( const MeshSkinBinding& other ) const
    {
        const bool bSameLayout = _layoutHash == other._layoutHash || _layoutHash == kAnyLayout || other._layoutHash == kAnyLayout;
        return bSameLayout && _listInverseBind.size() == other._listInverseBind.size();
    }

    expected<vector<float4x4>> MeshSkinBinding::makeRebindMatrices( const MeshSkinBinding& target ) const
    {
        if ( target.getBoneCount() != getBoneCount() )
            return unexpected( Error{ Error::Type::InvalidArgument, "the bind poses have different bone counts - rebinding needs one matrix per bone of both" } );
        expected<vector<float4x4>> listRebind{ std::in_place, _listInverseBind.size() };
        for ( size_t boneIndex = 0; boneIndex < _listInverseBind.size(); ++boneIndex )
        {
            ( *listRebind )[boneIndex] = _listInverseBind[boneIndex] * target._listInverseBind[boneIndex].inverse();
        }
        return listRebind;
    }

    void MeshSkinBinding::skinVertex( const vector<float4x4>& listMatrix, const MeshSkinVertex& skin, MeshVertex& inoutVertex )
    {
        const float3 position = inoutVertex.getPosition();
        const float3 normal   = inoutVertex.getNormal();
        float3       movedPosition{};
        float3       movedNormal{};
        float32      weightSum = 0.0f;
        for ( uint32 influence = 0; influence < MeshSkinVertex::kMaxInfluence; ++influence )
        {
            const float32 weight = skin._arrWeight[influence];
            if ( weight <= 0.0f || skin._arrJoint[influence] >= listMatrix.size() )
                continue;
            const float4x4& matrix = listMatrix[skin._arrJoint[influence]];
            movedPosition += float3::transform( position, matrix ) * weight;
            movedNormal += float3::transformVector( normal, matrix ) * weight;
            weightSum += weight;
        }
        if ( weightSum <= 0.0f )
            return;
        movedPosition = movedPosition * ( 1.0f / weightSum );
        movedNormal   = movedNormal.normalizedOr( normal, MathUtil::kEpsilon );
        inoutVertex.setPosition( movedPosition );
        inoutVertex.setNormal( movedNormal );
    }

    bool MeshSkinBinding::matches( const MeshSkinBinding& other ) const
    {
        if ( hasSameLayout( other ) == false )
            return false;
        for ( size_t boneIndex = 0; boneIndex < _listInverseBind.size(); ++boneIndex )
        {
            if ( hasSameBone( other, boneIndex ) == false )
                return false;
        }
        return true;
    }

    bool MeshSkinBinding::matchesForVertices( const MeshSkinBinding& other, const vector<MeshSkinVertex>& listSkin ) const
    {
        if ( hasSameLayout( other ) == false )
            return false;
        vector<uint8> listChecked( _listInverseBind.size(), SW_FALSE );
        for ( const MeshSkinVertex& skin : listSkin )
        {
            for ( uint32 influence = 0; influence < MeshSkinVertex::kMaxInfluence; ++influence )
            {
                const size_t boneIndex    = skin._arrJoint[influence];
                const bool   bBoneSkipped = boneIndex >= listChecked.size() || listChecked[boneIndex] != SW_FALSE;
                if ( skin._arrWeight[influence] <= 0.0f || bBoneSkipped )
                    continue;
                if ( hasSameBone( other, boneIndex ) == false )
                    return false;
                listChecked[boneIndex] = SW_TRUE;
            }
        }
        return true;
    }

    bool Mesh::setSkin( vector<MeshSkinVertex> listSkinVertex, MeshSkinBinding skinBinding )
    {
        if ( rejectDynamicChange( "a skin" ) )
            return false;
        _renderData->releaseBuffers(); // 프록시가 스킨 원본도 든다
        // 낮은 단계는 옛 스킨(뼈 번호 · 있고 없음)에 맞춘 것이다 — 스킨을 바꾸면 뗀다(읽기는 스킨 뒤에 `setLODs` 로 다시 건다).
        clearLODs();
        _contentID = IdentityToken::make();
        _listSkinVertex.clear();
        _skinBinding = MeshSkinBinding{};
        if ( listSkinVertex.empty() )
            return true;
        const uint32 boneCount = skinBinding.getBoneCount();
        const bool   bMatches  = boneCount > 0 && listSkinVertex.size() == getVertexCount() && MeshInternal::areBoneIndicesInRange( listSkinVertex, boneCount );
        if ( bMatches == false )
        {
            SW_LOG_ERROR_ID( "Mesh.MeshSkinMismatch", "Mesh '%#': skin has %# vertices for %# mesh vertices and %# bones, or a joint past the bones - the mesh has no skin", getSourceAsset().str(),
                             static_cast<uint32>( listSkinVertex.size() ), getVertexCount(), boneCount );
            return false;
        }
        if ( _cpuVertices.tryRetainFor( "skinning" ) == false ) // 렌더 프록시가 휴지 자세를 CPU 정점에서 올린다
            return false;
        _listSkinVertex = std::move( listSkinVertex );
        _skinBinding    = std::move( skinBinding );
        return true;
    }

    bool Mesh::setSections( vector<MeshSection> listSection )
    {
        const uint32 indexCount = getIndexCount();
        if ( getLODs().empty() == false )
        {
            // 단계의 구간 범위는 지금 구간 순서를 따른다(`setLODs`). 구간이 비면 범위도 함께 비워 `MeshLOD::findSectionRange` 가 "범위 없음" 을 낸다.
            _listSection.clear();
            _lods.clearSectionRanges();
            if ( listSection.empty() )
                return true;
            SW_LOG_ERROR_ID( "Mesh.MeshLODsSectionsNot", "Mesh has LODs - set the sections first, then the LODs with their section ranges (setLODs) - the mesh has no sections" );
            return false;
        }
        for ( size_t index = 0; index < listSection.size(); ++index )
        {
            const MeshSection& section = listSection[index];
            bool               bUnique = section._name.empty() == false && section._personVisibility < MeshViewVisibility::Count;
            for ( size_t other = 0; bUnique && other < index; ++other )
            {
                bUnique = listSection[other]._name != section._name;
            }
            const bool bValidSection = MeshInternal::isTriangleRange( section._firstIndex, section._indexCount, indexCount ) && bUnique;
            if ( bValidSection == false )
            {
                SW_LOG_ERROR_ID( "Mesh.MeshSectionDoesNot", "Mesh section '%#' [%#, +%#) does not fit %# indices, is not whole triangles, or repeats a name - the mesh has no sections", section._name.c_str(),
                                 section._firstIndex, section._indexCount, indexCount );
                _listSection.clear();
                return false;
            }
        }
        if ( listSection.empty() == false )
            discardUpload(); // 깊이 전용 인덱스는 구간 안에서만 순서를 바꾼 것이다 — 새 경계로 다시 짓는다
        _listSection = std::move( listSection );
        return true;
    }

    optional<uint32> Mesh::findSectionIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&MeshSection::_name, uint32>( _listSection, name );
    }

    bool Mesh::setMorphTargets( vector<MeshMorphTarget> listTarget )
    {
        _renderData->releaseBuffers(); // 스킨 메시의 프록시는 모프 차이도 든다
        _contentID = IdentityToken::make();
        _weldTable = MeshWeldTable{};
        _listMorphTarget.clear();
        if ( listTarget.empty() )
            return true;
        for ( const MeshMorphTarget& target : listTarget )
        {
            for ( const MeshMorphTarget::Delta& delta : target._listDelta )
            {
                if ( delta._vertexIndex < getVertexCount() )
                    continue;
                SW_LOG_ERROR_ID( "Mesh.MeshMorphDeltaOutOfRange", "Mesh '%#': morph target '%#' moves vertex %# of %# - the mesh has no morph targets", getSourceAsset().str(), target._name.c_str(),
                                 delta._vertexIndex, getVertexCount() );
                return false;
            }
        }
        if ( _cpuVertices.tryRetainFor( "a morph target" ) == false )
            return false;
        _listMorphTarget = std::move( listTarget );
        return true;
    }

    optional<uint32> Mesh::findMorphTargetIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&MeshMorphTarget::_name, uint32>( _listMorphTarget, name );
    }

    void Mesh::setVertexAnimation( shared_ptr<const MeshVertexAnimation> animation )
    {
        _renderData->releaseBuffers(); // 깊이 전용 인덱스가 정점 애니메이션이 있는지에 달린다
        _vertexAnimation = std::move( animation );
        _contentID       = IdentityToken::make();
    }

    void Mesh::setGPUMorphEnabled( bool bEnabled )
    {
        // CPU 정점을 놓은 메시는 모프 풀에 휴지 자세를 올릴 수 없다 — 오류를 남기고 꺼 둔다.
        const uint8 value = bEnabled && _cpuVertices.tryRetainFor( "GPU morphing" ) ? SW_TRUE : SW_FALSE;
        if ( value == _bGPUMorph )
            return;
        discardUpload(); // GPU 가 옮기는 정점은 깊이 전용 인덱스에서 합치지 않는다 — 다시 짓는다
        _bGPUMorph = value;
    }

    void Mesh::discardUpload()
    {
        if ( _renderData->isRHIValid() == false )
            return;
        _renderData->releaseBuffers();
        _contentID = IdentityToken::make();
    }

    void Mesh::enableGPUNormalRebuild()
    {
        setGPUMorphEnabled( true );
        _bGPUNormalRebuild = _bGPUMorph;
    }

    void Mesh::setGPUDeformProgram( const vector<float4>& listProgram )
    {
        // 사본은 잠금 밖에서 만든다 - 렌더 스레드가 잠금을 오래 기다리지 않게 한다
        shared_ptr<const vector<float4>> program = listProgram.empty() ? nullptr : sw::make_shared<const vector<float4>>( listProgram );
        {
            scoped_lock<mutex> lock{ _deformProgramMutex };
            _deformProgram = std::move( program );
        }
        _deformProgramGeneration.fetch_add( 1u, std::memory_order_acq_rel );
    }

    shared_ptr<const vector<float4>> Mesh::getGPUDeformProgram() const
    {
        scoped_lock<mutex> lock{ _deformProgramMutex };
        return _deformProgram;
    }

    void Mesh::setVertexFormat( MeshVertexFormat format )
    {
        if ( _vertexFormat == format )
            return;
        _vertexFormat = format;
        _contentID    = IdentityToken::make(); // 정점 풀이 다른 형식의 풀로 옮겨 다시 올린다
    }

    uint32 Mesh::getAttributeStreamOffset() const
    {
        return RHIMeshVertexStreams::computeAttributeOffset( getDrawVertexCount() );
    }
} // namespace sw
