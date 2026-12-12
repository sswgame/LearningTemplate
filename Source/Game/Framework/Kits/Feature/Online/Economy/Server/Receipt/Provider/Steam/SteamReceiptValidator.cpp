#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Steam/SteamReceiptValidator.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 스팀 답(QueryTxn · GetReport)은 바깥 문서라 `JSONFields::readExternal` 로 읽는다. 쓰지 않는 키(`amount` · `vat` · `currency`)는 넘긴다.
// 스팀은 주문 번호 · 구매자 · 품목 번호 · 수를 숫자로도 글로도 보낸다. 그 칸만 `LooseNumber` 로 두 꼴을 받고, 나머지는 JSON 형식이 맞아야 읽힌다(`ReflectionContainersTest.JSONExternalReadsStructElements`).
namespace sw
{
    /** @brief 답의 `response.error` 입니다. */
    REFLECT()
    struct SteamAnswerError
    {
        REFLECT_BODY();
        PROPERTY( Name = "errordesc" )
        string _description{};
    };

    /** @brief 답의 `response` 머리입니다. `params` 는 결과가 `OK` 일 때만 오므로 따로 읽는다(실패 답에는 없다). */
    REFLECT()
    struct SteamAnswerHead
    {
        REFLECT_BODY();
        PROPERTY( Required, Name = "result" )
        string _result{};
        PROPERTY( Name = "error" )
        SteamAnswerError _error{};
    };

    /** @brief 답의 뿌리입니다. */
    REFLECT()
    struct SteamAnswer
    {
        REFLECT_BODY();
        PROPERTY( Required, Name = "response" )
        SteamAnswerHead _response{};
    };

    /** @brief 주문의 품목 줄입니다(QueryTxn · GetReport 가 같은 꼴). */
    REFLECT()
    struct SteamOrderItem
    {
        REFLECT_BODY();
        PROPERTY( Required, LooseNumber, Name = "itemid" )
        string _itemID{};
        PROPERTY( Required, LooseNumber, Name = "qty" )
        int64 _quantity{ 0 };
        PROPERTY( Name = "itemstatus" )
        string _itemStatus{};
    };

    /** @brief QueryTxn 의 `params` 입니다. 구매자 · 시각은 없어도 판정할 수 있다. */
    REFLECT()
    struct SteamOrderParams
    {
        REFLECT_BODY();
        PROPERTY( Required, LooseNumber, Name = "orderid" )
        string _orderID{};
        PROPERTY( Required, Name = "status" )
        string _status{};
        PROPERTY( LooseNumber, Name = "steamid" )
        string _steamID{};
        PROPERTY( Name = "time" )
        string _time{};
        PROPERTY( Required, Name = "items" )
        vector<SteamOrderItem> _listItem{};
    };

    /** @brief GetReport 의 주문 한 줄입니다. 품목은 부분 환불일 때만 쓴다. */
    REFLECT()
    struct SteamReportOrder
    {
        REFLECT_BODY();
        PROPERTY( Required, LooseNumber, Name = "orderid" )
        string _orderID{};
        PROPERTY( Required, Name = "status" )
        string _status{};
        PROPERTY( Name = "time" )
        string _time{};
        PROPERTY( Name = "items" )
        vector<SteamOrderItem> _listItem{};
    };
} // namespace sw

namespace sw
{
    namespace
    {
        struct SteamReceiptValidatorInternal
        {
            static constexpr size_t      kMaxOrderIDSize = 20;
            static constexpr const utf8* kMalformedText  = "steam answered a body with missing or malformed fields";

            /** @brief 답의 머리를 읽습니다. 뿌리 · `response` 가 객체가 아니거나 `result` 가 없으면 nullopt 입니다(오류 글은 `JSONFields` 가 남겼다). */
            static optional<SteamAnswerHead> readHead( const JSONValue& root )
            {
                vector<string>                  listIgnoredKey;
                PropertyReadResult<SteamAnswer> answer = JSONFields::readExternal<SteamAnswer>( root, "steam answer", listIgnoredKey );
                if ( answer._bValid == false )
                    return nullopt;
                return std::move( answer._value._response );
            }

            /** @brief 비어 있지 않고 모두 십진 숫자면 true 입니다. 부호 · 공백을 받아 주는 `StringUtil::parseInt64` 앞에서 거른다. */
            static bool isAllDigits( string_view text )
            {
                if ( text.empty() )
                    return false;
                for ( const utf8 character : text )
                {
                    if ( character < '0' || character > '9' )
                        return false;
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SteamReceiptValidator::SteamReceiptValidator( SteamReceiptSettings settings, HTTPClient* pHTTPClient )
        : StoreReceiptValidator{
              settings._buyerRule, ReceiptPollWindow{ settings._reportPollInterval, settings._reportLookback, Duration::zero() },
              pHTTPClient
    },
        _settings{ std::move( settings ) }
    {
    }

    SteamReceiptValidator::~SteamReceiptValidator() = default; // 키는 _settings 의 SecretText 가 지운다

    bool SteamReceiptValidator::isOrderID( string_view text )
    {
        return text.size() <= SteamReceiptValidatorInternal::kMaxOrderIDSize && SteamReceiptValidatorInternal::isAllDigits( text );
    }

    ReceiptStatus SteamReceiptValidator::mapOrderStatus( string_view status )
    {
        if ( status == "Succeeded" || isPartialRefundStatus( status ) )
            return ReceiptStatus::Valid; // 부분 환불 주문은 다 지급하고, 돌려준 품목은 환불 보고가 거둔다(지급 전에 왔으면 영수증 레코드가 그 수를 빼고 지급한다)
        if ( isRefundStatus( status ) )
            return ReceiptStatus::Refunded;
        if ( status == "Init" || status == "Approved" )
            return ReceiptStatus::Retry; // 구매자가 아직 승인하지 않았거나 게임 서버가 마무리하지 않았다
        return ReceiptStatus::Invalid;
    }

    bool SteamReceiptValidator::isRefundStatus( string_view status )
    {
        return status == "Refunded" || status == "Chargedback" || status == "RefundedSuspected" || status == "RefundedFraudulent";
    }

    bool SteamReceiptValidator::isPartialRefundStatus( string_view status )
    {
        return status == "PartialRefund" || status == "PartialRefundSuspected";
    }

    bool SteamReceiptValidator::isRefundedItemStatus( string_view itemStatus )
    {
        return itemStatus == "Refunded" || itemStatus == "Chargedback";
    }

    bool SteamReceiptValidator::parseTime( string_view text, UnixMilliseconds& outTime )
    {
        using Internal = SteamReceiptValidatorInternal;
        if ( text.size() > 0 && text.back() == 'Z' )
            text.remove_suffix( 1 );
        const bool bShapeOk = text.size() == 19 && text[4] == '-' && text[7] == '-' && text[10] == 'T' && text[13] == ':' && text[16] == ':';
        if ( bShapeOk == false )
            return false;
        int64        arrField[6]{};
        const size_t arrStart[6]{ 0, 5, 8, 11, 14, 17 };
        const size_t arrSize[6]{ 4, 2, 2, 2, 2, 2 };
        for ( int32 index = 0; index < 6; ++index )
        {
            const string_view field = text.substr( arrStart[index], arrSize[index] );
            if ( Internal::isAllDigits( field ) == false || StringUtil::parseInt64( field, arrField[index] ) == false )
                return false;
        }
        const bool bRangeOk = 1 <= arrField[1] && arrField[1] <= 12 && 1 <= arrField[2] && arrField[2] <= 31 && arrField[3] <= 23 && arrField[4] <= 59 && arrField[5] <= 60;
        if ( bRangeOk == false )
            return false;
        const CalendarDate date{ arrField[0], static_cast<int32>( arrField[1] ), static_cast<int32>( arrField[2] ) };
        if ( date.isValid() == false )
            return false; // 그 달에 없는 날(02-31)이 다음 달로 넘어가 다른 시각이 되지 않게 한다
        outTime = UnixMilliseconds{ ( date.toUnixDays() * constant::time::kSecondsPerDay + arrField[3] * constant::time::kSecondsPerHour + arrField[4] * constant::time::kSecondsPerMinute + arrField[5] ) * constant::time::kMillisecondsPerSecond };
        return true;
    }

    string SteamReceiptValidator::formatTime( UnixMilliseconds time )
    {
        const int64                             totalSec = time.toSeconds();
        const int64                             days     = CalendarDate::floorDivide( totalSec, constant::time::kSecondsPerDay );
        const int64                             secOfDay = totalSec - days * constant::time::kSecondsPerDay;
        const CalendarDate                      date     = CalendarDate::fromUnixDays( days );
        StringBuilder<constant::buffer::kMax64> text;
        text.appendFormat( "%04d-%02d-%02dT%02d:%02d:%02d", date._year, date._month, date._day, secOfDay / constant::time::kSecondsPerHour, secOfDay % constant::time::kSecondsPerHour / constant::time::kSecondsPerMinute,
                           secOfDay % constant::time::kSecondsPerMinute );
        return string( text.view() );
    }

    string SteamReceiptValidator::makeQueryURL( string_view orderID ) const
    {
        const utf8*                              pInterface = _settings._bSandbox == SW_TRUE ? "ISteamMicroTxnSandbox" : "ISteamMicroTxn";
        StringBuilder<constant::buffer::kMax512> url;
        url.appendFormat( "%#/%#/QueryTxn/v3/?key=%#&appid=%#&orderid=%#", _settings._baseURL.str(), pInterface, _settings._key.reveal(), _settings._appID, orderID );
        return string( url.view() );
    }

    string SteamReceiptValidator::makeReportURL( UnixMilliseconds since ) const
    {
        const utf8*                              pInterface = _settings._bSandbox == SW_TRUE ? "ISteamMicroTxnSandbox" : "ISteamMicroTxn";
        StringBuilder<constant::buffer::kMax512> url;
        url.appendFormat( "%#/%#/GetReport/v4/?key=%#&appid=%#&type=STANDARD&time=%#&maxresults=%#", _settings._baseURL.str(), pInterface, _settings._key.reveal(), _settings._appID,
                          formatTime( since ), kReportMaxResults );
        return string( url.view() );
    }

    expected<void> SteamReceiptValidator::readPayload( string_view payload, ReceiptQuery& outQuery ) const
    {
        if ( isOrderID( payload ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "steam receipt must be the numeric order id" } );
        outQuery._transactionID = string( payload );
        return {};
    }

    expected<HTTPClientRequest> SteamReceiptValidator::makeHTTPRequest( const ReceiptCall& call, UnixMilliseconds /*now*/ )
    {
        string              url        = call._kind == ReceiptCall::Kind::RefundPage ? makeReportURL( getRefundWindow().getFrom() ) : makeQueryURL( call._query._transactionID );
        expected<SecureURL> sameOrigin = _settings._baseURL.parseSameOrigin( url );
        StringUtil::wipeSecret( url ); // 출판사 키를 실은 글이다
        if ( sameOrigin.has_value() == false )
            return unexpected( sameOrigin.error() );
        HTTPClientRequest request;
        request._url     = std::move( *sameOrigin );
        request._timeout = _settings._requestTimeout;
        request._listHeader.push_back( HTTPHeader{ "Accept", "application/json" } );
        return request;
    }

    void SteamReceiptValidator::parseOrder( const JSONValue& root, const ReceiptCall& /*call*/, UnixMilliseconds /*now*/, ReceiptOrderInfo& outInfo )
    {
        using Internal                       = SteamReceiptValidatorInternal;
        const optional<SteamAnswerHead> head = Internal::readHead( root );
        outInfo._status                      = ReceiptStatus::Invalid;
        if ( head.has_value() == false )
        {
            outInfo._failureText = Internal::kMalformedText;
            return;
        }
        if ( head->_result != "OK" )
        {
            StringBuilder<constant::buffer::kMax256> failureText;
            failureText.appendFormat( "steam answered %#", head->_error._description );
            outInfo._failureText = string( failureText.view() );
            return;
        }
        vector<string>                             listIgnoredKey;
        const PropertyReadResult<SteamOrderParams> params = JSONFields::readExternal<SteamOrderParams>( root.get( "response" ).get( "params" ), "steam order", listIgnoredKey );
        if ( params._bValid == false )
        {
            outInfo._failureText = Internal::kMalformedText;
            return;
        }
        const SteamOrderParams& order = params._value;
        outInfo._status               = mapOrderStatus( order._status );
        StringBuilder<constant::buffer::kMax128> failureText;
        if ( outInfo._status != ReceiptStatus::Valid )
            failureText.appendFormat( "steam order status %#", order._status );
        outInfo._failureText   = string( failureText.view() );
        outInfo._transactionID = order._orderID;
        outInfo._storeBuyerID  = order._steamID;
        outInfo._bSandbox      = _settings._bSandbox;
        for ( const SteamOrderItem& item : order._listItem )
        {
            outInfo._listItem.push_back( ReceiptLineItem{ item._itemID, item._quantity } );
        }
        UnixMilliseconds purchaseTime{};
        if ( parseTime( order._time, purchaseTime ) ) // 틀린 시각은 판정에 쓰지 않는다 — 시각만 빈다
            outInfo._purchaseTime = purchaseTime;
    }

    void SteamReceiptValidator::parseRefundPage( const JSONValue& root, UnixMilliseconds now, ReceiptRefundPage& outPage )
    {
        using Internal                       = SteamReceiptValidatorInternal;
        const optional<SteamAnswerHead> head = Internal::readHead( root );
        // 결과가 OK 가 아닌 200 도 실패다 — 성공으로 치면 읽지 못한 구간을 지나쳐 그 환불을 영영 놓친다.
        if ( head.has_value() == false || head->_result != "OK" )
        {
            outPage._bIncomplete = SW_TRUE;
            SW_LOG_WARNING_ID( "SteamReceiptValidator.SteamRefundReportNotOk", "Steam refund report answered '%#' - the next poll reads from the last successful one",
                               head.has_value() ? head->_error._description : string( Internal::kMalformedText ) );
            return;
        }
        // 줄은 하나씩 읽는다. 깨진 줄 하나 때문에 쪽 전체를 버리면 그 쪽의 다른 환불이 다음 조회까지 밀린다.
        const JSONValue orders = root.get( "response" ).get( "params" ).get( "orders" );
        if ( orders.isArray() == false )
        {
            outPage._bIncomplete = SW_TRUE;
            SW_LOG_WARNING_ID( "SteamReceiptValidator.SteamRefundReportNoOrders", "Steam refund report has no orders array - the next poll reads from the last successful one" );
            return;
        }
        for ( size_t index = 0; index < orders.size(); ++index )
        {
            StringBuilder<constant::buffer::kMax64> rowName;
            rowName.appendFormat( "steam refund report[%#]", index );
            vector<string>                             listIgnoredKey;
            const PropertyReadResult<SteamReportOrder> row = JSONFields::readExternal<SteamReportOrder>( orders.at( index ), rowName.view(), listIgnoredKey );
            if ( row._bValid == false )
            {
                outPage._bIncomplete = SW_TRUE; // 읽지 못한 줄이 환불일 수 있다 — 구간을 옮기지 않는다
                continue;
            }
            const SteamReportOrder& order = row._value;
            UnixMilliseconds        orderTime{};
            const bool              bHasTime = parseTime( order._time, orderTime );
            if ( bHasTime && orderTime > outPage._cursor )
                outPage._cursor = orderTime; // 잘리면 다음 조회는 여기서 잇는다(스팀 보고서는 쪽 토큰이 없다)
            const bool             bWhole        = isRefundStatus( order._status );
            const bool             bPartial      = isPartialRefundStatus( order._status );
            const UnixMilliseconds refunded      = bHasTime ? orderTime : now;
            const bool             bRefundStatus = bWhole || bPartial;
            if ( bRefundStatus == false || isOrderID( order._orderID ) == false ) // 지급 때의 거래 id 는 늘 주문 번호다 — 다른 모양은 깨진 줄이다
                continue;
            if ( bWhole )
            {
                addRefund( ReceiptRefundNotification::makeWholeOrder( getStoreName(), order._orderID, refunded ) );
                continue;
            }
            // 부분 환불: 스팀은 환불 수량 칸이 없고 품목마다 상태가 있다. 돌려준 품목 줄을 그 품목 id 로 알린다(보고서는 지금 상태를 다시 보내므로 id 가 같으면 한 번만 거둔다).
            for ( const SteamOrderItem& item : order._listItem )
            {
                if ( isRefundedItemStatus( item._itemStatus ) )
                    addRefund( ReceiptRefundNotification::makeUnits( getStoreName(), order._orderID, item._itemID, item._itemID, item._quantity, refunded ) );
            }
        }
        outPage._bTruncated = orders.size() >= static_cast<size_t>( kReportMaxResults ) ? SW_TRUE : SW_FALSE;
    }

    void SteamReceiptValidator::onCredentialRejected( const HTTPClientResponse& response )
    {
        SW_LOG_ERROR_ID( "SteamReceiptValidator.SteamRejectedPublisherKey", "Steam rejected the publisher key (status %#) - check the key environment variable", response.getStatusCode() );
    }
} // namespace sw

#include "SteamReceiptValidator.cpp.gen.inl"
