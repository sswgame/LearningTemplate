#include "pch.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCondition.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Unit/Game/Framework/Runtime/World/Environment/WorldClockTestAccess.h"

SW_TEST_FILE_BEGIN( TestScheduleCondition )

// ScheduleConditionTest — NPC 일정 조건(루틴 · 일정 블록 · 축제 · 약속이 같이 쓴다)의 절마다 판정과 읽기 오류. 세계 상태는 문맥 구조로 직접 준다(nogpu).

namespace
{
    /** @brief 봄 3 일(월요일, 맑음, 낮)인 문맥입니다. 계절 순서는 봄 · 여름 · 가을 · 겨울입니다. */
    sw::ScheduleConditionContext makeSpringContext( const sw::vector<sw::hashed_string>& listSeasonOrder )
    {
        sw::ScheduleConditionContext context;
        context._weekday      = sw::hashed_string( "Mon" );
        context._season       = sw::hashed_string( "Spring" );
        context._weather      = sw::hashed_string( "Sunny" );
        context._dayOfSeason  = 3;
        context._day          = 2;
        context._pListSeasonOrder = &listSeasonOrder;
        context._phase        = sw::DayPhase::Day;
        return context;
    }

    /** @brief 조건을 물려받은 정의(루틴)로 원소 @p document 를 읽어 @p outCondition 에 컴파일합니다. */
    [[nodiscard]] bool loadCondition( const sw::XMLDocument& document, const sw::ScheduleConditionSchema& conditionSchema, sw::ValidationContext& issues, sw::ScheduleCondition& outCondition )
    {
        const auto [routine, bRead] = sw::XMLFields::readProperties<sw::ScheduleRoutineDef>( document.getRoot(), issues );
        return outCondition.compile( routine, conditionSchema, issues, routine._id.view() ) && bRead;
    }

    /** @brief 속성 글 @p pAttributes 로 조건을 읽습니다. 절은 데이터가 적는 줄임말에서 나온다. */
    sw::ScheduleCondition readCondition( const char* pAttributes )
    {
        sw::XMLDocument                                  document;
        sw::StringBuilder<sw::constant::buffer::kMax512> text;
        text.appendFormat( "<Routine id=\"test\" %#/>", pAttributes );
        sw::ScheduleCondition condition;
        sw::ValidationContext issues( "test" );
        if ( document.parse( text.view() ) )
            (void)loadCondition( document, sw::ScheduleConditionSchema{}, issues, condition ); // 오류는 issues 에 있다 — 아래 report 가 낸다
        (void)issues.report(); // 틀린 읽기는 오류 로그가 테스트를 깬다
        return condition;
    }

    const sw::vector<sw::hashed_string>& getSeasonOrder()
    {
        static const sw::vector<sw::hashed_string> s_listSeason{ sw::hashed_string( "Spring" ), sw::hashed_string( "Summer" ), sw::hashed_string( "Fall" ),
                                                                 sw::hashed_string( "Winter" ) };
        return s_listSeason;
    }
} // namespace

/**
 * @brief [ScheduleConditionTest] 적지 않은 절은 늘 참이고, 적은 절은 본 절과 막은 절을 비트로 남긴다
 * @details "왜 여기 있나" 추적이 막은 절을 보여 주므로, 요일만 틀리면 요일 절만 실패로 남고 계절 절은 통과로 남아야 한다.
 */
SW_TEST_CASE( ScheduleConditionTest, ReportsCheckedAndFailedClauses )
{
    const sw::ScheduleConditionContext context = makeSpringContext( getSeasonOrder() );

    const sw::ScheduleCondition empty;
    SW_EXPECT_TRUE( empty.isEmpty() );
    SW_EXPECT_TRUE( empty.matches( context ) );

    const sw::ScheduleCondition       condition = readCondition( R"(days="Sat,Sun" seasons="Spring")" );
    const sw::ScheduleConditionResult result    = condition.evaluate( context );
    SW_EXPECT_FALSE( result.isPassed() );
    SW_EXPECT_TRUE( result.hasFailed( sw::ScheduleConditionClause::Weekday ) );
    SW_EXPECT_TRUE( result.hasChecked( sw::ScheduleConditionClause::Season ) );
    SW_EXPECT_FALSE( result.hasFailed( sw::ScheduleConditionClause::Season ) );
    SW_EXPECT_FALSE( result.hasChecked( sw::ScheduleConditionClause::Weather ) );

    SW_EXPECT_TRUE( readCondition( R"(days="Sat,Sun,Mon" seasons="Spring")" ).matches( context ) );
}

/**
 * @brief [ScheduleConditionTest] 주는 계절의 날 1 ~ 7 이 첫째 주이고, 날씨 · 하루의 때는 목록 · 마스크에 든 값만 참이다
 */
SW_TEST_CASE( ScheduleConditionTest, WeekWeatherAndPhase )
{
    sw::ScheduleConditionContext context = makeSpringContext( getSeasonOrder() );

    const sw::ScheduleCondition secondWeek = readCondition( R"(weeks="2")" );
    context._dayOfSeason                   = 7;
    SW_EXPECT_FALSE( secondWeek.matches( context ) );
    context._dayOfSeason = 8;
    SW_EXPECT_TRUE( secondWeek.matches( context ) );
    context._dayOfSeason = 14;
    SW_EXPECT_TRUE( secondWeek.matches( context ) );
    context._dayOfSeason = 15;
    SW_EXPECT_FALSE( secondWeek.matches( context ) );

    const sw::ScheduleCondition rainyEvening = readCondition( R"(weathers="Rain,Storm" phases="Dusk,Night")" );
    context._weather                         = sw::hashed_string( "Storm" );
    context._phase                           = sw::DayPhase::Dusk;
    SW_EXPECT_TRUE( rainyEvening.matches( context ) );
    context._phase = sw::DayPhase::Day;
    SW_EXPECT_TRUE( rainyEvening.evaluate( context ).hasFailed( sw::ScheduleConditionClause::Phase ) );
    context._phase   = sw::DayPhase::Night;
    context._weather = sw::hashed_string( "Sunny" );
    SW_EXPECT_TRUE( rainyEvening.evaluate( context ).hasFailed( sw::ScheduleConditionClause::Weather ) );
}

/**
 * @brief [ScheduleConditionTest] 날짜 범위는 계절을 넘나들고, 해를 넘겨 감싸며(겨울 20 ~ 봄 5), 계절 순서를 모르면 거짓이다
 */
SW_TEST_CASE( ScheduleConditionTest, DateRangeAcrossSeasonsAndYear )
{
    sw::ScheduleConditionContext context = makeSpringContext( getSeasonOrder() );

    const sw::ScheduleCondition springToSummer = readCondition( R"(fromSeason="Spring" fromDay="20" toSeason="Summer" toDay="5")" );
    context._dayOfSeason                       = 19;
    SW_EXPECT_FALSE( springToSummer.matches( context ) );
    context._dayOfSeason = 20;
    SW_EXPECT_TRUE( springToSummer.matches( context ) );
    context._season      = sw::hashed_string( "Summer" );
    context._dayOfSeason = 5;
    SW_EXPECT_TRUE( springToSummer.matches( context ) );
    context._dayOfSeason = 6;
    SW_EXPECT_FALSE( springToSummer.matches( context ) );

    const sw::ScheduleCondition winterBreak = readCondition( R"(fromSeason="Winter" fromDay="20" toSeason="Spring" toDay="5")" );
    context._season                         = sw::hashed_string( "Winter" );
    context._dayOfSeason                    = 25;
    SW_EXPECT_TRUE( winterBreak.matches( context ) );
    context._season      = sw::hashed_string( "Spring" );
    context._dayOfSeason = 3;
    SW_EXPECT_TRUE( winterBreak.matches( context ) );
    context._season = sw::hashed_string( "Fall" );
    SW_EXPECT_FALSE( winterBreak.matches( context ) );

    context._season       = sw::hashed_string( "Spring" );
    context._pListSeasonOrder = nullptr;
    SW_EXPECT_TRUE( winterBreak.evaluate( context ).hasFailed( sw::ScheduleConditionClause::DateRange ) );
}

/**
 * @brief [ScheduleConditionTest] 호감도는 한쪽만 적어도 범위이고, 확률은 같은 날 · 같은 키면 같은 답이며 전체 비율이 확률에 가깝다
 * @details 확률은 날과 키의 해시라 저장 · 재생 · 화면 밖 시뮬레이션이 같은 결과를 낸다. 0.5 로 1000 날을 굴리면 대략 절반이 참이다(해시가 고르다).
 */
SW_TEST_CASE( ScheduleConditionTest, AffinityRangeAndDeterministicChance )
{
    sw::ScheduleConditionContext context = makeSpringContext( getSeasonOrder() );

    const sw::ScheduleCondition friendsOnly = readCondition( R"(minAffinity="4")" );
    context._affinity                       = 3;
    SW_EXPECT_TRUE( friendsOnly.evaluate( context ).hasFailed( sw::ScheduleConditionClause::Affinity ) );
    context._affinity = 4;
    SW_EXPECT_TRUE( friendsOnly.matches( context ) );
    context._affinity = 1000;
    SW_EXPECT_TRUE( friendsOnly.matches( context ) );

    const sw::ScheduleCondition coinFlip = readCondition( R"(chance="0.5")" );
    context._chanceKey                   = 0x1234u;
    uint32 passedDays                    = 0;
    for ( int32 day = 0; day < 1000; ++day )
    {
        context._day       = day;
        const bool bFirst  = coinFlip.matches( context );
        const bool bSecond = coinFlip.matches( context );
        SW_EXPECT_EQUAL( bFirst, bSecond );
        passedDays += bFirst ? 1u : 0u;
    }
    SW_EXPECT_TRUE_MSG( 400u < passedDays && passedDays < 600u, "chance 0.5 over 1000 days should pass about half" );

    const sw::ScheduleCondition never = readCondition( R"(chance="0")" );
    SW_EXPECT_FALSE( never.matches( context ) );
}

/**
 * @brief [ScheduleConditionTest] 읽기: 날짜 · 목록 · 때를 읽고, 뒤집힌 호감도 범위와 문법이 틀린 플래그 식은 오류다
 */
SW_TEST_CASE( ScheduleConditionTest, ReadsAttributesAndRejectsBrokenData )
{
    sw::ScheduleConditionSchema conditionSchema;
    conditionSchema._listSeason = getSeasonOrder();

    sw::XMLDocument document;
    SW_EXPECT_TRUE( document.parse( R"(<Routine id="rainy" days="Sat,Sun" weathers="rain" daysOfSeason="1,2,5,6,7,8,9" weeks="1,3" fromSeason="Spring" fromDay="20" toSeason="Summer" toDay="5" phases="Dawn,Day" minAffinity="2"/>)" ) );
    sw::ScheduleCondition condition;
    sw::ValidationContext issues( "test" );
    SW_EXPECT_TRUE( loadCondition( document, conditionSchema, issues, condition ) );
    SW_EXPECT_EQUAL( size_t( 7 ), condition._listClause.size() ); // 요일 · 날씨 · 계절의 날 · 주 · 날짜 · 때 · 호감도

    // 적은 날만 참이다.
    const sw::ScheduleCondition  daysOfSeason = readCondition( R"(daysOfSeason="1,2,9")" );
    sw::ScheduleConditionContext context      = makeSpringContext( getSeasonOrder() );
    context._dayOfSeason                      = 9;
    SW_EXPECT_TRUE( daysOfSeason.matches( context ) );
    context._dayOfSeason = 3;
    SW_EXPECT_FALSE( daysOfSeason.matches( context ) );

    SW_EXPECT_LOG( "Schedule.AffinityRangeEmpty" );
    sw::XMLDocument inverted;
    SW_EXPECT_TRUE( inverted.parse( R"(<Routine id="never" minAffinity="5" maxAffinity="2"/>)" ) );
    sw::ScheduleCondition invertedCondition;
    SW_EXPECT_FALSE( loadCondition( inverted, conditionSchema, issues, invertedCondition ) );

    SW_EXPECT_LOG( "Schedule.FlagsInvalid" );
    SW_EXPECT_LOG( "ConditionExpr.Invalid" ); // 식을 읽는 쪽이 어디가 틀렸는지 먼저 알린다
    sw::XMLDocument brokenFlags;
    sw::test::TestRunner::declareTestFlags( { "bridgeFixed" } );
    SW_EXPECT_TRUE( brokenFlags.parse( R"(<Routine id="broken" flags="bridgeFixed &amp;&amp;"/>)" ) );
    sw::ScheduleCondition brokenCondition;
    SW_EXPECT_FALSE( loadCondition( brokenFlags, conditionSchema, issues, brokenCondition ) );

    // 깨진 때 이름 · 범위 밖 주 · 날 없는 날짜는 버리지 않고 오류다 — 버리면 남은 값이 없을 때 절이 사라져 조건이 늘 맞는다.
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Schedule.DayListInvalid" );
    SW_EXPECT_LOG( "Schedule.DateInvalid" );
    for ( const char* pText : { R"(<Routine id="typo" phases="Nigth"/>)", R"(<Routine id="typo" weeks="54"/>)", R"(<Routine id="typo" fromSeason="Spring"/>)" } )
    {
        sw::XMLDocument typo;
        SW_EXPECT_TRUE( typo.parse( pText ) );
        sw::ScheduleCondition typoCondition;
        SW_EXPECT_FALSE( loadCondition( typo, conditionSchema, issues, typoCondition ) );
    }
    (void)issues.report();
}

/**
 * @brief [ScheduleConditionTest] `flags` 식은 팩의 플래그 표(`FlagRegistry`)에 선언한 플래그만 읽는다. 선언하지 않은 이름(오타)은 플래그 0 이 아니라 읽기 오류다
 */
SW_TEST_CASE( ScheduleConditionTest, FlagNamesMustBeDeclared )
{
    sw::test::TestRunner::declareTestFlags( { "bridgeFixed", "festival" } );
    sw::ScheduleConditionSchema conditionSchema;
    sw::ValidationContext       issues( "test" );

    sw::XMLDocument declared;
    SW_REQUIRE_TRUE( declared.parse( R"(<Routine id="declared" flags="bridgeFixed &amp;&amp; !festival"/>)" ) );
    sw::ScheduleCondition declaredCondition;
    SW_REQUIRE_TRUE( loadCondition( declared, conditionSchema, issues, declaredCondition ) );
    sw::GameFlags                flags;
    sw::ScheduleConditionContext context = makeSpringContext( getSeasonOrder() );
    context._pFlags                      = &flags;
    SW_EXPECT_FALSE( declaredCondition.matches( context ) );
    flags.setFlag( sw::test::TestRunner::declareTestFlag( "bridgeFixed" ) );
    SW_EXPECT_TRUE( declaredCondition.matches( context ) );

    SW_EXPECT_LOG( "Schedule.FlagsInvalid" );
    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    sw::XMLDocument typo;
    SW_REQUIRE_TRUE( typo.parse( R"(<Routine id="typo" flags="bridgeFixd"/>)" ) );
    sw::ScheduleCondition typoCondition;
    SW_EXPECT_FALSE( loadCondition( typo, conditionSchema, issues, typoCondition ) );
    (void)issues.report();
}

/**
 * @brief [ScheduleConditionTest] 속성 값은 칸에 그대로 읽힌다: 긴 목록이 잘리지 않고, 값에 든 `)` · `||` 가 식을 바꾸지 않는다
 * @details 식 글로 이어 다시 컴파일하면 날 백 개(약 290 자)가 글 버퍼에서 잘리고 `Rain)||weather(Sunny` 가 맑은 날을 참으로 만든다.
 */
SW_TEST_CASE( ScheduleConditionTest, AttributeValuesAreNotSpliced )
{
    sw::ScheduleConditionContext context = makeSpringContext( getSeasonOrder() );

    sw::string daysText( "daysOfSeason=\"1" );
    for ( int32 day = 2; day <= 100; ++day )
    {
        sw::StringBuilder<sw::constant::buffer::kMax32> dayText;
        dayText.appendFormat( ",%#", day );
        daysText += dayText.c_str();
    }
    daysText += "\"";
    const sw::ScheduleCondition firstHundred = readCondition( daysText.c_str() );
    context._dayOfSeason                     = 100;
    SW_EXPECT_TRUE( firstHundred.matches( context ) );
    context._dayOfSeason = 101;
    SW_EXPECT_FALSE( firstHundred.matches( context ) );

    context._dayOfSeason                 = 3;
    const sw::ScheduleCondition rainOnly = readCondition( R"(weathers="Rain)||weather(Sunny")" );
    SW_EXPECT_TRUE( rainOnly.evaluate( context ).hasFailed( sw::ScheduleConditionClause::Weather ) ); // 이름 하나 "Rain)||weather(Sunny" 로 읽혔다
}

/**
 * @brief [ScheduleConditionTest] 호출을 이름으로 늘일 때 모르는 이름과 칸 수가 틀린 인자는 실패이고 식은 그대로다
 */
SW_TEST_CASE( ScheduleConditionTest, AppendCallRejectsUnknownNameAndArgumentCount )
{
    sw::ConditionExpr expr;
    SW_EXPECT_FALSE( expr.appendCall( "noSuchCondition", {} ).has_value() );
    SW_EXPECT_TRUE( expr.isEmpty() );
    SW_EXPECT_FALSE( expr.appendCall( "affinity", { "3" } ).has_value() ); // 인자 없는 조건
    SW_EXPECT_TRUE( expr.isEmpty() );

    sw::ScheduleConditionContext context = makeSpringContext( getSeasonOrder() );
    sw::GameplayContext          world;
    context.fillGameplayContext( world );
    SW_REQUIRE_TRUE( expr.appendCall( "weather", { "Sunny", "Rain" } ).has_value() );
    SW_REQUIRE_TRUE( expr.appendCall( "phase", { "Dusk" }, true ).has_value() );
    SW_EXPECT_TRUE( expr.evaluate( world ) ); // weather(Sunny, Rain) && !phase(Dusk)
}

/**
 * @brief [ScheduleConditionTest] 줄임말과 같은 이름을 식으로 적어도 값이 같다 — 스케줄이 공통 조건 · 동작를 쓴다
 */
SW_TEST_CASE( ScheduleConditionTest, ShorthandCompilesToSharedConditions )
{
    sw::ScheduleConditionContext context = makeSpringContext( getSeasonOrder() );
    sw::GameplayContext          world;
    context.fillGameplayContext( world );

    sw::ConditionExpr expr;
    const sw::ConditionNameResolver noNames = sw::ConditionNameResolver::none();
    SW_REQUIRE_TRUE( sw::ConditionExpr::compile( "weather(Sunny, Rain) && season(Spring) && weekday(Mon) && dayOfSeason(3) && week(1) && !phase(Dusk)", "test", expr, noNames ) );
    SW_EXPECT_TRUE( expr.evaluate( world ) );
    SW_REQUIRE_TRUE( sw::ConditionExpr::compile( "date(fromSeason=Spring, fromDay=4)", "test", expr, noNames ) );
    SW_EXPECT_FALSE( expr.evaluate( world ) );

    context._affinity = 5;
    SW_REQUIRE_TRUE( sw::ConditionExpr::compile( "affinity >= 4", "test", expr, noNames ) );
    SW_EXPECT_TRUE( expr.evaluate( world ) ); // 문맥은 복사가 아니라 주소로 든다
}

/** @brief [ScheduleConditionTest] 판의 시계 · 날씨에서 채운 문맥은 계절 순서까지 알아 날짜 범위를 판정하고, 지금 날씨도 안다 */
SW_TEST_CASE( ScheduleConditionTest, WorldContextKnowsTheSeasonOrderAndTheWeather )
{
    sw::WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog><Weather id="Rain" minDuration="100" maxDuration="100"/></WeatherCatalog>)", "weather" ) );
    sw::WeatherState weather;
    sw::WorldClockRules rules;
    rules._listSeason    = getSeasonOrder();
    rules._daysPerSeason = 10;
    sw::WorldClock clock;
    SW_REQUIRE_TRUE( clock.initialize( rules ) );
    const sw::ScheduleCondition deadline = readCondition( R"(fromSeason="Summer" fromDay="3")" );
    const sw::ScheduleCondition rainy    = readCondition( R"(weathers="Rain")" );

    sw::ScheduleConditionContext context;
    SW_REQUIRE_TRUE( sw::WorldClockTestAccess::setTime( clock, 11, 6.0f ) ); // 여름 2 일
    context.fillFromWorld( clock, weather );
    SW_EXPECT_EQUAL( 2, context._dayOfSeason );
    SW_EXPECT_FALSE( deadline.matches( context ) );
    SW_EXPECT_FALSE( rainy.matches( context ) ); // 날씨 없이 연 판은 "모름" 이다
    SW_REQUIRE_TRUE( sw::WorldClockTestAccess::setTime( clock, 12, 6.0f ) );
    weather.initialize( &catalog, 1, clock.getSeasonName() );
    context.fillFromWorld( clock, weather );
    SW_EXPECT_TRUE( deadline.matches( context ) );
    SW_EXPECT_TRUE( rainy.matches( context ) );
}

SW_TEST_FILE_END()
