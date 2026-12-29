// ReceiptProviderEndToEndTest — 설정이 고른 실제 영수증 제공자를 로컬 가짜 끝점까지 잇는다. 제공자 파일 → 환경 변수 비밀 → 실제 HTTP 클라이언트 · TLS(자체 서명 인증서를 신뢰 파일로) · OpenSSL 서명 → 가짜 스토어 → 결과.
// 키는 케이스마다 새로 만들고 실제 계정은 쓰지 않는다. 응답 해석의 세부는 `TestSteamReceiptValidator.cpp` · `TestStoreReceiptValidators.cpp` 가 본다. 경제 키트 조립은 옵션으로 제공자를 세워 환불 조회가 끝점에 닿는지 본다.
// 지급(서비스 → 원장)은 `TestEconomyReceipts.cpp` 가 본다(nogpu).
#include "pch.h"

#include "Core/Encoding/Base64Util.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/WallClock.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Framework/ScopedEnvironmentVariable.h"
#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"
#include "Engine/Network/HTTP/HTTPServer.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/AppleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/ReceiptProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Network/HTTP/HTTPServerRequestTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Economy/Server/AppleJWSTestSigner.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroupTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineRuntimeFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Server/ProviderEndpointTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestReceiptProviderEndToEnd )

using namespace sw;

namespace
{
    constexpr uint64      kBuyer         = 42;
    constexpr const utf8* kAppID         = "com.x.game";
    constexpr const utf8* kSteamKey      = "steamkey";
    constexpr const utf8* kSteamEnv      = "SW_TEST_RECEIPT_STEAM_KEY";
    constexpr const utf8* kGoogleEnv     = "SW_TEST_RECEIPT_GOOGLE_ACCOUNT";
    constexpr const utf8* kAppleEnv      = "SW_TEST_RECEIPT_APPLE_KEY";
    constexpr const utf8* kSteamOrder    = "1234";
    constexpr const utf8* kAppleOrder    = "5678";
    constexpr const utf8* kGooglePayload = "gem100|TOKEN";

    struct ReceiptEndpointTestUtil
    {
    };

    /**
     * @brief 가짜 스토어(스팀 · 구글 · 애플을 한 HTTPS 서버로)입니다. `update` 를 부른 스레드에서 답합니다.
     * @details 인증서는 케이스마다 만든 자체 서명이고 그 PEM 이 제공자의 신뢰 파일입니다 - 운영의 CA 번들과 같은 길입니다.
     */
    struct FakeStoreEndpoint
    {
        unique_ptr<ITLSContext> _tlsContext{};
        SystemMonotonicClock    _clock{}; ///< 실제 소켓 · TLS 를 기다린다. `_server` 가 빌리므로 먼저 선언한다
        HTTPServer              _server{ _clock };
        string                  _trustFile{};
        string                  _appleTransaction{};
        vector<string>          _listSteamKey{};
        vector<string>          _listAppleAuthorization{};
        string                  _googleAuthorization{};
        int32                   _tokenRequestCount{ 0 };
        int32                   _acknowledgeCount{ 0 };
        int32                   _voidedRequestCount{ 0 };

        void start()
        {
            INetSecurityProvider& security = GameInstanceSubsystem::getSubsystem<INetSecurityProvider>();
            TLSContextDesc        settings;
            SW_REQUIRE_TRUE( security.tryMakeSelfSignedCertificate( "localhost", 1, settings._certificatePEM, settings._privateKeyPEM ) );
            _trustFile                                = test::ProviderEndpointTestUtil::writeScratchText( "store-trust.pem", settings._certificatePEM );
            expected<unique_ptr<ITLSContext>> context = security.createTLSContext( settings );
            SW_REQUIRE_TRUE_MSG( context.has_value(), context.has_value() ? "" : string( context.error().detail() ).c_str() );
            _tlsContext = std::move( context ).value();
            StreamTransportDesc transportSettings;
            transportSettings._ioThreadCount = 0;
            HTTPServerDesc serverSettings;
            serverSettings._pTLSContext    = _tlsContext.get();
            serverSettings._requestTimeout = Duration::fromMilliseconds( 60000 );
            SW_REQUIRE_TRUE( _server.initialize( StreamTransportFactory::createPlatformTransport(), transportSettings, serverSettings, SW_DELEGATE_METHOD( HTTPRequestFunction, &FakeStoreEndpoint::onRequest, this ) ) );
        }

        string makeBaseURL() const
        {
            StringBuilder<constant::buffer::kMax64> url;
            url.appendFormat( "https://localhost:%#", static_cast<int32>( _server.getListenPort() ) );
            return url.toString();
        }

        void onRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse )
        {
            string body;
            if ( request._path == "/token" )
            {
                ++_tokenRequestCount;
                SW_EXPECT_TRUE( HTTPServerRequestTestAccess::getBodyText( request ).find( "assertion=" ) != string_view::npos );
                body = R"({"access_token":"google-token","expires_in":3600})";
            }
            else if ( request._path.find( "QueryTxn" ) != string::npos )
            {
                const HTTPHeader* const pKey = request.findQuery( "key" );
                _listSteamKey.push_back( pKey != nullptr ? pKey->_value : string() );
                StringBuilder<constant::buffer::kMax256> bodyBuilder;
                bodyBuilder.appendFormat( R"({"response":{"result":"OK","params":{"orderid":"%#","status":"Succeeded","time":"2023-11-14T22:13:20Z","items":[{"itemid":"100","qty":1}]}}})", kSteamOrder );
                body = bodyBuilder.toString();
            }
            else if ( request._path.find( "/inApps/v1/transactions/" ) != string::npos )
            {
                const HTTPHeader* const pAuthorization = request.findHeader( "Authorization" );
                _listAppleAuthorization.push_back( pAuthorization != nullptr ? pAuthorization->_value : string() );
                StringBuilder<constant::buffer::kMax4096> bodyBuilder;
                bodyBuilder.appendFormat( R"({"signedTransactionInfo":"%#"})", _appleTransaction );
                body = bodyBuilder.toString();
            }
            else if ( request._path.find( "voidedpurchases" ) != string::npos )
            {
                ++_voidedRequestCount;
                body = "{}";
            }
            else if ( request._path.find( ":acknowledge" ) != string::npos )
            {
                ++_acknowledgeCount;
            }
            else
            {
                const HTTPHeader* const pAuthorization = request.findHeader( "Authorization" );
                _googleAuthorization                   = pAuthorization != nullptr ? pAuthorization->_value : string();
                body                                   = R"({"orderId":"GPA.1","purchaseState":0,"acknowledgementState":0,"purchaseTimeMillis":"1700000000000","obfuscatedExternalAccountId":"tok"})";
            }
            outResponse._bodyBytes.assign( body.begin(), body.end() );
        }
    };

    /** @brief 스토어마다 새 키와 비밀 환경 변수, 제공자 파일입니다. 키는 끝나면 사라집니다. */
    struct ReceiptCredentials
    {
        string                                      _appleRootFile{};
        test::AppleJWSTestSigner                    _appleSigner{};
        string                                      _googleAccountJSON{};
        string                                      _appleSigningKey{};
        unique_ptr<test::ScopedEnvironmentVariable> _steamEnv{};
        unique_ptr<test::ScopedEnvironmentVariable> _googleEnv{};
        unique_ptr<test::ScopedEnvironmentVariable> _appleEnv{};

        void make()
        {
            INetSecurityProvider& security = GameInstanceSubsystem::getSubsystem<INetSecurityProvider>();
            string                googleKey;
            NetPublicKey          publicKey;
            SW_REQUIRE_TRUE( security.tryMakeSigningKeyPair( NetSignatureAlgorithm::RsaPkcs1SHA256, googleKey, publicKey ) );
            StringBuilder<constant::buffer::kMax4096> accountJSON;
            accountJSON.appendFormat( R"({"project_id":"proj","client_email":"a@b","private_key":"%#"})", test::ProviderEndpointTestUtil::escapeJSONText( googleKey ) );
            _googleAccountJSON = accountJSON.toString();
            SW_REQUIRE_TRUE( security.tryMakeSigningKeyPair( NetSignatureAlgorithm::EcdsaP256Sha256, _appleSigningKey, publicKey ) );
            SW_REQUIRE_TRUE( _appleSigner.make( security, AppleReceiptSettings::kLeafOid, AppleReceiptSettings::kIntermediateOid ) );
            _appleRootFile = test::ProviderEndpointTestUtil::writeScratchText( "apple-root.pem", _appleSigner.getRootPEM() );
            _steamEnv      = make_unique<test::ScopedEnvironmentVariable>( kSteamEnv, kSteamKey );
            _googleEnv     = make_unique<test::ScopedEnvironmentVariable>( kGoogleEnv, _googleAccountJSON );
            _appleEnv      = make_unique<test::ScopedEnvironmentVariable>( kAppleEnv, _appleSigningKey );
        }

        /** @brief 애플이 주는 것과 같은 서명 거래(JWS)를 실제 키와 사슬로 만듭니다. */
        string makeAppleTransaction() const
        {
            StringBuilder<constant::buffer::kMax256> payload;
            payload.appendFormat( R"({"transactionId":"%#","productId":"gem100","bundleId":"%#","environment":"Production","appAccountToken":"tok","quantity":1,"purchaseDate":1700000000000})", kAppleOrder, kAppID );
            const string transaction = _appleSigner.makeJWS( GameInstanceSubsystem::getSubsystem<INetSecurityProvider>(), payload.view() );
            SW_EXPECT_FALSE( transaction.empty() );
            return transaction;
        }

        string writeProvidersFile( const string& baseURL ) const
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( R"({"providers":[
                {"type":"steam","appId":"480","keySecretEnvironment":"%#","baseUrl":"%#","buyerBinding":"linkedLogin","buyerLoginProvider":"steam"},
                {"type":"google","packageName":"%#","serviceAccountEnvironment":"%#","baseUrl":"%#","tokenUrl":"%#/token","buyerBinding":"accountToken"},
                {"type":"apple","issuerId":"issuer","keyId":"key","bundleId":"%#","signingKeySecretEnvironment":"%#","rootCertificateFile":"%#","baseUrl":"%#","buyerBinding":"accountToken"}
            ]})",
                                      kSteamEnv, baseURL, kAppID, kGoogleEnv, baseURL, baseURL, kAppID, kAppleEnv, _appleRootFile, baseURL );
            const string text{ textBuilder.view() };
            return test::ProviderEndpointTestUtil::writeScratchText( "receipts.json", text );
        }
    };

    /** @brief 제공자 파일 → 제공자 묶음 → 레지스트리 → 가짜 스토어입니다. 선언 순서가 수명이다 - 레지스트리가 묶음보다, 묶음이 끝점보다 먼저 내려간다. */
    struct ReceiptEndToEndTest
    {
        FakeStoreEndpoint                          _endpoint{};
        ReceiptCredentials                         _secrets{};
        SystemMonotonicClock                       _clock{};
        OnlineProviderGroup<ReceiptProviderConfig> _providers{};
        ReceiptValidatorRegistry                   _registry{};

        ReceiptEndToEndTest()
        {
            _endpoint.start();
            _secrets.make();
            _endpoint._appleTransaction = _secrets.makeAppleTransaction();
            _registry.setPendingLimits( 1, 1 ); // 서비스 없이 레지스트리를 바로 부른다. 케이스마다 한 번에 하나만 묻는다
        }

        ~ReceiptEndToEndTest()
        {
            _registry.shutdown();
            _providers.shutdown();
        }

        /** @brief 운영의 경제 키트 조립과 같은 순서로 파일에서 제공자를 세웁니다. */
        [[nodiscard]] expected<void> assemble()
        {
            const optional<AbsolutePath> providersFile = AbsolutePath::tryMake( _secrets.writeProvidersFile( _endpoint.makeBaseURL() ) );
            const optional<AbsolutePath> trustFile     = AbsolutePath::tryMake( _endpoint._trustFile );
            HTTP2ConnectionDesc          http2Settings;
            http2Settings._maxControlRepliesPerSecond = 32; // 온라인 서버 설정 파일의 값
            expected<void> providers                  = OnlineProviderGroupTestAccess::initialize( _providers, providersFile, trustFile, _clock, http2Settings );
            if ( providers.has_value() == false )
                return providers;
            for ( int32 index = 0; index < _providers.getProviderCount(); ++index )
            {
                SW_EXPECT_TRUE( _registry.registerValidator( _providers.getProvider( index ) ) );
            }
            return {};
        }

        void poll()
        {
            _registry.update( WallClock::nowUnixMilliseconds() );
            _endpoint._server.update();
        }

        ReceiptValidationResult validate( string_view storeName, string_view payload )
        {
            uint64 ticket = 0;
            SW_EXPECT_TRUE( _registry.submitValidation( storeName, payload, kBuyer, WallClock::nowUnixMilliseconds(), ticket ) == ReceiptSubmitStatus::Submitted );
            vector<ReceiptValidationResult> listResult;
            const bool                      bDone = test::ProviderEndpointTestUtil::pollUntil( [this]()
            { poll(); }, [this, &listResult]()
            {
                _registry.pollCompletions( listResult );
                return listResult.empty() == false;
            } );
            SW_EXPECT_TRUE( bDone );
            return listResult.empty() ? ReceiptValidationResult{} : listResult.front();
        }
    };
} // namespace

/** @brief [ReceiptEndToEndTest] 스팀: 파일이 고른 제공자가 환경 변수의 키로 TLS 끝점에 묻고 주문이 지급 가능으로 돌아온다 */
SW_TEST_CASE_F( ReceiptEndToEndTest, SteamReachesTheEndpoint )
{
    {
        const expected<void> assembled = assemble();
        SW_REQUIRE_TRUE_MSG( assembled.has_value(), assembled.has_value() ? string_view{} : assembled.error().message() );
    }
    SW_EXPECT_EQUAL( 3, _providers.getProviderCount() );
    const ReceiptValidationResult result = validate( "steam", kSteamOrder );
    SW_EXPECT_TRUE( result._status == ReceiptStatus::Valid );
    SW_EXPECT_EQUAL( string( kSteamOrder ), result._transactionID );
    SW_REQUIRE_EQUAL( size_t( 1 ), _endpoint._listSteamKey.size() );
    SW_EXPECT_EQUAL( string( kSteamKey ), _endpoint._listSteamKey[0] );
}

/** @brief [ReceiptEndToEndTest] 구글: 환경 변수의 서비스 계정을 OpenSSL 로 서명해 토큰을 받고, 구매를 확인한 뒤 지급 알림까지 끝점에 닿는다 */
SW_TEST_CASE_F( ReceiptEndToEndTest, GoogleReachesTheEndpoint )
{
    {
        const expected<void> assembled = assemble();
        SW_REQUIRE_TRUE_MSG( assembled.has_value(), assembled.has_value() ? string_view{} : assembled.error().message() );
    }
    const ReceiptValidationResult result = validate( "google", kGooglePayload );
    SW_EXPECT_TRUE( result._status == ReceiptStatus::Valid );
    SW_EXPECT_EQUAL( string( "GPA.1" ), result._transactionID );
    SW_EXPECT_EQUAL( string( "tok" ), result._storeBuyerID );
    SW_EXPECT_EQUAL( 1, _endpoint._tokenRequestCount );
    SW_EXPECT_EQUAL( string( "Bearer google-token" ), _endpoint._googleAuthorization );

    ReceiptDeliveryTask task;
    task._storeName   = "google";
    task._recordKey   = "rcpt.google/rec";
    task._deliveryKey = result._deliveryKey;
    SW_REQUIRE_TRUE( _registry.confirmDelivery( task, WallClock::nowUnixMilliseconds() ) );
    vector<ReceiptDeliveryResult> listServiceResult;
    SW_REQUIRE_TRUE( test::ProviderEndpointTestUtil::pollUntil( [this]()
    { poll(); }, [this, &listServiceResult]()
    {
        _registry.pollDeliveryResults( listServiceResult );
        return listServiceResult.empty() == false;
    } ) );
    SW_EXPECT_TRUE( listServiceResult[0]._status == ReceiptDeliveryStatus::Confirmed );
    SW_EXPECT_EQUAL( 1, _endpoint._acknowledgeCount );
}

/** @brief [ReceiptEndToEndTest] 애플: 환경 변수의 키로 서명한 JWT 를 보내고, 답의 JWS 를 실제 사슬 · 표지 확인으로 설정의 루트 파일까지 잇는다 */
SW_TEST_CASE_F( ReceiptEndToEndTest, AppleReachesTheEndpointAndVerifiesTheChain )
{
    {
        const expected<void> assembled = assemble();
        SW_REQUIRE_TRUE_MSG( assembled.has_value(), assembled.has_value() ? string_view{} : assembled.error().message() );
    }
    const ReceiptValidationResult result = validate( "apple", kAppleOrder );
    SW_EXPECT_TRUE_MSG( result._status == ReceiptStatus::Valid, result._failureText.c_str() );
    SW_EXPECT_EQUAL( string( kAppleOrder ), result._transactionID );
    SW_REQUIRE_EQUAL( size_t( 1 ), result._listItem.size() );
    SW_EXPECT_EQUAL( string( "gem100" ), result._listItem[0]._productID );
    SW_EXPECT_EQUAL( int64( 1 ), result._listItem[0]._quantity );
    SW_EXPECT_EQUAL( string( "tok" ), result._storeBuyerID );
    SW_REQUIRE_EQUAL( size_t( 1 ), _endpoint._listAppleAuthorization.size() );
    SW_EXPECT_TRUE( StringUtil::startsWith( _endpoint._listAppleAuthorization[0], "Bearer " ) );
}

/** @brief [ReceiptEndToEndTest] 비밀 환경 변수가 없으면 가짜로 대신 뜨지 않고 묶음 전체가 실패한다 */
SW_TEST_CASE_F( ReceiptEndToEndTest, MissingSecretStopsAssembly )
{
    SW_EXPECT_LOG( "Server.SecretNotSet" );
    _secrets._steamEnv.reset();
    const expected<void> failed1 = assemble();
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.find( kSteamEnv ) != string::npos );
    SW_EXPECT_EQUAL( 0, _providers.getProviderCount() );
}

/** @brief [ReceiptEndToEndTest] 경제 키트 조립: 설정 옵션이 고른 제공자로 서버가 서고, 서비스가 넘긴 조회 구간으로 구글 환불 조회가 끝점에 닿는다. 신뢰 파일이 빠지면 서지 않는다 */
SW_TEST_CASE( ReceiptKitAssemblyTest, KitParamsSelectTheProviders )
{
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "e2e.currencies.xml" ), R"(<CurrencyCatalog><Currency id="cur.gold"/><Currency id="cur.gem"/></CurrencyCatalog>)" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "e2e.offers.xml" ), R"(<OfferCatalog><Offer id="pack"><Price asset="cur.gold" amount="1"/><Grant asset="cur.gem" amount="1"/></Offer></OfferCatalog>)" ).has_value() );

    FakeStoreEndpoint endpoint;
    endpoint.start();
    INetSecurityProvider& security = GameInstanceSubsystem::getSubsystem<INetSecurityProvider>();
    string                googleKey;
    NetPublicKey          publicKey;
    SW_REQUIRE_TRUE( security.tryMakeSigningKeyPair( NetSignatureAlgorithm::RsaPkcs1SHA256, googleKey, publicKey ) );
    StringBuilder<constant::buffer::kMax4096> googleAccountJSON;
    googleAccountJSON.appendFormat( R"({"project_id":"proj","client_email":"a@b","private_key":"%#"})", test::ProviderEndpointTestUtil::escapeJSONText( googleKey ) );
    const test::ScopedEnvironmentVariable    googleEnv{ kGoogleEnv, googleAccountJSON.view() };
    const string                             baseURL = endpoint.makeBaseURL();
    StringBuilder<constant::buffer::kMax256> textBuilder;
    textBuilder.appendFormat( R"({"providers":[{"type":"google","packageName":"%#","serviceAccountEnvironment":"%#","baseUrl":"%#","tokenUrl":"%#/token","buyerBinding":"accountToken"}]})", kAppID, kGoogleEnv, baseURL, baseURL );
    const string providersFile =
        test::ProviderEndpointTestUtil::writeScratchText( "kit-receipts.json", textBuilder.toString() );

    constexpr const utf8* kServerJSON    = R"({ "_mapStore": { "local": { "_driver": "memory" } }, "_mapCache": { "local": { "_driver": "memory" } } })";
    const auto            makeOnlineJSON = [&providersFile]( string_view trustOption )
    {
        StringBuilder<constant::buffer::kMax2048> resultBuilder; // 경로 두 개가 붙어 1 KB 에 가깝다. 잘리면 JSON 이 깨진다
        resultBuilder.appendFormat( R"({ "_storeName": "local", "_cacheName": "local", "_mapKit": { "economy": {
            "_currencyCatalog": "%#/e2e.currencies.xml",
            "_offerCatalog": "%#/e2e.offers.xml",
            "_refundRecovery": "Debt", "_stash": { "_baseSlotCount": 8, "_slotsPerExpansion": 4, "_maxExpansionCount": 4, "_expansionCurrency": "cur.gold", "_expansionPrice": 100 },
            "_policy": { "_withdrawalSpan": 604800000, "_refundCursorRetry": 30000, "_deliveryScanInterval": 300000, "_deliveryAlarmMargin": 86400000, "_deliveryScanMaxCount": 200, "_auditMinuteOfDay": 270, "_receiptRedeemLimit": 10, "_receiptRedeemSpan": 60000, "_maxPendingReceiptPerAccount": 4, "_maxPendingReceiptCount": 256 },
            "_receiptProvidersFile": "%#"%# } } })",
                                    test::ScopedScratchDomain::kDomain, test::ScopedScratchDomain::kDomain, providersFile, trustOption );
        return test::OnlineRuntimeFixture::withBaseSettings( resultBuilder.view() );
    };

    {
        test::OnlineRuntimeFixture noTrust;
        const expected<void>       failed1 = noTrust.fromConfig( test::OnlineRuntimeFixture::withServerBaseSettings( kServerJSON ), makeOnlineJSON( "" ), WallClock::nowUnixMilliseconds() );
        SW_REQUIRE_FALSE( failed1.has_value() );
        StringBuilder<constant::buffer::kMax512> error1Builder;
        error1Builder.appendFormat( "%#", failed1.error() );
        const sw::string error1( error1Builder.view() );
        SW_EXPECT_TRUE( error1.find( "receiptTrustFile" ) != string::npos );
    }

    StringBuilder<constant::buffer::kMax256> trustOptionBuilder;
    trustOptionBuilder.appendFormat( R"(, "_receiptTrustFile": "%#")", endpoint._trustFile );
    const string               trustOption{ trustOptionBuilder.view() };
    test::OnlineRuntimeFixture fixture;
    {
        const expected<void> started = fixture.fromConfig( test::OnlineRuntimeFixture::withServerBaseSettings( kServerJSON ), makeOnlineJSON( trustOption ), WallClock::nowUnixMilliseconds() );
        SW_REQUIRE_TRUE_MSG( started.has_value(), started.has_value() ? string_view{} : started.error().message() );
    }
    SW_REQUIRE_TRUE( test::ProviderEndpointTestUtil::pollUntil( [&fixture, &endpoint]()
    {
        fixture.updateAll( test::OnlineTestClock{ WallClock::nowUnixMilliseconds() }, 1 );
        endpoint._server.update();
    }, [&endpoint]()
    { return endpoint._voidedRequestCount > 0; } ) );
    SW_EXPECT_EQUAL( 1, endpoint._tokenRequestCount );
}

/** @brief [ReceiptKitAssemblyTest] 저장소에 든 견본(`Hub.external.*`)이 같은 읽기를 지난다 - 견본이 코드와 어긋나 낡지 않게 한다 */
SW_TEST_CASE( ReceiptKitAssemblyTest, ExternalSampleConfigReads )
{
    ServerConfig       serverConfig;
    OnlineServerConfig onlineConfig;
    SW_REQUIRE_TRUE( ConfigSubsystem::readConfigFile( serverConfig, ConfigSubsystem::resolveConfigPath( "Config/Server/Online/Hub.external.json" ) ) == ReadResult::Read );
    SW_REQUIRE_TRUE( ConfigSubsystem::readConfigFile( onlineConfig, ConfigSubsystem::resolveConfigPath( "Config/Server/Online/Hub.external.online.json" ) ) == ReadResult::Read );
    const auto iterStore = serverConfig._mapStore.find( onlineConfig._storeName );
    const auto iterCache = serverConfig._mapCache.find( onlineConfig._cacheName );
    SW_REQUIRE_TRUE( iterStore != serverConfig._mapStore.end() );
    SW_REQUIRE_TRUE( iterCache != serverConfig._mapCache.end() );
    SW_EXPECT_EQUAL( string( "postgres" ), iterStore->second._driver );
    SW_EXPECT_EQUAL( string( "resp" ), iterCache->second._driver );

    const optional<AbsolutePath> providersFile = AbsolutePath::tryResolve( "Config/Server/Online/Providers/Hub.receipts.json", ProcessRoots::get()._project );
    SW_REQUIRE_TRUE( providersFile.has_value() );
    vector<ReceiptProviderConfig> listConfig;
    const expected<void>          read = OnlineProviderFile::read<ReceiptProviderConfig>( providersFile, sw::nullopt, "receiptProvidersFile", "receiptTrustFile", &ReceiptProviderConfig::readEntry, listConfig );
    SW_REQUIRE_TRUE_MSG( read.has_value(), read.has_value() ? string_view{} : read.error().message() );
    SW_EXPECT_EQUAL( size_t( 3 ), listConfig.size() );
}

SW_TEST_FILE_END()
