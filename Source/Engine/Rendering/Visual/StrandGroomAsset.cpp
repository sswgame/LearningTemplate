#include "pch.h"

#include "Engine/Rendering/Visual/StrandGroomAsset.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Rendering/Visual/StrandHairShape.h"

namespace sw
{
    bool StrandGroomAsset::isValid() const
    {
        if ( _pointCount < StrandHairShape::kMinPointCount || StrandHairShape::kMaxPointCount < _pointCount )
            return false;
        const uint32 strandCount   = getStrandCount();
        const bool   bCountInRange = 0 < strandCount && strandCount <= StrandHairShape::kMaxStrandCount;
        const bool   bWholeStrands = _listPoint.size() == static_cast<size_t>( strandCount ) * _pointCount;
        if ( bCountInRange == false || bWholeStrands == false )
            return false;
        for ( const float3& point : _listPoint )
        {
            const bool bFiniteXY = MathUtil::isFinite( point._x ) && MathUtil::isFinite( point._y );
            if ( bFiniteXY == false || MathUtil::isFinite( point._z ) == false )
                return false;
        }
        return true;
    }

    void StrandGroomAsset::buildRestPoints( vector<float4>& outListPoint ) const
    {
        outListPoint.clear();
        outListPoint.reserve( _listPoint.size() );
        for ( size_t index = 0; index < _listPoint.size(); ++index )
        {
            const float3& point = _listPoint[index];
            const float32 ratio = static_cast<float32>( index % _pointCount ) / static_cast<float32>( _pointCount - 1 );
            outListPoint.push_back( float4{ point._x, point._y, point._z, ratio } );
        }
    }

    void StrandGroomAsset::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        kFormat.write( outBytes );
        ByteWriter writer{ outBytes };
        writer.writeUint32( _pointCount );
        writer.writeUint32( getStrandCount() );
        for ( const float3& point : _listPoint )
        {
            writer.writeFloat3( point );
        }
    }

    bool StrandGroomAsset::readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel )
    {
        ByteReader reader{ pData, byteCount };
        if ( kFormat.read( reader, sourceLabel ) == false )
            return false;
        StrandGroomAsset staged;
        staged._pointCount       = reader.readUint32();
        const uint32 strandCount = reader.readUint32();
        // 개수를 먼저 자른다 — 파일이 적은 값으로 큰 버퍼를 잡지 않는다.
        const bool bCountInRange = staged._pointCount <= StrandHairShape::kMaxPointCount && strandCount <= StrandHairShape::kMaxStrandCount;
        if ( bCountInRange && reader.hasFailed() == false )
        {
            staged._listPoint.resize( static_cast<size_t>( strandCount ) * staged._pointCount );
            for ( float3& point : staged._listPoint )
            {
                point._x = reader.readFloat32();
                point._y = reader.readFloat32();
                point._z = reader.readFloat32();
            }
        }
        const bool bWholeFile = bCountInRange && reader.isFullyRead();
        if ( bWholeFile == false || staged.isValid() == false )
        {
            SW_LOG_ERROR_ID( "StrandGroomAsset.Malformed", "Strand groom '%#' is malformed", sourceLabel );
            return false;
        }
        *this = std::move( staged );
        return true;
    }

    bool StrandGroomAsset::loadFromAsset( const AssetID& assetID )
    {
        return AssetIO::readWholeBinaryAsset( assetID, "가닥 그룸", [this, &assetID]( const vector<uint8>& bytes )
        { return readFromBytes( bytes.data(), bytes.size(), assetID.view() ); } );
    }
} // namespace sw

namespace sw
{
    SW_SHARED_ASSET_CACHE( StrandGroom, StrandGroomAsset, StrandGroomAsset::kAssetType.withLoader( AssetTypeLoader::of<StrandGroomAsset>( MemoryTag::RenderCPU ) ) );
} // namespace sw
