/**
 * @file MatchNetMessage.h
 * @brief 판 복제 메시지의 표 하나입니다. 상태를 보내는 판(`MatchNetSession`)과 명령 기록을 보내는 판(`CommandLogNetSession`)이 함께 씁니다.
 * @details - **판을 더해도 이 표를 고치지 않는다.** 판의 상태 · 조작 · 명령은 `REFLECT` 형식 그대로 바이트가 되어 실린다(`write` · `read`). 판이 고치는 곳은 그 키트 폴더뿐이다.
 *          - 바이트 앞에 형식의 스키마 해시가 있다(`LayoutSerializer`). 표의 판은 본문 바이트의 뜻을 모르므로, 형식이 다른 빌드의 바이트는 읽는 쪽이 이 해시로 거절한다.
 *          - 표는 게임마다 나누지 않는다. 라우터는 세션 동안 한 영역에 표 하나만 받는다 — 씬마다 다른 표를 달면 다음 판으로 옮기는 동안 두 쪽이 다른 표를 든 순간에 연결이 끊긴다.
 *          - 월드 범위 표(`NetWorldMessageTable`)라 서버가 씬을 바꾸면 앞 월드의 메시지는 라우터가 버린다.
 *          - 상태도 신뢰 순서 채널이다. 한 패킷을 넘는 판이 있어(목록 255 개 · 세이브 바이트) 보내는 간격을 판 디렉터가 늦춘다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 서버가 보내는 판 상태 하나의 바이트입니다. */
    REFLECT()
    struct MatchStateBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxStateBytes = 61440;
        static_assert( kMaxStateBytes < NetConnection::kMaxReliableMessageSize, "a match state must fit one reliable message" );

        PROPERTY( MaxCount = MatchStateBody::kMaxStateBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
    };

    /** @brief 참가자의 조작이나 명령 하나의 바이트입니다. 서버가 받는 줄이라 상한이 작다. */
    REFLECT()
    struct MatchInputBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxInputBytes = 256; ///< 지금 가장 큰 명령(`LaneCommandBody`)은 스키마 해시까지 50 바이트를 넘지 않는다

        PROPERTY( MaxCount = MatchInputBody::kMaxInputBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
    };

    /** @brief 명령 기록 판 — 클라이언트가 받을 준비가 됐다는 신호입니다. 실을 값이 없습니다. */
    REFLECT()
    struct MatchJoinBody
    {
        REFLECT_BODY();
    };

    /** @brief 명령 기록 판 — 서버가 흘린 걸음 수입니다. */
    REFLECT()
    struct MatchStepBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _stepCount{ 0 };
    };

    /** @brief 명령 기록 판 — 서버가 정한 받는 쪽의 자리입니다. */
    REFLECT()
    struct MatchSeatBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _slot{ 0 };
    };

    /** @brief 판 복제 메시지의 표와, 판의 형식을 바이트로 싣고 읽는 창구입니다. */
    struct MatchNetMessage
    {
        using Table = NetWorldMessageTable<NetMessageRange::kMatch,
                                           NetMessageBodyDesc<struct MatchStateMessage, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, MatchStateBody>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct MatchInputMessage, 1, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, MatchInputBody>, NetRequestLimit::kCommand>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct MatchJoinMessage, 2, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, MatchJoinBody>, NetRequestLimit::kCommand>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct MatchCommandMessage, 3, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, MatchInputBody>, NetRequestLimit::kCommand>,
                                           NetMessageBodyDesc<struct MatchAppliedCommandMessage, 4, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, MatchInputBody>,
                                           NetMessageBodyDesc<struct MatchStepMessage, 5, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, MatchStepBody>,
                                           NetMessageBodyDesc<struct MatchSeatMessage, 6, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, MatchSeatBody>>;

        /** @brief @p payload 를 스키마 해시와 함께 바이트로 만들어 메시지 @p TKey 로 씁니다. 범위 밖 값이나 줄의 상한을 넘는 크기면 오류를 남기고 false 입니다(보내지 않는다). */
        template <typename TKey, typename TPayload>
        [[nodiscard]] static bool write( NetMessageWriter& writer, const TPayload& payload )
        {
            BitWriter bits;
            if ( LayoutSerializer::write( payload, bits ) == false )
            {
                SW_LOG_ERROR_ID( "MatchNet.PayloadOutOfRange", "[MatchNet] %# 의 칸이 선언한 범위를 벗어나 보내지 않습니다", ReflectTypeName::typeFullyQualifiedName<TPayload>().c_str() );
                return false;
            }
            typename Table::template MessageOf<TKey>::Body body;
            body._bytes = bits.getBytes();
            return writer.writeMessage<Table, TKey>( body );
        }

        /** @brief 받은 바이트를 @p TPayload 하나로 읽습니다. 해시가 다르거나 잘림 · 남는 비트 · 범위 밖 값이 있으면 false 이고 @p outPayload 는 그대로입니다. */
        template <typename TPayload>
        [[nodiscard]] static bool read( const vector<uint8>& bytes, TPayload& outPayload )
        {
            const LayoutReadResult result = LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), outPayload );
            // 같은 월드의 두 쪽은 같은 판을 돌린다 — 해시가 다르면 빌드가 다르다. 메시지마다 오므로 한 번만 알린다
            if ( result == LayoutReadResult::SchemaMismatch )
                SW_LOG_ERROR_ONCE_ID( "MatchNet.SchemaMismatch", "[MatchNet] 상대가 보낸 %# 의 형식이 이 빌드와 달라 읽지 않습니다", ReflectTypeName::typeFullyQualifiedName<TPayload>().c_str() );
            return result == LayoutReadResult::Ok;
        }
    };
} // namespace sw
