#include "pch.h"

#include "Engine/World/Navigation/NavMeshGeometry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"

namespace sw
{
    namespace
    {
        struct NavMeshGeometryInternal
        {
            static constexpr int32 kBoxIndexCount = 36;

            /** @brief 색인 셀 수의 상한입니다. 넘으면 셀을 키웁니다. */
            static constexpr int64 kMaxIndexCellCount = 1 << 20;
            /** @brief 정점 번호가 담기는 정점 수의 상한입니다(번호가 uint32 다). */
            static constexpr uint64 kMaxVertexCount = 0xFFFFFFFFull;
            /** @brief 색인 셀이 타일을 나누는 비율과 가장 작은 셀(m)입니다(`computeIndexCellSize`). */
            static constexpr float32 kIndexCellPerTile = 0.25f;
            static constexpr float32 kMinIndexCellSize = 1.0f;
            /** @brief 셀에서 모은 삼각형 하나당 이만큼까지의 번호 구간은 정렬하지 않고 표시를 훑습니다(`collectTriangles`). 정렬은 삼각형마다 비교 십여 번이고 훑기는 번호마다 한 번이다. */
            static constexpr uint64 kMarkScanPerTriangle = 16;
            /** @brief 입력 해시를 나눠 재는 조각의 원소 수입니다. 조각 경계가 해시 값에 든다. */
            static constexpr uint32 kHashBlockSize = 4096;

            /** @brief @p base 개가 든 정점 목록에 @p addedCount 개를 더해도 uint32 번호로 짚을 수 있으면 true 입니다. 아니면 오류를 남기고 false 입니다. */
            static bool canIndexVertices( const size_t base, const uint64 addedCount )
            {
                if ( static_cast<uint64>( base ) + addedCount <= kMaxVertexCount )
                    return true;
                SW_LOG_ERROR_ID( "NavMeshGeometry.TooManyVertices", "Navmesh input of %# vertices would pass %# in total - the input is left out", addedCount, kMaxVertexCount );
                return false;
            }

            /** @brief @p pFirstPoint 부터 @p stride 바이트씩 건너 위치 @p count 개를 @p world 로 옮겨 @p pOutPoint 에 씁니다. */
            static void transformPoints( const void* pFirstPoint, const size_t count, const uint32 stride, const float4x4& world, float3* pOutPoint )
            {
                const uint8* pBytes = static_cast<const uint8*>( pFirstPoint );
                for ( size_t pointIndex = 0; pointIndex < count; ++pointIndex )
                {
                    float3 localPoint{};
                    Memory::copy( &localPoint, pBytes + pointIndex * stride, sizeof( float3 ) );
                    pOutPoint[pointIndex] = float3::transform( localPoint, world );
                }
            }

            /** @brief 점들의 경계를 @p outBounds 에 담고 처음 나온 비유한 점의 번호를 돌려줍니다. 모두 유한하면 @p count 입니다. */
            static size_t computeFiniteBounds( const float3* pPoint, const size_t count, AABB& outBounds )
            {
                outBounds = AABB::empty();
                for ( size_t pointIndex = 0; pointIndex < count; ++pointIndex )
                {
                    if ( pPoint[pointIndex].isFinite() == false )
                        return pointIndex;
                    outBounds = outBounds.unionWith( pPoint[pointIndex] );
                }
                return count;
            }

            /** @brief 점 수 @p pointCount 를 넘는 첫 번호의 자리입니다. 없으면 @p indexCount 입니다. */
            static uint32 findIndexOutOfRange( const uint32* pIndex, const uint32 indexCount, const uint32 pointCount )
            {
                uint32 indexIndex = 0;
                while ( indexIndex < indexCount && pIndex[indexIndex] < pointCount )
                {
                    ++indexIndex;
                }
                return indexIndex;
            }

            /** @brief 번호 @p indexCount 개(3 의 배수)를 @p baseVertex 만큼 밀어 쓰고 삼각형마다 @p area 를 적습니다. */
            static void writeTriangles( const uint32* pIndex, const uint32 indexCount, const uint32 baseVertex, const uint8 area, uint32* pOutIndex, uint8* pOutArea )
            {
                for ( uint32 indexIndex = 0; indexIndex < indexCount; ++indexIndex )
                {
                    pOutIndex[indexIndex] = baseVertex + pIndex[indexIndex];
                }
                Memory::set( pOutArea, area, indexCount / 3 );
            }

            /** @brief 점 @p count 개를 성분마다 섞습니다(-0 · NaN 정규화는 `Hasher::addValue` 가 맞춘다). */
            static void addPoints( Hasher& hasher, const float3* pPoint, const size_t count )
            {
                for ( size_t index = 0; index < count; ++index )
                {
                    hasher.add( pPoint[index] );
                }
            }

            /**
             * @brief 원소 @p count 개를 고정 크기 조각마다 `addRange( Hasher&, 시작, 개수 )` 로 재고, 조각 해시를 차례로 섞습니다.
             * @details 조각은 병렬로 재지만 경계가 원소 수로만 정해져 워커 수와 상관없이 같은 값이다.
             */
            template <typename AddRangeFn>
            static void addInBlocks( Hasher& hasher, const size_t count, const AddRangeFn& addRange )
            {
                vector<uint64> listBlockHash( MathUtil::divideAndRoundUp( count, static_cast<size_t>( kHashBlockSize ) ) );
                // 본문은 원소를 읽고 제 조각의 해시 칸에만 쓴다.
                EngineThreadAccess::parallelFor( span<uint64>( listBlockHash ), ParallelSchedule::byCost(), [count, &addRange]( uint32 blockIndex, uint64& outHash )
                {
                    const size_t begin = static_cast<size_t>( blockIndex ) * kHashBlockSize;
                    Hasher       blockHasher;
                    addRange( blockHasher, begin, MathUtil::min( count - begin, static_cast<size_t>( kHashBlockSize ) ) );
                    outHash = blockHasher.finish();
                } );
                hasher.add( static_cast<uint64>( count ) );
                for ( const uint64 blockHash : listBlockHash )
                {
                    hasher.add( blockHash );
                }
            }

            /** @brief 링크 하나를 필드마다 섞습니다(구조체의 채움 바이트는 값이 정해지지 않는다). */
            static void addLink( Hasher& hasher, const NavOffMeshLink& link )
            {
                addPoints( hasher, &link._start, 1 );
                addPoints( hasher, &link._end, 1 );
                hasher.add( link._radius );
                hasher.add( link._userID );
                hasher.add( link._area );
                hasher.add( link._bBidirectional );
            }

            /** @brief 삼각형 하나가 덮는 색인 셀 범위입니다(양 끝 포함). 초기값을 두지 않는다 — 삼각형 수만큼 잡고 병렬 본문이 모두 덮어쓴다(`resizeForOverwrite`). */
            struct CellRange
            {
                int32 _minX;
                int32 _minZ;
                int32 _maxX;
                int32 _maxZ;
            };

            /** @brief 셰이프 점들의 로컬 경계 상자의 반 크기와 중심을 구합니다. 점이 없으면 false 를 반환합니다. */
            static bool tryComputePointBox( span<const float3> listPoint, float3& outCenter, float3& outHalfExtents )
            {
                if ( listPoint.empty() )
                    return false;
                AABB box = AABB::empty();
                for ( const float3& point : listPoint )
                {
                    box = box.unionWith( point );
                }
                outCenter      = ( box._min + box._max ) * 0.5f;
                outHalfExtents = ( box._max - box._min ) * 0.5f;
                return true;
            }
        };
    } // namespace

    AABB NavConvexVolume::computeBounds() const
    {
        AABB bounds = AABB::empty();
        for ( const float3& point : _listPoint )
        {
            bounds._min = float3{ MathUtil::min( bounds._min._x, point._x ), _minY, MathUtil::min( bounds._min._z, point._z ) };
            bounds._max = float3{ MathUtil::max( bounds._max._x, point._x ), _maxY, MathUtil::max( bounds._max._z, point._z ) };
        }
        return bounds;
    }

    bool NavConvexVolume::isValid() const
    {
        bool bValid = _listPoint.size() >= 3 && MathUtil::isFinite( _minY ) && MathUtil::isFinite( _maxY ) && _minY <= _maxY;
        for ( size_t index = 0; bValid && index < _listPoint.size(); ++index )
        {
            bValid = _listPoint[index].isFinite();
        }
        return bValid;
    }

    AABB NavOffMeshLink::computeBounds() const
    {
        const float3 reach{ _radius, _radius, _radius };
        return AABB{ float3::min( _start, _end ) - reach, float3::max( _start, _end ) + reach };
    }

    NavMeshGeometry::NavMeshGeometry()
        : _listVertex{}
        , _listIndex{}
        , _listTriangleArea{}
        , _listLink{}
        , _listQueuedInput{}
        , _listQueuedMesh{}
        , _worldOrigin{}
        , _listCellStart{}
        , _listCellTriangle{}
        , _bounds{ AABB::empty() }
        , _indexOrigin{ 0.0f, 0.0f }
        , _indexCellSize{ 0.0f }
        , _indexGrid{}
    {
    }

    void NavMeshGeometry::clear()
    {
        _listVertex.clear();
        _listIndex.clear();
        _listTriangleArea.clear();
        _listLink.clear();
        _listQueuedInput.clear();
        _listQueuedMesh.clear();
        _listCellStart.clear();
        _listCellTriangle.clear();
        _bounds        = AABB::empty();
        _indexCellSize = 0.0f;
        _indexGrid     = GridTopology{};
    }

    void NavMeshGeometry::expandBounds( const float3& point )
    {
        _bounds = _bounds.unionWith( point );
    }

    bool NavMeshGeometry::commitVerticesFrom( const size_t base, const utf8* pWhat )
    {
        // 한 번 훑으며 유한한지 보고 경계를 따로 모은다. 거절하면 경계를 건드리지 않은 채 점만 되돌린다.
        AABB         addedBounds;
        const size_t addedCount = _listVertex.size() - base;
        const size_t badIndex   = NavMeshGeometryInternal::computeFiniteBounds( _listVertex.data() + base, addedCount, addedBounds );
        if ( badIndex < addedCount )
        {
            SW_LOG_ERROR_ID( "NavMeshGeometry.NonFiniteInput", "Navmesh input %# has a non-finite point (vertex %#) - the whole input is left out", pWhat, badIndex );
            _listVertex.resize( base );
            return false;
        }
        if ( addedBounds.isValid() )
            _bounds = _bounds.unionWith( addedBounds );
        return true;
    }

    // 정점 목록은 reserve 하지 않는다. 입력마다 `reserve( size() + n )` 하면 그 크기만큼만 잡아 입력 수에 대해 제곱으로 옮겨 쓴다(resize 는 두 배씩 자란다).
    bool NavMeshGeometry::appendPoints( const void* pFirstPoint, size_t pointCount, uint32 stride, const float4x4& world, const utf8* pWhat )
    {
        if ( NavMeshGeometryInternal::canIndexVertices( _listVertex.size(), pointCount ) == false )
            return false;
        // 정점마다가 아니라 행렬의 이동을 절대로 옮긴다. 원점을 옮긴 씬도 쿠킹(원점 0)과 같은 정점이 나와 타일의 입력 해시가 맞는다.
        const float4x4 absoluteWorld = _worldOrigin.isZero() ? world : _worldOrigin.toAbsolute( world );
        const size_t   base          = _listVertex.size();
        _listVertex.resize( base + pointCount );
        NavMeshGeometryInternal::transformPoints( pFirstPoint, pointCount, stride, absoluteWorld, _listVertex.data() + base );
        return commitVerticesFrom( base, pWhat );
    }

    bool NavMeshGeometry::addTrianglePoints( const void* pFirstPoint, uint32 pointCount, uint32 stride, const uint32* pIndex, uint32 indexCount, const float4x4& world, uint8 area )
    {
        const bool bInvalidTriangleInput = pFirstPoint == nullptr || pIndex == nullptr || pointCount == 0 || indexCount < 3 || stride < sizeof( float3 );
        if ( bInvalidTriangleInput )
            return false;
        const uint32 usedIndexCount = indexCount - indexCount % 3;
        const uint32 badIndex       = NavMeshGeometryInternal::findIndexOutOfRange( pIndex, usedIndexCount, pointCount );
        if ( badIndex < usedIndexCount )
        {
            SW_LOG_ERROR_ID( "NavMeshGeometry.IndexOutOfRange", "Navmesh triangle input index %# is %#, past its %# points - the whole input is left out", badIndex, pIndex[badIndex], pointCount );
            return false;
        }
        const uint32 base32 = static_cast<uint32>( _listVertex.size() );
        if ( appendPoints( pFirstPoint, pointCount, stride, world, "triangles" ) == false )
            return false;
        const size_t baseIndex    = _listIndex.size();
        const size_t baseTriangle = _listTriangleArea.size();
        _listIndex.resize( baseIndex + usedIndexCount );
        _listTriangleArea.resize( baseTriangle + usedIndexCount / 3 );
        NavMeshGeometryInternal::writeTriangles( pIndex, usedIndexCount, base32, area, _listIndex.data() + baseIndex, _listTriangleArea.data() + baseTriangle );
        return true;
    }

    void NavMeshGeometry::queueMesh( shared_ptr<const Mesh> mesh, const float4x4& world, uint8 area, const hashed_string& ownerName )
    {
        SW_ASSERT( mesh != nullptr && mesh->getCPUAccess() == MeshCPUAccess::Keep && mesh->isDynamic() == false );
        QueuedMesh& queued = _listQueuedMesh.emplace_back();
        queued._mesh       = std::move( mesh );
        queued._ownerName  = ownerName;
        queued._world      = world;
        queued._area       = area;
    }

    void NavMeshGeometry::resolveQueuedInputs()
    {
        /** @brief 메시 하나가 채울 자리와 결과입니다. 병렬 본문은 제 칸과 제 구간에만 쓴다. */
        struct MeshSlot
        {
            size_t _baseVertex{ 0 };
            size_t _baseIndex{ 0 };
            uint32 _indexCount{ 0 };
            AABB   _bounds{ AABB::empty() };
            bool   _bRejected{ false };
        };
        using Internal = NavMeshGeometryInternal;
        SW_PROFILE_SCOPE( "Nav.resolveInputs" );
        const vector<shared_ptr<const NavGeometryInput>> listInput = std::move( _listQueuedInput );
        _listQueuedInput                                           = vector<shared_ptr<const NavGeometryInput>>{};
        for ( const shared_ptr<const NavGeometryInput>& input : listInput )
        {
            input->addTo( *this );
        }
        if ( _listQueuedMesh.empty() )
            return;
        const vector<QueuedMesh> listQueued = std::move( _listQueuedMesh );
        _listQueuedMesh                     = vector<QueuedMesh>{};
        const size_t     baseVertex         = _listVertex.size();
        const size_t     baseIndex          = _listIndex.size();
        size_t           vertexCount        = baseVertex;
        size_t           indexCount         = baseIndex;
        vector<MeshSlot> listSlot( listQueued.size() );
        for ( size_t meshIndex = 0; meshIndex < listQueued.size(); ++meshIndex )
        {
            const Mesh& mesh = *listQueued[meshIndex]._mesh;
            MeshSlot&   slot = listSlot[meshIndex];
            slot._baseVertex = vertexCount;
            slot._baseIndex  = indexCount;
            slot._indexCount = static_cast<uint32>( mesh.getIndices().size() ) / 3 * 3;
            vertexCount += mesh.getCPUView().getVertices().size();
            indexCount += slot._indexCount;
        }
        bool bAllAdded = vertexCount <= Internal::kMaxVertexCount;
        if ( bAllAdded )
        {
            // 번호 · 영역은 본문이 모두 덮어쓰거나(거절되면) 통째로 되돌린다. 0 으로 채우면 새 쪽을 이 스레드가 혼자 처음 만진다. `float3` 는 생성자가 있어 `resize` 로 둔다.
            _listVertex.resize( vertexCount );
            VectorUtil::resizeForOverwrite( _listIndex, indexCount );
            VectorUtil::resizeForOverwrite( _listTriangleArea, indexCount / 3 );
            float3* const pOutVertex = _listVertex.data();
            uint32* const pOutIndex  = _listIndex.data();
            uint8* const  pOutArea   = _listTriangleArea.data();
            // 본문은 메시의 정점 · 번호(바뀌지 않는다)를 읽고, 세 배열의 제 구간과 제 칸에만 쓴다.
            EngineThreadAccess::parallelFor( span<MeshSlot>( listSlot ), ParallelSchedule::byCost(), [this, &listQueued, pOutVertex, pOutIndex, pOutArea]( uint32 meshIndex, MeshSlot& slot )
            {
                const QueuedMesh&         queued     = listQueued[meshIndex];
                const vector<MeshVertex>& listSource = queued._mesh->getCPUView().getVertices();
                const uint32*             pIndex     = queued._mesh->getIndices().data();
                const uint32              pointCount = static_cast<uint32>( listSource.size() );
                slot._bRejected                      = pointCount == 0 || slot._indexCount == 0 || Internal::findIndexOutOfRange( pIndex, slot._indexCount, pointCount ) < slot._indexCount;
                if ( slot._bRejected )
                    return;
                const float4x4 absoluteWorld = _worldOrigin.isZero() ? queued._world : _worldOrigin.toAbsolute( queued._world );
                float3* const  pPoint        = pOutVertex + slot._baseVertex;
                Internal::transformPoints( &listSource[0]._arrPosition[0], pointCount, sizeof( MeshVertex ), absoluteWorld, pPoint );
                slot._bRejected = Internal::computeFiniteBounds( pPoint, pointCount, slot._bounds ) < pointCount;
                Internal::writeTriangles( pIndex, slot._indexCount, static_cast<uint32>( slot._baseVertex ), queued._area, pOutIndex + slot._baseIndex, pOutArea + slot._baseIndex / 3 );
            } );
            for ( const MeshSlot& slot : listSlot )
            {
                bAllAdded = bAllAdded && slot._bRejected == false;
            }
        }
        if ( bAllAdded )
        {
            for ( const MeshSlot& slot : listSlot )
            {
                _bounds = _bounds.unionWith( slot._bounds );
            }
            return;
        }
        // 거절된 메시가 있다(깨진 콘텐츠). 모두 되돌리고 하나씩 더한다 — 까닭을 알리고 그 메시만 빼는 일은 `addTriangles` 가 안다.
        _listVertex.resize( baseVertex );
        _listIndex.resize( baseIndex );
        _listTriangleArea.resize( baseIndex / 3 );
        for ( const QueuedMesh& queued : listQueued )
        {
            const vector<uint32>& listIndex = queued._mesh->getIndices();
            if ( addTriangles( queued._mesh->getCPUView().getVertices(), listIndex.data(), static_cast<uint32>( listIndex.size() ), queued._world, queued._area ) == false )
                reportLeftOut( queued._ownerName.view(), "render mesh" );
        }
    }

    bool NavMeshGeometry::addTriangles( vector_reference<const MeshVertex> listVertex, const uint32* pIndex, uint32 indexCount, const float4x4& world, uint8 area )
    {
        const void* pFirstPoint = listVertex.empty() ? nullptr : static_cast<const void*>( &listVertex[0]._arrPosition[0] );
        return addTrianglePoints( pFirstPoint, static_cast<uint32>( listVertex.size() ), sizeof( MeshVertex ), pIndex, indexCount, world, area );
    }

    bool NavMeshGeometry::addTriangleList( vector_reference<const MeshVertex> listVertex, const float4x4& world, uint8 area )
    {
        if ( listVertex.size() < 3 )
            return false;
        const size_t usableCount = listVertex.size() - listVertex.size() % 3;
        const uint32 base32      = static_cast<uint32>( _listVertex.size() );
        if ( appendPoints( &listVertex[0]._arrPosition[0], usableCount, sizeof( MeshVertex ), world, "triangle list" ) == false )
            return false;
        const uint32 usable = static_cast<uint32>( usableCount ); // appendPoints 의 번호 상한 검사가 uint32 안을 보였다
        for ( uint32 vertexIndex = 0; vertexIndex < usable; vertexIndex += 3 )
        {
            _listIndex.push_back( base32 + vertexIndex );
            _listIndex.push_back( base32 + vertexIndex + 1 );
            _listIndex.push_back( base32 + vertexIndex + 2 );
            _listTriangleArea.push_back( area );
        }
        return true;
    }

    bool NavMeshGeometry::addBox( const float3& halfExtents, const float4x4& world, uint8 area )
    {
        const float3 arrCorner[8] = {
            float3{-halfExtents._x, -halfExtents._y, -halfExtents._z},
            float3{ halfExtents._x, -halfExtents._y, -halfExtents._z},
            float3{ halfExtents._x, -halfExtents._y,  halfExtents._z},
            float3{-halfExtents._x, -halfExtents._y,  halfExtents._z},
            float3{-halfExtents._x,  halfExtents._y, -halfExtents._z},
            float3{ halfExtents._x,  halfExtents._y, -halfExtents._z},
            float3{ halfExtents._x,  halfExtents._y,  halfExtents._z},
            float3{-halfExtents._x,  halfExtents._y,  halfExtents._z},
        };
        // 바깥을 보는 면이다(위에서 보아 시계 반대 방향이며, 윗면의 법선이 +Y 다). 베이크하는 쪽은 법선으로 경사를 측정한다.
        // 서식기를 끈다. 한 줄이 한 면이다.
        // clang-format off
        const uint32 arrIndex[NavMeshGeometryInternal::kBoxIndexCount] = {
            4, 7, 6, 4, 6, 5, // 위
            0, 1, 2, 0, 2, 3, // 아래
            0, 4, 5, 0, 5, 1, // -Z
            2, 6, 7, 2, 7, 3, // +Z
            3, 7, 4, 3, 4, 0, // -X
            1, 5, 6, 1, 6, 2, // +X
        };
        // clang-format on
        return addTrianglePoints( arrCorner, 8, sizeof( float3 ), arrIndex, NavMeshGeometryInternal::kBoxIndexCount, world, area );
    }

    bool NavMeshGeometry::addPhysicsShape( const PhysicsShapeDesc3D& shape, const float4x4& bodyWorld, uint8 area )
    {
        using Internal       = NavMeshGeometryInternal;
        const float4x4 local = float4x4::makeTrs( shape._localPosition, shape._localRotation, float3{ 1.0f, 1.0f, 1.0f } );
        const float4x4 world = local * bodyWorld;
        // 크기 칸의 도형(상자 · 구 · 캡슐)은 경계 상자로 넣는다 — 도형마다의 반 크기는 셰이프가 안다.
        const optional<float3> primitiveHalfExtents = shape.findPrimitiveHalfExtents();
        if ( primitiveHalfExtents.has_value() )
            return addBox( *primitiveHalfExtents, world, area );
        const PhysicsShapeDesc3D::Geometry geometry = shape.loadGeometry();
        if ( shape.isTriangleSurface() )
        {
            return addTrianglePoints( geometry._listPoint.data(), static_cast<uint32>( geometry._listPoint.size() ), sizeof( float3 ), geometry._listIndex.data(),
                                      static_cast<uint32>( geometry._listIndex.size() ), world, area );
        }
        // 볼록 껍질은 점들의 경계 상자로 넣는다.
        float3 center{};
        float3 halfExtents{};
        if ( Internal::tryComputePointBox( geometry._listPoint, center, halfExtents ) == false )
            return false;
        return addBox( halfExtents, float4x4::makeTrs( center, float3{}, float3{ 1.0f, 1.0f, 1.0f } ) * world, area );
    }

    bool NavMeshGeometry::addHeightfield( const float32* pHeight, uint32 resolution, const float3& origin, const float2& cellSize, const uint8* pHoleCell, uint8 area )
    {
        using Internal                 = NavMeshGeometryInternal;
        const bool bInvalidHeightfield = pHeight == nullptr || resolution < 2 || ( cellSize._x > 0.0f ) == false || ( cellSize._y > 0.0f ) == false;
        if ( bInvalidHeightfield )
            return false;
        // 샘플 수(해상도²)는 uint64 로 센다. uint32 곱은 해상도 65536 에서 넘쳐 번호가 다른 정점을 짚는다.
        const uint64 sampleCount = static_cast<uint64>( resolution ) * resolution;
        if ( Internal::canIndexVertices( _listVertex.size(), sampleCount ) == false )
            return false;
        const float3 absoluteOrigin = _worldOrigin.toAbsolute( origin );
        const size_t base           = _listVertex.size();
        const uint32 cellPerRow     = resolution - 1;
        // 지형 하나가 정점 수십만이다. 크기를 한 번에 잡고 제 칸에 바로 쓴다(`resize` 도 두 배씩 자라 입력 수에 제곱이 되지 않는다).
        // 본문은 높이(읽기)만 보고 제 정점 칸에만 쓴다.
        _listVertex.resize( base + static_cast<size_t>( sampleCount ) );
        EngineThreadAccess::parallelFor( span<float3>( _listVertex ).subspan( base, static_cast<size_t>( sampleCount ) ), ParallelSchedule::byCost(), [&]( uint32 sampleIndex, float3& outVertex )
        {
            outVertex = float3{ absoluteOrigin._x + static_cast<float32>( sampleIndex % resolution ) * cellSize._x, pHeight[sampleIndex],
                                absoluteOrigin._z + static_cast<float32>( sampleIndex / resolution ) * cellSize._y };
        } );
        if ( commitVerticesFrom( base, "heightfield" ) == false )
            return false;
        const uint32 base32    = static_cast<uint32>( base );
        const size_t cellCount = static_cast<size_t>( cellPerRow ) * cellPerRow;
        size_t       holeCount = 0;
        for ( size_t cellIndex = 0; pHoleCell != nullptr && cellIndex < cellCount; ++cellIndex )
        {
            holeCount += pHoleCell[cellIndex] != 0 ? 1u : 0u;
        }
        const size_t addedTriangleCount = ( cellCount - holeCount ) * 2;
        const size_t indexBase          = _listIndex.size();
        VectorUtil::resizeForOverwrite( _listIndex, indexBase + addedTriangleCount * 3 );
        _listTriangleArea.resize( _listTriangleArea.size() + addedTriangleCount, area );
        uint32* pIndex = _listIndex.data() + indexBase;
        // 윗면이 +Y 를 보게 감는다(addBox 의 윗면과 같은 순서) — 베이크하는 쪽이 법선으로 경사를 측정한다.
        for ( uint32 cellZ = 0; cellZ < cellPerRow; ++cellZ )
        {
            for ( uint32 cellX = 0; cellX < cellPerRow; ++cellX )
            {
                if ( pHoleCell != nullptr && pHoleCell[static_cast<size_t>( cellZ ) * cellPerRow + cellX] != 0 )
                    continue;
                const uint32 corner00 = base32 + cellZ * resolution + cellX;
                const uint32 corner10 = corner00 + 1;
                const uint32 corner01 = corner00 + resolution;
                const uint32 corner11 = corner01 + 1;
                pIndex[0]             = corner00;
                pIndex[1]             = corner01;
                pIndex[2]             = corner11;
                pIndex[3]             = corner00;
                pIndex[4]             = corner11;
                pIndex[5]             = corner10;
                pIndex += 6;
            }
        }
        return true;
    }

    bool NavMeshGeometry::addOffMeshLink( const NavOffMeshLink& link )
    {
        if ( ( link._radius > 0.0f ) == false )
            return false;
        NavOffMeshLink absoluteLink = link;
        absoluteLink._start         = _worldOrigin.toAbsolute( link._start );
        absoluteLink._end           = _worldOrigin.toAbsolute( link._end );
        const bool bEndsFinite      = absoluteLink._start.isFinite() && absoluteLink._end.isFinite();
        if ( bEndsFinite == false || MathUtil::isFinite( link._radius ) == false )
        {
            SW_LOG_ERROR_ID( "NavMeshGeometry.NonFiniteLink", "Navmesh off-mesh link %# has a non-finite end or radius - it is left out", link._userID );
            return false;
        }
        expandBounds( absoluteLink._start );
        expandBounds( absoluteLink._end );
        _listLink.push_back( absoluteLink );
        return true;
    }

    void NavMeshGeometry::reportLeftOut( string_view ownerName, const utf8* pWhat )
    {
        SW_LOG_ERROR_ONCE_FOR_ID( "NavMeshGeometry.InputLeftOut", ownerName, "Navmesh bake input from '%#' (%#) was left out", ownerName, pWhat );
    }

    float32 NavMeshGeometry::computeIndexCellSize( float32 tileWorldSize )
    {
        using Internal = NavMeshGeometryInternal;
        return MathUtil::max( Internal::kMinIndexCellSize, tileWorldSize * Internal::kIndexCellPerTile );
    }

    void NavMeshGeometry::rebuildSpatialIndex( float32 cellSize )
    {
        using Internal = NavMeshGeometryInternal;
        SW_ASSERT( hasQueuedInputs() == false );
        _listCellStart.clear();
        _listCellTriangle.clear();
        _indexGrid                = GridTopology{};
        const bool bCellSizeValid = cellSize > 0.0f && MathUtil::isFinite( cellSize );
        if ( isEmpty() || bCellSizeValid == false )
            return;
        const float32 spanX = _bounds._max._x - _bounds._min._x;
        const float32 spanZ = _bounds._max._z - _bounds._min._z;
        // 입력은 유한한 점만 받지만(`commitVerticesFrom`) 두 끝의 차는 float32 를 넘을 수 있다.
        if ( MathUtil::isFinite( spanX ) == false || MathUtil::isFinite( spanZ ) == false )
        {
            SW_LOG_ERROR_ID( "NavMeshGeometry.BoundsTooWide", "Navmesh input spans more than a float holds (%# .. %#) - no spatial index is built", _bounds._min._x, _bounds._max._x );
            return;
        }
        // 칸 수는 정수로 바꾸기 전에 float64 로 상한과 견준다. 셀이 작으면 몫이 int64 를 넘는다.
        float32 size = cellSize;
        while ( MathUtil::floor( static_cast<float64>( spanX / size + 1.0f ) ) * MathUtil::floor( static_cast<float64>( spanZ / size + 1.0f ) ) > static_cast<float64>( Internal::kMaxIndexCellCount ) )
        {
            size *= 2.0f;
        }
        _indexCellSize         = size;
        _indexOrigin           = float2{ _bounds._min._x, _bounds._min._z };
        _indexGrid             = GridTopology( static_cast<int32>( spanX / size ) + 1, static_cast<int32>( spanZ / size ) + 1 );
        const size_t cellCount = static_cast<size_t>( _indexGrid.getCellCount() );

        // 삼각형의 셀 범위는 정점을 흩어 읽어 무겁다 — 병렬로 잰다. 세기와 채우기는 범위만 차례로 읽는다.
        const uint32                triangleCount = getTriangleCount();
        vector<Internal::CellRange> listCellRange;
        VectorUtil::resizeForOverwrite( listCellRange, triangleCount );
        const float3* const pVertex = _listVertex.data();
        const uint32* const pIndex  = _listIndex.data();
        // 본문은 정점 · 번호 · 격자를 읽고 제 삼각형의 범위 칸에만 쓴다.
        EngineThreadAccess::parallelFor( span<Internal::CellRange>( listCellRange ), ParallelSchedule::byCost(), [this, size, pVertex, pIndex]( uint32 triangleIndex, Internal::CellRange& outRange )
        {
            const uint32* const pCorner = pIndex + static_cast<size_t>( triangleIndex ) * 3;
            const float3&       a       = pVertex[pCorner[0]];
            const float3&       b       = pVertex[pCorner[1]];
            const float3&       c       = pVertex[pCorner[2]];
            const float3        boxMin  = float3::min( a, float3::min( b, c ) );
            const float3        boxMax  = float3::max( a, float3::max( b, c ) );
            outRange._minX              = MathUtil::clamp( static_cast<int32>( ( boxMin._x - _indexOrigin._x ) / size ), 0, _indexGrid._width - 1 );
            outRange._minZ              = MathUtil::clamp( static_cast<int32>( ( boxMin._z - _indexOrigin._y ) / size ), 0, _indexGrid._height - 1 );
            outRange._maxX              = MathUtil::clamp( static_cast<int32>( ( boxMax._x - _indexOrigin._x ) / size ), 0, _indexGrid._width - 1 );
            outRange._maxZ              = MathUtil::clamp( static_cast<int32>( ( boxMax._z - _indexOrigin._y ) / size ), 0, _indexGrid._height - 1 );
        } );

        // 두 번 훑는다. 셀마다 수를 세고(앞 셀들의 합으로 시작), 다시 훑으며 채운다. 셀마다 vector 를 두지 않는다.
        _listCellStart.assign( cellCount + 1, 0 );
        for ( const Internal::CellRange& range : listCellRange )
        {
            for ( int32 cellZ = range._minZ; cellZ <= range._maxZ; ++cellZ )
            {
                for ( int32 cellX = range._minX; cellX <= range._maxX; ++cellX )
                {
                    ++_listCellStart[_indexGrid.toOffset( cellX, cellZ ) + 1]; // 셀 i 의 수를 i + 1 에 세어, 아래 누적합이 i 의 시작이 된다
                }
            }
        }
        for ( size_t cellIndex = 1; cellIndex <= cellCount; ++cellIndex )
        {
            _listCellStart[cellIndex] += _listCellStart[cellIndex - 1];
        }
        VectorUtil::resizeForOverwrite( _listCellTriangle, _listCellStart[cellCount] ); // 아래가 모든 칸을 채운다
        vector<uint32> listCursor( _listCellStart.begin(), _listCellStart.end() - 1 );
        for ( uint32 triangleIndex = 0; triangleIndex < triangleCount; ++triangleIndex )
        {
            const Internal::CellRange& range = listCellRange[triangleIndex];
            for ( int32 cellZ = range._minZ; cellZ <= range._maxZ; ++cellZ )
            {
                for ( int32 cellX = range._minX; cellX <= range._maxX; ++cellX )
                {
                    _listCellTriangle[listCursor[_indexGrid.toOffset( cellX, cellZ )]++] = triangleIndex;
                }
            }
        }
    }

    void NavMeshGeometry::collectTriangles( const float2& min, const float2& max, vector<uint32>& outListTriangle ) const
    {
        using Internal = NavMeshGeometryInternal;
        outListTriangle.clear();
        const uint32 triangleCount = getTriangleCount();
        if ( _indexGrid.getCellCount() == 0 )
        {
            outListTriangle.resize( triangleCount );
            for ( uint32 triangleIndex = 0; triangleIndex < triangleCount; ++triangleIndex )
            {
                outListTriangle[triangleIndex] = triangleIndex;
            }
            return;
        }
        const int32 cellX0 = MathUtil::floorToIntClamped<int32>( ( min._x - _indexOrigin._x ) / _indexCellSize, 0, _indexGrid._width - 1 );
        const int32 cellX1 = MathUtil::floorToIntClamped<int32>( ( max._x - _indexOrigin._x ) / _indexCellSize, 0, _indexGrid._width - 1 );
        const int32 cellZ0 = MathUtil::floorToIntClamped<int32>( ( min._y - _indexOrigin._y ) / _indexCellSize, 0, _indexGrid._height - 1 );
        const int32 cellZ1 = MathUtil::floorToIntClamped<int32>( ( max._y - _indexOrigin._y ) / _indexCellSize, 0, _indexGrid._height - 1 );
        if ( max._x < _indexOrigin._x || max._y < _indexOrigin._y )
            return;
        uint32 firstTriangle = triangleCount;
        uint32 lastTriangle  = 0;
        for ( int32 cellZ = cellZ0; cellZ <= cellZ1; ++cellZ )
        {
            for ( int32 cellX = cellX0; cellX <= cellX1; ++cellX )
            {
                const size_t cellIndex = _indexGrid.toOffset( cellX, cellZ );
                const uint32 slotBegin = _listCellStart[cellIndex];
                const uint32 slotEnd   = _listCellStart[cellIndex + 1];
                if ( slotBegin == slotEnd )
                    continue;
                // 셀 안은 번호 차례다(색인이 그 차례로 채운다).
                firstTriangle = MathUtil::min( firstTriangle, _listCellTriangle[slotBegin] );
                lastTriangle  = MathUtil::max( lastTriangle, _listCellTriangle[slotEnd - 1] );
                for ( uint32 slot = slotBegin; slot < slotEnd; ++slot )
                {
                    outListTriangle.push_back( _listCellTriangle[slot] );
                }
            }
        }
        if ( outListTriangle.empty() )
            return;
        // 여러 셀에 걸친 삼각형은 한 번만, 번호 차례로 남긴다. 촘촘한 메시가 모인 타일은 수십만 개라 정렬하지 않고 표시한 뒤 훑는다.
        const uint32 numberSpan = lastTriangle - firstTriangle + 1;
        if ( outListTriangle.size() * Internal::kMarkScanPerTriangle < numberSpan )
        {
            VectorUtil::sortUnique( outListTriangle );
            return;
        }
        DynamicBitset touched( numberSpan );
        for ( const uint32 triangleIndex : outListTriangle )
        {
            touched.set( triangleIndex - firstTriangle );
        }
        outListTriangle.clear();
        for ( uint32 offset = 0; offset < numberSpan; ++offset )
        {
            if ( touched.test( offset ) )
                outListTriangle.push_back( firstTriangle + offset );
        }
    }

    uint64 NavMeshGeometry::computeRegionHash( const AABB& region ) const
    {
        const auto overlapsRegionXZ = [&region]( const float3& boxMin, const float3& boxMax )
        { return boxMin._x <= region._max._x && boxMax._x >= region._min._x && boxMin._z <= region._max._z && boxMax._z >= region._min._z; };
        uint64         hash = Hash::kSeed64;
        vector<uint32> listTriangle;
        collectTriangles( float2{ region._min._x, region._min._z }, float2{ region._max._x, region._max._z }, listTriangle );
        for ( const uint32 triangleIndex : listTriangle )
        {
            const float3& point0 = _listVertex[_listIndex[static_cast<size_t>( triangleIndex ) * 3u]];
            const float3& point1 = _listVertex[_listIndex[static_cast<size_t>( triangleIndex ) * 3u + 1u]];
            const float3& point2 = _listVertex[_listIndex[static_cast<size_t>( triangleIndex ) * 3u + 2u]];
            const float3  boxMin = float3::min( point0, float3::min( point1, point2 ) );
            const float3  boxMax = float3::max( point0, float3::max( point1, point2 ) );
            if ( overlapsRegionXZ( boxMin, boxMax ) == false )
                continue;
            Hasher hasher;
            NavMeshGeometryInternal::addPoints( hasher, &point0, 1 );
            NavMeshGeometryInternal::addPoints( hasher, &point1, 1 );
            NavMeshGeometryInternal::addPoints( hasher, &point2, 1 );
            hasher.add( _listTriangleArea[triangleIndex] );
            hash += hasher.finish(); // 더하기라 순서와 상관없다
        }
        for ( const NavOffMeshLink& link : _listLink )
        {
            const AABB bounds = link.computeBounds();
            if ( overlapsRegionXZ( bounds._min, bounds._max ) == false )
                continue;
            Hasher hasher;
            NavMeshGeometryInternal::addLink( hasher, link );
            hash += hasher.finish();
        }
        return hash != 0 ? hash : Hash::kSeed64;
    }

    uint64 NavMeshGeometry::computeHash() const
    {
        using Internal = NavMeshGeometryInternal;
        SW_ASSERT( hasQueuedInputs() == false );
        Hasher hasher;
        Internal::addInBlocks( hasher, _listVertex.size(), [this]( Hasher& blockHasher, size_t begin, size_t count )
        { Internal::addPoints( blockHasher, _listVertex.data() + begin, count ); } );
        Internal::addInBlocks( hasher, _listIndex.size(), [this]( Hasher& blockHasher, size_t begin, size_t count )
        { blockHasher.add( reinterpret_cast<const uint8*>( _listIndex.data() + begin ), count * sizeof( uint32 ) ); } );
        Internal::addInBlocks( hasher, _listTriangleArea.size(), [this]( Hasher& blockHasher, size_t begin, size_t count )
        { blockHasher.add( _listTriangleArea.data() + begin, count ); } );
        for ( const NavOffMeshLink& link : _listLink )
        {
            Internal::addLink( hasher, link );
        }
        return hasher.finish();
    }
} // namespace sw
