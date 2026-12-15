#include "pch.h"

#include "Core/Spatial/SpatialHashGrid2D.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Math/Math.h"

namespace sw
{
    namespace
    {
        struct SpatialHashGrid2DInternal
        {
            /**
             * @brief 좌표 하나를 셀 번호로 바꿉니다.
             * @details float 을 int 로 캐스팅하는 것은 값이 int32 범위 밖이면 정의되지 않은 동작
             *          이고, NaN 도 마찬가지입니다. 좌표 하나가 이상하다고 프로그램이 이상해지면 안 되므로
             *          범위 안으로 접어 넣습니다. 그렇게 접힌 범위는 어차피 셀 수 상한에 걸려
             *          "너무 넓다" 로 처리됩니다. 나눗셈을 float64 로 하는 이유는 float64 가 모든
             *          int32 를 정확히 담아서 경계 비교가 어긋나지 않기 때문입니다.
             */
            static int32 toCellCoord( float32 value, float32 cellSize )
            {
                const float64 scaled = MathUtil::floor( static_cast<float64>( value ) / static_cast<float64>( cellSize ) );
                if ( ( scaled >= static_cast<float64>( MathUtil::kMinInt32 ) ) == false ) // NaN 도 이쪽으로 온다
                    return MathUtil::kMinInt32;
                if ( scaled > static_cast<float64>( MathUtil::kMaxInt32 ) )
                    return MathUtil::kMaxInt32;
                return static_cast<int32>( scaled );
            }

            /** @brief 뒤집힌 상자도 받아 min ≤ max 로 맞춘 경계입니다. 넣기 · 옮기기 · 상자 질의가 같은 정규화를 쓴다. */
            static AABB2D makeBounds( float32 minX, float32 minY, float32 maxX, float32 maxY )
            {
                return AABB2D{
                    float2{MathUtil::min( minX, maxX ), MathUtil::min( minY, maxY )},
                    float2{MathUtil::max( minX, maxX ), MathUtil::max( minY, maxY )}
                };
            }

            /** @brief 칸 목록 @p listEntry 에서 @p handle 의 원소를 순서 없이 뺍니다. 없으면 뺄 것이 없다. */
            template <typename TEntryList>
            static void removeEntry( TEntryList& listEntry, SlotHandle handle )
            {
                const optional<size_t> index = VectorUtil::findIndexBy<&TEntryList::value_type::_handle>( listEntry, handle );
                if ( index.has_value() )
                    VectorUtil::removeAtSwap( listEntry, *index );
            }
        };

        /**
         * @brief 광선이 상자를 실제로 지나는지 슬랩(slab)으로 판정합니다.
         * @param originX 광선 시작점 X. @param originY 광선 시작점 Y.
         * @param dirX 정규화된 방향 X. @param dirY 정규화된 방향 Y.
         * @param maxDist 광선 길이. @param bounds 대상 상자.
         * @details 축마다 들어가는 t 와 나오는 t 를 구해 구간을 좁힙니다. 구간이 뒤집히면 맞지 않습니다.
         *          방향 성분이 0 인 축은 그 축의 시작 좌표가 상자 안에 있어야만 통과합니다.
         */
        bool doesRayHitBounds( float32 originX, float32 originY, float32 dirX, float32 dirY, float32 maxDist,
                               const AABB2D& bounds )
        {
            float32 tEnter = 0.0f;
            float32 tExit  = maxDist;

            const float32 arrOrigin[2]{ originX, originY };
            const float32 arrDir[2]{ dirX, dirY };
            const float32 arrMin[2]{ bounds._min._x, bounds._min._y };
            const float32 arrMax[2]{ bounds._max._x, bounds._max._y };

            for ( int32 axis = 0; axis < 2; ++axis )
            {
                if ( MathUtil::abs( arrDir[axis] ) <= MathUtil::kEpsilon )
                {
                    // 이 축으로는 움직이지 않는다. 시작부터 상자 밖이면 영영 만나지 못한다.
                    if ( arrOrigin[axis] < arrMin[axis] || arrOrigin[axis] > arrMax[axis] )
                        return false;
                    continue;
                }

                const float32 invDir = 1.0f / arrDir[axis];
                float32       tNear  = ( arrMin[axis] - arrOrigin[axis] ) * invDir;
                float32       tFar   = ( arrMax[axis] - arrOrigin[axis] ) * invDir;
                if ( tNear > tFar )
                {
                    const float32 swapT = tNear;
                    tNear               = tFar;
                    tFar                = swapT;
                }

                tEnter = MathUtil::max( tEnter, tNear );
                tExit  = MathUtil::min( tExit, tFar );
                if ( tEnter > tExit )
                    return false;
            }
            return true;
        }
    } // namespace

    SpatialHashGrid2D::CellRange SpatialHashGrid2D::CellRange::fromBounds( float32 minX, float32 minY, float32 maxX, float32 maxY,
                                                                           float32 cellSize )
    {
        // 뒤집힌 상자(min > max)도 받는다. 부르는 쪽마다 정규화를 적으면 그중 하나가 빠진다.
        CellRange range{};
        range._minX = SpatialHashGrid2DInternal::toCellCoord( MathUtil::min( minX, maxX ), cellSize );
        range._maxX = SpatialHashGrid2DInternal::toCellCoord( MathUtil::max( minX, maxX ), cellSize );
        range._minY = SpatialHashGrid2DInternal::toCellCoord( MathUtil::min( minY, maxY ), cellSize );
        range._maxY = SpatialHashGrid2DInternal::toCellCoord( MathUtil::max( minY, maxY ), cellSize );
        return range;
    }

    int64 SpatialHashGrid2D::CellRange::getCellCount() const noexcept
    {
        const int64 spanX = static_cast<int64>( _maxX ) - static_cast<int64>( _minX ) + 1;
        const int64 spanY = static_cast<int64>( _maxY ) - static_cast<int64>( _minY ) + 1;
        if ( spanX <= 0 || spanY <= 0 )
            return 0;

        // 곱하기 전에 넘칠지 본다. 셀 번호는 int32 라 한 축의 폭이 2^32 까지 가고, 두 축을 곱하면
        // 2^64 라 int64 를 넘는다. 넘친 곱은 작은 수(심지어 0)가 되어 "좁은 범위" 로 읽히고, 그러면
        // 상한 검사를 통과해서 막으려던 순회를 그대로 돌게 된다. 부르는 쪽은 이 값을 상한과 비교하기만
        // 하므로, 넘칠 때는 표현 가능한 최댓값으로 붙여 두면 답이 맞는다.
        if ( spanX > MathUtil::kMaxInt64 / spanY )
            return MathUtil::kMaxInt64;
        return spanX * spanY;
    }

    SpatialHashGrid2D::SpatialHashGrid2D( float32 cellSize )
        : _cellSize{ cellSize > 0.0f && MathUtil::isFinite( cellSize ) ? cellSize : kDefaultCellSize }
        , _mapBucket{}
        , _mapHandleBound{}
        , _listOversizedHandle{}
    {
        // 1 이하 셀(0.5 m 격자)도 그대로 쓴다 — 예전에는 1 이하를 말없이 기본값(64)으로 바꿔, 작은 셀을 준 쪽(관심 격자)이 64 배 넓은 셀을 받았다.
        // 양수 · 유한이 아닌 값만 설정 결함이다(셀 좌표가 무한대 · NaN 이 된다).
        SW_LOW_LEVEL_ASSERT( cellSize > 0.0f && MathUtil::isFinite( cellSize ), "SpatialHashGrid2D cell size must be positive and finite (got %f)", static_cast<float64>( cellSize ) );
    }

    bool SpatialHashGrid2D::shouldScanAllHandles( const CellRange& range ) const
    {
        const int64 cellCount = range.getCellCount();
        return cellCount <= 0 || cellCount > kMaxQueryCellCount || cellCount > static_cast<int64>( _mapHandleBound.size() );
    }

    void SpatialHashGrid2D::insert( SlotHandle handle, float32 minX, float32 minY, float32 maxX, float32 maxY )
    {
        if ( handle.isValid() == false )
            return;

        if ( _mapHandleBound.find( handle ) != _mapHandleBound.end() )
            remove( handle );

        const AABB2D bounds     = SpatialHashGrid2DInternal::makeBounds( minX, minY, maxX, maxY );
        _mapHandleBound[handle] = bounds;

        const CellRange range = CellRange::fromBounds( minX, minY, maxX, maxY, _cellSize );
        if ( range.getCellCount() > kMaxHandleCellCount )
        {
            // 흩뿌리지 않는다. 이유는 `kMaxHandleCellCount` 참고. 질의가 이 목록을 함께 본다.
            _listOversizedHandle.push_back( CellEntry{ handle, bounds } );
            return;
        }

        range.forEachCell( [this, handle, &bounds]( int32 cellX, int32 cellY )
        {
            _mapBucket[getCellKey( cellX, cellY )].push_back( CellEntry{ handle, bounds } );
        } );
    }

    void SpatialHashGrid2D::refreshCellCopies( SlotHandle handle, const CellRange& range, const AABB2D& bounds )
    {
        if ( range.getCellCount() > kMaxHandleCellCount )
        {
            CellEntry* const pEntry = VectorUtil::findBy<&CellEntry::_handle>( _listOversizedHandle, handle );
            if ( pEntry != nullptr )
                pEntry->_bounds = bounds;
            return;
        }
        range.forEachCell( [this, handle, &bounds]( int32 cellX, int32 cellY )
        {
            const auto bucketIt = _mapBucket.find( getCellKey( cellX, cellY ) );
            if ( bucketIt == _mapBucket.end() )
                return;
            CellEntry* const pEntry = VectorUtil::findBy<&CellEntry::_handle>( bucketIt->second, handle );
            if ( pEntry != nullptr )
                pEntry->_bounds = bounds;
        } );
    }

    void SpatialHashGrid2D::update( SlotHandle handle, float32 minX, float32 minY, float32 maxX, float32 maxY )
    {
        auto boundIt = _mapHandleBound.find( handle );
        if ( boundIt != _mapHandleBound.end() )
        {
            // 덮는 셀이 그대로면 셀 목록(넘친 목록 포함)이 이미 맞다 — 경계만 바꾼다. 판단은 넣기 · 빼기와 같은 계산
            // (`CellRange::fromBounds`)이어야 한다. 아니면 핸들이 틀린 셀에 앉은 채 남는다.
            const AABB2D&   oldBounds = boundIt->second;
            const CellRange oldRange  = CellRange::fromBounds( oldBounds._min._x, oldBounds._min._y, oldBounds._max._x, oldBounds._max._y, _cellSize );
            const CellRange newRange  = CellRange::fromBounds( minX, minY, maxX, maxY, _cellSize );
            if ( oldRange == newRange )
            {
                // 칸이 든 경계 사본도 고친다. 질의는 사본으로 좁히므로 빼먹으면 옛 경계로 걸러진다.
                boundIt->second = SpatialHashGrid2DInternal::makeBounds( minX, minY, maxX, maxY );
                refreshCellCopies( handle, newRange, boundIt->second );
                return;
            }
        }
        insert( handle, minX, minY, maxX, maxY );
    }

    void SpatialHashGrid2D::remove( SlotHandle handle )
    {
        auto boundIt = _mapHandleBound.find( handle );
        if ( boundIt == _mapHandleBound.end() )
            return;

        const AABB2D bounds = boundIt->second;
        _mapHandleBound.erase( boundIt );

        // 넣을 때와 같은 계산으로 같은 셀들을 본다. 어긋나면 죽은 핸들이 셀에 남는다.
        const CellRange range = CellRange::fromBounds( bounds._min._x, bounds._min._y, bounds._max._x, bounds._max._y, _cellSize );
        if ( range.getCellCount() > kMaxHandleCellCount )
        {
            SpatialHashGrid2DInternal::removeEntry( _listOversizedHandle, handle );
            return;
        }

        range.forEachCell( [this, handle]( int32 cellX, int32 cellY )
        {
            auto bucketIt = _mapBucket.find( getCellKey( cellX, cellY ) );
            if ( bucketIt == _mapBucket.end() )
                return;

            auto& listEntry = bucketIt->second;
            SpatialHashGrid2DInternal::removeEntry( listEntry, handle );
            if ( listEntry.empty() )
                _mapBucket.erase( bucketIt );
        } );
    }

    void SpatialHashGrid2D::clear()
    {
        _mapBucket.clear();
        _mapHandleBound.clear();
        _listOversizedHandle.clear();
    }

    void SpatialHashGrid2D::queryAABB( float32 minX, float32 minY, float32 maxX, float32 maxY, vector<SlotHandle>& outListHandle ) const
    {
        outListHandle.clear();

        visitAABB( SpatialHashGrid2DInternal::makeBounds( minX, minY, maxX, maxY ), [&outListHandle]( SlotHandle handle )
        { outListHandle.push_back( handle ); } );

        VectorUtil::sortUnique( outListHandle );
    }

    void SpatialHashGrid2D::queryCircle( float32 centerX, float32 centerY, float32 radius, vector<SlotHandle>& outListHandle ) const
    {
        outListHandle.clear();

        const float32 radiusSq = radius * radius;
        const float2  center{ centerX, centerY };

        const CellRange range = CellRange::fromBounds( centerX - radius, centerY - radius, centerX + radius, centerY + radius, _cellSize );
        forEachCandidateHandle( range, [&]( SlotHandle handle, const AABB2D& bounds )
        {
            const float2 closePoint = center.clamped( float2{ bounds._min._x, bounds._min._y }, float2{ bounds._max._x, bounds._max._y } );
            if ( float2::getDistanceSquared( center, closePoint ) <= radiusSq )
                outListHandle.push_back( handle );
        } );

        VectorUtil::sortUnique( outListHandle );
    }

    void SpatialHashGrid2D::queryRay( float32 startX, float32 startY, float32 dirX, float32 dirY, float32 maxDist, vector<SlotHandle>& outListHandle ) const
    {
        outListHandle.clear();

        float2 dir{ dirX, dirY };
        if ( dir.getLengthSquared() <= MathUtil::kEpsilon || maxDist <= 0.0f )
            return;

        dir                      = dir.normalize();
        const float32 directionX = dir._x;
        const float32 directionY = dir._y;

        // 그리드에 흩뿌리기에는 너무 큰 핸들은 어느 셀에도 없다. 다른 질의들처럼 항상 함께 본다.
        // 형제들이 그렇듯 여기도 좁힘을 거친다. 크다는 이유로 무조건 맞았다고 하지 않는다.
        for ( const CellEntry& entry : _listOversizedHandle )
        {
            if ( doesRayHitBounds( startX, startY, directionX, directionY, maxDist, entry._bounds ) )
                outListHandle.push_back( entry._handle );
        }

        const CellRange startCell = CellRange::fromBounds( startX, startY, startX, startY, _cellSize );
        int32           cellX     = startCell._minX;
        int32           cellY     = startCell._minY;

        const int32 stepX = ( directionX > 0.0f ) ? 1 : ( ( directionX < 0.0f ) ? -1 : 0 );
        const int32 stepY = ( directionY > 0.0f ) ? 1 : ( ( directionY < 0.0f ) ? -1 : 0 );

        // 셀 번호는 좌표에서 나오고 좌표는 부르는 쪽에서 온다. int32 끝에 접혀 있을 수 있으므로
        // `+ 1` 은 넓은 타입에서 한다.
        const int64   boundaryCellX = static_cast<int64>( cellX ) + ( ( stepX > 0 ) ? 1 : 0 );
        const int64   boundaryCellY = static_cast<int64>( cellY ) + ( ( stepY > 0 ) ? 1 : 0 );
        const float32 nextBoundaryX = static_cast<float32>( boundaryCellX ) * _cellSize;
        const float32 nextBoundaryY = static_cast<float32>( boundaryCellY ) * _cellSize;

        float32 tMaxX = ( stepX != 0 ) ? ( nextBoundaryX - startX ) / directionX : MathUtil::kMaxFloat;
        float32 tMaxY = ( stepY != 0 ) ? ( nextBoundaryY - startY ) / directionY : MathUtil::kMaxFloat;

        const float32 tDeltaX = ( stepX != 0 ) ? ( _cellSize * static_cast<float32>( stepX ) ) / directionX : MathUtil::kMaxFloat;
        const float32 tDeltaY = ( stepY != 0 ) ? ( _cellSize * static_cast<float32>( stepY ) ) / directionY : MathUtil::kMaxFloat;

        // 걸음 수를 `kMaxQueryCellCount` 로 막는 이유는 형제 둘이 셀 수를 막는 이유와 같다. 상한에 닿으면
        // 형제들처럼 등록된 핸들 전부를 좁힌다. 걷다 멈추기만 하면 먼 핸들이 결과에서 조용히 빠진다.
        float32 currentT  = 0.0f;
        int64   stepCount = 0;

        while ( currentT <= maxDist )
        {
            if ( stepCount++ >= kMaxQueryCellCount )
            {
                outListHandle.clear();
                for ( const auto& pair : _mapHandleBound )
                {
                    if ( doesRayHitBounds( startX, startY, directionX, directionY, maxDist, pair.second ) )
                        outListHandle.push_back( pair.first );
                }
                break;
            }

            const uint64 key      = getCellKey( cellX, cellY );
            auto         bucketIt = _mapBucket.find( key );

            if ( bucketIt != _mapBucket.end() )
            {
                for ( const CellEntry& entry : bucketIt->second )
                {
                    // 좁힌다 — 지나간 셀의 핸들을 모두 담으면 광선이 스치지도 않은 것이 결과에 들어간다.
                    // 형제 둘(`queryAABB` · `queryCircle`)도 각자의 판정을 거친다.
                    if ( doesRayHitBounds( startX, startY, directionX, directionY, maxDist, entry._bounds ) )
                        outListHandle.push_back( entry._handle );
                }
            }

            // 셀 번호가 int32 끝에 닿았으면 더 나아갈 수 없다. 증감 자체가 넘침이다.
            const bool bCellIndexOverflow = ( stepX > 0 && cellX == MathUtil::kMaxInt32 ) || ( stepX < 0 && cellX == MathUtil::kMinInt32 ) ||
                                            ( stepY > 0 && cellY == MathUtil::kMaxInt32 ) || ( stepY < 0 && cellY == MathUtil::kMinInt32 );
            if ( bCellIndexOverflow )
                break;

            if ( tMaxX < tMaxY )
            {
                currentT = tMaxX;
                cellX += stepX;
                tMaxX += tDeltaX;
            }
            else
            {
                currentT = tMaxY;
                cellY += stepY;
                tMaxY += tDeltaY;
            }
        }

        VectorUtil::sortUnique( outListHandle );
    }

} // namespace sw
