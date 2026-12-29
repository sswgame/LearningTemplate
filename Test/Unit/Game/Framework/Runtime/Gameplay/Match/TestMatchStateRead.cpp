#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"

SW_TEST_FILE_BEGIN( TestMatchStateRead )

// MatchState 상태 읽기. 결함: 팀 −1 과 범위 밖 공격자 번호를 받아 `reportKill` 이 팀 · 참가자 목록 밖을 읽었다.

namespace
{
    /** @brief 팀 하나, 피해 기록 하나(자기 자신)인 참가자 하나의 `writeState` 바이트에서 팀 · 공격자 번호를 덮어써 읽습니다. */
    struct MatchStateReadTestUtil
    {
        // 리플렉션 본문 끝에서 센 칸 폭 — 참가자의 팀 뒤: 처치 · 죽음 · 도움 · 부활 비용(int32 넷) + 깃발 둘, 점수판 끝: 경과 · 단계 시작 걸음(uint64 둘) + 승리 팀(4) + 단계(열거 int64).
        static constexpr size_t kAfterTeamBytes      = sizeof( int32 ) * 4 + sizeof( uint8 ) * 2;
        static constexpr size_t kMatchTailBytes      = sizeof( uint64 ) * 2 + sizeof( int32 ) + sizeof( int64 );
        static constexpr size_t kAttackerToTimerBytes = sizeof( int32 ) + sizeof( float32 ); ///< 공격자, 시각(피해 기록 끝) — 뒤로 부활 타이머, 준 피해, 팀이 온다

        /** @brief 부활 타이머(`Countdown` 값 코덱)의 바이트 수입니다. 코덱 폭을 상수로 적지 않고 써서 잰다. */
        static size_t computeTimerBytes()
        {
            sw::Archive   archive;
            sw::StateIO   io( archive );
            sw::Countdown timer;
            io.value( timer );
            return static_cast<size_t>( archive.getSize() );
        }

        static bool readFixture( int32 team, int32 attacker )
        {
            sw::MatchState written;
            written.initialize( sw::MatchRules{}, sw::StepSeconds{ 0.1f } );
            written.addTeam( sw::hashed_string( "A" ) );
            const bool bAdded = written.addParticipant( 0, sw::hashed_string( "role" ) ).has_value();
            written.reportDamage( 0, 0, 1.0f );

            sw::vector<uint8> listBytes  = sw::StateBytesTestUtil::computeStateBytes( written );
            const size_t      teamAt     = sw::StateBytesTestUtil::computeReflectedBytes( written ) - kMatchTailBytes - kAfterTeamBytes - sizeof( int32 );
            const size_t      attackerAt = teamAt - sizeof( float32 ) - computeTimerBytes() - kAttackerToTimerBytes;
            // 바탕을 만들지 못하면 거짓 — 고치지 않은 값의 읽기(`readFixture( 0, 0 )`)가 참이어야 하므로 거기서 드러난다
            const bool bFixtureBuilt = bAdded && sw::StateBytesTestUtil::overwrite( listBytes, teamAt, team ) && sw::StateBytesTestUtil::overwrite( listBytes, attackerAt, attacker );
            if ( bFixtureBuilt == false )
                return false;

            sw::MatchState state;
            sw::Archive    reading( listBytes.data(), listBytes.size() );
            return state.readState( reading );
        }
    };
} // namespace

/**
 * @brief [MatchStateTest] 없는 팀 · 없는 공격자를 가리키는 바이트는 거절한다
 */
SW_TEST_CASE( MatchStateTest, ReadRefusesUnknownTeamAndAttacker )
{
    SW_EXPECT_TRUE( MatchStateReadTestUtil::readFixture( 0, 0 ) ); // 고치지 않은 값과 같다 — 아래 거절이 칸 값 때문임을 보인다
    SW_EXPECT_FALSE( MatchStateReadTestUtil::readFixture( -1, 0 ) );
    SW_EXPECT_FALSE( MatchStateReadTestUtil::readFixture( 1, 0 ) );
    SW_EXPECT_FALSE( MatchStateReadTestUtil::readFixture( 0, -1 ) );
    SW_EXPECT_FALSE( MatchStateReadTestUtil::readFixture( 0, 1 ) );
}

/**
 * @brief [MatchStateTest] 무승부와 없는 팀의 승리는 승리 팀이 없고, 저장 바이트(-1)를 다시 읽어도 무승부다
 */
SW_TEST_CASE( MatchStateTest, DrawHasNoWinningTeam )
{
    for ( const sw::optional<int32>& winner : { sw::optional<int32>{}, sw::optional<int32>( 5 ) } )
    {
        sw::MatchState state;
        state.initialize( sw::MatchRules{}, sw::StepSeconds{ 0.1f } );
        state.addTeam( sw::hashed_string( "A" ) );
        state.addTeam( sw::hashed_string( "B" ) );
        state.start();
        state.finishMatch( winner );
        SW_EXPECT_FALSE( state.getWinningTeam().has_value() );
        int32 endedCount = 0;
        for ( const sw::MatchState::Event& event : state.takeEvents() )
        {
            if ( event._type != sw::MatchState::Event::Type::MatchEnded )
                continue;
            ++endedCount;
            SW_EXPECT_FALSE( event._team.has_value() );
        }
        SW_EXPECT_EQUAL( 1, endedCount );

        const sw::vector<uint8> listBytes = sw::StateBytesTestUtil::computeStateBytes( state );
        sw::MatchState          restored;
        sw::Archive             reading( listBytes.data(), listBytes.size() );
        SW_REQUIRE_TRUE( restored.readState( reading ) );
        SW_EXPECT_FALSE( restored.getWinningTeam().has_value() );
    }

    sw::MatchState state;
    state.initialize( sw::MatchRules{}, sw::StepSeconds{ 0.1f } );
    state.addTeam( sw::hashed_string( "A" ) );
    state.addTeam( sw::hashed_string( "B" ) );
    state.start();
    state.finishMatch( 1 );
    SW_EXPECT_TRUE( state.getWinningTeam() == 1 );
    SW_EXPECT_EQUAL( 1, state.findTeam( 1 )->_placement );
}

/**
 * @brief [MatchStateTest] 끝난 판의 남은 시간은 끝난 때 값이다(제한 시간 전체로 되돌아가지 않는다)
 */
SW_TEST_CASE( MatchStateTest, RemainingStaysAfterMatchEnds )
{
    sw::MatchRules rules;
    rules._timeLimit = sw::Duration::fromSeconds( 10 );
    sw::MatchState state;
    state.initialize( rules, sw::StepSeconds{ 0.5f } );
    state.addTeam( sw::hashed_string( "A" ) );
    state.start();
    for ( int32 step = 0; step < 8; ++step )
    {
        state.update();
    }
    state.finishMatch( 0 );
    SW_EXPECT_NEAR( 6.0f, state.getRemaining(), 1.0e-4f );
}

SW_TEST_FILE_END()
