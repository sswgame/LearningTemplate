/**
 * @file PushPayloadUtil.h
 * @brief 푸시 제공자들이 알림(`PushNotificationMessage`)을 JSON 본문으로 쓰고 HTTP 응답을 배달 결과로 읽을 때 같이 쓰는 도우미입니다(FCM · APNs).
 * @details 제품마다 본문 모양은 다르지만(`message.data` · 최상위 사용자 키) 빈 값 건너뛰기 · 글 배열 쓰기, 앱이 읽는 사용자 키(`deep_link` · `title_key` · `body_key` · `arg<N>`),
 *          iOS 알림 사전의 보이는 알림 멤버(`alert` · `badge`)는 같다. 응답 대응도 토큰이 죽었다는 신호와 재시도 기본 대기만 다르다. 제공자마다 따로 두면 규칙이 어긋나므로 한 자리에 둔다.
 *          제품 이름은 이 파일에 쓰지 않는다. 헤더만 있어 내보내는 기호가 없다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsTypes.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/IPushNotificationProvider.h"

namespace sw
{
    /** @struct PushPayloadUtil @brief 알림 본문 쓰기와 응답 대응의 공통 조각입니다. 상태가 없습니다. */
    struct PushPayloadUtil
    {
        /** @brief 글이 비지 않았을 때만 멤버 하나를 씁니다. */
        static void writeOptionalText( JSONWriter& writer, string_view key, string_view text )
        {
            if ( text.empty() )
                return;
            writer.key( key );
            writer.valueString( text );
        }

        /** @brief 앞쪽 인자 @p count 개를 글 배열 멤버로 씁니다. 없으면 멤버를 쓰지 않습니다. */
        static void writeArguments( JSONWriter& writer, string_view key, const PushNotificationMessage& message, int32 count )
        {
            if ( count == 0 )
                return;
            writer.key( key );
            writer.beginArray();
            for ( int32 index = 0; index < count; ++index )
            {
                writer.valueString( message._arrArgument[index] );
            }
            writer.endArray();
        }

        /** @brief 앱이 읽는 사용자 키(`deep_link` · `title_key` · `body_key` · `arg0..`)를 지금 열린 객체에 씁니다. 빈 값은 쓰지 않습니다. */
        static void writeAppData( JSONWriter& writer, const PushNotificationMessage& message, int32 argumentCount )
        {
            writeOptionalText( writer, "deep_link", message._deepLink );
            writeOptionalText( writer, "title_key", message._titleKey );
            writeOptionalText( writer, "body_key", message._bodyKey );
            for ( int32 index = 0; index < argumentCount; ++index )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "arg%#", index );
                writer.key( textBuilder.view() );
                writer.valueString( message._arrArgument[index] );
            }
        }

        /** @brief iOS 알림 사전(`aps`)의 보이는 알림 멤버(`alert` 의 현지화 키 · 인자, 0 이상이면 `badge`)를 지금 열린 객체에 씁니다. iOS 로 바로 보내는 제공자와 중계하는 제공자가 같은 모양을 씁니다. */
        static void writeAlert( JSONWriter& writer, const PushNotificationMessage& message, int32 argumentCount )
        {
            writer.key( "alert" );
            writer.beginObject();
            writeOptionalText( writer, "title-loc-key", message._titleKey );
            writeOptionalText( writer, "loc-key", message._bodyKey );
            writeArguments( writer, "loc-args", message, argumentCount );
            writer.endObject();
            if ( message._badgeCount >= 0 )
            {
                writer.key( "badge" );
                writer.valueInt( message._badgeCount );
            }
        }

        /**
         * @brief 응답을 배달 결과로 바꿉니다. 2xx Delivered, @p bTokenGone 이면 InvalidToken, 429 RateLimited, 5xx · 전송 실패 Transient, 그 밖은 Rejected 입니다.
         * @details 토큰이 죽었다는 신호(상태 코드 · 오류 몸)는 제품마다 달라 부르는 쪽이 정한다.
         */
        static PushDeliveryStatus mapDeliveryStatus( const HTTPClientResponse& response, bool bTokenGone )
        {
            const HTTPResponseType type = response.getType();
            if ( type == HTTPResponseType::Success )
                return PushDeliveryStatus::Delivered;
            if ( bTokenGone )
                return PushDeliveryStatus::InvalidToken;
            if ( type == HTTPResponseType::RateLimited )
                return PushDeliveryStatus::RateLimited;
            return response.isTransientFailure() ? PushDeliveryStatus::Transient : PushDeliveryStatus::Rejected;
        }

        /** @brief 다시 보내기 전에 기다릴 시간입니다. `Retry-After` 를 따르고, 없는데 응답이 @p fallbackType 면 @p fallbackWait, 그 밖에는 0(발송기의 백오프)입니다. */
        static Duration computeRetryAfter( const HTTPClientResponse& response, UnixMilliseconds now, HTTPResponseType fallbackType, Duration fallbackWait )
        {
            const Duration retryAfter = response.getRetryAfter( now );
            if ( retryAfter > Duration::zero() )
                return retryAfter;
            return response.getType() == fallbackType ? fallbackWait : Duration::zero();
        }
    };
} // namespace sw
