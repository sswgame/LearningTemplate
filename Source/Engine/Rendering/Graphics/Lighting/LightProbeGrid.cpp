#include "pch.h"

#include "Engine/Rendering/Graphics/Lighting/LightProbeGrid.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /// @brief 머리말 바이트 수 — 매직 · 버전 · 시작점 · 간격 · 프로브 수 셋.
        constexpr FormatDesc kLightProbeGridFormat{ "SWLP" };
        constexpr size_t     kLightProbeGridHeaderBytes = sizeof( uint32 ) * 2 + sizeof( float32 ) * 6 + sizeof( uint32 ) * 3;
        /// @brief 프로브 하나의 바이트 수입니다.
        constexpr size_t kProbeBytes = sizeof( float32 ) * SH9Color::kCoefficientCount;

        /** @brief 공유 캐시의 로더입니다 — 읽지 못한 까닭을 남깁니다. */
        [[nodiscard]] bool loadSharedLightProbeGrid( const AssetID& assetID, LightProbeGrid& outGrid )
        {
            const expected<void> loaded = outGrid.loadFromAsset( assetID );
            if ( loaded.has_value() == false )
                SW_LOG_ERROR_ID( "LightProbeGrid.LoadFailed", "라이트 프로브 격자 '%#' 를 읽지 못했습니다(%#)", assetID.view(), loaded.error() );
            return loaded.has_value();
        }
    } // namespace

    uint32 LightProbeGridLayout::getProbeCount() const
    {
        // 두 축의 곱은 64 비트에 들어가고, 상한 안이면 셋째 축을 곱해도 2^54 아래다.
        const uint64 countXY = static_cast<uint64>( _countX ) * _countY;
        if ( countXY > kMaxProbeCount )
            return 0;
        const uint64 count = countXY * _countZ;
        return count <= kMaxProbeCount ? static_cast<uint32>( count ) : 0u;
    }

    bool LightProbeGridLayout::matches( const LightProbeGridLayout& other, float32 tolerance ) const
    {
        const bool bSameCount   = _countX == other._countX && _countY == other._countY && _countZ == other._countZ;
        const bool bSameOrigin  = ( _origin - other._origin ).getLength() <= tolerance;
        const bool bSameSpacing = ( _spacing - other._spacing ).getLength() <= tolerance;
        return bSameCount && bSameOrigin && bSameSpacing;
    }

    void LightProbeGrid::validate( ValidationContext& context ) const
    {
        const bool bPositiveSpacing   = _layout._spacing._x > 0.0f && _layout._spacing._y > 0.0f && _layout._spacing._z > 0.0f;
        const bool bHasProbe          = _layout.getProbeCount() > 0;
        const bool bMatchesProbeCount = _listProbe.size() == static_cast<size_t>( _layout.getProbeCount() );
        if ( bPositiveSpacing == false )
        {
            context.addError( "LightProbeGrid.Invalid", "probe spacing must be positive on every axis" );
            return;
        }
        if ( bHasProbe == false )
        {
            context.addError( "LightProbeGrid.Invalid", "probe grid has no probe on some axis, or more probes than LightProbeGridLayout::kMaxProbeCount" );
            return;
        }
        if ( bMatchesProbeCount == false )
        {
            context.addError( "LightProbeGrid.Invalid", "probe list does not match the grid size" );
            return;
        }
    }

    void LightProbeGrid::clear()
    {
        _layout = LightProbeGridLayout{};
        _listProbe.clear();
    }

    void LightProbeGrid::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        outBytes.reserve( kLightProbeGridHeaderBytes + kProbeBytes * _listProbe.size() );
        ByteWriter writer{ outBytes };
        kLightProbeGridFormat.write( outBytes );
        writer.writeFloat3( _layout._origin );
        writer.writeFloat3( _layout._spacing );
        writer.writeUint32( _layout._countX );
        writer.writeUint32( _layout._countY );
        writer.writeUint32( _layout._countZ );
        for ( const SH9Color& probe : _listProbe )
        {
            for ( const float32 coefficient : probe._arrCoefficient )
            {
                writer.writeFloat32( coefficient );
            }
        }
    }

    expected<void> LightProbeGrid::readFromBytes( const uint8* pData, size_t size )
    {
        if ( pData == nullptr || size < kLightProbeGridHeaderBytes )
            return unexpected( Error{ Error::Type::InvalidArgument, "probe file is shorter than its header" } );
        ByteReader     reader{ pData, size };
        expected<void> head = kLightProbeGridFormat.check( reader );
        if ( head.has_value() == false )
            return unexpected( head.error() );
        LightProbeGridLayout layout{};
        layout._origin  = reader.readFloat3();
        layout._spacing = reader.readFloat3();
        layout._countX  = reader.readUint32();
        layout._countY  = reader.readUint32();
        layout._countZ  = reader.readUint32();
        // 셋의 곱은 64 비트로도 넘친다 — 2^31 × 2^31 × 4 는 0 이 되어 머리만 있는 파일이 "길이가 맞아" 보인다.
        uint64         probeCount = 0;
        LightProbeGrid staged{};
        const bool     bCountOk = ByteReader::tryMultiplyCounts( { layout._countX, layout._countY, layout._countZ }, probeCount ) && probeCount <= LightProbeGridLayout::kMaxProbeCount;
        const bool     bRead    = bCountOk && reader.readList( staged._listProbe, probeCount, kProbeBytes, [&]( SH9Color& probe )
        {
            for ( float32& coefficient : probe._arrCoefficient )
            {
                coefficient = reader.readFloat32();
            }
        } );
        if ( bRead == false || reader.isFullyRead() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "probe file length does not match its grid size, or it holds a non-finite value" } );
        staged._layout       = layout;
        expected<void> valid = ValidationContext::validateToExpected( staged, {} );
        if ( valid.has_value() == false )
            return valid;
        *this = std::move( staged );
        return {};
    }

    bool LightProbeGrid::saveToFile( const AbsolutePath& absPath ) const
    {
        vector<uint8> bytes;
        makeBytes( bytes );
        return FileUtil::writeFile( absPath, bytes ).has_value();
    }

    expected<void> LightProbeGrid::loadFromAsset( const AssetID& assetID )
    {
        return AssetIO::readWholeBinaryAsset( assetID, "라이트 프로브 격자", [this]( const vector<uint8>& bytes )
        { return readFromBytes( bytes.data(), bytes.size() ); } );
    }

    SW_SHARED_ASSET_CACHE( LightProbeGrid, LightProbeGrid, LightProbeGrid::kAssetType.withLoader( AssetTypeLoader::with<LightProbeGrid, &loadSharedLightProbeGrid>( MemoryTag::RenderCPU ) ) );
} // namespace sw
