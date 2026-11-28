// ReplayFileTest: `.swreplay` 형식은 모든 트랙 덩이를 그대로 왕복하고, 어느 바이트에서 잘리거나 어느 바이트가 바뀌어도, 다른 표 · 판 · 빌드면 거절하며 읽던 파일을 그대로 둔다.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Module/ModuleBuildID.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Replay/ReplayFile.h"

using namespace sw;

namespace
{
    constexpr uint64 kBuildID = 0x1234'5678'9ABC'DEF0ull;

    /** @brief 트랙마다 덩이 하나(길이가 서로 다르고 첫 트랙은 빈 덩이)를 든 파일입니다. */
    ReplayFile makeEveryTrackFile()
    {
        ReplayFile file{ kBuildID };
        for ( uint32 trackIndex = 0; trackIndex < static_cast<uint32>( ReplayTrack::Count ); ++trackIndex )
        {
            vector<uint8> bytes;
            for ( uint32 index = 0; index < trackIndex * 3; ++index )
            {
                bytes.push_back( static_cast<uint8>( trackIndex * 31 + index ) );
            }
            file.addChunk( static_cast<ReplayTrack>( trackIndex ), trackIndex * 10, std::move( bytes ) );
        }
        return file;
    }

    /** @brief 읽기가 진 뒤에도 그대로여야 하는 파일입니다(덩이 하나). */
    ReplayFile makeSentinelFile()
    {
        ReplayFile file{ 7 };
        file.addChunk( ReplayTrack::StateHash, 99, vector<uint8>{ 1, 2, 3 } );
        return file;
    }

    bool isSentinel( const ReplayFile& file )
    {
        return file.getBuildID() == 7 && file.getChunks().size() == 1 && file.getChunks()[0]._tick == 99;
    }
} // namespace

/** @brief [ReplayFileTest] 모든 트랙의 덩이가 순서 · 틱 · 바이트 그대로 돌아오고, 덩이 없는 파일도 왕복한다 */
SW_TEST_CASE( ReplayFileTest, EveryTrackRoundTrips )
{
    const ReplayFile source = makeEveryTrackFile();
    vector<uint8>    bytes;
    source.write( bytes );
    SW_REQUIRE_TRUE( bytes.size() > ReplayFile::kHeadBytes );
    SW_EXPECT_TRUE( bytes[0] == 'S' && bytes[1] == 'W' && bytes[2] == 'R' && bytes[3] == 'P' ); // 파일 앞 네 바이트가 표 글자 그대로다

    ReplayFile read;
    SW_REQUIRE_TRUE( read.read( bytes.data(), bytes.size(), kBuildID, "every-track" ) );
    SW_EXPECT_EQUAL( kBuildID, read.getBuildID() );
    SW_REQUIRE_EQUAL( static_cast<size_t>( ReplayTrack::Count ), read.getChunks().size() );
    SW_EXPECT_TRUE( read.getChunks() == source.getChunks() );

    const ReplayFile empty{ kBuildID };
    vector<uint8>    emptyBytes;
    empty.write( emptyBytes );
    ReplayFile emptyRead = makeSentinelFile();
    SW_REQUIRE_TRUE( emptyRead.read( emptyBytes.data(), emptyBytes.size(), kBuildID, "empty" ) );
    SW_EXPECT_TRUE( emptyRead.getChunks().empty() );
}

/** @brief [ReplayFileTest] 어느 바이트에서 잘린 파일도, 끝 뒤에 바이트가 붙은 파일도 `Replay.Truncated` 로 거절하고 읽던 파일은 그대로다 */
SW_TEST_CASE( ReplayFileTest, EveryCutIsRefused )
{
    vector<uint8> bytes;
    makeEveryTrackFile().write( bytes );
    SW_EXPECT_LOG( "Replay.Truncated" );
    for ( size_t cut = 0; cut < bytes.size(); ++cut )
    {
        ReplayFile file = makeSentinelFile();
        SW_EXPECT_FALSE( file.read( bytes.data(), cut, kBuildID, "cut" ) );
        SW_EXPECT_TRUE( isSentinel( file ) );
    }
    vector<uint8> trailing = bytes;
    trailing.push_back( 0 );
    ReplayFile file = makeSentinelFile();
    SW_EXPECT_FALSE( file.read( trailing.data(), trailing.size(), kBuildID, "trailing" ) );
    SW_EXPECT_TRUE( isSentinel( file ) );
    SW_EXPECT_FALSE( file.read( nullptr, 0, kBuildID, "null" ) );
}

/** @brief [ReplayFileTest] 어느 바이트가 바뀌어도 거절한다 — 표 · 판 칸은 `Format.HeadRefused`, 나머지(빌드 id 칸 포함)는 CRC 가 잡아 `Replay.Truncated` 다 */
SW_TEST_CASE( ReplayFileTest, EveryFlippedByteIsRefused )
{
    vector<uint8> bytes;
    makeEveryTrackFile().write( bytes );
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_LOG( "Replay.Truncated" );
    for ( size_t position = 0; position < bytes.size(); ++position )
    {
        vector<uint8> flipped = bytes;
        flipped[position]     = static_cast<uint8>( flipped[position] ^ 0x01u );
        ReplayFile file       = makeSentinelFile();
        SW_EXPECT_FALSE( file.read( flipped.data(), flipped.size(), kBuildID, "flipped" ) );
        SW_EXPECT_TRUE( isSentinel( file ) );
    }
}

/** @brief [ReplayFileTest] 다른 형식 표 · 다른 판은 `Format.HeadRefused`, 다른 빌드가 기록한 파일은 `Replay.BuildMismatch` 로 거절한다 */
SW_TEST_CASE( ReplayFileTest, OtherFormatVersionOrBuildIsRefused )
{
    vector<uint8> bytes;
    makeEveryTrackFile().write( bytes );

    vector<uint8> foreign = bytes;
    foreign[0]            = static_cast<uint8>( 'X' );
    SW_EXPECT_LOG( "Format.HeadRefused" );
    ReplayFile file = makeSentinelFile();
    SW_EXPECT_FALSE( file.read( foreign.data(), foreign.size(), kBuildID, "foreign" ) );

    vector<uint8> newer = bytes;
    newer[4]            = static_cast<uint8>( newer[4] + 1u ); // 판 칸의 낮은 바이트
    SW_EXPECT_FALSE( file.read( newer.data(), newer.size(), kBuildID, "newer" ) );

    SW_EXPECT_LOG( "Replay.BuildMismatch" );
    SW_EXPECT_FALSE( file.read( bytes.data(), bytes.size(), kBuildID + 1, "other-build" ) );
    SW_EXPECT_TRUE( isSentinel( file ) );
}

#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) // 웹은 빌드 id 가 없다
/** @brief [ReplayFileTest] 빌드 id 는 모듈 이미지를 받은 차례와 상관없이 이름 순으로 접고, 이미지를 더하면 바뀌며, 빌드 id 없는 주소가 하나라도 있으면 비어 있다 */
SW_TEST_CASE( ReplayFileTest, BuildIDFoldsModuleImagesInNameOrder )
{
    const void* const      pTestImage   = reinterpret_cast<const void*>( &makeEveryTrackFile );
    const void* const      pEngineImage = reinterpret_cast<const void*>( &ReplayFile::findThisBuildID );
    const optional<uint64> hostOnly     = ReplayFile::foldBuildID( {} );
    const optional<uint64> sorted       = ReplayFile::foldBuildID( {
        ReplayModuleImage{"A", pEngineImage},
        ReplayModuleImage{"B",   pTestImage}
    } );
    const optional<uint64> reversed     = ReplayFile::foldBuildID( {
        ReplayModuleImage{"B",   pTestImage},
        ReplayModuleImage{"A", pEngineImage}
    } );
    const optional<uint64> swapped      = ReplayFile::foldBuildID( {
        ReplayModuleImage{"B", pEngineImage},
        ReplayModuleImage{"A",   pTestImage}
    } );
    SW_REQUIRE_TRUE( hostOnly.has_value() && sorted.has_value() && reversed.has_value() );
    SW_EXPECT_EQUAL( *sorted, *reversed );
    SW_EXPECT_TRUE( *sorted != *hostOnly );
    SW_EXPECT_TRUE( ReplayFile::findThisBuildID().has_value() );

    // 같은 이미지 둘이면 이름을 바꿔도 접는 값은 같다(이름은 차례만 정한다). 다른 이미지면 차례가 바뀌어 값이 바뀐다.
    if ( ModuleBuildID::find( pTestImage )._id != ModuleBuildID::find( pEngineImage )._id )
    {
        SW_EXPECT_TRUE( swapped.has_value() && *swapped != *sorted );
    }

    const vector<uint8> heapBytes( 16, 0 ); // 힙 주소는 어느 모듈 이미지에도 없다
    SW_EXPECT_FALSE( ReplayFile::foldBuildID( {
                                                  ReplayModuleImage{ "Heap", heapBytes.data() }
    } )
                         .has_value() );
}
#endif
