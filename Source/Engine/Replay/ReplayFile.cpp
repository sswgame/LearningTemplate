#include "pch.h"

#include "Engine/Replay/ReplayFile.h"

#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

namespace sw
{
    namespace
    {
        struct ReplayFileInternal
        {
            static constexpr uint32 kEndTag = ByteOrderCodec::makeFourCC( "SWRE" );

            /** @brief @p recordStart 부터 지금 끝까지의 CRC 를 붙입니다. */
            static void appendCRC( vector<uint8>& inoutBytes, size_t recordStart )
            {
                ByteOrderCodec::appendUint32( inoutBytes, Hash::compute<HashAlgorithm::CRC32>( inoutBytes.data() + recordStart, inoutBytes.size() - recordStart ) );
            }
            /** @brief CRC 칸을 읽어 @p recordStart 부터 그 칸 앞까지의 CRC 와 견줍니다. */
            static bool readCRC( ByteReader& reader, const uint8* pData, size_t recordStart )
            {
                const size_t recordEnd = reader.getOffset();
                const uint32 crc       = reader.readUint32();
                return reader.hasFailed() == false && crc == Hash::compute<HashAlgorithm::CRC32>( pData + recordStart, recordEnd - recordStart );
            }
            static bool refuseTruncated( string_view sourceName, const utf8* pReason )
            {
                SW_LOG_ERROR_ID( "Replay.Truncated", "Replay '%#' is not read: %#", sourceName, pReason );
                return false;
            }
        };
    } // namespace

    ReplayFile::ReplayFile()
        : ReplayFile( 0 )
    {
    }

    ReplayFile::ReplayFile( uint64 buildID )
        : _listChunk{}
        , _buildID{ buildID }
    {
    }

    void ReplayFile::addChunk( ReplayTrack track, uint32 tick, vector<uint8> bytes )
    {
        SW_CHECK_INDEX( static_cast<size_t>( track ), kEnumCount<ReplayTrack> );
        SW_ASSERT( bytes.size() <= std::numeric_limits<uint32>::max() ); // 바이트 수 칸이 uint32 다
        _listChunk.push_back( ReplayChunk{ std::move( bytes ), tick, track } );
    }

    void ReplayFile::write( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        kFormat.write( outBytes );
        ByteOrderCodec::appendUint64( outBytes, _buildID );
        ReplayFileInternal::appendCRC( outBytes, 0 );
        for ( const ReplayChunk& chunk : _listChunk )
        {
            const size_t recordStart = outBytes.size();
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( chunk._track ) );
            ByteOrderCodec::appendUint32( outBytes, chunk._tick );
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( chunk._bytes.size() ) );
            outBytes.insert( outBytes.end(), chunk._bytes.begin(), chunk._bytes.end() );
            ReplayFileInternal::appendCRC( outBytes, recordStart );
        }
        const size_t endStart = outBytes.size();
        ByteOrderCodec::appendUint32( outBytes, ReplayFileInternal::kEndTag );
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( _listChunk.size() ) );
        ReplayFileInternal::appendCRC( outBytes, endStart );
    }

    bool ReplayFile::read( const uint8* pData, size_t byteCount, uint64 expectedBuildID, string_view sourceName )
    {
        return readChecked( pData, byteCount, &expectedBuildID, sourceName );
    }

    bool ReplayFile::readFromAnyBuild( const uint8* pData, size_t byteCount, string_view sourceName )
    {
        return readChecked( pData, byteCount, nullptr, sourceName );
    }

    bool ReplayFile::readFile( const DiskPath& path, uint64 expectedBuildID )
    {
        return readFileChecked( path, &expectedBuildID );
    }

    bool ReplayFile::readFileFromAnyBuild( const DiskPath& path )
    {
        return readFileChecked( path, nullptr );
    }

    bool ReplayFile::readFileChecked( const DiskPath& path, const uint64* pExpectedBuildID )
    {
        FileStat stat;
        if ( FileUtil::getFileStat( path, stat ) == false )
        {
            SW_LOG_ERROR_ID( "Replay.FileMissing", "Replay '%#' is not read: there is no such file", path.str() );
            return false;
        }
        if ( stat._sizeBytes > kMaxFileBytes )
        {
            SW_LOG_ERROR_ID( "Replay.TooLarge", "Replay '%#' is not read: %# bytes is over the %# byte limit", path.str(), stat._sizeBytes, kMaxFileBytes );
            return false;
        }
        // 잰 크기만 읽는다. 그 사이 파일이 자라도 할당은 상한 안이고, 덜 읽은 꼬리는 끝 표시 검사가 잘림으로 거절한다.
        vector<uint8> bytes;
        if ( FileUtil::readFile( path, bytes, ByteRange{ 0, stat._sizeBytes } ).has_value() == false )
            return false; // 파일 입구가 까닭을 남겼다
        return readChecked( bytes.data(), bytes.size(), pExpectedBuildID, path.str() );
    }

    expected<void> ReplayFile::writeFile( const AbsolutePath& path ) const
    {
        vector<uint8> bytes;
        write( bytes );
        if ( bytes.size() > kMaxFileBytes )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the replay is over the file size limit and could not be read back", path.c_str() } );
        return FileUtil::writeFile( path, bytes.data(), bytes.size() );
    }

    bool ReplayFile::readChecked( const uint8* pData, size_t byteCount, const uint64* pExpectedBuildID, string_view sourceName )
    {
        if ( pData == nullptr || byteCount < kHeadBytes )
            return ReplayFileInternal::refuseTruncated( sourceName, "the bytes are shorter than the head" );
        ByteReader reader( pData, byteCount );
        // 표 · 판을 CRC 보다 먼저 본다 — 다른 형식 · 다른 판의 파일은 깨진 파일이 아니라 다른 파일이다.
        if ( kFormat.read( reader, sourceName ) == false )
            return false;
        const uint64 buildID = reader.readUint64();
        if ( ReplayFileInternal::readCRC( reader, pData, 0 ) == false )
            return ReplayFileInternal::refuseTruncated( sourceName, "the head CRC does not match" );
        if ( pExpectedBuildID != nullptr && buildID != *pExpectedBuildID )
        {
            SW_LOG_ERROR_ID( "Replay.BuildMismatch", "Replay '%#' is not read: recorded by build %# and this build is %# - a replay only plays on the build that recorded it", sourceName, buildID,
                             *pExpectedBuildID );
            return false;
        }

        vector<ReplayChunk> listChunk;
        while ( true )
        {
            const size_t recordStart = reader.getOffset();
            const uint32 first       = reader.readUint32();
            if ( reader.hasFailed() )
                return ReplayFileInternal::refuseTruncated( sourceName, "the end mark is missing" );
            if ( first == ReplayFileInternal::kEndTag )
            {
                const uint32 chunkCount = reader.readUint32();
                if ( ReplayFileInternal::readCRC( reader, pData, recordStart ) == false )
                    return ReplayFileInternal::refuseTruncated( sourceName, "the end mark is cut or its CRC does not match" );
                if ( chunkCount != listChunk.size() )
                    return ReplayFileInternal::refuseTruncated( sourceName, "the end mark counts another number of chunks" );
                if ( reader.getRemainingByteCount() != 0 )
                    return ReplayFileInternal::refuseTruncated( sourceName, "there are bytes after the end mark" );
                break;
            }
            const uint32 tick      = reader.readUint32();
            const uint32 dataBytes = reader.readUint32();
            if ( reader.hasFailed() || dataBytes > reader.getRemainingByteCount() )
                return ReplayFileInternal::refuseTruncated( sourceName, "a chunk is cut" );
            const uint8* const pChunkData = reader.readView( dataBytes );
            if ( ReplayFileInternal::readCRC( reader, pData, recordStart ) == false )
                return ReplayFileInternal::refuseTruncated( sourceName, "a chunk is cut or its CRC does not match" );
            if ( first >= static_cast<uint32>( ReplayTrack::Count ) )
                return ReplayFileInternal::refuseTruncated( sourceName, "a chunk names an unknown track" );
            listChunk.push_back( ReplayChunk{ vector<uint8>( pChunkData, pChunkData + dataBytes ), tick, static_cast<ReplayTrack>( first ) } );
        }

        _listChunk = std::move( listChunk );
        _buildID   = buildID;
        return true;
    }
} // namespace sw
