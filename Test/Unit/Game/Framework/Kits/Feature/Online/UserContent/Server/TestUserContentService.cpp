// UserContentServiceTest — 사용자 제작 콘텐츠 공유 끝단(클라이언트 둘 · 호스트 · 서비스 · 메모리 저장소 · 메모리 캐시): 입구(로그인 · 빈 바이트 · 받지 않는 종류 · 크기 상한),
// 올리기 · 신고의 계정 창, 다른 계정의 목록 · 받기 · 신고 · 지우기 거절, 같은 멱등 키의 재전송(창이 찬 뒤 포함), 정지된 계정의 콘텐츠 숨기기, 설정 거절. 저장 규칙은 UserContentStoreLogicTest 가 본다(nogpu).
#include "pch.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentClient.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentProtocol.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentService.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentStoreLogic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Report/Server/ServiceReportStoreTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestUserContentService )

using namespace sw;

namespace
{
    constexpr AccountID        kAuthor   = 22;
    constexpr AccountID        kStranger = 33;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr const utf8*      kType       = "voxel_island";
    constexpr const utf8*      kAuthorName = "builder";
    constexpr int32            kMaxBytes   = 128;
    constexpr Duration         kWindow     = Duration::fromMilliseconds( 60000 );

    /** @brief 접속한 계정마다 같은 표시 이름을 답하는 계정 디렉터리입니다. 올리기가 이름을 서버에서 받는지 본다. */
    class FixedNameDirectory final : public IAccountDirectory
    {
    public:
        bool tryGetIdentity( AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            outIdentity._accountID   = accountID;
            outIdentity._displayName = kAuthorName;
            return true;
        }
        bool tryGetIdentityByDisplayName( string_view /*displayName*/, AccountIdentity& /*outIdentity*/ ) const override { return false; }
        bool isAccountOnline( AccountID /*accountID*/ ) const override { return true; }
    };

    UserContentKitConfig makeConfig()
    {
        UserContentKitConfig config;
        config._listType.push_back( kType );
        config._maxContentPerAccount = 4;
        config._uploadLimit          = 8;
        config._uploadSpan           = kWindow;
        config._reportLimit          = 8;
        config._reportSpan           = kWindow;
        config._reportedTTL._expireAfterDays   = 90;
        config._reportedTTL._maxScanPerSweep   = 100;
        config._reportedTTL._maxDeletePerSweep = 100;
        config._listHiddenAuthorSanction.push_back( ServiceSanctionType::Ban );
        return config;
    }

    /** @brief 호스트와 클라이언트 둘(올린 계정 · 다른 계정)까지 실제로 도는 묶음입니다. 선언 순서가 수명이다(서비스가 망보다 오래 산다). */
    struct UserContentFixture
    {
        FixedNameDirectory      _directory{};
        UserContentService      _service{};
        test::OnlineTestFixture _rig{ false };
        UserContentClient       _authorClient{};
        UserContentClient       _strangerClient{};

        explicit UserContentFixture( const UserContentKitConfig& config, bool bLogin = true )
        {
            SW_EXPECT_TRUE( _service.initialize( _rig._server._store, config, &_directory, _rig._server._metricRegistry ) );
            SW_EXPECT_TRUE( _rig._server._host.registerServerService( &_service ) );
            OnlineLimitSettings limits;
            limits._maxUserContentBytes = kMaxBytes;
            _rig._server.start( limits );
            _service.attachCache( _rig._server._host.getCacheRouter() ); // 호스트가 선 뒤에야 라우터가 돈다
            const int32 authorIndex   = _rig._clients.connect( _rig._server._port, { &_authorClient } );
            const int32 strangerIndex = _rig._clients.connect( _rig._server._port, { &_strangerClient } );
            _authorClient.initialize( &_rig._clients.getClient( authorIndex ) );
            _strangerClient.initialize( &_rig._clients.getClient( strangerIndex ) );
            update();
            if ( bLogin )
            {
                _rig._clients.login( authorIndex, kAuthor );
                _rig._clients.login( strangerIndex, kStranger );
                update();
            }
        }

        ~UserContentFixture() { _service.shutdown(); }

        void update() { test::OnlineTestUtil::updateAll( { &_rig._server }, _rig._clients, test::OnlineTestClock{ kNow } ); }

        template <typename TKey>
        OnlineResult<typename UserContentClient::MethodOf<TKey>::Reply> call( UserContentClient& client, const typename UserContentClient::MethodOf<TKey>::Request& request, const NetIdempotencyKey& key = NetIdempotencyKey{} )
        {
            using Result    = OnlineResult<typename UserContentClient::MethodOf<TKey>::Reply>;
            Result result   = {};
            bool   bReplied = false;
            (void)client.template call<TKey>( request, OnlineReplyDelegate<typename UserContentClient::MethodOf<TKey>::Reply>{ [&result, &bReplied]( const Result& reply )
            {
                result   = reply;
                bReplied = true;
            } },
                                              key );
            update();
            if ( bReplied == false )
                update(); // 창 셈(캐시) → 저장 일 → 응답을 거치는 호출은 왕복이 더 든다
            SW_EXPECT_TRUE( bReplied );
            return result;
        }

        OnlineResult<UserContentUploadReply> upload( UserContentClient& client, size_t byteCount = 64, string_view type = kType, const NetIdempotencyKey& key = NetIdempotencyKey{} )
        {
            UserContentUploadRequest request;
            request._type = string( type );
            request._bytes.assign( byteCount, uint8( 0x5A ) );
            return call<UserContentUploadMethod>( client, request, key );
        }

        OnlineResult<UserContentListReply> list( UserContentClient& client )
        {
            UserContentListRequest request;
            request._type = kType;
            return call<UserContentListMethod>( client, request );
        }

        OnlineResult<UserContentResultReply> report( UserContentClient& client, const string& contentKey )
        {
            UserContentReportRequest request;
            request._contentKey = contentKey;
            request._reason     = "inappropriate";
            return call<UserContentReportMethod>( client, request );
        }

        static UserContentKeyRequest makeKeyRequest( const string& contentKey )
        {
            UserContentKeyRequest request;
            request._contentKey = contentKey;
            return request;
        }

        int32 countContentRows() { return _rig._database.countRecords( UserContentStoreLogic::getContentTable() ); }
        int32 countReports() { return _rig._database.countRecords( ServiceReportStoreTestAccess::getTable() ); }
    };
} // namespace

/** @brief [UserContentServiceTest] 입구: 로그인 전은 kUnauthenticated, 빈 바이트는 kInvalidRequest, 설정에 없는 종류는 UnknownType, 설정 상한을 넘으면 TooLarge 이고 아무것도 저장하지 않는다 */
SW_TEST_CASE( UserContentServiceTest, EntryRules )
{
    {
        UserContentFixture anonymous( makeConfig(), false );
        SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, anonymous.list( anonymous._authorClient )._errorCode );
        SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, anonymous.upload( anonymous._authorClient )._errorCode );
    }
    UserContentFixture fixture( makeConfig() );
    SW_EXPECT_EQUAL( kMaxBytes, fixture._rig._clients.getClient( 0 ).getLimits()._maxUserContentBytes ); // 접속 때 서버가 알린 값이다(먼저 붙은 올린 계정)
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.upload( fixture._authorClient, 0 )._errorCode );
    const OnlineResult<UserContentUploadReply> unknownType = fixture.upload( fixture._authorClient, 64, "hide_seek_map" );
    SW_EXPECT_EQUAL( OnlineError::kOk, unknownType._errorCode );
    SW_EXPECT_TRUE( unknownType._reply._result == UserContentResult::UnknownType );
    const OnlineResult<UserContentUploadReply> tooLarge = fixture.upload( fixture._authorClient, static_cast<size_t>( kMaxBytes ) + 1 );
    SW_EXPECT_EQUAL( OnlineError::kOk, tooLarge._errorCode );
    SW_EXPECT_TRUE( tooLarge._reply._result == UserContentResult::TooLarge );
    SW_EXPECT_EQUAL( 0, fixture.countContentRows() );
    SW_EXPECT_TRUE( fixture.upload( fixture._authorClient, static_cast<size_t>( kMaxBytes ) ).isOk() ); // 상한까지는 받는다
    SW_EXPECT_EQUAL( 1, fixture.countContentRows() );
}

/** @brief [UserContentServiceTest] 올린 콘텐츠를 다른 계정이 목록에서 보고(서버가 정한 올린이 이름) 그대로 받으며, 신고는 신고 큐에 쌓인다. 남의 것은 지우지 못하고 올린 계정이 지우면 목록 캐시에서도 빠진다 */
SW_TEST_CASE( UserContentServiceTest, ContentIsSharedAcrossAccounts )
{
    UserContentFixture                         fixture( makeConfig() );
    const OnlineResult<UserContentUploadReply> uploaded = fixture.upload( fixture._authorClient );
    SW_REQUIRE_TRUE( uploaded.isOk() );
    const string contentKey = uploaded._reply._contentKey;

    const OnlineResult<UserContentListReply> listed = fixture.list( fixture._strangerClient );
    SW_REQUIRE_TRUE( listed.isOk() && listed._reply._listContent.size() == 1 );
    SW_EXPECT_EQUAL( contentKey, listed._reply._listContent[0]._contentKey );
    SW_EXPECT_EQUAL( string( kAuthorName ), listed._reply._listContent[0]._authorName );
    SW_EXPECT_TRUE( listed._reply._listContent[0]._bMine == SW_FALSE );
    SW_EXPECT_TRUE( fixture._strangerClient.getViews().size() == 1 );

    const OnlineResult<UserContentDownloadReply> fetched = fixture.call<UserContentDownloadMethod>( fixture._strangerClient, UserContentFixture::makeKeyRequest( contentKey ) );
    SW_REQUIRE_TRUE( fetched.isOk() );
    SW_EXPECT_TRUE( fetched._reply._bytes == vector<uint8>( 64, uint8( 0x5A ) ) );

    SW_EXPECT_TRUE( fixture.report( fixture._authorClient, contentKey )._reply._result == UserContentResult::OwnContent );
    SW_EXPECT_EQUAL( 0, fixture.countReports() );
    SW_EXPECT_TRUE( fixture.report( fixture._strangerClient, contentKey ).isOk() );
    SW_EXPECT_EQUAL( 1, fixture.countReports() );
    SW_EXPECT_TRUE( fixture.report( fixture._strangerClient, contentKey ).isOk() ); // 새 멱등 키의 재신고도 신고를 늘리지 않는다
    SW_EXPECT_EQUAL( 1, fixture.countReports() );

    SW_EXPECT_EQUAL( OnlineError::kNotFound, fixture.call<UserContentDeleteMethod>( fixture._strangerClient, UserContentFixture::makeKeyRequest( contentKey ) )._errorCode );
    SW_EXPECT_EQUAL( 1, fixture.countContentRows() );
    SW_REQUIRE_TRUE( fixture.list( fixture._authorClient ).isOk() );
    SW_REQUIRE_TRUE( fixture._authorClient.getViews().size() == 1 );
    SW_EXPECT_TRUE( fixture._authorClient.getViews()[0]._bMine == SW_TRUE );
    SW_EXPECT_TRUE( fixture.call<UserContentDeleteMethod>( fixture._authorClient, UserContentFixture::makeKeyRequest( contentKey ) ).isOk() );
    SW_EXPECT_TRUE( fixture._authorClient.getViews().empty() );
    SW_EXPECT_EQUAL( 0, fixture.countContentRows() );
    SW_EXPECT_EQUAL( OnlineError::kNotFound, fixture.call<UserContentDownloadMethod>( fixture._strangerClient, UserContentFixture::makeKeyRequest( contentKey ) )._errorCode );
}

/** @brief [UserContentServiceTest] 올리기 창을 넘으면 기다릴 시간과 함께 kRateLimited 이고 저장하지 않는다. 다른 계정의 창은 따로 센다 */
SW_TEST_CASE( UserContentServiceTest, UploadWindowLimitsEachAccount )
{
    UserContentKitConfig config = makeConfig();
    config._uploadLimit         = 2;
    UserContentFixture fixture( config );
    SW_EXPECT_TRUE( fixture.upload( fixture._authorClient ).isOk() );
    SW_EXPECT_TRUE( fixture.upload( fixture._authorClient ).isOk() );
    const OnlineResult<UserContentUploadReply> limited = fixture.upload( fixture._authorClient );
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, limited._errorCode );
    SW_EXPECT_TRUE( OnlineError::readRetryAfter( limited._errorDetail.data(), static_cast<int32>( limited._errorDetail.size() ) ) == kWindow );
    SW_EXPECT_EQUAL( 2, fixture.countContentRows() );
    SW_EXPECT_TRUE( fixture.upload( fixture._strangerClient ).isOk() );
    SW_EXPECT_EQUAL( 3, fixture.countContentRows() );
}

/** @brief [UserContentServiceTest] 창이 찬 뒤에도 이미 받은 올리기의 재전송은 앞의 키를 받고, 새 올리기만 kRateLimited 다 */
SW_TEST_CASE( UserContentServiceTest, ReplayAfterTheUploadWindowGetsItsKey )
{
    UserContentKitConfig config = makeConfig();
    config._uploadLimit         = 1;
    UserContentFixture fixture( config );

    // 서버가 받아 놓고 답을 잃은 올리기다. 호스트의 멱등 응답이 아니라 저장소에만 남아 있다
    const NetIdempotencyKey  key = NetIdempotencyKey::create();
    UserContentUploadRequest request;
    request._type = kType;
    request._bytes.assign( 64, uint8( 0x5A ) );
    UserContentCallInput input;
    input._accountID            = kAuthor;
    input._now                  = kNow;
    input._keyHigh              = key.getHigh();
    input._keyLow               = key.getLow();
    input._uniqueID             = 1;
    input._maxContentPerAccount = config._maxContentPerAccount;
    UserContentUploadReply lost;
    SW_REQUIRE_TRUE( UserContentStoreLogic::upload( fixture._rig._database, request, input, lost ) == UserContentResult::Ok );

    SW_EXPECT_TRUE( fixture.upload( fixture._authorClient ).isOk() ); // 창을 채운다
    const OnlineResult<UserContentUploadReply> replayed = fixture.upload( fixture._authorClient, 64, kType, key );
    SW_EXPECT_TRUE( replayed.isOk() );
    SW_EXPECT_EQUAL( lost._contentKey, replayed._reply._contentKey );
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, fixture.upload( fixture._authorClient )._errorCode );
    SW_EXPECT_EQUAL( 2, fixture.countContentRows() );
}

/** @brief [UserContentServiceTest] 설정이 정한 제재(영구 정지)가 걸린 계정의 콘텐츠는 다른 계정의 목록 · 받기에서 빠진다. 줄은 남는다 */
SW_TEST_CASE( UserContentServiceTest, BannedAuthorsContentIsHidden )
{
    UserContentFixture fixture( makeConfig() );
    const string       contentKey = fixture.upload( fixture._authorClient )._reply._contentKey;
    SW_REQUIRE_TRUE( fixture.list( fixture._strangerClient )._reply._listContent.size() == 1 );

    ServiceSanctionState banned;
    banned._arrUntilByType[ServiceSanctionType::Ban] = ServiceSanctionState::kPermanent;
    ServiceTransaction transaction;
    ServiceSanctionStore::stageWrite( transaction, kAuthor, banned );
    SW_REQUIRE_TRUE( fixture._rig._database.commit( transaction ) == ServiceStoreResult::Ok );

    const OnlineResult<UserContentListReply> listed = fixture.list( fixture._strangerClient );
    SW_EXPECT_TRUE( listed.isOk() && listed._reply._listContent.empty() );
    SW_EXPECT_EQUAL( OnlineError::kNotFound, fixture.call<UserContentDownloadMethod>( fixture._strangerClient, UserContentFixture::makeKeyRequest( contentKey ) )._errorCode );
    SW_EXPECT_EQUAL( 1, fixture.countContentRows() );
}

/** @brief [UserContentServiceTest] 신고 창을 넘은 신고는 kRateLimited 이고 신고 큐에 쌓이지 않는다 */
SW_TEST_CASE( UserContentServiceTest, ReportWindowLimitsTheReporter )
{
    UserContentKitConfig config = makeConfig();
    config._reportLimit         = 1;
    UserContentFixture fixture( config );
    const string       contentKey = fixture.upload( fixture._authorClient )._reply._contentKey;
    SW_EXPECT_TRUE( fixture.report( fixture._strangerClient, contentKey ).isOk() );
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, fixture.report( fixture._strangerClient, contentKey )._errorCode );
    SW_EXPECT_EQUAL( 1, fixture.countReports() );
}

/** @brief [UserContentServiceTest] 같은 멱등 키로 다시 보낸 올리기는 같은 키를 받고 콘텐츠가 둘이 되지 않는다 */
SW_TEST_CASE( UserContentServiceTest, ReplayedUploadKeepsOneContent )
{
    UserContentFixture                         fixture( makeConfig() );
    const NetIdempotencyKey                    key    = NetIdempotencyKey::create();
    const OnlineResult<UserContentUploadReply> first  = fixture.upload( fixture._authorClient, 64, kType, key );
    const OnlineResult<UserContentUploadReply> second = fixture.upload( fixture._authorClient, 64, kType, key );
    SW_REQUIRE_TRUE( first.isOk() && second.isOk() );
    SW_EXPECT_EQUAL( first._reply._contentKey, second._reply._contentKey );
    SW_EXPECT_EQUAL( 1, fixture.countContentRows() );
}

/** @brief [UserContentServiceTest] 종류가 없거나 키 글자 밖의 종류가 있거나 상한이 범위 밖인 설정으로는 서지 않는다(오류로 알린다) */
SW_TEST_CASE( UserContentServiceTest, BrokenSettingsAreRefused )
{
    MemoryServiceDatabase database;
    MemoryServiceStore    store{ &database };
    MetricRegistry        metricRegistry;
    UserContentService    service;

    UserContentKitConfig noType = makeConfig();
    noType._listType.clear();
    SW_EXPECT_LOG( "UserContentService.SettingsMissing" );
    SW_EXPECT_FALSE( service.initialize( store, noType, nullptr, metricRegistry ) );

    UserContentKitConfig badType = makeConfig();
    badType._listType.push_back( "Voxel Island" );
    SW_EXPECT_LOG( "UserContentService.TypeInvalid" );
    SW_EXPECT_FALSE( service.initialize( store, badType, nullptr, metricRegistry ) );

    UserContentKitConfig badSanction = makeConfig();
    badSanction._listHiddenAuthorSanction.push_back( ServiceSanctionType::Count );
    SW_EXPECT_LOG( "UserContentService.SanctionInvalid" );
    SW_EXPECT_FALSE( service.initialize( store, badSanction, nullptr, metricRegistry ) );

    UserContentKitConfig noQuota  = makeConfig();
    noQuota._maxContentPerAccount = 0;
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    SW_EXPECT_FALSE( service.initialize( store, noQuota, nullptr, metricRegistry ) );
    store.shutdown();
}

SW_TEST_FILE_END()
