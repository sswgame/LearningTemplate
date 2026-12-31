#include "pch.h"

#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"

#include "shared/surface/terrain_layer_math.hlsli"

namespace sw
{
    namespace
    {
        constexpr float32 kHeightSampleMax = 65535.0f; ///< 높이 표본은 uint16 이다
        constexpr float32 kLayerWeightMax  = 255.0f;   ///< 층 가중치는 uint8 이다

        /** @brief 스플랫 텍셀 하나(레이어 여덟 바이트)를 가중치(0..255 그대로, 합으로 나누기 전)로 읽습니다. */
        SurfaceLayerWeights loadTexel( const uint8* pTexel )
        {
            SurfaceLayerWeights result{};
            for ( uint32 layer = 0; layer < SurfaceLayerWeights::kLayerCount; ++layer )
            {
                result.set( layer, static_cast<float32>( pTexel[layer] ) );
            }
            return result;
        }

        /**
         * @brief 네 모서리 높이로 셀 안 (@p localX, @p localZ) 의 높이를 냅니다.
         * @details 메시와 같은 대각선 (0,0)–(1,1). z 쪽 삼각형은 (00, 01, 11), x 쪽은 (00, 11, 10) 이다(TerrainMeshBuilder 와 같은 감김).
         */
        float32 interpolateCell( float32 h00, float32 h10, float32 h01, float32 h11, float32 localX, float32 localZ )
        {
            if ( localZ >= localX )
                return h00 + localX * ( h11 - h01 ) + localZ * ( h01 - h00 );
            return h00 + localX * ( h10 - h00 ) + localZ * ( h11 - h10 );
        }
    } // namespace

    void TerrainSampleRect::include( uint32 sampleX, uint32 sampleZ )
    {
        if ( isEmpty() )
        {
            _minX = _maxX = sampleX;
            _minZ = _maxZ = sampleZ;
            return;
        }
        _minX = MathUtil::min( _minX, sampleX );
        _minZ = MathUtil::min( _minZ, sampleZ );
        _maxX = MathUtil::max( _maxX, sampleX );
        _maxZ = MathUtil::max( _maxZ, sampleZ );
    }

    TerrainHeightfield::TerrainHeightfield()
        : _listHeight{}
        , _listHoleCell{}
        , _splatBytes{}
        , _origin{}
        , _size{}
        , _cellSize{}
        , _resolution{ 0 }
        , _splatGrid{}
        , _arrLayerRule{}
        , _bAnyLayerRule{ SW_FALSE }
    {
    }

    void TerrainHeightfield::setLayerRules( const vector<TerrainLayerRule>& listRule )
    {
        bool bAnyRule = false;
        for ( uint32 layer = 0; layer < SurfaceLayerWeights::kLayerCount; ++layer )
        {
            _arrLayerRule[layer] = layer < listRule.size() ? listRule[layer] : TerrainLayerRule{};
            bAnyRule             = bAnyRule || _arrLayerRule[layer].isActive();
        }
        _bAnyLayerRule = bAnyRule ? SW_TRUE : SW_FALSE;
    }

    bool TerrainHeightfield::initialize( const HeightfieldAsset& data, const float3& origin, const float2& size, float32 heightMin, float32 heightMax )
    {
        shutdown();
        const bool bUnusableHeightfield = data.isValid() == false || size._x <= 0.0f || size._y <= 0.0f;
        if ( bUnusableHeightfield )
        {
            SW_LOG_WARNING_ID( "TerrainHeightfield.TerrainHeightfieldNotUsable", "Terrain heightfield is not usable (resolution %#, size %#x%#)", data._resolution, size._x, size._y );
            return false;
        }
        _resolution = data._resolution;
        _origin     = origin;
        _size       = size;
        _cellSize   = float2{ size._x / static_cast<float32>( _resolution - 1 ), size._y / static_cast<float32>( _resolution - 1 ) };
        _listHeight.resize( data._listHeight.size() );
        const float32 heightRange = heightMax - heightMin;
        for ( size_t sampleIndex = 0; sampleIndex < data._listHeight.size(); ++sampleIndex )
        {
            _listHeight[sampleIndex] = origin._y + heightMin + static_cast<float32>( data._listHeight[sampleIndex] ) * ( 1.0f / kHeightSampleMax ) * heightRange;
        }
        _listHoleCell = data._listHoleCell;
        return true;
    }

    void TerrainHeightfield::shutdown()
    {
        _listHeight.clear();
        _listHoleCell.clear();
        _resolution = 0;
    }

    void TerrainHeightfield::copyShape( const TerrainHeightfield& source )
    {
        _listHeight   = source._listHeight;
        _listHoleCell = source._listHoleCell;
        _origin       = source._origin;
        _size         = source._size;
        _cellSize     = source._cellSize;
        _resolution   = source._resolution;
    }

    void TerrainHeightfield::setSplat( uint32 width, uint32 height, const vector<uint8>& layerBytes )
    {
        constexpr size_t kTexelBytes = SurfaceLayerWeights::kLayerCount;
        const size_t     usedBytes   = static_cast<size_t>( width ) * height * kTexelBytes;
        const bool       bCountFits  = static_cast<uint64>( width ) * height <= static_cast<uint64>( MathUtil::kMaxInt32 ); // 텍셀 번호가 int32 다(GridTopology)
        const bool       bMatches    = width > 0 && height > 0 && bCountFits && usedBytes <= layerBytes.size();
        _splatGrid                   = bMatches ? GridTopology( static_cast<int32>( width ), static_cast<int32>( height ) ) : GridTopology{};
        _splatBytes.assign( layerBytes.begin(), bMatches ? layerBytes.begin() + static_cast<ptrdiff_t>( usedBytes ) : layerBytes.begin() );
    }

    bool TerrainHeightfield::writeHeightSamples( const vector<float32>& listHeight, const TerrainSampleRect& rect )
    {
        const bool bRectInside  = rect.isEmpty() == false && rect._maxX < _resolution && rect._maxZ < _resolution;
        const bool bSizeMatches = isValid() && listHeight.size() == _listHeight.size();
        if ( bSizeMatches == false || bRectInside == false )
            return false;
        for ( uint32 sampleZ = rect._minZ; sampleZ <= rect._maxZ; ++sampleZ )
        {
            const size_t rowStart = static_cast<size_t>( sampleZ ) * _resolution;
            std::copy( listHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._minX ), listHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._maxX + 1 ),
                       _listHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._minX ) );
        }
        return true;
    }

    bool TerrainHeightfield::readSplatWeights( vector<SurfaceLayerWeights>& outListWeight ) const
    {
        outListWeight.clear();
        if ( _splatGrid.getCellCount() == 0 )
            return false;
        const size_t texelCount = static_cast<size_t>( _splatGrid.getCellCount() );
        outListWeight.resize( texelCount );
        for ( size_t texel = 0; texel < texelCount; ++texel )
        {
            outListWeight[texel] = loadTexel( &_splatBytes[texel * SurfaceLayerWeights::kLayerCount] ).computeNormalized();
        }
        return true;
    }

    bool TerrainHeightfield::tryMakeSplatPlane( uint32 plane, const TerrainSampleRect& rect, vector<uint8>& outRGBABytes ) const
    {
        outRGBABytes.clear();
        const bool bCanRead    = _splatGrid.getCellCount() > 0 && plane < SurfaceLayerWeights::kPlaneCount;
        const bool bRectInside = rect.isEmpty() == false && rect._maxX < getSplatWidth() && rect._maxZ < getSplatHeight();
        if ( bCanRead == false || bRectInside == false )
            return false;
        const uint32 width  = rect._maxX - rect._minX + 1;
        const uint32 height = rect._maxZ - rect._minZ + 1;
        outRGBABytes.resize( static_cast<size_t>( width ) * height * 4 );
        for ( uint32 row = 0; row < height; ++row )
        {
            for ( uint32 column = 0; column < width; ++column )
            {
                const size_t source = toSplatByteOffset( rect._minX + column, rect._minZ + row ) + static_cast<size_t>( plane ) * 4;
                const size_t target = ( static_cast<size_t>( row ) * width + column ) * 4;
                Memory::copy( outRGBABytes.data() + target, _splatBytes.data() + source, 4 );
            }
        }
        return true;
    }

    bool TerrainHeightfield::tryMakeFullSplatPlane( uint32 plane, vector<uint8>& outRGBABytes ) const
    {
        return tryMakeSplatPlane( plane, TerrainSampleRect::whole( getSplatWidth(), getSplatHeight() ), outRGBABytes ); // 스플랫이 없으면 빈 사각형이라 false 다
    }

    bool TerrainHeightfield::readHoleCells( vector<uint8>& outListHole ) const
    {
        outListHole.clear();
        if ( isValid() == false )
            return false;
        const size_t cellCount = static_cast<size_t>( _resolution - 1 ) * ( _resolution - 1 );
        if ( _listHoleCell.empty() )
            outListHole.assign( cellCount, 0u );
        else
            outListHole = _listHoleCell;
        return true;
    }

    bool TerrainHeightfield::writeHoleCells( const vector<uint8>& listHole, const TerrainSampleRect& cellRect )
    {
        const uint32 cells        = isValid() ? _resolution - 1 : 0u;
        const bool   bSizeMatches = cells > 0 && listHole.size() == static_cast<size_t>( cells ) * cells;
        const bool   bRectInside  = cellRect.isEmpty() == false && cellRect._maxX < cells && cellRect._maxZ < cells;
        if ( bSizeMatches == false || bRectInside == false )
            return false;
        if ( _listHoleCell.empty() )
            _listHoleCell.assign( listHole.size(), 0u );
        for ( uint32 cellZ = cellRect._minZ; cellZ <= cellRect._maxZ; ++cellZ )
        {
            const size_t rowStart = static_cast<size_t>( cellZ ) * cells;
            for ( uint32 cellX = cellRect._minX; cellX <= cellRect._maxX; ++cellX )
            {
                _listHoleCell[rowStart + cellX] = listHole[rowStart + cellX] != 0 ? 1u : 0u;
            }
        }
        return true;
    }

    bool TerrainHeightfield::replaceSamples( uint32 resolution, const vector<float32>& listHeight, const vector<uint8>& listHole )
    {
        const size_t cellCount   = resolution >= 2 ? static_cast<size_t>( resolution - 1 ) * ( resolution - 1 ) : 0u;
        const bool   bHeightsFit = resolution >= 2 && listHeight.size() == static_cast<size_t>( resolution ) * resolution;
        const bool   bHolesFit   = listHole.empty() || listHole.size() == cellCount;
        const bool   bUsable     = bHeightsFit && bHolesFit && isValid();
        if ( bUsable == false )
            return false;
        _resolution   = resolution;
        _cellSize     = float2{ _size._x / static_cast<float32>( resolution - 1 ), _size._y / static_cast<float32>( resolution - 1 ) };
        _listHeight   = listHeight;
        _listHoleCell = listHole;
        return true;
    }

    bool TerrainHeightfield::resampleHeights( const vector<float32>& listSource, uint32 sourceResolution, uint32 targetResolution, vector<float32>& outListHeight )
    {
        outListHeight.clear();
        const bool bUsable = sourceResolution >= 2 && targetResolution >= 2 && listSource.size() == static_cast<size_t>( sourceResolution ) * sourceResolution;
        if ( bUsable == false )
            return false;
        outListHeight.resize( static_cast<size_t>( targetResolution ) * targetResolution );
        const float32 scale = static_cast<float32>( sourceResolution - 1 ) / static_cast<float32>( targetResolution - 1 );
        for ( uint32 targetZ = 0; targetZ < targetResolution; ++targetZ )
        {
            for ( uint32 targetX = 0; targetX < targetResolution; ++targetX )
            {
                const float32 sampleX = static_cast<float32>( targetX ) * scale;
                const float32 sampleZ = static_cast<float32>( targetZ ) * scale;
                const uint32  cellX   = MathUtil::min( static_cast<uint32>( sampleX ), sourceResolution - 2 );
                const uint32  cellZ   = MathUtil::min( static_cast<uint32>( sampleZ ), sourceResolution - 2 );
                const float32 localX  = sampleX - static_cast<float32>( cellX );
                const float32 localZ  = sampleZ - static_cast<float32>( cellZ );
                const size_t  row0    = static_cast<size_t>( cellZ ) * sourceResolution + cellX;
                const size_t  row1    = row0 + sourceResolution;
                // `tryGetHeightAt` 과 같은 삼각형 보간이라 다시 표본화한 땅이 그려진 땅 위에 놓인다.
                outListHeight[static_cast<size_t>( targetZ ) * targetResolution + targetX] =
                    interpolateCell( listSource[row0], listSource[row0 + 1], listSource[row1], listSource[row1 + 1], localX, localZ );
            }
        }
        return true;
    }

    bool TerrainHeightfield::resampleHoles( const vector<uint8>& listSource, uint32 sourceResolution, uint32 targetResolution, vector<uint8>& outListHole )
    {
        outListHole.clear();
        const uint32 sourceCells = sourceResolution >= 2 ? sourceResolution - 1 : 0u;
        const bool   bUsable     = sourceCells > 0 && targetResolution >= 2 && ( listSource.empty() || listSource.size() == static_cast<size_t>( sourceCells ) * sourceCells );
        if ( bUsable == false )
            return false;
        if ( listSource.empty() )
            return true;
        const uint32 targetCells = targetResolution - 1;
        outListHole.resize( static_cast<size_t>( targetCells ) * targetCells );
        const float32 scale = static_cast<float32>( sourceCells ) / static_cast<float32>( targetCells );
        for ( uint32 cellZ = 0; cellZ < targetCells; ++cellZ )
        {
            const uint32 sourceZ = MathUtil::min( static_cast<uint32>( ( static_cast<float32>( cellZ ) + 0.5f ) * scale ), sourceCells - 1 );
            for ( uint32 cellX = 0; cellX < targetCells; ++cellX )
            {
                const uint32 sourceX                                            = MathUtil::min( static_cast<uint32>( ( static_cast<float32>( cellX ) + 0.5f ) * scale ), sourceCells - 1 );
                outListHole[static_cast<size_t>( cellZ ) * targetCells + cellX] = listSource[static_cast<size_t>( sourceZ ) * sourceCells + sourceX];
            }
        }
        return true;
    }

    bool TerrainHeightfield::writeSplatWeights( const vector<SurfaceLayerWeights>& listWeight, const TerrainSampleRect& rect )
    {
        const bool bHasSplat    = _splatGrid.getCellCount() > 0;
        const bool bSizeMatches = listWeight.size() == static_cast<size_t>( _splatGrid.getCellCount() );
        const bool bRectInside  = rect.isEmpty() == false && rect._maxX < getSplatWidth() && rect._maxZ < getSplatHeight();
        const bool bValidWrite  = bHasSplat && bSizeMatches && bRectInside;
        if ( bValidWrite == false )
            return false;
        for ( uint32 texelZ = rect._minZ; texelZ <= rect._maxZ; ++texelZ )
        {
            for ( uint32 texelX = rect._minX; texelX <= rect._maxX; ++texelX )
            {
                const size_t texel = _splatGrid.toOffset( static_cast<int32>( texelX ), static_cast<int32>( texelZ ) );
                for ( uint32 layer = 0; layer < SurfaceLayerWeights::kLayerCount; ++layer )
                {
                    _splatBytes[texel * SurfaceLayerWeights::kLayerCount + layer] = unorm8::fromFloat( listWeight[texel].get( layer ) ).getRaw();
                }
            }
        }
        return true;
    }

    void TerrainHeightfield::makeHeightfieldAsset( const vector<float32>& listHeight, float32 heightMin, float32 heightMax, HeightfieldAsset& outData ) const
    {
        outData._resolution = _resolution;
        outData._listHeight.resize( listHeight.size() );
        outData._listHoleCell     = _listHoleCell;
        const float32 heightRange = heightMax - heightMin;
        for ( size_t sampleIndex = 0; sampleIndex < listHeight.size(); ++sampleIndex )
        {
            const float32 normalized         = heightRange > 0.0f ? ( listHeight[sampleIndex] - _origin._y - heightMin ) / heightRange : 0.0f;
            outData._listHeight[sampleIndex] = static_cast<uint16>( MathUtil::clamp( MathUtil::round( normalized * kHeightSampleMax ), 0.0f, kHeightSampleMax ) );
        }
    }

    float32 TerrainHeightfield::getSampleHeight( int32 sampleX, int32 sampleZ ) const
    {
        const int32 lastIndex = static_cast<int32>( _resolution ) - 1;
        const int32 clampedX  = MathUtil::clamp( sampleX, 0, lastIndex );
        const int32 clampedZ  = MathUtil::clamp( sampleZ, 0, lastIndex );
        return _listHeight[static_cast<size_t>( clampedZ ) * _resolution + static_cast<size_t>( clampedX )];
    }

    float3 TerrainHeightfield::getSamplePosition( uint32 sampleX, uint32 sampleZ ) const
    {
        return float3{ _origin._x + static_cast<float32>( sampleX ) * _cellSize._x, getSampleHeight( static_cast<int32>( sampleX ), static_cast<int32>( sampleZ ) ),
                       _origin._z + static_cast<float32>( sampleZ ) * _cellSize._y };
    }

    float3 TerrainHeightfield::computeSampleNormal( uint32 sampleX, uint32 sampleZ ) const
    {
        // 가장자리는 제한한 샘플을 쓰므로 그쪽 차분은 한 셀짜리가 된다. 간격도 그만큼 줄인다.
        const int32   x      = static_cast<int32>( sampleX );
        const int32   z      = static_cast<int32>( sampleZ );
        const int32   last   = static_cast<int32>( _resolution ) - 1;
        const int32   left   = MathUtil::max( x - 1, 0 );
        const int32   right  = MathUtil::min( x + 1, last );
        const int32   down   = MathUtil::max( z - 1, 0 );
        const int32   up     = MathUtil::min( z + 1, last );
        const float32 slopeX = ( getSampleHeight( right, z ) - getSampleHeight( left, z ) ) / ( static_cast<float32>( right - left ) * _cellSize._x );
        const float32 slopeZ = ( getSampleHeight( x, up ) - getSampleHeight( x, down ) ) / ( static_cast<float32>( up - down ) * _cellSize._y );
        return float3{ -slopeX, 1.0f, -slopeZ }.normalized();
    }

    bool TerrainHeightfield::isHoleCell( uint32 cellX, uint32 cellZ ) const
    {
        const bool bNoHoleAtCell = _listHoleCell.empty() || cellX + 1 >= _resolution || cellZ + 1 >= _resolution;
        if ( bNoHoleAtCell )
            return false;
        return _listHoleCell[static_cast<size_t>( cellZ ) * ( _resolution - 1 ) + cellX] != 0;
    }

    bool TerrainHeightfield::toSampleSpace( float32 worldX, float32 worldZ, float32& outSampleX, float32& outSampleZ ) const
    {
        if ( isValid() == false )
            return false;
        outSampleX         = ( worldX - _origin._x ) / _cellSize._x;
        outSampleZ         = ( worldZ - _origin._z ) / _cellSize._y;
        const float32 last = static_cast<float32>( _resolution - 1 );
        return 0.0f <= outSampleX && outSampleX <= last && 0.0f <= outSampleZ && outSampleZ <= last;
    }

    bool TerrainHeightfield::tryGetHeightAt( float32 worldX, float32 worldZ, float32& outHeight ) const
    {
        float32 sampleX{ 0.0f };
        float32 sampleZ{ 0.0f };
        if ( toSampleSpace( worldX, worldZ, sampleX, sampleZ ) == false )
            return false;
        const uint32 cellX = MathUtil::min( static_cast<uint32>( sampleX ), _resolution - 2 );
        const uint32 cellZ = MathUtil::min( static_cast<uint32>( sampleZ ), _resolution - 2 );
        if ( isHoleCell( cellX, cellZ ) )
            return false;
        const float32 localX = sampleX - static_cast<float32>( cellX );
        const float32 localZ = sampleZ - static_cast<float32>( cellZ );
        const int32   x      = static_cast<int32>( cellX );
        const int32   z      = static_cast<int32>( cellZ );
        outHeight            = interpolateCell( getSampleHeight( x, z ), getSampleHeight( x + 1, z ), getSampleHeight( x, z + 1 ), getSampleHeight( x + 1, z + 1 ), localX, localZ );
        return true;
    }

    bool TerrainHeightfield::tryGetNormalAt( float32 worldX, float32 worldZ, float3& outNormal ) const
    {
        float32 sampleX{ 0.0f };
        float32 sampleZ{ 0.0f };
        if ( toSampleSpace( worldX, worldZ, sampleX, sampleZ ) == false )
            return false;
        const uint32  cellX  = MathUtil::min( static_cast<uint32>( sampleX ), _resolution - 2 );
        const uint32  cellZ  = MathUtil::min( static_cast<uint32>( sampleZ ), _resolution - 2 );
        const float32 localX = sampleX - static_cast<float32>( cellX );
        const float32 localZ = sampleZ - static_cast<float32>( cellZ );
        const float3  n00    = computeSampleNormal( cellX, cellZ );
        const float3  n10    = computeSampleNormal( cellX + 1, cellZ );
        const float3  n01    = computeSampleNormal( cellX, cellZ + 1 );
        const float3  n11    = computeSampleNormal( cellX + 1, cellZ + 1 );
        const float3  bottom = n00 * ( 1.0f - localX ) + n10 * localX;
        const float3  top    = n01 * ( 1.0f - localX ) + n11 * localX;
        outNormal            = ( bottom * ( 1.0f - localZ ) + top * localZ ).normalized();
        return true;
    }

    bool TerrainHeightfield::isHoleAt( float32 worldX, float32 worldZ ) const
    {
        float32 sampleX{ 0.0f };
        float32 sampleZ{ 0.0f };
        if ( toSampleSpace( worldX, worldZ, sampleX, sampleZ ) == false )
            return false;
        return isHoleCell( MathUtil::min( static_cast<uint32>( sampleX ), _resolution - 2 ), MathUtil::min( static_cast<uint32>( sampleZ ), _resolution - 2 ) );
    }

    SurfaceLayerWeights TerrainHeightfield::computeLayerWeightsAtUV( float32 terrainU, float32 terrainV ) const
    {
        if ( _splatGrid.getCellCount() == 0 )
            return SurfaceLayerWeights{};
        const uint32        lastX  = getSplatWidth() - 1;
        const uint32        lastY  = getSplatHeight() - 1;
        const float32       texelX = MathUtil::saturate( terrainU ) * static_cast<float32>( lastX );
        const float32       texelY = MathUtil::saturate( terrainV ) * static_cast<float32>( lastY );
        const uint32        x0     = MathUtil::min( static_cast<uint32>( texelX ), lastX );
        const uint32        y0     = MathUtil::min( static_cast<uint32>( texelY ), lastY );
        const uint32        x1     = MathUtil::min( x0 + 1, lastX );
        const uint32        y1     = MathUtil::min( y0 + 1, lastY );
        const float32       fracX  = texelX - static_cast<float32>( x0 );
        const float32       fracY  = texelY - static_cast<float32>( y0 );
        const size_t        at00   = toSplatByteOffset( x0, y0 );
        const size_t        at10   = toSplatByteOffset( x1, y0 );
        const size_t        at01   = toSplatByteOffset( x0, y1 );
        const size_t        at11   = toSplatByteOffset( x1, y1 );
        SurfaceLayerWeights result{};
        for ( uint32 layer = 0; layer < SurfaceLayerWeights::kLayerCount; ++layer )
        {
            const float32 c00   = _splatBytes[at00 + layer];
            const float32 c10   = _splatBytes[at10 + layer];
            const float32 c01   = _splatBytes[at01 + layer];
            const float32 c11   = _splatBytes[at11 + layer];
            const float32 lower = c00 + ( c10 - c00 ) * fracX;
            const float32 upper = c01 + ( c11 - c01 ) * fracX;
            result.set( layer, ( lower + ( upper - lower ) * fracY ) * ( 1.0f / kLayerWeightMax ) );
        }
        return result.computeNormalized();
    }

    SurfaceLayerWeights TerrainHeightfield::computeLayerWeightsAt( float32 worldX, float32 worldZ ) const
    {
        if ( isValid() == false )
            return SurfaceLayerWeights{};
        const SurfaceLayerWeights painted = computeLayerWeightsAtUV( ( worldX - _origin._x ) / _size._x, ( worldZ - _origin._z ) / _size._y );
        return applyLayerRules( painted, worldX, worldZ );
    }

    SurfaceLayerWeights TerrainHeightfield::applyLayerRules( const SurfaceLayerWeights& painted, float32 worldX, float32 worldZ ) const
    {
        float32    height{ 0.0f };
        float3     normal{ 0.0f, 1.0f, 0.0f };
        const bool bHeightFound = _bAnyLayerRule != SW_FALSE && tryGetHeightAt( worldX, worldZ, height );
        if ( bHeightFound == false || tryGetNormalAt( worldX, worldZ, normal ) == false )
            return painted;
        const float32       slopeRadians = TerrainLayerRule::computeSlopeRadians( normal._y );
        SurfaceLayerWeights result       = painted;
        for ( uint32 layer = 0; layer < SurfaceLayerWeights::kLayerCount; ++layer )
        {
            if ( _arrLayerRule[layer].isActive() )
                result = result.computeCovered( layer, _arrLayerRule[layer].computeCoverage( slopeRadians, height ) );
        }
        return result;
    }

    float32 TerrainLayerRule::computeCoverage( float32 slopeRadians, float32 altitude ) const
    {
        return shadermath::TerrainLayerMath::computeCoverage( _strength, slopeRadians, _slopeMin.radians(), _slopeMax.radians(), _slopeFade.radians(), altitude, _altitudeRange._x, _altitudeRange._y,
                                                              _altitudeFade );
    }

    float32 TerrainLayerRule::computeBand( float32 value, float32 low, float32 high, float32 fade )
    {
        return shadermath::TerrainLayerMath::computeBand( value, low, high, fade );
    }

    float32 TerrainLayerRule::computeSlopeRadians( float32 normalY )
    {
        return shadermath::TerrainLayerMath::computeSlopeRadians( normalY );
    }

    TerrainPlacementSurface::TerrainPlacementSurface( const TerrainHeightfield& heightfield )
        : _heightfield{ heightfield }
    {
    }

    bool TerrainPlacementSurface::trySampleSurface( const float2& planePosition, PlacementSurfaceSample& outSample ) const
    {
        outSample = PlacementSurfaceSample{};
        float32 height{ 0.0f };
        if ( _heightfield.tryGetHeightAt( planePosition._x, planePosition._y, height ) == false )
        {
            // 지형 밖은 표면이 아니다. 구멍은 표면이지만 놓을 수 없는 위치다.
            outSample._bValid = SW_FALSE;
            return _heightfield.isHoleAt( planePosition._x, planePosition._y );
        }
        float3 normal{};
        if ( _heightfield.tryGetNormalAt( planePosition._x, planePosition._y, normal ) == false )
        {
            // 높이가 있으면 노멀도 있어야 한다 — 없으면 평평함으로 여기지 않고 놓지 않는다.
            SW_LOG_ERROR_ONCE_ID( "Terrain.PlacementNormalMissing", "Terrain has a height but no normal at (%#, %#) - nothing is placed there", planePosition._x, planePosition._y );
            outSample._bValid = SW_FALSE;
            return true;
        }
        outSample._height      = height;
        outSample._normal      = normal;
        outSample._layerWeight = _heightfield.computeLayerWeightsAt( planePosition._x, planePosition._y );
        return true;
    }
} // namespace sw
