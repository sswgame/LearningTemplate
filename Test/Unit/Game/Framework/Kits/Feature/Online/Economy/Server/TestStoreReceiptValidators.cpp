// StoreReceiptValidatorTest · GoogleReceiptValidatorTest · AppleReceiptValidatorTest — 스토어 검증의 공통 틀(응답 분류 · 요청 대조 · 조회 구간 · 설정의 구매자 규칙)과 그 위의 구글 · 애플 파싱.
// 실제 HTTP 클라이언트가 루프백 망의 가짜 스토어(`HTTPServer`)와 말한다 — 바깥 서비스는 없다. 서명 · 사슬은 실제 OpenSSL 제공자가 케이스마다 만든 키와 테스트 사슬로 확인한다.
// 애플 사슬의 유효 기간이 지금 시각에서 시작하므로 애플 픽스처의 시계는 벽시계에서 출발한다. 스팀은 `TestSteamReceiptValidator.cpp`. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Time/IClock.h"
#include "Core/Time/WallClock.h"

#include "Engine/Network/HTTP/HTTPServer.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/AppleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/GoogleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/ReceiptProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/StoreReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Engine/Network/HTTP/HTTPClient.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/HTTP/HTTPServerRequestTestAccess.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Economy/Server/AppleJWSTestSigner.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestStoreReceiptValidators )

using namespace sw;

namespace
{
    /** @struct StoreReceiptValidatorTestAccess @brief `StoreReceiptValidator` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StoreReceiptValidatorTestAccess
    {
        static constexpr const utf8* kClassifyResponse = "classifyResponse";
        static constexpr const utf8* kApplyOrderInfo = "applyOrderInfo";

        static ReceiptResponseType classifyResponse( const HTTPClientResponse& response ) { return test::ReflectedMethod<ReceiptResponseType( const HTTPClientResponse& )>::callStatic<StoreReceiptValidator>( kClassifyResponse, response ); }
        static void                applyOrderInfo( const ReceiptQuery& query, const ReceiptOrderInfo& info, ReceiptValidationResult& inoutResult ) { test::ReflectedMethod<void( const ReceiptQuery&, const ReceiptOrderInfo&, ReceiptValidationResult& )>::callStatic<StoreReceiptValidator>( kApplyOrderInfo, query, info, inoutResult ); }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr Duration         kPoll     = Duration::fromSeconds( 3600 );
    constexpr Duration         kLookback = Duration::fromSeconds( 7200 );
    constexpr uint64           kBuyer    = 42;
    constexpr uint64           kTicket   = 9;
    constexpr const utf8*      kAppID    = "com.x.game";

    /** @brief 망 · 시계 · 가짜 서버 · 실제 HTTP 클라이언트의 묶음입니다. 선언 순서가 수명이다 — 망이 전송들보다 오래 산다. */
    struct LoopbackHTTP
    {
        LoopbackStreamNetwork _network{ 7u };
        ManualClock           _clock{ MonotonicMilliseconds{ 0 } };
        HTTPServer            _server{ _clock };
        HTTPClient            _client{ _clock };
    };

    struct StoreTestUtil
    {
        static ReceiptValidationRequest makeRequest( string_view storeName, string_view payload )
        {
            ReceiptValidationRequest request;
            request._storeName = string( storeName );
            request._payload   = string( payload );
            request._accountID = kBuyer;
            request._ticket    = kTicket;
            return request;
        }

        static void startServer( LoopbackHTTP& http, const HTTPRequestFunction& onRequest )
        {
            StreamTransportDesc transportSettings;
            transportSettings._ioThreadCount = 0;
            HTTPServer::Desc serverSettings;
            serverSettings._requestTimeout = Duration::fromMilliseconds( 60000 );
            SW_EXPECT_TRUE( http._server.initialize( http._network.createTransport(), transportSettings, serverSettings, onRequest ) );
            SW_EXPECT_TRUE( http._client.initialize( http._network.createTransport(), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ) );
        }

        /** @brief 가짜 서버의 평문 루프백 주소입니다. 개발 빌드의 설정 읽기만 받는다. */
        static SecureURL makeBaseURL( LoopbackHTTP& http )
        {
            StringBuilder<constant::buffer::kMax64> url;
            url.appendFormat( "http://127.0.0.1:%#", static_cast<int32>( http._server.getListenPort() ) );
            return SecureURL::parseFromConfig( url.view() ).value();
        }

        /** @brief 검증기와 가짜 상점 서버가 요청 사슬(토큰 · 조회 · 쪽 넘김)을 다 주고받을 만큼 돌립니다. */
        template <typename TRig>
        static void poll( TRig& fixture )
        {
            for ( int32 round = 0; round < 40; ++round )
            {
                fixture._pValidator->update( fixture._now );
                fixture._http._server.update();
            }
        }

        template <typename TRig>
        static vector<ReceiptRefundNotification> takeRefunds( const TRig& fixture )
        {
            vector<ReceiptRefundNotification> listNotification;
            fixture._pValidator->pollRefunds( listNotification );
            return listNotification;
        }

        /** @brief 요청 하나를 맡기고 왕복을 돌린 뒤 결과 하나를 받습니다. */
        template <typename TRig>
        static ReceiptValidationResult validate( TRig& fixture, string_view storeName, string_view payload )
        {
            fixture._pValidator->submitValidation( makeRequest( storeName, payload ), fixture._now );
            fixture.poll();
            vector<ReceiptValidationResult> listResult;
            fixture._pValidator->pollCompletions( listResult );
            SW_EXPECT_EQUAL( size_t( 1 ), listResult.size() );
            return listResult.empty() ? ReceiptValidationResult{} : listResult.front();
        }
    };

    /** @brief 가짜 구글입니다. */
    struct GoogleFixture
    {
        LoopbackHTTP                       _http{};
        INetSecurityProvider&              _security{ GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() };
        unique_ptr<GoogleReceiptValidator> _pValidator{};
        string                             _productBody{};
        vector<string>                     _listVoidedBody{}; ///< 쪽마다의 답. 순서대로 쓰고 다 쓰면 빈 답이다
        vector<string>                     _listVoidedStart{};
        vector<string>                     _listVoidedToken{};
        int32                              _productStatus{ HTTPConstant::kStatusOk };
        int32                              _voidedStatus{ HTTPConstant::kStatusOk };
        int32                              _tokenRequestCount{ 0 };
        int32                              _acknowledgeCount{ 0 };
        int32                              _acknowledgeStatus{ HTTPConstant::kStatusOk };
        UnixMilliseconds                   _now{ kNow };

        /** @param bRestoreCursor false 면 서비스가 기준 시각을 아직 넘기지 않은 제공자로 선다. */
        explicit GoogleFixture( bool bRestoreCursor = true )
        {
            StoreTestUtil::startServer( _http, SW_DELEGATE_METHOD( HTTPRequestFunction, &GoogleFixture::onRequest, this ) );
            string       serviceAccountKey; // 토큰 요청의 JWT(RS256)를 실제로 서명한다
            NetPublicKey publicKey;
            SW_EXPECT_TRUE( _security.tryMakeSigningKeyPair( NetSignatureAlgorithm::RsaPkcs1SHA256, serviceAccountKey, publicKey ) );
            GoogleReceiptValidator::Settings settings;
            settings._credentials._clientEmail   = "a@b";
            settings._credentials._privateKeyPEM = serviceAccountKey;
            StringBuilder<constant::buffer::kMax64> tokenURL;
            tokenURL.appendFormat( "%#/token", StoreTestUtil::makeBaseURL( _http ).str() );
            settings._credentials._tokenURL = SecureURL::parseFromConfig( tokenURL.view() ).value();
            settings._packageName           = kAppID;
            settings._baseURL               = StoreTestUtil::makeBaseURL( _http );
            settings._voidedPollInterval    = kPoll;
            settings._voidedLookback        = kLookback;
            _pValidator                     = make_unique<GoogleReceiptValidator>( std::move( settings ), &_security, &_http._client );
            if ( bRestoreCursor )
                _pValidator->restoreRefundCursor( UnixMilliseconds{} ); // 서비스가 저장소에서 읽어 넘기는 자리다 — 기준이 없는 첫 기동
        }

        void onRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse )
        {
            string body;
            if ( request._path == "/token" )
            {
                ++_tokenRequestCount;
                body = R"({"access_token":"T","expires_in":3600})";
            }
            else if ( request._path.find( "voidedpurchases" ) != string::npos )
            {
                const HTTPHeader* pStart = request.findQuery( "startTime" );
                const HTTPHeader* pToken = request.findQuery( "token" );
                _listVoidedStart.push_back( pStart != nullptr ? pStart->_value : string() );
                _listVoidedToken.push_back( pToken != nullptr ? pToken->_value : string() );
                if ( _listVoidedBody.empty() == false )
                {
                    body = _listVoidedBody.front();
                    _listVoidedBody.erase( _listVoidedBody.begin() );
                }
                else
                {
                    body = "{}";
                }
                outResponse._statusCode = _voidedStatus;
            }
            else if ( request._path.find( ":acknowledge" ) != string::npos )
            {
                ++_acknowledgeCount;
                outResponse._statusCode = _acknowledgeStatus; // 구글 문서: 성공하면 몸이 비어 있다
            }
            else
            {
                body                    = _productBody;
                outResponse._statusCode = _productStatus;
            }
            outResponse._bodyBytes.assign( body.begin(), body.end() );
        }

        void poll() { StoreTestUtil::poll( *this ); }

        ReceiptValidationResult validate( string_view payload = "gem100|TOKEN" ) { return StoreTestUtil::validate( *this, "google", payload ); }

        /** @brief 지급 알림 하나를 맡기고 왕복을 돌린 뒤 결과를 받습니다. */
        ReceiptDeliveryStatus confirmDelivery( string_view deliveryKey = "gem100|TOKEN" )
        {
            ReceiptDeliveryTask task;
            task._storeName   = "google";
            task._recordKey   = "rcpt.google/rec";
            task._deliveryKey = string( deliveryKey );
            _pValidator->confirmDelivery( task, _now );
            poll();
            vector<ReceiptDeliveryResult> listServiceResult;
            _pValidator->pollDeliveryResults( listServiceResult );
            SW_EXPECT_EQUAL( size_t( 1 ), listServiceResult.size() );
            if ( listServiceResult.empty() )
                return ReceiptDeliveryStatus::Retry;
            SW_EXPECT_EQUAL( string( "google" ), listServiceResult[0]._storeName );
            SW_EXPECT_EQUAL( string( "rcpt.google/rec" ), listServiceResult[0]._recordKey );
            return listServiceResult[0]._status;
        }

        vector<ReceiptRefundNotification> takeRefunds() const { return StoreTestUtil::takeRefunds( *this ); }
    };

    /** @brief 가짜 애플입니다. */
    struct AppleFixture
    {
        LoopbackHTTP                      _http{};
        INetSecurityProvider&             _security{ GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() };
        test::AppleJWSTestSigner          _signer{}; ///< 애플 표지 OID 를 단 테스트 사슬이다. 루트가 검증기의 신뢰 루트다
        unique_ptr<AppleReceiptValidator> _pValidator{};
        string                            _transactionBody{};
        vector<string>                    _listHistoryBody{}; ///< 쪽마다의 답. 순서대로 쓰고 다 쓰면 빈 답이다
        vector<int64>                     _listHistoryStart{};
        vector<string>                    _listHistoryToken{};
        vector<string>                    _listTransactionPath{};
        int32                             _transactionStatus{ HTTPConstant::kStatusOk };
        int32                             _historyStatus{ HTTPConstant::kStatusOk };
        const UnixMilliseconds            _start{ WallClock::nowUnixMilliseconds() }; ///< 사슬이 지금부터 하루 유효하므로 시계는 벽시계에서 출발한다
        UnixMilliseconds                  _now{ _start };

        /** @param bMarkedChain false 면 사슬에 애플 표지 OID 를 넣지 않는다(검증기는 그래도 표지를 요구한다). */
        explicit AppleFixture( bool bSandboxServer = false, bool bMarkedChain = true )
        {
            StoreTestUtil::startServer( _http, SW_DELEGATE_METHOD( HTTPRequestFunction, &AppleFixture::onRequest, this ) );
            SW_EXPECT_TRUE( bMarkedChain ? _signer.make( _security, AppleReceiptSettings::kLeafOid, AppleReceiptSettings::kIntermediateOid ) : _signer.make( _security, {}, {} ) );
            string       apiKey; // 서버 API 의 Authorization JWT(ES256)를 실제로 서명한다
            NetPublicKey publicKey;
            SW_EXPECT_TRUE( _security.tryMakeSigningKeyPair( NetSignatureAlgorithm::EcdsaP256Sha256, apiKey, publicKey ) );
            AppleReceiptSettings settings;
            settings._issuerID             = "issuer";
            settings._keyID                = "key";
            settings._privateKeyPEM        = apiKey;
            settings._bundleID             = kAppID;
            settings._baseURL              = StoreTestUtil::makeBaseURL( _http );
            settings._trustedRootsPEM      = _signer.getRootPEM();
            settings._historyPollInterval  = kPoll;
            settings._historyLookback      = kLookback;
            settings._bRequireAppleMarkers = SW_TRUE;
            settings._bSandboxServer       = bSandboxServer ? SW_TRUE : SW_FALSE;
            _pValidator                    = make_unique<AppleReceiptValidator>( std::move( settings ), &_security, &_http._client );
            _pValidator->restoreRefundCursor( UnixMilliseconds{} ); // 서비스가 저장소에서 읽어 넘기는 자리다 — 기준이 없는 첫 기동
        }

        void onRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse )
        {
            string body;
            if ( request._path == "/inApps/v1/notifications/history" ) // 애플 문서의 주소 그대로다 — 전에는 단수(`notification`)로 보내 모든 조회가 404 였다
            {
                JSONDocument document;
                int64        startMs = 0;
                SW_EXPECT_TRUE( document.tryParse( HTTPServerRequestTestAccess::getBodyText( request ) ) );
                SW_EXPECT_TRUE( document.getRoot().readMember( "startDate", Requirement::Optional, startMs ) );
                _listHistoryStart.push_back( startMs );
                const HTTPHeader* pToken = request.findQuery( "paginationToken" );
                _listHistoryToken.push_back( pToken != nullptr ? pToken->_value : string() );
                if ( _listHistoryBody.empty() == false )
                {
                    body = _listHistoryBody.front();
                    _listHistoryBody.erase( _listHistoryBody.begin() );
                }
                else
                {
                    body = R"({"hasMore":false,"notificationHistory":[]})";
                }
                outResponse._statusCode = _historyStatus;
            }
            else
            {
                _listTransactionPath.push_back( request._path );
                body                    = _transactionBody;
                outResponse._statusCode = _transactionStatus;
            }
            outResponse._bodyBytes.assign( body.begin(), body.end() );
        }

        void poll() { StoreTestUtil::poll( *this ); }

        ReceiptValidationResult validate( string_view payload = "1234" ) { return StoreTestUtil::validate( *this, "apple", payload ); }

        vector<ReceiptRefundNotification> takeRefunds() const { return StoreTestUtil::takeRefunds( *this ); }

        /** @brief 본문 @p payload 를 지금의 서명자(`_signer`)로 서명합니다. */
        string makeJWS( string_view payload ) const
        {
            const string jws = _signer.makeJWS( _security, payload );
            SW_EXPECT_FALSE( jws.empty() );
            return jws;
        }

        /** @brief 서명한 거래 본문을 담은 답을 정합니다. */
        void setTransaction( string_view payload )
        {
            StringBuilder<constant::buffer::kMax4096> body;
            body.appendFormat( R"({"signedTransactionInfo":"%#"})", makeJWS( payload ) );
            _transactionBody = body.toString();
        }

        /** @brief 거래 @p pTransactionID 의 환불 알림 항목(JSON)을 만듭니다. 알림과 그 안의 거래를 모두 지금의 서명자로 서명한다. */
        string makeRefundItem( const utf8* pTransactionID, const utf8* pEnvironment = "Production", const utf8* pNotificationBundleID = kAppID, const utf8* pTransactionBundleID = kAppID ) const
        {
            StringBuilder<constant::buffer::kMax256> transactionBody;
            transactionBody.appendFormat( R"({"transactionId":"%#","bundleId":"%#","revocationDate":1700000000000})", pTransactionID, pTransactionBundleID );
            const string                              transaction = makeJWS( transactionBody.view() );
            StringBuilder<constant::buffer::kMax4096> notificationBody;
            notificationBody.appendFormat( R"({"notificationType":"REFUND","data":{"bundleId":"%#","environment":"%#","signedTransactionInfo":"%#"}})", pNotificationBundleID, pEnvironment, transaction );
            const string                              notification = makeJWS( notificationBody.view() );
            StringBuilder<constant::buffer::kMax8192> item;
            item.appendFormat( R"({"signedPayload":"%#"})", notification );
            return item.toString();
        }

        /** @brief 루트가 다른 테스트 사슬입니다. 그 리프 키로 서명하면 우리 리프의 공개 키와 맞지 않는다. */
        test::AppleJWSTestSigner makeOtherSigner() const
        {
            test::AppleJWSTestSigner other;
            SW_EXPECT_TRUE( other.make( _security, AppleReceiptSettings::kLeafOid, AppleReceiptSettings::kIntermediateOid ) );
            return other;
        }
    };

    struct AppleBodyTestUtil
    {
        static string makeHistory( const string& items, const utf8* pNextToken = nullptr )
        {
            StringBuilder<constant::buffer::kMax8192> history;
            if ( pNextToken != nullptr )
                history.appendFormat( R"({"hasMore":true,"paginationToken":"%#","notificationHistory":[%#]})", pNextToken, items );
            else
                history.appendFormat( R"({"hasMore":false,"notificationHistory":[%#]})", items );
            return history.toString();
        }

        static constexpr const utf8* kGoodTransaction = R"({"transactionId":"1234","bundleId":"com.x.game","environment":"Production","productId":"gem100","quantity":2,"purchaseDate":1700000000000,"appAccountToken":"tok"})";
    };
} // namespace

/** @brief [StoreReceiptValidatorTest] 응답 분류: 전송 실패 · 3xx · 408 · 425 · 429 · 5xx 는 닿지 못함(영수증을 버리지 않는다), 401 · 403 은 자격 거절, 그 밖의 4xx 만 거절, 2xx 는 답이다 */
SW_TEST_CASE( StoreReceiptValidatorTest, ClassifyResponse )
{
    HTTPClientResponse response;
    response.setTransportFailed( "down" );
    SW_EXPECT_TRUE( StoreReceiptValidatorTestAccess::classifyResponse( response ) == ReceiptResponseType::Unreachable );
    for ( int32 status : { 301, 302, 307, 408, 425, 429, 500, 503 } )
    {
        response.setStatusCode( status );
        SW_EXPECT_TRUE( StoreReceiptValidatorTestAccess::classifyResponse( response ) == ReceiptResponseType::Unreachable );
    }
    for ( int32 status : { 401, 403 } )
    {
        response.setStatusCode( status );
        SW_EXPECT_TRUE( StoreReceiptValidatorTestAccess::classifyResponse( response ) == ReceiptResponseType::CredentialRejected );
    }
    for ( int32 status : { 400, 404, 410 } )
    {
        response.setStatusCode( status );
        SW_EXPECT_TRUE( StoreReceiptValidatorTestAccess::classifyResponse( response ) == ReceiptResponseType::Refused );
    }
    response.setStatusCode( 200 );
    SW_EXPECT_TRUE( StoreReceiptValidatorTestAccess::classifyResponse( response ) == ReceiptResponseType::Answered );
}

/** @brief [StoreReceiptValidatorTest] 요청 대조: 물은 거래 · 키 · 상품과 답이 다르면 Invalid, 거래 id 나 상품이 없으면 Invalid 이고, 답이 상품을 말하지 않으면 물은 상품을 쓴다. 정해지지 않은 답은 대조하지 않는다 */
SW_TEST_CASE( StoreReceiptValidatorTest, ApplyOrderFactsComparesWithTheAsk )
{
    const auto apply = []( const ReceiptQuery& query, const ReceiptOrderInfo& info )
    {
        ReceiptValidationResult result;
        result._transactionID = query._transactionID;
        StoreReceiptValidatorTestAccess::applyOrderInfo( query, info, result );
        return result;
    };

    ReceiptQuery queryOrder;
    queryOrder._transactionID = "1";
    ReceiptOrderInfo info;
    info._status        = ReceiptStatus::Valid;
    info._transactionID = "1";
    info._storeBuyerID  = "b";
    info._listItem.push_back( ReceiptLineItem{ "p", 1 } );
    SW_EXPECT_TRUE( apply( queryOrder, info )._status == ReceiptStatus::Valid );
    SW_EXPECT_EQUAL( string( "b" ), apply( queryOrder, info )._storeBuyerID );

    ReceiptOrderInfo otherOrder = info;
    otherOrder._transactionID   = "2";
    SW_EXPECT_TRUE( apply( queryOrder, otherOrder )._status == ReceiptStatus::Invalid );
    SW_EXPECT_EQUAL( string( "1" ), apply( queryOrder, otherOrder )._transactionID ); // 물은 거래로 남는다

    ReceiptOrderInfo otherRefund = otherOrder;
    otherRefund._status          = ReceiptStatus::Refunded;
    SW_EXPECT_TRUE( apply( queryOrder, otherRefund )._status == ReceiptStatus::Invalid );

    ReceiptOrderInfo noOrder = info;
    noOrder._transactionID.clear();
    SW_EXPECT_TRUE( apply( queryOrder, noOrder )._status == ReceiptStatus::Invalid );

    ReceiptOrderInfo noProduct = info;
    noProduct._listItem.clear();
    SW_EXPECT_TRUE( apply( queryOrder, noProduct )._status == ReceiptStatus::Invalid );
    ReceiptOrderInfo oneBadItem = info;
    oneBadItem._listItem.push_back( ReceiptLineItem{ "q", 0 } ); // 수를 모르는 줄 하나가 주문 전체를 거절한다
    SW_EXPECT_TRUE( apply( queryOrder, oneBadItem )._status == ReceiptStatus::Invalid );
    ReceiptOrderInfo oneNameless = info;
    oneNameless._listItem.push_back( ReceiptLineItem{ "", 1 } );
    SW_EXPECT_TRUE( apply( queryOrder, oneNameless )._status == ReceiptStatus::Invalid );
    ReceiptOrderInfo refundedNoProduct = noProduct;
    refundedNoProduct._status          = ReceiptStatus::Refunded;
    SW_EXPECT_TRUE( apply( queryOrder, refundedNoProduct )._status == ReceiptStatus::Refunded ); // 환불은 지급할 것을 고르지 않는다

    ReceiptQuery queryProduct;
    queryProduct._productID = "p";
    queryProduct._queryKey  = "k";
    ReceiptOrderInfo silent;
    silent._status        = ReceiptStatus::Valid;
    silent._transactionID = "9";
    silent._listItem.push_back( ReceiptLineItem{ "", 2 } );
    SW_EXPECT_TRUE( apply( queryProduct, silent )._status == ReceiptStatus::Valid );
    SW_EXPECT_EQUAL( string( "p" ), apply( queryProduct, silent )._listItem[0]._productID );
    SW_EXPECT_EQUAL( int64( 2 ), apply( queryProduct, silent )._listItem[0]._quantity );
    SW_EXPECT_EQUAL( string( "9" ), apply( queryProduct, silent )._transactionID );
    ReceiptOrderInfo otherProduct        = silent;
    otherProduct._listItem[0]._productID = "q";
    SW_EXPECT_TRUE( apply( queryProduct, otherProduct )._status == ReceiptStatus::Invalid );
    ReceiptOrderInfo otherKey = silent;
    otherKey._answeredKey     = "x";
    SW_EXPECT_TRUE( apply( queryProduct, otherKey )._status == ReceiptStatus::Invalid );

    ReceiptOrderInfo pending;
    pending._status = ReceiptStatus::Retry;
    SW_EXPECT_TRUE( apply( queryProduct, pending )._status == ReceiptStatus::Retry );
}

/** @brief [StoreReceiptValidatorTest] 조회 구간: 첫 조회가 기준이 되어 실패해도 시작점이 밀리지 않고, 끝까지 읽어야 옮겨지며, 잘리면 그 시각에서 바로 잇고 끝난 뒤에 처음 시작 시각으로 옮겨진다 */
SW_TEST_CASE( StoreReceiptValidatorTest, PollWindowMovesOnlyAfterAFullRead )
{
    ReceiptPollSpan window( Duration::fromMilliseconds( 100 ), Duration::fromMilliseconds( 10 ), Duration::zero() );
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1000 } ) );
    SW_EXPECT_FALSE( window.tryBegin( UnixMilliseconds{ 5000 } ) ); // 진행 중
    SW_EXPECT_EQUAL( int64( 990 ), window.getQueryStartTime().count() );
    SW_EXPECT_EQUAL( int64( 1000 ), window.getQueryEndTime().count() );
    window.finishFailed();
    SW_EXPECT_FALSE( window.tryBegin( UnixMilliseconds{ 1099 } ) ); // 주기 전
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1100 } ) );
    SW_EXPECT_EQUAL( int64( 990 ), window.getQueryStartTime().count() ); // 첫 조회가 실패해도 그대로다
    window.finishRead();

    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1200 } ) );
    SW_EXPECT_EQUAL( int64( 1090 ), window.getQueryStartTime().count() );
    window.continueFrom( UnixMilliseconds{ 1150 } );
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1201 } ) ); // 잘린 조회는 주기를 기다리지 않는다
    SW_EXPECT_EQUAL( int64( 1150 ), window.getQueryStartTime().count() );
    SW_EXPECT_EQUAL( int64( 1200 ), window.getQueryEndTime().count() );
    window.finishRead();
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1301 } ) );
    SW_EXPECT_EQUAL( int64( 1190 ), window.getQueryStartTime().count() );

    // 끝까지 갔지만 읽지 못한 항목이 있으면 이어 읽던 자리가 아니라 구간의 처음부터다.
    window.continueFrom( UnixMilliseconds{ 1250 } );
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1302 } ) );
    window.finishIncomplete();
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1402 } ) );
    SW_EXPECT_EQUAL( int64( 1190 ), window.getQueryStartTime().count() );
}

/** @brief [StoreReceiptValidatorTest] 조회 구간: 읽지 못한 표시는 잇는 조회에는 남고, 실패로 끝난 뒤 새로 시작한 조회에는 남지 않는다(남으면 성공한 조회가 구간을 한 번 옮기지 않는다) */
SW_TEST_CASE( StoreReceiptValidatorTest, PollWindowIncompleteMarkEndsWithItsQuery )
{
    ReceiptPollSpan window( Duration::fromMilliseconds( 100 ), Duration::fromMilliseconds( 10 ), Duration::zero() );
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1000 } ) );
    window.markIncomplete();
    window.continueFrom( UnixMilliseconds{ 995 } );
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1001 } ) );
    SW_EXPECT_TRUE( window.isIncomplete() ); // 잇는 조회는 앞 쪽의 표시를 지닌다
    window.finishIncomplete();
    SW_EXPECT_FALSE( window.isIncomplete() );

    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1101 } ) );
    window.markIncomplete();
    window.finishFailed();
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1201 } ) );
    SW_EXPECT_FALSE( window.isIncomplete() );
}

/** @brief [StoreReceiptValidatorTest] 조회 구간: 시작점은 스토어가 받는 가장 오랜 시각으로 잘린다 — 그보다 앞이면 조회가 영원히 400 이다 */
SW_TEST_CASE( StoreReceiptValidatorTest, PollWindowClampsToTheStoreLimit )
{
    ReceiptPollSpan window( Duration::fromMilliseconds( 100 ), Duration::fromMilliseconds( 10 ), Duration::fromMilliseconds( 500 ) );
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1000 } ) );
    window.finishFailed();
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 9000 } ) );
    SW_EXPECT_EQUAL( int64( 8500 ), window.getQueryStartTime().count() );
}

/** @brief [StoreReceiptValidatorTest] 조회 구간의 영속: 넣은 기준에서 잇고, 스토어 한계에 잘린 길이를 알며, 잘린 조회를 잇는 동안에는 다시 세지 않는다 */
SW_TEST_CASE( StoreReceiptValidatorTest, PollWindowRestoresAndKnowsWhatIsLost )
{
    ReceiptPollSpan window( Duration::fromMilliseconds( 100 ), Duration::fromMilliseconds( 10 ), Duration::fromMilliseconds( 500 ) );
    window.restore( UnixMilliseconds{ 800 } );
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 1000 } ) );
    SW_EXPECT_EQUAL( int64( 790 ), window.getQueryStartTime().count() ); // 재시작 전의 기준에서 잇는다
    SW_EXPECT_TRUE( window.getLost() == Duration::zero() );
    window.finishRead();
    SW_EXPECT_EQUAL( int64( 1000 ), window.getLastReadTime().count() );

    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 2000 } ) );
    SW_EXPECT_EQUAL( int64( 1500 ), window.getQueryStartTime().count() );
    SW_EXPECT_EQUAL( int64( 510 ), window.getLost().toMilliseconds() ); // 990 ~ 1500 은 스토어에 물을 수 없다
    window.continueFrom( UnixMilliseconds{ 1700 } );
    SW_EXPECT_TRUE( window.tryBegin( UnixMilliseconds{ 2001 } ) );
    SW_EXPECT_TRUE( window.getLost() == Duration::zero() );

    ReceiptPollSpan noLimit( Duration::fromMilliseconds( 100 ), Duration::fromMilliseconds( 10 ), Duration::zero() );
    noLimit.restore( UnixMilliseconds{ 1 } );
    SW_EXPECT_TRUE( noLimit.tryBegin( UnixMilliseconds{ 1000000 } ) );
    SW_EXPECT_TRUE( noLimit.getLost() == Duration::zero() );
}

/** @brief [GoogleReceiptValidatorTest] 재시작: 저장소의 기준을 받기 전에는 조회하지 않고, 받으면 그 기준에서 읽는다. 끝까지 읽어야 옮겨진 기준을 한 번 내준다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, RefundQueryWaitsForTheStoredCursor )
{
    GoogleFixture fixture( false );
    fixture.poll();
    SW_EXPECT_TRUE( fixture._listVoidedStart.empty() );

    UnixMilliseconds cursor;
    SW_EXPECT_FALSE( fixture._pValidator->takeRefundCursor( cursor ) );
    const UnixMilliseconds stored = kNow - kPoll * 5; // 다섯 주기 동안 꺼져 있었다 — 겹침(두 주기)보다 길다
    fixture._pValidator->restoreRefundCursor( stored );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listVoidedStart.size() );
    SW_EXPECT_EQUAL( to_string( ( stored - kLookback ).count() ), fixture._listVoidedStart[0] );

    SW_EXPECT_TRUE( fixture._pValidator->takeRefundCursor( cursor ) );
    SW_EXPECT_EQUAL( kNow.count(), cursor.count() );
    SW_EXPECT_FALSE( fixture._pValidator->takeRefundCursor( cursor ) );
}

/** @brief [GoogleReceiptValidatorTest] 멈춘 동안 스토어 한계(구글 30 일)를 넘겼으면 잘린 구간을 경고하고, 한계 안에서 조회는 이어진다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, GapBeyondTheStoreLimitWarns )
{
    SW_EXPECT_LOG( "StoreReceiptValidator.RefundGapBeyondStoreLimit" );
    constexpr Duration kDay = Duration::fromSeconds( 24 * 60 * 60 );
    GoogleFixture      fixture( false );
    fixture._pValidator->restoreRefundCursor( kNow - 40 * kDay );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listVoidedStart.size() );
    SW_EXPECT_EQUAL( to_string( ( kNow - kDay * 29 ).count() ), fixture._listVoidedStart[0] );
}

/** @brief [StoreReceiptValidatorTest] 설정의 구매자 규칙: 필수이고, 그 스토어가 줄 수 없는 묶기 · 모르는 값은 오류이며, `none` 은 적어야 받는다 */
SW_TEST_CASE( StoreReceiptValidatorTest, ProviderEntryRequiresABuyerBinding )
{
    const auto read = []( string_view text, ReceiptProviderConfig& outConfig )
    {
        const auto [entry, bEntryRead] = JSONFields::readText<OnlineProviderEntry>( text, "entry" );
        SW_EXPECT_TRUE( bEntryRead );
        return ReceiptProviderConfig::readEntry( entry, outConfig ).has_value();
    };
    {
        ReceiptProviderConfig config;
        SW_EXPECT_TRUE( read( R"({"type":"steam","appId":"480","keySecretEnvironment":"K","buyerBinding":"linkedLogin","buyerLoginProvider":"steam"})", config ) );
        SW_EXPECT_TRUE( config._buyerRule._binding == ReceiptBuyerBinding::LinkedLogin );
        SW_EXPECT_EQUAL( string( "steam" ), config._buyerRule._loginProvider );
    }
    {
        ReceiptProviderConfig config;
        SW_EXPECT_TRUE( read( R"({"type":"google","packageName":"p","serviceAccountEnvironment":"K","buyerBinding":"accountToken"})", config ) );
        SW_EXPECT_TRUE( config._buyerRule._binding == ReceiptBuyerBinding::AccountToken );
    }
    {
        ReceiptProviderConfig config;
        SW_EXPECT_TRUE( read( R"({"type":"google","packageName":"p","serviceAccountEnvironment":"K","buyerBinding":"none"})", config ) );
        SW_EXPECT_TRUE( config._buyerRule._binding == ReceiptBuyerBinding::None );
    }
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" ); // buyerBinding 을 빠뜨린 줄
    for ( const utf8* pText : {
              R"({"type":"steam","appId":"480","keySecretEnvironment":"K"})",
              R"({"type":"steam","appId":"480","keySecretEnvironment":"K","buyerBinding":"linkedLogin"})",
              R"({"type":"steam","appId":"480","keySecretEnvironment":"K","buyerBinding":"accountToken"})",
              R"({"type":"steam","appId":"480","keySecretEnvironment":"K","buyerBinding":"none","buyerLoginProvider":"steam"})",
              R"({"type":"google","packageName":"p","serviceAccountEnvironment":"K"})",
              R"({"type":"google","packageName":"p","serviceAccountEnvironment":"K","buyerBinding":"linkedLogin","buyerLoginProvider":"google"})",
              R"({"type":"google","packageName":"p","serviceAccountEnvironment":"K","buyerBinding":"weird"})",
          } )
    {
        ReceiptProviderConfig config;
        SW_EXPECT_FALSE_MSG( read( pText, config ), pText );
    }
}

/** @brief [GoogleReceiptValidatorTest] 정상 구매: 거래 id 는 주문 번호, 상품은 물은 것, 구매자는 답의 난독화 계정 id 다. 구매 확인은 검증에서 보내지 않고 알림 키와 기한(구매 + 3 일)만 싣는다 — 전에는 지급 전에 보내 지급이 지면 환불도 재시도도 없었다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, PurchasedIsValidAndWaitsForTheGrant )
{
    GoogleFixture fixture;
    fixture._productBody                     = R"({"orderId":"GPA.1","purchaseState":0,"acknowledgementState":0,"purchaseTimeMillis":"1700000000000","obfuscatedExternalAccountId":"tok"})";
    const ReceiptValidationResult result = fixture.validate();
    SW_EXPECT_TRUE( result._status == ReceiptStatus::Valid );
    SW_EXPECT_EQUAL( string( "google" ), result._storeName );
    SW_EXPECT_EQUAL( string( "GPA.1" ), result._transactionID );
    SW_REQUIRE_EQUAL( size_t( 1 ), result._listItem.size() );
    SW_EXPECT_EQUAL( string( "gem100" ), result._listItem[0]._productID );
    SW_EXPECT_EQUAL( int64( 1 ), result._listItem[0]._quantity ); // 구글 문서: 수를 말하지 않으면 하나다
    SW_EXPECT_EQUAL( string( "tok" ), result._storeBuyerID );
    SW_EXPECT_EQUAL( kNow.count(), result._purchaseTime.count() );
    SW_EXPECT_EQUAL( kTicket, result._ticket );
    SW_EXPECT_EQUAL( kBuyer, result._accountID );
    SW_EXPECT_EQUAL( string( "gem100|TOKEN" ), result._deliveryKey );
    SW_EXPECT_EQUAL( ( kNow + GoogleReceiptValidator::Settings::kAcknowledgeSpan ).count(), result._deliveryDeadline.count() );
    fixture.poll();
    SW_EXPECT_EQUAL( 0, fixture._acknowledgeCount );

    SW_EXPECT_TRUE( fixture.confirmDelivery() == ReceiptDeliveryStatus::Confirmed );
    SW_EXPECT_EQUAL( 1, fixture._acknowledgeCount );
}

/** @brief [GoogleReceiptValidatorTest] 이미 확인된 구매는 알릴 것이 없다. 취소 · 보류 답도 알림 키를 싣지 않는다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, OnlyUnacknowledgedPurchasesNeedConfirmation )
{
    GoogleFixture fixture;
    fixture._productBody = R"({"orderId":"GPA.1","purchaseState":0,"acknowledgementState":1})";
    SW_EXPECT_TRUE( fixture.validate()._deliveryKey.empty() );
    fixture._productBody = R"({"orderId":"GPA.1","purchaseState":1,"acknowledgementState":0})";
    SW_EXPECT_TRUE( fixture.validate()._deliveryKey.empty() );
    fixture._productBody = R"({"orderId":"GPA.1","purchaseState":2,"acknowledgementState":0})";
    SW_EXPECT_TRUE( fixture.validate()._deliveryKey.empty() );
    fixture._productBody                     = R"({"orderId":"GPA.1","purchaseState":0,"acknowledgementState":0})";
    const ReceiptValidationResult result = fixture.validate();
    SW_EXPECT_FALSE( result._deliveryKey.empty() );
    SW_EXPECT_EQUAL( ( kNow + GoogleReceiptValidator::Settings::kAcknowledgeSpan ).count(), result._deliveryDeadline.count() ); // 구매 시각이 없으면 지금부터 잰다
    fixture._productBody = R"({"orderId":"GPA.1","purchaseState":0})";                                                   // 확인했다고 말하지 않은 답이다(결함: 확인된 것으로 봐 알리지 않았다)
    SW_EXPECT_FALSE( fixture.validate()._deliveryKey.empty() );
}

/** @brief [GoogleReceiptValidatorTest] 구매 확인의 답: 5xx · 429 · 408 · 3xx · 자격 거절은 Retry(자격 거절은 토큰을 버린다), 그 밖의 4xx 는 Refused 다. 읽을 수 없는 키는 묻지 않고 Refused 다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, ConfirmDeliveryStatusDecidesRetry )
{
    SW_EXPECT_LOG( "GoogleReceiptValidator.GoogleRejectedAccessToken" );
    SW_EXPECT_LOG( "StoreReceiptValidator.DeliveryRefused" );
    SW_EXPECT_LOG( "StoreReceiptValidator.DeliveryKeyUnreadable" );
    GoogleFixture fixture;
    for ( int32 status : { 500, 503, 429, 408, 302 } )
    {
        fixture._acknowledgeStatus = status;
        SW_EXPECT_TRUE( fixture.confirmDelivery() == ReceiptDeliveryStatus::Retry );
    }
    const int32 tokensBefore = fixture._tokenRequestCount;
    fixture._acknowledgeStatus   = HTTPConstant::kStatusForbidden;
    SW_EXPECT_TRUE( fixture.confirmDelivery() == ReceiptDeliveryStatus::Retry );
    fixture._acknowledgeStatus = HTTPConstant::kStatusOk;
    SW_EXPECT_TRUE( fixture.confirmDelivery() == ReceiptDeliveryStatus::Confirmed );
    SW_EXPECT_EQUAL( tokensBefore + 1, fixture._tokenRequestCount );
    for ( int32 status : { 400, 404, 410 } )
    {
        fixture._acknowledgeStatus = status;
        SW_EXPECT_TRUE( fixture.confirmDelivery() == ReceiptDeliveryStatus::Refused );
    }
    const int32 asked = fixture._acknowledgeCount;
    SW_EXPECT_TRUE( fixture.confirmDelivery( "no-bar" ) == ReceiptDeliveryStatus::Refused );
    SW_EXPECT_EQUAL( asked, fixture._acknowledgeCount );
}

/** @brief [GoogleReceiptValidatorTest] 2xx 인데 JSON 이 아니면 Retry 다 — 전에는 Invalid 로 답해 결제한 사람의 영수증을 버렸다. 구매 확인도 보내지 않는다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, BodyThatIsNotJSONIsRetry )
{
    GoogleFixture fixture;
    for ( const utf8* pBody : { "", "<html>bad gateway</html>", R"({"orderId":"GPA)" } )
    {
        fixture._productBody                     = pBody;
        const ReceiptValidationResult result = fixture.validate();
        SW_EXPECT_TRUE_MSG( result._status == ReceiptStatus::Retry, pBody );
        SW_REQUIRE_EQUAL( size_t( 1 ), result._listItem.size() ); // 물은 상품이다
        SW_EXPECT_EQUAL( string( "gem100" ), result._listItem[0]._productID );
    }
    SW_EXPECT_EQUAL( 0, fixture._acknowledgeCount );
}

/** @brief [GoogleReceiptValidatorTest] 상태 표와 대조: 취소 Refunded, 보류 Retry, 다른 상품 · 다른 토큰의 답 · 주문 번호 없음 Invalid. 라이선스 테스트는 샌드박스다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, StateAndEchoDecideTheResult )
{
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" ); // 구매 상태가 없는 답
    GoogleFixture fixture;
    fixture._productBody = R"({"orderId":"GPA.1","purchaseState":1})";
    SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Refunded );
    fixture._productBody = R"({"purchaseState":2})";
    SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Retry );
    fixture._productBody = R"({"orderId":"GPA.1","purchaseState":0,"purchaseType":0})";
    SW_EXPECT_TRUE( fixture.validate()._bSandbox == SW_TRUE );
    fixture._productBody                           = R"({"orderId":"GPA.1","purchaseState":0,"quantity":3})";
    const ReceiptValidationResult multipleItem = fixture.validate();
    SW_EXPECT_TRUE( multipleItem._status == ReceiptStatus::Valid );
    SW_REQUIRE_EQUAL( size_t( 1 ), multipleItem._listItem.size() );
    SW_EXPECT_EQUAL( int64( 3 ), multipleItem._listItem[0]._quantity );
    for ( const utf8* pBody : {
              R"({"orderId":"GPA.1","purchaseState":0,"quantity":0})",
              R"({"orderId":"GPA.1","purchaseState":0,"quantity":-1})",
              R"({"orderId":"GPA.1","purchaseState":0,"productId":"other"})",
              R"({"orderId":"GPA.1","purchaseState":0,"purchaseToken":"OTHER"})",
              R"({"purchaseState":0})",
              R"({"orderId":"GPA.1","purchaseState":9})",
              R"({"orderId":"GPA.1"})",
              R"({})",
          } )
    {
        fixture._productBody                     = pBody;
        const ReceiptValidationResult result = fixture.validate();
        SW_EXPECT_TRUE_MSG( result._status == ReceiptStatus::Invalid, pBody );
        SW_EXPECT_FALSE( result._failureText.empty() );
    }
    SW_EXPECT_EQUAL( 0, fixture._acknowledgeCount ); // 확인 상태를 말하지 않은 답은 확인하지 않는다
}

/** @brief [GoogleReceiptValidatorTest] 상태 코드: 5xx · 429 · 408 · 425 · 3xx Retry, 400 · 404 · 410 Invalid, 401 · 403 은 토큰을 버리고 Retry 이며 다음 요청이 새 토큰을 받는다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, StatusSplitsRetryFromInvalidAndDropsTheToken )
{
    SW_EXPECT_LOG( "GoogleReceiptValidator.GoogleRejectedAccessToken" );
    GoogleFixture fixture;
    fixture._productBody = R"({"orderId":"GPA.1","purchaseState":0})";
    for ( int32 status : { 500, 429, 408, 425, 302, 307 } ) // 3xx · 408 · 425 를 Invalid 로 읽으면 결제한 영수증을 영영 버린다
    {
        fixture._productStatus = status;
        SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Retry );
    }
    for ( int32 status : { 400, 404, 410 } )
    {
        fixture._productStatus = status;
        SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Invalid );
    }
    const int32 tokensBefore = fixture._tokenRequestCount;
    fixture._productStatus       = HTTPConstant::kStatusForbidden;
    SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Retry );
    fixture._productStatus = HTTPConstant::kStatusOk;
    SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Valid );
    SW_EXPECT_EQUAL( tokensBefore + 1, fixture._tokenRequestCount );
}

/** @brief [GoogleReceiptValidatorTest] 영수증 모양이 틀리면 구글에 묻지 않고 Invalid 다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, MalformedReceiptNeverReachesGoogle )
{
    GoogleFixture fixture;
    fixture.poll();
    for ( const utf8* pPayload : { "", "gem100", "gem100|", "|TOKEN", "gem/100|TOKEN", "gem100|TO KEN" } )
    {
        const ReceiptValidationResult result = fixture.validate( pPayload );
        SW_EXPECT_TRUE_MSG( result._status == ReceiptStatus::Invalid, pPayload );
        SW_EXPECT_EQUAL( kBuyer, result._accountID );
    }
    SW_EXPECT_EQUAL( 0, fixture._acknowledgeCount );
}

/** @brief [GoogleReceiptValidatorTest] 무효 구매 목록: 쪽 토큰을 따라 끝까지 읽어 한 번씩 알리고, 끝난 뒤에야 구간이 옮겨진다. 주문 번호 없는 줄은 버린다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, VoidedFollowsPagesThenMovesTheWindow )
{
    GoogleFixture fixture;
    fixture._listVoidedBody.push_back( R"({"tokenPagination":{"nextPageToken":"P2"},"voidedPurchases":[{"orderId":"A","voidedTimeMillis":"1700000000000"},{"voidedTimeMillis":"1"}]})" );
    fixture._listVoidedBody.push_back( R"({"voidedPurchases":[{"orderId":"B"},{"orderId":"A"}]})" );
    fixture.poll();
    const vector<ReceiptRefundNotification> listNotification = fixture.takeRefunds();
    SW_REQUIRE_EQUAL( size_t( 2 ), listNotification.size() );
    SW_EXPECT_EQUAL( string( "A" ), listNotification[0]._transactionID );
    SW_EXPECT_EQUAL( kNow.count(), listNotification[0]._refunded.count() );
    SW_EXPECT_EQUAL( string( "B" ), listNotification[1]._transactionID );
    SW_EXPECT_EQUAL( kNow.count(), listNotification[1]._refunded.count() ); // 시각이 없으면 지금이다
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._listVoidedToken.size() );
    SW_EXPECT_TRUE( fixture._listVoidedToken[0].empty() );
    SW_EXPECT_EQUAL( string( "P2" ), fixture._listVoidedToken[1] );

    fixture._now += kPoll;
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 3 ), fixture._listVoidedStart.size() );
    SW_EXPECT_EQUAL( to_string( ( kNow - kLookback ).count() ), fixture._listVoidedStart[2] );
}

/** @brief [GoogleReceiptValidatorTest] 수량 부분 환불(`voidedQuantity`)은 건마다 그 수의 Units 알림이고, 같은 주문의 다른 건은 따로 알린다. 수가 없으면 주문 전체다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, VoidedQuantityIsAPartialRefund )
{
    GoogleFixture fixture;
    fixture._listVoidedBody.push_back(
        R"({"voidedPurchases":[{"orderId":"A","voidedTimeMillis":"1700000000000","voidedQuantity":1},{"orderId":"A","voidedTimeMillis":"1700000000500","voidedQuantity":2},{"orderId":"B","voidedTimeMillis":"1700000000000"}]})" );
    fixture.poll();
    const vector<ReceiptRefundNotification> listNotification = fixture.takeRefunds();
    SW_REQUIRE_EQUAL( size_t( 3 ), listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._extent == ReceiptRefundExtent::Units );
    SW_EXPECT_EQUAL( int64( 1 ), listNotification[0]._quantity );
    SW_EXPECT_TRUE( listNotification[0]._productID.empty() ); // 구글은 상품을 말하지 않는다
    SW_EXPECT_TRUE( listNotification[0]._refundID != listNotification[1]._refundID );
    SW_EXPECT_EQUAL( int64( 2 ), listNotification[1]._quantity );
    SW_EXPECT_TRUE( listNotification[2]._extent == ReceiptRefundExtent::WholeOrder );
    SW_EXPECT_EQUAL( string( "B" ), listNotification[2]._transactionID );
}

/** @brief [GoogleReceiptValidatorTest] 무효 구매 목록을 읽지 못하면(5xx · JSON 아님) 구간을 옮기지 않는다 */
SW_TEST_CASE( GoogleReceiptValidatorTest, FailedVoidedKeepsTheWindow )
{
    SW_EXPECT_LOG( "StoreReceiptValidator.RefundQueryFailed" );
    GoogleFixture fixture;
    fixture.poll();
    fixture._voidedStatus = 500;
    fixture._now += kPoll;
    fixture.poll();
    fixture._voidedStatus = HTTPConstant::kStatusOk;
    fixture._listVoidedBody.push_back( "not json" );
    fixture._now += kPoll;
    fixture.poll();
    fixture._now += kPoll;
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 4 ), fixture._listVoidedStart.size() );
    for ( const string& start : fixture._listVoidedStart )
    {
        SW_EXPECT_EQUAL( to_string( ( kNow - kLookback ).count() ), start );
    }
}

/** @brief [AppleReceiptValidatorTest] 정상 거래: 서명한 답의 값이 결과가 되고 구매자는 `appAccountToken` 이다. 운영 환경은 샌드박스가 아니다 */
SW_TEST_CASE( AppleReceiptValidatorTest, SignedTransactionIsValid )
{
    AppleFixture fixture;
    fixture.setTransaction( AppleBodyTestUtil::kGoodTransaction );
    const ReceiptValidationResult result = fixture.validate();
    SW_EXPECT_TRUE( result._status == ReceiptStatus::Valid );
    SW_EXPECT_EQUAL( string( "apple" ), result._storeName );
    SW_EXPECT_EQUAL( string( "1234" ), result._transactionID );
    SW_REQUIRE_EQUAL( size_t( 1 ), result._listItem.size() );
    SW_EXPECT_EQUAL( string( "gem100" ), result._listItem[0]._productID );
    SW_EXPECT_EQUAL( int64( 2 ), result._listItem[0]._quantity );
    SW_EXPECT_EQUAL( string( "tok" ), result._storeBuyerID );
    SW_EXPECT_EQUAL( kNow.count(), result._purchaseTime.count() );
    SW_EXPECT_TRUE( result._bSandbox == SW_FALSE );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listTransactionPath.size() );
    SW_EXPECT_EQUAL( string( "/inApps/v1/transactions/1234" ), fixture._listTransactionPath[0] );
}

/** @brief [AppleReceiptValidatorTest] 읽지 못한 답은 영수증을 버리지 않는다: JSON 아님 · 서명 글 없음 · 사슬 확인 실패는 Retry 다(전에는 모두 Invalid 였다) */
SW_TEST_CASE( AppleReceiptValidatorTest, UnreadableAnswersAreRetry )
{
    SW_EXPECT_LOG( "AppleReceiptValidator.SignedTransactionAppleDoes" );
    AppleFixture fixture;
    for ( const utf8* pBody : { "", "<html></html>", R"({"signedTransactionInfo")", "{}", R"({"signedTransactionInfo":7})", R"({"signedTransactionInfo":"a.b"})" } )
    {
        fixture._transactionBody                 = pBody;
        const ReceiptValidationResult result = fixture.validate();
        SW_EXPECT_TRUE_MSG( result._status == ReceiptStatus::Retry, pBody );
        SW_EXPECT_EQUAL( string( "1234" ), result._transactionID );
    }
    const test::AppleJWSTestSigner good  = fixture._signer;
    const test::AppleJWSTestSigner other = fixture.makeOtherSigner();
    fixture._signer._listX5cPEM.erase( fixture._signer._listX5cPEM.begin() + 1 ); // 중간 인증서가 빠져 사슬이 끊긴다
    fixture.setTransaction( AppleBodyTestUtil::kGoodTransaction );
    SW_EXPECT_TRUE_MSG( fixture.validate()._status == ReceiptStatus::Retry, "broken chain" );
    fixture._signer                = good;
    fixture._signer._signingKeyPEM = other._signingKeyPEM; // 사슬은 맞고 서명이 다른 키다
    fixture.setTransaction( AppleBodyTestUtil::kGoodTransaction );
    SW_EXPECT_TRUE_MSG( fixture.validate()._status == ReceiptStatus::Retry, "wrong signature" );
    fixture._signer = other; // 스스로는 맞지만 신뢰하지 않는 루트의 사슬이다
    fixture.setTransaction( AppleBodyTestUtil::kGoodTransaction );
    SW_EXPECT_TRUE_MSG( fixture.validate()._status == ReceiptStatus::Retry, "untrusted root" );
    fixture._signer = good;
    fixture.setTransaction( AppleBodyTestUtil::kGoodTransaction );
    SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Valid );
}

/** @brief [AppleReceiptValidatorTest] 같은 루트의 사슬이라도 애플 표지(리프 · 중간 OID)가 없으면 Retry 다 — 루트가 발급한 다른 인증서로 서명을 꾸미지 못한다 */
SW_TEST_CASE( AppleReceiptValidatorTest, ChainWithoutAppleMarkersIsRefused )
{
    SW_EXPECT_LOG( "AppleReceiptValidator.SignedTransactionAppleDoes" );
    AppleFixture fixture( false, false );
    fixture.setTransaction( AppleBodyTestUtil::kGoodTransaction );
    SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Retry );
}

/** @brief [AppleReceiptValidatorTest] 서명한 답의 대조: 다른 거래 · 다른 번들 · 상품 없음 · 환경 없음은 Invalid, 취소된 거래는 Refunded 다 */
SW_TEST_CASE( AppleReceiptValidatorTest, SignedPropertiesAreCompared )
{
    AppleFixture fixture;
    for ( const utf8* pPayload : {
              R"({"transactionId":"9999","bundleId":"com.x.game","environment":"Production","productId":"gem100"})",
              R"({"bundleId":"com.x.game","environment":"Production","productId":"gem100"})",
              R"({"transactionId":"1234","bundleId":"com.other","environment":"Production","productId":"gem100"})",
              R"({"transactionId":"1234","environment":"Production","productId":"gem100"})",
              R"({"transactionId":"1234","bundleId":"com.x.game","environment":"Production","quantity":1})",
              R"({"transactionId":"1234","bundleId":"com.x.game","environment":"Production","productId":"gem100"})",
              R"({"transactionId":"1234","bundleId":"com.x.game","environment":"Production","productId":"gem100","quantity":0})",
              R"({"transactionId":"1234","bundleId":"com.x.game","productId":"gem100"})",
          } )
    {
        fixture.setTransaction( pPayload );
        const ReceiptValidationResult result = fixture.validate();
        SW_EXPECT_TRUE_MSG( result._status == ReceiptStatus::Invalid, pPayload );
        SW_EXPECT_FALSE( result._failureText.empty() );
    }
    fixture.setTransaction( R"({"transactionId":"1234","bundleId":"com.x.game","environment":"Production","revocationDate":1700000000000})" );
    SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Refunded );
}

/** @brief [AppleReceiptValidatorTest] 환경: 정확히 Production 인 것만 운영 결제다 — Sandbox 와 모르는 값(Xcode)은 샌드박스로 표시되어 서비스가 운영 서버에서 거절한다 */
SW_TEST_CASE( AppleReceiptValidatorTest, OnlyProductionIsNotSandbox )
{
    AppleFixture fixture;
    for ( const utf8* pEnvironment : { "Sandbox", "Xcode", "production" } )
    {
        StringBuilder<constant::buffer::kMax256> transaction;
        transaction.appendFormat( R"({"transactionId":"1234","bundleId":"com.x.game","productId":"gem100","quantity":1,"environment":"%#"})", pEnvironment );
        fixture.setTransaction( transaction.view() );
        const ReceiptValidationResult result = fixture.validate();
        SW_EXPECT_TRUE( result._status == ReceiptStatus::Valid );
        SW_EXPECT_TRUE_MSG( result._bSandbox == SW_TRUE, pEnvironment );
    }
}

/** @brief [AppleReceiptValidatorTest] 상태 코드: 401 · 403 은 토큰 문제라 Retry 이고 오류 로그, 5xx · 429 Retry, 404 Invalid. 숫자가 아닌 영수증은 묻지 않는다 */
SW_TEST_CASE( AppleReceiptValidatorTest, StatusSplitsRetryFromInvalid )
{
    SW_EXPECT_LOG( "AppleReceiptValidator.AppleRejectedAppStore" );
    AppleFixture fixture;
    fixture.setTransaction( AppleBodyTestUtil::kGoodTransaction );
    for ( int32 status : { 401, 403, 500, 429 } )
    {
        fixture._transactionStatus = status;
        SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Retry );
    }
    fixture._transactionStatus = 404;
    SW_EXPECT_TRUE( fixture.validate()._status == ReceiptStatus::Invalid );
    const size_t asked = fixture._listTransactionPath.size();
    SW_EXPECT_TRUE( fixture.validate( "1/../2" )._status == ReceiptStatus::Invalid );
    SW_EXPECT_EQUAL( asked, fixture._listTransactionPath.size() );
}

/** @brief [AppleReceiptValidatorTest] 환불 기록: 우리 번들 · 환경의 환불만 알린다. 다른 번들의 알림 · 다른 번들의 거래 · 샌드박스 알림 · 숫자가 아닌 거래는 버린다 */
SW_TEST_CASE( AppleReceiptValidatorTest, RefundHistoryFilters )
{
    AppleFixture                              fixture;
    StringBuilder<constant::buffer::kMax8192> items;
    items.appendFormat( "%#,%#,%#,%#,%#,%#", fixture.makeRefundItem( "1" ), fixture.makeRefundItem( "2", "Sandbox" ), fixture.makeRefundItem( "3", "Production", "com.other" ),
                        fixture.makeRefundItem( "4", "Production", kAppID, "com.other" ), fixture.makeRefundItem( "x5" ), fixture.makeRefundItem( "1" ) );
    fixture._listHistoryBody.push_back( AppleBodyTestUtil::makeHistory( items.toString() ) );
    fixture.poll();
    const vector<ReceiptRefundNotification> listNotification = fixture.takeRefunds();
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() );
    SW_EXPECT_EQUAL( string( "apple" ), listNotification[0]._storeName );
    SW_EXPECT_EQUAL( string( "1" ), listNotification[0]._transactionID );
    SW_EXPECT_EQUAL( kNow.count(), listNotification[0]._refunded.count() );
}

/** @brief [AppleReceiptValidatorTest] 확인하지 못한 환불 알림이 있으면 구간을 옮기지 않아 다음 조회가 다시 읽는다 — 전에는 건너뛰고 구간을 옮겨 그 환불을 영영 놓쳤다 */
SW_TEST_CASE( AppleReceiptValidatorTest, UnverifiedNotificationKeepsTheWindow )
{
    SW_EXPECT_LOG( "AppleReceiptValidator.AppleNotificationDoesNot" );
    AppleFixture fixture;
    using Body                          = AppleBodyTestUtil;
    const test::AppleJWSTestSigner good = fixture._signer;
    fixture._signer._listX5cPEM.erase( fixture._signer._listX5cPEM.begin() + 1 ); // 중간 인증서가 빠져 사슬이 끊긴다
    fixture._listHistoryBody.push_back( Body::makeHistory( fixture.makeRefundItem( "1" ) ) );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.takeRefunds().empty() );

    fixture._signer = good;
    fixture._listHistoryBody.push_back( Body::makeHistory( fixture.makeRefundItem( "1" ) ) );
    fixture._now += kPoll;
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.takeRefunds().size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._listHistoryStart.size() );
    SW_EXPECT_EQUAL( ( fixture._start - kLookback ).count(), fixture._listHistoryStart[1] ); // 그대로다

    const UnixMilliseconds readAt = fixture._now;
    fixture._now += kPoll;
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 3 ), fixture._listHistoryStart.size() );
    SW_EXPECT_EQUAL( ( readAt - kLookback ).count(), fixture._listHistoryStart[2] ); // 다 읽은 뒤에 옮겨진다
}

/** @brief [AppleReceiptValidatorTest] 환불 기록의 쪽은 끝까지 따라간다 — 전에는 열 쪽에서 멈추고도 구간을 옮겨 뒤쪽 환불을 놓쳤다 */
SW_TEST_CASE( AppleReceiptValidatorTest, RefundHistoryFollowsEveryPage )
{
    AppleFixture fixture;
    using Body                 = AppleBodyTestUtil;
    constexpr int32 kPageCount = 12;
    for ( int32 page = 0; page < kPageCount; ++page )
    {
        const string nextToken = to_string( page + 1 );
        fixture._listHistoryBody.push_back( Body::makeHistory( fixture.makeRefundItem( to_string( page + 100 ).c_str() ), page + 1 < kPageCount ? nextToken.c_str() : nullptr ) );
    }
    for ( int32 round = 0; round < kPageCount; ++round )
    {
        fixture.poll();
    }
    SW_EXPECT_EQUAL( static_cast<size_t>( kPageCount ), fixture.takeRefunds().size() );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kPageCount ), fixture._listHistoryToken.size() );
    SW_EXPECT_EQUAL( string( "11" ), fixture._listHistoryToken[11] );

    fixture._now += kPoll;
    fixture.poll();
    SW_REQUIRE_EQUAL( static_cast<size_t>( kPageCount + 1 ), fixture._listHistoryStart.size() );
    SW_EXPECT_EQUAL( ( fixture._start - kLookback ).count(), fixture._listHistoryStart[kPageCount] ); // 끝까지 읽은 조회가 시작한 시각이 기준이다
}

/** @brief [AppleReceiptValidatorTest] 쪽이 더 있다는데 토큰이 없으면 구간을 옮기지 않는다 */
SW_TEST_CASE( AppleReceiptValidatorTest, MoreWithoutTokenKeepsTheWindow )
{
    AppleFixture fixture;
    fixture._listHistoryBody.push_back( R"({"hasMore":true,"notificationHistory":[]})" );
    fixture.poll();
    fixture._now += kPoll;
    fixture.poll();
    fixture._now += kPoll;
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 3 ), fixture._listHistoryStart.size() );
    SW_EXPECT_EQUAL( ( fixture._start - kLookback ).count(), fixture._listHistoryStart[1] );
    SW_EXPECT_EQUAL( ( fixture._start + kPoll - kLookback ).count(), fixture._listHistoryStart[2] );
}

/** @brief [AppleReceiptValidatorTest] 알림 이력의 시작점 한계는 환경을 따른다(애플 문서: 운영 180 일, 샌드박스 30 일, 코드는 하루 여유) — 샌드박스에 180 일을 쓰면 긴 중단 뒤 조회가 영원히 거절된다 */
SW_TEST_CASE( AppleReceiptValidatorTest, HistoryLimitFollowsTheEnvironment )
{
    SW_EXPECT_LOG( "StoreReceiptValidator.RefundQueryFailed" );
    SW_EXPECT_LOG( "StoreReceiptValidator.RefundGapBeyondStoreLimit" );
    constexpr Duration   kDay = Duration::fromSeconds( 24 * 60 * 60 );
    AppleReceiptSettings settings;
    SW_EXPECT_TRUE( settings.getHistoryMaxAge() == kDay * 179 );
    settings._bSandboxServer = SW_TRUE;
    SW_EXPECT_TRUE( settings.getHistoryMaxAge() == kDay * 29 );

    AppleFixture fixture( true );
    fixture._historyStatus = 500;
    fixture.poll();
    fixture._now += kDay * 40; // 샌드박스 한계를 넘은 중단
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._listHistoryStart.size() );
    SW_EXPECT_EQUAL( ( fixture._now - kDay * 29 ).count(), fixture._listHistoryStart[1] );
}

/** @brief [AppleReceiptValidatorTest] 종료: 날아가던 검증은 한 번만 Retry 로 끝나고 새 조회를 보내지 않는다 */
SW_TEST_CASE( AppleReceiptValidatorTest, ShutdownFinishesInFlightAsRetry )
{
    AppleFixture fixture;
    fixture.setTransaction( AppleBodyTestUtil::kGoodTransaction );
    fixture.poll();
    fixture._pValidator->submitValidation( StoreTestUtil::makeRequest( "apple", "1234" ), fixture._now );
    fixture._pValidator->shutdown();
    fixture.poll();
    vector<ReceiptValidationResult> listResult;
    fixture._pValidator->pollCompletions( listResult );
    SW_REQUIRE_EQUAL( size_t( 1 ), listResult.size() );
    SW_EXPECT_TRUE( listResult[0]._status == ReceiptStatus::Retry );
    SW_EXPECT_EQUAL( string( "1234" ), listResult[0]._transactionID );
    const size_t polled = fixture._listHistoryStart.size();
    fixture._now += kPoll * 2;
    fixture.poll();
    SW_EXPECT_EQUAL( polled, fixture._listHistoryStart.size() );
}

/** @brief [AppleReceiptValidatorTest] 서버 API 토큰을 서명하지 못하면 요청을 보내지 않고 Retry 다. 빈 `Authorization` 으로 보내면 401 이 "애플이 우리 자격을 거절" 로 읽혀 원인이 가려진다 */
SW_TEST_CASE( AppleReceiptValidatorTest, UnsignableTokenSendsNothing )
{
    SW_EXPECT_LOG( "OpenSSLNetSecurity.CouldNotSign" );
    SW_EXPECT_LOG( "AppleReceiptValidator.CouldNotSignApp" );
    SW_EXPECT_LOG( "StoreReceiptValidator.RequestLeavesBaseURL" );
    AppleFixture         fixture;
    AppleReceiptSettings settings;
    settings._issuerID                   = "issuer";
    settings._keyID                      = "key";
    settings._privateKeyPEM              = SecretText( "not a PEM key" );
    settings._bundleID                   = kAppID;
    settings._baseURL                    = StoreTestUtil::makeBaseURL( fixture._http );
    settings._trustedRootsPEM            = fixture._signer.getRootPEM();
    fixture._pValidator                      = make_unique<AppleReceiptValidator>( std::move( settings ), &fixture._security, &fixture._http._client );
    const ReceiptValidationResult result = StoreTestUtil::validate( fixture, "apple", "1234" );
    SW_EXPECT_TRUE( result._status == ReceiptStatus::Retry );
    SW_EXPECT_TRUE( fixture._listTransactionPath.empty() );
}

SW_TEST_FILE_END()
