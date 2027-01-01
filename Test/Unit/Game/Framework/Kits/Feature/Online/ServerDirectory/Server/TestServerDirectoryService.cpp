// ServerDirectoryAssignWindowTest — 서버 디렉터리 서비스 끝단(클라이언트 둘 · 호스트 · 서비스 · 메모리 저장소 · 메모리 캐시): 배정의 계정 창. 배정 규칙은 ServerDirectoryLogicTest 가 본다.
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryProtocol.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryLogic.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryService.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestServerDirectoryService )

using namespace sw;

namespace
{
    constexpr AccountID        kPlayer   = 22;
    constexpr AccountID        kStranger = 33;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr int32            kAssignLimit = 2;
    constexpr Duration         kAssignSpan  = Duration::fromMilliseconds( 60000 );

    /** @brief 호스트와 접속한 클라이언트 둘까지 실제로 도는 묶음입니다. 선언 순서가 수명이다(서비스가 망보다 오래 산다). */
    struct ServerDirectoryServiceFixture
    {
        ServerDirectoryLogic    _logic{};
        ServerDirectoryService  _service{};
        test::OnlineTestFixture _rig{ false };
        ServerDirectoryClient   _playerClient{};
        ServerDirectoryClient   _strangerClient{};

        ServerDirectoryServiceFixture()
        {
            _service.initialize( &_logic, _rig._server._metricRegistry );
            SW_EXPECT_TRUE( _rig._server._host.registerServerService( &_service ) );
            _rig._server.start();
            CacheStoreRouter&                  router = _rig._server._host.getCacheRouter(); // 호스트가 선 뒤에야 라우터가 돈다
            ServerDirectoryLogic::Dependencies dependencies;
            dependencies._pStore  = &_rig._server._store;
            dependencies._pRouter = &router;
            ServerDirectoryLogic::Desc settings;
            settings._connectType                    = "game";
            settings._refresh._reloadPeriod          = Duration::fromMilliseconds( 30000 );
            settings._refresh._stale                 = Duration::fromMilliseconds( 15000 );
            settings._refresh._registryRefreshPeriod = Duration::fromMilliseconds( 1000 );
            settings._seatReservationTTL             = Duration::fromMilliseconds( 30000 );
            settings._maxAssignSeat                  = 4;
            settings._assignLimit                    = kAssignLimit;
            settings._assignSpan                     = kAssignSpan;
            _logic.initialize( dependencies, settings );
            _service.attachCache( router );
            const int32 playerIndex   = _rig._clients.connect( _rig._server._port, { &_playerClient } );
            const int32 strangerIndex = _rig._clients.connect( _rig._server._port, { &_strangerClient } );
            _playerClient.initialize( &_rig._clients.getClient( playerIndex ) );
            _strangerClient.initialize( &_rig._clients.getClient( strangerIndex ) );
            update();
            _rig._clients.login( playerIndex, kPlayer );
            _rig._clients.login( strangerIndex, kStranger );
            update();
        }

        ~ServerDirectoryServiceFixture()
        {
            _service.shutdown();
            _logic.shutdown();
        }

        void update() { test::OnlineTestUtil::updateAll( { &_rig._server }, _rig._clients, test::OnlineTestClock{ kNow } ); }

        OnlineResult<ServerAssignment> assign( ServerDirectoryClient& client )
        {
            ServerAssignmentRequest request;
            request._type   = "game";
            request._region = "kr";
            OnlineResult<ServerAssignment> result   = {};
            bool                           bReplied = false;
            (void)client.call<ServerDirectoryAssignServerMethod>( request, OnlineReplyDelegate<ServerAssignment>{ [&result, &bReplied]( const OnlineResult<ServerAssignment>& reply )
            {
                result   = reply;
                bReplied = true;
            } } );
            update();
            if ( bReplied == false )
                update(); // 창 셈(캐시)의 왕복이 더 든다
            SW_EXPECT_TRUE( bReplied );
            return result;
        }
    };
} // namespace

/** @brief [ServerDirectoryAssignWindowTest] 배정 창을 넘으면 기다릴 시간과 함께 kRateLimited 다(결함: 배정마다 좌석을 예약하는데 한도가 없어 한 계정이 서버를 찬 것처럼 만들 수 있었다). 다른 계정의 창은 따로 센다 */
SW_TEST_CASE( ServerDirectoryAssignWindowTest, AssignWindowLimitsEachAccount )
{
    ServerDirectoryServiceFixture fixture;
    for ( int32 index = 0; index < kAssignLimit; ++index )
    {
        SW_EXPECT_EQUAL( OnlineError::kOk, fixture.assign( fixture._playerClient )._errorCode ); // 서버가 없어 업무 결과는 NoServer 다
    }
    const OnlineResult<ServerAssignment> limited = fixture.assign( fixture._playerClient );
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, limited._errorCode );
    SW_EXPECT_TRUE( OnlineError::readRetryAfter( limited._errorDetail.data(), static_cast<int32>( limited._errorDetail.size() ) ) == kAssignSpan );
    SW_EXPECT_EQUAL( OnlineError::kOk, fixture.assign( fixture._strangerClient )._errorCode );
}

SW_TEST_FILE_END()
