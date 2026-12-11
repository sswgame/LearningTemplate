#include "pch.h"

#include "Engine/Environment/Terrain/LayerWeightsAsset.h"

#include "Core/File/FileUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"

namespace sw
{
    namespace
    {
        struct LayerWeightsAssetInternal
        {
            static constexpr size_t kHeaderBytes = 20;
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool LayerWeightsAsset::isValid() const
    {
        const bool bSizeInRange = 1 <= _width && _width <= kMaxResolution && 1 <= _height && _height <= kMaxResolution;
        return bSizeInRange && _bytes.size() == static_cast<size_t>( _width ) * _height * SurfaceLayerWeights::kLayerCount;
    }

    bool LayerWeightsAsset::loadFromMemory( const vector<uint8>& bytes, string_view sourceName )
    {
        using Internal = LayerWeightsAssetInternal;
        // 지역 값에 읽고 끝에서 칸 셋을 옮긴다. 진 다시 읽기는 쓰던 무게 맵을 남긴다.
        ByteReader reader{ bytes.data(), bytes.size() };
        if ( kFormat.read( reader, sourceName, Internal::kHeaderBytes ) == false )
            return false;
        const uint32 width      = reader.readUint32();
        const uint32 height     = reader.readUint32();
        const uint32 layerCount = reader.readUint32();
        const bool   bSizeOk    = 1 <= width && width <= kMaxResolution && 1 <= height && height <= kMaxResolution;
        if ( bSizeOk == false || layerCount != SurfaceLayerWeights::kLayerCount )
        {
            SW_LOG_ERROR_ID( "LayerWeightsAsset.XLayersExpectedPer", "'%#' is %#x%# with %# layers - expected 1..%# per side and %# layers", sourceName, width, height, layerCount, kMaxResolution, SurfaceLayerWeights::kLayerCount );
            return false;
        }
        const size_t  weightBytes = static_cast<size_t>( width ) * height * SurfaceLayerWeights::kLayerCount;
        vector<uint8> listByte;
        if ( reader.readPodList( listByte, weightBytes ) == false || reader.isFullyRead() == false )
        {
            SW_LOG_ERROR_ID( "LayerWeightsAsset.BytesXNeeds", "'%#' has %# bytes - %#x%# needs %#", sourceName, static_cast<uint64>( bytes.size() ), width, height,
                             static_cast<uint64>( Internal::kHeaderBytes + weightBytes ) );
            return false;
        }
        _width  = width;
        _height = height;
        _bytes  = std::move( listByte );
        return true;
    }

    bool LayerWeightsAsset::loadFromAsset( const AssetID& id )
    {
        const string_view assetID = id.view();
        vector<uint8>     bytes;
        if ( AssetIO::readBinaryAsset( id, ByteRange::whole(), bytes ) == false )
        {
            SW_LOG_ERROR_ID( "LayerWeightsAsset.LayerWeightMapCould", "Layer weight map '%#' could not be read", assetID );
            return false;
        }
        return loadFromMemory( bytes, assetID );
    }

    void LayerWeightsAsset::saveToMemory( vector<uint8>& outBytes ) const
    {
        using Internal = LayerWeightsAssetInternal;
        outBytes.clear();
        outBytes.reserve( Internal::kHeaderBytes + _bytes.size() );
        kFormat.write( outBytes );
        ByteOrderCodec::appendUint32( outBytes, _width );
        ByteOrderCodec::appendUint32( outBytes, _height );
        ByteOrderCodec::appendUint32( outBytes, SurfaceLayerWeights::kLayerCount );
        outBytes.insert( outBytes.end(), _bytes.begin(), _bytes.end() );
    }

    bool LayerWeightsAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        if ( isValid() == false )
        {
            SW_LOG_ERROR_ID( "LayerWeightsAsset.LayerWeightMapMalformed", "Layer weight map for '%#' is malformed (%#x%#, %# bytes) - not written", absPath.str(), _width, _height, static_cast<uint64>( _bytes.size() ) );
            return false;
        }
        vector<uint8> bytes;
        saveToMemory( bytes );
        return FileUtil::writeFile( absPath, bytes.data(), bytes.size() ).has_value();
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( LayerWeightsAsset, LayerWeightsAsset::kAssetType );
} // namespace sw
