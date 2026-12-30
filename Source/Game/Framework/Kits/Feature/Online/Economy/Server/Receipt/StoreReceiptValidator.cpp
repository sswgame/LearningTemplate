#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/StoreReceiptValidator.h"

#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Network/HTTP/HTTPClient.h"

#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"

namespace sw
{
    namespace
    {
        struct StoreReceiptValidatorInternal
        {
            static constexpr size_t kMaxNotifiedRefundCount = 100000; ///< 겹친 조회에서 같은 거래를 두 번 알리지 않으려고 기억하는 상한
            static constexpr size_t kMaxNumericIDSize       = 20;     ///< uint64 의 최대 자릿수

            /** @brief 겹친 조회에서 같은 환불을 가르는 키입니다. 같은 거래의 부분 환불은 id 가 달라 따로 알린다. */
            static string makeNotifiedKey( const ReceiptRefundNotification& notification )
            {
                StringBuilder<constant::buffer::kMax256> key;
                key.appendFormat( "%#/%#", notification._transactionID, notification._refundID );
                return key.toString();
            }

            static void reject( ReceiptValidationResult& inoutResult, const utf8* pText )
            {
                inoutResult._status      = ReceiptStatus::Invalid;
                inoutResult._failureText = pText;
            }
        };
    } // namespace

    ReceiptPollSpan::ReceiptPollSpan( Duration interval, Duration lookback, Duration maxAge )
        : _interval{ interval }
        , _lookback{ lookback }
        , _maxAge{ maxAge }
        , _next{}
        , _last{}
        , _start{}
        , _cursor{}
        , _bInFlight{ SW_FALSE }
        , _bIncomplete{ SW_FALSE }
    {
    }

    bool ReceiptPollSpan::tryBegin( UnixMilliseconds now )
    {
        if ( _bInFlight == SW_TRUE || ServicePeriodicJob::isPeriodDue( now, _next, _interval ) == false )
            return false;
        _bInFlight = SW_TRUE;
        _next      = now + _interval;
        if ( _cursor != UnixMilliseconds{} )
            return true;         // 잘린 조회를 잇는다 — 끝 시각도, 앞 쪽의 읽지 못한 표시도 그대로다
        _bIncomplete = SW_FALSE; // 실패로 끝난 조회의 표시가 새 조회의 구간을 묶지 않게 한다
        _start       = now;
        if ( _last == UnixMilliseconds{} )
            _last = now;
        return true;
    }

    UnixMilliseconds ReceiptPollSpan::getQueryStartTime() const
    {
        if ( _cursor != UnixMilliseconds{} )
            return _cursor;
        const UnixMilliseconds from = _last - _lookback;
        if ( _maxAge <= Duration::zero() )
            return from;
        const UnixMilliseconds oldest = _start - _maxAge;
        return from < oldest ? oldest : from; // 스토어가 받지 않는 시작점은 그 조회를 영원히 400 으로 만든다
    }

    Duration ReceiptPollSpan::getLost() const
    {
        if ( _cursor != UnixMilliseconds{} || _maxAge <= Duration::zero() )
            return Duration::zero();
        const Duration lost = ( _start - _maxAge ) - ( _last - _lookback ); // (시작 - 한계) - (기준 - 겹침)
        return lost > Duration::zero() ? lost : Duration::zero();
    }

    void ReceiptPollSpan::finishRead()
    {
        _last      = _start;
        _cursor    = UnixMilliseconds{};
        _bInFlight = SW_FALSE;
    }

    void ReceiptPollSpan::finishFailed()
    {
        _bInFlight = SW_FALSE;
    }

    void ReceiptPollSpan::finishIncomplete()
    {
        _cursor      = UnixMilliseconds{};
        _bInFlight   = SW_FALSE;
        _bIncomplete = SW_FALSE;
    }

    void ReceiptPollSpan::continueFrom( UnixMilliseconds cursor )
    {
        _cursor    = cursor;
        _next      = UnixMilliseconds{};
        _bInFlight = SW_FALSE;
    }

    /** @brief 요청 종류마다의 처리입니다. 보내지 못한 검증은 같은 영수증으로 다시 시도하게 하고, 지급 알림은 저장소의 레코드로 다시 보내고, 조회는 다음 주기에 맡깁니다. */
    struct StoreReceiptValidator::CallOps
    {
        struct Row
        {
            void ( *_fail )( StoreReceiptValidator& self, const ReceiptCall& call, string_view reason );
            void ( *_finish )( StoreReceiptValidator& self, const ReceiptCall& call, const HTTPClientResponse& response, UnixMilliseconds now );
        };

        static void failValidation( StoreReceiptValidator& self, const ReceiptCall& call, string_view reason ) { self.completeRetry( call, reason ); }

        static void failDelivery( StoreReceiptValidator& self, const ReceiptCall& call, string_view ) { self.completeDelivery( call, ReceiptDeliveryStatus::Retry ); }

        static void failRefundPage( StoreReceiptValidator& self, const ReceiptCall&, string_view ) { self._refundPollSpan.finishFailed(); }

        static void finishValidation( StoreReceiptValidator& self, const ReceiptCall& call, const HTTPClientResponse& response, UnixMilliseconds now )
        {
            self.finishValidation( call, response, now );
        }

        static void finishDelivery( StoreReceiptValidator& self, const ReceiptCall& call, const HTTPClientResponse& response, UnixMilliseconds ) { self.finishDelivery( call, response ); }

        static void finishRefundPage( StoreReceiptValidator& self, const ReceiptCall& call, const HTTPClientResponse& response, UnixMilliseconds now )
        {
            self.finishRefundPage( call, response, now );
        }

        static const Row& getRow( ReceiptCall::Type type )
        {
            static constexpr EnumArray<ReceiptCall::Type, Row> kArrRow = EnumArray<ReceiptCall::Type, Row>::makeKeyed( {
                {       ReceiptCall::Type::Validate, { &CallOps::failValidation, &CallOps::finishValidation }},
                {ReceiptCall::Type::ConfirmDelivery,     { &CallOps::failDelivery, &CallOps::finishDelivery }},
                {     ReceiptCall::Type::RefundPage, { &CallOps::failRefundPage, &CallOps::finishRefundPage }},
            } );
            return kArrRow[type];
        }
    };

    /** @brief 응답 분류 하나가 검증 · 지급 알림을 어떻게 끝내는지입니다. 분류를 더하면 여기 한 줄을 더합니다. */
    struct StoreReceiptValidator::ResponseResult
    {
        const utf8*           _pFailureFormat;      ///< 검증 실패 글의 형식(스토어 이름, 상태 코드). nullptr 이면 본문을 읽어 판단한다
        ReceiptStatus         _failureStatus;       ///< 본문을 읽지 않을 때의 검증 결과
        ReceiptDeliveryStatus _deliveryStatus;      ///< 지급 알림의 결과
        bool                  _bCredentialRejected; ///< 우리 자격이 거절됐다(`onCredentialRejected`)

        static const ResponseResult& get( ReceiptResponseType type )
        {
            static constexpr EnumArray<ReceiptResponseType, ResponseResult> kArrResponseResult = EnumArray<ReceiptResponseType, ResponseResult>::makeKeyed( {
                {       ReceiptResponseType::Unreachable,                          { "%# answered status %#", ReceiptStatus::Retry, ReceiptDeliveryStatus::Retry, false }},
                {ReceiptResponseType::CredentialRejected,         { "%# rejected our credentials (status %#)", ReceiptStatus::Retry, ReceiptDeliveryStatus::Retry, true }},
                // 모르는 영수증이면 스토어가 4xx 로 답한다
                {           ReceiptResponseType::Refused, { "%# does not know this purchase (status %#)", ReceiptStatus::Invalid, ReceiptDeliveryStatus::Refused, false }},
                {          ReceiptResponseType::Answered,                                      { nullptr, ReceiptStatus::Valid, ReceiptDeliveryStatus::Confirmed, false }},
            } );
            return kArrResponseResult[type];
        }
    };

    StoreReceiptValidator::StoreReceiptValidator( ReceiptBuyerRule buyerRule, ReceiptPollSpan refundPollSpan, HTTPClient* pHTTPClient )
        : _buyerRule{ std::move( buyerRule ) }
        , _refundPollSpan{ refundPollSpan }
        , _mapRequestToCall{}
        , _listWaiting{}
        , _completionBuffer{}
        , _refundBuffer{}
        , _deliveryResultBuffer{}
        , _uniqueSetNotifiedRefund{}
        , _pHTTPClient{ pHTTPClient }
        , _bStopped{ SW_FALSE }
        , _bCursorRestored{ SW_FALSE }
        , _bCursorMoved{ SW_FALSE }
    {
    }

    StoreReceiptValidator::~StoreReceiptValidator() = default;

    void StoreReceiptValidator::restoreRefundCursor( UnixMilliseconds lastRead )
    {
        _refundPollSpan.restore( lastRead );
        _bCursorRestored = SW_TRUE;
    }

    bool StoreReceiptValidator::takeRefundCursor( UnixMilliseconds& outLastRead )
    {
        if ( _bCursorMoved == SW_FALSE )
            return false;
        _bCursorMoved = SW_FALSE;
        outLastRead   = _refundPollSpan.getLastReadTime();
        return true;
    }

    bool StoreReceiptValidator::isNumericID( string_view text )
    {
        return CharUtil::isBoundedText( text, StoreReceiptValidatorInternal::kMaxNumericIDSize, &CharUtil::isDigit<utf8> );
    }

    ReceiptResponseType StoreReceiptValidator::classifyResponse( const HTTPClientResponse& response )
    {
        // 리다이렉트는 스토어 주소나 앞단 장비의 상태라 영수증을 버리지 않고 다시 묻는다. 스토어의 영수증 판단은 2xx 본문이나 4xx 로만 온다.
        if ( response.isTransientFailure() || response.getType() == HTTPResponseType::Unexpected )
            return ReceiptResponseType::Unreachable;
        if ( response.getType() == HTTPResponseType::Denied )
            return ReceiptResponseType::CredentialRejected;
        return response.isSuccess() ? ReceiptResponseType::Answered : ReceiptResponseType::Refused;
    }

    void StoreReceiptValidator::applyOrderInfo( const ReceiptQuery& query, const ReceiptOrderInfo& info, ReceiptValidationResult& inoutResult )
    {
        using Internal            = StoreReceiptValidatorInternal;
        inoutResult._status       = info._status;
        inoutResult._failureText  = info._failureText;
        inoutResult._storeBuyerID = info._storeBuyerID;
        inoutResult._purchaseTime = info._purchaseTime;
        inoutResult._bSandbox     = info._bSandbox;
        if ( info._listItem.empty() == false )
            inoutResult._listItem = info._listItem;
        for ( ReceiptLineItem& item : inoutResult._listItem )
        {
            if ( item._productID.empty() )
                item._productID = query._productID; // 상품을 정해 물었으면 답은 상품을 되풀이하지 않을 수 있다
        }
        if ( inoutResult._transactionID.empty() )
            inoutResult._transactionID = info._transactionID;
        const bool bDecided = info._status == ReceiptStatus::Valid || info._status == ReceiptStatus::Refunded;
        if ( bDecided == false )
            return; // 거절이거나 아직 정해지지 않았다 — 지급으로 이어지지 않으니 대조할 것이 없다
        if ( info._transactionID.empty() )
        {
            Internal::reject( inoutResult, "the store answer has no transaction id" ); // 분개 키를 만들 수 없다
            return;
        }
        const bool bOtherTransaction = query._transactionID.empty() == false && info._transactionID != query._transactionID;
        const bool bOtherKey         = query._queryKey.empty() == false && info._answeredKey.empty() == false && info._answeredKey != query._queryKey;
        if ( bOtherTransaction || bOtherKey )
        {
            Internal::reject( inoutResult, "the store answered for another order" ); // 묻지 않은 주문의 답으로 지급하지 않는다
            return;
        }
        for ( const ReceiptLineItem& item : inoutResult._listItem )
        {
            if ( query._productID.empty() == false && item._productID != query._productID )
            {
                Internal::reject( inoutResult, "the store answered for another product" );
                return;
            }
        }
        if ( info._status != ReceiptStatus::Valid )
            return; // 환불은 지급할 것을 고르지 않는다
        if ( info._listItem.empty() )
        {
            Internal::reject( inoutResult, "the store order has no product" ); // 상품이 없는 주문은 지급할 것이 없다
            return;
        }
        for ( const ReceiptLineItem& item : inoutResult._listItem )
        {
            if ( item.isValid() )
                continue;
            Internal::reject( inoutResult, item._productID.empty() ? "the store order has an item without a product" : "the store order has an item without a quantity" ); // 한 줄이라도 모르면 주문 전체를 지급하지 않는다 — 나머지만 지급하면 그 줄을 영영 잃는다
            return;
        }
    }

    void StoreReceiptValidator::addRefund( ReceiptRefundNotification notification )
    {
        if ( notification.isValid() == false )
            return;
        string key = StoreReceiptValidatorInternal::makeNotifiedKey( notification );
        if ( _uniqueSetNotifiedRefund.count( key ) != 0 )
            return;
        if ( _uniqueSetNotifiedRefund.size() >= StoreReceiptValidatorInternal::kMaxNotifiedRefundCount )
            _uniqueSetNotifiedRefund.clear(); // 상한. 겹친 알림은 영수증 레코드가 한 번만 거둔다
        _uniqueSetNotifiedRefund.insert( std::move( key ) );
        _refundBuffer.push( std::move( notification ) );
    }

    void StoreReceiptValidator::removeRefund( const ReceiptRefundNotification& notification )
    {
        _uniqueSetNotifiedRefund.erase( StoreReceiptValidatorInternal::makeNotifiedKey( notification ) );
    }

    ReceiptValidationResult StoreReceiptValidator::makeResult( const ReceiptCall& call ) const
    {
        ReceiptValidationResult result;
        result._storeName     = call._request._storeName;
        result._ticket        = call._request._ticket;
        result._accountID     = call._request._accountID;
        result._transactionID = call._query._transactionID;
        result._buyerRule     = _buyerRule;
        if ( call._query._productID.empty() == false )
            result._listItem.push_back( ReceiptLineItem{ call._query._productID, 0 } ); // 수는 답이 정한다
        return result;
    }

    void StoreReceiptValidator::completeRetry( const ReceiptCall& call, string_view failureText )
    {
        ReceiptValidationResult result = makeResult( call );
        result._status                 = ReceiptStatus::Retry;
        result._failureText            = string( failureText );
        _completionBuffer.push( std::move( result ) );
    }

    void StoreReceiptValidator::submitValidation( const ReceiptValidationRequest& request, UnixMilliseconds now )
    {
        ReceiptCall call;
        call._type                = ReceiptCall::Type::Validate;
        call._request             = request;
        const expected<void> read = readPayload( request._payload, call._query );
        if ( read.has_value() == false )
        {
            // 요청에 실을 수 없는 영수증은 스토어에 묻지 않고 거절한다(다른 인자를 끼워 넣는 길을 막는다).
            ReceiptValidationResult result = makeResult( call );
            result._transactionID.clear();
            result._listItem.clear();
            result._status      = ReceiptStatus::Invalid;
            result._failureText = string( read.error().message() );
            _completionBuffer.push( std::move( result ) );
            return;
        }
        dispatch( std::move( call ), now );
    }

    void StoreReceiptValidator::dispatch( ReceiptCall call, UnixMilliseconds now )
    {
        switch ( prepareAuth( now ) )
        {
            case AuthState::Ready:
            {
                send( std::move( call ), now );
                break;
            }
            case AuthState::Waiting:
            {
                _listWaiting.push_back( std::move( call ) );
                break;
            }
            case AuthState::Failed:
            {
                _listWaiting.push_back( std::move( call ) );
                flushWaiting( false, now );
                break;
            }
        }
    }

    void StoreReceiptValidator::send( ReceiptCall call, UnixMilliseconds now )
    {
        const expected<HTTPClientRequest> request = makeHTTPRequest( call, now );
        if ( request.has_value() == false )
        {
            // 설정한 기반 주소와 요청 주소가 어긋나거나(비밀을 실은 요청이라 다른 출처로 보내지 않는다) 자격을 서명하지 못했다. 영수증 탓이 아니므로 다시 시도로 끝낸다.
            SW_LOG_ERROR_ID( "StoreReceiptValidator.RequestLeavesBaseURL", "The %# request was not sent: %#", getStoreName(), request.error() );
            failCall( call, request.error().message() );
            return;
        }
        const uint64 id       = _pHTTPClient->submitRequest( *request );
        _mapRequestToCall[id] = std::move( call );
    }

    void StoreReceiptValidator::failCall( const ReceiptCall& call, string_view reason )
    {
        CallOps::getRow( call._type )._fail( *this, call, reason );
    }

    void StoreReceiptValidator::flushWaiting( bool bGranted, UnixMilliseconds now )
    {
        vector<ReceiptCall> listWaiting;
        listWaiting.swap( _listWaiting );
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "%# credentials are not available", getStoreName() );
        for ( ReceiptCall& call : listWaiting )
        {
            if ( bGranted )
                send( std::move( call ), now );
            else
                failCall( call, textBuilder.view() );
        }
    }

    void StoreReceiptValidator::finishValidation( const ReceiptCall& call, const HTTPClientResponse& response, UnixMilliseconds now )
    {
        if ( response.getType() == HTTPResponseType::TransportFailed )
        {
            completeRetry( call, response.getFailureText() );
            return;
        }
        const ResponseResult& responseResult = ResponseResult::get( classifyResponse( response ) );
        if ( responseResult._pFailureFormat != nullptr )
        {
            StringBuilder<constant::buffer::kMax256> failureText;
            failureText.appendFormat( responseResult._pFailureFormat, getStoreName(), response.getStatusCode() );
            ReceiptValidationResult failed = makeResult( call );
            failed._status                 = responseResult._failureStatus;
            failed._failureText            = failureText.toString();
            _completionBuffer.push( std::move( failed ) );
            return;
        }
        JSONDocument document{ TextCase::Exact };
        if ( document.tryParse( response.getBodyText() ) == false )
        {
            // 2xx 인데 읽을 수 없다 — 영수증이 없다는 답이 아니다(프록시 · 잘린 몸). Invalid 면 결제한 사람의 영수증을 버린다.
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "%# answered a body that is not JSON", getStoreName() );
            completeRetry( call, textBuilder.view() );
            return;
        }
        ReceiptOrderInfo info;
        parseOrder( document.getRoot(), call, now, info );
        ReceiptValidationResult result = makeResult( call );
        applyOrderInfo( call._query, info, result );
        if ( result._status == ReceiptStatus::Valid && info._bNeedsDeliveryConfirm == SW_TRUE )
        {
            // 여기서 알리지 않는다 — 구매자 대조 · 지급이 남았다. 지급이 진 영수증을 알리면 스토어가 환불하지 않아 돈만 받은 구매가 남는다.
            result._deliveryKey      = call._request._payload;
            result._deliveryDeadline = info._deliveryDeadline;
        }
        _completionBuffer.push( std::move( result ) );
    }

    void StoreReceiptValidator::confirmDelivery( const ReceiptDeliveryTask& task, UnixMilliseconds now )
    {
        ReceiptCall call;
        call._type                = ReceiptCall::Type::ConfirmDelivery;
        call._recordKey           = task._recordKey;
        call._request._storeName  = task._storeName;
        call._request._payload    = task._deliveryKey;
        const expected<void> read = readPayload( task._deliveryKey, call._query );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "StoreReceiptValidator.DeliveryKeyUnreadable", "A %# delivery record has an unreadable key (%#) - it is dropped, the store refunds that purchase when its deadline passes", getStoreName(),
                             read.error().message() );
            completeDelivery( call, ReceiptDeliveryStatus::Refused );
            return;
        }
        if ( _bStopped == SW_TRUE )
        {
            completeDelivery( call, ReceiptDeliveryStatus::Retry );
            return;
        }
        dispatch( std::move( call ), now );
    }

    void StoreReceiptValidator::finishDelivery( const ReceiptCall& call, const HTTPClientResponse& response )
    {
        const ReceiptDeliveryStatus status = ResponseResult::get( classifyResponse( response ) )._deliveryStatus;
        // 이미 확인했거나 소비했거나 없어진 구매다. 다시 보내도 같고, 정말 확인되지 않았으면 스토어가 환불하고 환불 조회가 회수한다.
        if ( status == ReceiptDeliveryStatus::Refused )
            SW_LOG_WARNING_ID( "StoreReceiptValidator.DeliveryRefused", "%# refused a delivery confirmation (status %#) - it is not sent again", getStoreName(), response.getStatusCode() );
        completeDelivery( call, status );
    }

    void StoreReceiptValidator::completeDelivery( const ReceiptCall& call, ReceiptDeliveryStatus status )
    {
        _deliveryResultBuffer.push( ReceiptDeliveryResult{ getStoreName(), call._recordKey, status } );
    }

    void StoreReceiptValidator::pollDeliveryResults( vector<ReceiptDeliveryResult>& outListServiceResult )
    {
        _deliveryResultBuffer.takeAll( outListServiceResult );
    }

    void StoreReceiptValidator::finishRefundPage( const ReceiptCall& call, const HTTPClientResponse& response, UnixMilliseconds now )
    {
        JSONDocument document{ TextCase::Exact };
        if ( response.isSuccess() == false || document.tryParse( response.getBodyText() ) == false )
        {
            SW_LOG_WARNING_ID( "StoreReceiptValidator.RefundQueryFailed", "The %# refund query failed (status %#) - the next poll reads from the last successful one", getStoreName(), response.getStatusCode() );
            _refundPollSpan.finishFailed(); // 시작점을 그대로 둔다 — 다음 조회가 이번 구간까지 다시 읽는다
            return;
        }
        ReceiptRefundPage page;
        parseRefundPage( document.getRoot(), now, page );
        if ( page._bIncomplete == SW_TRUE )
            _refundPollSpan.markIncomplete();
        if ( page._nextPageToken.empty() == false )
        {
            const bool bLooping = page._nextPageToken == call._pageToken || call._page + 1 >= kMaxRefundPages;
            if ( bLooping )
            {
                SW_LOG_WARNING_ID( "StoreReceiptValidator.RefundQueryTooManyPages", "The %# refund query did not end after %# pages - the next poll reads the same range again", getStoreName(), call._page + 1 );
                _refundPollSpan.finishFailed();
                return;
            }
            ReceiptCall next = call;
            next._page       = call._page + 1;
            next._pageToken  = page._nextPageToken;
            dispatch( std::move( next ), now );
            return;
        }
        if ( page._bTruncated == SW_TRUE )
        {
            if ( page._cursor > _refundPollSpan.getQueryStartTime() )
            {
                _refundPollSpan.continueFrom( page._cursor ); // 다음 틱에 이어 읽는다. 읽지 못한 것이 있었으면 끝난 뒤에 구간을 묶는다
                return;
            }
            // 이을 시각이 없다 — 구간을 옮기면 잘린 뒤쪽의 환불을 영영 놓친다. 앞쪽은 이미 알렸다.
            SW_LOG_WARNING_ID( "StoreReceiptValidator.RefundQueryTruncated", "The %# refund query hit its limit without a way to continue - the next poll reads the same range again", getStoreName() );
            _refundPollSpan.finishFailed();
            return;
        }
        if ( _refundPollSpan.isIncomplete() )
        {
            _refundPollSpan.finishIncomplete(); // 끝까지 갔지만 읽지 못한 항목이 있다 — 그 항목을 지나치지 않게 처음부터 다시 읽는다
            return;
        }
        _refundPollSpan.finishRead();
        _bCursorMoved = SW_TRUE;
    }

    void StoreReceiptValidator::update( UnixMilliseconds now )
    {
        // 서버 루프의 시각(유닉스 밀리초) 하나로 HTTP 시한 · 자격 · 조회 주기 · 조회 구간을 모두 잰다.
        _pHTTPClient->update();
        const bool bPolling = _bStopped == SW_FALSE && _bCursorRestored == SW_TRUE;
        if ( bPolling && _refundPollSpan.tryBegin( now ) )
        {
            const Duration lost = _refundPollSpan.getLost();
            if ( lost > Duration::zero() )
                SW_LOG_WARNING_ID( "StoreReceiptValidator.RefundGapBeyondStoreLimit", "The %# refund query cannot reach far enough back: %# minutes older than the store keeps were never read (polling stopped or failed for too long) - refunds in that span are missed, check them by hand", getStoreName(), lost.toMilliseconds() / ( constant::time::kSecondsPerMinute * constant::time::kMillisecondsPerSecond ) );
            ReceiptCall call;
            call._type = ReceiptCall::Type::RefundPage;
            dispatch( std::move( call ), now );
        }
        vector<HTTPClientResponse> listResponse;
        (void)_pHTTPClient->pollResponses( listResponse );
        for ( const HTTPClientResponse& response : listResponse )
        {
            if ( consumeAuthResponse( response, now ) )
                continue;
            const auto callIt = _mapRequestToCall.find( response._requestID );
            if ( callIt == _mapRequestToCall.end() )
                continue;
            const ReceiptCall call = std::move( callIt->second );
            _mapRequestToCall.erase( callIt );
            if ( ResponseResult::get( classifyResponse( response ) )._bCredentialRejected )
                onCredentialRejected( response ); // 요청 종류와 상관없이 자격을 버린다
            CallOps::getRow( call._type )._finish( *this, call, response, now );
        }
    }

    void StoreReceiptValidator::pollCompletions( vector<ReceiptValidationResult>& outListResult )
    {
        _completionBuffer.takeAll( outListResult );
    }

    void StoreReceiptValidator::pollRefunds( vector<ReceiptRefundNotification>& outListNotification )
    {
        _refundBuffer.takeAll( outListNotification );
    }

    void StoreReceiptValidator::shutdown()
    {
        // 날아가던 검증은 같은 영수증으로 다시 시도하게 Retry 로 끝낸다. 지급 알림(저장소에 남아 있다) · 조회는 다음 기동의 일이다.
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "%# validation was interrupted by shutdown", getStoreName() );
        for ( const auto& [requestID, call] : _mapRequestToCall )
        {
            if ( call._type == ReceiptCall::Type::Validate )
                completeRetry( call, textBuilder.view() );
        }
        for ( const ReceiptCall& call : _listWaiting )
        {
            if ( call._type == ReceiptCall::Type::Validate )
                completeRetry( call, textBuilder.view() );
        }
        _mapRequestToCall.clear();
        _listWaiting.clear();
        _bStopped = SW_TRUE;
    }
} // namespace sw
