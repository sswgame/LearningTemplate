/**
 * @file MatchmakingProtocol.h
 * @brief 매칭 서비스의 와이어 형식입니다. 메서드와 알림 번호(영역 `OnlineMethodRange::kMatchmaking`), 본문, 캐시 기록, 버스 메시지의 형식을 정의하며 클라이언트와 서버가 함께 씁니다.
 * @details 요청, 응답, 알림, 서버 버스 본문은 `REFLECT` 구조체 하나씩이고 스키마 결합형이다. 바이트 배치는 `PROPERTY` 선언 순서와 키가 정한다.
 *          응답은 메서드마다 따로이다. 업무 결과(`_result`)는 도메인 값만이고, 규칙 밖 값 · 일시 장애 · 경합은 공통 범주(`OnlineError`)로 온다.
 *          공통 범주(`OnlineError`)는 오류 코드로만 오며, 로그인 없음, 손상된 본문, 경합, 일시 장애, 시한 초과가 해당한다.
 *          캐시 기록(파티, 로비)은 자기 기술형이며 기록 버전이 다르면 읽지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 매칭 서비스 메서드 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)이고, 이름의 snake_case 가 지표 라벨입니다. 새 메서드는 `Count` 앞에만 더합니다. */
    ENUM()
    enum class MatchmakingMethodName : uint8
    {
        PartyCreate,
        PartyInvite,
        PartyAccept,
        PartyLeave,
        PartyKick,
        LobbyCreate,
        LobbyList,
        LobbyJoin,
        LobbyLeave,
        LobbyReady,
        LobbyStart,
        QueueJoin,
        QueueLeave,
        LobbyKick,
        LobbyVoteKick,
        Count,
    };

    /** @brief 매칭 서비스 알림 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)입니다. 새 알림은 `Count` 앞에만 더합니다. */
    ENUM()
    enum class MatchmakingPushName : uint8
    {
        Party,
        PartyInvite,
        Lobby,
        Match,
        Count,
    };
} // namespace sw

namespace sw
{
    /** @brief 파티 초대 알림입니다. */
    REFLECT()
    struct SW_KIT_API PartyInvite
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전
        PROPERTY()
        uint64 _partyID{ 0 };
        PROPERTY()
        AccountID _inviterID{ kInvalidAccountID };
    };
} // namespace sw

namespace sw
{
    /** @brief id 하나를 받는 요청입니다. 파티 초대, 수락, 내보내기는 계정이나 파티 id 이고, 로비 들어가기, 나오기, 시작은 로비 id 입니다. */
    REFLECT()
    struct MatchmakingIDRequest
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _id{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 로비 준비(`LobbyReady`)의 요청입니다. */
    REFLECT()
    struct MatchmakingReadyRequest
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _lobbyID{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReady{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 로비 내보내기(`LobbyKick`)와 투표(`LobbyVoteKick`)의 요청입니다. */
    REFLECT()
    struct MatchmakingKickRequest
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _lobbyID{ 0 };
        PROPERTY()
        AccountID _targetID{ kInvalidAccountID };
        PROPERTY()
        LobbyKickReason _reason{ LobbyKickReason::Other };
    };
} // namespace sw

namespace sw
{
    /** @brief 로비 목록(`LobbyList`)과 줄서기(`QueueJoin`)의 요청입니다. 목록은 지역을 비웁니다. */
    REFLECT()
    struct MatchmakingModeRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = MatchmakingLimit::kMaxIDSize )
        string _modeID{}; ///< 상한은 `MatchmakingLimit::kMaxIDSize` 와 같다
        PROPERTY( MaxCount = ServerRecord::kMaxNameSize )
        string _region{}; ///< 상한은 `ServerRecord::kMaxNameSize` 와 같다
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 버스(대기열 취소 주제)의 본문입니다. 권한 서버가 대기열에서 그 티켓을 뺍니다. */
    REFLECT()
    struct SW_KIT_API MatchTicketCancel
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 서버 버스의 의미 버전. 버스에만 쓰므로 `MessageTypes` 에 없다
        PROPERTY()
        uint64 _ticketID{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 파티 메서드(만들기 · 초대 · 수락 · 나가기 · 추방)의 응답입니다. */
    REFLECT()
    struct MatchmakingPartyReply
    {
        REFLECT_BODY();
        PROPERTY()
        PartySnapshot _party{};
        PROPERTY()
        MatchmakingResult _result{ MatchmakingResult::Ok };
    };

    /** @brief 로비 메서드(만들기 · 들어가기 · 나가기 · 준비 · 시작)의 응답입니다. */
    REFLECT()
    struct MatchmakingLobbyReply
    {
        REFLECT_BODY();
        PROPERTY()
        LobbySnapshot _lobby{};
        PROPERTY()
        MatchmakingResult _result{ MatchmakingResult::Ok };
    };

    /** @brief 로비 목록(`LobbyList`)의 응답입니다. */
    REFLECT()
    struct MatchmakingLobbyListReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = PartyLobbyLimit::kMaxLobbyList )
        vector<LobbySnapshot> _listLobby{}; ///< 상한은 `PartyLobbyLimit::kMaxLobbyList` 와 같다
        PROPERTY()
        MatchmakingResult _result{ MatchmakingResult::Ok }; ///< 모르는 모드면 `UnknownMode`
    };

    /** @brief 줄서기(`QueueJoin` · `QueueLeave`)의 응답입니다. */
    REFLECT()
    struct MatchmakingTicketReply
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _ticketID{ 0 };
        PROPERTY()
        MatchmakingResult _result{ MatchmakingResult::Ok };
    };
} // namespace sw

namespace sw
{
    /** @brief Matchmaking 메서드 표입니다. 번호는 열거자 순서에서 나오고, 요청 · 응답의 짝과 호출 규칙은 서술자가 정합니다. */
    struct MatchmakingMethod : OnlineMethodTable<MatchmakingMethodName, OnlineMethodRange::kMatchmaking, MatchmakingPushName>
    {
        using PartyCreate   = Method<MethodName::PartyCreate, OnlineNoBody, MatchmakingPartyReply, OnlineMethodFlag::RequiresIdempotencyKey>;         ///< 파티를 돌려준다
        using PartyInvite   = Method<MethodName::PartyInvite, MatchmakingIDRequest, MatchmakingPartyReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 계정을 받아 파티를 돌려준다. 파티장만 부를 수 있다
        using PartyAccept   = Method<MethodName::PartyAccept, MatchmakingIDRequest, MatchmakingPartyReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 파티 id 를 받아 파티를 돌려준다
        using PartyLeave    = Method<MethodName::PartyLeave, OnlineNoBody, MatchmakingPartyReply, OnlineMethodFlag::IdempotentRemove>;
        using PartyKick     = Method<MethodName::PartyKick, MatchmakingIDRequest, MatchmakingPartyReply, OnlineMethodFlag::IdempotentRemove>;       ///< 계정을 받는다. 파티장만 부를 수 있다
        using LobbyCreate   = Method<MethodName::LobbyCreate, LobbySnapshot, MatchmakingLobbyReply, OnlineMethodFlag::RequiresIdempotencyKey>;      ///< 로비(이름, 모드, 정원, 설정)를 받아 로비를 돌려준다
        using LobbyList     = Method<MethodName::LobbyList, MatchmakingModeRequest, MatchmakingLobbyListReply, OnlineMethodFlag::ReadOnly>;         ///< 모드를 받아 로비 목록을 돌려준다. 새 로비부터 나온다
        using LobbyJoin     = Method<MethodName::LobbyJoin, MatchmakingIDRequest, MatchmakingLobbyReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 로비 id 를 받아 로비를 돌려준다
        using LobbyLeave    = Method<MethodName::LobbyLeave, MatchmakingIDRequest, MatchmakingLobbyReply, OnlineMethodFlag::IdempotentRemove>;      ///< 로비 id
        using LobbyReady    = Method<MethodName::LobbyReady, MatchmakingReadyRequest, MatchmakingLobbyReply, OnlineMethodFlag::IdempotentSet>;
        using LobbyStart    = Method<MethodName::LobbyStart, MatchmakingIDRequest, MatchmakingLobbyReply, OnlineMethodFlag::RequiresIdempotencyKey>;   ///< 로비 id 를 받으며 방장만 부를 수 있다. 전용 서버 배정은 결과 알림으로 전달한다
        using QueueJoin     = Method<MethodName::QueueJoin, MatchmakingModeRequest, MatchmakingTicketReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 모드와 지역을 받아 티켓 id 를 돌려준다. 파티장이면 파티 전체의 티켓이다
        using QueueLeave    = Method<MethodName::QueueLeave, OnlineNoBody, MatchmakingTicketReply, OnlineMethodFlag::IdempotentRemove>;
        using LobbyKick     = Method<MethodName::LobbyKick, MatchmakingKickRequest, MatchmakingLobbyReply, OnlineMethodFlag::IdempotentRemove>;  ///< 방장만 부를 수 있다. 내보낸 계정은 그 로비에 다시 들어오지 못한다
        using LobbyVoteKick = Method<MethodName::LobbyVoteKick, MatchmakingKickRequest, MatchmakingLobbyReply, OnlineMethodFlag::IdempotentSet>; ///< 방장이 아닌 멤버를 과반(두 표 이상)으로 내보낸다
        using Party         = Push<PushName::Party, PartySnapshot>;                                                                              ///< 파티 알림이다. 멤버가 비어 있으면 해산, 나감, 내보내짐을 뜻한다
        using PartyInvited  = Push<PushName::PartyInvite, sw::PartyInvite>;                                                                      ///< 초대한 계정과 파티 id 를 보낸다
        using Lobby         = Push<PushName::Lobby, LobbySnapshot>;                                                                              ///< 로비 알림이다. 멤버가 비어 있으면 나감을 뜻한다
        using Match         = Push<PushName::Match, MatchAssignment>;                                                                            ///< 매칭 결과이다
    };
} // namespace sw

namespace sw
{
    /**
     * @struct MatchmakingProtocol
     * @brief 매칭의 메시지 타입 목록, 등록 항목, 캐시 기록 코덱입니다. 본문은 스키마 결합형이며 `MessageTypes::write` · `read` 로만 쓰고 읽습니다.
     * @details 알림 본문은 `PartySnapshot`, `PartyInvite`, `LobbySnapshot`, `MatchAssignment` 입니다. 서버 버스 본문(`MatchTicket`, `MatchTicketCancel`, `MatchFormed`, `MatchAssignment`)은
     *          B 가 아니라 주제 정의(`MatchQueueBus`)로 쓰며, 버스에만 쓰는 타입은 이 목록에 없습니다.
     */
    struct SW_KIT_API MatchmakingProtocol
    {
        using Table        = OnlineProtocolTable<MatchmakingMethod, OnlineMethodList<MatchmakingMethod::PartyCreate, MatchmakingMethod::PartyInvite, MatchmakingMethod::PartyAccept, MatchmakingMethod::PartyLeave, MatchmakingMethod::PartyKick, MatchmakingMethod::LobbyCreate, MatchmakingMethod::LobbyList, MatchmakingMethod::LobbyJoin, MatchmakingMethod::LobbyLeave, MatchmakingMethod::LobbyReady, MatchmakingMethod::LobbyStart, MatchmakingMethod::QueueJoin, MatchmakingMethod::QueueLeave, MatchmakingMethod::LobbyKick, MatchmakingMethod::LobbyVoteKick>, OnlinePushList<MatchmakingMethod::Party, MatchmakingMethod::PartyInvited, MatchmakingMethod::Lobby, MatchmakingMethod::Match>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = MatchmakingResult;

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 이 키트의 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다
    };
} // namespace sw
