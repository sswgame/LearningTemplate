#include "pch.h"

#include "Engine/Graphics/Lighting/LightProbeGrid.h"

#include "Core/File/FileUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct LightProbeGridInternal
        {
            /// @brief 머리말 바이트 수 — 매직 · 버전 · 시작점 · 간격 · 프로브 수 셋.
            static constexpr FormatDesc kFormat{ "SWLP" };
            static constexpr size_t     kHeaderBytes = sizeof( uint32 ) * 2 + sizeof( float32 ) * 6 + sizeof( uint32 ) * 3;
            /// @brief 프로브 하나의 바이트 수입니다.
            static constexpr size_t kProbeBytes = sizeof( float32 ) * SH9Color::kCoefficientCount;
        };
    } // namespace
} // namespace sw

namespace sw
{
    uint32 LightProbeGridLayout::getProbeCount() const
    {
        // 두 축의 곱은 64 비트에 들어가고, 상한 안이면 셋째 축을 곱해도 2^54 아래다.
        const uint64 countXY = static_cast<uint64>( _countX ) * _countY;
        if ( countXY > kMaxProbeCount )
            return 0;
        const uint64 count = countXY * _countZ;
        return count <= kMaxProbeCount ? static_cast<uint32>( count ) : 0u;
    }

    float3 LightProbeGridLayout::computeProbePosition( uint32 probeIndex ) const
    {
        SW_CHECK_INDEX( probeIndex, getProbeCount() ); // 빈 격자면 아래 나눗셈이 0 으로 나눈다
        const uint32 cellX = probeIndex % _countX;
        const uint32 cellY = ( probeIndex / _countX ) % _countY;
        const uint32 cellZ = probeIndex / ( _countX * _countY );
        return float3{ _origin._x + _spacing._x * static_cast<float32>( cellX ), _origin._y + _spacing._y * static_cast<float32>( cellY ),
                       _origin._z + _spacing._z * static_cast<float32>( cellZ ) };
    }

    bool LightProbeGridLayout::matches( const LightProbeGridLayout& other, float32 tolerance ) const
    {
        const bool bSameCount   = _countX == other._countX && _countY == other._countY && _countZ == other._countZ;
        const bool bSameOrigin  = ( _origin - other._origin ).getLength() <= tolerance;
        const bool bSameSpacing = ( _spacing - other._spacing ).getLength() <= tolerance;
        return bSameCount && bSameOrigin && bSameSpacing;
    }
} // namespace sw

namespace sw
{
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
        return;
    }

    void LightProbeGrid::clear()
    {
        _layout = LightProbeGridLayout{};
        _listProbe.clear();
    }

    void LightProbeGrid::makeBytes( vector<uint8>& outBytes ) const
    {
        using Internal = LightProbeGridInternal;
        outBytes.clear();
        outBytes.reserve( Internal::kHeaderBytes + Internal::kProbeBytes * _listProbe.size() );
        ByteWriter writer{ outBytes };
        Internal::kFormat.write( outBytes );
        writer.writeFloat32( _layout._origin._x );
        writer.writeFloat32( _layout._origin._y );
        writer.writeFloat32( _layout._origin._z );
        writer.writeFloat32( _layout._spacing._x );
        writer.writeFloat32( _layout._spacing._y );
        writer.writeFloat32( _layout._spacing._z );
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
        using Internal = LightProbeGridInternal;
        if ( pData == nullptr || size < Internal::kHeaderBytes )
            return unexpected( Error{ ErrorKind::InvalidArgument, "probe file is shorter than its header" } );
        ByteReader     reader{ pData, size };
        expected<void> head = Internal::kFormat.check( reader );
        if ( head.has_value() == false )
            return unexpected( std::move( head.error() ) );
        LightProbeGridLayout layout{};
        layout._origin._x  = reader.readFloat32();
        layout._origin._y  = reader.readFloat32();
        layout._origin._z  = reader.readFloat32();
        layout._spacing._x = reader.readFloat32();
        layout._spacing._y = reader.readFloat32();
        layout._spacing._z = reader.readFloat32();
        layout._countX     = reader.readUint32();
        layout._countY     = reader.readUint32();
        layout._countZ     = reader.readUint32();
        // 셋의 곱은 64 비트로도 넘친다 — 2^31 × 2^31 × 4 는 0 이 되어 머리만 있는 파일이 "길이가 맞아" 보인다.
        uint64         probeCount = 0;
        LightProbeGrid staged{};
        const bool     bCountOk = ByteReader::tryMultiplyCounts( { layout._countX, layout._countY, layout._countZ }, probeCount ) && probeCount <= LightProbeGridLayout::kMaxProbeCount;
        const bool     bRead    = bCountOk && reader.readList( staged._listProbe, probeCount, Internal::kProbeBytes, [&]( SH9Color& probe )
               {
            for ( float32& coefficient : probe._arrCoefficient )
            {
                coefficient = reader.readFloat32();
            }
        } );
        if ( bRead == false || reader.isFullyRead() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "probe file length does not match its grid size, or it holds a non-finite value" } );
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
        return FileUtil::writeFile( absPath, bytes.data(), bytes.size() ).has_value();
    }

    expected<void> LightProbeGrid::loadFromAsset( const AssetID& assetID )
    {
        vector<uint8> bytes;
        if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "probe file could not be read", assetID.view() } );
        return readFromBytes( bytes.data(), bytes.size() );
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( LightProbeGrid, LightProbeGrid::kAssetType );
} // namespace sw
