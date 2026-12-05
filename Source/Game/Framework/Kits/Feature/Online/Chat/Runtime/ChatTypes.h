/**
 * @file ChatTypes.h
 * @brief 채팅의 공통 타입입니다. 결과, 채널 종류, 채널 id 규칙, 메시지, 상한을 정의합니다.
 * @details 채널 id 는 버스 주제와 저장소 키에 그대로 들어가므로 `[0-9a-z_.]` 형식이고 48바이트 이하이다.
 *          `world.<이름>` 은 서버 전체가 쓰는 채널이고, `guild.<16진>` 은 길드 채널이며 서버 시스템이 멤버를 넣는다.
 *          `party.<16진>` 은 파티 채널이며 길드와 같고, `custom.<이름>` 은 누구나 들어올 수 있는 채널이다.
 *          귓속말은 채널이 아니라 (보낸 사람, 받는 사람) 쌍이다. 기록 키는 `whisper.<작은 계정 16진>.<큰 계정 16진>` 이다.
 *          종류마다 모양(`ServiceKey` 레이아웃) 하나를 두고 만들기와 읽기가 같은 종류 표를 쓴다(`ChatTypes.cpp`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Report/ServiceReport.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 채팅 요청의 결과입니다. 응답 본문의 첫 값이며 0은 성공입니다. 와이어 형식이므로 순서를 바꾸지 않고 새 값은 끝에만 추가합니다.
     * @details 채팅 화면의 상태 줄은 `DisplayName` 이다. 글은 인자 `{seconds}` · `{milliseconds}`(다시 보낼 수 있을 때까지)를 쓸 수 있다(`ChatScreen::makeStatusText`).
     */
    ENUM()
    enum class ChatResult : uint8
    {
        Ok        ENUMERATOR( Hidden ) = 0,                                       ///< 보일 글이 없다
        NotMember ENUMERATOR( DisplayName = "You have not joined this channel" ), ///< 들어가지 않은 채널에 말했다
        /// 클라이언트가 들어갈 수 없는 채널이다. 길드와 파티 채널은 서버가 멤버를 넣는다
        NotJoinable     ENUMERATOR( DisplayName = "This channel cannot be joined" ),
        Muted           ENUMERATOR( DisplayName = "You are muted ({seconds} s left)" ),       ///< 채팅 금지(제재) 상태이다
        RateLimited     ENUMERATOR( DisplayName = "Too fast, wait {milliseconds} ms" ),       ///< 도배이다. 기다릴 시간(ms)이 함께 온다
        Repeated        ENUMERATOR( DisplayName = "You already said that" ),                  ///< 같은 글을 반복했다
        Rejected        ENUMERATOR( DisplayName = "Message was blocked by the word filter" ), ///< 금칙어이다. 거절 방식일 때 나온다
        TargetOffline   ENUMERATOR( DisplayName = "That player is offline" ),                 ///< 귓속말 상대가 없다
        TooManyChannels ENUMERATOR( DisplayName = "Too many channels" ),
        Count
    };

    /**
     * @brief 채팅 결과입니다. 업무 결과(`ChatResult`) 또는 공통 범주(`OnlineError`)입니다.
     * @details 빈 글 · 상한 초과 · 잘못된 UTF-8 · 규칙 밖 채널 id 는 `kInvalidRequest`, 저장소 · 캐시 · 전송 장애는 `kUnavailable`, 로그인 없음은 `kUnauthenticated`, 신고한 메시지가 기록에 없으면 `kNotFound` 이다.
     *          서버 로직 · 클라이언트 모델(`ChatLog`)이 같은 형식을 쓴다.
     */
    using ChatServiceResult = OnlineServiceResult<ChatResult>;

    /** @brief 채널 종류입니다. 열거자 순서가 채널 id 모양 표(`ChatTypes.cpp`)의 줄 순서다. */
    ENUM()
    enum class ChatChannelKind : uint8
    {
        World = 0,
        Guild,
        Party,
        Custom,
        Whisper,
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief 채팅의 상한 값들입니다. */
    struct ChatLimit
    {
        static constexpr int32 kMaxTextSize      = 512; ///< UTF-8 바이트 수이다
        static constexpr int32 kMaxChannelIDSize = 48;
        static constexpr int32 kMaxHistoryPage   = 50;
        static constexpr int32 kMaxReasonSize    = 64; ///< 신고 사유 코드의 상한이며 `ServiceReportConstant::kMaxReasonSize` 와 같다
    };

    static_assert( ChatLimit::kMaxTextSize == ServiceReportConstant::kMaxLineTextSize && ChatLimit::kMaxReasonSize == ServiceReportConstant::kMaxReasonSize,
                   "the chat text limit and the report context line limit, and the chat report reason limit and the report reason limit, are one wire value each" );
} // namespace sw

namespace sw
{
    /**
     * @brief 메시지 하나입니다. (보낸 시각, 서버, 서버 안 순번)이 같은 채널 안의 시간 순 정렬 키입니다.
     * @details 알림, 응답, 서버 버스에는 스키마 결합형으로, 저장소의 기록 레코드에는 자기 기술형(A, 채팅 기록 표 `chat_history` 의 레코드 형식)으로 실립니다.
     *          문자열 상한은 `ChatLimit` 와 `OnlineLimit::kMaxDisplayNameSize` 와 같은 값입니다. 가린 글은 코드 포인트마다 '*' 하나이므로 원문보다 길지 않습니다.
     */
    REFLECT()
    struct SW_KIT_API ChatMessage
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 서버 버스(`ChatBus`)의 의미 버전. 기록 레코드의 판과 따로다
        PROPERTY( MaxCount = ChatLimit::kMaxChannelIDSize )
        string _channelID{}; ///< 귓속말이면 기록 키(`ChatChannelID::makeWhisper`)이다
        PROPERTY( MaxCount = OnlineLimit::kMaxDisplayNameSize )
        string _senderName{};
        PROPERTY( MaxCount = ChatLimit::kMaxTextSize )
        string _text{}; ///< 필터를 거친 글이다
        PROPERTY()
        AccountID _senderID{ kInvalidAccountID };
        PROPERTY()
        AccountID _recipientID{ kInvalidAccountID }; ///< 귓속말일 때만 쓴다
        PROPERTY( Name = "_sentMs" )
        UnixMilliseconds _sent{};
        PROPERTY()
        uint64 _serverID{ 0 };
        PROPERTY()
        uint32 _sequence{ 0 };
        PROPERTY()
        ChatChannelKind _kind{ ChatChannelKind::World };
        /// 이 빌드가 모르는 칸(배포 중 새 빌드가 더한 칸)이다. PROPERTY 가 아니다 — 영속 읽기가 담고 쓰기가 그대로 싣는다(`ServiceRecordUtil`).
        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw

namespace sw
{
    /** @struct ChatChannelID @brief 채널 id 규칙입니다. 언리얼 OSS 의 방 종류 열거처럼 종류가 id 모양을 고르고, 읽기는 종류 표의 모양으로만 한다. */
    struct SW_KIT_API ChatChannelID
    {
        /** @brief 글자 규칙과 상한을 지키고 종류 표의 모양 하나에 맞으면 그 종류를 냅니다. 귓속말 기록 키도 읽습니다. 이름이 빈 world · custom 은 거절합니다. */
        [[nodiscard]] static bool tryParse( string_view channelID, ChatChannelKind& outKind );
        /** @brief 귓속말 기록 키에서 두 계정(작은 것, 큰 것)을 꺼냅니다. 귓속말 모양이 아니면 false 입니다. */
        [[nodiscard]] static bool tryParseWhisper( string_view channelID, AccountID& outLow, AccountID& outHigh );
        static string             makeGuild( uint64 guildID );
        static string             makeParty( uint64 partyID );
        /** @brief 귓속말 기록 키를 만듭니다. 두 계정의 순서와 무관하게 같은 키가 나옵니다. */
        static string makeWhisper( AccountID first, AccountID second );
        /** @brief 모든 귓속말 채널 id 의 공통 접두입니다. 귓속말 기록을 작은 계정 순으로 열거할 때 넘긴다. */
        static string makeWhisperPrefix();
    };
} // namespace sw
