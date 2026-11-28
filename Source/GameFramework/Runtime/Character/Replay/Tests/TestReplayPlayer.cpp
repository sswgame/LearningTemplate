// ReplayPlayerTest: 기록한 틱을 배속대로 다시 돌며 틱마다 상태 해시가 같고, 탐색은 가장 가까운 키로 되돌린 뒤 나눠 돌며, 해시가 갈라진 틱에서 멈춘다.
// 세계는 상태가 64 비트 값 하나인 가짜다(순서만 본다). 장면 · 물리 세계로 같은 것을 보는 일은 시나리오 몫이다(NEXT 0.5 테스트 줄).
#include "pch.h"

#include "Core/Foundation/Constants.h"
#include "Core/Hash/HashUtil.h"
#include "Core/Math/BitUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "GameFramework/Runtime/Character/Control/Intent/IntentRewindSession.h"
#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"
#include "GameFramework/Runtime/Character/Replay/ReplayRecorder.h"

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
            if ( reader.hasOverflowed() || tick != keyTick )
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
            _listDelta.push_back( deltaSeconds );
            advance( deltaSeconds );
            return headHash;
        }

        uint32                 getRestoreCount() const { return _restoreCount; }
        const vector<float32>& getDeltas() const { return _listDelta; }

    private:
        /** @brief dt 의 비트까지 상태에 섞는다(다른 dt 로 돌면 갈라진다). */
        void advance( float32 deltaSeconds )
        {
            _state = HashUtil::mix64( _state ^ ( static_cast<uint64>( _tick ) + 1 ) ^ ( static_cast<uint64>( BitUtil::floatToBits( deltaSeconds ) ) << 32 ) );
            if ( _tick == _corruptTick )
                _state ^= 1;
            ++_tick;
        }

    private:
        static constexpr float32 kFixedDelta = 1.0f / 60.0f;

        vector<float32> _listDelta{};
        uint64          _state{ 0x5eedu };
        uint32          _tick{ 0 };
        uint32          _corruptTick;
        uint32          _restoreCount{ 0 };
    };

    /** @brief 틱 @p tick 의 기록 dt 입니다. 일곱 틱마다 한 번 긴 프레임이 끼어, 재생이 고정 dt 로 돌면 갈라진다. */
    float32 makeRecordedDelta( uint32 tick )
    {
        return tick % 7 == 0 ? 1.0f / 30.0f : 1.0f / 60.0f;
    }

    /** @brief 세계 하나를 @p tickCount 틱 돌리며 틱마다 해시 · dt 를, 간격마다 키를 기록합니다(`ControlSystem` 이 틱 안의 같은 자리에서 해시를 적는 것과 같다). */
    ReplayRecorder recordCounter( uint32 tickCount )
    {
        ReplayRecorder     recorder{ kBuildID };
        CounterReplayWorld world;
        for ( uint32 tick = 0; tick < tickCount; ++tick )
        {
            if ( tick % kKeyInterval == 0 )
            {
                vector<uint8> key;
                SW_EXPECT_TRUE( world.captureKey( key ) );
                recorder.recordKeySnapshot( tick, std::move( key ) );
            }
            const float32 deltaSeconds = makeRecordedDelta( tick );
            recorder.recordStateHash( tick, world.stepReplayTick( deltaSeconds ) );
            recorder.recordFrameDelta( tick, deltaSeconds );
        }
        return recorder;
    }
} // namespace

/** @brief [ReplayPlayerTest] 배속 4 는 렌더 프레임마다 기록 틱 넷을 기록 dt 로 돌고, 끝까지 틱마다 해시가 같다 */
SW_TEST_CASE( ReplayPlayerTest, PlaysRecordedTicksPerFrameWithMatchingHashes )
{
    const ReplayRecorder recorder = recordCounter( kRecordedTicks );
    CounterReplayWorld   world;
    ReplayPlayer         player;
    SW_REQUIRE_TRUE( player.open( recorder.getFile(), &world, 16 ) );
    SW_EXPECT_EQUAL( kRecordedTicks, player.getEndTick() );
    player.setTicksPerFrame( 4 );
    player.update();
    SW_EXPECT_EQUAL( 4u, world.getTick() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, world.getDeltas().size() );
    SW_EXPECT_EQUAL( makeRecordedDelta( 0 ), world.getDeltas()[0] );
    SW_EXPECT_EQUAL( makeRecordedDelta( 1 ), world.getDeltas()[1] );
    uint32 frameCount = 1;
    while ( player.isFinished() == false && player.hasDiverged() == false && frameCount < kRecordedTicks )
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
    const ReplayRecorder recorder = recordCounter( kRecordedTicks );
    CounterReplayWorld   world;
    ReplayPlayer         player;
    SW_REQUIRE_TRUE( player.open( recorder.getFile(), &world, 8 ) );
    player.setTicksPerFrame( kRecordedTicks );
    player.update();
    SW_REQUIRE_TRUE( player.isFinished() );

    SW_REQUIRE_TRUE( player.seek( 120 ) );
    SW_EXPECT_EQUAL( 1u, world.getRestoreCount() );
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
    SW_EXPECT_EQUAL( 2u, world.getRestoreCount() );
    SW_EXPECT_EQUAL( 250u, world.getTick() );
}

/** @brief [ReplayPlayerTest] 해시 자리의 상태가 기록과 다른 틱에서 `Replay.Diverged` 를 남기고 그 틱을 돈 자리에 멈춘다 */
SW_TEST_CASE( ReplayPlayerTest, StopsAtTheTickWhoseHashDiverges )
{
    SW_EXPECT_LOG( "Replay.Diverged" );
    const ReplayRecorder recorder = recordCounter( kRecordedTicks );
    CounterReplayWorld   world{ 37 };
    ReplayPlayer         player;
    SW_REQUIRE_TRUE( player.open( recorder.getFile(), &world, 8 ) );
    player.setTicksPerFrame( 16 );
    for ( uint32 frame = 0; frame < 8; ++frame )
    {
        player.update();
    }
    SW_EXPECT_TRUE( player.hasDiverged() );
    SW_EXPECT_EQUAL( 38u, player.getDivergedTick() );
    SW_EXPECT_EQUAL( 39u, world.getTick() );
}

/** @brief [ReplayPlayerTest] 키 없이 뒤로 갈 수 없고, 세계 없이 · dt 가 빠진 기록은 열 수 없다 */
SW_TEST_CASE( ReplayPlayerTest, RefusesSeekWithoutKeyAndOpenWithoutWorldOrDelta )
{
    SW_EXPECT_LOG( "ReplayPlayer.OpenRefused" );
    SW_EXPECT_LOG( "ReplayPlayer.SeekNoKey" );
    SW_EXPECT_LOG( "ReplayPlayer.FrameDeltaMissing" );
    SW_EXPECT_LOG( "ReplayPlayer.FrameDeltaGap" );
    ReplayRecorder     recorder{ kBuildID };
    ReplayRecorder     gapRecorder{ kBuildID };
    CounterReplayWorld world;
    for ( uint32 tick = 0; tick < 10; ++tick )
    {
        recorder.recordStateHash( tick, world.stepReplayTick( 1.0f / 60.0f ) );
        recorder.recordFrameDelta( tick, 1.0f / 60.0f );
        if ( tick != 4 )
            gapRecorder.recordFrameDelta( tick, 1.0f / 60.0f );
    }
    ReplayRecorder hashOnly{ kBuildID };
    hashOnly.recordStateHash( 0, 1 );
    CounterReplayWorld replayWorld;
    ReplayPlayer       player;
    SW_EXPECT_FALSE( player.open( hashOnly.getFile(), &replayWorld, 8 ) );
    SW_EXPECT_FALSE( player.open( gapRecorder.getFile(), &replayWorld, 8 ) );
    SW_EXPECT_FALSE( player.open( recorder.getFile(), nullptr, 8 ) );
    SW_REQUIRE_TRUE( player.open( recorder.getFile(), &replayWorld, 8 ) );
    player.setTicksPerFrame( 5 );
    player.update();
    SW_EXPECT_FALSE( player.seek( 2 ) );
    SW_EXPECT_EQUAL( 5u, replayWorld.getTick() );
}
