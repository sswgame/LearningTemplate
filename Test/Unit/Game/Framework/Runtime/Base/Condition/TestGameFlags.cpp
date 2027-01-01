// GameFlagsTest — 월드 플래그와 조건식: 값 · 지우기 · 리비전, 조건식 문법(우선순위 · 괄호 · 비교 · 오류), 저장 순서와 복원(nogpu).
#include "pch.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestStateSamples.h"
#include "Unit/Game/Framework/Runtime/Base/Condition/GameFlagsTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestGameFlags )

using namespace sw;

namespace
{
    /** @struct GameActionCallTestAccess @brief `GameActionCall` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameActionCallTestAccess
    {
        static constexpr const utf8* kTryCompileText = "tryCompileText";

        static expected<void> tryCompileText( string_view text, GameActionCall& outCall ) { return test::ReflectedMethod<expected<void>( string_view, GameActionCall& )>::callStatic<GameActionCall>( kTryCompileText, text, outCall ); }
    };

    struct XTestUtil
    {
        /** @brief 비공개 `GameFlags::clearLifetime` 을 부릅니다 — 제품 코드는 판의 끝(`WorldSubsystem::endRun`)으로만 지운다. */
        static int32 clearLifetime( GameFlags& flags, FlagLifetime lifetime ) { return test::ReflectedMethod<int32( FlagLifetime )>::call( flags, "clearLifetime", lifetime ); }

        /** @brief 시험 식이 읽는 플래그를 선언합니다. `unknown` 은 선언했지만 켜지 않은 플래그다. */
        static void declareFlags() { test::TestRunner::declareTestFlags( { "hasKey", "count", "goal", "ns:name.part_1", "unknown", "a" } ); }

        /** @brief 글을 컴파일해 @p flags 로 평가합니다. 틀린 글이면 false 입니다. */
        static bool check( const GameFlags& flags, string_view text )
        {
            declareFlags();
            ConditionExpr expr;
            return ConditionExpr::compile( text, "test", expr, GameFlags::makeNameResolver() ) && flags.evaluate( expr );
        }
    };

    /** @brief 상태 칸 전수 테스트의 견본입니다. 빈 플래그의 바이트는 수 칸뿐이라 뒤집으면 없는 항목을 읽어, 플래그 하나를 켠다. 표마다 받는 범위가 달라 그 표의 범위로 선언한다. */
    void fillGameFlagsSample( void* pValue )
    {
        GameFlags&     flags = *static_cast<GameFlags*>( pValue );
        const FlagName name  = flags.supportsScope( FlagScope::World ) ? test::TestRunner::declareTestFlag( "Test.StateSample.Flag" )
                                                                       : test::TestRunner::declareTestFlag( "Test.StateSample.PartyFlag", FlagLifetime::Permanent, FlagScope::Party );
        flags.setFlag( name, 1 );
    }

    SW_TEST_STATE_SAMPLE( GameFlags, "GameFlags", &fillGameFlagsSample );
} // namespace

/** @brief [GameFlagsTest] 값 0 은 없는 것이다. 리비전은 값이 실제로 바뀔 때만 오른다. 더하기는 int32 범위에서 멈춘다 */
SW_TEST_CASE( GameFlagsTest, ValuesAndRevision )
{
    const FlagName door  = test::TestRunner::declareTestFlag( "door" );
    const FlagName big   = test::TestRunner::declareTestFlag( "big" );
    const FlagName small = test::TestRunner::declareTestFlag( "small" );

    GameFlags flags;
    flags.setFlag( door );
    SW_EXPECT_EQUAL( 1, flags.getFlag( door ) );
    const uint32 revision = flags.getRevision();
    flags.setFlag( door, 1 );
    SW_EXPECT_EQUAL( revision, flags.getRevision() );

    SW_EXPECT_EQUAL( 4, flags.addFlag( door, 3 ) );
    SW_EXPECT_EQUAL( 0, flags.addFlag( door, -4 ) );
    SW_EXPECT_FALSE( flags.hasFlag( door ) );
    SW_EXPECT_EQUAL( size_t( 0 ), flags.getCount() );
    SW_EXPECT_FALSE( flags.clearFlag( door ) );

    flags.setFlag( FlagName{}, 5 ); // 이름 없는 값은 받지 않는다
    SW_EXPECT_EQUAL( size_t( 0 ), flags.getCount() );

    flags.setFlag( big, std::numeric_limits<int32>::max() );
    SW_EXPECT_EQUAL( std::numeric_limits<int32>::max(), flags.addFlag( big, 10 ) );
    flags.setFlag( small, std::numeric_limits<int32>::min() );
    SW_EXPECT_EQUAL( std::numeric_limits<int32>::min(), flags.addFlag( small, -10 ) );

    flags.clear();
    SW_EXPECT_EQUAL( size_t( 0 ), flags.getCount() );
}

/** @brief [GameFlagsTest] 조건식: 빈 식은 참, `&&` 가 `||` 보다 먼저, 괄호와 `!`, 비교의 오른쪽은 정수나 플래그, 음수와 공백 */
SW_TEST_CASE( GameFlagsTest, ConditionGrammar )
{
    GameFlags flags;
    flags.setFlag( test::TestRunner::declareTestFlag( "hasKey" ) );
    flags.setFlag( test::TestRunner::declareTestFlag( "count" ), 3 );
    flags.setFlag( test::TestRunner::declareTestFlag( "goal" ), 3 );
    flags.setFlag( test::TestRunner::declareTestFlag( "ns:name.part_1" ), -2 );

    SW_EXPECT_TRUE( XTestUtil::check( flags, "" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, " \t\r\n" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "hasKey" ) );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "unknown" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "!unknown" ) );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "!!unknown" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "1" ) );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "0" ) );

    SW_EXPECT_TRUE( XTestUtil::check( flags, "hasKey || unknown && unknown" ) ); // && 먼저
    SW_EXPECT_FALSE( XTestUtil::check( flags, "( hasKey || unknown ) && unknown" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "!( unknown && hasKey )" ) );

    SW_EXPECT_TRUE( XTestUtil::check( flags, "count>=3" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "count >= goal" ) );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "count>3" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "count<=3" ) );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "count<3" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "count==goal" ) );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "count!=goal" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "ns:name.part_1==-2" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "-1<0" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "!count==0" ) ); // `!` 뒤는 비교 하나다
}

/** @brief [GameFlagsTest] 잘못된 식은 읽기 오류다 - 짝 없는 괄호 · 빠진 피연산자 · 남은 글 · 큰 수 · 숫자로 시작한 이름 */
SW_TEST_CASE( GameFlagsTest, InvalidConditionsFailToCompile )
{
    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    for ( const utf8* pBad : { "(a", "a)", "a &&", "|| a", "a >", "> 1", "a b", "()", "-", "-a", "3a", "99999999999", "a = 1", "a & a", "!" } )
    {
        ConditionExpr expr;
        SW_EXPECT_FALSE( ConditionExpr::compile( pBad, "test", expr, GameFlags::makeNameResolver() ) );
    }
}

/** @brief [GameFlagsTest] 그냥 이름도 `flag( … )` 호출도 선언된 플래그만 읽는다. 오타는 플래그 0 이 아니라 읽기 오류다. 호출의 인자는 칸 형식(`FlagName`)이 대조하므로 이름 표 없는 식(`none`)도 같다 */
SW_TEST_CASE( GameFlagsTest, BareNamesMustBeDeclared )
{
    GameFlags flags;
    flags.setFlag( test::TestRunner::declareTestFlag( "hasKey" ) );

    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "!hasKye" ) ); // 오타를 0 으로 읽으면 참이 된다
    SW_EXPECT_FALSE( XTestUtil::check( flags, "other" ) );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "hasKey && flag(other)" ) );
    SW_EXPECT_FALSE( XTestUtil::check( flags, "!flag(hasKye)" ) );
    SW_EXPECT_TRUE( XTestUtil::check( flags, "flag(hasKey) && !flag(unknown)" ) );

    ConditionExpr expr;
    SW_EXPECT_FALSE( ConditionExpr::tryCompile( "hasKey", expr, ConditionNameResolver::none() ).has_value() );
    SW_EXPECT_TRUE( ConditionExpr::tryCompile( "flag(hasKey)", expr, ConditionNameResolver::none() ).has_value() );
    SW_EXPECT_FALSE( ConditionExpr::tryCompile( "flag(other)", expr, ConditionNameResolver::none() ).has_value() );
}

/** @brief [GameFlagsTest] `tag( … )` 의 인자는 태그 등록 표에 선언된 태그다. 오타는 빈 태그(늘 거짓)가 아니라 컴파일 오류다 — 선언 칸이 없는 실행기(`none`)도 같다 */
SW_TEST_CASE( GameFlagsTest, TagCallNeedsDeclaredTag )
{
    ConditionExpr expr;
    SW_EXPECT_TRUE( ConditionExpr::tryCompile( "tag(Ammo.Rifle)", expr, ConditionNameResolver::none() ).has_value() );
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" );
    SW_EXPECT_FALSE( ConditionExpr::tryCompile( "tag(Ammo.Arow)", expr, ConditionNameResolver::none() ).has_value() );
    SW_EXPECT_FALSE( ConditionExpr::tryCompile( "!tag(Ammo.Arow)", expr, GameFlags::makeNameResolver() ).has_value() );
}

/** @brief [GameFlagsTest] `chance( … )` 는 0 ~ 1 만 받는다 — 백분율로 적은 `chance(50)` 이 늘 참인 조건, `chance(-1)` 이 늘 거짓인 조건으로 컴파일되지 않는다 */
SW_TEST_CASE( GameFlagsTest, ChanceOutsideUnitRangeFailsToCompile )
{
    ConditionExpr expr;
    SW_EXPECT_TRUE( ConditionExpr::tryCompile( "chance(0)", expr, ConditionNameResolver::none() ).has_value() );
    SW_EXPECT_TRUE( ConditionExpr::tryCompile( "chance(1)", expr, ConditionNameResolver::none() ).has_value() );
    SW_EXPECT_FALSE( ConditionExpr::tryCompile( "chance(50)", expr, ConditionNameResolver::none() ).has_value() );
    SW_EXPECT_FALSE( ConditionExpr::tryCompile( "chance(-1)", expr, ConditionNameResolver::none() ).has_value() );
}

/** @brief [GameFlagsTest] 쓰는 동작(`flag.set` · `flag.add`)도 읽는 조건식처럼 선언된 플래그만 받는다(칸이 `FlagName`). 오타를 쓰면 아무 조건도 읽지 않는 플래그가 켜진다 */
SW_TEST_CASE( GameFlagsTest, WriteActionsNeedDeclaredFlag )
{
    XTestUtil::declareFlags();
    GameActionCall call;
    SW_EXPECT_TRUE( GameActionCallTestAccess::tryCompileText( "flag.set(hasKey)", call ).has_value() );
    SW_EXPECT_TRUE( GameActionCallTestAccess::tryCompileText( "flag.add(flag=count, delta=2)", call ).has_value() );
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" );
    SW_EXPECT_FALSE( GameActionCallTestAccess::tryCompileText( "flag.set(hasKye)", call ).has_value() );
    SW_EXPECT_FALSE( call.isValid() );
    SW_EXPECT_FALSE( GameActionCallTestAccess::tryCompileText( "flag.add(hasKye, 1)", call ).has_value() );
}

/** @brief [GameFlagsTest] 저장: 넣은 순서와 상관없이 같은 바이트이고 되돌아온다. 깨진 바이트는 거절하고 상태를 두며, 복원은 0 과 빈 이름을 버린다 */
SW_TEST_CASE( GameFlagsTest, StateIsCanonical )
{
    const FlagName alpha = test::TestRunner::declareTestFlag( "alpha" );
    const FlagName beta  = test::TestRunner::declareTestFlag( "beta" );
    const FlagName stale = test::TestRunner::declareTestFlag( "stale" );
    const FlagName kept  = test::TestRunner::declareTestFlag( "kept" );

    GameFlags first;
    first.setFlag( beta, 2 );
    first.setFlag( alpha, 1 );
    GameFlags second;
    second.setFlag( alpha, 1 );
    second.setFlag( beta, 2 );

    vector<GameFlagEntry> listEntry;
    first.fillEntries( listEntry );
    SW_REQUIRE_EQUAL( size_t( 2 ), listEntry.size() );
    SW_EXPECT_TRUE( listEntry[0]._name == alpha );

    Archive firstBytes;
    first.writeState( firstBytes );
    Archive secondBytes;
    second.writeState( secondBytes );
    SW_REQUIRE_EQUAL( firstBytes.getSize(), secondBytes.getSize() );
    for ( size_t index = 0; index < firstBytes.getSize(); ++index )
    {
        SW_REQUIRE_EQUAL( firstBytes.getData()[index], secondBytes.getData()[index] );
    }

    GameFlags restored;
    restored.setFlag( stale );
    Archive reading( firstBytes.getData(), firstBytes.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 2, restored.getFlag( beta ) );
    SW_EXPECT_FALSE( restored.hasFlag( stale ) );

    Archive truncated( firstBytes.getData(), firstBytes.getSize() - 1 );
    SW_EXPECT_FALSE( restored.readState( truncated ) );
    SW_EXPECT_EQUAL( 2, restored.getFlag( beta ) );

    GameFlagsTestAccess::restoreEntries( restored, {
                                                       GameFlagEntry{                                       kept, 7},
                                                       GameFlagEntry{test::TestRunner::declareTestFlag( "zero" ), 0},
                                                       GameFlagEntry{                                 FlagName{}, 5}
    } );
    SW_EXPECT_EQUAL( size_t( 1 ), restored.getCount() );
    SW_EXPECT_EQUAL( 7, restored.getFlag( kept ) );
}

/** @brief [GameFlagsTest] 상태는 표 철자로 싣는다 — 쓴 뒤 표에서 빠진 플래그(꺼진 모드가 선언한 것)는 그 칸만 경고하고 버리고, 나머지 플래그는 읽는다 */
SW_TEST_CASE( GameFlagsTest, StateDropsOnlyTheUndeclaredFlag )
{
    const FlagName gone = test::TestRunner::declareTestFlag( "gameFlagsTest.gone" );
    const FlagName kept = test::TestRunner::declareTestFlag( "gameFlagsTest.kept" );
    GameFlags      written;
    written.setFlag( gone, 3 );
    written.setFlag( kept, 5 );
    Archive bytes;
    written.writeState( bytes );
    SW_REQUIRE_TRUE( FlagRegistry::remove( gone ).has_value() );

    SW_EXPECT_LOG( "GameFlags.SavedFlagUndeclared" );
    GameFlags restored;
    Archive   reading( bytes.getData(), bytes.getSize() );
    SW_EXPECT_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( size_t( 1 ), restored.getCount() );
    SW_EXPECT_EQUAL( 5, restored.getFlag( kept ) );
}

/** @brief [GameFlagsTest] 표는 자기 범위의 플래그만 받는다 — 다른 범위의 플래그는 오류를 남기고 넣지 않는다. 플레이어의 표만 파티 플래그도 받는다(파티가 없는 플레이어의 몫) */
SW_TEST_CASE( GameFlagsTest, TableRefusesFlagsOfAnotherScope )
{
    const FlagName world  = test::TestRunner::declareTestFlag( "gameFlagsTest.scope.world" );
    const FlagName party  = test::TestRunner::declareTestFlag( "gameFlagsTest.scope.party", FlagLifetime::Permanent, FlagScope::Party );
    const FlagName player = test::TestRunner::declareTestFlag( "gameFlagsTest.scope.player", FlagLifetime::Permanent, FlagScope::Player );
    GameFlags      worldFlags;
    GameFlags      partyFlags{ FlagScope::Party };
    GameFlags      playerFlags{ FlagScope::Player };

    SW_EXPECT_LOG( "GameFlags.ScopeMismatch" );
    for ( GameFlags* const pFlags : { &worldFlags, &partyFlags, &playerFlags } )
    {
        for ( const FlagName& flag : { world, party, player } )
        {
            pFlags->setFlag( flag, 2 );
        }
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, worldFlags.getCount() );
    SW_EXPECT_EQUAL( 2, worldFlags.getFlag( world ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, partyFlags.getCount() );
    SW_EXPECT_EQUAL( 2, partyFlags.getFlag( party ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, playerFlags.getCount() );
    SW_EXPECT_FALSE( playerFlags.hasFlag( world ) );

    SW_EXPECT_EQUAL( 0, worldFlags.addFlag( player, 3 ) );
    SW_EXPECT_EQUAL( 2, playerFlags.findDeclaredFlag( "gameFlagsTest.scope.party" ).value_or( -1 ) );
    SW_EXPECT_FALSE( worldFlags.findDeclaredFlag( "gameFlagsTest.scope.player" ).has_value() ); // 0 으로 읽으면 틀린 표를 묻는 시나리오가 조용히 통과한다
}

/** @brief [GameFlagsTest] 결함: 다른 범위의 표에서 읽으면 조용히 0 이었다. 틀린 표를 읽는 코드가 플래그가 꺼진 것으로 알지 않게 오류를 남긴다 */
SW_TEST_CASE( GameFlagsTest, ReadingAnotherScopeIsAnError )
{
    const FlagName  player = test::TestRunner::declareTestFlag( "gameFlagsTest.scope.player", FlagLifetime::Permanent, FlagScope::Player );
    const GameFlags worldFlags;
    SW_EXPECT_LOG( "GameFlags.ScopeMismatch" );
    SW_EXPECT_EQUAL( 0, worldFlags.getFlag( player ) );
}

/**
 * @brief [GameFlagsTest] 결함: 주체를 모르는 실행기(잠금 · 지역 그래프 · 스케줄)의 식이 파티 · 플레이어 플래그를 늘 0 으로 읽었다. 답할 수 없는 플래그를 묻는 식은 컴파일 오류다
 */
SW_TEST_CASE( GameFlagsTest, ExpressionAsksOnlyFlagsItsRunnerCanAnswer )
{
    (void)test::TestRunner::declareTestFlag( "gameFlagsTest.scope.world" );
    (void)test::TestRunner::declareTestFlag( "gameFlagsTest.scope.party", FlagLifetime::Permanent, FlagScope::Party );
    (void)test::TestRunner::declareTestFlag( "gameFlagsTest.scope.player", FlagLifetime::Permanent, FlagScope::Player );

    ConditionExpr expr;
    for ( const utf8* pText : { "gameFlagsTest.scope.party", "flag(gameFlagsTest.scope.party)", "gameFlagsTest.scope.world && !gameFlagsTest.scope.player", "!flag(gameFlagsTest.scope.player)" } )
    {
        SW_EXPECT_FALSE( ConditionExpr::tryCompile( pText, expr, GameFlags::makeNameResolver() ).has_value() );
        SW_EXPECT_TRUE( ConditionExpr::tryCompile( pText, expr, GameFlags::makeSubjectNameResolver() ).has_value() );
    }
    SW_EXPECT_TRUE( ConditionExpr::tryCompile( "gameFlagsTest.scope.world && flag(gameFlagsTest.scope.world)", expr, GameFlags::makeNameResolver() ).has_value() );

    const ConditionNameResolver noFlags = ConditionNameResolver::none( ConditionFlagAccess::None ); // 무기 장착 · 장비 조건처럼 플래그를 넣지 않는 문맥
    SW_EXPECT_FALSE( ConditionExpr::tryCompile( "flag(gameFlagsTest.scope.world)", expr, noFlags ).has_value() );
    SW_EXPECT_TRUE( ConditionExpr::tryCompile( "tag(Ammo.Rifle)", expr, noFlags ).has_value() );
}

/** @brief [GameFlagsTest] 저장한 뒤 선언의 범위가 바뀐 플래그는 읽을 때 그 칸만 경고하고 버린다 — 남의 표에 남아 아무도 읽지 않는 값이 되지 않는다 */
SW_TEST_CASE( GameFlagsTest, StateDropsTheFlagWhoseScopeMoved )
{
    const FlagName moved = test::TestRunner::declareTestFlag( "gameFlagsTest.scope.moved" );
    const FlagName kept  = test::TestRunner::declareTestFlag( "gameFlagsTest.kept" );
    GameFlags      written;
    written.setFlag( moved, 3 );
    written.setFlag( kept, 5 );
    Archive bytes;
    written.writeState( bytes );
    SW_REQUIRE_TRUE( FlagRegistry::remove( moved ).has_value() );
    SW_REQUIRE_TRUE( FlagRegistry::declare( hashed_string( "gameFlagsTest.scope.moved" ), FlagLifetime::Permanent, FlagScope::Player ).has_value() );

    SW_EXPECT_LOG( "GameFlags.SavedFlagScopeMoved" );
    GameFlags restored;
    Archive   reading( bytes.getData(), bytes.getSize() );
    SW_EXPECT_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( size_t( 1 ), restored.getCount() );
    SW_EXPECT_EQUAL( 5, restored.getFlag( kept ) );
    SW_REQUIRE_TRUE( FlagRegistry::remove( moved ).has_value() ); // 되풀이 실행이 다시 월드로 선언한다
}

/** @brief [GameFlagsTest] 수명을 지우면 그 수명과 더 짧은 수명의 플래그만 지워진다(판이 끝나면 방 플래그도). 영구 플래그와 선언이 빠진 플래그는 남고, 지운 것이 없으면 리비전이 그대로다 */
SW_TEST_CASE( GameFlagsTest, ClearLifetimeDropsThatLifetimeAndShorter )
{
    const FlagName                               kept = test::TestRunner::declareTestFlag( "gameFlagsTest.life.kept" );
    const FlagName                               gone = test::TestRunner::declareTestFlag( "gameFlagsTest.life.gone" );
    const expected<FlagName::DeclareResult> run  = FlagRegistry::declare( hashed_string( "gameFlagsTest.life.run" ), FlagLifetime::Run );
    const expected<FlagName::DeclareResult> room = FlagRegistry::declare( hashed_string( "gameFlagsTest.life.room" ), FlagLifetime::Room );
    SW_REQUIRE_TRUE( run.has_value() && room.has_value() );

    GameFlags flags;
    for ( const FlagName& flag : { kept, gone, run->_name, room->_name } )
    {
        flags.setFlag( flag, 2 );
    }
    SW_REQUIRE_TRUE( FlagRegistry::remove( gone ).has_value() ); // 내린 모드의 플래그는 수명을 모른다

    uint32 revision = flags.getRevision();
    SW_EXPECT_EQUAL( 1, XTestUtil::clearLifetime( flags, FlagLifetime::Room ) );
    SW_EXPECT_FALSE( flags.hasFlag( room->_name ) );
    SW_EXPECT_TRUE( flags.hasFlag( run->_name ) );
    SW_EXPECT_TRUE( revision != flags.getRevision() );
    revision = flags.getRevision();
    SW_EXPECT_EQUAL( 0, XTestUtil::clearLifetime( flags, FlagLifetime::Room ) );
    SW_EXPECT_EQUAL( revision, flags.getRevision() );

    flags.setFlag( room->_name );
    SW_EXPECT_EQUAL( 2, XTestUtil::clearLifetime( flags, FlagLifetime::Run ) );
    SW_EXPECT_EQUAL( size_t( 2 ), flags.getCount() );
    SW_EXPECT_EQUAL( 2, flags.getFlag( kept ) );
    SW_EXPECT_TRUE( flags.hasFlag( gone ) );
}

SW_TEST_FILE_END()
