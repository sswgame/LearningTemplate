#include "pch.h"

#include "Engine/Environment/Terrain/HeightfieldAsset.h"

#include "Core/File/FileUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"

namespace sw
{
    namespace
    {
        struct HeightfieldAssetInternal
        {
            static constexpr size_t kHeaderBytes = 16;
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool HeightfieldAsset::isValid() const
    {
        if ( _resolution < 2 || _resolution > kMaxResolution )
            return false;
        const size_t sampleCount = static_cast<size_t>( _resolution ) * _resolution;
        const size_t cellCount   = static_cast<size_t>( _resolution - 1 ) * ( _resolution - 1 );
        return _listHeight.size() == sampleCount && ( _listHoleCell.empty() || _listHoleCell.size() == cellCount );
    }

    bool HeightfieldAsset::loadFromMemory( const vector<uint8>& bytes, string_view sourceName )
    {
        using Internal = HeightfieldAssetInternal;
        // 지역 값에 읽고 끝에서 칸 셋을 옮긴다. 진 다시 읽기는 쓰던 높이장을 남긴다.
        ByteReader reader{ bytes.data(), bytes.size() };
        if ( kFormat.read( reader, sourceName, Internal::kHeaderBytes ) == false )
            return false;
        const uint32 resolution = reader.readUint32();
        const uint32 flags      = reader.readUint32();
        if ( resolution < 2 || resolution > kMaxResolution )
        {
            SW_LOG_ERROR_ID( "HeightfieldAsset.ResolutionExpected", "'%#' has resolution %# - expected 2..%#", sourceName, resolution, kMaxResolution );
            return false;
        }
        const size_t   sampleCount = static_cast<size_t>( resolution ) * resolution;
        const size_t   cellCount   = ( flags & kFlagHoleMask ) != 0u ? static_cast<size_t>( resolution - 1 ) * ( resolution - 1 ) : 0u;
        vector<uint16> listHeight;
        vector<uint8>  listHoleCell;
        const bool     bBodyRead = reader.readPodList( listHeight, sampleCount ) && reader.readPodList( listHoleCell, cellCount ) && reader.isFullyRead();
        if ( bBodyRead == false )
        {
            SW_LOG_ERROR_ID( "HeightfieldAsset.BytesResolutionNeeds", "'%#' has %# bytes - resolution %# needs %#", sourceName, static_cast<uint64>( bytes.size() ), resolution,
                             static_cast<uint64>( Internal::kHeaderBytes + sampleCount * 2 + cellCount ) );
            return false;
        }
        _resolution   = resolution;
        _listHeight   = std::move( listHeight );
        _listHoleCell = std::move( listHoleCell );
        return true;
    }

    bool HeightfieldAsset::loadFromAsset( const AssetID& id )
    {
        const string_view assetID = id.view();
        vector<uint8>     bytes;
        if ( AssetIO::readBinaryAsset( id, ByteRange::whole(), bytes ) == false )
        {
            SW_LOG_ERROR_ID( "HeightfieldAsset.HeightfieldCouldNotRead", "Heightfield '%#' could not be read", assetID );
            return false;
        }
        return loadFromMemory( bytes, assetID );
    }

    void HeightfieldAsset::saveToMemory( vector<uint8>& outBytes ) const
    {
        using Internal = HeightfieldAssetInternal;
        outBytes.clear();
        const bool bHoles = _listHoleCell.empty() == false;
        outBytes.reserve( Internal::kHeaderBytes + _listHeight.size() * 2 + _listHoleCell.size() );
        kFormat.write( outBytes );
        ByteOrderCodec::appendUint32( outBytes, _resolution );
        ByteOrderCodec::appendUint32( outBytes, bHoles ? kFlagHoleMask : 0u );
        for ( const uint16 height : _listHeight )
        {
            outBytes.push_back( static_cast<uint8>( height & 0xFFu ) );
            outBytes.push_back( static_cast<uint8>( height >> 8 ) );
        }
        outBytes.insert( outBytes.end(), _listHoleCell.begin(), _listHoleCell.end() );
    }

    bool HeightfieldAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        if ( isValid() == false )
        {
            SW_LOG_ERROR_ID( "HeightfieldAsset.HeightfieldMalformedResolutionNot", "Heightfield for '%#' is malformed (resolution %#) - not written", absPath.str(), _resolution );
            return false;
        }
        vector<uint8> bytes;
        saveToMemory( bytes );
        return FileUtil::writeFile( absPath, bytes.data(), bytes.size() ).has_value();
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( HeightfieldAsset, HeightfieldAsset::kAssetType );
} // namespace sw
