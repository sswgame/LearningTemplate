#include "pch.h"

#include "Engine/Navigation/NavMeshGeometry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/HashUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Physics/Collision/PhysicsShapeDesc3D.h"

namespace sw
{
    namespace
    {
        struct NavMeshGeometryInternal
        {
            /** @brief 색인 셀 수의 상한입니다. 넘으면 셀을 키웁니다. */
            static constexpr int64 kMaxIndexCellCount = 1 << 20;

            /** @brief 점 @p count 개를 성분마다 섞습니다. -0 · NaN 은 `appendValue64` 가 맞추고, 보통 실수는 바이트째 섞던 값과 같다. */
            static uint64 appendPoints( uint64 hash, const float3* pPoint, const size_t count )
            {
                for ( size_t index = 0; index < count; ++index )
                {
                    hash = HashUtil::appendValue64( hash, pPoint[index]._x );
                    hash = HashUtil::appendValue64( hash, pPoint[index]._y );
                    hash = HashUtil::appendValue64( hash, pPoint[index]._z );
                }
                return hash;
            }

            /** @brief 삼각형 하나가 덮는 색인 셀 범위입니다(양 끝 포함). */
            struct CellRange
            {
                int32 _minX{ 0 };
                int32 _minZ{ 0 };
                int32 _maxX{ 0 };
                int32 _maxZ{ 0 };
            };

            /** @brief 셰이프 점들의 로컬 경계 상자의 반 크기와 중심을 구합니다. 점이 없으면 false 를 반환합니다. */
            static bool computePointBox( const vector<float3>& listPoint, float3& outCenter, float3& outHalfExtents )
            {
                if ( listPoint.empty() )
                    return false;
                float3 minPoint = listPoint.front();
                float3 maxPoint = listPoint.front();
                for ( const float3& point : listPoint )
                {
                    minPoint = float3{ MathUtil::min( minPoint._x, point._x ), MathUtil::min( minPoint._y, point._y ), MathUtil::min( minPoint._z, point._z ) };
                    maxPoint = float3{ MathUtil::max( maxPoint._x, point._x ), MathUtil::max( maxPoint._y, point._y ), MathUtil::max( maxPoint._z, point._z ) };
                }
                outCenter      = ( minPoint + maxPoint ) * 0.5f;
                outHalfExtents = ( maxPoint - minPoint ) * 0.5f;
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
    AABB NavOffMeshLink::computeBounds() const
    {
        const float3 reach{ _radius, _radius, _radius };
        return AABB{
            float3{MathUtil::min( _start._x, _end._x ), MathUtil::min( _start._y, _end._y ), MathUtil::min( _start._z, _end._z )}
            - reach,
            float3{MathUtil::max( _start._x, _end._x ), MathUtil::max( _start._y, _end._y ), MathUtil::max( _start._z, _end._z )}
            + reach
        };
    }
} // namespace sw

namespace sw
{
    NavMeshGeometry::NavMeshGeometry()
        : _listVertex{}
        , _listIndex{}
        , _listTriangleArea{}
        , _listVolume{}
        , _listLink{}
        , _worldOrigin{}
        , _listCellStart{}
        , _listCellTriangle{}
        , _bounds{ AABB::empty() }
        , _indexOrigin{ 0.0f, 0.0f }
        , _indexCellSize{ 0.0f }
        , _indexWidth{ 0 }
        , _indexHeight{ 0 }
    {
    }

    void NavMeshGeometry::clear()
    {
        _listVertex.clear();
        _listIndex.clear();
        _listTriangleArea.clear();
        _listVolume.clear();
        _listLink.clear();
        _listCellStart.clear();
        _listCellTriangle.clear();
        _bounds        = AABB::empty();
        _indexCellSize = 0.0f;
        _indexWidth    = 0;
        _indexHeight   = 0;
    }

    void NavMeshGeometry::expandBounds( const float3& point )
    {
        _bounds._min = float3{ MathUtil::min( _bounds._min._x, point._x ), MathUtil::min( _bounds._min._y, point._y ), MathUtil::min( _bounds._min._z, point._z ) };
        _bounds._max = float3{ MathUtil::max( _bounds._max._x, point._x ), MathUtil::max( _bounds._max._y, point._y ), MathUtil::max( _bounds._max._z, point._z ) };
    }

    void NavMeshGeometry::addTriangles( const float3* pPoint, uint32 pointCount, const uint32* pIndex, uint32 indexCount, const float4x4& world, uint8 area )
    {
        const bool bInvalidTriangleInput = pPoint == nullptr || pIndex == nullptr || pointCount == 0 || indexCount < 3;
        if ( bInvalidTriangleInput )
            return;
        // 정점마다가 아니라 행렬의 이동을 절대로 옮긴다 — 원점을 옮긴 씬도 쿠킹(원점 0)과 같은 정점이 나와 타일의 입력 해시가 맞는다.
        const float4x4 absoluteWorld = _worldOrigin.isZero() ? world : _worldOrigin.toAbsolute( world );
        const uint32   base          = static_cast<uint32>( _listVertex.size() );
        _listVertex.reserve( _listVertex.size() + pointCount );
        for ( uint32 pointIndex = 0; pointIndex < pointCount; ++pointIndex )
        {
            const float3 worldPoint = float3::transform( pPoint[pointIndex], absoluteWorld );
            _listVertex.push_back( worldPoint );
            expandBounds( worldPoint );
        }
        const uint32 triangleCount = indexCount / 3;
        for ( uint32 triangleIndex = 0; triangleIndex < triangleCount; ++triangleIndex )
        {
            const uint32 a                = pIndex[triangleIndex * 3 + 0];
            const uint32 b                = pIndex[triangleIndex * 3 + 1];
            const uint32 c                = pIndex[triangleIndex * 3 + 2];
            const bool   bIndexOutOfRange = a >= pointCount || b >= pointCount || c >= pointCount;
            if ( bIndexOutOfRange )
                continue;
            _listIndex.push_back( base + a );
            _listIndex.push_back( base + b );
            _listIndex.push_back( base + c );
            _listTriangleArea.push_back( area );
        }
    }

    void NavMeshGeometry::addTriangleList( const void* pFirstPosition, uint32 vertexCount, uint32 stride, const float4x4& world, uint8 area )
    {
        const bool bInvalidTriangleList = pFirstPosition == nullptr || vertexCount < 3 || stride < sizeof( float3 );
        if ( bInvalidTriangleList )
            return;
        const float4x4 absoluteWorld = _worldOrigin.isZero() ? world : _worldOrigin.toAbsolute( world );
        const uint32   base          = static_cast<uint32>( _listVertex.size() );
        const uint8*   pBytes        = static_cast<const uint8*>( pFirstPosition );
        const uint32   usable        = vertexCount - vertexCount % 3;
        _listVertex.reserve( _listVertex.size() + usable );
        for ( uint32 vertexIndex = 0; vertexIndex < usable; ++vertexIndex )
        {
            float3 localPoint{};
            Memory::copy( &localPoint, pBytes + static_cast<size_t>( vertexIndex ) * stride, sizeof( float3 ) );
            const float3 worldPoint = float3::transform( localPoint, absoluteWorld );
            _listVertex.push_back( worldPoint );
            expandBounds( worldPoint );
        }
        for ( uint32 vertexIndex = 0; vertexIndex < usable; vertexIndex += 3 )
        {
            _listIndex.push_back( base + vertexIndex );
            _listIndex.push_back( base + vertexIndex + 1 );
            _listIndex.push_back( base + vertexIndex + 2 );
            _listTriangleArea.push_back( area );
        }
    }

    void NavMeshGeometry::addBox( const float3& halfExtents, const float4x4& world, uint8 area )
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
        const uint32 arrIndex[36] = {
            4, 7, 6, 4, 6, 5, // 위
            0, 1, 2, 0, 2, 3, // 아래
            0, 4, 5, 0, 5, 1, // -Z
            2, 6, 7, 2, 7, 3, // +Z
            3, 7, 4, 3, 4, 0, // -X
            1, 5, 6, 1, 6, 2, // +X
        };
        addTriangles( arrCorner, 8, arrIndex, 36, world, area );
    }

    void NavMeshGeometry::addPhysicsShape( const PhysicsShapeDesc3D& shape, const float4x4& bodyWorld, uint8 area )
    {
        using Internal       = NavMeshGeometryInternal;
        const float4x4 local = float4x4::makeTrs( shape._localPosition, shape._localRotation, float3{ 1.0f, 1.0f, 1.0f } );
        const float4x4 world = local * bodyWorld;
        switch ( shape._type )
        {
            case PhysicsShapeType3D::Box:
            {
                addBox( shape._halfExtents, world, area );
                break;
            }
            case PhysicsShapeType3D::Sphere:
            {
                addBox( float3{ shape._radius, shape._radius, shape._radius }, world, area );
                break;
            }
            case PhysicsShapeType3D::Capsule:
            {
                addBox( float3{ shape._radius, shape._halfHeight + shape._radius, shape._radius }, world, area );
                break;
            }
            case PhysicsShapeType3D::ConvexHull:
            {
                float3 center{};
                float3 halfExtents{};
                if ( Internal::computePointBox( shape._listPoint, center, halfExtents ) )
                    addBox( halfExtents, float4x4::makeTrs( center, float3{}, float3{ 1.0f, 1.0f, 1.0f } ) * world, area );
                break;
            }
            case PhysicsShapeType3D::TriangleMesh:
            {
                addTriangles( shape._listPoint.data(), static_cast<uint32>( shape._listPoint.size() ), shape._listIndex.data(),
                              static_cast<uint32>( shape._listIndex.size() ), world, area );
                break;
            }
        }
    }

    void NavMeshGeometry::addHeightfield( const float32* pHeight, uint32 resolution, const float3& origin, const float2& cellSize, const uint8* pHoleCell, uint8 area )
    {
        const bool bInvalidHeightfield = pHeight == nullptr || resolution < 2 || cellSize._x <= 0.0f || cellSize._y <= 0.0f;
        if ( bInvalidHeightfield )
            return;
        const float3 absoluteOrigin = _worldOrigin.toAbsolute( origin );
        const uint32 base           = static_cast<uint32>( _listVertex.size() );
        const uint32 cellPerRow     = resolution - 1;
        _listVertex.reserve( _listVertex.size() + static_cast<size_t>( resolution ) * resolution );
        for ( uint32 sampleZ = 0; sampleZ < resolution; ++sampleZ )
        {
            for ( uint32 sampleX = 0; sampleX < resolution; ++sampleX )
            {
                const float3 point{ absoluteOrigin._x + static_cast<float32>( sampleX ) * cellSize._x, pHeight[static_cast<size_t>( sampleZ ) * resolution + sampleX],
                                    absoluteOrigin._z + static_cast<float32>( sampleZ ) * cellSize._y };
                _listVertex.push_back( point );
                expandBounds( point );
            }
        }
        // 윗면이 +Y 를 보게 감는다(addBox 의 윗면과 같은 순서) — 베이크하는 쪽이 법선으로 경사를 측정한다.
        for ( uint32 cellZ = 0; cellZ < cellPerRow; ++cellZ )
        {
            for ( uint32 cellX = 0; cellX < cellPerRow; ++cellX )
            {
                if ( pHoleCell != nullptr && pHoleCell[static_cast<size_t>( cellZ ) * cellPerRow + cellX] != 0 )
                    continue;
                const uint32 corner00 = base + cellZ * resolution + cellX;
                const uint32 corner10 = corner00 + 1;
                const uint32 corner01 = corner00 + resolution;
                const uint32 corner11 = corner01 + 1;
                _listIndex.push_back( corner00 );
                _listIndex.push_back( corner01 );
                _listIndex.push_back( corner11 );
                _listTriangleArea.push_back( area );
                _listIndex.push_back( corner00 );
                _listIndex.push_back( corner11 );
                _listIndex.push_back( corner10 );
                _listTriangleArea.push_back( area );
            }
        }
    }

    void NavMeshGeometry::addOffMeshLink( const NavOffMeshLink& link )
    {
        if ( link._radius <= 0.0f )
            return;
        NavOffMeshLink absoluteLink = link;
        absoluteLink._start         = _worldOrigin.toAbsolute( link._start );
        absoluteLink._end           = _worldOrigin.toAbsolute( link._end );
        expandBounds( absoluteLink._start );
        expandBounds( absoluteLink._end );
        _listLink.push_back( absoluteLink );
    }

    void NavMeshGeometry::rebuildSpatialIndex( float32 cellSize )
    {
        using Internal = NavMeshGeometryInternal;
        _listCellStart.clear();
        _listCellTriangle.clear();
        _indexWidth  = 0;
        _indexHeight = 0;
        if ( isEmpty() || cellSize <= 0.0f )
            return;
        const float32 spanX = _bounds._max._x - _bounds._min._x;
        const float32 spanZ = _bounds._max._z - _bounds._min._z;
        float32       size  = cellSize;
        while ( static_cast<int64>( spanX / size + 1.0f ) * static_cast<int64>( spanZ / size + 1.0f ) > Internal::kMaxIndexCellCount )
        {
            size *= 2.0f;
        }
        _indexCellSize         = size;
        _indexOrigin           = float2{ _bounds._min._x, _bounds._min._z };
        _indexWidth            = static_cast<int32>( spanX / size ) + 1;
        _indexHeight           = static_cast<int32>( spanZ / size ) + 1;
        const size_t cellCount = static_cast<size_t>( _indexWidth ) * static_cast<size_t>( _indexHeight );

        // 두 번 훑는다. 셀마다 수를 세고(앞 셀들의 합으로 시작), 다시 훑으며 채운다. 셀마다 vector 를 두지 않는다.
        _listCellStart.assign( cellCount + 1, 0 );
        const uint32                triangleCount = getTriangleCount();
        vector<Internal::CellRange> listCellRange( triangleCount );
        for ( uint32 triangleIndex = 0; triangleIndex < triangleCount; ++triangleIndex )
        {
            const float3& a              = _listVertex[_listIndex[triangleIndex * 3 + 0]];
            const float3& b              = _listVertex[_listIndex[triangleIndex * 3 + 1]];
            const float3& c              = _listVertex[_listIndex[triangleIndex * 3 + 2]];
            const float32 minX           = MathUtil::min( a._x, MathUtil::min( b._x, c._x ) );
            const float32 maxX           = MathUtil::max( a._x, MathUtil::max( b._x, c._x ) );
            const float32 minZ           = MathUtil::min( a._z, MathUtil::min( b._z, c._z ) );
            const float32 maxZ           = MathUtil::max( a._z, MathUtil::max( b._z, c._z ) );
            const int32   cellX0         = MathUtil::clamp( static_cast<int32>( ( minX - _indexOrigin._x ) / size ), 0, _indexWidth - 1 );
            const int32   cellX1         = MathUtil::clamp( static_cast<int32>( ( maxX - _indexOrigin._x ) / size ), 0, _indexWidth - 1 );
            const int32   cellZ0         = MathUtil::clamp( static_cast<int32>( ( minZ - _indexOrigin._y ) / size ), 0, _indexHeight - 1 );
            const int32   cellZ1         = MathUtil::clamp( static_cast<int32>( ( maxZ - _indexOrigin._y ) / size ), 0, _indexHeight - 1 );
            listCellRange[triangleIndex] = Internal::CellRange{ cellX0, cellZ0, cellX1, cellZ1 };
            for ( int32 cellZ = cellZ0; cellZ <= cellZ1; ++cellZ )
            {
                for ( int32 cellX = cellX0; cellX <= cellX1; ++cellX )
                {
                    ++_listCellStart[static_cast<size_t>( cellZ ) * static_cast<size_t>( _indexWidth ) + static_cast<size_t>( cellX ) + 1];
                }
            }
        }
        for ( size_t cellIndex = 1; cellIndex <= cellCount; ++cellIndex )
        {
            _listCellStart[cellIndex] += _listCellStart[cellIndex - 1];
        }
        _listCellTriangle.assign( _listCellStart[cellCount], 0 );
        vector<uint32> listCursor( _listCellStart.begin(), _listCellStart.end() - 1 );
        for ( uint32 triangleIndex = 0; triangleIndex < triangleCount; ++triangleIndex )
        {
            const Internal::CellRange& range = listCellRange[triangleIndex];
            for ( int32 cellZ = range._minZ; cellZ <= range._maxZ; ++cellZ )
            {
                for ( int32 cellX = range._minX; cellX <= range._maxX; ++cellX )
                {
                    const size_t cellIndex                     = static_cast<size_t>( cellZ ) * static_cast<size_t>( _indexWidth ) + static_cast<size_t>( cellX );
                    _listCellTriangle[listCursor[cellIndex]++] = triangleIndex;
                }
            }
        }
    }

    void NavMeshGeometry::collectTriangles( const float2& min, const float2& max, vector<uint32>& outListTriangle ) const
    {
        outListTriangle.clear();
        const uint32 triangleCount = getTriangleCount();
        if ( _indexWidth <= 0 || _indexHeight <= 0 )
        {
            outListTriangle.resize( triangleCount );
            for ( uint32 triangleIndex = 0; triangleIndex < triangleCount; ++triangleIndex )
            {
                outListTriangle[triangleIndex] = triangleIndex;
            }
            return;
        }
        const int32 cellX0 = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( min._x - _indexOrigin._x ) / _indexCellSize ) ), 0, _indexWidth - 1 );
        const int32 cellX1 = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( max._x - _indexOrigin._x ) / _indexCellSize ) ), 0, _indexWidth - 1 );
        const int32 cellZ0 = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( min._y - _indexOrigin._y ) / _indexCellSize ) ), 0, _indexHeight - 1 );
        const int32 cellZ1 = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( max._y - _indexOrigin._y ) / _indexCellSize ) ), 0, _indexHeight - 1 );
        if ( max._x < _indexOrigin._x || max._y < _indexOrigin._y )
            return;
        for ( int32 cellZ = cellZ0; cellZ <= cellZ1; ++cellZ )
        {
            for ( int32 cellX = cellX0; cellX <= cellX1; ++cellX )
            {
                const size_t cellIndex = static_cast<size_t>( cellZ ) * static_cast<size_t>( _indexWidth ) + static_cast<size_t>( cellX );
                for ( uint32 slot = _listCellStart[cellIndex]; slot < _listCellStart[cellIndex + 1]; ++slot )
                {
                    outListTriangle.push_back( _listCellTriangle[slot] );
                }
            }
        }
        // 여러 셀에 걸친 삼각형은 한 번만 남긴다. 정렬한 뒤 겹친 것을 지운다.
        VectorUtil::sortUnique( outListTriangle );
    }

    uint64 NavMeshGeometry::computeRegionHash( const AABB& region ) const
    {
        const auto overlapsRegionXZ = [&region]( const float3& boxMin, const float3& boxMax )
        { return boxMin._x <= region._max._x && boxMax._x >= region._min._x && boxMin._z <= region._max._z && boxMax._z >= region._min._z; };
        uint64         hash = HashUtil::kFNVOffset64;
        vector<uint32> listTriangle;
        collectTriangles( float2{ region._min._x, region._min._z }, float2{ region._max._x, region._max._z }, listTriangle );
        for ( const uint32 triangleIndex : listTriangle )
        {
            const float3& point0 = _listVertex[_listIndex[triangleIndex * 3u]];
            const float3& point1 = _listVertex[_listIndex[triangleIndex * 3u + 1u]];
            const float3& point2 = _listVertex[_listIndex[triangleIndex * 3u + 2u]];
            const float3  boxMin{ MathUtil::min( point0._x, MathUtil::min( point1._x, point2._x ) ), 0.0f, MathUtil::min( point0._z, MathUtil::min( point1._z, point2._z ) ) };
            const float3  boxMax{ MathUtil::max( point0._x, MathUtil::max( point1._x, point2._x ) ), 0.0f, MathUtil::max( point0._z, MathUtil::max( point1._z, point2._z ) ) };
            if ( overlapsRegionXZ( boxMin, boxMax ) == false )
                continue;
            uint64 triangleHash = HashUtil::kFNVOffset64;
            triangleHash        = NavMeshGeometryInternal::appendPoints( triangleHash, &point0, 1 );
            triangleHash        = NavMeshGeometryInternal::appendPoints( triangleHash, &point1, 1 );
            triangleHash        = NavMeshGeometryInternal::appendPoints( triangleHash, &point2, 1 );
            triangleHash        = HashUtil::appendValue64( triangleHash, _listTriangleArea[triangleIndex] );
            hash += triangleHash; // 더하기라 순서와 상관없다
        }
        for ( const NavConvexVolume& volume : _listVolume )
        {
            const AABB bounds = volume.computeBounds();
            if ( overlapsRegionXZ( bounds._min, bounds._max ) == false )
                continue;
            uint64 volumeHash = HashUtil::kFNVOffset64;
            volumeHash        = NavMeshGeometryInternal::appendPoints( volumeHash, volume._listPoint.data(), volume._listPoint.size() );
            volumeHash        = HashUtil::appendValue64( volumeHash, volume._minY );
            volumeHash        = HashUtil::appendValue64( volumeHash, volume._maxY );
            volumeHash        = HashUtil::appendValue64( volumeHash, volume._area );
            hash += volumeHash;
        }
        for ( const NavOffMeshLink& link : _listLink )
        {
            const AABB bounds = link.computeBounds();
            if ( overlapsRegionXZ( bounds._min, bounds._max ) == false )
                continue;
            uint64 linkHash = HashUtil::kFNVOffset64;
            linkHash        = NavMeshGeometryInternal::appendPoints( linkHash, &link._start, 1 );
            linkHash        = NavMeshGeometryInternal::appendPoints( linkHash, &link._end, 1 );
            linkHash        = HashUtil::appendValue64( linkHash, link._radius );
            linkHash        = HashUtil::appendValue64( linkHash, link._userID );
            linkHash        = HashUtil::appendValue64( linkHash, link._area );
            linkHash        = HashUtil::appendValue64( linkHash, link._bBidirectional );
            hash += linkHash;
        }
        return hash != 0 ? hash : HashUtil::kFNVOffset64;
    }

    uint64 NavMeshGeometry::computeHash() const
    {
        uint64 hash = HashUtil::kFNVOffset64;
        hash        = NavMeshGeometryInternal::appendPoints( hash, _listVertex.data(), _listVertex.size() );
        hash        = HashUtil::appendBytes64( hash, _listIndex.data(), _listIndex.size() * sizeof( uint32 ) );
        hash        = HashUtil::appendBytes64( hash, _listTriangleArea.data(), _listTriangleArea.size() );
        for ( const NavConvexVolume& volume : _listVolume )
        {
            hash = NavMeshGeometryInternal::appendPoints( hash, volume._listPoint.data(), volume._listPoint.size() );
            hash = HashUtil::appendValue64( hash, volume._minY );
            hash = HashUtil::appendValue64( hash, volume._maxY );
            hash = HashUtil::appendValue64( hash, volume._area );
        }
        // 링크는 필드마다 섞는다(구조체의 채움 바이트는 값이 정해지지 않는다).
        for ( const NavOffMeshLink& link : _listLink )
        {
            hash = NavMeshGeometryInternal::appendPoints( hash, &link._start, 1 );
            hash = NavMeshGeometryInternal::appendPoints( hash, &link._end, 1 );
            hash = HashUtil::appendValue64( hash, link._radius );
            hash = HashUtil::appendValue64( hash, link._userID );
            hash = HashUtil::appendValue64( hash, link._area );
            hash = HashUtil::appendValue64( hash, link._bBidirectional );
        }
        return hash;
    }
} // namespace sw
