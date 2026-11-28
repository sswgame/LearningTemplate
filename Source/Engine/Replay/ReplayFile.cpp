#include "pch.h"

#include "Engine/Replay/ReplayFile.h"

#include "Core/Hash/HashUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Module/ModuleBuildID.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Module/ModuleRegistrationHostSubsystem.h"

#include <algorithm>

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
                ByteOrderCodec::appendUint32( inoutBytes, HashUtil::computeCRC32( inoutBytes.data() + recordStart, inoutBytes.size() - recordStart ) );
            }
            /** @brief CRC 칸을 읽어 @p recordStart 부터 그 칸 앞까지의 CRC 와 견줍니다. */
            static bool readCRC( ByteReader& reader, const uint8* pData, size_t recordStart )
            {
                const size_t recordEnd = reader.getOffset();
                const uint32 crc       = reader.readUint32();
                return reader.hasOverflowed() == false && crc == HashUtil::computeCRC32( pData + recordStart, recordEnd - recordStart );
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
        SW_CHECK_INDEX( static_cast<size_t>( track ), static_cast<size_t>( ReplayTrack::Count ) );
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

    optional<uint64> ReplayFile::findThisBuildID()
    {
        vector<ReplayModuleImage> listModuleImage;
        if ( ModuleRegistrationHostSubsystem* const pHost = engine::findSubsystem<ModuleRegistrationHostSubsystem>(); pHost != nullptr )
        {
            // 등록자는 그 모듈 이미지의 정적 저장소에 있다. 타입 · 열거형이 없는 모듈은 붙인 등록 줄로 센다.
            for ( const auto& entry : pHost->getHeadCache() )
            {
                const ModuleRegistrationHostSubsystem::HeadRecord& record   = entry.second;
                const void* const                                  pAddress = record._pTypeHead != nullptr ? static_cast<const void*>( record._pTypeHead ) : static_cast<const void*>( record._pEnumHead );
                if ( pAddress != nullptr )
                    listModuleImage.push_back( ReplayModuleImage{ entry.first, pAddress } );
            }
            for ( const auto& entry : pHost->getAttachedObjects() )
            {
                const string& moduleName = entry.first;
                const bool    bCounted   = std::any_of( listModuleImage.begin(), listModuleImage.end(), [&]( const ReplayModuleImage& image )
                     { return image._moduleName == moduleName; } );
                if ( bCounted == false && entry.second.empty() == false )
                    listModuleImage.push_back( ReplayModuleImage{ moduleName, static_cast<const void*>( entry.second.front() ) } );
            }
        }
        return foldBuildID( std::move( listModuleImage ) );
    }

    optional<uint64> ReplayFile::foldBuildID( vector<ReplayModuleImage> listModuleImage )
    {
        const ModuleBuildID executableID = ModuleBuildID::find( nullptr );
        if ( executableID.isValid() == false )
            return nullopt;
        // 엔진이 실행 파일에 정적으로 들어간 구성이면 둘이 같은 id 다. 같은 값을 두 번 섞어도 실행마다 같은 결과라 상관없다.
        const ModuleBuildID engineID = ModuleBuildID::find( reinterpret_cast<const void*>( &ReplayFile::findThisBuildID ) );
        uint64              hash     = HashUtil::computeStringHash64( executableID._id, false );
        hash                         = HashUtil::computeStringHash64( engineID._id, false, hash );
        // 모듈 표는 해시 맵이라 차례가 실행마다 다를 수 있다. 이름으로 정렬해 접는다.
        std::sort( listModuleImage.begin(), listModuleImage.end(), []( const ReplayModuleImage& lhs, const ReplayModuleImage& rhs )
        { return lhs._moduleName < rhs._moduleName; } );
        for ( const ReplayModuleImage& image : listModuleImage )
        {
            const ModuleBuildID moduleID = ModuleBuildID::find( image._pAddressInside );
            if ( moduleID.isValid() == false )
                return nullopt;
            hash = HashUtil::computeStringHash64( moduleID._id, false, hash );
        }
        return hash;
    }

    bool ReplayFile::read( const uint8* pData, size_t byteCount, uint64 expectedBuildID, string_view sourceName )
    {
        return readChecked( pData, byteCount, &expectedBuildID, sourceName );
    }

    bool ReplayFile::readFromAnyBuild( const uint8* pData, size_t byteCount, string_view sourceName )
    {
        return readChecked( pData, byteCount, nullptr, sourceName );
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
            if ( reader.hasOverflowed() )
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
            if ( reader.hasOverflowed() || dataBytes > reader.getRemainingByteCount() )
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
