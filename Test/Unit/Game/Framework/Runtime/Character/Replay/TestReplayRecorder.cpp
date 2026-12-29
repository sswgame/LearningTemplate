// ReplayRecorder — 의도 덩이(폰 이름은 처음 보인 틱에 한 번) · 스칼라 트랙 덩이를 쓰고, ControlIntentHistory::readChunks 가 같은 기록으로 읽는지.
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Replay/ReplayFile.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindSession.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayRecorder.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Replay/ReplayFileTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestReplayRecorder )

using namespace sw;

namespace
{
    /** @struct ReplayRecorderTestAccess @brief `ReplayRecorder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReplayRecorderTestAccess
    {
        static constexpr const utf8* kRecordRestore = "recordRestore";

        static void recordRestore( ReplayRecorder& self, uint32 keyTick ) { test::ReflectedMethod<void( uint32 )>::call( self, kRecordRestore, keyTick ); }
    };

    constexpr uint64 kBuildID = 0x5157'0001'0002'0003ull;

    /** @brief 틱을 손으로 정하는 세계입니다(`setTick`, 처음은 0). 키는 바이트 하나다(덩이 쓰기만 본다). */
    class StillWorld final : public IIntentRewindTarget
    {
    public:
        void   setTick( uint32 tick ) { _tick = tick; }
        uint32 getTick() const override { return _tick; }
        bool   loadRecording( const ReplayFile& ) override { return true; }
        bool   captureKey( vector<uint8>& outBytes ) override
        {
            outBytes.assign( 1, uint8{ 0x4b } );
            return true;
        }
        bool   restoreKey( uint32, const vector<uint8>& ) override { return true; }
        void   stepTick() override {}
        uint64 stepReplayTick( float32 ) override { return 0; }

    private:
        uint32 _tick{ 0 };
    };

    struct ReplayRecorderTestUtil
    {
        static ControlIntent makeMove( float32 forward )
        {
            ControlIntent intent;
            intent._move = float2{ 0.25f, forward };
            intent.setButton( 3, true );
            return intent;
        }

        /** @brief @p source 를 바이트로 쓰고 다시 읽어 의도 기록을 만듭니다. */
        static expected<void> reload( const ReplayFile& source, ControlIntentHistory& outHistory )
        {
            vector<uint8> bytes;
            ReplayFileTestAccess::write( source, bytes );
            ReplayFile file;
            if ( file.read( bytes.data(), bytes.size(), kBuildID, "test" ) == false )
                return sw::unexpected( Error{ ErrorType::InvalidArgument, "the recorded bytes are not a replay file" } );
            return outHistory.readChunks( file, "test" );
        }
    };
} // namespace

/** @brief [ReplayRecorderTest] 폰 둘이 다른 틱에 나타나면 이름은 각자 처음 보인 틱의 덩이에 한 번 실리고, 다시 읽은 기록의 트랙 · 시작 틱 · 의도가 같다 */
SW_TEST_CASE( ReplayRecorderTest, IntentsRoundTripAndNamesAreWrittenOnce )
{
    using Util = ReplayRecorderTestUtil;
    GameObjectManager                     manager;
    const TComponentHandle<PawnComponent> hero( manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>() );
    const TComponentHandle<PawnComponent> second( manager.createGameObject( hashed_string( "Second" ) )->addComponent<PawnComponent>() );
    ControlIntentHistory                  history;
    history.record( 7, hero, hashed_string( "Hero" ), Util::makeMove( 0.5f ) );
    history.record( 8, hero, hashed_string( "Hero" ), Util::makeMove( 1.0f ) );
    history.record( 8, second, hashed_string( "Second" ), Util::makeMove( -1.0f ) );
    history.record( 9, second, hashed_string( "Second" ), Util::makeMove( 0.0f ) );

    ReplayFile file{ kBuildID };
    SW_REQUIRE_TRUE( ReplayRecorder::appendIntentHistory( history, file ) );
    const vector<ReplayChunk>& listChunk = file.getChunks();
    SW_REQUIRE_EQUAL( size_t{ 3 }, listChunk.size() );
    const uint64 arrExpectedNewNameCount[] = { 1, 1, 0 };
    for ( size_t chunkIndex = 0; chunkIndex < listChunk.size(); ++chunkIndex )
    {
        SW_EXPECT_TRUE( listChunk[chunkIndex]._track == ReplayTrack::Intent );
        SW_EXPECT_EQUAL( static_cast<uint32>( 7 + chunkIndex ), listChunk[chunkIndex]._tick );
        BitReader reader( listChunk[chunkIndex]._bytes.data(), static_cast<int32>( listChunk[chunkIndex]._bytes.size() ) );
        SW_EXPECT_EQUAL( arrExpectedNewNameCount[chunkIndex], reader.readVarUint() );
    }

    ControlIntentHistory loaded;
    SW_REQUIRE_TRUE( Util::reload( file, loaded ).has_value() );
    SW_REQUIRE_EQUAL( 2, loaded.getTrackCount() );
    SW_EXPECT_TRUE( loaded.getTrack( 0 )._pawnName == hashed_string( "Hero" ) );
    SW_EXPECT_TRUE( loaded.getTrack( 1 )._pawnName == hashed_string( "Second" ) );
    SW_EXPECT_EQUAL( uint32{ 7 }, loaded.getTrack( 0 )._firstTick );
    SW_EXPECT_EQUAL( uint32{ 8 }, loaded.getTrack( 1 )._firstTick );
    ControlIntent expected = Util::makeMove( 1.0f );
    expected.quantize();
    const ControlIntent* pRead = loaded.findIntent( 0, 8 );
    SW_REQUIRE_TRUE( pRead != nullptr );
    SW_EXPECT_TRUE( *pRead == expected );
    SW_EXPECT_TRUE( loaded.findIntent( 1, 7 ) == nullptr );
}

/** @brief [ReplayRecorderTest] 폰이 한 틱을 건너뛰면 읽은 트랙은 그 틱부터 다시 시작한다(`record` 와 같은 규칙) */
SW_TEST_CASE( ReplayRecorderTest, GapInChunksRestartsTheTrack )
{
    using Util = ReplayRecorderTestUtil;
    GameObjectManager                     manager;
    const TComponentHandle<PawnComponent> hero( manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>() );
    ControlIntentHistory                  history;
    StillWorld                            world;
    expected<ReplayRecorder>              started = ReplayRecorder::start( kBuildID, world, 60 );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    history.record( 1, hero, hashed_string( "Hero" ), Util::makeMove( 0.5f ) );
    world.setTick( 1 );
    SW_REQUIRE_TRUE( recorder.recordIntents( history ) );
    history.record( 5, hero, hashed_string( "Hero" ), Util::makeMove( 1.0f ) );
    world.setTick( 5 );
    SW_REQUIRE_TRUE( recorder.recordIntents( history ) );

    ControlIntentHistory loaded;
    SW_REQUIRE_TRUE( Util::reload( recorder.getFile(), loaded ).has_value() );
    SW_REQUIRE_EQUAL( 1, loaded.getTrackCount() );
    SW_EXPECT_EQUAL( uint32{ 5 }, loaded.getTrack( 0 )._firstTick );
    vector<ControlIntent> listIntent;
    SW_REQUIRE_TRUE( loaded.copyTrack( 0, listIntent ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listIntent.size() );
}

/**
 * @brief [ReplayRecorderTest] uint32 끝 틱의 기록을 써도 쓰기가 끝나고(32 비트 `<=` 반복이 0 으로 감기지 않는다), 끝 틱(고리의 빈 칸 표시)에 선 의도 덩이는 읽기가 거절한다.
 * @details 고치기 전에는 `appendIntentHistory` 가 끝 틱 다음 0 으로 감겨 끝나지 않았고, 끝 틱 덩이는 고리에 담기지 않은 채 읽혔다.
 */
SW_TEST_CASE( ReplayRecorderTest, LastTickDoesNotWrapAndIsRefusedInFiles )
{
    using Util            = ReplayRecorderTestUtil;
    constexpr uint32 kEnd = constant::invalid_index::kUint32;
    GameObjectManager                     manager;
    const TComponentHandle<PawnComponent> hero( manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>() );
    ControlIntentHistory                  history;
    history.record( kEnd - 1u, hero, hashed_string( "Hero" ), Util::makeMove( 0.5f ) );
    history.record( kEnd, hero, hashed_string( "Hero" ), Util::makeMove( 1.0f ) );

    ReplayFile file{ kBuildID };
    SW_REQUIRE_TRUE( ReplayRecorder::appendIntentHistory( history, file ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, file.getChunks().size() ); // 끝 틱의 의도는 고리에 담기지 않아 덩이가 없다
    SW_EXPECT_EQUAL( kEnd - 1u, file.getChunks().front()._tick );
    ControlIntentHistory loaded;
    SW_REQUIRE_TRUE( Util::reload( file, loaded ).has_value() );
    vector<ControlIntent> listIntent;
    SW_REQUIRE_TRUE( loaded.copyTrack( 0, listIntent ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listIntent.size() );

    ReplayFile atEnd{ kBuildID };
    atEnd.addChunk( ReplayTrack::Intent, kEnd, vector<uint8>( file.getChunks().front()._bytes ) );
    ControlIntentHistory refused;
    SW_EXPECT_FALSE( Util::reload( atEnd, refused ).has_value() );
}

/**
 * @brief [ReplayRecorderTest] 의도 기록이 새로 서 트랙 차례가 바뀌어도(킬캠 복귀의 키 복원이 조종 시스템을 새로 세운다) 같은 이름의 폰은 파일의 같은 트랙으로 이어지고,
 *        같은 틱에 같은 이름의 폰이 둘이면 따로 실린다.
 */
SW_TEST_CASE( ReplayRecorderTest, IntentTracksFollowPawnNamesAcrossNewHistories )
{
    using Util = ReplayRecorderTestUtil;
    GameObjectManager                     manager;
    const TComponentHandle<PawnComponent> hero( manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>() );
    const TComponentHandle<PawnComponent> second( manager.createGameObject( hashed_string( "Second" ) )->addComponent<PawnComponent>() );
    const TComponentHandle<PawnComponent> twin( manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>() );
    StillWorld                            world;
    expected<ReplayRecorder>              started = ReplayRecorder::start( kBuildID, world, 60 );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;

    ControlIntentHistory before;
    before.record( 1, hero, hashed_string( "Hero" ), Util::makeMove( 0.5f ) );
    before.record( 1, second, hashed_string( "Second" ), Util::makeMove( -0.5f ) );
    world.setTick( 1 );
    SW_REQUIRE_TRUE( recorder.recordIntents( before ) );
    ControlIntentHistory after; // 차례가 바뀐 새 기록
    after.record( 2, second, hashed_string( "Second" ), Util::makeMove( -1.0f ) );
    after.record( 2, hero, hashed_string( "Hero" ), Util::makeMove( 1.0f ) );
    after.record( 2, twin, hashed_string( "Hero" ), Util::makeMove( 0.0f ) );
    world.setTick( 2 );
    SW_REQUIRE_TRUE( recorder.recordIntents( after ) );

    ControlIntentHistory loaded;
    SW_REQUIRE_TRUE( Util::reload( recorder.getFile(), loaded ).has_value() );
    SW_REQUIRE_EQUAL( 3, loaded.getTrackCount() );
    SW_EXPECT_TRUE( loaded.getTrack( 0 )._pawnName == hashed_string( "Hero" ) );
    SW_EXPECT_TRUE( loaded.getTrack( 1 )._pawnName == hashed_string( "Second" ) );
    SW_EXPECT_TRUE( loaded.getTrack( 2 )._pawnName == hashed_string( "Hero" ) );
    const float32         arrExpectedHero[]   = { 0.5f, 1.0f };
    const float32         arrExpectedSecond[] = { -0.5f, -1.0f };
    vector<ControlIntent> listIntent;
    for ( int32 trackIndex = 0; trackIndex < 2; ++trackIndex )
    {
        SW_REQUIRE_TRUE( loaded.copyTrack( trackIndex, listIntent ) );
        SW_REQUIRE_EQUAL( size_t{ 2 }, listIntent.size() );
        const float32* const pExpected = trackIndex == 0 ? arrExpectedHero : arrExpectedSecond;
        SW_EXPECT_EQUAL( uint32{ 1 }, loaded.getTrack( trackIndex )._firstTick );
        for ( size_t index = 0; index < 2; ++index )
        {
            ControlIntent expected = Util::makeMove( pExpected[index] );
            expected.quantize(); // 파일에는 양자화한 의도가 실린다(±0.5 는 ±64/127 칸)
            SW_EXPECT_EQUAL( expected._move._y, listIntent[index]._move._y );
        }
    }
    SW_EXPECT_EQUAL( uint32{ 2 }, loaded.getTrack( 2 )._firstTick );
}

/** @brief [ReplayRecorderTest] 시작이 세계의 지금 틱에서 첫 키를 찍고, 스칼라 트랙은 세계의 지금 틱에 표의 바이트(리틀 엔디언)로 실린다 */
SW_TEST_CASE( ReplayRecorderTest, StartKeyAndScalarTracksHoldTheirValues )
{
    StillWorld               world;
    expected<ReplayRecorder> started = ReplayRecorder::start( kBuildID, world, 60 );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    world.setTick( 1 );
    recorder.recordFrameDelta( GameSeconds{ 0.0166667f } );
    recorder.recordSeed( 0xABCD'EF01'2345'6789ull );
    world.setTick( 2 );
    recorder.recordArrival( 77 );
    world.setTick( 3 );
    ReplayRecorderTestAccess::recordRestore( recorder, 1 );
    recorder.recordStateHash( 0x1122'3344'5566'7788ull );

    const vector<ReplayChunk>& listChunk = recorder.getFile().getChunks();
    SW_REQUIRE_EQUAL( size_t{ 6 }, listChunk.size() );
    const uint32 arrExpectedTick[] = { 0, 1, 1, 2, 3, 3 };
    for ( size_t chunkIndex = 0; chunkIndex < listChunk.size(); ++chunkIndex )
    {
        SW_EXPECT_EQUAL( arrExpectedTick[chunkIndex], listChunk[chunkIndex]._tick );
    }
    SW_EXPECT_TRUE( listChunk[0]._track == ReplayTrack::KeySnapshot );
    SW_EXPECT_TRUE( listChunk[0]._bytes == ( vector<uint8>{ 0x4b } ) );
    ByteReader frameDelta{ listChunk[1]._bytes.data(), listChunk[1]._bytes.size() };
    SW_EXPECT_EQUAL( 0.0166667f, frameDelta.readFloat32() );
    ByteReader seed{ listChunk[2]._bytes.data(), listChunk[2]._bytes.size() };
    SW_EXPECT_EQUAL( 0xABCD'EF01'2345'6789ull, seed.readUint64() );
    ByteReader arrival{ listChunk[3]._bytes.data(), listChunk[3]._bytes.size() };
    SW_EXPECT_EQUAL( uint64{ 77 }, arrival.readUint64() );
    ByteReader restore{ listChunk[4]._bytes.data(), listChunk[4]._bytes.size() };
    SW_EXPECT_EQUAL( uint32{ 1 }, restore.readUint32() );
    ByteReader stateHash{ listChunk[5]._bytes.data(), listChunk[5]._bytes.size() };
    SW_EXPECT_EQUAL( 0x1122'3344'5566'7788ull, stateHash.readUint64() );
    SW_EXPECT_TRUE( listChunk[5]._track == ReplayTrack::StateHash );

    // 의도 트랙이 없는 파일을 읽으면 빈 기록이다.
    ControlIntentHistory loaded;
    SW_REQUIRE_TRUE( ReplayRecorderTestUtil::reload( recorder.getFile(), loaded ).has_value() );
    SW_EXPECT_EQUAL( 0, loaded.getTrackCount() );
}

/** @brief [ReplayRecorderTest] 깨진 의도 덩이(모르는 폰 번호 · 큰 의도 수 · 잘림)는 이유와 함께 거절하고 기록은 부르기 전 그대로다 */
SW_TEST_CASE( ReplayRecorderTest, BrokenIntentChunksAreRefusedWithAReason )
{
    const auto makeFile = []( const BitWriter& writer )
    {
        ReplayFile file{ kBuildID };
        file.addChunk( ReplayTrack::Intent, 0, vector<uint8>( writer.getBytes().data(), writer.getBytes().data() + writer.getByteCount() ) );
        return file;
    };
    ControlIntentHistory history;

    BitWriter unknownPawn;
    unknownPawn.writeVarUint( 0u );
    unknownPawn.writeVarUint( 1u );
    unknownPawn.writeVarUint( 3u );
    const expected<void> unknownRead = history.readChunks( makeFile( unknownPawn ), "test" );
    SW_REQUIRE_FALSE( unknownRead.has_value() );
    SW_EXPECT_TRUE( unknownRead.error().message().find( "unknown pawn" ) != string_view::npos );

    BitWriter hugeCount;
    hugeCount.writeVarUint( 1u );
    const uint8 arrName[] = { 'H' };
    hugeCount.writeBlob( arrName, 1 );
    hugeCount.writeVarUint( static_cast<uint64>( ControlIntentTrackType::Pawn ) );
    hugeCount.writeVarUint( uint64{ 1 } << 40 );
    const expected<void> hugeRead = history.readChunks( makeFile( hugeCount ), "test" );
    SW_REQUIRE_FALSE( hugeRead.has_value() );
    SW_EXPECT_TRUE( hugeRead.error().message().find( "intent count" ) != string_view::npos );

    BitWriter cut;
    cut.writeVarUint( 1u );
    cut.writeBlob( arrName, 1 );
    cut.writeVarUint( static_cast<uint64>( ControlIntentTrackType::Pawn ) );
    cut.writeVarUint( 1u );
    cut.writeVarUint( 0u ); // 폰 번호 뒤 의도 바이트가 없다
    const expected<void> cutRead = history.readChunks( makeFile( cut ), "test" );
    SW_REQUIRE_FALSE( cutRead.has_value() );

    BitWriter unknownType;
    unknownType.writeVarUint( 1u );
    unknownType.writeBlob( arrName, 1 );
    unknownType.writeVarUint( static_cast<uint64>( ControlIntentTrackType::Count ) );
    unknownType.writeVarUint( 0u );
    const expected<void> typeRead = history.readChunks( makeFile( unknownType ), "test" );
    SW_REQUIRE_FALSE( typeRead.has_value() );
    SW_EXPECT_TRUE( typeRead.error().message().find( "track type" ) != string_view::npos );
    SW_EXPECT_EQUAL( 0, history.getTrackCount() );
}

/**
 * @brief [ReplayRecorderTest] 트랙 종류는 이름과 따로 실린다. 폰 이름이 명령 트랙 이름(`Commands`)이거나 디렉터 입력 꼴(`GameModeInput.…`)이어도 폰 트랙으로 남고,
 *        같은 이름의 명령 트랙과 섞이지 않는다.
 * @details 음성 대조: 종류 없이 이름 모양으로 가르면 두 폰이 재생에서 빠지고, 파일 트랙을 이름만으로 맞추면 폰과 명령 트랙이 한 트랙이 된다(트랙 수 2).
 */
SW_TEST_CASE( ReplayRecorderTest, TrackTypesSurviveRoundTripWhateverTheNames )
{
    using Util = ReplayRecorderTestUtil;
    GameObjectManager                     manager;
    const TComponentHandle<PawnComponent> commands( manager.createGameObject( hashed_string( "Commands" ) )->addComponent<PawnComponent>() );
    const TComponentHandle<PawnComponent> director( manager.createGameObject( hashed_string( "GameModeInput.Board" ) )->addComponent<PawnComponent>() );
    const hashed_string                   commandName( ControlIntentHistory::kCommandTrackName );
    ControlIntentHistory                  history;
    history.record( 0, commands, commandName, Util::makeMove( 1.0f ) );
    history.record( 0, director, hashed_string( "GameModeInput.Board" ), Util::makeMove( 0.5f ) );
    history.record( 0, ControlIntentTrackType::Command, commandName, ControlIntent{} );
    SW_REQUIRE_EQUAL( 3, history.getTrackCount() );
    SW_EXPECT_TRUE( history.findTrack( ControlIntentTrackType::Pawn, commandName ) == 0 );
    SW_EXPECT_TRUE( history.findTrack( ControlIntentTrackType::Command, commandName ) == 2 );

    ReplayFile file{ kBuildID };
    SW_REQUIRE_TRUE( ReplayRecorder::appendIntentHistory( history, file ) );
    ControlIntentHistory loaded;
    SW_REQUIRE_TRUE( Util::reload( file, loaded ).has_value() );
    SW_REQUIRE_EQUAL( 3, loaded.getTrackCount() );
    const ControlIntentTrackType arrExpectedType[] = { ControlIntentTrackType::Pawn, ControlIntentTrackType::Pawn, ControlIntentTrackType::Command };
    for ( int32 trackIndex = 0; trackIndex < 3; ++trackIndex )
    {
        SW_EXPECT_TRUE( loaded.getTrack( trackIndex )._type == arrExpectedType[trackIndex] );
    }
    SW_EXPECT_TRUE( loaded.findTrack( ControlIntentTrackType::Pawn, commandName ) == 0 );
    SW_EXPECT_TRUE( loaded.findTrack( ControlIntentTrackType::Pawn, hashed_string( "GameModeInput.Board" ) ) == 1 );
    SW_EXPECT_TRUE( loaded.findTrack( ControlIntentTrackType::Command, commandName ) == 2 );
}

/** @brief [ReplayRecorderTest] 다른 빌드가 쓴 파일도 의도 트랙으로는 읽는다(기록 조종자 에셋 · intent.play), 의도 트랙이 아닌 바이트는 거절한다 */
SW_TEST_CASE( ReplayRecorderTest, FileLoadReadsAnyBuildAndRefusesOtherFormats )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    using Util = ReplayRecorderTestUtil;
    GameObjectManager                     manager;
    const TComponentHandle<PawnComponent> hero( manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>() );
    ControlIntentHistory                  history;
    history.record( 0, hero, hashed_string( "Hero" ), Util::makeMove( 1.0f ) );
    ReplayFile file{ kBuildID + 1 };
    SW_REQUIRE_TRUE( ReplayRecorder::appendIntentHistory( history, file ) );
    ControlIntentHistory loaded;
    vector<uint8>        bytes;
    ReplayFileTestAccess::write( file, bytes );
    SW_REQUIRE_TRUE( loaded.loadFromBytes( bytes, "SwReplayRecorderAnyBuild.swreplay" ).has_value() );
    SW_EXPECT_EQUAL( 1, loaded.getTrackCount() );

    const uint8        arrOld[] = { 'S', 'W', 'I', 'N', 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    const AbsolutePath oldPath  = test::TestRunner::makeScratchPath( "SwReplayRecorderOldFormat.swreplay" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( oldPath, arrOld, sizeof( arrOld ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readFile( oldPath, bytes ).has_value() );
    SW_EXPECT_FALSE( loaded.loadFromBytes( bytes, oldPath.str() ).has_value() );
    SW_EXPECT_EQUAL( 1, loaded.getTrackCount() ); // 진 다시 읽기는 앞에서 읽은 트랙을 남긴다
}

/** @brief [ReplayRecorderTest] 읽기 상한(`kMaxNameBytes`)보다 긴 트랙 이름은 쓰지 않고 실패한다. 쓰면 그 파일 전체를 다시 읽지 못한다 */
SW_TEST_CASE( ReplayRecorderTest, TrackNameOverReadLimitIsNotWritten )
{
    ControlIntentHistory history;
    const string         longName( static_cast<size_t>( ControlIntentHistory::kMaxNameBytes ) + 1, 'n' );
    history.record( 0, ControlIntentTrackType::GameModeInput, hashed_string( longName ), ReplayRecorderTestUtil::makeMove( 1.0f ) );
    ReplayFile file{ kBuildID };
    SW_EXPECT_FALSE( ReplayRecorder::appendIntentHistory( history, file ) );
    SW_EXPECT_TRUE( file.getChunks().empty() );

    ControlIntentHistory fits; // 상한 그대로는 쓰고 다시 읽는다
    const string         limitName( static_cast<size_t>( ControlIntentHistory::kMaxNameBytes ), 'n' );
    fits.record( 0, ControlIntentTrackType::GameModeInput, hashed_string( limitName ), ReplayRecorderTestUtil::makeMove( 1.0f ) );
    ReplayFile fitsFile{ kBuildID };
    SW_REQUIRE_TRUE( ReplayRecorder::appendIntentHistory( fits, fitsFile ) );
    ControlIntentHistory loaded;
    SW_EXPECT_TRUE( ReplayRecorderTestUtil::reload( fitsFile, loaded ).has_value() );
}

SW_TEST_FILE_END()
