#include "pch.h"

#include "Engine/Text/Localization/LocalizationBinaryTable.h"

#include "Core/Hash/Hash.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"

namespace sw
{
    namespace
    {
        struct LocalizationBinaryTableInternal
        {
            static constexpr size_t kHeaderFixedBytes = 12; ///< magic, version, cultureLength
            static constexpr size_t kCountBytes       = 8;  ///< entryCount, blobBytes
            static constexpr size_t kEntryBytes       = 16; ///< keyHash, offset, length
            static constexpr size_t kChecksumBytes    = 8;

            static uint64 computeChecksum( const uint8* pData, size_t size )
            {
                return Hash::compute( pData, size );
            }
        };
    } // namespace

    void LocalizationBinaryTable::setCulture( string_view culture )
    {
        _culture = string( culture );
    }

    expected<void> LocalizationBinaryTable::setText( string_view key, string_view text )
    {
        const expected<uint64> keyHash = _keyIndex.add( key );
        if ( keyHash.has_value() == false )
            return unexpected( keyHash.error() );
        _textMap[*keyHash] = string( text );
        return {};
    }

    void LocalizationBinaryTable::toBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        kFormat.write( outBytes );
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( _culture.size() ) );
        outBytes.insert( outBytes.end(), _culture.begin(), _culture.end() );
        uint32 blobBytes = 0;
        for ( const auto& [hash, text] : _textMap )
        {
            blobBytes += static_cast<uint32>( text.size() );
        }
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( _textMap.size() ) );
        ByteOrderCodec::appendUint32( outBytes, blobBytes );
        uint32 offset = 0;
        for ( const auto& [hash, text] : _textMap )
        {
            ByteOrderCodec::appendUint64( outBytes, hash );
            ByteOrderCodec::appendUint32( outBytes, offset );
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( text.size() ) );
            offset += static_cast<uint32>( text.size() );
        }
        for ( const auto& [hash, text] : _textMap )
        {
            outBytes.insert( outBytes.end(), text.begin(), text.end() );
        }
        const uint64 checksum = LocalizationBinaryTableInternal::computeChecksum( outBytes.data(), outBytes.size() );
        ByteOrderCodec::appendUint64( outBytes, checksum );
    }

    expected<void> LocalizationBinaryTable::parse( const uint8* pData, size_t size )
    {
        using Internal = LocalizationBinaryTableInternal;
        if ( pData == nullptr || size < Internal::kHeaderFixedBytes + Internal::kCountBytes + Internal::kChecksumBytes )
            return unexpected( Error{ ErrorType::InvalidArgument, "locres is too small" } );
        // 끝의 체크섬을 뺀 앞부분만 읽는다 — 표가 체크섬 자리를 읽지 못한다.
        const size_t   checksumPosition = size - Internal::kChecksumBytes;
        ByteReader     reader{ pData, checksumPosition };
        ByteReader     checksumReader{ pData + checksumPosition, Internal::kChecksumBytes };
        expected<void> head = kFormat.check( reader );
        if ( head.has_value() == false )
            return unexpected( head.error() );

        if ( checksumReader.readUint64() != Internal::computeChecksum( pData, checksumPosition ) )
            return unexpected( Error{ ErrorType::InvalidArgument, "locres checksum mismatch" } );

        string_view cultureView;
        cultureView = reader.readStringView();
        if ( reader.hasFailed() )
            return unexpected( Error{ ErrorType::InvalidArgument, "locres culture is out of range" } );
        string culture( cultureView );

        const uint32 entryCount = reader.readUint32();
        const uint32 blobBytes  = reader.readUint32();
        if ( reader.hasFailed() )
            return unexpected( Error{ ErrorType::InvalidArgument, "locres header is truncated" } );

        const uint64 tableBytes = static_cast<uint64>( entryCount ) * Internal::kEntryBytes;
        if ( tableBytes + blobBytes != reader.getRemainingByteCount() )
            return unexpected( Error{ ErrorType::InvalidArgument, "locres sizes do not match the file" } );
        ByteReader   table{ pData + reader.getOffset(), static_cast<size_t>( tableBytes ) };
        const uint8* pBlob = pData + reader.getOffset() + tableBytes;

        map<uint64, string> textMap;
        for ( uint32 entryIndex = 0; entryIndex < entryCount; ++entryIndex )
        {
            const uint64 hash   = table.readUint64();
            const uint32 offset = table.readUint32();
            const uint32 length = table.readUint32();
            if ( ByteReader::isRangeInside( offset, length, blobBytes ) == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "locres text is out of range" } );
            textMap[hash] = string( reinterpret_cast<const utf8*>( pBlob + offset ), length );
        }
        _culture = std::move( culture );
        _textMap = std::move( textMap );
        _keyIndex.clear(); // 읽은 표에는 키 글이 없다
        return {};
    }

    SW_ASSET_TYPE( LocalizationBinaryTable, LocalizationBinaryTable::kAssetType );
} // namespace sw
