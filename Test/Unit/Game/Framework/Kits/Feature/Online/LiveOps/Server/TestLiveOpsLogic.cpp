// LiveOpsLogicTest — 라이브 운영 로직(메모리 저장소): 쓰기 · 지우기와 감사, 다시 읽기, 열린 목록과 바뀜 알림, 시작 푸시(한 번 · 늦게 본 창은 빼고), 대상(지역), '@' 값 풀기, 긴급 스위치, JSON 입구.
// 규칙 표는 LiveEventRulesTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsLogic.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Online/Audit/Server/ServiceOperatorTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"

SW_TEST_FILE_BEGIN( TestLiveOpsLogic )

using namespace sw;

namespace
{
    /** @struct LiveOpsLogicTestAccess @brief `LiveOpsLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LiveOpsLogicTestAccess
    {
        static constexpr const utf8* kTryGetParameter = "tryGetParameter";
        static constexpr const utf8* kSetEvent        = "setEvent";

        static bool tryGetParameter( const LiveOpsLogic& self, string_view eventID, string_view key, string& outValue ) { return test::ReflectedMethod<bool( string_view, string_view, string& )>::call( self, kTryGetParameter, eventID, key, outValue ); }
        static void setEvent( LiveOpsLogic& self, const LiveEventDef& definition, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag ) { test::ReflectedMethod<void( const LiveEventDef&, const ServiceOperator&, string_view, UnixMilliseconds, uint64 )>::call( self, kSetEvent, definition, instigator, memo, now, requestTag ); }
    };

    constexpr UnixMilliseconds kStart{ 1700000000000ll };
    constexpr UnixMilliseconds kEnd          = kStart + Duration::fromMilliseconds( 3600000 );
    constexpr AccountID        kGM           = 7;
    constexpr AccountID        kPlayer       = 11;
    constexpr Duration         kReloadPeriod = Duration::fromSeconds( 20 ); ///< 서버 설정 `_eventReloadPeriod`. 로직이 받은 값을 쓰는지 보려고 운영 값(30 초)과 다르게 둔다
    constexpr Duration         kStartGrace   = Duration::fromSeconds( 90 ); ///< 서버 설정 `_eventStartGrace`. 운영 값(600 초)과 다르게 둔다

    constexpr const utf8* kRevisionField = "_revision"; ///< `LiveOpsClient::_revision` 의 `PROPERTY( NoSave )` 칸

    uint64 getRevision( const LiveOpsClient& client )
    { return test::ReflectedFieldRead::read<uint64>( client, kRevisionField ); }

    ServiceOperator makeGM()
    {
        return test::ServiceOperatorTestUtil::makeAllowed( kGM );
    }

    struct LiveOpsFixture
    {
        MemoryServiceDatabase _database;
        MemoryServiceStore    _store;
        RemoteConfig          _config;
        LiveOpsLogic          _service;
        int64                 _auditTime{ 0 };

        explicit LiveOpsFixture( bool bConfig = true )
            : _database{}
            , _store{ &_database }
            , _config{}
            , _service{}
        {
            LiveOpsLogic::Dependencies dependencies;
            dependencies._pStore            = &_store;
            dependencies._pRemoteConfig     = bConfig ? &_config : nullptr;
            dependencies._eventReloadPeriod = kReloadPeriod;
            dependencies._eventStartGrace   = kStartGrace;
            _service.initialize( dependencies );
        }

        void poll()
        {
            while ( _store.pollCompletions() > 0 )
            {
            }
        }

        /** @brief 틱 하나를 돌리고 저장소 완료를 받습니다. */
        void update( UnixMilliseconds now )
        {
            _service.update( now );
            poll();
        }

        LiveOpsServiceResult setEvent( const LiveEventDef& definition, UnixMilliseconds now = kStart )
        {
            LiveOpsLogicTestAccess::setEvent( _service, definition, makeGM(), "memo", now, 5 );
            poll();
            return takeResult();
        }

        LiveOpsServiceResult takeResult()
        {
            vector<LiveOpsCompletion> listCompletion;
            _service.takeCompletions( listCompletion );
            LiveOpsCompletion missing;
            missing._result = LiveOpsServiceResult::fail( OnlineError::kUnavailable );
            return test::OnlineCompletionTestUtil::takeOnly( listCompletion, missing )._result;
        }

        /** @brief 열린 이벤트를 끝 쪽까지 모읍니다. @p pOutPageCount 가 있으면 쪽 수를 담습니다. */
        vector<LiveEventState> active( string_view region, UnixMilliseconds now, bool bClientOnly = true, int32* pOutPageCount = nullptr ) const
        {
            vector<LiveEventState> listEvent;
            LiveOpsStateRequest    request;
            request._region = string( region );
            int32 pageCount = 0;
            do
            {
                const LiveOpsStateReply reply = _service.computeActiveEvents( kPlayer, request, now, bClientOnly );
                listEvent.insert( listEvent.end(), reply._listEvent.begin(), reply._listEvent.end() );
                request._afterEventID = reply._nextEventID;
                ++pageCount;
            } while ( request._afterEventID.empty() == false );
            if ( pOutPageCount != nullptr )
                *pOutPageCount = pageCount;
            return listEvent;
        }

        void setConfigText( string_view key, string_view text, uint8 bClientVisible = SW_TRUE )
        {
            RemoteConfigValue value;
            value._type           = RemoteConfigValueType::Text;
            value._text           = string( text );
            value._bClientVisible = bClientVisible;
            submit( key, value );
        }

        void setKillSwitch( bool bEnabled )
        {
            RemoteConfigValue value;
            value._type               = RemoteConfigValueType::Flag;
            value._integer            = 1; // 켜진 플래그이고 대상 비율로 끈다
            value._rolloutBasisPoints = bEnabled ? 10000 : 0;
            submit( LiveOpsLogic::kKillSwitchFlag, value );
        }

        void submit( string_view key, const RemoteConfigValue& value )
        {
            ServiceAuditEntry audit;
            audit._action  = "config.set";
            audit._subject = "config";
            audit._time    = UnixMilliseconds{ ++_auditTime }; // 감사 키가 시각으로 갈린다
            _config.submitSet( _store, makeGM(), key, value, audit );
            poll();
        }
    };

    struct LiveOpsTestUtil
    {
        static LiveEventDef makeEvent( string_view eventID = "spring.sale" )
        {
            LiveEventDef definition;
            definition._eventID = string( eventID );
            definition._type    = "shop_sale";
            definition._start   = kStart;
            definition._end     = kEnd;
            return definition;
        }

        static LiveEventParameter makeParameter( string_view key, string_view value ) { return LiveEventParameter{ string( key ), string( value ) }; }
    };
} // namespace

/** @brief [LiveOpsLogicTest] 쓰기: 다시 읽어 창 안에서만 보이고 감사 줄이 남는다. 지우면 사라지고, 없는 것을 지우면 NotFound, 틀린 정의는 저장소에 닿지 않는다 */
SW_TEST_CASE( LiveOpsLogicTest, PutReloadRemove )
{
    LiveOpsFixture fixture;
    SW_EXPECT_TRUE( fixture.setEvent( LiveOpsTestUtil::makeEvent() ) == LiveOpsResult::Ok );
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( ServiceAuditLog::getTable() ) );
    fixture.update( kStart );
    const vector<LiveEventState> listOpen = fixture.active( "kr", kStart );
    SW_REQUIRE_EQUAL( size_t( 1 ), listOpen.size() );
    SW_EXPECT_EQUAL( string( "spring.sale" ), listOpen[0]._eventID );
    SW_EXPECT_TRUE( kEnd == listOpen[0]._windowEnd );
    SW_EXPECT_TRUE( fixture.active( "kr", kStart - Duration::fromMilliseconds( 1 ) ).empty() );
    SW_EXPECT_TRUE( fixture.active( "kr", kEnd ).empty() ); // 반열림이다
    SW_EXPECT_TRUE( fixture._service.isEventActive( "spring.sale", kPlayer, "kr", 0, kStart ) );
    SW_EXPECT_FALSE( fixture._service.isEventActive( "none", kPlayer, "kr", 0, kStart ) );

    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    LiveEventDef bad        = LiveOpsTestUtil::makeEvent();
    bad._end                = bad._start;
    SW_EXPECT_TRUE( fixture.setEvent( bad ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );

    fixture._service.removeEvent( "none", makeGM(), "m", kStart, 6 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.takeResult().hasError( OnlineError::kNotFound ) );
    fixture._service.removeEvent( "Bad Id", makeGM(), "m", kStart, 6 );
    SW_EXPECT_TRUE( fixture.takeResult().hasError( OnlineError::kInvalidRequest ) );
    fixture._service.removeEvent( "spring.sale", makeGM(), "m", kStart, 6 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.takeResult() == LiveOpsResult::Ok );
    fixture.update( kStart );
    SW_EXPECT_TRUE( fixture.active( "kr", kStart ).empty() );
}

/** @brief [LiveOpsLogicTest] 저장소 실패: 쓰기는 Unavailable 이고, 읽기 실패는 이전 목록을 둔 채 다음 주기에 다시 읽는다 */
SW_TEST_CASE( LiveOpsLogicTest, StoreFailuresKeepPreviousState )
{
    LiveOpsFixture fixture;
    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.setEvent( LiveOpsTestUtil::makeEvent() ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.setEvent( LiveOpsTestUtil::makeEvent() ) == LiveOpsResult::Ok );
    fixture.update( kStart );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.active( "kr", kStart ).size() );

    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectRead );
    fixture.update( kStart + kReloadPeriod );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.active( "kr", kStart ).size() );
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [LiveOpsLogicTest] 다른 서버가 쓴 정의를 버스가 놓쳐도 설정이 준 주기(`_eventReloadPeriod`)가 지나면 읽는다. 그 전에는 읽지 않는다 */
SW_TEST_CASE( LiveOpsLogicTest, MissedChangeIsReadAfterTheConfiguredPeriod )
{
    LiveOpsFixture fixture;
    fixture.update( kStart );

    LiveOpsLogic::Dependencies dependencies;
    dependencies._pStore            = &fixture._store;
    dependencies._eventReloadPeriod = kReloadPeriod;
    dependencies._eventStartGrace   = kStartGrace;
    LiveOpsLogic otherServer; // 버스 없이 같은 저장소에 쓴다
    otherServer.initialize( dependencies );
    LiveOpsLogicTestAccess::setEvent( otherServer, LiveOpsTestUtil::makeEvent(), makeGM(), "memo", kStart, 5 );
    fixture.poll();
    vector<LiveOpsCompletion> listCompletion;
    otherServer.takeCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 1 ), listCompletion.size() );
    SW_EXPECT_TRUE( listCompletion[0]._result == LiveOpsResult::Ok );

    fixture.update( kStart + kReloadPeriod - Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( fixture.active( "kr", kStart ).empty() );
    fixture.update( kStart + kReloadPeriod );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.active( "kr", kStart ).size() );
}

/**
 * @brief [LiveOpsLogicTest] 결함: 이벤트 256 개 · 매개변수와 지역 16 개에서 막혔다. 수는 운영이 정하고, 열린 이벤트가 모두 응답 본문을 왕복한다
 * @details 변이: 표를 한 쪽(`kEventPageSize`)만 읽으면 마지막 이벤트가 보이지 않는다.
 */
SW_TEST_CASE( LiveOpsLogicTest, EventsPastTheOldCapReachTheClient )
{
    constexpr int32 kEventCount = 600;
    constexpr int32 kEntryCount = 40;
    LiveOpsFixture fixture;
    const auto     makeNumbered = []( int32 index )
    {
        StringBuilder<constant::buffer::kMax32> eventID;
        eventID.appendFormat( "event.%#", index );
        return LiveOpsTestUtil::makeEvent( eventID.view() );
    };
    fixture.update( kStart );
    for ( int32 index = 0; index < kEventCount; ++index )
    {
        LiveEventDef definition = makeNumbered( index );
        for ( int32 entry = 0; index == 0 && entry < kEntryCount; ++entry )
        {
            StringBuilder<constant::buffer::kMax32> name;
            name.appendFormat( "key%#", entry );
            definition._listParameter.push_back( LiveOpsTestUtil::makeParameter( name.view(), "value" ) );
            definition._listRegion.push_back( name.toString() );
        }
        if ( index == 0 )
            definition._listRegion.push_back( "kr" );
        SW_REQUIRE_TRUE( fixture.setEvent( definition ) == LiveOpsResult::Ok );
    }
    fixture.update( kStart );

    LiveOpsStateReply reply;
    reply._listEvent = fixture.active( "kr", kStart );
    SW_REQUIRE_EQUAL( size_t( kEventCount ), reply._listEvent.size() );
    SW_EXPECT_EQUAL( string( "event.0" ), reply._listEvent[0]._eventID );
    SW_EXPECT_EQUAL( size_t( kEntryCount ), reply._listEvent[0]._listParameter.size() );
    test::NetBodyTestUtil::expectPayloadRoundTrips( reply );
}

/**
 * @brief [LiveOpsLogicTest] 결함: 열린 이벤트를 응답 하나에 모두 실어 스트림 프레임 상한을 넘으면 답하지 못했다. 쪽은 바이트로 자르고 빠짐 · 겹침 없이 이어진다
 * @details 변이: 쪽을 자르지 않으면 쪽 하나가 프레임보다 커지고, 커서 비교를 빼면 첫 쪽이 되풀이된다.
 */
SW_TEST_CASE( LiveOpsLogicTest, OpenEventsSplitIntoPagesByBytes )
{
    constexpr int32 kEventCount     = 40;
    constexpr int32 kParameterCount = 50;
    LiveOpsFixture  fixture;
    fixture.update( kStart );
    for ( int32 index = 0; index < kEventCount; ++index )
    {
        StringBuilder<constant::buffer::kMax32> eventID;
        eventID.appendFormat( "event.%#", index );
        LiveEventDef definition = LiveOpsTestUtil::makeEvent( eventID.view() );
        for ( int32 entry = 0; entry < kParameterCount; ++entry )
        {
            StringBuilder<constant::buffer::kMax32> key;
            key.appendFormat( "key%#", entry );
            definition._listParameter.push_back( LiveOpsTestUtil::makeParameter( key.view(), string( static_cast<size_t>( LiveOpsLimit::kMaxParameterValue ), 'v' ) ) );
        }
        SW_REQUIRE_TRUE( fixture.setEvent( definition ) == LiveOpsResult::Ok );
    }
    fixture.update( kStart );

    int32                        pageCount = 0;
    const vector<LiveEventState> listEvent = fixture.active( "kr", kStart, true, &pageCount );
    SW_EXPECT_TRUE( pageCount > 1 );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kEventCount ), listEvent.size() );
    for ( size_t index = 1; index < listEvent.size(); ++index )
    {
        SW_EXPECT_TRUE( listEvent[index - 1]._eventID < listEvent[index]._eventID );
    }
    test::NetBodyTestUtil::expectPayloadRoundTrips( fixture._service.computeActiveEvents( kPlayer, LiveOpsStateRequest{}, kStart, true ) );
}

/** @brief [LiveOpsLogicTest] TTL 규칙: 끝난 이벤트는 기간 뒤에 지우고, 끝나지 않은 이벤트는 남긴다(끝난 이벤트가 상한을 채우지 않는다) */
SW_TEST_CASE( LiveOpsLogicTest, EndedEventsAreSwept )
{
    LiveOpsFixture fixture;
    SW_REQUIRE_TRUE( fixture.setEvent( LiveOpsTestUtil::makeEvent( "ended" ) ) == LiveOpsResult::Ok );
    LiveEventDef longEvent = LiveOpsTestUtil::makeEvent( "long" );
    longEvent._end         = kEnd + Duration::fromSeconds( 3600 );
    SW_REQUIRE_TRUE( fixture.setEvent( longEvent ) == LiveOpsResult::Ok );

    ServiceTTLRule              rule = LiveOpsLogic::makeEventTTLRule( Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kEnd + Duration::fromMilliseconds( 500 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, fixture._database.countRecords( rule._table ) );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kEnd + Duration::fromMilliseconds( 2000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( rule._table ) );
    fixture.update( kEnd );
    SW_EXPECT_TRUE( fixture._service.isEventActive( "long", kPlayer, "kr", 0, kEnd ) );
}

/** @brief [LiveOpsLogicTest] 바뀜 알림: 정의가 바뀌거나 창이 열리고 닫힐 때만 한 번 켜진다 — 다시 읽기만으로는 켜지지 않는다 */
SW_TEST_CASE( LiveOpsLogicTest, StateChangeFiresOnOpenAndClose )
{
    LiveOpsFixture fixture;
    fixture.update( kStart - Duration::fromMilliseconds( 2 ) );
    SW_EXPECT_FALSE( fixture._service.takeStateChange() ); // 빈 상태는 알리지 않는다

    SW_EXPECT_TRUE( fixture.setEvent( LiveOpsTestUtil::makeEvent() ) == LiveOpsResult::Ok );
    fixture.update( kStart - Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_FALSE( fixture._service.takeStateChange() ); // 아직 창 밖이다

    fixture.update( kStart );
    SW_EXPECT_TRUE( fixture._service.takeStateChange() );
    SW_EXPECT_FALSE( fixture._service.takeStateChange() );
    fixture.update( kStart + kReloadPeriod );
    SW_EXPECT_FALSE( fixture._service.takeStateChange() );

    fixture.update( kEnd );
    SW_EXPECT_TRUE( fixture._service.takeStateChange() );
}

/** @brief [LiveOpsLogicTest] 바뀜 알림: 열린 이벤트의 대상 칸(출시 비율 · 지역)만 바뀌어도 켜진다 — 계정별 목록이 달라지므로 클라이언트가 다시 받아야 한다 */
SW_TEST_CASE( LiveOpsLogicTest, StateChangeFiresOnAudienceChange )
{
    LiveOpsFixture fixture;
    LiveEventDef   definition = LiveOpsTestUtil::makeEvent();
    SW_EXPECT_TRUE( fixture.setEvent( definition ) == LiveOpsResult::Ok );
    fixture.update( kStart );
    SW_EXPECT_TRUE( fixture._service.takeStateChange() );

    definition._listRegion.push_back( "kr" );
    SW_EXPECT_TRUE( fixture.setEvent( definition ) == LiveOpsResult::Ok );
    fixture._service.notifyChanged();
    fixture.update( kStart + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( fixture._service.takeStateChange() );
}

/** @brief [LiveOpsLogicTest] 시작 푸시: 창이 열리면 한 번 나가고 지역을 싣는다. 푸시를 달지 않은 이벤트는 없고, 열린 지 오래된 창을 처음 보면(서버 재시작) 내지 않는다 */
SW_TEST_CASE( LiveOpsLogicTest, StartPushOncePerWindow )
{
    LiveOpsFixture fixture;
    LiveEventDef   withPush = LiveOpsTestUtil::makeEvent( "with.push" );
    withPush._listParameter.push_back( LiveOpsTestUtil::makeParameter( LiveOpsPushConstant::kTitleParameter, "push.title.key" ) );
    withPush._listRegion.push_back( "kr" );
    SW_EXPECT_TRUE( fixture.setEvent( withPush ) == LiveOpsResult::Ok );
    SW_EXPECT_TRUE( fixture.setEvent( LiveOpsTestUtil::makeEvent( "no.push" ) ) == LiveOpsResult::Ok );

    fixture.update( kStart );
    fixture.update( kStart + Duration::fromMilliseconds( 1 ) );
    vector<LiveEventStart> listStart;
    fixture._service.takeStartedEvents( listStart );
    SW_REQUIRE_EQUAL( size_t( 1 ), listStart.size() );
    SW_EXPECT_EQUAL( string( "with.push" ), listStart[0]._eventID );
    SW_EXPECT_EQUAL( string( "push.title.key" ), listStart[0]._message._titleKey );
    SW_EXPECT_TRUE( kEnd == listStart[0]._windowEnd );
    SW_REQUIRE_EQUAL( size_t( 1 ), listStart[0]._listRegion.size() );

    LiveOpsFixture late;
    SW_EXPECT_TRUE( late.setEvent( withPush ) == LiveOpsResult::Ok );
    late.update( kStart + kStartGrace + Duration::fromMilliseconds( 1 ) );
    listStart.clear();
    late._service.takeStartedEvents( listStart );
    SW_EXPECT_TRUE( listStart.empty() );

    LiveOpsFixture inGrace;
    SW_EXPECT_TRUE( inGrace.setEvent( withPush ) == LiveOpsResult::Ok );
    inGrace.update( kStart + kStartGrace );
    inGrace._service.takeStartedEvents( listStart );
    SW_EXPECT_EQUAL( size_t( 1 ), listStart.size() ); // 설정이 준 유예의 끝까지는 알린다
}

/** @brief [LiveOpsLogicTest] 대상: 지역이 다르면 보이지 않고, 클라이언트에게 숨긴 이벤트는 서버 쪽 조회에서만 보인다 */
SW_TEST_CASE( LiveOpsLogicTest, AudienceFilters )
{
    LiveOpsFixture fixture;
    LiveEventDef   regional = LiveOpsTestUtil::makeEvent( "regional" );
    regional._listRegion.push_back( "kr" );
    LiveEventDef hidden    = LiveOpsTestUtil::makeEvent( "hidden" );
    hidden._bClientVisible = SW_FALSE;
    SW_EXPECT_TRUE( fixture.setEvent( regional ) == LiveOpsResult::Ok );
    SW_EXPECT_TRUE( fixture.setEvent( hidden ) == LiveOpsResult::Ok );
    fixture.update( kStart );

    SW_EXPECT_EQUAL( size_t( 1 ), fixture.active( "kr", kStart ).size() );
    SW_EXPECT_TRUE( fixture.active( "eu", kStart ).empty() );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture.active( "kr", kStart, false ).size() );
}

/** @brief [LiveOpsLogicTest] '@' 값: 원격 설정의 글로 풀고, 없는 키는 경고하고 그대로 둔다. 일반 값은 그대로다 */
SW_TEST_CASE( LiveOpsLogicTest, ParametersResolveRemoteConfig )
{
    SW_EXPECT_LOG( "LiveOpsLogic.LiveOpsRemoteConfigKey" );
    LiveOpsFixture fixture;
    fixture.setConfigText( "sale.percent", "30" );
    LiveEventDef definition = LiveOpsTestUtil::makeEvent();
    definition._listParameter.push_back( LiveOpsTestUtil::makeParameter( "percent", "@sale.percent" ) );
    definition._listParameter.push_back( LiveOpsTestUtil::makeParameter( "missing", "@no.such.key" ) );
    definition._listParameter.push_back( LiveOpsTestUtil::makeParameter( "plain", "literal" ) );
    SW_EXPECT_TRUE( fixture.setEvent( definition ) == LiveOpsResult::Ok );
    fixture.update( kStart );

    string value;
    SW_REQUIRE_TRUE( LiveOpsLogicTestAccess::tryGetParameter( fixture._service, "spring.sale", "percent", value ) );
    SW_EXPECT_EQUAL( string( "30" ), value );
    SW_REQUIRE_TRUE( LiveOpsLogicTestAccess::tryGetParameter( fixture._service, "spring.sale", "plain", value ) );
    SW_EXPECT_EQUAL( string( "literal" ), value );
    SW_REQUIRE_TRUE( LiveOpsLogicTestAccess::tryGetParameter( fixture._service, "spring.sale", "missing", value ) );
    SW_EXPECT_EQUAL( string( "@no.such.key" ), value );
    SW_EXPECT_FALSE( LiveOpsLogicTestAccess::tryGetParameter( fixture._service, "spring.sale", "none", value ) );
    SW_EXPECT_FALSE( LiveOpsLogicTestAccess::tryGetParameter( fixture._service, "none", "percent", value ) );
}

/**
 * @brief [LiveOpsLogicTest] '@' 값은 클라이언트에 보이는 원격 설정 키만 푼다: 숨은 서버 설정은 이벤트 정의로 읽어 낼 수 없다(그대로 둔다)
 * @details 변이: 보임 여부를 보지 않으면 운영자가 이벤트 매개변수 하나로 숨은 키의 값을 클라이언트에 내보낸다.
 */
SW_TEST_CASE( LiveOpsLogicTest, ParametersDoNotResolveHiddenRemoteConfig )
{
    SW_EXPECT_LOG( "LiveOpsLogic.LiveOpsRemoteConfigKey" );
    LiveOpsFixture fixture;
    fixture.setConfigText( "server.secret", "hidden-value", SW_FALSE );
    LiveEventDef definition = LiveOpsTestUtil::makeEvent();
    definition._listParameter.push_back( LiveOpsTestUtil::makeParameter( "leak", "@server.secret" ) );
    SW_EXPECT_TRUE( fixture.setEvent( definition ) == LiveOpsResult::Ok );
    fixture.update( kStart );

    string value;
    SW_REQUIRE_TRUE( LiveOpsLogicTestAccess::tryGetParameter( fixture._service, "spring.sale", "leak", value ) );
    SW_EXPECT_EQUAL( string( "@server.secret" ), value );
}

/** @brief [LiveOpsLogicTest] 긴급 스위치: 끄면 아무 이벤트도 보이지 않고 클라이언트가 다시 받게 알린다. 켜면 돌아온다 */
SW_TEST_CASE( LiveOpsLogicTest, KillSwitchHidesEverything )
{
    LiveOpsFixture fixture;
    SW_EXPECT_TRUE( fixture.setEvent( LiveOpsTestUtil::makeEvent() ) == LiveOpsResult::Ok );
    fixture.update( kStart );
    (void)fixture._service.takeStateChange();

    fixture.setKillSwitch( false );
    fixture.update( kStart + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( fixture._service.takeStateChange() );
    SW_EXPECT_TRUE( fixture.active( "kr", kStart + Duration::fromMilliseconds( 1 ) ).empty() );
    SW_EXPECT_FALSE( fixture._service.isEventActive( "spring.sale", kPlayer, "kr", 0, kStart + Duration::fromMilliseconds( 1 ) ) );

    fixture.setKillSwitch( true );
    fixture.update( kStart + Duration::fromMilliseconds( 2 ) );
    SW_EXPECT_TRUE( fixture._service.takeStateChange() );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.active( "kr", kStart + Duration::fromMilliseconds( 2 ) ).size() );
}

/** @brief [LiveOpsLogicTest] JSON 입구: 같은 규칙으로 저장하고 내보낸 JSON 을 다시 넣어도 같다. 깨진 JSON 은 Invalid 다 */
SW_TEST_CASE( LiveOpsLogicTest, JSONRoundTrip )
{
    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_LOG( "Serialization.NotRead" ); // 깨진 JSON 은 엄격한 읽기가 어느 형식인지 더해 알린다
    LiveOpsFixture fixture;
    SW_EXPECT_TRUE( fixture.setEvent( LiveOpsTestUtil::makeEvent() ) == LiveOpsResult::Ok );
    fixture.update( kStart );
    vector<string> listJSON;
    fixture._service.collectEventJSON( listJSON );
    SW_REQUIRE_EQUAL( size_t( 1 ), listJSON.size() );

    fixture._service.setEventJSON( listJSON[0], makeGM(), "m", kStart, 6 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.takeResult() == LiveOpsResult::Ok );

    fixture._service.setEventJSON( "{ not json", makeGM(), "m", kStart, 7 );
    SW_EXPECT_TRUE( fixture.takeResult().hasError( OnlineError::kInvalidRequest ) );
}

/** @brief [LiveOpsLogicTest] 클라이언트의 이벤트 캐시는 열린 이벤트 응답만 고친다. 기기 등록 응답(빈 목록)이 캐시를 지우지 않는다 */
SW_TEST_CASE( LiveOpsLogicTest, DeviceReplyKeepsTheEventCache )
{
    LiveOpsClient     client;
    LiveOpsStateReply stateReply;
    stateReply._listEvent.emplace_back()._type = "double_xp";
    client.onCallSucceeded( NetMessageKey<LiveOpsGetLiveStateMethod>{}, LiveOpsStateRequest{}, stateReply );
    SW_EXPECT_TRUE( client.hasEventType( "double_xp" ) );
    const uint64 revision = getRevision( client );

    client.onCallSucceeded( NetMessageKey<LiveOpsRegisterDeviceMethod>{}, PushDeviceRegistration{}, OnlineNoBody{} );
    SW_EXPECT_TRUE( client.hasEventType( "double_xp" ) );
    SW_EXPECT_EQUAL( revision, getRevision( client ) );
}

/** @brief [LiveOpsLogicTest] 클라이언트는 끝 쪽까지 모은 뒤에만 캐시를 바꾼다. 다음 쪽을 받지 못하면 이전 목록을 두고, 늦게 온 쪽은 버린다 */
SW_TEST_CASE( LiveOpsLogicTest, FailedNextPageKeepsTheEventCache )
{
    SW_EXPECT_LOG( "LiveOpsClient.StatePageFailed" );
    LiveOpsClient     client; // 서비스 클라이언트가 없어 다음 쪽 요청은 바로 실패한다
    LiveOpsStateReply whole;
    whole._listEvent.emplace_back()._type = "double_xp";
    client.onCallSucceeded( NetMessageKey<LiveOpsGetLiveStateMethod>{}, LiveOpsStateRequest{}, whole );
    const uint64 revision = getRevision( client );

    LiveOpsStateReply firstPage;
    firstPage._listEvent.emplace_back()._type = "shop_sale";
    firstPage._nextEventID                    = "event.1";
    client.onCallSucceeded( NetMessageKey<LiveOpsGetLiveStateMethod>{}, LiveOpsStateRequest{}, firstPage );
    LiveOpsStateRequest lateRequest;
    lateRequest._afterEventID = "event.1";
    client.onCallSucceeded( NetMessageKey<LiveOpsGetLiveStateMethod>{}, lateRequest, LiveOpsStateReply{} );
    SW_EXPECT_TRUE( client.hasEventType( "double_xp" ) );
    SW_EXPECT_FALSE( client.hasEventType( "shop_sale" ) );
    SW_EXPECT_EQUAL( revision, getRevision( client ) );
}

SW_TEST_FILE_END()
