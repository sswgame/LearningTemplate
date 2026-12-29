#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionStageRun.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/CheckpointState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestActionStageRun )
using namespace sw;

namespace
{
    /** @struct ActionStageRunTestAccess @brief `ActionStageRun` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ActionStageRunTestAccess
    {
        static constexpr const utf8* kRestartStage = "restartStage";

        static void restartStage( ActionStageRun& self ) { test::ReflectedMethod<void()>::call( self, kRestartStage ); }
    };
} // namespace

// ActionStageRunTest — 스테이지 한 판: 시간 · 피격 · 수집 점수와 등급 경계, 체크포인트 순서, 죽으면 다시 놓이는 비밀, 게임 오버 뒤 멈춤, 깨진 상태 바이트 거절(스테이지 없는 진행 판 · 겹친 비밀 · 상태와 어긋난 결과).
// ActionPlatformerCatalogTest — 카탈로그 거절: 등급표 없음 · 가중치 0 · 겹친 이름 · 모르는 상태. 키트 Game_ActionPlatformer(nogpu).

namespace
{
    constexpr const utf8* kStageRunXML = R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading time="1" hits="1" collect="1"><Grade id="C" min="50"/><Grade id="S" min="90"/></Grading>
  <Stage id="s1" name="Roof" parTime="10" lives="2" hitTolerance="4" checkpoints="cp1,cp2" secrets="g1,g2"/>
  <Stage id="bare" name="Bare" parTime="10" lives="1" hitTolerance="1"/>
</ActionPlatformer>)";

    const sw::hashed_string kStage1{ "s1" };
    const sw::hashed_string kStageBare{ "bare" };
    const sw::hashed_string kCheckpoint1{ "cp1" };
    const sw::hashed_string kCheckpoint2{ "cp2" };
    const sw::hashed_string kSecret1{ "g1" };
    const sw::hashed_string kSecret2{ "g2" };
    const sw::hashed_string kGradeS{ "S" };
    const sw::hashed_string kGradeC{ "C" };

    constexpr float32 kStageTolerance = sw::MathUtil::kCoarseEpsilon;

    /** @brief 이번 판의 경과 시간(초)입니다(`_elapsed` 는 `PROPERTY( RuntimeState )` 칸). */
    float32 getElapsed( const sw::ActionStageRun& run ) { return sw::test::ReflectedFieldRead::read<float32>( run, "_elapsed" ); }

    struct ActionStageRunTestUtil
    {
        /**
         * @brief 체크포인트 기록(`CheckpointState`, 안쪽 반사 구조체 — 머리 없이 칸만)을 씁니다. −1 이면 지난 것이 없고, 그 밖은 그 순번의 기록 하나입니다(스테이지 `s1` 의 cp1 · cp2, 밖이면 목록에 없는 이름).
         * @details 바이트 모양은 정상 `writeState` 에서 머리만 떼어 가져온다 — 칸 배치가 바뀌어도 손 바이트가 따라간다. 체크포인트가 순번 int 하나였을 때의 손 바이트 자리다.
         */
        static void writeCheckpointBytes( sw::Archive& outArchive, int32 checkpointIndex )
        {
            sw::CheckpointState checkpoints;
            if ( checkpointIndex != -1 )
            {
                sw::CheckpointDef def;
                def._id    = checkpointIndex == 0 ? kCheckpoint1 : ( checkpointIndex == 1 ? kCheckpoint2 : sw::hashed_string( "elsewhere" ) );
                def._order = checkpointIndex;
                (void)checkpoints.activate( def, sw::float3{}, 0.0f );
            }
            sw::StateBytesTestUtil::appendBody( outArchive, checkpoints );
        }

        /**
         * @brief `ActionStageRun::writeState` 와 같은 모양의 바이트를 씁니다. 정상 경로로 만들 수 없는 판을 읽기에 넣을 때 씁니다.
         * @details 리플렉션 머리(타입 판 + 칸 배치 해시)는 정상 `writeState` 바이트에서 그대로 가져온다 — 손으로 짜면 머리가 달라 다른 이유로 거절되어 거짓 통과한다.
         */
        static void writeRunBytes( sw::Archive& outArchive, const sw::ActionPlatformerCatalog& catalog, const sw::hashed_string& stageID, sw::ActionStageState state, sw::MatchResult result,
                                   int32 checkpointIndex, const sw::vector<sw::hashed_string>& listCommitted, const sw::vector<sw::hashed_string>& listPending )
        {
            sw::StateBytesTestUtil::appendHeader( outArchive, sw::ActionStageRun{ catalog } );
            outArchive << static_cast<uint32>( listCommitted.size() ); // 비밀 두 목록은 리플렉션 칸의 맨 앞이다(선언 차례)
            for ( const sw::hashed_string& secretID : listCommitted )
            {
                sw::StateIO::writeName( outArchive, secretID );
            }
            outArchive << static_cast<uint32>( listPending.size() );
            for ( const sw::hashed_string& secretID : listPending )
            {
                sw::StateIO::writeName( outArchive, secretID );
            }
            outArchive << 1.0f;                    // 경과 시간
            outArchive << static_cast<int32>( 1 ); // 목숨
            writeCheckpointBytes( outArchive, checkpointIndex );
            outArchive << static_cast<int32>( 0 );     // 피격
            outArchive << static_cast<int32>( 0 );     // 죽은 수
            outArchive << static_cast<int64>( state ); // 리플렉션 열거는 int64 로 놓인다
            outArchive << static_cast<int64>( result );
            sw::StateIO::writeName( outArchive, stageID );
        }
    };
} // namespace

/**
 * @brief [ActionStageRunTest] 세 점수의 평균이 등급 경계(50)에 정확히 닿으면 그 등급이고, 못 미치면 맨 아래 등급으로 올려 주지 않고 등급이 없다
 */
SW_TEST_CASE( ActionStageRunTest, ScoreAveragesThreePartsAndGradeHasNoFallback )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun run{ catalog };
    SW_REQUIRE_TRUE( run.start( kStage1 ) );

    run.update( 20.0f ); // 기준 시간의 두 배 → 시간 점수 0.5
    SW_REQUIRE_TRUE( run.collectSecret( kSecret1 ) );
    SW_REQUIRE_TRUE( run.reachCheckpoint( kCheckpoint1 ) ); // 비밀 하나 확정 → 수집 점수 0.5
    run.recordHit();
    SW_EXPECT_EQUAL( kCheckpoint1, run.die() ); // 피격 1 + 죽음 1 = 2, 허용 4 → 피격 점수 0.5

    sw::ActionStageRun::Result result = run.computeResult();
    SW_EXPECT_NEAR( 0.5f, result._timeScore, kStageTolerance );
    SW_EXPECT_NEAR( 0.5f, result._hitScore, kStageTolerance );
    SW_EXPECT_NEAR( 0.5f, result._collectScore, kStageTolerance );
    SW_EXPECT_NEAR( 50.0f, result._score, kStageTolerance );
    SW_EXPECT_EQUAL( kGradeC, result._grade );
    SW_EXPECT_EQUAL( 1, result._hitCount );
    SW_EXPECT_EQUAL( 1, result._deathCount );

    run.recordHit(); // 피격 점수 0.25 → 41.67 점은 어떤 등급의 최소 점수에도 못 미친다
    result = run.computeResult();
    SW_EXPECT_NEAR( 125.0f / 3.0f, result._score, kStageTolerance );
    SW_EXPECT_TRUE( result._grade.empty() );
}

/**
 * @brief [ActionStageRunTest] 기준 시간에 정확히 깨면 시간 만점이고, 클리어가 지닌 비밀을 확정하며, 깬 뒤에는 시간도 행동도 멈춘다
 */
SW_TEST_CASE( ActionStageRunTest, ClearCommitsPendingSecretsAndFreezesTheRun )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun run{ catalog };
    SW_REQUIRE_TRUE( run.start( kStage1 ) );
    run.update( 10.0f );
    SW_REQUIRE_TRUE( run.collectSecret( kSecret1 ) );
    SW_REQUIRE_TRUE( run.collectSecret( kSecret2 ) );
    SW_EXPECT_EQUAL( 0, run.computeResult()._secretFound ); // 지닌 것은 아직 세지 않는다

    SW_REQUIRE_TRUE( run.clearStage() );
    SW_EXPECT_TRUE( run.getState() == sw::ActionStageState::Finished );
    SW_EXPECT_TRUE( run.getResult() == sw::MatchResult::Win );
    SW_EXPECT_EQUAL( 0, run.getSecretPendingCount() );
    const sw::ActionStageRun::Result result = run.computeResult();
    SW_EXPECT_EQUAL( 2, result._secretFound );
    SW_EXPECT_NEAR( 100.0f, result._score, kStageTolerance );
    SW_EXPECT_EQUAL( kGradeS, result._grade );

    run.update( 5.0f );
    run.recordHit();
    SW_EXPECT_NEAR( 10.0f, getElapsed( run ), kStageTolerance );
    SW_EXPECT_EQUAL( 0, run.computeResult()._hitCount );
    SW_EXPECT_FALSE( run.clearStage() );
    SW_EXPECT_FALSE( run.reachCheckpoint( kCheckpoint1 ) );
}

/**
 * @brief [ActionStageRunTest] 허용 수를 넘긴 피격은 점수를 음수로 만들지 않고, 비밀이 없는 스테이지는 수집 만점이며, 음수 시간은 흐르지 않는다
 */
SW_TEST_CASE( ActionStageRunTest, ScoresStayInsideTheirRange )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun run{ catalog };
    SW_REQUIRE_TRUE( run.start( kStageBare ) );
    run.update( -5.0f );
    run.update( 0.0f );
    SW_EXPECT_NEAR( 0.0f, getElapsed( run ), kStageTolerance );
    run.recordHit();
    run.recordHit();
    run.recordHit();
    const sw::ActionStageRun::Result result = run.computeResult();
    SW_EXPECT_NEAR( 0.0f, result._hitScore, kStageTolerance );
    SW_EXPECT_NEAR( 1.0f, result._collectScore, kStageTolerance );
    SW_EXPECT_EQUAL( 0, result._secretTotal );
    SW_EXPECT_NEAR( 200.0f / 3.0f, result._score, kStageTolerance );
}

/**
 * @brief [ActionStageRunTest] 체크포인트는 앞으로만 간다: 건너뛰어도 인정하고, 지난 것 · 같은 것 · 모르는 것은 거절하며 시작점이 그대로다
 */
SW_TEST_CASE( ActionStageRunTest, CheckpointsOnlyMoveForward )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun run{ catalog };
    SW_EXPECT_FALSE( run.reachCheckpoint( kCheckpoint1 ) ); // 시작 전
    SW_REQUIRE_TRUE( run.start( kStage1 ) );
    SW_EXPECT_EQUAL( -1, run.getCheckpointIndex() );

    SW_EXPECT_TRUE( run.reachCheckpoint( kCheckpoint2 ) );
    SW_EXPECT_EQUAL( 1, run.getCheckpointIndex() );
    SW_EXPECT_FALSE( run.reachCheckpoint( kCheckpoint1 ) );
    SW_EXPECT_FALSE( run.reachCheckpoint( kCheckpoint2 ) );
    SW_EXPECT_FALSE( run.reachCheckpoint( sw::hashed_string( "nowhere" ) ) );
    SW_EXPECT_EQUAL( 1, run.getCheckpointIndex() );
}

/**
 * @brief [ActionStageRunTest] 확정하지 못한 비밀은 죽으면 다시 놓여 또 주울 수 있고, 확정한 것 · 모르는 것 · 이미 지닌 것은 줍지 못한다
 */
SW_TEST_CASE( ActionStageRunTest, DeathReturnsOnlyUncommittedSecrets )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun run{ catalog };
    SW_REQUIRE_TRUE( run.start( kStage1 ) );
    SW_EXPECT_FALSE( run.collectSecret( sw::hashed_string( "unknown" ) ) );
    SW_REQUIRE_TRUE( run.collectSecret( kSecret1 ) );
    SW_EXPECT_FALSE( run.collectSecret( kSecret1 ) );
    SW_REQUIRE_TRUE( run.reachCheckpoint( kCheckpoint1 ) );
    SW_EXPECT_FALSE( run.collectSecret( kSecret1 ) ); // 확정한 것
    SW_REQUIRE_TRUE( run.collectSecret( kSecret2 ) );

    SW_EXPECT_EQUAL( kCheckpoint1, run.die() );
    SW_EXPECT_TRUE( run.getState() == sw::ActionStageState::Playing );
    SW_EXPECT_TRUE( run.isSecretFound( kSecret1 ) );
    SW_EXPECT_FALSE( run.isSecretFound( kSecret2 ) );
    SW_EXPECT_EQUAL( 1, run.getSecretCommittedCount() );
    SW_EXPECT_TRUE( run.collectSecret( kSecret2 ) );
}

/**
 * @brief [ActionStageRunTest] 마지막 목숨이 지면 게임 오버로 모든 행동이 멈추고, 다시 시작하면 모두 처음으로 돌아간다
 */
SW_TEST_CASE( ActionStageRunTest, GameOverStopsEverythingUntilRestart )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun run{ catalog };
    SW_REQUIRE_TRUE( run.start( kStage1 ) );
    run.update( 3.0f );
    SW_REQUIRE_TRUE( run.collectSecret( kSecret1 ) );
    SW_REQUIRE_TRUE( run.reachCheckpoint( kCheckpoint1 ) );

    SW_EXPECT_EQUAL( kCheckpoint1, run.die() );
    SW_EXPECT_EQUAL( 1, run.getLives() );
    SW_EXPECT_TRUE( run.die().empty() ); // 체크포인트가 있어도 게임 오버에는 돌아갈 곳이 없다
    SW_EXPECT_EQUAL( 0, run.getLives() );
    SW_EXPECT_TRUE( run.getState() == sw::ActionStageState::Finished );
    SW_EXPECT_TRUE( run.getResult() == sw::MatchResult::Lose );

    SW_EXPECT_TRUE( run.die().empty() );
    SW_EXPECT_EQUAL( 0, run.getLives() );
    SW_EXPECT_EQUAL( 2, run.computeResult()._deathCount );
    run.update( 1.0f );
    SW_EXPECT_NEAR( 3.0f, getElapsed( run ), kStageTolerance );
    SW_EXPECT_FALSE( run.collectSecret( kSecret2 ) );
    SW_EXPECT_FALSE( run.clearStage() );

    ActionStageRunTestAccess::restartStage( run );
    SW_EXPECT_TRUE( run.getState() == sw::ActionStageState::Playing );
    SW_EXPECT_TRUE( run.getResult() == sw::MatchResult::Ongoing );
    SW_EXPECT_EQUAL( 2, run.getLives() );
    SW_EXPECT_EQUAL( -1, run.getCheckpointIndex() );
    SW_EXPECT_EQUAL( 0, run.getSecretCommittedCount() );
    SW_EXPECT_NEAR( 0.0f, getElapsed( run ), kStageTolerance );
    SW_EXPECT_EQUAL( 0, run.computeResult()._deathCount );
}

/**
 * @brief [ActionStageRunTest] 모르는 스테이지 · 빈 카탈로그로는 시작하지 않고, 앞서 하던 판도 건드리지 않는다. 시작 전의 호출은 아무 일도 하지 않는다
 */
SW_TEST_CASE( ActionStageRunTest, StartRejectsUnknownStage )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun run{ catalog };
    ActionStageRunTestAccess::restartStage( run );
    SW_EXPECT_TRUE( run.getState() == sw::ActionStageState::NotStarted );
    SW_EXPECT_TRUE( run.die().empty() );
    SW_EXPECT_FALSE( run.collectSecret( kSecret1 ) );
    run.recordHit();
    SW_EXPECT_NEAR( 0.0f, run.computeResult()._score, kStageTolerance );

    SW_EXPECT_FALSE( run.start( sw::hashed_string( "nowhere" ) ) );
    SW_EXPECT_TRUE( run.getStage() == nullptr );

    SW_REQUIRE_TRUE( run.start( kStage1 ) );
    run.update( 2.0f );
    SW_EXPECT_FALSE( run.start( sw::hashed_string( "nowhere" ) ) );
    SW_EXPECT_NEAR( 2.0f, getElapsed( run ), kStageTolerance );
    SW_EXPECT_EQUAL( kStage1, run.getStage()->_id );
}

/**
 * @brief [ActionStageRunTest] 쓰고 읽은 판은 같은 점수를 내고, 확정한 비밀과 지닌 비밀을 구분해 이어 간다
 */
SW_TEST_CASE( ActionStageRunTest, StateRoundTripKeepsTheRun )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun original{ catalog };
    SW_REQUIRE_TRUE( original.start( kStage1 ) );
    original.update( 12.0f );
    original.recordHit();
    SW_REQUIRE_TRUE( original.collectSecret( kSecret1 ) );
    SW_REQUIRE_TRUE( original.reachCheckpoint( kCheckpoint2 ) );
    SW_REQUIRE_TRUE( original.collectSecret( kSecret2 ) );

    sw::Archive written;
    original.writeState( written );

    static_assert( std::is_default_constructible_v<sw::ActionStageRun> == false, "ActionStageRun 은 카탈로그와 함께만 만든다" );
    sw::ActionStageRun restored{ catalog };
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getState() == sw::ActionStageState::Playing );
    SW_EXPECT_EQUAL( 1, restored.getCheckpointIndex() );
    SW_EXPECT_EQUAL( 1, restored.getSecretCommittedCount() );
    SW_EXPECT_EQUAL( 1, restored.getSecretPendingCount() );
    SW_EXPECT_NEAR( original.computeResult()._score, restored.computeResult()._score, kStageTolerance );

    (void)restored.die();
    SW_EXPECT_TRUE( restored.isSecretFound( kSecret1 ) );
    SW_EXPECT_FALSE( restored.isSecretFound( kSecret2 ) );

    sw::ActionStageRun truncatedTarget{ catalog };
    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( truncatedTarget.readState( truncated ) );
    SW_EXPECT_TRUE( truncatedTarget.getState() == sw::ActionStageState::NotStarted );
}

/**
 * @brief [ActionStageRunTest] 결함: 스테이지 이름이 빈 채 진행 중인 판을 받아들였다 — 다음 행동이 빈 정의를 읽어 죽는다. 시작 전 판만 스테이지 없이 읽힌다
 */
SW_TEST_CASE( ActionStageRunTest, ReadRejectsARunningStateWithoutStage )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    struct RunPair
    {
        sw::ActionStageState _state;
        sw::MatchResult      _result;
    };
    const RunPair arrPair[] = {
        { sw::ActionStageState::Playing, sw::MatchResult::Ongoing},
        {sw::ActionStageState::Finished,     sw::MatchResult::Win},
        {sw::ActionStageState::Finished,    sw::MatchResult::Lose}
    };
    for ( const RunPair& pair : arrPair )
    {
        sw::Archive written;
        ActionStageRunTestUtil::writeRunBytes( written, catalog, sw::hashed_string{}, pair._state, pair._result, -1, {}, {} );
        sw::ActionStageRun target{ catalog };
        sw::Archive reading( written.getData(), written.getSize() );
        SW_EXPECT_FALSE( target.readState( reading ) );
        SW_EXPECT_TRUE( target.getState() == sw::ActionStageState::NotStarted );
    }

    sw::Archive written;
    ActionStageRunTestUtil::writeRunBytes( written, catalog, sw::hashed_string{}, sw::ActionStageState::NotStarted, sw::MatchResult::Ongoing, -1, {}, {} );
    sw::ActionStageRun target{ catalog };
    sw::Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( target.readState( reading ) );
}

/**
 * @brief [ActionStageRunTest] 결함: 같은 비밀이 두 번 든 바이트를 받아들여 수집 점수가 1 을 넘었다. 겹침 · 남의 비밀 · 범위 밖 체크포인트 · 모르는 스테이지 · 모르는 판 상태를 거절하고 판은 그대로다
 */
SW_TEST_CASE( ActionStageRunTest, ReadRejectsInconsistentBytes )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    sw::ActionStageRun target{ catalog };
    SW_REQUIRE_TRUE( target.start( kStage1 ) );
    target.update( 4.0f );

    const auto expectRejected = [&target]( const sw::Archive& written )
    {
        sw::Archive reading( written.getData(), written.getSize() );
        SW_EXPECT_FALSE( target.readState( reading ) );
        SW_EXPECT_NEAR( 4.0f, getElapsed( target ), kStageTolerance );
        SW_EXPECT_EQUAL( 0, target.getSecretCommittedCount() );
    };

    // 대조: 같은 도우미로 짠 맞는 판은 읽힌다(아래 거절이 바이트 모양 탓이 아님을 본다).
    sw::Archive consistent;
    ActionStageRunTestUtil::writeRunBytes( consistent, catalog, kStage1, sw::ActionStageState::Playing, sw::MatchResult::Ongoing, -1, { kSecret1 }, { kSecret2 } );
    sw::ActionStageRun consistentTarget{ catalog };
    sw::Archive consistentReading( consistent.getData(), consistent.getSize() );
    SW_EXPECT_TRUE( consistentTarget.readState( consistentReading ) );

    sw::Archive twiceCommitted;
    ActionStageRunTestUtil::writeRunBytes( twiceCommitted, catalog, kStage1, sw::ActionStageState::Playing, sw::MatchResult::Ongoing, -1, { kSecret1, kSecret1 }, {} );
    expectRejected( twiceCommitted );

    sw::Archive inBothLists;
    ActionStageRunTestUtil::writeRunBytes( inBothLists, catalog, kStage1, sw::ActionStageState::Playing, sw::MatchResult::Ongoing, -1, { kSecret1 }, { kSecret1 } );
    expectRejected( inBothLists );

    sw::Archive foreignSecret;
    ActionStageRunTestUtil::writeRunBytes( foreignSecret, catalog, kStage1, sw::ActionStageState::Playing, sw::MatchResult::Ongoing, -1, { sw::hashed_string( "other" ) }, {} );
    expectRejected( foreignSecret );

    sw::Archive checkpointOutOfRange;
    ActionStageRunTestUtil::writeRunBytes( checkpointOutOfRange, catalog, kStage1, sw::ActionStageState::Playing, sw::MatchResult::Ongoing, 2, {}, {} );
    expectRejected( checkpointOutOfRange );

    sw::Archive checkpointBelowStart;
    ActionStageRunTestUtil::writeRunBytes( checkpointBelowStart, catalog, kStage1, sw::ActionStageState::Playing, sw::MatchResult::Ongoing, -2, {}, {} );
    expectRejected( checkpointBelowStart );

    sw::Archive unknownStage;
    ActionStageRunTestUtil::writeRunBytes( unknownStage, catalog, sw::hashed_string( "nowhere" ), sw::ActionStageState::Playing, sw::MatchResult::Ongoing, -1, {}, {} );
    expectRejected( unknownStage );

    sw::Archive unknownState;
    ActionStageRunTestUtil::writeRunBytes( unknownState, catalog, kStage1, static_cast<sw::ActionStageState>( 200 ), sw::MatchResult::Ongoing, -1, {}, {} );
    expectRejected( unknownState );
}

/**
 * @brief [ActionStageRunTest] 진행 상태와 결과가 어긋난 바이트(끝나지 않은 판의 결과 · 결과 없이 끝난 판 · 이 판에 없는 결과)를 거절하고, 깨고 끝난 판은 읽는다
 */
SW_TEST_CASE( ActionStageRunTest, ReadRejectsResultThatDisagreesWithState )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );

    const auto readRun = [&catalog]( sw::ActionStageState state, sw::MatchResult result )
    {
        sw::Archive written;
        ActionStageRunTestUtil::writeRunBytes( written, catalog, kStage1, state, result, -1, {}, {} );
        sw::ActionStageRun target{ catalog };
        return sw::StateBytesTestUtil::readFrom( written, target );
    };

    SW_EXPECT_TRUE( readRun( sw::ActionStageState::Finished, sw::MatchResult::Win ) );
    SW_EXPECT_TRUE( readRun( sw::ActionStageState::Finished, sw::MatchResult::Lose ) );
    SW_EXPECT_FALSE( readRun( sw::ActionStageState::Playing, sw::MatchResult::Win ) );
    SW_EXPECT_FALSE( readRun( sw::ActionStageState::NotStarted, sw::MatchResult::Lose ) );
    SW_EXPECT_FALSE( readRun( sw::ActionStageState::Finished, sw::MatchResult::Ongoing ) );
    SW_EXPECT_FALSE( readRun( sw::ActionStageState::Finished, sw::MatchResult::Draw ) );
}

/**
 * @brief [ActionPlatformerCatalogTest] 등급표가 없거나 비었거나 가중치가 모두 0 이면 읽기가 실패하고, 등급은 닿은 문턱 가운데 가장 높은 것이다
 */
SW_TEST_CASE( ActionPlatformerCatalogTest, GradingIsRequired )
{
    SW_EXPECT_LOG( "ActionPlatformerCatalog.NeedsGradingLeastOne" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.GradingWeightsTimeHits" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.GradingNeedsLeastOne" );

    sw::ActionPlatformerCatalog noGrading;
    SW_EXPECT_FALSE( noGrading.loadFromDetachedText( R"(<ActionPlatformer><Stage id="a" name="a"/></ActionPlatformer>)", "noGrading" ) );
    sw::ActionPlatformerCatalog zeroWeights;
    SW_EXPECT_FALSE( zeroWeights.loadFromDetachedText( R"(<ActionPlatformer><Grading time="0" hits="0" collect="0"><Grade id="S" min="1"/></Grading></ActionPlatformer>)", "zeroWeights" ) );
    sw::ActionPlatformerCatalog emptyGrading;
    SW_EXPECT_FALSE( emptyGrading.loadFromDetachedText( R"(<ActionPlatformer><Grading/></ActionPlatformer>)", "emptyGrading" ) );

    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kStageRunXML, "ActionStageRunTest" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), catalog.getGrading()._listGrade.size() );
    const sw::GradeThreshold* pTop = sw::GradeThreshold::find( catalog.getGrading()._listGrade, 100.0f );
    SW_REQUIRE_TRUE( pTop != nullptr );
    SW_EXPECT_EQUAL( kGradeS, pTop->_grade );
    SW_EXPECT_TRUE( sw::GradeThreshold::find( catalog.getGrading()._listGrade, -1.0f ) == nullptr );
}

/**
 * @brief [ActionPlatformerCatalogTest] 결함: 겹친 비밀(다 모아도 만점이 못 된다) · 겹친 체크포인트 · 겹친 상태 id 를 말없이 받았다. 원소마다 오류를 남기고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( ActionPlatformerCatalogTest, DuplicateNamesAreRejected )
{
    SW_EXPECT_LOG( "ActionPlatformerCatalog.StageDuplicateName" );
    SW_EXPECT_LOG( "AIPatternDef.DuplicateState" );

    sw::ActionPlatformerCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
  <Stage id="twoSecrets" name="a" secrets="g,g"/>
  <Stage id="twoCheckpoints" name="b" checkpoints="c,d,c"/>
  <Stage id="fine" name="c" checkpoints="c,d" secrets="c,d"/>
  <Pattern id="twoStates" start="a"><State id="a"/><State id="a"/></Pattern>
  <Pattern id="finePattern" start="a"><State id="a"/></Pattern>
</ActionPlatformer>)",
                                                   "duplicates" ) );
    SW_EXPECT_TRUE( catalog.findStage( sw::hashed_string( "fine" ) ) == nullptr );
    SW_EXPECT_TRUE( catalog.findPattern( sw::hashed_string( "finePattern" ) ) == nullptr );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
  <Stage id="fine" name="c" checkpoints="c,d" secrets="c,d"/>
</ActionPlatformer>)",
                                                   "fine" ) );
    SW_EXPECT_TRUE( catalog.findStage( sw::hashed_string( "fine" ) ) != nullptr ); // 비밀과 체크포인트는 이름 공간이 다르다
}

/**
 * @brief [ActionPlatformerCatalogTest] 모르는 원소(기술 표로 옮긴 `<Combo>` 도)는 오류를 남기고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( ActionPlatformerCatalogTest, BrokenElementsAreSkipped )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );

    sw::ActionPlatformerCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
  <Combo id="moved" moves="a"/>
  <Pattern id="fine" start="a"><State id="a"/></Pattern>
  <Mystery/>
</ActionPlatformer>)",
                                                   "broken" ) );
    SW_EXPECT_TRUE( catalog.findPattern( sw::hashed_string( "fine" ) ) == nullptr );
}

/**
 * @brief [ActionPlatformerCatalogTest] 상태 없는 패턴, 모르는 시작 상태 · 이어지는 상태(다음 · 가까이 · 맞음)는 참조 표가 하나마다 알리고 카탈로그 전체를 읽지 않는다(쿠킹도 같은 표로 실패한다)
 * @details 예전에는 그 패턴만 버리고 읽기가 성공해 쿠킹을 통과했다. 다른 패턴의 같은 이름 상태는 이어질 곳이 아니다(같은 패턴 안).
 */
SW_TEST_CASE( ActionPlatformerCatalogTest, DanglingTransitionsFailTheLoad )
{
    SW_EXPECT_LOG( "AIPatternDef.NoState" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );

    sw::ActionPlatformerCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
  <Pattern id="noState" start="a"/>
  <Pattern id="other" start="ghost"><State id="ghost"/></Pattern>
  <Pattern id="badStart" start="ghost"><State id="a"/></Pattern>
  <Pattern id="badNext" start="a"><State id="a" next="ghost"/></Pattern>
  <Pattern id="badNear" start="a"><State id="a" onNear="ghost"/></Pattern>
  <Pattern id="badHit" start="a"><State id="a" onHit="ghost"/></Pattern>
  <Pattern id="badBoth" start="a"><State id="a" next="a" onHit="nowhere"/></Pattern>
</ActionPlatformer>)",
                                                   "dangling" ) );
}

SW_TEST_FILE_END()
