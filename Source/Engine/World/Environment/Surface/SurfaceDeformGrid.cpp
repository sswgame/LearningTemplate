#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceDeformGrid.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/span.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"

namespace sw
{
    namespace
    {
        struct SurfaceDeformGridInternal
        {
            static constexpr int32 kFullByte = 255;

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
            /** @brief 물결 걸음이 쓰는 안정 한계((속도 × 걸음 / 칸)² < 1/2)의 비율입니다 — 한계에 바짝 붙이면 반올림 오차가 자란다. */
            static constexpr float32 kRippleStability = 0.9f;
            /** @brief 고정 시간 하나를 나누는 걸음 수의 상한입니다. 넘겨야 풀리는 속도는 받지 않는다(창 전체가 일렁이면 걸음마다 모든 칸을 돈다). */
            static constexpr uint32 kRippleMaxStepsPerTick = 8;
            /** @brief 한 프레임에 걷는 고정 시간 수의 상한입니다(60 fps 에서 8 배속) — 프레임이 길어도 여기까지만 걷고 남은 시간은 버린다(밀린 걸음이 다음 프레임을 더 길게 만들지 않는다). */
            static constexpr uint32 kRippleMaxTicksPerAdvance = 8;
            /**
             * @brief 이번 · 다음 높이가 모두 이보다 작은 칸(m)은 0 으로 붙인다 — 고리 앞머리의 부동소수 꼬리가 걷는 사각형을 한 걸음에 한 칸씩 넓히지 않게 한다.
             * @details 보이는 문턱보다 훨씬 작아야 한다. 고리 앞의 칸은 여러 걸음에 걸쳐 조금씩 오르므로, 문턱이 크면 오르기 전에 0 으로 붙어 고리가 제자리에 선다.
             */
            static constexpr float32 kRippleNoiseHeight = MathUtil::kEpsilon;
            /** @brief 가장 높은 칸이 이보다 낮으면(m) 보이지 않는 물결이다 — 파장 0.6 m 고리의 기울기가 0.3° 아래다. */
            static constexpr float32 kRippleVisibleHeight = 5.0e-4f;
            /** @brief 보이지 않는 걸음이 이만큼 이어지면 잔잔한 수면으로 돌린다 — 제자리에서 오르내리는 물결이 0 을 지나는 한순간에 지우지 않는다. */
            static constexpr uint32 kRippleCalmStepCount = 30;
            /** @brief 누르는 모양 (1 − s²)²(1 − k s²)(s = 거리 / 반지름)의 k — 원판 위 적분이 0 이 되는 값이라 꺼진 부피만큼 둘레가 솟는다. */
            static constexpr float32 kRippleRimWeight = 4.0f;
            /** @brief 창 가장자리에서 물결을 줄이는 띠의 폭(칸)입니다 — 가장자리로 갈수록 높이를 줄여 되튀는 고리를 약하게 한다. */
            static constexpr int32 kRippleEdgeCells = 8;
            /** @brief 물결 걸음을 작업으로 나눌 타일 행 수의 문턱입니다 — 발걸음 하나의 고리(수십 행)는 나누지 않는다. */
            static constexpr uint32 kRippleParallelTileRowCount = 3;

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

            /** @brief 속도 @p speed 의 물결을 칸 크기 @p texelSize 에서 발산 없이 풀려면 고정 시간 하나를 나눌 걸음 수입니다. 속도가 0 이하면 0(끔)이고, 상한을 넘는 수는 상한 + 1 로 붙는다. */
            static uint32 computeStepCount( float32 texelSize, float32 speed )
            {
                using Internal = SurfaceDeformGridInternal;
                if ( speed <= 0.0f || texelSize <= 0.0f )
                    return 0;
                // 잦아듦은 안정 한계를 넓히기만 하므로 잦아듦이 없는 한계((속도 × 걸음 / 칸)² < 1/2)로 걸음을 정한다.
                const float32 cellsPerTick = speed * constant::time::kDefaultFixedStepSeconds / texelSize;
                const float32 stepCount    = MathUtil::ceil( cellsPerTick / MathUtil::sqrt( Internal::kRippleStability * 0.5f ) );
                return static_cast<uint32>( MathUtil::clamp( stepCount, 1.0f, static_cast<float32>( Internal::kRippleMaxStepsPerTick + 1 ) ) );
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
        span<Texel>              _listTexel{};
        GridTopology             _grid{};
        float32                  _deltaTime{ 0.0f };
        span<uint8>              _listActiveTile{}; ///< 타일 행 하나는 작업 하나만 읽고 쓴다(`_listDirtyTile` 도 같다)
        span<uint8>              _listDirtyTile{};
        uint32                   _tileCount{ 0 };
        uint32                   _firstTileRow{ 0 };

        /** @brief 타일 행 [@p startRow, @p endRow)(`_firstTileRow` 기준)의 자국이 남은 타일을 메웁니다(워커). 읽는 것: 격자 모양. 쓰는 것: 제 타일 행의 칸 · 두 타일 깃발뿐이다. */
        void fillTileRows( uint32 startRow, uint32 endRow ) const;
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
        , _offsetRemainderX{ 0.0f }
        , _offsetRemainderZ{ 0.0f }
        , _listActiveTile{}
        , _listDirtyTile{}
        , _listStoredTile{}
        , _clock{ 0.0 }
        , _storeShiftX{ 0 }
        , _storeShiftZ{ 0 }
        , _storedTexelCount{ 0 }
        , _storeByteBudget{ 0 }
        , _ripple{}
    {
    }

    void SurfaceDeformGrid::reset( uint32 resolution, float32 extent, float32 centerX, float32 centerZ )
    {
        _resolution = resolution;
        _extent     = extent;
        _texelSize  = extent / static_cast<float32>( resolution );
        _listTexel.assign( static_cast<size_t>( resolution ) * resolution, Texel{} );
        const int32 half  = static_cast<int32>( resolution / 2 );
        _originCellX      = toWorldCell( centerX ) - half;
        _originCellZ      = toWorldCell( centerZ ) - half;
        _offsetRemainderX = 0.0f;
        _offsetRemainderZ = 0.0f;
        _listActiveTile.assign( static_cast<size_t>( getTileCount() ) * getTileCount(), SW_FALSE );
        _listDirtyTile.assign( static_cast<size_t>( getTileCount() ) * getTileCount(), SW_TRUE );
        _listStoredTile.clear();
        _clock            = 0.0;
        _storeShiftX      = 0;
        _storeShiftZ      = 0;
        _storedTexelCount = 0;
        _ripple.reset( resolution );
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
        _ripple.shift( shiftX, shiftZ );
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

    void SurfaceDeformGrid::RippleField::reset( uint32 resolution )
    {
        _listHeight.clear();
        _listPrevious.clear();
        _activeRect    = TexelRect{};
        _resolution    = resolution;
        _stepsPerTick  = 0;
        _calmStepCount = 0;
        _keepScale     = 0.0f;
        _previousScale = 0.0f;
        _neighborScale = 0.0f;
        _timeRemainder = 0.0f;
    }

    void SurfaceDeformGrid::RippleField::setMedium( float32 texelSize, float32 speed, float32 damping )
    {
        using Internal         = SurfaceDeformGridInternal;
        _stepsPerTick          = 0;
        const uint32 stepCount = SurfaceDeformGridInternal::computeStepCount( texelSize, speed );
        if ( stepCount == 0 )
            return;
        if ( stepCount > Internal::kRippleMaxStepsPerTick )
        {
            SW_LOG_ERROR_ID( "Surface.RippleMediumUnstable", "물결 속도 %# m/s 는 칸 크기 %# m 에서 프레임마다 %# 걸음 안에 풀 수 없어 물결을 끕니다", speed, texelSize,
                             Internal::kRippleMaxStepsPerTick );
            return;
        }
        // `RippleField` 머리말의 식이다 — spread 가 e, drag 가 μt + 2 이고, 세 값은 2e / drag 와 2 / drag 로 묶어 적었다:
        // (4 − 8e) / drag = 2 × (2 / drag − 2 × 2e / drag), (μt − 2) / (μt + 2) = 1 − 2 × (2 / drag).
        const float32 stepSeconds = constant::time::kDefaultFixedStepSeconds / static_cast<float32>( stepCount );
        const float32 cellsMoved  = speed * stepSeconds / texelSize;
        const float32 spread      = cellsMoved * cellsMoved;
        const float32 drag        = MathUtil::max( damping, 0.0f ) * stepSeconds + 2.0f;
        _stepsPerTick             = stepCount;
        _neighborScale            = 2.0f * spread / drag;
        _keepScale                = 2.0f * ( 2.0f / drag - 2.0f * _neighborScale );
        _previousScale            = 1.0f - 2.0f * ( 2.0f / drag );
    }

    SurfaceDeformGrid::TexelRect SurfaceDeformGrid::RippleField::press( float32 cellX, float32 cellZ, float32 radiusCells, float32 depth )
    {
        using Internal             = SurfaceDeformGridInternal;
        const bool bNothingToPress = radiusCells <= 0.0f || depth <= 0.0f;
        if ( _stepsPerTick == 0 || bNothingToPress )
            return TexelRect{};
        // 가장자리 한 줄은 늘 잔잔하다(걸음이 이웃 칸을 읽는다) — 안쪽 칸만 누른다.
        const int32 last = static_cast<int32>( _resolution ) - 1;
        const int32 minX = MathUtil::max( GridTopology::floorToCoordinate( cellX - radiusCells ), 1 );
        const int32 minZ = MathUtil::max( GridTopology::floorToCoordinate( cellZ - radiusCells ), 1 );
        const int32 maxX = MathUtil::min( GridTopology::floorToCoordinate( cellX + radiusCells ) + 1, last );
        const int32 maxZ = MathUtil::min( GridTopology::floorToCoordinate( cellZ + radiusCells ) + 1, last );
        if ( minX >= maxX || minZ >= maxZ )
            return TexelRect{};
        if ( _listHeight.empty() )
        {
            const size_t cellCount = static_cast<size_t>( _resolution ) * _resolution;
            _listHeight.assign( cellCount, 0.0f );
            _listPrevious.assign( cellCount, 0.0f );
        }
        const GridTopology grid( static_cast<int32>( _resolution ), static_cast<int32>( _resolution ) );
        bool               bPressed = false;
        for ( int32 z = minZ; z < maxZ; ++z )
        {
            const float32 offsetZ = static_cast<float32>( z ) + 0.5f - cellZ;
            for ( int32 x = minX; x < maxX; ++x )
            {
                const float32 offsetX = static_cast<float32>( x ) + 0.5f - cellX;
                const float32 ratio   = ( offsetX * offsetX + offsetZ * offsetZ ) / ( radiusCells * radiusCells ); // (거리 / 반지름)²
                if ( ratio >= 1.0f )
                    continue;
                // 가운데가 가장 깊고, 반지름 절반에서 0 을 지나 바깥이 솟고, 가장자리에서 기울기 없이 0 에 닿는다 — 모서리가 서면 칸 크기의 잔물결이 남는다.
                const float32 dent   = depth * ( 1.0f - ratio ) * ( 1.0f - ratio ) * ( 1.0f - Internal::kRippleRimWeight * ratio );
                const size_t  offset = grid.toOffset( x, z );
                // 두 벌을 함께 눌러 처음 속도가 0 이다 — 자국이 그 자리에서 고리로 풀린다.
                _listHeight[offset] -= dent;
                _listPrevious[offset] -= dent;
                bPressed = true;
            }
        }
        if ( bPressed == false )
            return TexelRect{};
        const TexelRect pressed{ static_cast<uint32>( minX ), static_cast<uint32>( minZ ), static_cast<uint32>( maxX ), static_cast<uint32>( maxZ ) };
        _activeRect.merge( pressed );
        return pressed;
    }

    void SurfaceDeformGrid::RippleField::advance( float32 deltaTime, span<uint8> listDirtyTile, uint32 tileCount )
    {
        using Internal = SurfaceDeformGridInternal;
        if ( _activeRect.isEmpty() )
        {
            _timeRemainder = 0.0f; // 잔잔한 동안 흐른 시간은 쌓지 않는다 — 다음 물결이 밀린 걸음을 몰아 걷지 않는다
            return;
        }
        if ( deltaTime <= 0.0f )
            return;
        _timeRemainder += deltaTime;
        const uint32 tickCount = static_cast<uint32>( MathUtil::min( _timeRemainder / constant::time::kDefaultFixedStepSeconds, static_cast<float32>( Internal::kRippleMaxTicksPerAdvance ) ) );
        _timeRemainder         = MathUtil::min( _timeRemainder - static_cast<float32>( tickCount ) * constant::time::kDefaultFixedStepSeconds, constant::time::kDefaultFixedStepSeconds );
        for ( uint32 stepIndex = 0; stepIndex < tickCount * _stepsPerTick; ++stepIndex )
        {
            if ( _activeRect.isEmpty() )
                break;
            step( listDirtyTile, tileCount );
        }
    }

    /** @brief 물결 걸음 한 번의 작업입니다 — 타일 행을 작업 풀이 나눠 걷고, 묶음마다 모은 일렁이는 사각형과 가장 높은 칸을 잠금 아래에서 합친다(합은 차례와 무관해 결과가 같다). */
    struct SurfaceDeformGrid::RippleField::StepJob
    {
        const float32*      _pHeight{ nullptr }; ///< 이번 걸음의 높이 — 걸음 동안 읽기만 한다
        float32*            _pNext{ nullptr };   ///< 지난 걸음 벌. 제 칸의 지난 값만 읽고 그 자리에 다음 걸음을 쓴다 — 이웃이 낡은 값을 읽지 않고, 작업끼리 겹쳐 쓰지 않는다
        GridTopology        _grid{};
        TexelRect           _rect{}; ///< 걷는 사각형
        float32             _keepScale{ 0.0f };
        float32             _previousScale{ 0.0f };
        span<uint8>         _listDirtyTile{}; ///< 타일 행 하나는 작업 하나만 쓴다
        float32             _neighborScale{ 0.0f };
        uint32              _tileCount{ 0 };
        uint32              _firstTileRow{ 0 };
        spin_lock           _lock;
        TexelRect _active   SW_GUARDED_BY( _lock ){};       ///< 걸은 뒤에도 0 이 아닌 칸(이번 · 다음)을 품는 사각형
        float32 _peakHeight SW_GUARDED_BY( _lock ){ 0.0f }; ///< 다음 걸음에서 가장 높은 칸의 크기(m)

        /** @brief 사각형의 타일 행 [@p startRow, @p endRow)(`_firstTileRow` 기준)를 걷고, 일렁이는 칸의 타일을 보낼 타일로 적습니다(워커). */
        void stepTileRows( uint32 startRow, uint32 endRow );
    };

    void SurfaceDeformGrid::RippleField::StepJob::stepTileRows( uint32 startRow, uint32 endRow )
    {
        using Internal   = SurfaceDeformGridInternal;
        const int32 last = _grid._width - 1;
        const int32 minX = static_cast<int32>( _rect._minX );
        const int32 maxX = static_cast<int32>( _rect._maxX );
        const int32 minZ = static_cast<int32>( MathUtil::max( _rect._minZ, ( _firstTileRow + startRow ) * kDirtyTileSize ) );
        const int32 maxZ = static_cast<int32>( MathUtil::min( _rect._maxZ, ( _firstTileRow + endRow ) * kDirtyTileSize ) );
        // 아직 일렁이는 칸의 범위(끝 포함). 비어 있으면 min > max 다.
        int32   activeMinX = maxX;
        int32   activeMinZ = maxZ;
        int32   activeMaxX = minX - 1;
        int32   activeMaxZ = minZ - 1;
        float32 peakHeight = 0.0f;
        for ( int32 z = minZ; z < maxZ; ++z )
        {
            const int32  edgeZ        = MathUtil::min( z, last - z );
            const size_t tileRowStart = static_cast<size_t>( static_cast<uint32>( z ) / kDirtyTileSize ) * _tileCount;
            for ( int32 x = minX; x < maxX; ++x )
            {
                const size_t  offset    = _grid.toOffset( x, z );
                const float32 current   = _pHeight[offset];
                const float32 neighbors = _pHeight[_grid.toOffset( x - 1, z )] + _pHeight[_grid.toOffset( x + 1, z )] + _pHeight[_grid.toOffset( x, z - 1 )] + _pHeight[_grid.toOffset( x, z + 1 )];
                float32       next      = _keepScale * current + _previousScale * _pNext[offset] + _neighborScale * neighbors;
                const int32   edge      = MathUtil::min( edgeZ, MathUtil::min( x, last - x ) );
                if ( edge < Internal::kRippleEdgeCells )
                    next *= static_cast<float32>( edge ) / static_cast<float32>( Internal::kRippleEdgeCells );
                // 이번 · 다음이 모두 부동소수 꼬리면 0 으로 붙인다 — 한 번만 작은 칸(0 을 지나는 중)은 그대로 둔다.
                const bool bNoise = MathUtil::abs( next ) < Internal::kRippleNoiseHeight && MathUtil::abs( current ) < Internal::kRippleNoiseHeight;
                if ( bNoise )
                    next = 0.0f;
                _pNext[offset] = next;
                if ( next == 0.0f && current == 0.0f )
                    continue;
                const uint32 tileX                   = static_cast<uint32>( x ) / kDirtyTileSize;
                _listDirtyTile[tileRowStart + tileX] = SW_TRUE;
                peakHeight                           = MathUtil::max( peakHeight, MathUtil::abs( next ) );
                activeMinX                           = MathUtil::min( activeMinX, x );
                activeMaxX                           = MathUtil::max( activeMaxX, x );
                activeMinZ                           = MathUtil::min( activeMinZ, z );
                activeMaxZ                           = MathUtil::max( activeMaxZ, z );
            }
        }
        if ( activeMinX > activeMaxX )
            return; // 이 묶음에는 일렁이는 칸이 없다
        scoped_lock<spin_lock> lock{ _lock };
        _active.merge( TexelRect{ static_cast<uint32>( activeMinX ), static_cast<uint32>( activeMinZ ), static_cast<uint32>( activeMaxX ) + 1, static_cast<uint32>( activeMaxZ ) + 1 } );
        _peakHeight = MathUtil::max( _peakHeight, peakHeight );
    }

    void SurfaceDeformGrid::RippleField::step( span<uint8> listDirtyTile, uint32 tileCount )
    {
        using Internal = SurfaceDeformGridInternal;
        // shortcut: 멀리 떨어진 물결 사이의 잔잔한 칸도 걷는다(보내지는 않는다). 걷는 비용이 측정에 보이면 활성 영역도 타일로 든다.
        // 물결은 한 걸음에 한 칸까지 번진다 — 일하는 사각형을 한 칸 넓혀 걷는다. 가장자리 한 줄은 걷지 않아 이웃 읽기가 격자를 벗어나지 않는다.
        const uint32 last = _resolution - 1;
        StepJob      job;
        job._pHeight              = _listHeight.data();
        job._pNext                = _listPrevious.data();
        job._grid                 = GridTopology( static_cast<int32>( _resolution ), static_cast<int32>( _resolution ) );
        job._rect                 = TexelRect{ MathUtil::max( _activeRect._minX, 2u ) - 1, MathUtil::max( _activeRect._minZ, 2u ) - 1, MathUtil::min( _activeRect._maxX + 1, last ),
                                               MathUtil::min( _activeRect._maxZ + 1, last ) };
        job._keepScale            = _keepScale;
        job._previousScale        = _previousScale;
        job._neighborScale        = _neighborScale;
        job._listDirtyTile        = listDirtyTile;
        job._tileCount            = tileCount;
        job._firstTileRow         = job._rect._minZ / kDirtyTileSize;
        const uint32 tileRowCount = ( job._rect._maxZ - 1 ) / kDirtyTileSize + 1 - job._firstTileRow;
        EngineThreadAccess::parallelFor( tileRowCount, ParallelSchedule::serialBelow( Internal::kRippleParallelTileRowCount ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &StepJob::stepTileRows, &job ) );
        std::swap( _listHeight, _listPrevious );

        scoped_lock<spin_lock> lock{ job._lock };
        _calmStepCount = job._peakHeight < Internal::kRippleVisibleHeight ? _calmStepCount + 1 : 0;
        _activeRect    = job._active;
        if ( _calmStepCount >= Internal::kRippleCalmStepCount )
        {
            // 보이지 않는 물결만 남았다 — 0 이 아닌 칸은 모두 걸은 사각형 안이라 그 안만 지우면 잔잔한 수면이다. 지우는 칸의 타일은 이 걸음이 이미 적었다.
            for ( uint32 z = job._rect._minZ; z < job._rect._maxZ; ++z )
            {
                for ( uint32 x = job._rect._minX; x < job._rect._maxX; ++x )
                {
                    const size_t offset   = job._grid.toOffset( static_cast<int32>( x ), static_cast<int32>( z ) );
                    _listHeight[offset]   = 0.0f;
                    _listPrevious[offset] = 0.0f;
                }
            }
            _activeRect    = TexelRect{};
            _calmStepCount = 0;
        }
    }

    void SurfaceDeformGrid::RippleField::shift( int32 shiftX, int32 shiftZ )
    {
        if ( _activeRect.isEmpty() )
            return; // 잔잔한 수면은 옮길 것이 없다
        const int32           resolution      = static_cast<int32>( _resolution );
        const vector<float32> listOldHeight   = _listHeight;
        const vector<float32> listOldPrevious = _listPrevious;
        const TexelRect       oldRect         = _activeRect;
        _listHeight.assign( listOldHeight.size(), 0.0f );
        _listPrevious.assign( listOldPrevious.size(), 0.0f );
        _activeRect = TexelRect{};
        // 창 한 변보다 멀리 옮기면 남는 칸이 없다(아래 뺄셈이 넘치지 않게 먼저 본다).
        const bool bAllLeft = MathUtil::abs( shiftX ) >= resolution || MathUtil::abs( shiftZ ) >= resolution;
        if ( bAllLeft )
            return;
        // 옛 칸 (x, z) 는 새 칸 (x − shiftX, z − shiftZ) 다(바깥 격자의 `recenter` 와 같다). 가장자리 한 줄로 가는 칸은 버린다 — 그 줄은 늘 잔잔하다.
        const int32 last = resolution - 1;
        const int32 minX = MathUtil::max( static_cast<int32>( oldRect._minX ) - shiftX, 1 );
        const int32 minZ = MathUtil::max( static_cast<int32>( oldRect._minZ ) - shiftZ, 1 );
        const int32 maxX = MathUtil::min( static_cast<int32>( oldRect._maxX ) - shiftX, last );
        const int32 maxZ = MathUtil::min( static_cast<int32>( oldRect._maxZ ) - shiftZ, last );
        if ( minX >= maxX || minZ >= maxZ )
            return;
        const GridTopology grid( resolution, resolution );
        for ( int32 z = minZ; z < maxZ; ++z )
        {
            for ( int32 x = minX; x < maxX; ++x )
            {
                const size_t from = grid.toOffset( x + shiftX, z + shiftZ );
                const size_t to   = grid.toOffset( x, z );
                _listHeight[to]   = listOldHeight[from];
                _listPrevious[to] = listOldPrevious[from];
            }
        }
        _activeRect = TexelRect{ static_cast<uint32>( minX ), static_cast<uint32>( minZ ), static_cast<uint32>( maxX ), static_cast<uint32>( maxZ ) };
    }

    void SurfaceDeformGrid::setRippleMedium( float32 speed, float32 damping )
    {
        if ( isReady() )
            _ripple.setMedium( _texelSize, speed, damping );
    }

    bool SurfaceDeformGrid::isRippleMediumStable( float32 texelSize, float32 speed )
    {
        return SurfaceDeformGridInternal::computeStepCount( texelSize, speed ) <= SurfaceDeformGridInternal::kRippleMaxStepsPerTick;
    }

    bool SurfaceDeformGrid::applyRipple( const SurfaceRippleDef& def, float32 centerX, float32 centerZ )
    {
        if ( isReady() == false || def.isSet() == false )
            return false;
        const float2    origin  = getOrigin();
        const TexelRect pressed = _ripple.press( ( centerX - origin._x ) / _texelSize, ( centerZ - origin._y ) / _texelSize, def._radius / _texelSize, def._depth );
        markTiles( pressed, _listDirtyTile ); // 물결은 메우기의 자국이 아니다 — 보낼 타일만 켠다
        return pressed.isEmpty() == false;
    }

    void SurfaceDeformGrid::advanceRipple( float32 deltaTime )
    {
        _ripple.advance( deltaTime, span<uint8>( _listDirtyTile ), getTileCount() );
    }

    float32 SurfaceDeformGrid::getRippleHeightAt( float32 x, float32 z ) const
    {
        uint32 index = 0;
        return tryGetIndexAt( x, z, index ) ? _ripple.getHeight( index ) : 0.0f;
    }

    void SurfaceDeformGrid::applyStamp( const SurfaceStampDef& def, float32 centerX, float32 centerZ, float32 yaw, float32 length, float32 phase )
    {
        const StampCommand command{
            def, float2{ centerX, centerZ },
            yaw, length, phase
        };
        applyStamps( span<const StampCommand>( &command, 1 ) );
    }

    /** @brief 도장 목록 한 벌의 작업입니다 — 도장마다의 칸 사각형 · 축을 한 번 셈해 두고, 타일 행마다 그 행에 걸친 도장을 목록 차례로 찍습니다. */
    struct SurfaceDeformGrid::StampJob
    {
        struct Placed
        {
            const StampCommand* _pCommand{ nullptr };
            TexelRect           _rect{};
            float2              _forwardAxis{};
            float2              _rightAxis{};
        };

        SurfaceDeformGrid* _pGrid{ nullptr };
        vector<Placed>     _listPlaced{}; ///< 찍을 칸이 있는 도장(목록 차례) — 작업은 읽기만 한다
        uint32             _firstTileRow{ 0 };

        /** @brief 타일 행 [@p startRow, @p endRow)(`_firstTileRow` 기준)에 걸친 도장을 찍습니다(워커). 쓰는 것: 제 타일 행의 칸과 두 타일 깃발뿐이다. */
        void markTileRows( uint32 startRow, uint32 endRow ) const;
    };

    void SurfaceDeformGrid::StampJob::markTileRows( uint32 startRow, uint32 endRow ) const
    {
        SurfaceDeformGrid& grid      = *_pGrid;
        const float32      texelSize = grid._texelSize;
        const float2       origin    = grid.getOrigin();
        const GridTopology topology  = grid.getTopology();
        const span<Texel>  listTexel( grid._listTexel );
        const uint32       tileCount = grid.getTileCount();
        for ( uint32 tileZ = _firstTileRow + startRow; tileZ < _firstTileRow + endRow; ++tileZ )
        {
            for ( const Placed& placed : _listPlaced )
            {
                const uint32 minZ = MathUtil::max( placed._rect._minZ, tileZ * kDirtyTileSize );
                const uint32 maxZ = MathUtil::min( placed._rect._maxZ, ( tileZ + 1 ) * kDirtyTileSize );
                if ( minZ >= maxZ )
                    continue;
                const StampCommand& command = *placed._pCommand;
                bool                bChange = false;
                for ( uint32 z = minZ; z < maxZ; ++z )
                {
                    const float32 offsetZ = origin._y + ( static_cast<float32>( z ) + 0.5f ) * texelSize - command._center._y;
                    for ( uint32 x = placed._rect._minX; x < placed._rect._maxX; ++x )
                    {
                        const float32 offsetX = origin._x + ( static_cast<float32>( x ) + 0.5f ) * texelSize - command._center._x;
                        const float2  offset{ offsetX, offsetZ };
                        const float32 height = command._def.computeHeight( offset.dot( placed._rightAxis ), offset.dot( placed._forwardAxis ), command._length, command._phase );
                        Texel&        texel  = listTexel[topology.toOffset( static_cast<int32>( x ), static_cast<int32>( z ) )];
                        // 꺼짐은 더 깊은 쪽, 솟음은 꺼지지 않은 칸에서만 더 높은 쪽 — 다른 자국의 테두리가 자국을 메우지 않는다.
                        const bool bSinks  = height < 0.0f && height < texel._height;
                        const bool bRaises = height > 0.0f && texel._height >= 0.0f && height > texel._height;
                        if ( bSinks == false && bRaises == false )
                            continue;
                        texel._height    = height;
                        texel._fillSpeed = command._def._fillSpeed;
                        bChange          = true;
                    }
                }
                if ( bChange == false )
                    continue;
                const size_t rowStart = static_cast<size_t>( tileZ ) * tileCount;
                for ( uint32 tileX = placed._rect._minX / kDirtyTileSize; tileX <= ( placed._rect._maxX - 1 ) / kDirtyTileSize; ++tileX )
                {
                    grid._listActiveTile[rowStart + tileX] = SW_TRUE;
                    grid._listDirtyTile[rowStart + tileX]  = SW_TRUE;
                }
            }
        }
    }

    void SurfaceDeformGrid::applyStamps( span<const StampCommand> listStamp )
    {
        if ( isReady() == false )
            return;
        StampJob job;
        job._pGrid      = this;
        uint32 firstRow = getTileCount();
        uint32 endRow   = 0;
        job._listPlaced.reserve( listStamp.size() );
        for ( const StampCommand& command : listStamp )
        {
            if ( command._def.isSet() == false )
                continue;
            const TexelRect rect = computeReachRect( command._center._x, command._center._y, command._def.computeInfluenceRadius( command._length ) );
            if ( rect.isEmpty() )
                continue;
            const float2 forwardAxis = OrientationUtil::computeForwardXZ( command._yaw );
            job._listPlaced.push_back( StampJob::Placed{ &command, rect, forwardAxis, forwardAxis.perpendicularRight() } );
            firstRow = MathUtil::min( firstRow, rect._minZ / kDirtyTileSize );
            endRow   = MathUtil::max( endRow, ( rect._maxZ - 1 ) / kDirtyTileSize + 1 );
        }
        if ( firstRow >= endRow )
            return;
        job._firstTileRow = firstRow;
        // 발자국 몇 개(행 한둘)는 나누지 않고, 도장이 창에 흩어진 프레임만 나눈다.
        EngineThreadAccess::parallelFor( endRow - firstRow, ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &StampJob::markTileRows, &job ) );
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
        const float2 forwardAxis = OrientationUtil::computeForwardXZ( yaw );
        const float2 rightAxis   = forwardAxis.perpendicularRight();
        const float2 origin      = getOrigin();
        bool         bChange     = false;
        for ( uint32 z = stamped._minZ; z < stamped._maxZ; ++z )
        {
            const float32 offsetZ = origin._y + ( static_cast<float32>( z ) + 0.5f ) * _texelSize - centerZ;
            for ( uint32 x = stamped._minX; x < stamped._maxX; ++x )
            {
                const float32 offsetX = origin._x + ( static_cast<float32>( x ) + 0.5f ) * _texelSize - centerX;
                const float2  offset{ offsetX, offsetZ };
                const float32 right   = offset.dot( rightAxis ) / halfWidth;
                const float32 forward = offset.dot( forwardAxis ) / halfLength;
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
        // 반올림이 버린 나머지를 다음 이동에 얹는다 — 버리면 칸의 배수가 아닌 이동이 거듭될 때 자국이 월드에서 한쪽으로 밀려 간다
        const float32 exactX = deltaX / _texelSize + _offsetRemainderX;
        const float32 exactZ = deltaZ / _texelSize + _offsetRemainderZ;
        const int32   cellX  = MathUtil::roundToInt<int32>( exactX );
        const int32   cellZ  = MathUtil::roundToInt<int32>( exactZ );
        _offsetRemainderX    = exactX - static_cast<float32>( cellX );
        _offsetRemainderZ    = exactZ - static_cast<float32>( cellZ );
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
        job._pGrid          = this;
        job._listTexel      = span<Texel>( _listTexel );
        job._grid           = getTopology();
        job._deltaTime      = deltaTime;
        job._listActiveTile = span<uint8>( _listActiveTile );
        job._listDirtyTile  = span<uint8>( _listDirtyTile );
        job._tileCount      = tileCount;
        job._firstTileRow   = firstRow;
        EngineThreadAccess::parallelFor( endRow - firstRow, ParallelSchedule::serialBelow( SurfaceDeformGridInternal::kParallelTileRowCount ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &FillJob::fillTileRows, &job ) );
    }

    void SurfaceDeformGrid::FillJob::fillTileRows( uint32 startRow, uint32 endRow ) const
    {
        for ( uint32 tileZ = _firstTileRow + startRow; tileZ < _firstTileRow + endRow; ++tileZ )
        {
            for ( uint32 tileX = 0; tileX < _tileCount; ++tileX )
            {
                const size_t tile = static_cast<size_t>( tileZ ) * _tileCount + tileX;
                if ( _listActiveTile[tile] == SW_FALSE )
                    continue; // 자국이 없는 타일은 칸을 읽지 않는다
                const TexelRect rect         = _pGrid->getTileRect( tileX, tileZ );
                bool            bStillMarked = false;
                for ( uint32 z = rect._minZ; z < rect._maxZ; ++z )
                {
                    for ( uint32 x = rect._minX; x < rect._maxX; ++x )
                    {
                        Texel& texel = _listTexel[_grid.toOffset( static_cast<int32>( x ), static_cast<int32>( z ) )];
                        if ( texel.isMarked() == false )
                            continue;
                        _listDirtyTile[tile] = SW_TRUE;
                        texel.advance( _deltaTime );
                        bStillMarked = bStillMarked || texel.isMarked();
                    }
                }
                _listActiveTile[tile] = bStillMarked ? SW_TRUE : SW_FALSE;
            }
        }
    }

    void SurfaceDeformGrid::markStamped( const TexelRect& rect )
    {
        markTiles( rect, _listActiveTile );
        markTiles( rect, _listDirtyTile );
    }

    void SurfaceDeformGrid::markTiles( const TexelRect& rect, vector<uint8>& inoutListTileFlag ) const
    {
        if ( rect.isEmpty() )
            return;
        const uint32 tileCount = getTileCount();
        for ( uint32 tileZ = rect._minZ / kDirtyTileSize; tileZ <= ( rect._maxZ - 1 ) / kDirtyTileSize; ++tileZ )
        {
            for ( uint32 tileX = rect._minX / kDirtyTileSize; tileX <= ( rect._maxX - 1 ) / kDirtyTileSize; ++tileX )
            {
                inoutListTileFlag[static_cast<size_t>( tileZ ) * tileCount + tileX] = SW_TRUE;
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

    bool SurfaceDeformGrid::tryGetIndexAt( float32 x, float32 z, uint32& outIndex ) const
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
        return tryGetIndexAt( x, z, index ) ? _listTexel[index]._height : 0.0f;
    }

    float32 SurfaceDeformGrid::getWetnessAt( float32 x, float32 z ) const
    {
        uint32 index = 0;
        return tryGetIndexAt( x, z, index ) ? _listTexel[index]._wet : 0.0f;
    }

    void SurfaceDeformGrid::writeTexels( const TexelRect& rect, float32 depthRange, vector<uint8>& outListByte ) const
    {
        SW_ASSERT( rect._maxX <= _resolution && rect._maxZ <= _resolution );
        outListByte.assign( static_cast<size_t>( rect.getWidth() ) * rect.getHeight() * 4, SurfaceDeformGridInternal::kFullByte );
        constexpr float32 kTexelMax   = SurfaceDeformGridInternal::kTexelMax;
        const float32     scale       = depthRange > 0.0f ? kTexelMax / depthRange : 0.0f;
        const float32     rippleScale = depthRange > 0.0f ? 1.0f / depthRange : 0.0f;
        // 물결이 이는 동안 프레임마다 창의 타일 대부분이 지난다 — 칸마다 번호를 다시 세거나 벡터의 검사를 거치지 않게 행 단위로 원소를 바로 읽고 쓴다.
        uint8*         pByte   = outListByte.data();
        const float32* pHeight = _ripple.findHeights();
        for ( uint32 z = rect._minZ; z < rect._maxZ; ++z )
        {
            const uint32         rowStart = toIndex( rect._minX, z );
            const Texel* const   pTexel   = _listTexel.data() + rowStart;
            const float32* const pRipple  = pHeight != nullptr ? pHeight + rowStart : nullptr;
            for ( uint32 column = 0; column < rect.getWidth(); ++column )
            {
                const Texel&  texel = pTexel[column];
                const float32 sink  = MathUtil::clamp( -texel._height * scale, 0.0f, kTexelMax );
                const float32 raise = MathUtil::clamp( texel._height * scale, 0.0f, kTexelMax );
                const float32 wet   = MathUtil::clamp( texel._wet * kTexelMax, 0.0f, kTexelMax );
                // 물결은 부호 있는 제곱근 눈금이다(파일 머리말) — 0.5 가 잔잔한 수면이고 ±범위가 0 · 1 이다.
                const float32 rippleHeight = pRipple != nullptr ? pRipple[column] : 0.0f;
                const float32 rippleRoot   = MathUtil::sqrt( MathUtil::min( MathUtil::abs( rippleHeight ) * rippleScale, 1.0f ) );
                const float32 ripple       = ( 0.5f + ( rippleHeight < 0.0f ? -0.5f : 0.5f ) * rippleRoot ) * kTexelMax;
                pByte[0]                   = MathUtil::roundToInt<uint8>( kTexelMax - sink );
                pByte[1]                   = MathUtil::roundToInt<uint8>( kTexelMax - raise );
                pByte[2]                   = MathUtil::roundToInt<uint8>( kTexelMax - wet );
                pByte[3]                   = MathUtil::roundToInt<uint8>( ripple );
                pByte += 4;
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
