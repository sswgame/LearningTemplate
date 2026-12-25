#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceDeformGrid.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"

namespace sw
{
    namespace
    {
        struct SurfaceDeformGridInternal
        {
            /** @brief 텍셀 한 채널의 가장 큰 값(RGBA8) — 흰색이 평평 · 마름이다. */
            static constexpr float32 kTexelMax = 255.0f;
            /** @brief 젖은 자국 가장자리에서 젖음이 0 으로 줄어드는 폭(타원 안쪽 비율) — 칸 경계가 계단으로 보이지 않게. */
            static constexpr float32 kWetPrintEdgeFade = 0.3f;
            /** @brief 메우기를 작업으로 나눌 타일 행 수의 문턱입니다 — 발자국 몇 개(작은 사각형)는 나누지 않는다. */
            static constexpr uint32 kParallelTileRowCount = 2;
            /** @brief 보관 칸의 눈금입니다(`StoredTexel`). */
            static constexpr float32 kStoredHeightPerMeter    = 1000.0f;
            static constexpr float32 kStoredFillSpeedPerMeter = 10000.0f;
            static constexpr float32 kStoredWetScale          = 1000.0f;
            /** @brief `int16` · `uint16` 칸의 가장 큰 값입니다. */
            static constexpr float32 kStoredHeightLimit = 32767.0f;
            static constexpr float32 kStoredRateLimit   = 65535.0f;

            /** @brief 음수도 내림하는 타일 번호입니다. */
            static int32 toStoredTile( int32 cell )
            {
                const int32 size = static_cast<int32>( SurfaceDeformGrid::kDirtyTileSize );
                return ( cell >= 0 ? cell : cell - size + 1 ) / size;
            }

            static uint16 toStoredRate( float32 value, float32 scale )
            {
                return static_cast<uint16>( MathUtil::clamp( value * scale + 0.5f, 0.0f, kStoredRateLimit ) );
            }
        };
    } // namespace

    void SurfaceDeformGrid::Texel::advance( float32 seconds )
    {
        const float32 step = _fillSpeed * seconds;
        _height            = _height < 0.0f ? MathUtil::min( _height + step, 0.0f ) : MathUtil::max( _height - step, 0.0f );
        _wet               = MathUtil::max( _wet - _drySpeed * seconds, 0.0f );
    }

    SurfaceDeformGrid::StoredTexel SurfaceDeformGrid::encodeTexel( uint16 cell, const Texel& texel )
    {
        StoredTexel stored{};
        stored._cell      = cell;
        stored._height    = static_cast<int16>( MathUtil::clamp( MathUtil::round( texel._height * SurfaceDeformGridInternal::kStoredHeightPerMeter ),
                                                                 -SurfaceDeformGridInternal::kStoredHeightLimit, SurfaceDeformGridInternal::kStoredHeightLimit ) );
        stored._fillSpeed = SurfaceDeformGridInternal::toStoredRate( texel._fillSpeed, SurfaceDeformGridInternal::kStoredFillSpeedPerMeter );
        stored._wet       = SurfaceDeformGridInternal::toStoredRate( texel._wet, SurfaceDeformGridInternal::kStoredWetScale );
        stored._drySpeed  = SurfaceDeformGridInternal::toStoredRate( texel._drySpeed, SurfaceDeformGridInternal::kStoredWetScale );
        return stored;
    }

    SurfaceDeformGrid::Texel SurfaceDeformGrid::decodeTexel( const StoredTexel& stored )
    {
        Texel texel{};
        texel._height    = static_cast<float32>( stored._height ) / SurfaceDeformGridInternal::kStoredHeightPerMeter;
        texel._fillSpeed = static_cast<float32>( stored._fillSpeed ) / SurfaceDeformGridInternal::kStoredFillSpeedPerMeter;
        texel._wet       = static_cast<float32>( stored._wet ) / SurfaceDeformGridInternal::kStoredWetScale;
        texel._drySpeed  = static_cast<float32>( stored._drySpeed ) / SurfaceDeformGridInternal::kStoredWetScale;
        return texel;
    }

    struct SurfaceDeformGrid::FillJob
    {
        const SurfaceDeformGrid* _pGrid{ nullptr }; ///< 타일 사각형만 읽는다
        span<Texel>              _texel{};
        GridTopology             _grid{};
        float32                  _deltaTime{ 0.0f };
        span<uint8>              _activeTile{}; ///< 타일 행 하나는 작업 하나만 읽고 쓴다(`_dirtyTile` 도 같다)
        span<uint8>              _dirtyTile{};
        uint32                   _tileCount{ 0 };
        uint32                   _firstTileRow{ 0 };

        /** @brief 타일 행 [@p startRow, @p endRow)(`_firstTileRow` 기준)의 자국이 남은 타일을 메웁니다(워커). 읽는 것: 격자 모양. 쓰는 것: 제 타일 행의 칸 · 두 타일 깃발뿐이다. */
        void fillTileRows( uint32 startRow, uint32 endRow );
    };

    SurfaceDeformGrid::SurfaceDeformGrid()
        : _listTexel{}
        , _resolution{ 0 }
        , _extent{ 0.0f }
        , _texelSize{ 0.0f }
        , _originCellX{ 0 }
        , _originCellZ{ 0 }
        , _listActiveTile{}
        , _listDirtyTile{}
        , _listStoredTile{}
        , _clock{ 0.0 }
        , _storeShiftX{ 0 }
        , _storeShiftZ{ 0 }
        , _storedTexelCount{ 0 }
        , _storeByteBudget{ 0 }
    {
    }

    void SurfaceDeformGrid::reset( uint32 resolution, float32 extent, float32 centerX, float32 centerZ )
    {
        _resolution = resolution;
        _extent     = extent;
        _texelSize  = extent / static_cast<float32>( resolution );
        _listTexel.assign( static_cast<size_t>( resolution ) * resolution, Texel{} );
        const int32 half = static_cast<int32>( resolution / 2 );
        _originCellX     = toWorldCell( centerX ) - half;
        _originCellZ     = toWorldCell( centerZ ) - half;
        _listActiveTile.assign( static_cast<size_t>( getTileCount() ) * getTileCount(), SW_FALSE );
        _listDirtyTile.assign( static_cast<size_t>( getTileCount() ) * getTileCount(), SW_TRUE );
        _listStoredTile.clear();
        _clock            = 0.0;
        _storeShiftX      = 0;
        _storeShiftZ      = 0;
        _storedTexelCount = 0;
    }

    bool SurfaceDeformGrid::recenter( float32 centerX, float32 centerZ )
    {
        const int32 half    = static_cast<int32>( _resolution / 2 );
        const int32 shiftX  = toWorldCell( centerX ) - half - _originCellX;
        const int32 shiftZ  = toWorldCell( centerZ ) - half - _originCellZ;
        const int32 extentN = static_cast<int32>( _resolution );
        if ( shiftX == 0 && shiftZ == 0 )
            return false;
        _originCellX += shiftX;
        _originCellZ += shiftZ;
        // 옛 칸 (x, z) 는 새 칸 (x - shiftX, z - shiftZ) 다. 사본에서 읽어 겹치는 칸은 옮기고 벗어나는 칸은 보관한다(움직임은 드물다. 창 너비의 일부만큼 벗어날 때).
        const vector<Texel> listOldTexel = _listTexel;
        _listTexel.assign( listOldTexel.size(), Texel{} );
        _listActiveTile.assign( _listActiveTile.size(), SW_FALSE ); // 옛 자리의 깃발이다 — 옮겨 놓는 칸마다 새 자리에서 다시 켠다
        uint32 lastTile = 0;
        for ( int32 oldZ = 0; oldZ < extentN; ++oldZ )
        {
            const int32 z = oldZ - shiftZ;
            for ( int32 oldX = 0; oldX < extentN; ++oldX )
            {
                const Texel& old = listOldTexel[toIndex( static_cast<uint32>( oldX ), static_cast<uint32>( oldZ ) )];
                if ( old.isMarked() == false )
                    continue;
                const int32 x       = oldX - shiftX;
                const bool  bInside = 0 <= x && x < extentN && 0 <= z && z < extentN;
                if ( bInside == false )
                {
                    storeTexel( _originCellX + x, _originCellZ + z, old, lastTile );
                    continue;
                }
                _listTexel[toIndex( static_cast<uint32>( x ), static_cast<uint32>( z ) )] = old;
                markActiveAt( static_cast<uint32>( x ), static_cast<uint32>( z ) );
            }
        }
        restoreStoredTexels();
        trimStore();
        _listDirtyTile.assign( _listDirtyTile.size(), SW_TRUE ); // 창이 움직이면 모든 칸의 월드 자리가 바뀐다
        return true;
    }

    void SurfaceDeformGrid::storeTexel( int32 cellX, int32 cellZ, const Texel& texel, uint32& inoutLastTile )
    {
        if ( _storeByteBudget == 0 )
            return;
        const int32 storedX = cellX - _storeShiftX;
        const int32 storedZ = cellZ - _storeShiftZ;
        const int32 tileX   = SurfaceDeformGridInternal::toStoredTile( storedX );
        const int32 tileZ   = SurfaceDeformGridInternal::toStoredTile( storedZ );
        const auto  isSame  = [tileX, tileZ]( const StoredTile& tile )
        { return tile._tileX == tileX && tile._tileZ == tileZ; };
        if ( inoutLastTile >= _listStoredTile.size() || isSame( _listStoredTile[inoutLastTile] ) == false )
        {
            inoutLastTile = 0;
            while ( inoutLastTile < _listStoredTile.size() && isSame( _listStoredTile[inoutLastTile] ) == false )
            {
                ++inoutLastTile;
            }
            if ( inoutLastTile == _listStoredTile.size() )
            {
                StoredTile added{};
                added._tileX = tileX;
                added._tileZ = tileZ;
                added._time  = _clock;
                _listStoredTile.push_back( std::move( added ) );
            }
        }
        StoredTile& tile = _listStoredTile[inoutLastTile];
        if ( tile._time != _clock )
        {
            // 새 칸을 더하기 전에 있던 칸의 기준 시각을 지금으로 당긴다.
            const float32 elapsed = static_cast<float32>( _clock - tile._time );
            for ( StoredTexel& stored : tile._listTexel )
            {
                Texel advanced = decodeTexel( stored );
                advanced.advance( elapsed );
                stored = encodeTexel( stored._cell, advanced );
            }
            tile._time = _clock;
        }
        const int32 size = static_cast<int32>( kDirtyTileSize );
        const int32 cell = ( storedZ - tileZ * size ) * size + ( storedX - tileX * size );
        tile._listTexel.push_back( encodeTexel( static_cast<uint16>( cell ), texel ) );
        ++_storedTexelCount;
    }

    void SurfaceDeformGrid::restoreStoredTexels()
    {
        const int32 extentN = static_cast<int32>( _resolution );
        const int32 size    = static_cast<int32>( kDirtyTileSize );
        for ( size_t index = _listStoredTile.size(); index > 0; --index )
        {
            StoredTile& tile       = _listStoredTile[index - 1];
            const int32 baseX      = tile._tileX * size + _storeShiftX - _originCellX; // 타일 첫 칸의 창 안 번호
            const int32 baseZ      = tile._tileZ * size + _storeShiftZ - _originCellZ;
            const bool  bOverlapsX = baseX < extentN && baseX + size > 0;
            const bool  bOverlapsZ = baseZ < extentN && baseZ + size > 0;
            if ( bOverlapsX == false || bOverlapsZ == false )
                continue;
            const float32 elapsed = static_cast<float32>( _clock - tile._time );
            size_t        kept    = 0;
            for ( const StoredTexel& stored : tile._listTexel )
            {
                const int32 x       = baseX + static_cast<int32>( stored._cell ) % size;
                const int32 z       = baseZ + static_cast<int32>( stored._cell ) / size;
                const bool  bInside = 0 <= x && x < extentN && 0 <= z && z < extentN;
                if ( bInside == false )
                {
                    tile._listTexel[kept++] = stored;
                    continue;
                }
                --_storedTexelCount;
                Texel texel = decodeTexel( stored );
                texel.advance( elapsed );
                if ( texel.isMarked() == false )
                    continue;
                _listTexel[toIndex( static_cast<uint32>( x ), static_cast<uint32>( z ) )] = texel;
                markActiveAt( static_cast<uint32>( x ), static_cast<uint32>( z ) );
            }
            tile._listTexel.resize( kept );
            if ( kept == 0 )
                VectorUtil::removeAtSwap( _listStoredTile, index - 1 );
        }
    }

    void SurfaceDeformGrid::trimStore()
    {
        while ( _storedTexelCount * sizeof( StoredTexel ) > _storeByteBudget && _listStoredTile.empty() == false )
        {
            size_t oldest = 0;
            for ( size_t index = 1; index < _listStoredTile.size(); ++index )
            {
                if ( _listStoredTile[index]._time < _listStoredTile[oldest]._time )
                    oldest = index;
            }
            _storedTexelCount -= static_cast<uint32>( _listStoredTile[oldest]._listTexel.size() );
            VectorUtil::removeAtSwap( _listStoredTile, oldest );
        }
    }

    void SurfaceDeformGrid::applyStamp( const SurfaceStampDef& def, float32 centerX, float32 centerZ, float32 yaw, float32 length, float32 phase )
    {
        if ( isReady() == false || def.isSet() == false )
            return;
        const TexelRect stamped = computeReachRect( centerX, centerZ, def.computeInfluenceRadius( length ) );
        if ( stamped.isEmpty() )
            return;
        // 요 규칙(OrientationUtil): 앞 = (sin, 0, cos), 오른쪽 = (cos, 0, -sin).
        const float32 sinYaw  = MathUtil::sin( yaw );
        const float32 cosYaw  = MathUtil::cos( yaw );
        const float2  origin  = getOrigin();
        bool          bChange = false;
        for ( uint32 z = stamped._minZ; z < stamped._maxZ; ++z )
        {
            const float32 offsetZ = origin._y + ( static_cast<float32>( z ) + 0.5f ) * _texelSize - centerZ;
            for ( uint32 x = stamped._minX; x < stamped._maxX; ++x )
            {
                const float32 offsetX = origin._x + ( static_cast<float32>( x ) + 0.5f ) * _texelSize - centerX;
                const float32 right   = offsetX * cosYaw - offsetZ * sinYaw;
                const float32 forward = offsetX * sinYaw + offsetZ * cosYaw;
                const float32 height  = def.computeHeight( right, forward, length, phase );
                Texel&        texel   = _listTexel[toIndex( x, z )];
                // 꺼짐은 더 깊은 쪽, 솟음은 꺼지지 않은 칸에서만 더 높은 쪽 — 다른 자국의 테두리가 자국을 메우지 않는다.
                const bool bSinks  = height < 0.0f && height < texel._height;
                const bool bRaises = height > 0.0f && texel._height >= 0.0f && height > texel._height;
                if ( bSinks == false && bRaises == false )
                    continue;
                texel._height    = height;
                texel._fillSpeed = def._fillSpeed;
                bChange          = true;
            }
        }
        if ( bChange == false )
            return;
        markStamped( stamped );
    }

    SurfaceDeformGrid::TexelRect SurfaceDeformGrid::computeReachRect( float32 centerX, float32 centerZ, float32 reach ) const
    {
        const int32 extent = static_cast<int32>( _resolution );
        const int32 minX   = MathUtil::max( toWorldCell( centerX - reach ) - _originCellX, 0 );
        const int32 minZ   = MathUtil::max( toWorldCell( centerZ - reach ) - _originCellZ, 0 );
        const int32 maxX   = MathUtil::min( toWorldCell( centerX + reach ) - _originCellX + 1, extent );
        const int32 maxZ   = MathUtil::min( toWorldCell( centerZ + reach ) - _originCellZ + 1, extent );
        if ( minX >= maxX || minZ >= maxZ )
            return TexelRect{};
        return TexelRect{ static_cast<uint32>( minX ), static_cast<uint32>( minZ ), static_cast<uint32>( maxX ), static_cast<uint32>( maxZ ) };
    }

    void SurfaceDeformGrid::applyWetPrint( float32 centerX, float32 centerZ, float32 yaw, const float2& size, float32 wetness, float32 drySpeed )
    {
        const float32 halfWidth   = size._x * 0.5f;
        const float32 halfLength  = size._y * 0.5f;
        const float32 strength    = MathUtil::clamp( wetness, 0.0f, 1.0f );
        const bool    bEmptyStamp = halfWidth <= 0.0f || halfLength <= 0.0f || strength <= 0.0f;
        if ( isReady() == false || bEmptyStamp )
            return;
        const TexelRect stamped = computeReachRect( centerX, centerZ, MathUtil::max( halfWidth, halfLength ) );
        if ( stamped.isEmpty() )
            return;
        // 요 규칙은 applyStamp 와 같다: 앞 = (sin, 0, cos), 오른쪽 = (cos, 0, -sin).
        const float32 sinYaw  = MathUtil::sin( yaw );
        const float32 cosYaw  = MathUtil::cos( yaw );
        const float2  origin  = getOrigin();
        bool          bChange = false;
        for ( uint32 z = stamped._minZ; z < stamped._maxZ; ++z )
        {
            const float32 offsetZ = origin._y + ( static_cast<float32>( z ) + 0.5f ) * _texelSize - centerZ;
            for ( uint32 x = stamped._minX; x < stamped._maxX; ++x )
            {
                const float32 offsetX = origin._x + ( static_cast<float32>( x ) + 0.5f ) * _texelSize - centerX;
                const float32 right   = ( offsetX * cosYaw - offsetZ * sinYaw ) / halfWidth;
                const float32 forward = ( offsetX * sinYaw + offsetZ * cosYaw ) / halfLength;
                const float32 inside  = 1.0f - ( right * right + forward * forward );
                if ( inside <= 0.0f )
                    continue;
                const float32 wet   = strength * MathUtil::min( inside / SurfaceDeformGridInternal::kWetPrintEdgeFade, 1.0f );
                Texel&        texel = _listTexel[toIndex( x, z )];
                if ( wet <= texel._wet )
                    continue;
                texel._wet      = wet;
                texel._drySpeed = drySpeed;
                bChange         = true;
            }
        }
        if ( bChange == false )
            return;
        markStamped( stamped );
    }

    void SurfaceDeformGrid::applyWorldOffset( float32 deltaX, float32 deltaZ )
    {
        if ( isReady() == false )
            return;
        const int32 cellX = MathUtil::roundToInt<int32>( deltaX / _texelSize );
        const int32 cellZ = MathUtil::roundToInt<int32>( deltaZ / _texelSize );
        _originCellX += cellX;
        _originCellZ += cellZ;
        _storeShiftX += cellX;
        _storeShiftZ += cellZ;
    }

    void SurfaceDeformGrid::fill( float32 deltaTime )
    {
        if ( deltaTime <= 0.0f )
            return;
        _clock += deltaTime;
        // 자국이 남은 타일이 있는 타일 행의 범위 — 자국이 없는 격자는 깃발(타일 수)만 보고 끝난다.
        const uint32 tileCount = getTileCount();
        uint32       firstRow  = tileCount;
        uint32       endRow    = 0;
        for ( uint32 tileZ = 0; tileZ < tileCount; ++tileZ )
        {
            bool bRowActive = false;
            for ( uint32 tileX = 0; tileX < tileCount && bRowActive == false; ++tileX )
            {
                bRowActive = _listActiveTile[static_cast<size_t>( tileZ ) * tileCount + tileX] == SW_TRUE;
            }
            if ( bRowActive == false )
                continue;
            firstRow = MathUtil::min( firstRow, tileZ );
            endRow   = tileZ + 1;
        }
        if ( firstRow >= endRow )
            return;
        // 메운 칸은 지난번 모습과 다르다 — 자국이 있는 타일을 보낼 타일로 적고, 자국이 다 메워진 타일의 깃발을 끈다.
        // 칸은 서로 읽지 않는다 — 타일 행을 작업 풀이 나눠 돌고 작업은 제 타일 행의 칸과 깃발만 쓴다(잠금도 모아 합칠 것도 없다).
        FillJob job;
        job._pGrid        = this;
        job._texel        = span<Texel>( _listTexel );
        job._grid         = getTopology();
        job._deltaTime    = deltaTime;
        job._activeTile   = span<uint8>( _listActiveTile );
        job._dirtyTile    = span<uint8>( _listDirtyTile );
        job._tileCount    = tileCount;
        job._firstTileRow = firstRow;
        engine::parallelFor( endRow - firstRow, ParallelSchedule::serialBelow( SurfaceDeformGridInternal::kParallelTileRowCount ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &FillJob::fillTileRows, &job ) );
    }

    void SurfaceDeformGrid::FillJob::fillTileRows( uint32 startRow, uint32 endRow )
    {
        for ( uint32 tileZ = _firstTileRow + startRow; tileZ < _firstTileRow + endRow; ++tileZ )
        {
            for ( uint32 tileX = 0; tileX < _tileCount; ++tileX )
            {
                const size_t tile = static_cast<size_t>( tileZ ) * _tileCount + tileX;
                if ( _activeTile[tile] == SW_FALSE )
                    continue; // 자국이 없는 타일은 칸을 읽지 않는다
                const TexelRect rect         = _pGrid->getTileRect( tileX, tileZ );
                bool            bStillMarked = false;
                for ( uint32 z = rect._minZ; z < rect._maxZ; ++z )
                {
                    for ( uint32 x = rect._minX; x < rect._maxX; ++x )
                    {
                        Texel& texel = _texel[_grid.toOffset( static_cast<int32>( x ), static_cast<int32>( z ) )];
                        if ( texel.isMarked() == false )
                            continue;
                        _dirtyTile[tile] = SW_TRUE;
                        texel.advance( _deltaTime );
                        bStillMarked = bStillMarked || texel.isMarked();
                    }
                }
                _activeTile[tile] = bStillMarked ? SW_TRUE : SW_FALSE;
            }
        }
    }

    void SurfaceDeformGrid::markStamped( const TexelRect& rect )
    {
        if ( rect.isEmpty() )
            return;
        const uint32 tileCount = getTileCount();
        for ( uint32 tileZ = rect._minZ / kDirtyTileSize; tileZ <= ( rect._maxZ - 1 ) / kDirtyTileSize; ++tileZ )
        {
            for ( uint32 tileX = rect._minX / kDirtyTileSize; tileX <= ( rect._maxX - 1 ) / kDirtyTileSize; ++tileX )
            {
                const size_t tile     = static_cast<size_t>( tileZ ) * tileCount + tileX;
                _listActiveTile[tile] = SW_TRUE;
                _listDirtyTile[tile]  = SW_TRUE;
            }
        }
    }

    void SurfaceDeformGrid::markActiveAt( uint32 x, uint32 z )
    {
        _listActiveTile[static_cast<size_t>( z / kDirtyTileSize ) * getTileCount() + x / kDirtyTileSize] = SW_TRUE;
    }

    SurfaceDeformGrid::TexelRect SurfaceDeformGrid::getTileRect( uint32 tileX, uint32 tileZ ) const
    {
        return TexelRect{ tileX * kDirtyTileSize, tileZ * kDirtyTileSize, MathUtil::min( ( tileX + 1 ) * kDirtyTileSize, _resolution ), MathUtil::min( ( tileZ + 1 ) * kDirtyTileSize, _resolution ) };
    }

    bool SurfaceDeformGrid::hasDirtyRect() const
    {
        return ContainerUtil::containsIf( _listDirtyTile, []( uint8 bDirty )
        { return bDirty == SW_TRUE; } );
    }

    void SurfaceDeformGrid::collectDirtyRects( vector<TexelRect>& outListRect ) const
    {
        outListRect.clear();
        const uint32 tileCount = getTileCount();
        for ( uint32 tileZ = 0; tileZ < tileCount; ++tileZ )
        {
            const uint8* const pRow = _listDirtyTile.data() + static_cast<size_t>( tileZ ) * tileCount;
            for ( uint32 tileX = 0; tileX < tileCount; ++tileX )
            {
                if ( pRow[tileX] == SW_FALSE )
                    continue;
                const uint32 startX = tileX;
                while ( tileX + 1 < tileCount && pRow[tileX + 1] == SW_TRUE )
                {
                    ++tileX;
                }
                const TexelRect rect{ startX * kDirtyTileSize, tileZ * kDirtyTileSize, MathUtil::min( ( tileX + 1 ) * kDirtyTileSize, _resolution ),
                                      MathUtil::min( ( tileZ + 1 ) * kDirtyTileSize, _resolution ) };
                // 바로 윗 행의 같은 폭 사각형에 잇는다 — 창을 옮긴 뒤처럼 모두 바뀌면 사각형 하나다.
                bool bMerged = false;
                for ( TexelRect& above : outListRect )
                {
                    const bool bSameColumns = above._minX == rect._minX && above._maxX == rect._maxX;
                    if ( bSameColumns && above._maxZ == rect._minZ )
                    {
                        above._maxZ = rect._maxZ;
                        bMerged     = true;
                        break;
                    }
                }
                if ( bMerged == false )
                    outListRect.push_back( rect );
            }
        }
    }

    void SurfaceDeformGrid::clearDirtyRect()
    {
        _listDirtyTile.assign( _listDirtyTile.size(), SW_FALSE );
    }

    bool SurfaceDeformGrid::findIndexAt( float32 x, float32 z, uint32& outIndex ) const
    {
        if ( isReady() == false )
            return false;
        const optional<int32> found = getTopology().findIndex( toWorldCell( x ) - _originCellX, toWorldCell( z ) - _originCellZ );
        if ( found.has_value() == false )
            return false;
        outIndex = static_cast<uint32>( *found );
        return true;
    }

    GridTopology SurfaceDeformGrid::getTopology() const
    {
        return GridTopology( static_cast<int32>( _resolution ), static_cast<int32>( _resolution ) );
    }

    uint32 SurfaceDeformGrid::toIndex( uint32 x, uint32 z ) const
    {
        return static_cast<uint32>( getTopology().toIndex( static_cast<int32>( x ), static_cast<int32>( z ) ) );
    }

    float32 SurfaceDeformGrid::getHeightAt( float32 x, float32 z ) const
    {
        uint32 index = 0;
        return findIndexAt( x, z, index ) ? _listTexel[index]._height : 0.0f;
    }

    float32 SurfaceDeformGrid::getWetnessAt( float32 x, float32 z ) const
    {
        uint32 index = 0;
        return findIndexAt( x, z, index ) ? _listTexel[index]._wet : 0.0f;
    }

    uint32 SurfaceDeformGrid::countWetTexels() const
    {
        // 젖은 칸은 자국이 남은 타일에만 있다.
        uint32       wetCount  = 0;
        const uint32 tileCount = getTileCount();
        for ( uint32 tile = 0; tile < static_cast<uint32>( _listActiveTile.size() ); ++tile )
        {
            if ( _listActiveTile[tile] == SW_FALSE )
                continue;
            const TexelRect rect = getTileRect( tile % tileCount, tile / tileCount );
            for ( uint32 z = rect._minZ; z < rect._maxZ; ++z )
            {
                for ( uint32 x = rect._minX; x < rect._maxX; ++x )
                {
                    wetCount += _listTexel[toIndex( x, z )]._wet > 0.0f ? 1u : 0u;
                }
            }
        }
        return wetCount;
    }

    float32 SurfaceDeformGrid::computeMaxDepthNear( float32 centerX, float32 centerZ, float32 halfSize ) const
    {
        if ( isReady() == false )
            return 0.0f;
        const TexelRect reach   = computeReachRect( centerX, centerZ, halfSize ); // 창과 겹치지 않으면 빈 사각형이라 아래가 돌지 않는다
        float32         deepest = 0.0f;
        for ( uint32 z = reach._minZ; z < reach._maxZ; ++z )
        {
            for ( uint32 x = reach._minX; x < reach._maxX; ++x )
            {
                deepest = MathUtil::max( deepest, -_listTexel[toIndex( x, z )]._height );
            }
        }
        return deepest;
    }

    void SurfaceDeformGrid::writeTexels( const TexelRect& rect, float32 depthRange, vector<uint8>& outListByte ) const
    {
        outListByte.assign( static_cast<size_t>( rect.getWidth() ) * rect.getHeight() * 4, 255 );
        constexpr float32 kTexelMax = SurfaceDeformGridInternal::kTexelMax;
        const float32     scale     = depthRange > 0.0f ? kTexelMax / depthRange : 0.0f;
        size_t            byte      = 0;
        for ( uint32 z = rect._minZ; z < rect._maxZ; ++z )
        {
            for ( uint32 x = rect._minX; x < rect._maxX; ++x )
            {
                const Texel&  texel   = _listTexel[toIndex( x, z )];
                const float32 sink    = MathUtil::clamp( -texel._height * scale, 0.0f, kTexelMax );
                const float32 raise   = MathUtil::clamp( texel._height * scale, 0.0f, kTexelMax );
                const float32 wet     = MathUtil::clamp( texel._wet * kTexelMax, 0.0f, kTexelMax );
                outListByte[byte]     = MathUtil::roundToInt<uint8>( kTexelMax - sink );
                outListByte[byte + 1] = MathUtil::roundToInt<uint8>( kTexelMax - raise );
                outListByte[byte + 2] = MathUtil::roundToInt<uint8>( kTexelMax - wet );
                byte += 4;
            }
        }
    }

    float2 SurfaceDeformGrid::getOrigin() const
    {
        return float2{ static_cast<float32>( _originCellX ) * _texelSize, static_cast<float32>( _originCellZ ) * _texelSize };
    }

    int32 SurfaceDeformGrid::toWorldCell( float32 world ) const
    {
        return GridTopology::floorToCoordinate( world / _texelSize );
    }
} // namespace sw
