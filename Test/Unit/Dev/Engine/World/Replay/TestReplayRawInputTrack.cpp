// ReplayRawInputTrackTest: 원시 입력 트랙의 녹화 · 상한 · 프레임 번호 재생 · 탐색, `.swreplay` 덩이 왕복과 깨진 덩이 · 재생할 수 없는 이벤트 · 파일 거절(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Dev/Engine/World/Replay/ReplayRawInputTrack.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"
#include "Engine/World/Replay/ReplayFile.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/World/Replay/ReplayFileTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestReplayRawInputTrack )

using namespace sw;

namespace
{
    /** @struct ReplayRawInputTrackTestAccess @brief `ReplayRawInputTrack` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReplayRawInputTrackTestAccess
    {
        static constexpr const utf8* kWriteChunks = "writeChunks";
        static constexpr const utf8* kReadChunks = "readChunks";

        static void writeChunks( const ReplayRawInputTrack& self, ReplayFile& outFile ) { test::ReflectedMethod<void( ReplayFile& )>::call( self, kWriteChunks, outFile ); }
        static bool readChunks( ReplayRawInputTrack& self, const ReplayFile& file, string_view sourceName ) { return test::ReflectedMethod<bool( const ReplayFile&, string_view )>::call( self, kReadChunks, file, sourceName ); }
    };

    vector<RawInputEvent> emit( IVirtualInputSource& source, uint32 frameIndex )
    {
        vector<RawInputEvent> listEvent;
        source.emitFrame( frameIndex, listEvent );
        return listEvent;
    }

    /** @brief 세 프레임(이벤트 둘 · 없음 · 하나)을 녹화한 트랙입니다. */
    ReplayRawInputTrack makeThreeFrameTrack()
    {
        ReplayRawInputTrack track;
        track.startRecording( ReplayRawInputTrack::kMaxFrameCount );
        track.recordFrame( RealSeconds{ 0.016f }, { RawInputEvent::makeKeyDown( Key::Space ), RawInputEvent::makeMouseMove( -7, 12 ) } );
        track.recordFrame( RealSeconds{ 0.033f }, {} );
        track.recordFrame( RealSeconds{ 0.5f }, { RawInputEvent::makeKeyDown( Key::A ) } );
        track.stopRecording();
        return track;
    }

    bool isSameFrames( const ReplayRawInputTrack& left, const ReplayRawInputTrack& right )
    {
        if ( left.getFrameCount() != right.getFrameCount() )
            return false;
        for ( uint32 index = 0; index < left.getFrameCount(); ++index )
        {
            const ReplayRawInputFrame& a = left.getFrames()[index];
            const ReplayRawInputFrame& b = right.getFrames()[index];
            if ( a._deltaTime != b._deltaTime || a._listRawEvent.size() != b._listRawEvent.size() )
                return false;
            if ( a._listRawEvent.empty() == false && Memory::compare( a._listRawEvent.data(), b._listRawEvent.data(), a._listRawEvent.size() * sizeof( RawInputEvent ) ) != 0 )
                return false;
        }
        return true;
    }
} // namespace

/** @brief [ReplayRawInputTrackTest] 녹화 중에만 프레임이 쌓이고, 재생은 프레임 번호로 그 이벤트를 낸다. 길이를 더하고 끝을 안다 */
SW_TEST_CASE( ReplayRawInputTrackTest, RecordsAndEmits )
{
    ReplayRawInputTrack         track;
    const vector<RawInputEvent> listEvent{ RawInputEvent::makeKeyDown( Key::A ) };
    track.recordFrame( RealSeconds{ 0.5f }, listEvent ); // 아직 녹화 전이다
    SW_EXPECT_EQUAL( uint32( 0 ), track.getFrameCount() );

    track.startRecording( ReplayRawInputTrack::kMaxFrameCount );
    SW_EXPECT_TRUE( track.isRecording() );
    track.recordFrame( RealSeconds{ 0.25f }, listEvent );
    track.recordFrame( RealSeconds{ 0.5f }, {} );
    track.stopRecording();
    track.recordFrame( RealSeconds{ 0.5f }, listEvent ); // 멈춘 뒤다

    SW_EXPECT_EQUAL( uint32( 2 ), track.getFrameCount() );
    SW_EXPECT_NEAR( 0.75f, track.getTotalDuration(), 1.0e-5f );
    SW_EXPECT_EQUAL( size_t( 1 ), emit( track, 0 ).size() );
    SW_EXPECT_TRUE( emit( track, 1 ).empty() );
    SW_EXPECT_TRUE( emit( track, 2 ).empty() ); // 끝 뒤다
    SW_EXPECT_FALSE( track.isFinished( 1 ) );
    SW_EXPECT_TRUE( track.isFinished( 2 ) );

    track.startRecording( ReplayRawInputTrack::kMaxFrameCount ); // 있던 프레임을 지운다
    SW_EXPECT_EQUAL( uint32( 0 ), track.getFrameCount() );
}

/** @brief [ReplayRawInputTrackTest] 상한을 준 녹화는 그 프레임 수를 채운 순간 스스로 멈춘다(버그 리포트 세션 기록의 고정 용량). 다시 시작하면 상한도 새로 정한다 */
SW_TEST_CASE( ReplayRawInputTrackTest, FrameLimitStopsRecording )
{
    ReplayRawInputTrack track;
    track.startRecording( 2 );
    track.recordFrame( RealSeconds{ 0.1f }, {} );
    SW_EXPECT_TRUE( track.isRecording() );
    track.recordFrame( RealSeconds{ 0.1f }, {} );
    SW_EXPECT_FALSE( track.isRecording() );
    track.recordFrame( RealSeconds{ 0.1f }, {} ); // 상한 뒤다
    SW_EXPECT_EQUAL( uint32( 2 ), track.getFrameCount() );

    track.startRecording( ReplayRawInputTrack::kMaxFrameCount );
    for ( uint32 frame = 0; frame < 5; ++frame )
    {
        track.recordFrame( RealSeconds{ 0.1f }, {} );
    }
    SW_EXPECT_TRUE( track.isRecording() );
    SW_EXPECT_EQUAL( uint32( 5 ), track.getFrameCount() );
}

/**
 * @brief [ReplayRawInputTrackTest] 상한 0 이나 `kMaxFrameCount` 를 넘는 상한은 녹화를 시작하지 않고 있던 프레임을 지우지 않는다
 * @details 변이: 0 을 "상한 없음" 으로 받던 판으로 되돌리면 첫 시작이 녹화 중이 되어 진다.
 */
SW_TEST_CASE( ReplayRawInputTrackTest, MissingFrameLimitIsRejected )
{
    ReplayRawInputTrack track = makeThreeFrameTrack();
    SW_EXPECT_LOG( "Replay.RawInputFrameLimit" );
    track.startRecording( 0 );
    SW_EXPECT_FALSE( track.isRecording() );
    SW_EXPECT_EQUAL( uint32( 3 ), track.getFrameCount() );
    track.startRecording( ReplayRawInputTrack::kMaxFrameCount + 1 );
    SW_EXPECT_FALSE( track.isRecording() );
}

/** @brief [ReplayRawInputTrackTest] 프레임마다 `RawInput` 덩이 하나(틱 = 프레임 번호)이고, 덩이 왕복이 시간 · 이벤트를 그대로 돌려준다. 다른 트랙 덩이는 건너뛴다 */
SW_TEST_CASE( ReplayRawInputTrackTest, ChunksRoundTrip )
{
    const ReplayRawInputTrack source = makeThreeFrameTrack();
    ReplayFile                file{ 1 };
    file.addChunk( ReplayTrack::FrameDelta, 0, vector<uint8>{ 9 } );
    ReplayRawInputTrackTestAccess::writeChunks( source, file );
    SW_REQUIRE_EQUAL( size_t( 4 ), file.getChunks().size() );
    SW_EXPECT_EQUAL( uint32( 2 ), file.getChunks()[3]._tick );

    vector<uint8> bytes;
    ReplayFileTestAccess::write( file, bytes );
    ReplayFile read;
    SW_REQUIRE_TRUE( read.read( bytes.data(), bytes.size(), 1, "raw-input" ) );
    ReplayRawInputTrack loaded;
    SW_REQUIRE_TRUE( ReplayRawInputTrackTestAccess::readChunks( loaded, read, "raw-input" ) );
    SW_EXPECT_TRUE( isSameFrames( source, loaded ) );
    SW_EXPECT_TRUE( loaded.getFrames()[0]._listRawEvent[0]._payload._keyData._key == Key::Space );
    SW_EXPECT_EQUAL( -7, loaded.getFrames()[0]._listRawEvent[1]._payload._mouseData._x );
}

/** @brief [ReplayRawInputTrackTest] 잘리거나 이벤트 수가 바이트와 다르거나 프레임이 빠진 덩이는 거절하고 있던 녹화를 지킨다(큰 할당을 하지 않는다) */
SW_TEST_CASE( ReplayRawInputTrackTest, BrokenChunksAreRefused )
{
    SW_EXPECT_LOG( "Replay.RawInputChunkBroken" );
    ReplayRawInputTrack kept    = makeThreeFrameTrack();
    const auto          refuses = [&]( uint32 tick, vector<uint8> bytes )
    {
        ReplayFile file{ 1 };
        file.addChunk( ReplayTrack::RawInput, tick, std::move( bytes ) );
        SW_EXPECT_FALSE( ReplayRawInputTrackTestAccess::readChunks( kept, file, "broken" ) );
        SW_EXPECT_EQUAL( uint32( 3 ), kept.getFrameCount() );
    };
    refuses( 0, vector<uint8>{ 0, 0 } );                                     // 프레임 시간 중간에서 끝난다
    refuses( 0, vector<uint8>{ 0, 0, 0x80, 0x3F, 0xFF, 0xFF, 0xFF, 0xFF } ); // 이벤트 40 억 개를 약속한다
    refuses( 0, vector<uint8>{ 0, 0, 0xC0, 0x7F, 0, 0, 0, 0 } );             // 프레임 시간이 NaN 이다
    refuses( 1, vector<uint8>{ 0, 0, 0x80, 0x3F, 0, 0, 0, 0 } );             // 프레임 0 이 빠졌다
    refuses( 0, vector<uint8>{ 0, 0, 0x80, 0x3F, 0, 0, 0, 0, 7 } );          // 끝에 남는 바이트가 있다
    refuses( 0, vector<uint8>{ 0, 0, 0x80, 0xBF, 0, 0, 0, 0 } );             // 프레임 시간이 음수(-1)다
}

/**
 * @brief [ReplayRawInputTrackTest] 바이트 그대로 실린 이벤트 가운데 NUL 없는 글 · 유한하지 않은 축 · 휠 · 원시 이동 값 · 열거 밖 종류는 거절한다. 글은 칸 끝에서 멈춰 읽는다
 * @details 변이: `isPlayableEvent` 검사를 빼면 세 덩이가 읽혀 진다. `getText` 가 칸을 C 문자열로 읽으면 칸 밖을 읽는다(ASan 이 잡는다).
 */
SW_TEST_CASE( ReplayRawInputTrackTest, UnplayableEventsAreRefused )
{
    SW_EXPECT_LOG( "Replay.RawInputChunkBroken" );
    const auto makeChunk = []( const RawInputEvent& event )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendFloat32( bytes, 0.016f );
        ByteOrderCodec::appendUint32( bytes, 1 );
        const uint8* const pEventBytes = reinterpret_cast<const uint8*>( &event );
        bytes.insert( bytes.end(), pEventBytes, pEventBytes + sizeof( RawInputEvent ) );
        return bytes;
    };
    ReplayRawInputTrack kept    = makeThreeFrameTrack();
    const auto          refuses = [&]( const RawInputEvent& event )
    {
        ReplayFile file{ 1 };
        file.addChunk( ReplayTrack::RawInput, 0, makeChunk( event ) );
        SW_EXPECT_FALSE( ReplayRawInputTrackTestAccess::readChunks( kept, file, "unplayable" ) );
        SW_EXPECT_EQUAL( uint32( 3 ), kept.getFrameCount() );
    };

    RawInputEvent textWithoutNull = RawInputEvent::makeTextInput( "a" ); // 칸을 모두 채워 NUL 이 없다
    Memory::set( textWithoutNull._payload._textData._arrUTF8, 'x', sizeof( textWithoutNull._payload._textData._arrUTF8 ) );
    SW_EXPECT_EQUAL( sizeof( textWithoutNull._payload._textData._arrUTF8 ), textWithoutNull.getText().size() );
    refuses( textWithoutNull );
    refuses( RawInputEvent::makeGamepadAxis( 0, std::numeric_limits<float32>::quiet_NaN() ) );
    // 종류 목록의 나머지 실수 칸(휠 · 원시 이동)
    refuses( RawInputEvent::makeMouseWheel( std::numeric_limits<float32>::quiet_NaN() ) );
    refuses( RawInputEvent::makeMouseHorizontalWheel( std::numeric_limits<float32>::infinity() ) );
    refuses( RawInputEvent::makeMouseRawDelta( 1.0f, std::numeric_limits<float32>::quiet_NaN() ) );
    RawInputEvent unknownType = RawInputEvent::makeFocusChange( true );
    unknownType._type         = static_cast<RawInputEventType>( 200 ); // 열거 밖 종류 바이트
    refuses( unknownType );

    ReplayFile file{ 1 };
    file.addChunk( ReplayTrack::RawInput, 0, makeChunk( RawInputEvent::makeTextInput( "abc" ) ) );
    SW_REQUIRE_TRUE( ReplayRawInputTrackTestAccess::readChunks( kept, file, "playable" ) );
    SW_EXPECT_TRUE( kept.getFrames()[0]._listRawEvent[0].getText() == "abc" );
}

#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) // 웹은 빌드 id 가 없어 저장을 거절한다(`ModuleRegistrationHostSubsystem::findThisBuildID`)
/** @brief [ReplayRawInputTrackTest] 저장 → 읽기 → 저장이 같은 바이트다 - Input Map Editor 의 녹화 Save · Load 왕복(편집기 저장 왕복 시나리오의 녹화 몫) */
SW_TEST_CASE( ReplayRawInputTrackTest, SaveLoadSaveKeepsBytes )
{
    const AbsolutePath        firstPath  = test::TestRunner::makeScratchPath( "first.swreplay" );
    const AbsolutePath        secondPath = test::TestRunner::makeScratchPath( "second.swreplay" );
    const ReplayRawInputTrack track      = makeThreeFrameTrack();
    SW_REQUIRE_TRUE( track.saveToFile( firstPath ) );

    ReplayRawInputTrack loaded;
    SW_REQUIRE_TRUE( loaded.loadFromFile( firstPath ) );
    SW_EXPECT_TRUE( isSameFrames( track, loaded ) );
    SW_REQUIRE_TRUE( loaded.saveToFile( secondPath ) );

    vector<uint8> firstBytes;
    vector<uint8> secondBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( firstPath, firstBytes ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readFile( secondPath, secondBytes ).has_value() );
    SW_EXPECT_TRUE( firstBytes == secondBytes );
}

/** @brief [ReplayRawInputTrackTest] 다른 빌드가 기록한 파일도 경고와 함께 읽고, 없는 파일 · 다른 형식은 거절하고 있던 녹화를 지킨다 */
SW_TEST_CASE( ReplayRawInputTrackTest, FileFromOtherBuildPlaysAndBrokenFileIsRefused )
{
    SW_EXPECT_LOG( "Replay.RawInputOtherBuild" );
    SW_EXPECT_LOG( "Replay.FileMissing" ); // 읽기가 `ReplayFile::readFile` 의 크기 검사 경계를 지난다(통째로 읽지 않는다)
    SW_EXPECT_LOG( "Format.HeadRefused" );
    const AbsolutePath        path      = test::TestRunner::makeScratchPath( "otherbuild.swreplay" );
    const ReplayRawInputTrack source    = makeThreeFrameTrack();
    const optional<uint64>    thisBuild = ModuleRegistrationHostSubsystem::findThisBuildID();
    SW_REQUIRE_TRUE( thisBuild.has_value() );
    ReplayFile file{ *thisBuild + 1 };
    ReplayRawInputTrackTestAccess::writeChunks( source, file );
    vector<uint8> bytes;
    ReplayFileTestAccess::write( file, bytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() );

    ReplayRawInputTrack loaded;
    SW_REQUIRE_TRUE( loaded.loadFromFile( path ) );
    SW_EXPECT_TRUE( isSameFrames( source, loaded ) );

    SW_EXPECT_FALSE( loaded.loadFromFile( test::TestRunner::makeScratchPath( "nothing.swreplay" ) ) );
    bytes[0] = 'X';
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() );
    SW_EXPECT_FALSE( loaded.loadFromFile( path ) );
    SW_EXPECT_EQUAL( uint32( 3 ), loaded.getFrameCount() );
}
#elif defined( SW_PLATFORM_WEB )
/** @brief [ReplayRawInputTrackTest] 웹은 빌드 id 가 없어 저장을 거절한다 — 다른 빌드를 같다고 볼 폴백 값을 두지 않는다 */
SW_TEST_CASE( ReplayRawInputTrackTest, WebRefusesToSave )
{
    SW_EXPECT_LOG( "Replay.NoBuildID" );
    SW_EXPECT_FALSE( makeThreeFrameTrack().saveToFile( test::TestRunner::makeScratchPath( "web.swreplay" ) ) );
}
#else
    #error "Unsupported platform"
#endif

/** @brief [ReplayRawInputTrackTest] 탐색은 붙어 있는 원천을 떼지 않고 그 프레임 번호도 흘리지 않으며, 만든 장치 상태를 남긴다 */
SW_TEST_CASE( ReplayRawInputTrackTest, SeekKeepsOtherSource )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    ReplayRawInputTrack track;
    track.startRecording( ReplayRawInputTrack::kMaxFrameCount );
    track.recordFrame( RealSeconds{ 0.016f }, { RawInputEvent::makeKeyDown( Key::A ) } );
    track.recordFrame( RealSeconds{ 0.016f }, {} );
    track.stopRecording();
    VirtualInputScript script;
    const Subscription attachment = input.attachVirtualInput( script );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();

    track.seekTo( input, 2 );
    SW_EXPECT_TRUE( input.findTopVirtualInput() == &script );
    SW_EXPECT_EQUAL( 1u, input.getVirtualFrameIndex( script ) );
    SW_EXPECT_TRUE( input.getKeyboard()->isKeyDown( Key::A ) );
    SW_EXPECT_EQUAL( 2u, track.getStartFrameIndex() );
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
