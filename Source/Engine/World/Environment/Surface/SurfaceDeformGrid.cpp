#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceDeformGrid.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/SpinLock.h"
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
        span<Texel>          _texel{};
        TexelRect            _rect{}; ///< 메울 사각형(시작 때의 활성 사각형)
        GridTopology         _grid{};
        float32              _deltaTime{ 0.0f };
        span<uint8>          _dirtyTile{}; ///< 타일 행 하나는 작업 하나만 쓴다
        uint32               _tileCount{ 0 };
        uint32               _firstTileRow{ 0 };
        SpinLock             _lock;
        TexelRect _remaining SW_GUARDED_BY( _lock ){}; ///< 아직 남은 칸의 사각형

        /** @brief 사각형의 타일 행 [@p startRow, @p endRow)(`_firstTileRow` 기준)를 메웁니다(워커). */
        void fillTileRows( uint32 startRow, uint32 endRow );
    };

    void SurfaceDeformGrid::TexelRect::merge( const TexelRect& other )
    {
        if ( other.isEmpty() )
            return;
        if ( isEmpty() )
        {
            *this = other;
            return;
        }
        _minX = MathUtil::min( _minX, other._minX );
        _minZ = MathUtil::min( _minZ, other._minZ );
        _maxX = MathUtil::max( _maxX, other._maxX );
        _maxZ = MathUtil::max( _maxZ, other._maxZ );
    }

    SurfaceDeformGrid::SurfaceDeformGrid()
        : _listTexel{}
        , _resolution{ 0 }
        , _extent{ 0.0f }
        , _texelSize{ 0.0f }
        , _originCellX{ 0 }
        , _originCellZ{ 0 }
        , _activeRect{}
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
        _activeRect      = TexelRect{};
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
        TexelRect moved;
        uint32    lastTile = 0;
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
                moved.merge( TexelRect{ static_cast<uint32>( x ), static_cast<uint32>( z ), static_cast<uint32>( x ) + 1, static_cast<uint32>( z ) + 1 } );
            }
        }
        restoreStoredTexels( moved );
        trimStore();
        _activeRect = moved;
        markDirty( TexelRect{ 0, 0, _resolution, _resolution } );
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

    void SurfaceDeformGrid::restoreStoredTexels( TexelRect& inoutRect )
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
                inoutRect.merge( TexelRect{ static_cast<uint32>( x ), static_cast<uint32>( z ), static_cast<uint32>( x ) + 1, static_cast<uint32>( z ) + 1 } );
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
        _activeRect.merge( stamped );
        markDirty( stamped );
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
        _activeRect.merge( stamped );
        markDirty( stamped );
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
        if ( _activeRect.isEmpty() )
            return;
        // 메운 칸은 지난번 모습과 다르다 — 자국이 있는 타일을 보낼 타일로 적고, 아직 남은 칸으로 사각형을 줄인다.
        // 칸은 서로 읽지 않는다 — 행 묶음을 작업 풀이 나눠 돌고, 남은 사각형은 구간마다 모아 합친다(합은 차례와 무관해 결과가 같다).
        FillJob job;
        job._texel                = span<Texel>( _listTexel );
        job._rect                 = _activeRect;
        job._grid                 = getTopology();
        job._deltaTime            = deltaTime;
        job._dirtyTile            = span<uint8>( _listDirtyTile );
        job._tileCount            = getTileCount();
        job._firstTileRow         = _activeRect._minZ / kDirtyTileSize;
        const uint32 tileRowCount = ( _activeRect._maxZ - 1 ) / kDirtyTileSize + 1 - job._firstTileRow;
        engine::parallelFor( tileRowCount, ParallelSchedule::serialBelow( SurfaceDeformGridInternal::kParallelTileRowCount ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &FillJob::fillTileRows, &job ) );
        ScopedLock<SpinLock> lock{ job._lock };
        _activeRect = job._remaining;
    }

    void SurfaceDeformGrid::FillJob::fillTileRows( uint32 startRow, uint32 endRow )
    {
        TexelRect    remaining;
        const uint32 startZ = MathUtil::max( _rect._minZ, ( _firstTileRow + startRow ) * kDirtyTileSize );
        const uint32 endZ   = MathUtil::min( _rect._maxZ, ( _firstTileRow + endRow ) * kDirtyTileSize );
        for ( uint32 z = startZ; z < endZ; ++z )
        {
            for ( uint32 x = _rect._minX; x < _rect._maxX; ++x )
            {
                Texel& texel = _texel[_grid.toOffset( static_cast<int32>( x ), static_cast<int32>( z ) )];
                if ( texel.isMarked() == false )
                    continue;
                _dirtyTile[( z / kDirtyTileSize ) * _tileCount + x / kDirtyTileSize] = SW_TRUE;
                texel.advance( _deltaTime );
                if ( texel.isMarked() )
                    remaining.merge( TexelRect{ x, z, x + 1, z + 1 } );
            }
        }
        ScopedLock<SpinLock> lock{ _lock };
        _remaining.merge( remaining );
    }

    void SurfaceDeformGrid::markDirty( const TexelRect& rect )
    {
        if ( rect.isEmpty() )
            return;
        const uint32 tileCount = getTileCount();
        for ( uint32 tileZ = rect._minZ / kDirtyTileSize; tileZ <= ( rect._maxZ - 1 ) / kDirtyTileSize; ++tileZ )
        {
            for ( uint32 tileX = rect._minX / kDirtyTileSize; tileX <= ( rect._maxX - 1 ) / kDirtyTileSize; ++tileX )
            {
                _listDirtyTile[static_cast<size_t>( tileZ ) * tileCount + tileX] = SW_TRUE;
            }
        }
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
        uint32 wetCount = 0;
        for ( uint32 z = _activeRect._minZ; z < _activeRect._maxZ; ++z )
        {
            for ( uint32 x = _activeRect._minX; x < _activeRect._maxX; ++x )
            {
                wetCount += _listTexel[toIndex( x, z )]._wet > 0.0f ? 1u : 0u;
            }
        }
        return wetCount;
    }

    float32 SurfaceDeformGrid::computeMaxDepthNear( float32 centerX, float32 centerZ, float32 halfSize ) const
    {
        if ( isReady() == false || _activeRect.isEmpty() )
            return 0.0f;
        // 자국이 남은 사각형과 겹치는 칸만 본다.
        const int32 minX    = MathUtil::max( toWorldCell( centerX - halfSize ) - _originCellX, static_cast<int32>( _activeRect._minX ) );
        const int32 minZ    = MathUtil::max( toWorldCell( centerZ - halfSize ) - _originCellZ, static_cast<int32>( _activeRect._minZ ) );
        const int32 maxX    = MathUtil::min( toWorldCell( centerX + halfSize ) - _originCellX + 1, static_cast<int32>( _activeRect._maxX ) );
        const int32 maxZ    = MathUtil::min( toWorldCell( centerZ + halfSize ) - _originCellZ + 1, static_cast<int32>( _activeRect._maxZ ) );
        float32     deepest = 0.0f;
        for ( int32 z = minZ; z < maxZ; ++z )
        {
            for ( int32 x = minX; x < maxX; ++x )
            {
                deepest = MathUtil::max( deepest, -_listTexel[toIndex( static_cast<uint32>( x ), static_cast<uint32>( z ) )]._height );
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
