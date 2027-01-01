// SanctionConnectAdmissionTest — 게임 포트의 제재 정책: 접속한 뒤 정지된 계정의 연결만 끊고, 미리 받아 둔 티켓으로 다시 들어오지 못하며, 풀리거나 끝나면 다시 받는다.
// 로그인을 막지 않는 제재(채팅 금지 · 다른 서버의 입장 금지)는 연결을 건드리지 않는다. 저장소 · 버스는 메모리 것이고 상대는 가짜다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/SanctionConnectAdmission.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Sanction/ServiceSanctionState.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestSanctionConnectAdmission )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr UnixMilliseconds kUntil     = kNow + Duration::fromMilliseconds( 60000 );
    constexpr AccountID        kAlice     = 42;
    constexpr AccountID        kBob       = 43;
    constexpr uint64           kGame      = 1; ///< 게임 서버
    constexpr uint64           kLobby     = 2; ///< GM 이 쓰는 서버
    constexpr int32            kAliceLink = 3;
    constexpr int32            kBobLink   = 4;
    constexpr int32            kGuestLink = 5; ///< 계정 없는 연결

    /** @brief GM 이 제재를 쓰는 로비 서버와, 그 제재를 버스로 듣는 게임 서버입니다. */
    struct AdmissionFixture
    {
        LoopbackStreamNetwork    _network{ 9u };
        MemoryServiceDatabase    _database{};
        MemoryCacheDatabase      _cacheDatabase{ ClockReference::realTime() };
        LocalServerBusBroker     _broker{};
        test::OnlineTestServer   _server{ _network, &_database, &_cacheDatabase, &_broker, kGame };
        LocalServerBus           _lobbyTransport{ &_broker, kLobby };
        ServerBus                _lobbyBus{ _lobbyTransport, _server._busReadLog };
        test::FakeNetPeers       _peers{ NetPeerRole::Server };
        SanctionConnectAdmission _admission{};

        AdmissionFixture()
        {
            _server.start();
            _admission.start( _server._host, _server._store, _peers, kGame, kNow );
            _peers.connect( kAliceLink, kAlice );
            _peers.connect( kBobLink, kBob );
            _peers.connect( kGuestLink );
        }

        ~AdmissionFixture() { _admission.stop(); }

        void update( UnixMilliseconds now )
        {
            for ( int32 round = 0; round < 4; ++round )
            {
                _server.update( now );
                _admission.update( now );
            }
        }

        /** @brief 로비 서버의 GM 이 제재를 쓰고 바뀌었다고 알립니다. */
        void writeState( AccountID accountID, ServiceSanctionState state )
        {
            ServiceSanctionState current;
            SW_EXPECT_TRUE( ServiceSanctionStore::readState( _database, accountID, current ) == ServiceStoreResult::Ok );
            state._version = current._version;
            ServiceTransaction transaction;
            ServiceSanctionStore::stageWrite( transaction, accountID, state );
            SW_EXPECT_TRUE( _database.commit( transaction ) == ServiceStoreResult::Ok );
            SW_EXPECT_TRUE( ServiceSanctionStore::kChangedTopic.publish( _lobbyBus, ServiceSanctionChanged{ accountID } ) );
        }

        void writeSanction( AccountID accountID, ServiceSanctionType type, UnixMilliseconds until )
        {
            ServiceSanctionState state;
            state._arrUntilByType[type] = until;
            writeState( accountID, std::move( state ) );
        }

        void writeEntryBan( AccountID accountID, uint64 serverID )
        {
            ServiceSanctionState state;
            SW_EXPECT_TRUE( ServiceSanctionStore::setScoped( state, ServiceScopedSanctionType::EntryBan, ServiceKey<kServiceServerScopeFormat>{ serverID }.view(), kUntil, kNow ) );
            writeState( accountID, std::move( state ) );
        }
    };
} // namespace

/** @brief [SanctionConnectAdmissionTest] 게임에 접속한 계정을 다른 서버의 GM 이 정지하면 그 계정의 연결만 모두 끊고, 그 계정의 티켓은 받지 않는다 */
SW_TEST_CASE( SanctionConnectAdmissionTest, SuspendedAccountIsDisconnectedAndRefused )
{
    constexpr int32  kAliceSecondLink = 6;
    AdmissionFixture fixture;
    fixture._peers.connect( kAliceSecondLink, kAlice );
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._admission.isAccepted( kAlice ) );

    fixture.writeSanction( kAlice, ServiceSanctionType::Suspend, kUntil );
    fixture.update( kNow );
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._peers._listDisconnected.size() );
    SW_EXPECT_EQUAL( kAliceLink, fixture._peers._listDisconnected[0] );
    SW_EXPECT_EQUAL( kAliceSecondLink, fixture._peers._listDisconnected[1] );
    SW_EXPECT_TRUE( fixture._admission.evaluateAdmission( kAlice ) == NetAuthenticationResult::Rejected );
    SW_EXPECT_TRUE( fixture._admission.isAccepted( kBob ) );
}

/** @brief [SanctionConnectAdmissionTest] 영구 정지와 이 서버의 입장 금지도 끊는다 */
SW_TEST_CASE( SanctionConnectAdmissionTest, BanAndServerEntryBanDisconnect )
{
    AdmissionFixture fixture;
    fixture.writeSanction( kAlice, ServiceSanctionType::Ban, ServiceSanctionState::kPermanent );
    fixture.writeEntryBan( kBob, kGame );
    fixture.update( kNow );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._peers._listDisconnected.size() );
    SW_EXPECT_FALSE( fixture._admission.isAccepted( kAlice ) );
    SW_EXPECT_FALSE( fixture._admission.isAccepted( kBob ) );
}

/** @brief [SanctionConnectAdmissionTest] 제재가 풀리거나 끝 시각이 되면 다시 받는다 */
SW_TEST_CASE( SanctionConnectAdmissionTest, LiftedOrEndedSanctionIsAcceptedAgain )
{
    AdmissionFixture fixture;
    fixture.writeSanction( kAlice, ServiceSanctionType::Suspend, kUntil );
    fixture.writeSanction( kBob, ServiceSanctionType::Suspend, kUntil );
    fixture.update( kNow );
    SW_EXPECT_FALSE( fixture._admission.isAccepted( kAlice ) );

    fixture.writeSanction( kAlice, ServiceSanctionType::Suspend, UnixMilliseconds{} );
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._admission.isAccepted( kAlice ) );
    SW_EXPECT_FALSE( fixture._admission.isAccepted( kBob ) );

    fixture.update( kUntil );
    SW_EXPECT_TRUE( fixture._admission.isAccepted( kBob ) );
}

/** @brief [SanctionConnectAdmissionTest] 로그인을 막지 않는 제재의 알림은 아무 연결도 끊지 않는다 */
SW_TEST_CASE( SanctionConnectAdmissionTest, OtherSanctionsKeepTheConnection )
{
    AdmissionFixture fixture;
    fixture.writeSanction( kAlice, ServiceSanctionType::ChatMute, kUntil );
    fixture.writeEntryBan( kBob, kLobby );
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._peers._listDisconnected.empty() );
    SW_EXPECT_TRUE( fixture._admission.isAccepted( kAlice ) );
    SW_EXPECT_TRUE( fixture._admission.isAccepted( kBob ) );
}

SW_TEST_FILE_END()
