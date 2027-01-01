#include "pch.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IStaffDirectory.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ChannelLogic.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/FakeLiveEventQuery.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestChannelLogic )
using namespace sw;

namespace
{
    /** @struct ChannelLogicTestAccess @brief `ChannelLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ChannelLogicTestAccess
    {
        static constexpr const utf8* kGetQueuedChannel = "getQueuedChannel";

        static uint32 getQueuedChannel( const ChannelLogic& self, AccountID accountID ) { return test::ReflectedMethod<uint32( AccountID )>::call( self, kGetQueuedChannel, accountID ); }
    };
} // namespace

// ChannelLogicTest — 채널 좌석의 상한 · 대기열, 파티 함께 이동, 추방 뒤 재입장 금지, 점검 비우기, 운영자 조치 권한(nogpu).

namespace
{
    constexpr sw::UnixMilliseconds kNow{ 1700000000000ll };

    sw::ChannelSettings makePolicy()
    {
        sw::ChannelSettings policy;
        policy._busyPercent         = 50;
        policy._crowdedPercent      = 100;
        policy._queueCapacity       = 2;
        policy._queueTimeout        = sw::Duration::fromMilliseconds( 1000 );
        policy._queueReportInterval = sw::Duration::fromMilliseconds( 100 );
        policy._operatorMaxMute     = sw::Duration::fromMilliseconds( 1000 );
        policy._kickBanDuration     = sw::Duration::fromMilliseconds( 1000 );
        policy._sanctionRecheck     = sw::Duration::fromMilliseconds( 1000 );
        for ( uint32 number = 1; number <= 2; ++number )
        {
            sw::ChannelDef def;
            def._number            = number;
            def._capacity          = 2;
            def._experiencePercent = 100;
            policy._listChannel.push_back( def );
        }
        return policy;
    }

    sw::vector<sw::ChannelQueueChange> takeQueueChanges( sw::ChannelLogic& logic )
    {
        sw::vector<sw::ChannelQueueChange> listChange;
        logic.takeQueueChanges( listChange );
        return listChange;
    }

    /** @brief 계정 하나만 GM 입니다. */
    class FixedStaffDirectory final : public sw::IStaffDirectory
    {
    public:
        explicit FixedStaffDirectory( sw::AccountID staffID )
            : _staffID{ staffID }
        {
        }

        sw::ServiceStoreResult readIsStaff( sw::IServiceStoreConnection& /*connection*/, sw::AccountID accountID, bool& outbStaff ) const override
        {
            outbStaff = accountID == _staffID;
            return sw::ServiceStoreResult::Ok;
        }

    private:
        sw::AccountID _staffID;
    };
} // namespace

/** @brief [ChannelLogicTest] 채널 화면이 읽는 클라이언트 상태는 목록 · 이동 응답마다 판이 오르고, 닫힌 채널과 지금 채널은 고를 수 없다 */
SW_TEST_CASE( ChannelLogicTest, ClientChannelStateForScreen )
{
    sw::ServerDirectoryClient client;
    sw::ChannelListReply      list;
    for ( uint32 number = 1; number <= 3; ++number )
    {
        sw::ChannelEntry entry;
        entry._number = number;
        entry._bOpen  = number == 3 ? SW_FALSE : SW_TRUE;
        list._listChannel.push_back( entry );
    }
    list._currentNumber = 1;

    const uint64 before = client.getChannelRevision();
    client.onCallSucceeded( sw::NetMessageKey<sw::ServerDirectoryListChannelsMethod>{}, sw::OnlineNoBody{}, list );
    SW_EXPECT_TRUE( client.getChannelRevision() > before );
    SW_EXPECT_FALSE( client.getChannelList()._listChannel[0].canEnterFrom( client.getChannelNumber() ) );
    SW_EXPECT_TRUE( client.getChannelList()._listChannel[1].canEnterFrom( client.getChannelNumber() ) );
    SW_EXPECT_FALSE( client.getChannelList()._listChannel[2].canEnterFrom( client.getChannelNumber() ) );

    sw::ChannelReply moved;
    moved._number        = 2;
    moved._channelResult = sw::ChannelResult::Ok;
    const uint64 listed  = client.getChannelRevision();
    client.onCallSucceeded( sw::NetMessageKey<sw::ServerDirectoryEnterChannelMethod>{}, sw::ChannelRequest{}, moved );
    SW_EXPECT_TRUE( client.getChannelRevision() > listed );
    SW_EXPECT_EQUAL( uint32{ 2 }, client.getChannelNumber() );
}

/** @brief [ChannelLogicTest] 채널 수는 설정이 정한다 — 옛 상한 32 를 넘는 채널도 서버가 모두 목록에 싣고 응답이 그대로 돌아온다 */
SW_TEST_CASE( ChannelLogicTest, ChannelsPastTheOldCapAreListed )
{
    constexpr uint32    kChannelCount = 200;
    sw::ChannelSettings policy        = makePolicy();
    for ( uint32 number = static_cast<uint32>( policy._listChannel.size() ) + 1; number <= kChannelCount; ++number )
    {
        sw::ChannelDef def = policy._listChannel[0];
        def._number        = number;
        policy._listChannel.push_back( def );
    }
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    sw::ChannelListReply reply;
    logic.makeEntries( reply._listChannel );
    SW_EXPECT_EQUAL( size_t{ kChannelCount }, reply._listChannel.size() );
    sw::test::NetBodyTestUtil::expectPayloadRoundTrips( reply );
}

/** @brief [ChannelLogicTest] 클라이언트의 대기 표시는서버가 알린 상태를 그대로 따른다 — 시한 · 닫힘으로 빠지면 까닭이 남고, 끊기면 비운다 */
SW_TEST_CASE( ChannelLogicTest, ClientFollowsQueueNotices )
{
    sw::ServerDirectoryClient client;
    sw::ChannelReply          state;
    state._number        = 1;
    state._queuedNumber  = 2;
    state._queuePosition = 1;
    state._channelResult = sw::ChannelResult::Queued;
    client.onCallSucceeded( sw::NetMessageKey<sw::ServerDirectoryEnterChannelMethod>{}, sw::ChannelRequest{}, state );
    SW_EXPECT_EQUAL( 1u, client.getChannelNumber() );
    SW_EXPECT_EQUAL( 2u, client.getQueuedChannelNumber() );

    // 기다리는 채로 다른 채널에 거절됐다. 서버의 대기는 그대로다
    state._channelResult = sw::ChannelResult::Banned;
    client.onCallSucceeded( sw::NetMessageKey<sw::ServerDirectoryEnterChannelMethod>{}, sw::ChannelRequest{}, state );
    SW_EXPECT_EQUAL( 2u, client.getQueuedChannelNumber() );

    const uint64 waiting = client.getChannelRevision();
    state._queuedNumber  = 0;
    state._queuePosition = 0;
    state._channelResult = sw::ChannelResult::QueueTimedOut;
    client.onPush( sw::NetMessageKey<sw::ServerDirectoryChannelChangedPush>{}, state );
    SW_EXPECT_TRUE( client.getChannelRevision() > waiting );
    SW_EXPECT_EQUAL( 1u, client.getChannelNumber() );
    SW_EXPECT_EQUAL( 0u, client.getQueuedChannelNumber() );
    SW_EXPECT_TRUE( client.getQueueDropReason() == sw::optional<sw::ChannelResult>( sw::ChannelResult::QueueTimedOut ) );

    // 다음 요청의 답이 까닭을 지운다
    state._queuedNumber  = 2;
    state._channelResult = sw::ChannelResult::Queued;
    client.onCallSucceeded( sw::NetMessageKey<sw::ServerDirectoryEnterChannelMethod>{}, sw::ChannelRequest{}, state );
    SW_EXPECT_FALSE( client.getQueueDropReason().has_value() );

    sw::OnlineServiceClient connection;
    client.onClientDisconnected( connection );
    SW_EXPECT_EQUAL( 0u, client.getQueuedChannelNumber() );
    SW_EXPECT_EQUAL( 0u, client.getChannelNumber() );
}

/**
 * @brief [ChannelLogicTest] 서버가 정한 혼잡 단계는 열거자이고 화면의 글 키는 그 열거자의 이름이다
 * @details 결함: 서버가 보낸 번호로 화면의 이름 표를 읽어, 단계의 차례가 바뀌면 다른 이름이 보였다. 열거자 밖 값(다른 판의 서버)은 가까운 단계가 아니라 모르는 값의 글이다.
 */
SW_TEST_CASE( ChannelLogicTest, CrowdLevelIsNamedByItsEnumerator )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    const auto findCrowdLevel = [&logic]()
    {
        sw::vector<sw::ChannelEntry> listEntry;
        logic.makeEntries( listEntry );
        return listEntry[0]._crowdLevel;
    };
    SW_EXPECT_TRUE( findCrowdLevel() == sw::ChannelCrowdLevel::Smooth );
    SW_EXPECT_TRUE( logic.enter( { 1 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( findCrowdLevel() == sw::ChannelCrowdLevel::Normal );
    SW_EXPECT_TRUE( logic.enter( { 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( findCrowdLevel() == sw::ChannelCrowdLevel::Crowded );

    SW_EXPECT_EQUAL( sw::string( "Enum.ChannelCrowdLevel.Crowded" ), sw::LocalizedText::makeEnumKey( findCrowdLevel() ) );
    SW_EXPECT_EQUAL( sw::string( "Enum.ChannelCrowdLevel.Smooth" ), sw::LocalizedText::makeEnumKey( sw::ChannelCrowdLevel::Smooth ) );
    SW_EXPECT_EQUAL( sw::string( "Enum.Unknown" ), sw::LocalizedText::makeEnumKey( static_cast<sw::ChannelCrowdLevel>( 200 ) ) );
}

/**
 * @brief [ChannelLogicTest] 대기열에 서고 빠지는 길은 모두 바뀜을 남긴다
 * @details 결함: 시한 · 닫힘 · 줄 옮기기로 빠진 계정과 파티장을 따라 선 계정에게 알림이 가지 않아 클라이언트가 대기가 끝난 것을 몰랐다.
 */
SW_TEST_CASE( ChannelLogicTest, EveryQueueExitIsReported )
{
    sw::ChannelSettings policy = makePolicy();
    policy._queueCapacity      = 4;
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 2, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( takeQueueChanges( logic ).empty() ); // 바로 앉으면 대기가 없다

    SW_EXPECT_TRUE( logic.enter( { 5, 6 }, 1, kNow ) == sw::ChannelResult::Queued );
    sw::vector<sw::ChannelQueueChange> listChange = takeQueueChanges( logic );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listChange.size() ); // 함께 선 파티원도 안다
    SW_EXPECT_EQUAL( uint64{ 6 }, listChange[1]._accountID );
    SW_EXPECT_TRUE( listChange[1]._result == sw::ChannelResult::Queued );
    SW_EXPECT_TRUE( logic.enter( { 5, 6 }, 1, kNow ) == sw::ChannelResult::Queued );
    SW_EXPECT_TRUE( takeQueueChanges( logic ).empty() ); // 다시 불러도 선 자리 그대로다

    logic.leave( 6 );
    listChange = takeQueueChanges( logic );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listChange.size() );
    SW_EXPECT_TRUE( listChange[0]._result == sw::ChannelResult::Ok );

    logic.update( kNow + policy._queueTimeout );
    listChange = takeQueueChanges( logic );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listChange.size() );
    SW_EXPECT_EQUAL( uint64{ 5 }, listChange[0]._accountID );
    SW_EXPECT_TRUE( listChange[0]._result == sw::ChannelResult::QueueTimedOut );
    SW_EXPECT_EQUAL( 0u, logic.makeReply( 5, listChange[0]._result )._queuedNumber );

    // 이미 그 채널에 앉은 멤버는 묶음이 앉을 때 이동이 없다. 대기가 끝난 것은 바뀜으로만 안다
    SW_EXPECT_TRUE( logic.enter( { 1, 3 }, 1, kNow ) == sw::ChannelResult::Queued );
    logic.leave( 2 );
    sw::vector<sw::ChannelMove> listMove;
    logic.takeMoves( listMove );
    (void)takeQueueChanges( logic );
    logic.update( kNow );
    logic.takeMoves( listMove );
    SW_EXPECT_EQUAL( size_t{ 1 }, listMove.size() );
    listChange = takeQueueChanges( logic );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listChange.size() );
    SW_EXPECT_EQUAL( uint64{ 1 }, listChange[0]._accountID );
    SW_EXPECT_TRUE( listChange[0]._result == sw::ChannelResult::Ok );

    SW_EXPECT_TRUE( logic.enter( { 7 }, 1, kNow ) == sw::ChannelResult::Queued );
    (void)takeQueueChanges( logic );
    logic.setClosed( 1, true, kNow );
    listChange = takeQueueChanges( logic );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listChange.size() );
    SW_EXPECT_EQUAL( uint64{ 7 }, listChange[0]._accountID );
    SW_EXPECT_TRUE( listChange[0]._result == sw::ChannelResult::Closed );
}

/** @brief [ChannelLogicTest] 앞사람이 빠져 당겨진 순번은 주기마다 한 번, 당겨진 사람에게만 알린다. 클라이언트는 그 순번을 보인다 */
SW_TEST_CASE( ChannelLogicTest, MovedQueuePositionIsReportedPerInterval )
{
    sw::ChannelSettings policy = makePolicy();
    policy._queueCapacity      = 4;
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    for ( sw::AccountID accountID = 3; accountID <= 6; ++accountID )
    {
        SW_EXPECT_TRUE( logic.enter( { accountID }, 1, kNow ) == sw::ChannelResult::Queued );
    }
    logic.update( kNow );
    (void)takeQueueChanges( logic );

    logic.leave( 4 );
    logic.leave( 5 );
    (void)takeQueueChanges( logic );
    logic.update( kNow + sw::Duration::fromMilliseconds( 50 ) );
    SW_EXPECT_TRUE( takeQueueChanges( logic ).empty() ); // 주기 안에는 모은다

    logic.update( kNow + policy._queueReportInterval );
    const sw::vector<sw::ChannelQueueChange> listChange = takeQueueChanges( logic );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listChange.size() ); // 맨 앞의 3 은 그대로라 받지 않는다
    SW_EXPECT_EQUAL( uint64{ 6 }, listChange[0]._accountID );

    sw::ServerDirectoryClient client;
    client.onPush( sw::NetMessageKey<sw::ServerDirectoryChannelChangedPush>{}, logic.makeReply( 6, listChange[0]._result ) );
    SW_EXPECT_EQUAL( 1u, client.getQueuedChannelNumber() );
    SW_EXPECT_EQUAL( 2, client.getQueuePosition() );

    logic.update( kNow + policy._queueReportInterval * 2 );
    SW_EXPECT_TRUE( takeQueueChanges( logic ).empty() ); // 그대로면 다시 알리지 않는다
}

/** @brief [ChannelLogicTest] 가득 찬 채널은 대기열에 서고, 자리가 나면 먼저 선 사람이 앉는다. 대기열 상한을 넘으면 거절한다 */
SW_TEST_CASE( ChannelLogicTest, FullChannelQueuesInOrder )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow ) == sw::ChannelResult::Queued );
    SW_EXPECT_EQUAL( 1, logic.makeReply( 3, sw::ChannelResult::Queued )._queuePosition );
    SW_EXPECT_TRUE( logic.enter( { 4 }, 1, kNow ) == sw::ChannelResult::Queued );
    // 다시 불러도 선 자리를 지키고, 이미 앉은 계정의 입장은 성공이다
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow ) == sw::ChannelResult::Queued );
    SW_EXPECT_EQUAL( 1, logic.makeReply( 3, sw::ChannelResult::Queued )._queuePosition );
    SW_EXPECT_TRUE( logic.enter( { 1 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 5 }, 1, kNow ) == sw::ChannelResult::Full );
    logic.leave( 1 );
    logic.update( kNow );
    SW_EXPECT_EQUAL( 1u, logic.getChannelOf( 3 ) );
    SW_EXPECT_EQUAL( 1u, ChannelLogicTestAccess::getQueuedChannel( logic, 4 ) );
    logic.update( kNow + sw::Duration::fromMilliseconds( 1000 ) );
    SW_EXPECT_EQUAL( 0u, ChannelLogicTestAccess::getQueuedChannel( logic, 4 ) ); // 대기 시한
}

/** @brief [ChannelLogicTest] 자동 배정이 묻는 지금 자리는 대기 중인 채널(순번까지)이 앉은 채널보다 먼저다. 채널 밖이면 비어 있어 배정이 이어진다 */
SW_TEST_CASE( ChannelLogicTest, SeatTellsTheChannelThePlayerChose )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    SW_EXPECT_FALSE( logic.findSeat( 5 ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 2, kNow ) == sw::ChannelResult::Ok );
    const sw::optional<sw::ChannelReply> seated = logic.findSeat( 1 );
    SW_REQUIRE_TRUE( seated.has_value() );
    SW_EXPECT_EQUAL( 2u, seated->_number );
    SW_EXPECT_TRUE( seated->_channelResult == sw::ChannelResult::Ok );

    SW_EXPECT_TRUE( logic.enter( { 3 }, 2, kNow ) == sw::ChannelResult::Queued );
    SW_EXPECT_TRUE( logic.enter( { 4 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 4 }, 2, kNow ) == sw::ChannelResult::Queued );
    const sw::optional<sw::ChannelReply> queued = logic.findSeat( 4 );
    SW_REQUIRE_TRUE( queued.has_value() );
    SW_EXPECT_EQUAL( 1u, queued->_number ); // 기다리는 동안에도 앉은 자리는 그대로다
    SW_EXPECT_EQUAL( 2u, queued->_queuedNumber );
    SW_EXPECT_EQUAL( 2, queued->_queuePosition );
    SW_EXPECT_TRUE( queued->_channelResult == sw::ChannelResult::Queued );
}

/** @brief [ChannelLogicTest] 채널마다 대기열이 따로다 — 막힌 채널이 다른 채널의 대기를 막지 않고, 묶음은 함께 앉고, 떠난 사람 몫은 대기 인원에서 빠진다 */
SW_TEST_CASE( ChannelLogicTest, QueuesAreSeparatePerChannel )
{
    sw::ChannelSettings policy = makePolicy();
    policy._queueCapacity      = 4;
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3, 4 }, 2, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 5, 6 }, 1, kNow ) == sw::ChannelResult::Queued );
    SW_EXPECT_TRUE( logic.enter( { 7 }, 1, kNow ) == sw::ChannelResult::Queued );
    SW_EXPECT_EQUAL( 2, logic.makeReply( 7, sw::ChannelResult::Queued )._queuePosition );
    SW_EXPECT_TRUE( logic.enter( { 8 }, 2, kNow ) == sw::ChannelResult::Queued );
    SW_EXPECT_EQUAL( 1, logic.makeReply( 8, sw::ChannelResult::Queued )._queuePosition );

    logic.leave( 1 ); // 한 자리로는 5 · 6 묶음이 앉지 못하고, 뒤의 7 도 앞지르지 않는다
    logic.leave( 3 );
    logic.update( kNow );
    SW_EXPECT_EQUAL( 0u, logic.getChannelOf( 7 ) );
    SW_EXPECT_EQUAL( 2u, logic.getChannelOf( 8 ) );
    SW_EXPECT_EQUAL( 0u, ChannelLogicTestAccess::getQueuedChannel( logic, 8 ) );

    logic.leave( 6 ); // 남은 5 가 앉고, 7 은 자리가 없어 앞에 선다
    logic.update( kNow );
    SW_EXPECT_EQUAL( 1u, logic.getChannelOf( 5 ) );
    SW_EXPECT_TRUE( logic.enter( { 7 }, 1, kNow ) == sw::ChannelResult::Queued );
    SW_EXPECT_EQUAL( 1, logic.makeReply( 7, sw::ChannelResult::Queued )._queuePosition );
    SW_EXPECT_TRUE( logic.enter( { 9, 10 }, 1, kNow ) == sw::ChannelResult::Queued ); // 떠난 6 · 앉은 5 몫이 비어 상한 4 안이다
    SW_EXPECT_TRUE( logic.enter( { 9, 10 }, 2, kNow ) == sw::ChannelResult::Queued ); // 채널을 바꾸면 앞 대기열에서 빠진다
    SW_EXPECT_EQUAL( 2u, ChannelLogicTestAccess::getQueuedChannel( logic, 9 ) );

    logic.setClosed( 1, true, kNow );
    SW_EXPECT_EQUAL( 0u, ChannelLogicTestAccess::getQueuedChannel( logic, 7 ) ); // 닫은 채널의 대기만 버린다
    SW_EXPECT_EQUAL( 2u, ChannelLogicTestAccess::getQueuedChannel( logic, 10 ) );
}

/** @brief [ChannelLogicTest] 채널 경험치 이벤트는 열린 동안에만 그 채널의 배율을 곱한다. 배율 없는 이벤트 설정은 거절한다 */
SW_TEST_CASE( ChannelLogicTest, ExperienceEventAppliesOnlyWhileOpen )
{
    sw::ChannelSettings policy                       = makePolicy();
    policy._listChannel[1]._experiencePercent      = 150;
    policy._listChannel[1]._experienceEvent        = "bonus";
    policy._listChannel[1]._eventExperiencePercent = 200;
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    sw::test::FakeLiveEventQuery events;
    SW_EXPECT_EQUAL( 150, logic.computeExperiencePercent( 2, 1, kNow, &events ) );
    events._openEvent = "bonus";
    SW_EXPECT_EQUAL( 300, logic.computeExperiencePercent( 2, 1, kNow, &events ) );
    SW_EXPECT_EQUAL( 100, logic.computeExperiencePercent( 1, 1, kNow, &events ) ); // 이벤트 없는 채널
    SW_EXPECT_EQUAL( 100, logic.computeExperiencePercent( 0, 1, kNow, &events ) ); // 채널 밖
    SW_EXPECT_EQUAL( 150, logic.computeExperiencePercent( 2, 1, kNow, nullptr ) ); // 라이브 운영이 없는 서버

    policy._listChannel[1]._eventExperiencePercent = 0;
    sw::ChannelLogic refused;
    SW_EXPECT_FALSE( refused.initialize( policy ).has_value() );
}

/** @brief [ChannelLogicTest] 사람끼리의 피해는 둘이 같은 PK 채널에 앉아 있을 때만이다. 채널이 꺼진 서버는 막지 않는다 */
SW_TEST_CASE( ChannelLogicTest, PlayerKillNeedsSameKillChannel )
{
    sw::ChannelSettings policy             = makePolicy();
    policy._listChannel[1]._bPlayerKill  = true;
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 1, 2 ) == false ); // 평화 채널
    SW_EXPECT_TRUE( logic.enter( { 1 }, 2, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 1, 2 ) == false ); // 다른 채널
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 2, 1 ) == false );
    SW_EXPECT_TRUE( logic.enter( { 2 }, 2, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 1, 2 ) );
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 1, 3 ) == false ); // 채널 밖 대상
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 3, 4 ) == false );

    sw::ChannelLogic off;
    SW_REQUIRE_TRUE( off.initialize( sw::ChannelSettings{} ).has_value() );
    SW_EXPECT_TRUE( off.isPlayerKillAllowed( 1, 2 ) );
}

/** @brief [ChannelLogicTest] 추방한 계정은 그 채널에만 시한까지 못 들어온다. 점검으로 닫으면 사람이 열린 채널로 옮겨지고 닫힌 채널은 받지 않는다 */
SW_TEST_CASE( ChannelLogicTest, KickAndDrain )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    logic.kick( 2, kNow );
    SW_EXPECT_EQUAL( 0u, logic.getChannelOf( 2 ) );
    SW_EXPECT_TRUE( logic.isKicked( 2, 1, kNow ) );
    SW_EXPECT_FALSE( logic.isKicked( 2, 2, kNow ) );
    SW_EXPECT_FALSE( logic.isKicked( 2, 1, kNow + sw::Duration::fromMilliseconds( 1000 ) ) );

    logic.setClosed( 1, true, kNow );
    SW_EXPECT_EQUAL( 2u, logic.getChannelOf( 1 ) );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow ) == sw::ChannelResult::Closed );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 9, kNow ) == sw::ChannelResult::UnknownChannel );
}

/** @brief [ChannelLogicTest] 비우기는 입장 조건이 있는 채널이나 추방당한 채널로 옮기지 않고, 채널마다의 추방은 서로를 지우지 않는다 */
SW_TEST_CASE( ChannelLogicTest, DrainKeepsEntryChecks )
{
    sw::ChannelSettings policy             = makePolicy();
    policy._listChannel[1]._requiredStat = "arena_kills";
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1 }, 1, kNow ) == sw::ChannelResult::Ok );
    logic.setClosed( 1, true, kNow );
    SW_EXPECT_EQUAL( 0u, logic.getChannelOf( 1 ) );

    logic.setClosed( 1, false, kNow );
    SW_EXPECT_TRUE( logic.enter( { 2 }, 2, kNow ) == sw::ChannelResult::Ok );
    logic.kick( 2, kNow );
    SW_EXPECT_TRUE( logic.enter( { 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    logic.kick( 2, kNow );
    SW_EXPECT_TRUE( logic.isKicked( 2, 1, kNow ) );
    SW_EXPECT_TRUE( logic.isKicked( 2, 2, kNow ) );
}

/** @brief [ChannelLogicTest] 번호가 겹치거나 시한이 빠진 설정은 받지 않는다 */
SW_TEST_CASE( ChannelLogicTest, RefusesBadSettings )
{
    sw::ChannelSettings duplicated          = makePolicy();
    duplicated._listChannel[1]._number    = 1;
    sw::ChannelSettings noSpan              = makePolicy();
    noSpan._queueTimeout                  = sw::Duration::zero();
    sw::ChannelLogic logic;
    SW_EXPECT_FALSE( logic.initialize( duplicated ).has_value() );
    SW_EXPECT_FALSE( logic.initialize( noSpan ).has_value() );
}

/** @brief [ChannelLogicTest] 운영자 조치는 둘 다 그 채널에 앉아 있어야 하고, 자기 자신과 상한을 넘는 채팅 금지는 거절한다 */
SW_TEST_CASE( ChannelLogicTest, ModerationNeedsSameChannelAndCap )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 2, kNow ) == sw::ChannelResult::Ok );

    sw::ChannelModerateRequest request;
    request._targetID      = 2;
    request._number        = 1;
    request._lengthSeconds = 1; // 상한 1000ms
    request._action        = sw::ChannelModerateAction::Mute;
    SW_EXPECT_TRUE( logic.evaluateModeration( 1, request ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.evaluateModeration( 3, request ) == sw::ChannelResult::NotInChannel );
    SW_EXPECT_TRUE( logic.evaluateModeration( 2, request ) == sw::ChannelResult::NotAllowed );
    request._lengthSeconds = 2;
    SW_EXPECT_TRUE( logic.evaluateModeration( 1, request ) == sw::ChannelResult::NotAllowed );
}

/** @brief [ChannelLogicTest] 그 채널의 운영자만 채팅 금지를 걸고, 같은 채널 운영자 · GM 은 대상이 아니며, 더 긴 제재는 줄이지 못한다 */
SW_TEST_CASE( ChannelLogicTest, OnlyChannelOperatorModerates )
{
    constexpr uint64              kOperatorID = 10;
    constexpr uint64              kTargetID   = 20;
    sw::MemoryServiceDatabase     database;
    sw::ServiceChannelOperatorRecord record;
    record._listChannel.push_back( 1 );
    sw::ServiceTransaction assign;
    sw::ServiceSanctionStore::stageOperator( assign, kOperatorID, record, 0 );
    SW_REQUIRE_TRUE( database.commit( assign ) == sw::ServiceStoreResult::Ok );

    sw::ChannelModerateRequest request;
    request._targetID      = kTargetID;
    request._number        = 1;
    request._lengthSeconds = 30;
    request._action        = sw::ChannelModerateAction::Mute;
    const sw::UnixMilliseconds until = kNow + sw::Duration::fromSeconds( 30 );
    sw::ChannelResult          result{ sw::ChannelResult::Ok };

    const FixedStaffDirectory staff{ kTargetID };
    SW_EXPECT_TRUE( sw::ChannelModeration::apply( database, &staff, kOperatorID, request, kNow, result ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( result == sw::ChannelResult::NotAllowed );
    SW_EXPECT_TRUE( sw::ChannelModeration::apply( database, nullptr, kTargetID, request, kNow, result ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( result == sw::ChannelResult::NotAllowed );

    SW_EXPECT_TRUE( sw::ChannelModeration::apply( database, nullptr, kOperatorID, request, kNow, result ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( result == sw::ChannelResult::Ok );
    sw::ServiceSanctionState state;
    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::readState( database, kTargetID, state ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getScopedUntil( state, sw::ServiceScopedSanctionType::ChatMute, "channel.0000000000000001", {}, kNow ) == until );

    request._lengthSeconds = 1;
    SW_EXPECT_TRUE( sw::ChannelModeration::apply( database, nullptr, kOperatorID, request, kNow, result ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( result == sw::ChannelResult::NotAllowed );
    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::readState( database, kTargetID, state ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getScopedUntil( state, sw::ServiceScopedSanctionType::ChatMute, "channel.0000000000000001", {}, kNow ) == until );

    request._number = 2; // 맡지 않은 채널
    SW_EXPECT_TRUE( sw::ChannelModeration::apply( database, nullptr, kOperatorID, request, kNow, result ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( result == sw::ChannelResult::NotAllowed );
}

/** @brief [ChannelLogicTest] 제재 다시 읽기는 주기마다 앉은 사람을 묶음으로 나눠 한 번씩 내고, 읽는 사이 채널을 옮긴 사람은 내보내지 않는다 */
SW_TEST_CASE( ChannelLogicTest, RecheckRunsInBatchesAndKeepsMovedAccounts )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 2, kNow ) == sw::ChannelResult::Ok );

    sw::vector<sw::ChannelLogic::Seat> listFirst;
    sw::vector<sw::ChannelLogic::Seat> listSecond;
    sw::vector<sw::ChannelLogic::Seat> listThird;
    logic.takeRecheckSeats( kNow, 2, listFirst );
    logic.takeRecheckSeats( kNow, 2, listSecond );
    logic.takeRecheckSeats( kNow, 2, listThird );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listFirst.size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSecond.size() );
    SW_EXPECT_TRUE( listThird.empty() ); // 이번 회차는 끝났다
    const uint64 accountSum = listFirst[0]._accountID + listFirst[1]._accountID + listSecond[0]._accountID;
    SW_EXPECT_EQUAL( uint64{ 6 }, accountSum );

    SW_EXPECT_TRUE( logic.enter( { 1 }, 2, kNow ) == sw::ChannelResult::Ok );
    logic.leaveSeat( sw::ChannelLogic::Seat{ 1, 1 } ); // 채널 1 의 금지를 읽는 사이 2 로 옮겼다
    SW_EXPECT_EQUAL( 2u, logic.getChannelOf( 1 ) );
    logic.leaveSeat( sw::ChannelLogic::Seat{ 2, 1 } );
    SW_EXPECT_EQUAL( 0u, logic.getChannelOf( 2 ) );

    logic.takeRecheckSeats( kNow + sw::Duration::fromMilliseconds( 1000 ), 8, listThird );
    SW_EXPECT_EQUAL( size_t{ 2 }, listThird.size() );
    const sw::UnixMilliseconds past = kNow - sw::Duration::fromHours( 1 );
    logic.takeRecheckSeats( past, 8, listThird ); // 시계가 되돌아가도 멈추지 않는다
    SW_EXPECT_EQUAL( size_t{ 2 }, listThird.size() );
}

/** @brief [ChannelLogicTest] 입장 요청 없이 앉힌 계정(닫은 채널에서 옮김 · 대기열에서 앉힘)은 다음 회차를 기다리지 않고 바로 제재 다시 읽기에 오른다 */
SW_TEST_CASE( ChannelLogicTest, SeatsWithoutEntryRequestAreRecheckedAtOnce )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow ) == sw::ChannelResult::Queued );
    sw::vector<sw::ChannelLogic::Seat> listSeat;
    logic.takeRecheckSeats( kNow, 8, listSeat );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSeat.size() ); // 이번 회차는 끝났다. 다음 회차는 1 초 뒤다

    logic.leave( 2 );
    logic.update( kNow );
    logic.takeRecheckSeats( kNow, 8, listSeat );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSeat.size() );
    SW_EXPECT_EQUAL( uint64{ 3 }, listSeat[0]._accountID );
    SW_EXPECT_EQUAL( 1u, listSeat[0]._number );

    SW_EXPECT_TRUE( logic.enter( { 4 }, 2, kNow ) == sw::ChannelResult::Ok );
    logic.setClosed( 1, true, kNow ); // 채널 2 에 한 자리뿐이라 한 명은 채널 밖이다
    logic.takeRecheckSeats( kNow, 8, listSeat );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSeat.size() );
    SW_EXPECT_EQUAL( 2u, listSeat[0]._number );
}

SW_TEST_FILE_END()
