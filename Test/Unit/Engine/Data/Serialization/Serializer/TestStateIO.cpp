#include "pch.h"

#include "Core/Identity/IDAllocator.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/StepCount.h"
#include "Core/Math/RateAccumulator.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestStateIO )
using namespace sw;

// StateIOTest — 상태 구간: 기대한 표의 구간만 읽히고(옛 판은 판 올림 사슬로 올리고, 단계가 실패하거나 새 판이면 거절), 표로 갈라 읽는 쪽은 아무 구간이나 받는다.
// 머리(`header`)의 판 올림: 옛 판 바이트 → 단계를 차례로 → 새 판 값, 바깥 형식의 남은 칸은 그대로(감사 A-6).
// 누적기: 음수와 터무니없는 값을 거절한다(1e30 은 빼도 줄지 않아 소비 고리가 끝나지 않는다)(nogpu).

/**
 * @brief [StateIOTest] 결함: 걸음 누적기가 음수만 보아, 터무니없는 누적 하나로 `FixedTimestep::consume` 이 끝나지 않았다. 한 프레임 상한까지만 받고 값을 둔다
 */
SW_TEST_CASE( StateIOTest, FixedTimestepRefusesAccumulatorPastOneFrame )
{
    const auto readCrafted = []( float32 accumulator, sw::FixedTimestep& inoutTimestep )
    {
        sw::Archive written;
        written << accumulator;
        sw::Archive reading( written.getData(), written.getSize() );
        return StateIOTestAccess::readFixedTimestep( reading, inoutTimestep );
    };
    sw::FixedTimestep timestep( 0.05f, 0.25f );
    SW_REQUIRE_TRUE( readCrafted( 0.03f, timestep ) );
    SW_EXPECT_NEAR( 0.03f, timestep.getAccumulator(), 1.0e-6f );
    SW_EXPECT_TRUE( readCrafted( 0.2f, timestep ) ); // 걸음을 줄인 핫 리로드는 그대로 읽힌다
    SW_EXPECT_TRUE( readCrafted( 0.03f, timestep ) );

    SW_EXPECT_FALSE( readCrafted( -0.1f, timestep ) );
    SW_EXPECT_FALSE( readCrafted( 0.26f, timestep ) );
    SW_EXPECT_FALSE( readCrafted( 1.0e30f, timestep ) );
    SW_EXPECT_FALSE( readCrafted( std::numeric_limits<float32>::quiet_NaN(), timestep ) );
    SW_EXPECT_NEAR( 0.03f, timestep.getAccumulator(), 1.0e-6f );

    sw::FixedTimestep longStep( 2.0f, 0.25f ); // 걸음이 한 프레임 상한보다 길면 걸음까지 찬다
    SW_EXPECT_TRUE( readCrafted( 1.5f, longStep ) );
    SW_EXPECT_FALSE( readCrafted( 2.5f, longStep ) );
}

/**
 * @brief [StateIOTest] 결함: 비율 누적이 음수만 보아, 터무니없는 값 하나로 `takeOne` 고리가 끝나지 않았다. 0..1 밖을 거절하고 값을 둔다
 */
SW_TEST_CASE( StateIOTest, RateAccumulatorRefusesWholeAmounts )
{
    const auto readCrafted = []( float32 fraction, sw::RateAccumulator& inoutAccumulator )
    {
        sw::Archive written;
        written << fraction;
        sw::Archive reading( written.getData(), written.getSize() );
        return StateIOTestAccess::readRateAccumulator( reading, inoutAccumulator );
    };
    sw::RateAccumulator accumulator;
    SW_REQUIRE_TRUE( readCrafted( 0.5f, accumulator ) );
    SW_EXPECT_NEAR( 0.5f, accumulator._fraction, 1.0e-6f );

    SW_EXPECT_FALSE( readCrafted( -0.1f, accumulator ) );
    SW_EXPECT_FALSE( readCrafted( 1.0f, accumulator ) );
    SW_EXPECT_FALSE( readCrafted( 1.0e30f, accumulator ) );
    SW_EXPECT_FALSE( readCrafted( std::numeric_limits<float32>::quiet_NaN(), accumulator ) ); // 범위 밖 비교(f < 0 || 1 <= f)는 NaN 을 통과시켰다
    SW_EXPECT_NEAR( 0.5f, accumulator._fraction, 1.0e-6f );
}

/**
 * @brief [StateIOTest] 결함: id 할당기 칸에 상태 코덱이 없어 `PROPERTY( RuntimeState )` 로 둔 칸이 `reflected` 에서 멈췄다. 저장 → 읽기 뒤 다음 id 가 같고, 저장 전에 낸 id 는 다시 나오지 않으며, 0 은 거절한다
 */
SW_TEST_CASE( StateIOTest, IDAllocatorRoundTripsNextID )
{
    static_assert( sw::StateIO::findStateValue<sw::IDAllocator<uint32>>() != nullptr, "리플렉션 상태 칸이 IDAllocator 코덱을 찾아야 한다" );

    sw::IDAllocator<uint32> saved;
    const uint32            firstID  = saved.allocate();
    const uint32            secondID = saved.allocate();
    sw::Archive             written;
    {
        sw::StateIO io( written );
        io.value( saved );
    }

    sw::Archive             reading( written.getData(), written.getSize() );
    sw::IDAllocator<uint32> restored;
    {
        sw::StateIO io( reading );
        io.value( restored );
        SW_REQUIRE_TRUE( io.isOk() );
    }
    SW_EXPECT_EQUAL( saved.getNextValue(), restored.getNextValue() );
    const uint32 nextID = restored.allocate();
    SW_EXPECT_EQUAL( saved.allocate(), nextID );
    SW_EXPECT_TRUE( nextID != firstID && nextID != secondID );

    sw::Archive crafted;
    crafted << uint32{ 0 };
    sw::Archive             zeroReading( crafted.getData(), crafted.getSize() );
    sw::IDAllocator<uint32> kept;
    kept.restore( 5 );
    {
        sw::StateIO io( zeroReading );
        io.value( kept );
        SW_EXPECT_FALSE( io.isOk() );
    }
    SW_EXPECT_EQUAL( 5u, kept.getNextValue() );
}

/**
 * @brief [StateIOTest] 격자 크기는 Core 형식이라 손 본문이 칸마다 따로 실었다. 코덱이 같은 바이트(너비 · 높이 int32 둘)로 왕복하고,
 *        음수와 셀 수가 int32 를 넘는 크기를 거절해 값을 둔다
 */
SW_TEST_CASE( StateIOTest, GridTopologyRoundTrip )
{
    static_assert( sw::StateIO::findStateValue<sw::GridTopology>() != nullptr, "리플렉션 상태 칸이 GridTopology 코덱을 찾아야 한다" );

    sw::GridTopology saved( 7, 3 );
    sw::Archive      written;
    {
        sw::StateIO io( written );
        io.value( saved );
    }
    SW_EXPECT_EQUAL( size_t{ 8 }, static_cast<size_t>( written.getSize() ) ); // int32 둘

    sw::Archive      reading( written.getData(), written.getSize() );
    sw::GridTopology restored;
    {
        sw::StateIO io( reading );
        io.value( restored );
        SW_REQUIRE_TRUE( io.isOk() );
    }
    SW_EXPECT_EQUAL( 7, restored._width );
    SW_EXPECT_EQUAL( 3, restored._height );

    const auto readCrafted = []( int32 width, int32 height, sw::GridTopology& inoutTopology )
    {
        sw::Archive crafted;
        crafted << width;
        crafted << height;
        sw::Archive cutReading( crafted.getData(), crafted.getSize() );
        sw::StateIO io( cutReading );
        io.value( inoutTopology );
        return io.isOk();
    };
    SW_EXPECT_FALSE( readCrafted( -1, 3, restored ) );
    SW_EXPECT_FALSE( readCrafted( 65536, 65536, restored ) ); // 셀 수가 int32 를 넘는다
    SW_EXPECT_EQUAL( 7, restored._width );
    SW_EXPECT_EQUAL( 3, restored._height );
}

/** @brief [StateIOTest] 걸음 수는 uint64 한 칸으로 놓이고 uint64 끝까지 그대로 왕복한다. 리플렉션 상태 칸도 같은 코덱을 찾는다 */
SW_TEST_CASE( StateIOTest, StepCountRoundTripsTicks )
{
    struct MatchStepTag;
    using MatchStepCount = sw::StepCount<MatchStepTag>;
    static_assert( sw::StateIO::findStateValue<MatchStepCount>() != nullptr, "리플렉션 상태 칸이 StepCount 코덱을 찾아야 한다" );

    for ( const uint64 ticks : { uint64{ 0 }, uint64{ 216000 }, std::numeric_limits<uint64>::max() } )
    {
        MatchStepCount   saved{ ticks };
        sw::Archive written;
        {
            sw::StateIO io( written );
            io.value( saved );
        }
        SW_EXPECT_EQUAL( sizeof( uint64 ), written.getSize() );
        sw::Archive reading( written.getData(), written.getSize() );
        MatchStepCount   restored;
        {
            sw::StateIO io( reading );
            io.value( restored );
            SW_REQUIRE_TRUE( io.isOk() );
        }
        SW_EXPECT_TRUE( saved == restored );
    }
}

/** @brief [StateIOTest] 없을 수 있는 값은 있음 깃발 뒤에 있을 때만 값이 놓인다. 빈 값은 깃발 한 바이트이고 0 · 1 밖의 깃발은 거절한다 */
SW_TEST_CASE( StateIOTest, OptionalRoundTripsPresenceThenValue )
{
    struct MatchStepTag;
    using MatchStepCount = sw::StepCount<MatchStepTag>;

    for ( const bool bPresent : { false, true } )
    {
        sw::optional<MatchStepCount> saved;
        if ( bPresent )
            saved = MatchStepCount{ 42 };
        sw::Archive written;
        {
            sw::StateIO io( written );
            io.value( saved );
        }
        SW_EXPECT_EQUAL( bPresent ? sizeof( uint8 ) + sizeof( uint64 ) : sizeof( uint8 ), written.getSize() );
        sw::Archive             reading( written.getData(), written.getSize() );
        sw::optional<MatchStepCount> restored = MatchStepCount{ 7 };
        {
            sw::StateIO io( reading );
            io.value( restored );
            SW_REQUIRE_TRUE( io.isOk() );
        }
        SW_EXPECT_EQUAL( bPresent, restored.has_value() );
        if ( bPresent )
            SW_EXPECT_EQUAL( uint64{ 42 }, restored->getTicks() );
    }

    sw::Archive broken;
    broken << uint8{ 2 };
    sw::Archive             reading( broken.getData(), broken.getSize() );
    sw::optional<MatchStepCount> restored;
    sw::StateIO             io( reading );
    io.value( restored );
    SW_EXPECT_FALSE( io.isOk() );
}

/**
 * @brief [StateIOTest] 시간 길이는 int64 나노초, 시각은 int64 틱 수 한 칸으로 놓이고 0 · 음수 · int64 양 끝이 그대로 왕복한다
 */
SW_TEST_CASE( StateIOTest, DurationAndTimePointRoundTripAsOneInt64 )
{
    constexpr int64                kMax = std::numeric_limits<int64>::max();
    constexpr int64                kMin = std::numeric_limits<int64>::min();
    const sw::Duration             arrListDuration[]{ sw::Duration::zero(), sw::Duration::fromMilliseconds( -250 ), sw::Duration::fromNanoseconds( kMax ), sw::Duration::fromNanoseconds( kMin ) };
    const sw::MonotonicNanoseconds arrListMonotonic[]{ sw::MonotonicNanoseconds{}, sw::MonotonicNanoseconds{ -7 }, sw::MonotonicNanoseconds::min(), sw::MonotonicNanoseconds::max() };
    const sw::UnixMilliseconds     unixTime{ 1700000000123 };

    sw::Archive written;
    {
        sw::StateIO io( written );
        for ( sw::Duration duration : arrListDuration )
        {
            io.value( duration );
        }
        for ( sw::MonotonicNanoseconds time : arrListMonotonic )
        {
            io.value( time );
        }
        sw::UnixMilliseconds copy = unixTime;
        io.value( copy );
    }
    sw::Archive byHand;
    for ( const sw::Duration& duration : arrListDuration )
    {
        byHand << duration.toNanoseconds();
    }
    for ( const sw::MonotonicNanoseconds& time : arrListMonotonic )
    {
        byHand << time.count();
    }
    byHand << unixTime.count(); // 밀리초 틱 수 그대로다(나노초로 바꾸지 않는다)
    SW_REQUIRE_TRUE( written.getSize() == byHand.getSize() );
    SW_EXPECT_TRUE( Memory::compare( written.getData(), byHand.getData(), written.getSize() ) == 0 );

    sw::Archive reading( written.getData(), written.getSize() );
    sw::StateIO io( reading );
    for ( const sw::Duration& expected : arrListDuration )
    {
        sw::Duration restored = sw::Duration::fromSeconds( 1 );
        io.value( restored );
        SW_EXPECT_TRUE( restored == expected );
    }
    for ( const sw::MonotonicNanoseconds& expected : arrListMonotonic )
    {
        sw::MonotonicNanoseconds restored{ 1 };
        io.value( restored );
        SW_EXPECT_TRUE( restored == expected );
    }
    sw::UnixMilliseconds restoredUnix{};
    io.value( restoredUnix );
    SW_EXPECT_TRUE( restoredUnix == unixTime );
    io.end();
    SW_EXPECT_TRUE( io.isOk() );
}

namespace
{
    /** @brief 부르면 지는 단계입니다. 상태 형식의 판은 단계 수라, 0 이 아닌 판이 필요한 테스트가 이것으로 판을 만든다. */
    bool refuseUpgrade( sw::Archive&, sw::Archive& )
    {
        return false;
    }
    constexpr sw::FormatDescUpgradeFunction kArrOneStep[] = { &refuseUpgrade };
    constexpr sw::FormatDescUpgradeFunction kArrTwoStep[] = { &refuseUpgrade, &refuseUpgrade };

    /** @brief 임의의 판 @p version 을 적은 구간입니다. 상태 형식에는 숫자 판을 줄 수 없어 머리와 본문을 나눠 쓴다. */
    sw::Archive makeSection( uint32 version, int32 value )
    {
        sw::Archive body;
        body << value;
        sw::Archive outer;
        outer.writeFormatHeader( sw::FormatDesc{ "TEST", version } );
        outer.writeSection( body.getData(), body.getSize() );
        return outer;
    }

    /** @brief 입구를 시험하는 작은 상태입니다. 손으로 쓴 바이트와 견줘 칸 순서와 폭을 고정합니다. */
    struct StateIOTestState
    {
        SW_DECLARE_STATE_IO();

        sw::hashed_string  _name{};
        sw::vector<uint32> _listID{};
        int32              _level{ 1 };
        uint8              _bActive{ SW_FALSE };
        uint8              _type{ 0 };
    };

    enum class StateIOTestType : uint8
    {
        First,
        Last,
        Count,
    };

    void StateIOTestState::serializeState( sw::StateIO& io )
    {
        io.value( _name );
        io.list( _listID );
        io.value( _level );
        io.flag( _bActive );
        StateIOTestType type = static_cast<StateIOTestType>( _type );
        io.enumValue( type );
        _type = static_cast<uint8>( type );
        io.validate( 1 <= _level );
    }

    /** @brief 혼자면 아카이브 하나를 차지해 `end()` 를 부르고, 다른 상태의 칸으로도 실리는 상태입니다. */
    struct StateIOTestClosedState
    {
        SW_DECLARE_STATE_IO();

        int32 _value{ 0 };
    };

    struct StateIOTestPairState
    {
        SW_DECLARE_STATE_IO();

        StateIOTestClosedState _first{};
        StateIOTestClosedState _second{};
    };

    void StateIOTestClosedState::serializeState( sw::StateIO& io )
    {
        io.value( _value );
        io.end();
    }

    void StateIOTestPairState::serializeState( sw::StateIO& io )
    {
        io.value( _first );
        io.valueAtomic( _second );
        io.end();
    }

    struct StateUpgradeTestSteps
    {
        /** @brief 판 0 → 1: 체력을 int16 에서 int32 로 넓힌다. */
        static bool convertHealthToInt32( Archive& inOldBody, Archive& outNewBody )
        {
            int16 health = 0;
            inOldBody >> health;
            outNewBody << static_cast<int32>( health );
            return inOldBody.isOk();
        }
        /** @brief 판 1 → 2: 새 칸 속도를 데이터 규칙(1.5)으로 채운다. */
        static bool addSpeed( Archive& inOldBody, Archive& outNewBody )
        {
            int32 health = 0;
            inOldBody >> health;
            outNewBody << health << 1.5f;
            return inOldBody.isOk();
        }
    };

    /**
     * @brief 판 올림을 시험하는 상태입니다. 판 0: 체력 int16, 판 1: 체력 int32, 판 2: 체력 int32 + 속도 float32.
     * @details 판은 단계 수(2)다 — 판만 올리고 단계를 빠뜨린 선언은 쓸 수 없다.
     */
    struct StateUpgradeTestState
    {
        static constexpr FormatDescUpgradeFunction kArrStep[] = { &StateUpgradeTestSteps::convertHealthToInt32, &StateUpgradeTestSteps::addSpeed };
        static constexpr StateFormatDesc kStateFormat{ "TUPG", kArrStep };

        SW_DECLARE_STATE_IO();

        int32   _health{ 0 };
        float32 _speed{ 0.0f };
    };

    void StateUpgradeTestState::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.value( _health );
        io.value( _speed );
    }

    /** @brief 머리 없는 바깥 형식입니다 — 안쪽 상태가 올라가도 뒤 칸(`_tail`)이 그대로 읽혀야 한다. */
    struct StateUpgradeTestOuterState
    {
        SW_DECLARE_STATE_IO();

        StateUpgradeTestState _child{};
        int32                 _tail{ 0 };
    };

    void StateUpgradeTestOuterState::serializeState( StateIO& io )
    {
        io.value( _child );
        io.value( _tail );
    }
} // namespace

/**
 * @brief [StateIOTest] readExpectedSection 은 표와 버전이 모두 같을 때만 본문을 주고, 버전 · 표가 다르면 거절한다(옛 판을 새 판으로 읽지 않는다)
 */
SW_TEST_CASE( StateIOTest, ExpectedSectionRejectsOtherVersionOrTag )
{
    const sw::Archive written = makeSection( 2, 42 );

    sw::Archive same( written.getData(), written.getSize() );
    sw::Archive body;
    SW_REQUIRE_TRUE( StateIOTestAccess::readExpectedSection( same, sw::StateFormatDesc{ "TEST", kArrTwoStep }, body ) );
    int32 value = 0;
    body >> value;
    SW_EXPECT_EQUAL( 42, value );
    SW_EXPECT_EQUAL( size_t{ 0 }, same.getRemainingBytes() );

    SW_EXPECT_LOG( "FormatUpgrade.NewerThanSupported" );
    sw::Archive readAsOld( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( StateIOTestAccess::readExpectedSection( readAsOld, sw::StateFormatDesc{ "TEST", kArrOneStep }, body ) ); // 새 판을 옛 판으로 읽지 않는다
    sw::Archive otherTag( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( StateIOTestAccess::readExpectedSection( otherTag, sw::StateFormatDesc{ "OTHR", kArrTwoStep }, body ) );

    sw::Archive                              any( written.getData(), written.getSize() );
    const sw::optional<sw::StateIO::Section> section = sw::StateIO::readSection( any );
    SW_REQUIRE_TRUE( section.has_value() );
    SW_EXPECT_EQUAL( sw::ByteOrderCodec::makeFourCC( "TEST" ), section->_tag );
    SW_EXPECT_EQUAL( 2u, section->_version );
}

/**
 * @brief [StateIOTest] 결함: 빈 이름의 c_str() 가 "None" 이라 빈 이름이 "None" 이라는 이름으로 돌아왔다. 빈 이름과 이름이 그대로 왕복하는지 검증
 */
SW_TEST_CASE( StateIOTest, EmptyNameRoundTripsEmpty )
{
    sw::Archive written;
    sw::StateIO::writeName( written, sw::hashed_string{} );
    sw::StateIO::writeName( written, sw::hashed_string( "gunner" ) );
    SW_EXPECT_EQUAL( int64{ 4 + 4 + 6 }, static_cast<int64>( written.getSize() ) ); // 빈 이름은 길이 칸만

    sw::Archive       reading( written.getData(), written.getSize() );
    sw::hashed_string first( "x" );
    sw::hashed_string second;
    SW_REQUIRE_TRUE( sw::StateIO::readName( reading, first ) );
    SW_REQUIRE_TRUE( sw::StateIO::readName( reading, second ) );
    SW_EXPECT_TRUE( first.empty() );
    SW_EXPECT_TRUE( second == sw::hashed_string( "gunner" ) );
}

/**
 * @brief [StateIOTest] 결함: 안쪽 상태의 `end()` 가 뒤 칸을 남은 바이트로 보아 거절했다(복셀 몹 뒤에 수레). 바깥의 `end()` 와 혼자 읽을 때는 그대로 거절한다
 */
SW_TEST_CASE( StateIOTest, NestedStateEndAcceptsTheOuterBytes )
{
    StateIOTestPairState state;
    state._first._value  = 1;
    state._second._value = 2;
    sw::Archive written;
    state.writeState( written );

    sw::Archive          reading( written.getData(), written.getSize() );
    StateIOTestPairState restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 2, restored._second._value );

    sw::Archive            trailing( written.getData(), written.getSize() );
    StateIOTestClosedState alone;
    SW_EXPECT_FALSE( alone.readState( trailing ) );
}

/**
 * @brief [StateIOTest] 한 함수가 쓴 바이트가 손으로 놓은 칸 순서 · 폭과 같고, 다시 읽어 같은 상태가 된다
 */
SW_TEST_CASE( StateIOTest, WritesPropertiesInOrderAndRoundTrips )
{
    StateIOTestState state;
    state._name    = sw::hashed_string( "hero" );
    state._listID  = { 7u, 9u };
    state._level   = 3;
    state._bActive = SW_TRUE;
    state._type    = 1;
    sw::Archive written;
    state.writeState( written );

    sw::Archive byHand;
    sw::StateIO::writeName( byHand, state._name );
    byHand << static_cast<uint32>( 2 );
    byHand << static_cast<uint32>( 7 );
    byHand << static_cast<uint32>( 9 );
    byHand << int32{ 3 };
    byHand << uint8{ SW_TRUE };
    byHand << uint8{ 1 };
    SW_REQUIRE_TRUE( written.getSize() == byHand.getSize() );
    SW_EXPECT_TRUE( Memory::compare( written.getData(), byHand.getData(), written.getSize() ) == 0 );

    sw::Archive      reading( written.getData(), written.getSize() );
    StateIOTestState restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored._name == state._name );
    SW_EXPECT_EQUAL( size_t{ 2 }, restored._listID.size() );
    SW_EXPECT_EQUAL( 3, restored._level );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( restored._type ) );
}

/**
 * @brief [StateIOTest] 어느 칸에서 거절되든 읽기는 실패하고 상태는 그대로다(입구가 사본에 읽는다)
 */
SW_TEST_CASE( StateIOTest, RejectedReadLeavesStateUntouched )
{
    const auto readCrafted = []( int32 level, uint8 bActive, uint8 type, StateIOTestState& inoutState )
    {
        sw::Archive crafted;
        sw::StateIO::writeName( crafted, sw::hashed_string( "forged" ) );
        crafted << static_cast<uint32>( 0 );
        crafted << level;
        crafted << bActive;
        crafted << type;
        return sw::StateBytesTestUtil::readFrom( crafted, inoutState );
    };
    StateIOTestState state;
    state._name  = sw::hashed_string( "kept" );
    state._level = 5;
    SW_EXPECT_FALSE( readCrafted( 0, SW_TRUE, 1, state ) ); // 범위 검사
    SW_EXPECT_FALSE( readCrafted( 2, 2, 1, state ) );       // 깃발
    SW_EXPECT_FALSE( readCrafted( 2, SW_TRUE, 2, state ) ); // 열거
    SW_EXPECT_TRUE( state._name == sw::hashed_string( "kept" ) );
    SW_EXPECT_EQUAL( 5, state._level );
    SW_EXPECT_TRUE( readCrafted( 2, SW_TRUE, 1, state ) );
    SW_EXPECT_EQUAL( 2, state._level );
}

/**
 * @brief [StateIOTest] 구간은 표 · 판이 같을 때만 본문을 읽고, 본문이 남으면 거절한다
 */
SW_TEST_CASE( StateIOTest, SectionChecksTagVersionAndConsumption )
{
    constexpr sw::StateFormatDesc kFormat{ "TEST" };
    sw::Archive                   outer;
    {
        sw::StateIO io( outer );
        int32       value = 42;
        io.section( kFormat, [&value]( sw::StateIO& bodyIO )
        { bodyIO.value( value ); } );
    }
    {
        sw::Archive reading( outer.getData(), outer.getSize() );
        sw::StateIO io( reading );
        int32       value = 0;
        io.section( kFormat, [&value]( sw::StateIO& bodyIO )
        { bodyIO.value( value ); } );
        SW_EXPECT_TRUE( io.isOk() );
        SW_EXPECT_EQUAL( 42, value );
    }
    {
        SW_EXPECT_LOG( "FormatUpgrade.StepFailed" );
        sw::Archive reading( outer.getData(), outer.getSize() );
        sw::StateIO io( reading );
        io.section( sw::StateFormatDesc{ "TEST", kArrOneStep }, []( sw::StateIO& ) {} );
        SW_EXPECT_FALSE( io.isOk() ); // 다른 판 — 올리는 단계가 실패했다
    }
    {
        sw::Archive reading( outer.getData(), outer.getSize() );
        sw::StateIO io( reading );
        io.section( kFormat, []( sw::StateIO& ) {} );
        SW_EXPECT_FALSE( io.isOk() ); // 읽지 않은 본문이 남았다
    }
}

/** @brief [StateIOTest] 구간은 본문을 바깥 아카이브에 바로 쓰고, 바이트는 머리 뒤에 따로 쓴 본문을 `writeSection` 으로 붙인 것과 같다 */
SW_TEST_CASE( StateIOTest, SectionBytesAreHeaderThenLengthPrefixedBody )
{
    constexpr sw::StateFormatDesc kFormat{ "TEST" };
    sw::Archive                   body;
    body << int32{ 42 };
    sw::Archive expected;
    expected << uint32{ 7 };
    expected.writeFormatHeader( kFormat );
    expected.writeSection( body.getData(), body.getSize() );

    sw::Archive outer;
    outer << uint32{ 7 }; // 앞에 쓴 바이트가 있어도 길이 자리를 제 위치에 적는다
    sw::StateIO io( outer );
    int32       value = 42;
    io.section( kFormat, [&value]( sw::StateIO& bodyIO )
    { bodyIO.value( value ); } );
    SW_EXPECT_TRUE( io.isOk() );
    SW_EXPECT_TRUE( outer.releaseBytes() == expected.releaseBytes() );
}

/**
 * @brief [StateIOTest] 첫 판(0) 바이트를 머리가 단계 0 → 1 → 2 로 올려 읽는다 — 값이 맞고, 머리 없는 바깥 형식의 뒤 칸도 그대로 읽히며 아카이브는 끝까지 소비된다(감사 A-6)
 */
SW_TEST_CASE( StateIOTest, HeaderUpgradesOldVersionThroughTheChain )
{
    sw::Archive written;
    written.writeFormatHeader( sw::FormatDesc{ "TUPG" } );
    written << int16{ 7 };
    written << int32{ 99 }; // 바깥 형식의 뒤 칸

    sw::Archive                    reading( written.getData(), written.getSize() );
    StateUpgradeTestOuterState restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 7, restored._child._health );
    SW_EXPECT_NEAR( 1.5f, restored._child._speed, 1.0e-6f );
    SW_EXPECT_EQUAL( 99, restored._tail );
    SW_EXPECT_EQUAL( size_t{ 0 }, reading.getRemainingBytes() );
    SW_EXPECT_TRUE( reading.isOk() );

    // 올려 읽은 상태는 새 판으로 쓴다
    sw::Archive rewritten;
    restored.writeState( rewritten );
    sw::Archive                    again( rewritten.getData(), rewritten.getSize() );
    StateUpgradeTestOuterState reread;
    SW_REQUIRE_TRUE( reread.readState( again ) );
    SW_EXPECT_EQUAL( 7, reread._child._health );
    SW_EXPECT_EQUAL( 99, reread._tail );
}

/**
 * @brief [StateIOTest] 이 빌드보다 새 판(3)은 거절하고 상태는 그대로다. 지금 판(2)은 읽는다(단계가 빠진 상태 형식은 선언할 수 없다)
 */
SW_TEST_CASE( StateIOTest, HeaderRefusesNewerVersion )
{
    const auto readVersion = []( uint32 version, StateUpgradeTestState& inoutState )
    {
        sw::Archive crafted;
        crafted.writeFormatHeader( sw::FormatDesc{ "TUPG", version } );
        crafted << int32{ 3 } << 2.0f;
        return sw::StateBytesTestUtil::readFrom( crafted, inoutState );
    };
    StateUpgradeTestState state;
    state._health = 11;
    SW_EXPECT_LOG( "FormatUpgrade.NewerThanSupported" );
    SW_EXPECT_FALSE( readVersion( 3, state ) );
    SW_EXPECT_EQUAL( 11, state._health );
    SW_EXPECT_TRUE( readVersion( 2, state ) );
    SW_EXPECT_EQUAL( 3, state._health );
}

/**
 * @brief [StateIOTest] 자리가 정해진 옛 판 구간(`section` · `readExpectedSection`)도 같은 사슬로 올려 본문을 읽는다
 */
SW_TEST_CASE( StateIOTest, SectionUpgradesOldVersionThroughTheChain )
{
    sw::Archive body;
    body << int16{ 21 };
    sw::Archive outer;
    outer.writeFormatHeader( sw::StateFormatDesc{ "TUPG" } ); // 판 0 구간
    outer.writeSection( body.getData(), body.getSize() );

    sw::Archive reading( outer.getData(), outer.getSize() );
    sw::StateIO io( reading );
    int32       health = 0;
    float32     speed  = 0.0f;
    io.section( StateUpgradeTestState::kStateFormat, [&health, &speed]( sw::StateIO& bodyIO )
    {
        bodyIO.value( health );
        bodyIO.value( speed );
    } );
    SW_EXPECT_TRUE( io.isOk() );
    SW_EXPECT_EQUAL( 21, health );
    SW_EXPECT_NEAR( 1.5f, speed, 1.0e-6f );
    SW_EXPECT_EQUAL( size_t{ 0 }, reading.getRemainingBytes() );
}

/**
 * @brief [StateIOTest] 머리표가 다른 바이트(다른 형식, 머리 없는 바이트)는 판을 알 수 없다는 경고와 함께 거절하고 상태는 그대로다
 */
SW_TEST_CASE( StateIOTest, HeaderTagMismatchSaysTheVersionIsUnknown )
{
    SW_EXPECT_LOG( "StateIO.HeaderTagMismatch" );
    sw::Archive crafted;
    crafted << int16{ 7 } << int16{ 0 } << int32{ 3 } << 1.5f; // 머리표 없는 칸 — 표 자리에 체력이 놓였다
    sw::Archive               reading( crafted.getData(), crafted.getSize() );
    StateUpgradeTestState state;
    state._health = 11;
    SW_EXPECT_FALSE( state.readState( reading ) );
    SW_EXPECT_EQUAL( 11, state._health );
}

/**
 * @brief [StateIOTest] 틀린 개수는 읽은 만큼만 원소를 만든다 — 최소 바이트가 실제보다 작아 개수 검사를 지나도 남은 바이트에서 멈춘다
 */
SW_TEST_CASE( StateIOTest, ListGrowsOnlyAsItReads )
{
    constexpr uint32 kFakeCount = 64; // 최소 1 바이트로 세면 남은 64 바이트에 들어가지만 원소는 8 바이트다
    sw::Archive      archive;
    archive << kFakeCount;
    for ( uint32 index = 0; index < kFakeCount; ++index )
    {
        archive << uint8{ 1 };
    }
    sw::Archive        reading( archive.getData(), archive.getSize() );
    sw::StateIO        io( reading );
    sw::vector<uint64> listValue;
    io.list( listValue, 1, [&io]( uint64& value )
    { io.value( value ); } );
    SW_EXPECT_FALSE( io.isOk() );
    SW_EXPECT_EQUAL( size_t{ 9 }, listValue.size() ); // 8 개를 읽고 아홉째에서 모자라 멈췄다
}

/** @brief [StateIOTest] 크기를 적지 않은 목록은 기본값 원소를 써 본 크기로 개수를 거르고, 같은 칸으로 되읽는다 */
SW_TEST_CASE( StateIOTest, MeasuredListCountsBytesFromLayout )
{
    struct Entry
    {
        uint64              _id{ 0 };
        sw::vector<uint8>   _bytes;
    };
    const auto element = []( sw::StateIO& entryIO, Entry& entry )
    {
        entryIO.value( entry._id );
        entryIO.value( entry._bytes );
    };
    SW_EXPECT_EQUAL( uint32{ 12 }, sw::StateIO::measureElementBytes<Entry>( element ) ); // id 8 + 빈 바이트의 길이 칸 4

    sw::vector<Entry> listWritten{ Entry{ 7, { 1, 2, 3 } }, Entry{ 9, {} } };
    sw::Archive       archive;
    {
        sw::StateIO io( archive );
        io.list( listWritten, element );
    }
    sw::Archive       reading( archive.getData(), archive.getSize() );
    sw::StateIO       io( reading );
    sw::vector<Entry> listRead;
    io.list( listRead, element );
    SW_REQUIRE_TRUE( io.isOk() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRead.size() );
    SW_EXPECT_EQUAL( uint64{ 7 }, listRead[0]._id );
    SW_EXPECT_EQUAL( size_t{ 3 }, listRead[0]._bytes.size() );

    // 원소 12 바이트로 셈하면 남은 11 바이트에 하나도 담기지 않는다 — 할당 전에 거절한다
    sw::Archive crafted;
    crafted << uint32{ 1 };
    for ( uint32 index = 0; index < 11; ++index )
    {
        crafted << uint8{ 0 };
    }
    sw::Archive       craftedReading( crafted.getData(), crafted.getSize() );
    sw::StateIO       craftedIO( craftedReading );
    sw::vector<Entry> listCrafted;
    craftedIO.list( listCrafted, element );
    SW_EXPECT_FALSE( craftedIO.isOk() );
    SW_EXPECT_TRUE( listCrafted.empty() );
}

SW_TEST_FILE_END()
