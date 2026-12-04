#include "pch.h"

#include "Engine/Character/Fit/CharacterSurfaceState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StagedRead.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Character/CharacterDataReader.h"
#include "Engine/Character/Fit/AppearanceGeometry.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw
{
    SurfaceChannelDef::SurfaceChannelDef()
        : _bClip{ SW_FALSE }
    {
    }

    bool SurfaceChannelTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        CharacterDataReader reader( sourceName );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.parseRoot( document, xmlText, "SurfaceChannels", root );
        return StagedRead::into( *this, [&]( SurfaceChannelTable& staged )
        {
            if ( bRoot )
                staged.readRoot( root, reader );
            return reader.finish();
        } );
    }

    bool SurfaceChannelTable::loadFromAsset( const AssetID& assetID )
    {
        CharacterDataReader reader( assetID.view() );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.loadRoot( document, assetID, "SurfaceChannels", root );
        return StagedRead::into( *this, [&]( SurfaceChannelTable& staged )
        {
            if ( bRoot )
                staged.readRoot( root, reader );
            return reader.finish();
        } );
    }

    void SurfaceChannelTable::readRoot( const XMLNode& root, CharacterDataReader& reader )
    {
        reader.reportUnexpectedAttributes( root );
        for ( XMLNode child = root.findChild(); child; child = child.findNextSibling() )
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
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "repeats channel '%#'", channel._name.c_str() );
                reader.addError( "Character.SurfaceChannelRepeated", child, message );
            }
            else
            {
                _listChannel.push_back( channel );
            }
        }
    }

    void SurfaceChannelTable::addChannel( const SurfaceChannelDef& channel )
    {
        for ( SurfaceChannelDef& existing : _listChannel )
        {
            if ( existing._name == channel._name )
            {
                existing = channel;
                return;
            }
        }
        _listChannel.push_back( channel );
    }

    optional<uint32> SurfaceChannelTable::findChannelIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&SurfaceChannelDef::_name, uint32>( _listChannel, name );
    }
} // namespace sw

namespace sw
{
    SurfaceMask::SurfaceMask()
        : _listTexel{}
        , _revision{ 0 }
        , _resolution{ 0 }
    {
    }

    void SurfaceMask::initialize( uint16 resolution )
    {
        ++_revision;
        _resolution = resolution;
        _listTexel.assign( static_cast<size_t>( resolution ) * resolution, 0.0f );
    }

    uint32 SurfaceMask::paintCircle( const float2& uvCenter, float32 uvRadius, float32 value )
    {
        if ( _resolution == 0 || uvRadius <= 0.0f )
            return 0;
        const float32      resolution  = static_cast<float32>( _resolution );
        const float32      texelRadius = uvRadius * resolution;
        const float32      centerX     = uvCenter._x * resolution;
        const float32      centerY     = uvCenter._y * resolution;
        const int32        minX        = MathUtil::max( 0, static_cast<int32>( MathUtil::floor( centerX - texelRadius - 1.0f ) ) );
        const int32        maxX        = MathUtil::min( static_cast<int32>( _resolution ) - 1, static_cast<int32>( MathUtil::floor( centerX + texelRadius + 1.0f ) ) );
        const int32        minY        = MathUtil::max( 0, static_cast<int32>( MathUtil::floor( centerY - texelRadius - 1.0f ) ) );
        const int32        maxY        = MathUtil::min( static_cast<int32>( _resolution ) - 1, static_cast<int32>( MathUtil::floor( centerY + texelRadius + 1.0f ) ) );
        const GridTopology grid( static_cast<int32>( _resolution ), static_cast<int32>( _resolution ) );
        uint32             changedCount = 0;
        for ( int32 texelY = minY; texelY <= maxY; ++texelY )
        {
            for ( int32 texelX = minX; texelX <= maxX; ++texelX )
            {
                // 셀 중심까지의 거리를 본다. 반지름 안은 값 그대로 쓰고, 바깥 한 셀 폭은 부드럽게 0 으로 줄인다.
                const float32 offsetX  = static_cast<float32>( texelX ) + 0.5f - centerX;
                const float32 offsetY  = static_cast<float32>( texelY ) + 0.5f - centerY;
                const float32 distance = MathUtil::sqrt( offsetX * offsetX + offsetY * offsetY );
                const float32 weight   = CharacterGeometryUtil::computeFalloff( distance - texelRadius );
                if ( weight <= 0.0f )
                    continue;
                float32&      texel    = _listTexel[grid.toOffset( texelX, texelY )];
                const float32 weighted = value * weight;
                if ( weighted <= texel )
                    continue;
                texel = weighted;
                ++changedCount;
            }
        }
        if ( changedCount > 0 )
            ++_revision;
        return changedCount;
    }

    float32 SurfaceMask::sample( const float2& uv ) const
    {
        if ( _resolution == 0 )
            return 0.0f;
        const int32 maxTexel = static_cast<int32>( _resolution ) - 1;
        const int32 texelX   = MathUtil::clamp( static_cast<int32>( MathUtil::floor( MathUtil::saturate( uv._x ) * _resolution ) ), 0, maxTexel );
        const int32 texelY   = MathUtil::clamp( static_cast<int32>( MathUtil::floor( MathUtil::saturate( uv._y ) * _resolution ) ), 0, maxTexel );
        return _listTexel[GridTopology( maxTexel + 1, maxTexel + 1 ).toOffset( texelX, texelY )];
    }

    void SurfaceMask::decay( float32 amount )
    {
        if ( amount <= 0.0f )
            return;
        bool bChanged = false;
        for ( float32& texel : _listTexel )
        {
            bChanged = bChanged || texel > 0.0f;
            texel    = MathUtil::max( 0.0f, texel - amount );
        }
        if ( bChanged )
            ++_revision;
    }
} // namespace sw

namespace sw
{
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

    bool CharacterSurfaceState::setRegionValue( uint32 region, const hashed_string& channel, float32 value )
    {
        for ( size_t channelIndex = 0; channelIndex < _listChannel.size(); ++channelIndex )
        {
            if ( _listChannel[channelIndex]._name != channel || region >= _regionCount )
                continue;
            float32&      slot    = _listRegionValue[region * _listChannel.size() + channelIndex];
            const float32 clamped = MathUtil::clamp( value, 0.0f, _listChannel[channelIndex]._maxValue );
            if ( slot != clamped )
                ++_revision;
            slot = clamped;
            return true;
        }
        return false;
    }

    bool CharacterSurfaceState::addRegionValue( uint32 region, const hashed_string& channel, float32 amount )
    {
        return setRegionValue( region, channel, getRegionValue( region, channel ) + amount );
    }

    float32 CharacterSurfaceState::getRegionValue( uint32 region, const hashed_string& channel ) const
    {
        for ( size_t channelIndex = 0; channelIndex < _listChannel.size(); ++channelIndex )
        {
            if ( _listChannel[channelIndex]._name == channel && region < _regionCount )
                return _listRegionValue[region * _listChannel.size() + channelIndex];
        }
        return 0.0f;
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
        if ( part >= _partCount )
            return false;
        for ( size_t channelIndex = 0; channelIndex < _listChannel.size(); ++channelIndex )
        {
            if ( _listChannel[channelIndex]._name != channel )
                continue;
            const float32 clamped = MathUtil::clamp( value, 0.0f, _listChannel[channelIndex]._maxValue );
            if ( _listMask[part * _listChannel.size() + channelIndex].paintCircle( uvCenter, uvRadius, clamped ) > 0 )
                ++_revision;
            if ( region != CharacterGeometryConstant::kNoGroup )
                (void)addRegionValue( region, channel, clamped );
            return true;
        }
        return false;
    }

    const SurfaceMask* CharacterSurfaceState::findMask( uint32 part, const hashed_string& channel ) const
    {
        if ( part >= _partCount )
            return nullptr;
        for ( size_t channelIndex = 0; channelIndex < _listChannel.size(); ++channelIndex )
        {
            if ( _listChannel[channelIndex]._name == channel && _listChannel[channelIndex]._maskResolution > 0 )
                return &_listMask[part * _listChannel.size() + channelIndex];
        }
        return nullptr;
    }

    void CharacterSurfaceState::update( float32 deltaSeconds )
    {
        if ( deltaSeconds <= 0.0f )
            return;
        const size_t channelCount = _listChannel.size();
        for ( size_t channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            const float32 amount = _listChannel[channelIndex]._decayPerSecond * deltaSeconds;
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
        if ( exposure <= 0.0f )
            return;
        const size_t channelCount = _listChannel.size();
        for ( size_t channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            const float32 amount = _listChannel[channelIndex]._washPerSecond * exposure;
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

    float32 CharacterSurfaceState::computeMaxValue( const hashed_string& channel ) const
    {
        float32 maxValue = 0.0f;
        for ( uint32 region = 0; region < _regionCount; ++region )
        {
            maxValue = MathUtil::max( maxValue, getRegionValue( region, channel ) );
        }
        return maxValue;
    }
} // namespace sw

namespace sw
{
    uint32 SurfaceMask::markTornTriangles( const AppearanceGeometry& geometry, float32 threshold, vector<uint8>& outListTorn ) const
    {
        outListTorn.assign( geometry.getTriangleCount(), SW_FALSE );
        if ( geometry._listUV.size() != geometry._listPosition.size() || getResolution() == 0 )
            return 0;
        uint32 tornCount = 0;
        for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
        {
            const float2& uvA = geometry._listUV[geometry._listIndex[static_cast<size_t>( triangle ) * 3]];
            const float2& uvB = geometry._listUV[geometry._listIndex[static_cast<size_t>( triangle ) * 3 + 1]];
            const float2& uvC = geometry._listUV[geometry._listIndex[static_cast<size_t>( triangle ) * 3 + 2]];
            const float2  centroid( ( uvA._x + uvB._x + uvC._x ) / 3.0f, ( uvA._y + uvB._y + uvC._y ) / 3.0f );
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
