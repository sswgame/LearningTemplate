#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Network/Server/ServiceHealthRegistry.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestServiceHealthRegistry )

// 서버 상태 — 틱이 멈추면 살아 있지 않음, 준비됨은 필수 검사 · 비우는 중을 본다, 보고 줄.

using namespace sw;

namespace
{
    /** @brief 단조 시계 기준점에서 @p milliseconds 뒤의 시각입니다. */
    MonotonicNanoseconds atMs( int64 milliseconds )
    {
        return MonotonicNanoseconds{} + Duration::fromMilliseconds( milliseconds );
    }
} // namespace

SW_TEST_CASE( ServiceHealthRegistryTest, LivenessFollowsTheTick )
{
    ServiceHealthRegistry health{ Duration::fromSeconds( 1 ) };
    SW_EXPECT_FALSE( health.isLive( atMs( 0 ) ) ); // 아직 한 번도 돌지 않았다
    health.markTick( atMs( 5000 ) );
    SW_EXPECT_TRUE( health.isLive( atMs( 6000 ) ) );
    SW_EXPECT_FALSE( health.isLive( atMs( 6001 ) ) );
    health.markTick( atMs( 6001 ) );
    SW_EXPECT_TRUE( health.isLive( atMs( 6001 ) ) );
}

SW_TEST_CASE( ServiceHealthRegistryTest, ReadinessNeedsRequiredChecksAndNotDraining )
{
    ServiceHealthRegistry health{ Duration::fromSeconds( 10 ) };
    const int32           store = health.registerCheck( "service_store", true );
    const int32           cache = health.registerCheck( "ephemeral_store", false );
    SW_EXPECT_FALSE( health.isReady( atMs( 100 ) ) ); // 틱 없음
    health.markTick( atMs( 100 ) );
    SW_EXPECT_FALSE( health.isReady( atMs( 100 ) ) ); // 필수 검사가 처음엔 Failing
    health.setCheck( store, HealthState::Ok, "" );
    SW_EXPECT_TRUE( health.isReady( atMs( 100 ) ) ); // 필수 아닌 cache 는 Failing 이어도 된다
    health.setCheck( store, HealthState::Degraded, "slow" );
    SW_EXPECT_TRUE( health.isReady( atMs( 100 ) ) );
    health.setCheck( cache, HealthState::Failing, "unreachable" );
    SW_EXPECT_TRUE( health.isReady( atMs( 100 ) ) );
    health.setDraining( true );
    string report;
    health.writeReport( report, atMs( 100 ) );
    SW_EXPECT_TRUE_MSG( report.find( "draining 1\n" ) != string::npos, report.c_str() );
    SW_EXPECT_FALSE( health.isReady( atMs( 100 ) ) );
    SW_EXPECT_TRUE( health.isLive( atMs( 100 ) ) ); // 비우는 중에도 살아 있다 — 감시자가 재시작하지 않게
    health.setCheck( 99, HealthState::Ok, "" );     // 범위 밖은 무시
}

SW_TEST_CASE( ServiceHealthRegistryTest, SameNameReusesTheCheck )
{
    // 서비스를 멈췄다 다시 시작하면(모듈 리로드) 같은 이름을 다시 올린다 — 줄이 둘이 되지 않고 처음 상태로 돌아간다.
    ServiceHealthRegistry health{ Duration::fromSeconds( 10 ) };
    const int32           first = health.registerCheck( "online_services", true );
    health.setCheck( first, HealthState::Ok, "" );
    const int32 again = health.registerCheck( "online_services", true );
    SW_EXPECT_EQUAL( first, again );
    health.markTick( atMs( 10 ) );
    SW_EXPECT_FALSE( health.isReady( atMs( 10 ) ) ); // 다시 올린 검사는 Failing 에서 시작한다
    string text;
    health.writeReport( text, atMs( 10 ) );
    SW_EXPECT_EQUAL( text.find( "check online_services" ), text.rfind( "check online_services" ) );
}

SW_TEST_CASE( ServiceHealthRegistryTest, ReportListsEveryCheck )
{
    ServiceHealthRegistry health{ Duration::fromSeconds( 10 ) };
    const int32           store = health.registerCheck( "service_store", true );
    (void)health.registerCheck( "ephemeral_store", false ); // 핸들은 쓰지 않는다 — 테스트 동안 살아 있다
    health.setCheck( store, HealthState::Degraded, "pending=12000" );
    health.markTick( atMs( 10 ) );
    string text;
    health.writeReport( text, atMs( 10 ) );
    SW_EXPECT_TRUE( sw::StringUtil::startsWith( text, "live 1\nready 1\ndraining 0\n" ) );
    SW_EXPECT_TRUE( text.find( "check service_store degraded pending=12000\n" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "check ephemeral_store failing\n" ) != string::npos );
}

SW_TEST_FILE_END()
