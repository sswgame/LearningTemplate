#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventQuery.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IStaffDirectory.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ChannelLogic.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanction.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestChannelLogic )

// ChannelLogicTest — 채널 좌석의 상한 · 대기열, 파티 함께 이동, 추방 뒤 재입장 금지, 점검 비우기, 운영자 조치 권한(nogpu).

namespace
{
    constexpr sw::UnixMilliseconds kNow{ 1700000000000ll };

    sw::ChannelPolicy makePolicy()
    {
        sw::ChannelPolicy policy;
        policy._busyPercent     = 50;
        policy._crowdedPercent  = 100;
        policy._queueCapacity   = 2;
        policy._queueTimeout    = sw::Duration::fromMilliseconds( 1000 );
        policy._operatorMaxMute = sw::Duration::fromMilliseconds( 1000 );
        policy._kickBanDuration = sw::Duration::fromMilliseconds( 1000 );
        policy._sanctionRecheck = sw::Duration::fromMilliseconds( 1000 );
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

    /** @brief 이벤트 하나를 손으로 여는 일정입니다. */
    class FixedLiveEvents final : public sw::ILiveEventQuery
    {
    public:
        sw::string _openEvent{};

        bool isLiveEventOpen( sw::string_view eventID, sw::AccountID /*accountID*/, sw::UnixMilliseconds /*now*/ ) const override { return eventID == sw::string_view( _openEvent ); }
    };

    /** @brief 계정 하나만 GM 입니다. */
    class FixedStaffDirectory final : public sw::IStaffDirectory
    {
    public:
        explicit FixedStaffDirectory( sw::AccountID staffID )
            : _staffID{ staffID }
        {
        }

        sw::ServiceStoreResult readIsStaff( sw::IServiceStoreConnection& /*connection*/, sw::AccountID accountID, bool& outStaff ) const override
        {
            outStaff = accountID == _staffID;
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
    client.onCallSucceeded( sw::ServerDirectoryMethod::ListChannels{}, sw::OnlineNoBody{}, list );
    SW_EXPECT_TRUE( client.getChannelRevision() > before );
    SW_EXPECT_FALSE( client.getChannelList()._listChannel[0].canEnterFrom( client.getChannelNumber() ) );
    SW_EXPECT_TRUE( client.getChannelList()._listChannel[1].canEnterFrom( client.getChannelNumber() ) );
    SW_EXPECT_FALSE( client.getChannelList()._listChannel[2].canEnterFrom( client.getChannelNumber() ) );

    sw::ChannelReply moved;
    moved._number        = 2;
    moved._channelResult = sw::ChannelResult::Ok;
    const uint64 listed  = client.getChannelRevision();
    client.onCallSucceeded( sw::ServerDirectoryMethod::EnterChannel{}, sw::ChannelRequest{}, moved );
    SW_EXPECT_TRUE( client.getChannelRevision() > listed );
    SW_EXPECT_EQUAL( uint32{ 2 }, client.getChannelNumber() );
}

/** @brief [ChannelLogicTest] 가득 찬 채널은 대기열에 서고, 자리가 나면 먼저 선 사람이 앉는다. 대기열 상한을 넘으면 거절한다 */
SW_TEST_CASE( ChannelLogicTest, FullChannelQueuesInOrder )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    int32 position = 0;
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow, position ) == sw::ChannelResult::Queued );
    SW_EXPECT_EQUAL( 1, position );
    SW_EXPECT_TRUE( logic.enter( { 4 }, 1, kNow, position ) == sw::ChannelResult::Queued );
    // 다시 불러도 선 자리를 지키고, 이미 앉은 계정의 입장은 성공이다
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow, position ) == sw::ChannelResult::Queued );
    SW_EXPECT_EQUAL( 1, position );
    SW_EXPECT_TRUE( logic.enter( { 1 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 5 }, 1, kNow, position ) == sw::ChannelResult::Full );
    logic.leave( 1 );
    logic.update( kNow );
    SW_EXPECT_EQUAL( 1u, logic.getChannelOf( 3 ) );
    SW_EXPECT_EQUAL( 1u, logic.getQueuedChannel( 4 ) );
    logic.update( kNow + sw::Duration::fromMilliseconds( 1000 ) );
    SW_EXPECT_EQUAL( 0u, logic.getQueuedChannel( 4 ) ); // 대기 시한
}

/** @brief [ChannelLogicTest] 채널 경험치 이벤트는 열린 동안에만 그 채널의 배율을 곱한다. 배율 없는 이벤트 설정은 거절한다 */
SW_TEST_CASE( ChannelLogicTest, ExperienceEventAppliesOnlyWhileOpen )
{
    sw::ChannelPolicy policy                       = makePolicy();
    policy._listChannel[1]._experiencePercent      = 150;
    policy._listChannel[1]._experienceEvent        = "bonus";
    policy._listChannel[1]._eventExperiencePercent = 200;
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    FixedLiveEvents events;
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
    sw::ChannelPolicy policy             = makePolicy();
    policy._listChannel[1]._bPlayerKill  = true;
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    int32 position = 0;
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 1, 2 ) == false ); // 평화 채널
    SW_EXPECT_TRUE( logic.enter( { 1 }, 2, kNow, position ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 1, 2 ) == false ); // 다른 채널
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 2, 1 ) == false );
    SW_EXPECT_TRUE( logic.enter( { 2 }, 2, kNow, position ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 1, 2 ) );
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 1, 3 ) == false ); // 채널 밖 대상
    SW_EXPECT_TRUE( logic.isPlayerKillAllowed( 3, 4 ) == false );

    sw::ChannelLogic off;
    SW_REQUIRE_TRUE( off.initialize( sw::ChannelPolicy{} ).has_value() );
    SW_EXPECT_TRUE( off.isPlayerKillAllowed( 1, 2 ) );
}

/** @brief [ChannelLogicTest] 추방한 계정은 그 채널에만 시한까지 못 들어온다. 점검으로 닫으면 사람이 열린 채널로 옮겨지고 닫힌 채널은 받지 않는다 */
SW_TEST_CASE( ChannelLogicTest, KickAndDrain )
{
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( makePolicy() ).has_value() );
    int32 position = 0;
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    logic.kick( 2, kNow );
    SW_EXPECT_EQUAL( 0u, logic.getChannelOf( 2 ) );
    SW_EXPECT_TRUE( logic.isKicked( 2, 1, kNow ) );
    SW_EXPECT_FALSE( logic.isKicked( 2, 2, kNow ) );
    SW_EXPECT_FALSE( logic.isKicked( 2, 1, kNow + sw::Duration::fromMilliseconds( 1000 ) ) );

    logic.setClosed( 1, true, kNow );
    SW_EXPECT_EQUAL( 2u, logic.getChannelOf( 1 ) );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 1, kNow, position ) == sw::ChannelResult::Closed );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 9, kNow, position ) == sw::ChannelResult::UnknownChannel );
}

/** @brief [ChannelLogicTest] 비우기는 입장 조건이 있는 채널이나 추방당한 채널로 옮기지 않고, 채널마다의 추방은 서로를 지우지 않는다 */
SW_TEST_CASE( ChannelLogicTest, DrainKeepsEntryChecks )
{
    sw::ChannelPolicy policy             = makePolicy();
    policy._listChannel[1]._requiredStat = "arena_kills";
    sw::ChannelLogic logic;
    SW_REQUIRE_TRUE( logic.initialize( policy ).has_value() );
    int32 position = 0;
    SW_EXPECT_TRUE( logic.enter( { 1 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    logic.setClosed( 1, true, kNow );
    SW_EXPECT_EQUAL( 0u, logic.getChannelOf( 1 ) );

    logic.setClosed( 1, false, kNow );
    SW_EXPECT_TRUE( logic.enter( { 2 }, 2, kNow, position ) == sw::ChannelResult::Ok );
    logic.kick( 2, kNow );
    SW_EXPECT_TRUE( logic.enter( { 2 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    logic.kick( 2, kNow );
    SW_EXPECT_TRUE( logic.isKicked( 2, 1, kNow ) );
    SW_EXPECT_TRUE( logic.isKicked( 2, 2, kNow ) );
}

/** @brief [ChannelLogicTest] 번호가 겹치거나 시한이 빠진 설정은 받지 않는다 */
SW_TEST_CASE( ChannelLogicTest, RefusesBadSettings )
{
    sw::ChannelPolicy duplicated          = makePolicy();
    duplicated._listChannel[1]._number    = 1;
    sw::ChannelPolicy noSpan              = makePolicy();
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
    int32 position = 0;
    SW_EXPECT_TRUE( logic.enter( { 1, 2 }, 1, kNow, position ) == sw::ChannelResult::Ok );
    SW_EXPECT_TRUE( logic.enter( { 3 }, 2, kNow, position ) == sw::ChannelResult::Ok );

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
    sw::ServiceSanction::stageOperator( assign, kOperatorID, record, 0 );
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
    SW_REQUIRE_TRUE( sw::ServiceSanction::readState( database, kTargetID, state ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( sw::ServiceSanction::getScopedUntil( state, sw::ServiceScopedSanctionKind::ChatMute, "channel.0000000000000001", {}, kNow ) == until );

    request._lengthSeconds = 1;
    SW_EXPECT_TRUE( sw::ChannelModeration::apply( database, nullptr, kOperatorID, request, kNow, result ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( result == sw::ChannelResult::NotAllowed );
    SW_REQUIRE_TRUE( sw::ServiceSanction::readState( database, kTargetID, state ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( sw::ServiceSanction::getScopedUntil( state, sw::ServiceScopedSanctionKind::ChatMute, "channel.0000000000000001", {}, kNow ) == until );

    request._number = 2; // 맡지 않은 채널
    SW_EXPECT_TRUE( sw::ChannelModeration::apply( database, nullptr, kOperatorID, request, kNow, result ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( result == sw::ChannelResult::NotAllowed );
}

SW_TEST_FILE_END()
