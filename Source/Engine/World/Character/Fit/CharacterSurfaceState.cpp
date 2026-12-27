#include "pch.h"

#include "Engine/World/Character/Fit/CharacterSurfaceState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Character/CharacterDataReader.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"

namespace sw
{
    namespace
    {
        constexpr float32 kTriangleCornerCount = 3.0f; ///< 무게중심은 세 꼭짓점의 평균이다
    } // namespace

    SurfaceChannelDef::SurfaceChannelDef()
        : _bClip{ SW_FALSE }
    {
    }

    bool SurfaceChannelTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( xmlText, sourceName ), "SurfaceChannels", *this, &SurfaceChannelTable::readRoot );
    }

    bool SurfaceChannelTable::loadFromAsset( const AssetID& assetID )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromAsset( assetID ), "SurfaceChannels", *this, &SurfaceChannelTable::readRoot );
    }

    void SurfaceChannelTable::readRoot( const XMLNode& root, CharacterDataReader& reader )
    {
        reader.reportUnexpectedAttributes( root );
        for ( const XMLNode child : root.children() )
        {
            if ( child.isNamed( "Channel" ) == false )
            {
                reader.reportUnknownElement( child );
                continue;
            }
            // 칸 · 범위(감쇠 >= 0, 상한 > 0, 마스크 해상도 0..4096)는 SurfaceChannelDef 의 PROPERTY 가 정본이다.
            SurfaceChannelDef channel = reader.readProperties<SurfaceChannelDef>( child )._value;
            if ( channel._name.empty() )
                continue;
            if ( findChannelIndex( channel._name ).has_value() )
                reader.addError( "Character.SurfaceChannelRepeated", child, "repeats channel '%#'", channel._name.c_str() );
            else
                _listChannel.push_back( channel );
        }
        // 마스크 채널은 RGBA 텍스처의 칸을 나눠 쓴다 — 칸이 겹치거나 해상도가 다르면 담을 수 없다.
        uint32 usedSlots  = 0;
        uint16 resolution = 0;
        for ( const SurfaceChannelDef& channel : _listChannel )
        {
            if ( channel._maskResolution == 0 )
                continue;
            const uint32 slotBit = 1u << channel._maskSlot;
            if ( ( usedSlots & slotBit ) != 0 )
                reader.addError( "Character.SurfaceChannelSlot", root, "channel '%#' repeats mask slot %#", channel._name.c_str(), static_cast<uint32>( channel._maskSlot ) );
            if ( resolution != 0 && channel._maskResolution != resolution )
                reader.addError( "Character.SurfaceChannelResolution", root, "channel '%#' needs the same maskResolution as the other mask channels", channel._name.c_str() );
            usedSlots |= slotBit;
            resolution = channel._maskResolution;
        }
    }

    void SurfaceChannelTable::addChannel( const SurfaceChannelDef& channel )
    {
        VectorUtil::upsertBy<&SurfaceChannelDef::_name>( _listChannel, channel );
    }

    optional<uint32> SurfaceChannelTable::findChannelIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&SurfaceChannelDef::_name, uint32>( _listChannel, name );
    }

    SurfaceMask::SurfaceMask()
        : _listTexel{}
        , _paintedMin{}
        , _paintedMax{}
        , _revision{ 0 }
        , _peakValue{ 0.0f }
        , _resolution{ 0 }
    {
    }

    void SurfaceMask::initialize( uint16 resolution )
    {
        ++_revision;
        _resolution = resolution;
        _peakValue  = 0.0f;
        _paintedMin = int2{};
        _paintedMax = int2{};
        _listTexel  = vector<float32>{}; // 셀은 처음 칠할 때 잡는다
    }

    uint32 SurfaceMask::paintCircle( const float2& uvCenter, float32 uvRadius, float32 value )
    {
        if ( _resolution == 0 || uvRadius <= 0.0f )
            return 0;
        const float32      resolution  = static_cast<float32>( _resolution );
        const float32      texelRadius = uvRadius * resolution;
        const float32      centerX     = uvCenter._x * resolution;
        const float32      centerY     = uvCenter._y * resolution;
        const int32        minX        = MathUtil::max( 0, GridTopology::floorToCoordinate( centerX - texelRadius - 1.0f ) );
        const int32        maxX        = MathUtil::min( static_cast<int32>( _resolution ) - 1, GridTopology::floorToCoordinate( centerX + texelRadius + 1.0f ) );
        const int32        minY        = MathUtil::max( 0, GridTopology::floorToCoordinate( centerY - texelRadius - 1.0f ) );
        const int32        maxY        = MathUtil::min( static_cast<int32>( _resolution ) - 1, GridTopology::floorToCoordinate( centerY + texelRadius + 1.0f ) );
        const GridTopology grid( static_cast<int32>( _resolution ), static_cast<int32>( _resolution ) );
        uint32             changedCount = 0;
        int2               changedMin{ maxX + 1, maxY + 1 };
        int2               changedMax{ minX, minY };
        for ( int32 texelY = minY; texelY <= maxY; ++texelY )
        {
            for ( int32 texelX = minX; texelX <= maxX; ++texelX )
            {
                // 셀 중심까지의 거리를 본다. 반지름 안은 값 그대로 쓰고, 바깥 한 셀 폭은 부드럽게 0 으로 줄인다.
                const float32 offsetX  = static_cast<float32>( texelX ) + 0.5f - centerX;
                const float32 offsetY  = static_cast<float32>( texelY ) + 0.5f - centerY;
                const float32 distance = MathUtil::sqrt( offsetX * offsetX + offsetY * offsetY );
                const float32 weight   = CharacterGeometryUtil::computeFalloff( distance - texelRadius );
                const float32 weighted = value * weight;
                if ( weighted <= 0.0f )
                    continue;
                if ( _listTexel.empty() )
                    _listTexel.assign( static_cast<size_t>( _resolution ) * _resolution, 0.0f );
                float32& texel = _listTexel[grid.toOffset( texelX, texelY )];
                if ( weighted <= texel )
                    continue;
                texel      = weighted;
                changedMin = int2{ MathUtil::min( changedMin._x, texelX ), MathUtil::min( changedMin._y, texelY ) };
                changedMax = int2{ MathUtil::max( changedMax._x, texelX + 1 ), MathUtil::max( changedMax._y, texelY + 1 ) };
                ++changedCount;
            }
        }
        if ( changedCount > 0 )
        {
            ++_revision;
            _peakValue        = MathUtil::max( _peakValue, value );
            const bool bFirst = _paintedMax._x == 0;
            _paintedMin       = bFirst ? changedMin : int2{ MathUtil::min( _paintedMin._x, changedMin._x ), MathUtil::min( _paintedMin._y, changedMin._y ) };
            _paintedMax       = int2{ MathUtil::max( _paintedMax._x, changedMax._x ), MathUtil::max( _paintedMax._y, changedMax._y ) };
        }
        return changedCount;
    }

    float32 SurfaceMask::sample( const float2& uv ) const
    {
        if ( _listTexel.empty() )
            return 0.0f;
        const int32 maxTexel = static_cast<int32>( _resolution ) - 1;
        const int32 texelX   = MathUtil::floorToIntClamped<int32>( MathUtil::saturate( uv._x ) * static_cast<float32>( _resolution ), 0, maxTexel );
        const int32 texelY   = MathUtil::floorToIntClamped<int32>( MathUtil::saturate( uv._y ) * static_cast<float32>( _resolution ), 0, maxTexel );
        return _listTexel[GridTopology( maxTexel + 1, maxTexel + 1 ).toOffset( texelX, texelY )];
    }

    float32 SurfaceMask::computeCoverage( float32 threshold ) const
    {
        if ( _listTexel.empty() )
            return 0.0f;
        size_t count = 0;
        for ( const float32 texel : _listTexel )
        {
            count += texel >= threshold ? 1u : 0u;
        }
        return static_cast<float32>( count ) / static_cast<float32>( _listTexel.size() );
    }

    void SurfaceMask::decay( float32 amount )
    {
        // 칠한 적 없거나 다 마른 마스크는 셀을 훑지 않는다(부품 × 채널마다 매 프레임 감쇠가 온다)
        const bool bNothingToDecay = amount <= 0.0f || _peakValue <= 0.0f;
        if ( bNothingToDecay )
            return;
        // 칠한 사각형 밖은 늘 0 이다
        for ( int32 texelY = _paintedMin._y; texelY < _paintedMax._y; ++texelY )
        {
            float32* const pRow = _listTexel.data() + static_cast<size_t>( texelY ) * _resolution;
            for ( int32 texelX = _paintedMin._x; texelX < _paintedMax._x; ++texelX )
            {
                pRow[texelX] = MathUtil::max( 0.0f, pRow[texelX] - amount );
            }
        }
        _peakValue = MathUtil::max( 0.0f, _peakValue - amount );
        ++_revision;
    }

    void CharacterSurfaceState::initialize( const SurfaceChannelTable& channels, uint32 regionCount, uint32 partCount )
    {
        ++_revision;
        _listChannel = channels.getChannels();
        _regionCount = regionCount;
        _partCount   = partCount;
        _listRegionValue.assign( static_cast<size_t>( regionCount ) * _listChannel.size(), 0.0f );
        _listMask.clear();
        _listMask.resize( static_cast<size_t>( partCount ) * _listChannel.size() );
        for ( uint32 part = 0; part < partCount; ++part )
        {
            for ( size_t channelIndex = 0; channelIndex < _listChannel.size(); ++channelIndex )
            {
                _listMask[part * _listChannel.size() + channelIndex].initialize( _listChannel[channelIndex]._maskResolution );
            }
        }
    }

    optional<size_t> CharacterSurfaceState::findChannelIndex( const hashed_string& channel ) const
    {
        return VectorUtil::findIndexBy<&SurfaceChannelDef::_name>( _listChannel, channel );
    }

    bool CharacterSurfaceState::setRegionValue( uint32 region, const hashed_string& channel, float32 value )
    {
        const optional<size_t> channelIndex = findChannelIndex( channel );
        if ( channelIndex.has_value() == false || region >= _regionCount )
            return false;
        float32&      slot    = _listRegionValue[region * _listChannel.size() + *channelIndex];
        const float32 clamped = MathUtil::clamp( value, 0.0f, _listChannel[*channelIndex]._maxValue );
        if ( slot != clamped )
            ++_revision;
        slot = clamped;
        return true;
    }

    bool CharacterSurfaceState::addRegionValue( uint32 region, const hashed_string& channel, float32 amount )
    {
        const optional<size_t> channelIndex = findChannelIndex( channel );
        if ( channelIndex.has_value() == false || region >= _regionCount )
            return false;
        addToSlot( region, *channelIndex, amount );
        return true;
    }

    bool CharacterSurfaceState::addAllRegionsValue( const hashed_string& channel, float32 amount )
    {
        const optional<size_t> channelIndex = findChannelIndex( channel );
        if ( channelIndex.has_value() == false )
            return false;
        for ( uint32 region = 0; region < _regionCount; ++region )
        {
            addToSlot( region, *channelIndex, amount );
        }
        return true;
    }

    void CharacterSurfaceState::addToSlot( uint32 region, size_t channelIndex, float32 amount )
    {
        float32&      slot    = _listRegionValue[region * _listChannel.size() + channelIndex];
        const float32 clamped = MathUtil::clamp( slot + amount, 0.0f, _listChannel[channelIndex]._maxValue );
        if ( slot != clamped )
            ++_revision;
        slot = clamped;
    }

    float32 CharacterSurfaceState::getRegionValue( uint32 region, const hashed_string& channel ) const
    {
        const optional<size_t> channelIndex = findChannelIndex( channel );
        if ( channelIndex.has_value() == false || region >= _regionCount )
            return 0.0f;
        return _listRegionValue[region * _listChannel.size() + *channelIndex];
    }

    void CharacterSurfaceState::getRegionParameters( uint32 region, vector<float32>& outListValue ) const
    {
        outListValue.clear();
        if ( region >= _regionCount )
            return;
        for ( size_t channelIndex = 0; channelIndex < _listChannel.size(); ++channelIndex )
        {
            outListValue.push_back( _listRegionValue[region * _listChannel.size() + channelIndex] );
        }
    }

    bool CharacterSurfaceState::paintHit( uint32 part, uint16 region, const hashed_string& channel, const float2& uvCenter, float32 uvRadius, float32 value )
    {
        const optional<size_t> channelIndex = findChannelIndex( channel );
        if ( part >= _partCount || channelIndex.has_value() == false )
            return false;
        const float32 clamped = MathUtil::clamp( value, 0.0f, _listChannel[*channelIndex]._maxValue );
        if ( _listMask[part * _listChannel.size() + *channelIndex].paintCircle( uvCenter, uvRadius, clamped ) > 0 )
            ++_revision;
        if ( region != CharacterGeometryConstant::kNoGroup )
            (void)addRegionValue( region, channel, clamped );
        return true;
    }

    const SurfaceMask* CharacterSurfaceState::findMask( uint32 part, const hashed_string& channel ) const
    {
        const optional<size_t> channelIndex = findChannelIndex( channel );
        const bool             bNoMask      = channelIndex.has_value() == false || _listChannel[*channelIndex]._maskResolution == 0;
        if ( part >= _partCount || bNoMask )
            return nullptr;
        return &_listMask[part * _listChannel.size() + *channelIndex];
    }

    void CharacterSurfaceState::update( float32 deltaSeconds )
    {
        if ( deltaSeconds > 0.0f )
            decayChannels( deltaSeconds, &SurfaceChannelDef::_decayPerSecond );
    }

    void CharacterSurfaceState::decayChannels( float32 seconds, float32 SurfaceChannelDef::* pRatePerSecond )
    {
        const size_t channelCount = _listChannel.size();
        for ( size_t channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            const float32 amount = _listChannel[channelIndex].*pRatePerSecond * seconds;
            if ( amount <= 0.0f )
                continue;
            for ( uint32 region = 0; region < _regionCount; ++region )
            {
                float32& value = _listRegionValue[region * channelCount + channelIndex];
                if ( value > 0.0f )
                    ++_revision;
                value = MathUtil::max( 0.0f, value - amount );
            }
            for ( uint32 part = 0; part < _partCount; ++part )
            {
                SurfaceMask& mask           = _listMask[part * channelCount + channelIndex];
                const uint32 revisionBefore = mask.getRevision();
                mask.decay( amount );
                if ( mask.getRevision() != revisionBefore )
                    ++_revision;
            }
        }
    }

    void CharacterSurfaceState::clear()
    {
        for ( float32& value : _listRegionValue )
        {
            if ( value != 0.0f )
                ++_revision;
            value = 0.0f;
        }
        for ( SurfaceMask& mask : _listMask )
        {
            const uint32 revisionBefore = mask.getRevision();
            mask.decay( MathUtil::kMaxFloat ); // 모든 셀을 0 으로(감쇠는 0 아래로 내려가지 않는다)
            if ( mask.getRevision() != revisionBefore )
                ++_revision;
        }
    }

    void CharacterSurfaceState::applyWater( float32 deltaSeconds, float32 submersion )
    {
        const float32 exposure = deltaSeconds * MathUtil::saturate( submersion );
        if ( exposure > 0.0f )
            decayChannels( exposure, &SurfaceChannelDef::_washPerSecond );
    }

    float32 CharacterSurfaceState::computeMaxValue( const hashed_string& channel ) const
    {
        const optional<size_t> channelIndex = findChannelIndex( channel );
        if ( channelIndex.has_value() == false )
            return 0.0f;
        float32 maxValue = 0.0f;
        for ( uint32 region = 0; region < _regionCount; ++region )
        {
            maxValue = MathUtil::max( maxValue, _listRegionValue[region * _listChannel.size() + *channelIndex] );
        }
        // 영역 없이 칠한 자리(체액 줄기 · 탄착)는 마스크에만 있다.
        for ( uint32 part = 0; part < _partCount; ++part )
        {
            maxValue = MathUtil::max( maxValue, _listMask[part * _listChannel.size() + *channelIndex].getPeakValue() );
        }
        return maxValue;
    }

    float32 CharacterSurfaceState::computeFloorValue( const hashed_string& channel ) const
    {
        const optional<size_t> channelIndex = findChannelIndex( channel );
        if ( channelIndex.has_value() == false || _regionCount == 0 )
            return 0.0f;
        float32 floorValue = MathUtil::kMaxFloat;
        for ( uint32 region = 0; region < _regionCount; ++region )
        {
            floorValue = MathUtil::min( floorValue, _listRegionValue[region * _listChannel.size() + *channelIndex] );
        }
        return floorValue;
    }

    uint32 SurfaceMask::markTornTriangles( const AppearanceGeometry& geometry, float32 threshold, vector<uint8>& outListTorn ) const
    {
        outListTorn.assign( geometry.getTriangleCount(), SW_FALSE );
        if ( geometry._listUV.size() != geometry._listPosition.size() || getResolution() == 0 )
            return 0;
        uint32 tornCount = 0;
        for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
        {
            const float2& uvA = geometry._listUV[geometry.getCornerVertexIndex( triangle, 0 )];
            const float2& uvB = geometry._listUV[geometry.getCornerVertexIndex( triangle, 1 )];
            const float2& uvC = geometry._listUV[geometry.getCornerVertexIndex( triangle, 2 )];
            const float2  centroid( ( uvA._x + uvB._x + uvC._x ) / kTriangleCornerCount, ( uvA._y + uvB._y + uvC._y ) / kTriangleCornerCount );
            const bool    bTorn = sample( uvA ) >= threshold && sample( uvB ) >= threshold && sample( uvC ) >= threshold && sample( centroid ) >= threshold;
            if ( bTorn == false )
                continue;
            outListTorn[triangle] = SW_TRUE;
            ++tornCount;
        }
        return tornCount;
    }

    /** @brief 표면 채널 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_SHARED_ASSET_CACHE( SurfaceChannels, SurfaceChannelTable,
                           SurfaceChannelTable::kAssetType.withLoader( AssetTypeLoader::of<SurfaceChannelTable>( MemoryTag::Animation ) ) );
} // namespace sw
