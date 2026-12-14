// ReplayPlayerTest: 기록한 틱을 배속대로 다시 돌며 틱마다 상태 해시가 같고, 탐색은 가장 가까운 키로 되돌린 뒤 나눠 돌며, 해시가 갈라진 틱에서 멈춘다.
// 세계는 상태가 64 비트 값 하나인 가짜다(순서만 본다). 장면 · 물리 세계로 같은 것을 보는 일은 시나리오 몫이다(NEXT 0.5 테스트 줄).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/BitUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Scene/SceneObjectHash.h"

#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindSession.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayRecorder.h"

#include "Framework/TestCaseRegistration.h"
#include "Core/Base/Duration.h"

SW_TEST_FILE_BEGIN( TestReplayPlayer )

using namespace sw;

namespace
{
    constexpr uint64 kBuildID       = 0x5157'0004'0000'0001ull;
    constexpr uint32 kRecordedTicks = 300;
    constexpr uint32 kKeyInterval   = 50;

    /** @brief 상태가 값 하나인 세계입니다. @p corruptTick 의 틱을 돌 때 상태를 한 번 흐트린다(재생이 갈라지는 자리). */
    class CounterReplayWorld final : public IIntentRewindWorld
    {
    public:
        explicit CounterReplayWorld( uint32 corruptTick = constant::invalid_index::kUint32 )
            : _corruptTick{ corruptTick }
        {
        }

        uint32 getTick() const override { return _tick; }
        bool   loadRecording( const ReplayFile& ) override { return true; } // 이 세계는 틀 트랙이 없다
        bool   captureKey( vector<uint8>& outBytes ) override
        {
            outBytes.clear();
            ByteOrderCodec::appendUint64( outBytes, _state );
            ByteOrderCodec::appendUint32( outBytes, _tick );
            return true;
        }
        bool restoreKey( uint32 keyTick, const vector<uint8>& bytes ) override
        {
            ByteReader   reader( bytes.data(), bytes.size() );
            const uint64 state = reader.readUint64();
            const uint32 tick  = reader.readUint32();
            if ( reader.hasFailed() || tick != keyTick )
                return false;
            _state = state;
            _tick  = keyTick;
            ++_restoreCount;
            return true;
        }
        void   stepTick() override { advance( kFixedDelta ); }
        uint64 stepReplayTick( float32 deltaSeconds ) override
        {
            const uint64 headHash = _state; // 이 세계의 해시 자리는 틱 첫머리다
            _listHeadObject       = makeHeadObjects();
            _listDelta.push_back( deltaSeconds );
            advance( deltaSeconds );
            return headHash;
        }
        const vector<SceneObjectHash>* findTickObjectHashes() const override { return &_listHeadObject; }

        /** @brief 다음 틱 첫머리의 해시(`stepReplayTick` 이 돌려줄 값)입니다. 기록기는 틱을 돌기 전에 지금 틱으로 해시를 적는다. */
        uint64 getHeadHash() const { return _state; }
        /** @brief 다음 틱 첫머리의 오브젝트 목록입니다. 상태를 든 `Counter` 와 늘 같은 `Steady` 둘이다. */
        vector<SceneObjectHash> makeHeadObjects() const
        {
            vector<SceneObjectHash> listObject( 2 );
            listObject[0]._name = "Counter";
            listObject[0]._hash = _state;
            listObject[1]._name = "Steady";
            listObject[1]._hash = 7;
            return listObject;
        }
        uint32                 getRestoreCount() const { return _restoreCount; }
        const vector<float32>& getDeltas() const { return _listDelta; }

    private:
        /** @brief dt 의 비트까지 상태에 섞는다(다른 dt 로 돌면 갈라진다). */
        void advance( float32 deltaSeconds )
        {
            _state = RandomMix::mix64( _state ^ ( static_cast<uint64>( _tick ) + 1 ) ^ ( static_cast<uint64>( BitUtil::floatToBits( deltaSeconds ) ) << 32 ) );
            if ( _tick == _corruptTick )
                _state ^= 1;
            ++_tick;
        }

    private:
        static constexpr float32 kFixedDelta = 1.0f / 60.0f;

        vector<float32>         _listDelta{};
        vector<SceneObjectHash> _listHeadObject{}; ///< 마지막 `stepReplayTick` 의 해시 자리 목록
        uint64                  _state{ 0x5eedu };
        uint32                  _tick{ 0 };
        uint32                  _corruptTick;
        uint32                  _restoreCount{ 0 };
    };

    /** @brief 틱 @p tick 의 기록 dt 입니다. 일곱 틱마다 한 번 긴 프레임이 끼어, 재생이 고정 dt 로 돌면 갈라진다. */
    float32 makeRecordedDelta( uint32 tick )
    {
        return tick % 7 == 0 ? 1.0f / 30.0f : 1.0f / 60.0f;
    }

    /**
     * @brief 세계 하나를 @p startTick 까지 돌린 뒤 기록을 시작해 @p tickCount 틱 돌리며 틱마다 해시 · dt 를, 간격마다 키를 기록합니다.
     * @details `ControlSystem` 이 틱 안의 같은 자리에서 해시를 적고, 호스트가 프레임마다 `captureKeyIfDue` 를 부르는 것과 같다.
     *          @p corruptTick 을 주면 그 틱을 돌 때 상태를 흐트린 세계로 기록한다(다음 틱부터 해시가 다른 기록).
     */
    ReplayFile recordCounter( uint32 tickCount, uint32 startTick = 0, uint32 corruptTick = constant::invalid_index::kUint32 )
    {
        CounterReplayWorld world{ corruptTick };
        for ( uint32 tick = 0; tick < startTick; ++tick )
        {
            world.stepTick();
        }
        expected<ReplayRecorder> started = ReplayRecorder::start( kBuildID, world, kKeyInterval );
        SW_EXPECT_TRUE( started.has_value() );
        if ( started.has_value() == false )
            return ReplayFile{ kBuildID };
        ReplayRecorder& recorder = *started;
        for ( uint32 tick = startTick; tick < startTick + tickCount; ++tick )
        {
            const float32 deltaSeconds = makeRecordedDelta( tick );
            SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ deltaSeconds } ) );
            recorder.recordStateHash( world.getHeadHash() );
            recorder.recordObjectHashes( world.makeHeadObjects() );
            recorder.recordFrameDelta( GameSeconds{ deltaSeconds } );
            (void)world.stepReplayTick( deltaSeconds ); // 해시는 위에서 지금 틱으로 적었다
        }
        return recorder.getFile();
    }

    /** @brief @p file 의 키 덩이 틱을 든 차례대로 냅니다. */
    vector<uint32> collectKeyTicks( const ReplayFile& file )
    {
        vector<uint32> listTick;
        for ( const ReplayChunk& chunk : file.getChunks() )
        {
            if ( chunk._track == ReplayTrack::KeySnapshot )
                listTick.push_back( chunk._tick );
        }
        return listTick;
    }
} // namespace

/** @brief [ReplayPlayerTest] 기록은 시작 틱의 키를 찍고, 간격마다 찍고, dt 0 프레임이 지난 틱의 키는 그 틱이 도는 프레임에 다시 찍는다. 간격 0 은 시작하지 않는다 */
SW_TEST_CASE( ReplayPlayerTest, RecorderCapturesStartKeyIntervalKeysAndRecapturesAfterPausedFrames )
{
    CounterReplayWorld world;
    world.stepTick();
    world.stepTick();
    world.stepTick();
    SW_EXPECT_FALSE( ReplayRecorder::start( kBuildID, world, 0 ).has_value() );
    expected<ReplayRecorder> started = ReplayRecorder::start( kBuildID, world, 4 );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    SW_EXPECT_EQUAL( 3u, recorder.getStartTick() );
    SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ 0.0f } ) );         // 붙잡힌 프레임: 찍지 않고 틱 3 의 키를 낡았다고 표시
    SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ 1.0f / 60.0f } ) ); // 틱 3 이 도는 프레임: 다시 찍는다
    world.stepTick();
    SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ 1.0f / 60.0f } ) ); // 틱 4: 간격의 배수
    SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ 1.0f / 60.0f } ) ); // 같은 틱에 다시 불러도 찍지 않는다
    world.stepTick();
    SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ 1.0f / 60.0f } ) ); // 틱 5: 차례가 아니다
    const vector<uint32> listKeyTick = collectKeyTicks( recorder.getFile() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listKeyTick.size() );
    SW_EXPECT_EQUAL( 3u, listKeyTick[0] );
    SW_EXPECT_EQUAL( 3u, listKeyTick[1] );
    SW_EXPECT_EQUAL( 4u, listKeyTick[2] );
}

/** @brief [ReplayPlayerTest] 배속 4 는 렌더 프레임마다 기록 틱 넷을 기록 dt 로 돌고, 끝까지 틱마다 해시가 같다 */
SW_TEST_CASE( ReplayPlayerTest, PlaysRecordedTicksPerFrameWithMatchingHashes )
{
    const ReplayFile   file = recordCounter( kRecordedTicks );
    CounterReplayWorld world;
    ReplayPlayer       player;
    SW_REQUIRE_TRUE( player.open( file, &world, 16 ) );
    SW_EXPECT_EQUAL( 1u, world.getRestoreCount() ); // 첫 키로 되돌린 자리에서 시작한다
    SW_EXPECT_EQUAL( kRecordedTicks, player.getEndTick() );
    player.setTicksPerFrame( 4 );
    SW_EXPECT_EQUAL( 4u, player.getTicksPerFrame() );
    player.update();
    SW_EXPECT_EQUAL( 4u, world.getTick() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, world.getDeltas().size() );
    SW_EXPECT_EQUAL( makeRecordedDelta( 0 ), world.getDeltas()[0] );
    SW_EXPECT_EQUAL( makeRecordedDelta( 1 ), world.getDeltas()[1] );
    uint32 frameCount = 1;
    const auto isPlaying = [&player]()
    { return player.isFinished() == false && player.hasDiverged() == false; };
    while ( isPlaying() && frameCount < kRecordedTicks )
    {
        player.update();
        ++frameCount;
    }
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_EQUAL( kRecordedTicks, world.getTick() );
    SW_EXPECT_EQUAL( kRecordedTicks / 4, frameCount );

    player.setTicksPerFrame( 0 ); // 멈춤은 0 틱이다
    player.update();
    SW_EXPECT_EQUAL( kRecordedTicks, world.getTick() );
}

/** @brief [ReplayPlayerTest] 뒤로 가는 탐색은 목표 이하의 가장 가까운 키로 되돌린 뒤 프레임마다 상한만큼 나눠 돌고, 되돌린 자리부터도 해시가 같다 */
SW_TEST_CASE( ReplayPlayerTest, SeekRestoresNearestKeyAndStepsInSlices )
{
    const ReplayFile   file = recordCounter( kRecordedTicks );
    CounterReplayWorld world;
    ReplayPlayer       player;
    SW_REQUIRE_TRUE( player.open( file, &world, 8 ) );
    player.setTicksPerFrame( kRecordedTicks );
    player.update();
    SW_REQUIRE_TRUE( player.isFinished() );

    SW_REQUIRE_TRUE( player.seek( 120 ) );
    SW_EXPECT_EQUAL( 2u, world.getRestoreCount() );
    SW_EXPECT_EQUAL( 100u, world.getTick() );
    SW_EXPECT_TRUE( player.isSeeking() );
    player.update();
    SW_EXPECT_EQUAL( 108u, world.getTick() );
    player.update();
    player.update();
    SW_EXPECT_EQUAL( 120u, world.getTick() );
    SW_EXPECT_FALSE( player.isSeeking() );
    SW_EXPECT_FALSE( player.hasDiverged() );

    // 앞으로 가는 탐색도 지금보다 뒤의 키가 있으면 그 키로 건너뛴다.
    SW_REQUIRE_TRUE( player.seek( 260 ) );
    SW_EXPECT_EQUAL( 3u, world.getRestoreCount() );
    SW_EXPECT_EQUAL( 250u, world.getTick() );
}

/** @brief [ReplayPlayerTest] 해시 자리의 상태가 기록과 다른 틱에서 `Replay.Diverged` 를 남기고 그 틱을 돈 자리에 멈춘다. 갈림 글은 바뀐 오브젝트(`Counter`)만 짚는다 */
SW_TEST_CASE( ReplayPlayerTest, StopsAtTheTickWhoseHashDiverges )
{
    SW_EXPECT_LOG( "Replay.Diverged" );
    const ReplayFile   file = recordCounter( kRecordedTicks );
    CounterReplayWorld world{ 37 };
    ReplayPlayer       player;
    SW_REQUIRE_TRUE( player.open( file, &world, 8 ) );
    player.setTicksPerFrame( 16 );
    for ( uint32 frame = 0; frame < 8; ++frame )
    {
        player.update();
    }
    SW_EXPECT_TRUE( player.hasDiverged() );
    SW_EXPECT_EQUAL( 38u, player.getDivergedTick() );
    SW_EXPECT_EQUAL( 39u, world.getTick() );
    SW_EXPECT_TRUE( player.getDivergedObjects() == "Counter" );
}

/** @brief [ReplayPlayerTest] 틱 120 까지 튼 뒤 뒤로 · 앞으로 탐색해 틱 120 에 다시 서면 상태가 처음 선 때와 같다(`replay.seek` 의 길) */
SW_TEST_CASE( ReplayPlayerTest, SeekBackAndForthReturnsToTheSameState )
{
    const ReplayFile   file = recordCounter( kRecordedTicks );
    CounterReplayWorld world;
    ReplayPlayer       player;
    SW_REQUIRE_TRUE( player.open( file, &world, 8 ) );
    player.setTicksPerFrame( 12 );
    for ( uint32 frame = 0; frame < 10; ++frame )
    {
        player.update();
    }
    SW_REQUIRE_EQUAL( 120u, world.getTick() );
    const uint64 stateAt120 = world.getHeadHash();

    player.setTicksPerFrame( 0 ); // 탐색만 돈다
    SW_REQUIRE_TRUE( player.seek( 60 ) );
    while ( player.isSeeking() )
    {
        player.update();
    }
    SW_EXPECT_EQUAL( 60u, world.getTick() );
    SW_REQUIRE_TRUE( player.seek( 120 ) );
    while ( player.isSeeking() )
    {
        player.update();
    }
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_EQUAL( 120u, world.getTick() );
    SW_EXPECT_EQUAL( stateAt120, world.getHeadHash() );
}

/** @brief [ReplayPlayerTest] 기록 시간은 틱마다의 기록 dt 합으로 틱이 된다(일곱 틱마다 1/30 초, 나머지는 1/60 초). 음수는 첫 틱, 기록보다 길면 끝 틱이다 */
SW_TEST_CASE( ReplayPlayerTest, FindsTheTickAtARecordedTime )
{
    const ReplayFile   file = recordCounter( 20, 3 );
    CounterReplayWorld world;
    ReplayPlayer       player;
    SW_REQUIRE_TRUE( player.open( file, &world, 8 ) );
    // 틱 3 · 4 · 5 · 6 은 1/60 초, 틱 7 은 1/30 초
    SW_EXPECT_EQUAL( 3u, player.findTickAtTime( Duration::zero() ) );
    SW_EXPECT_EQUAL( 3u, player.findTickAtTime( -Duration::fromSeconds( 1 ) ) );
    SW_EXPECT_EQUAL( 4u, player.findTickAtTime( Duration::fromMilliseconds( 20 ) ) );
    SW_EXPECT_EQUAL( 7u, player.findTickAtTime( Duration::fromMilliseconds( 70 ) ) );
    SW_EXPECT_EQUAL( 7u, player.findTickAtTime( Duration::fromMilliseconds( 90 ) ) );
    SW_EXPECT_EQUAL( 8u, player.findTickAtTime( Duration::fromMilliseconds( 101 ) ) );
    SW_EXPECT_EQUAL( 23u, player.findTickAtTime( Duration::fromSeconds( 60 ) ) );
}

/** @brief [ReplayPlayerTest] 틱이 시작하는 기록 시간은 앞 틱들의 기록 dt 합이고, 그 시간을 다시 틱으로 바꾸면 같은 틱이다(재생 막대의 시각 글 · 1 초 되감기) */
SW_TEST_CASE( ReplayPlayerTest, TimeAtTickRoundTripsThroughTickAtTime )
{
    const ReplayFile   file = recordCounter( 20, 3 );
    CounterReplayWorld world;
    ReplayPlayer       player;
    SW_REQUIRE_TRUE( player.open( file, &world, 8 ) );
    SW_EXPECT_EQUAL( 3u, player.getFirstTick() );
    SW_EXPECT_EQUAL( 3u, player.getTick() );
    SW_EXPECT_TRUE( Duration::zero() == player.findTimeAtTick( 0 ) );
    SW_EXPECT_TRUE( Duration::zero() == player.findTimeAtTick( 3 ) );
    Duration fourTicks = Duration::zero();
    for ( uint32 tick = 3; tick < 7; ++tick )
    {
        fourTicks += Duration::fromSeconds( makeRecordedDelta( tick ) );
    }
    SW_EXPECT_TRUE( fourTicks == player.findTimeAtTick( 7 ) );
    for ( uint32 tick = 3; tick < 23; ++tick )
    {
        SW_EXPECT_EQUAL( tick, player.findTickAtTime( player.findTimeAtTick( tick ) ) );
    }
    SW_EXPECT_TRUE( player.findTimeAtTick( 23 ) == player.findTimeAtTick( 100 ) ); // 끝 뒤는 기록 길이
}

/**
 * @brief [ReplayPlayerTest] 킬캠 구간은 기록 끝에서 기록 시간 N 만큼 앞의 틱부터다. 그 시간을 덮는 틱에서 시작하고, 0 이면 끝 틱, 기록보다 길면 첫 틱이다.
 * @details 틱 3 ~ 22 의 기록에서 끝 앞 틱 22 는 1/60 초, 틱 21 은 1/30 초다. 20 ms 앞은 틱 21 안이다.
 */
SW_TEST_CASE( ReplayPlayerTest, KillcamRangeStartsTheRecordedLengthBeforeTheEnd )
{
    const ReplayFile   file = recordCounter( 20, 3 );
    CounterReplayWorld world;
    ReplayPlayer       player;
    SW_REQUIRE_TRUE( player.open( file, &world, 8 ) );
    SW_EXPECT_EQUAL( 23u, player.findTickBeforeEnd( Duration::zero() ) );
    SW_EXPECT_EQUAL( 22u, player.findTickBeforeEnd( Duration::fromMilliseconds( 10 ) ) );
    SW_EXPECT_EQUAL( 21u, player.findTickBeforeEnd( Duration::fromMilliseconds( 20 ) ) );
    SW_EXPECT_EQUAL( 3u, player.findTickBeforeEnd( Duration::fromSeconds( 60 ) ) );
    // 구간을 틀면 끝 틱에 닿는다(킬캠이 끝나고 죽은 자리의 키로 돌아가는 자리)
    player.setTicksPerFrame( 0 );
    SW_REQUIRE_TRUE( player.seek( player.findTickBeforeEnd( Duration::fromMilliseconds( 20 ) ) ) );
    while ( player.isSeeking() )
    {
        player.update();
    }
    SW_EXPECT_EQUAL( 21u, world.getTick() );
    player.setTicksPerFrame( 1 );
    player.update();
    player.update();
    SW_EXPECT_TRUE( player.isFinished() );
    SW_EXPECT_FALSE( player.hasDiverged() );
}

/** @brief [ReplayPlayerTest] 같은 세계의 두 기록은 갈라진 틱이 없고, 틱 37 을 돌 때 상태가 흐트러진 기록과는 그다음 틱(38)의 해시부터 다르다(`replay.diff` 의 길) */
SW_TEST_CASE( ReplayPlayerTest, FindsTheFirstTickWhoseHashDiffersBetweenTwoRecords )
{
    const ReplayFile clean     = recordCounter( 100 );
    const ReplayFile again     = recordCounter( 100 );
    const ReplayFile corrupted = recordCounter( 100, 0, 37 );

    const expected<optional<uint32>> same = ReplayPlayer::findFirstHashMismatch( clean, again );
    SW_REQUIRE_TRUE( same.has_value() );
    SW_EXPECT_FALSE( same->has_value() );

    const expected<optional<uint32>> differ = ReplayPlayer::findFirstHashMismatch( clean, corrupted );
    SW_REQUIRE_TRUE( differ.has_value() );
    SW_REQUIRE_TRUE( differ->has_value() );
    SW_EXPECT_EQUAL( 38u, **differ );

    // 짧은 기록은 함께 덮는 틱만 견준다
    const expected<optional<uint32>> prefix = ReplayPlayer::findFirstHashMismatch( recordCounter( 30 ), corrupted );
    SW_REQUIRE_TRUE( prefix.has_value() );
    SW_EXPECT_FALSE( prefix->has_value() );

    ReplayFile broken{ kBuildID };
    broken.addChunk( ReplayTrack::StateHash, 0, vector<uint8>( 3, uint8{ 0 } ) );
    SW_EXPECT_FALSE( ReplayPlayer::findFirstHashMismatch( clean, broken ).has_value() );
}

/**
 * @brief [ReplayPlayerTest] 세계 없이 · dt 가 없거나 빠진 기록 · 시작 틱의 키가 없는 기록은 열 수 없고, 기록 시작 앞으로는 탐색할 수 없다.
 * @details 기록기는 이런 파일을 만들지 못해(`ReplayRecorder::start` 가 첫 키를 찍는다) 덩이를 손으로 더한다. 틱 5 에서 시작한 기록은 틱 0 에 선 세계도 첫 키로 연다.
 */
SW_TEST_CASE( ReplayPlayerTest, RefusesOpenWithoutWorldDeltaOrFirstKeyAndSeekBeforeRecording )
{
    SW_EXPECT_LOG( "ReplayPlayer.OpenRefused" );
    SW_EXPECT_LOG( "ReplayPlayer.SeekNoKey" );
    SW_EXPECT_LOG( "ReplayPlayer.FrameDeltaMissing" );
    SW_EXPECT_LOG( "ReplayPlayer.FrameDeltaGap" );
    SW_EXPECT_LOG( "ReplayPlayer.FirstKeyMissing" );
    CounterReplayWorld keyWorld;
    vector<uint8>      key;
    SW_REQUIRE_TRUE( keyWorld.captureKey( key ) );
    vector<uint8> deltaBytes;
    ByteOrderCodec::appendFloat32( deltaBytes, 1.0f / 60.0f );
    ReplayFile hashOnly{ kBuildID };
    hashOnly.addChunk( ReplayTrack::KeySnapshot, 0, key );
    hashOnly.addChunk( ReplayTrack::StateHash, 0, vector<uint8>( sizeof( uint64 ), uint8{ 0 } ) );
    ReplayFile gap{ kBuildID };
    gap.addChunk( ReplayTrack::KeySnapshot, 0, key );
    ReplayFile noKey{ kBuildID };
    for ( uint32 tick = 0; tick < 10; ++tick )
    {
        noKey.addChunk( ReplayTrack::FrameDelta, tick, deltaBytes );
        if ( tick != 4 )
            gap.addChunk( ReplayTrack::FrameDelta, tick, deltaBytes );
    }

    const ReplayFile   file = recordCounter( 10, 5 );
    CounterReplayWorld replayWorld;
    ReplayPlayer       player;
    SW_EXPECT_FALSE( player.open( hashOnly, &replayWorld, 8 ) );
    SW_EXPECT_FALSE( player.open( gap, &replayWorld, 8 ) );
    SW_EXPECT_FALSE( player.open( noKey, &replayWorld, 8 ) );
    SW_EXPECT_FALSE( player.open( file, nullptr, 8 ) );
    SW_EXPECT_EQUAL( 0u, replayWorld.getRestoreCount() );
    SW_REQUIRE_TRUE( player.open( file, &replayWorld, 8 ) );
    SW_EXPECT_EQUAL( 5u, replayWorld.getTick() );
    player.setTicksPerFrame( 5 );
    player.update();
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_EQUAL( 10u, replayWorld.getTick() );
    SW_EXPECT_FALSE( player.seek( 2 ) );
    SW_EXPECT_EQUAL( 10u, replayWorld.getTick() );
}

/**
 * @brief [ReplayPlayerTest] 결함: 조작한 파일의 키가 첫 dt 틱 앞이면 탐색이 그 키로 되돌린 뒤 dt 목록 밖(`tick - firstTick` 부호 없는 뺄셈)을 읽었다 — 기록 밖 키는 열 때 거절한다.
 */
SW_TEST_CASE( ReplayPlayerTest, RefusesKeysOutsideTheRecordedTicks )
{
    SW_EXPECT_LOG( "ReplayPlayer.KeyOutsideRecording" );
    CounterReplayWorld keyWorld;
    vector<uint8>      key;
    SW_REQUIRE_TRUE( keyWorld.captureKey( key ) );
    vector<uint8> deltaBytes;
    ByteOrderCodec::appendFloat32( deltaBytes, 1.0f / 60.0f );
    ReplayFile early{ kBuildID };
    ReplayFile late{ kBuildID };
    early.addChunk( ReplayTrack::KeySnapshot, 2, key ); // 기록이 틱 5 에서 시작하는데 틱 2 의 키
    for ( uint32 tick = 5; tick < 10; ++tick )
    {
        if ( tick == 5 )
        {
            early.addChunk( ReplayTrack::KeySnapshot, tick, key );
            late.addChunk( ReplayTrack::KeySnapshot, tick, key );
        }
        early.addChunk( ReplayTrack::FrameDelta, tick, deltaBytes );
        late.addChunk( ReplayTrack::FrameDelta, tick, deltaBytes );
    }
    late.addChunk( ReplayTrack::KeySnapshot, 11, key ); // 끝 틱(10) 뒤의 키

    CounterReplayWorld replayWorld;
    ReplayPlayer       player;
    SW_EXPECT_FALSE( player.open( early, &replayWorld, 8 ) );
    SW_EXPECT_FALSE( player.open( late, &replayWorld, 8 ) );
    SW_EXPECT_EQUAL( 0u, replayWorld.getRestoreCount() );
}

/**
 * @brief [ReplayPlayerTest] 결함: 무한 dt 나 합이 int64 나노초를 넘는 dt 를 받아 시간 찾기(`findTimeAtTick`)의 나노초 변환이 넘쳤다(정의되지 않은 동작). 이제 열 때 거절한다.
 */
SW_TEST_CASE( ReplayPlayerTest, RefusesInfiniteOrOverlongFrameDeltas )
{
    SW_EXPECT_LOG( "ReplayPlayer.FrameDeltaMalformed" ); // +inf
    SW_EXPECT_LOG( "ReplayPlayer.FrameDeltaTooLong" );   // 합이 넘친다
    CounterReplayWorld keyWorld;
    vector<uint8>      key;
    SW_REQUIRE_TRUE( keyWorld.captureKey( key ) );
    const auto makeFile = [&key]( float32 firstDelta, float32 secondDelta ) // 파일에 적히는 f32 초 그대로다
    {
        ReplayFile    file{ kBuildID };
        vector<uint8> first;
        vector<uint8> second;
        ByteOrderCodec::appendFloat32( first, firstDelta );
        ByteOrderCodec::appendFloat32( second, secondDelta );
        file.addChunk( ReplayTrack::KeySnapshot, 0, key );
        file.addChunk( ReplayTrack::FrameDelta, 0, first );
        file.addChunk( ReplayTrack::FrameDelta, 1, second );
        return file;
    };
    const ReplayFile infinite = makeFile( 1.0f / 60.0f, BitUtil::bitsToFloat( 0x7f80'0000u ) ); // +inf 는 f32 읽기(`ByteReader`)가 유한하지 않은 값으로 거절한다
    const ReplayFile overlong = makeFile( 6.0e7f, 6.0e7f );                                     // 하나씩은 유한해도 합이 상한을 넘는다
    const ReplayFile fine     = makeFile( 1.0f / 60.0f, 1.0f / 30.0f );

    CounterReplayWorld replayWorld;
    ReplayPlayer       player;
    SW_EXPECT_FALSE( player.open( infinite, &replayWorld, 8 ) );
    SW_EXPECT_FALSE( player.open( overlong, &replayWorld, 8 ) );
    SW_EXPECT_EQUAL( 0u, replayWorld.getRestoreCount() );
    SW_REQUIRE_TRUE( player.open( fine, &replayWorld, 8 ) );
    SW_EXPECT_EQUAL( 2u, player.getEndTick() );
}

SW_TEST_FILE_END()
