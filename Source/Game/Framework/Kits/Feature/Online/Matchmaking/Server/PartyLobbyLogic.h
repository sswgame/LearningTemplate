/**
 * @file PartyLobbyLogic.h
 * @brief 파티와 로비를 관리합니다. 캐시 기록 하나씩을 비교 후 쓰기(`updateRecord`)로 바꾸고, 멤버에게 갈 알림과 로비 시작 요청을 만듭니다. 전송은 모르며 서비스 스레드 하나에서 씁니다.
 * @details - 파티는 `mm/party/<id>` 에 저장하며 30분 시한이고 바뀔 때마다 연장한다.
 *            계정에서 파티로 가는 인덱스는 `mm/acct/<계정>` 이며 IfAbsent 로 써서 한 계정이 한 파티에만 들어가게 한다. 초대는 `mm/pinv/<계정>/<파티>` 에 저장하며 5분 시한이다.
 *          - 로비는 `mm/lobby/<id>` 에 저장하며 2시간 시한이다. 모드별 목록은 정렬 집합 `mm/lobbies/<모드>` 이고 점수는 만든 시각이라 새 로비부터 나온다.
 *            목록에서 만료로 사라진 로비는 목록을 읽을 때 지운다.
 *          - 서버 여러 대가 같은 캐시를 나눠 쓰면 어느 서버의 계정이든 같은 기록을 바꾼다. 주인 서버가 없으므로 서버가 죽어도 파티가 남는다.
 *          - 이 서버가 들여보낸 로비는 메모리에 적어 둔다. 계정이 떠나면 `removeAccount` 가 파티와 로비에서 뺀다.
 *
 *          EOS Lobbies, PlayFab Lobby(서비스 쪽 공유 상태와 소유자 넘김), Nakama Parties(파티장과 초대)와 같은 규칙이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 파티 · 로비 · 초대 레코드가 캐시에 남는 시간입니다(서버 설정 `MatchmakingKitConfig::_partyLobby` — 값이 없으면 기동 오류). 여러 서버가 같은 값을 써야 합니다. */
    REFLECT()
    struct PartyLobbyPolicy
    {
        REFLECT_BODY();
        /** @brief 파티 레코드의 수명(밀리초)입니다. 바뀔 때마다 연장합니다. */
        PROPERTY( Required, Min = 1000, Units = ms )
        Duration _partyTTL{};
        /** @brief 로비 레코드의 수명(밀리초)입니다. */
        PROPERTY( Required, Min = 1000, Units = ms )
        Duration _lobbyTTL{};
        /** @brief 파티 초대의 수명(밀리초)입니다. */
        PROPERTY( Required, Min = 1000, Units = ms )
        Duration _inviteTTL{};
        /** @brief 투표 추방에 필요한 표의 하한입니다. 대상을 뺀 멤버의 과반도 함께 넘어야 합니다. */
        PROPERTY( Required, Min = KickBallot::kMinVoteFloor )
        int32 _minKickVote{ 0 };
        /** @brief 로비 하나의 재입장 차단 목록 크기입니다. 차면 가장 오래된 것을 지웁니다. */
        PROPERTY( Required, Min = 1, Max = KickBallot::kMaxBanCount )
        int32 _maxLobbyBan{ 0 };
    };
} // namespace sw

namespace sw
{
    class CacheStoreRouter;
    class ICacheRecordMutation;
    struct CacheReply;
    struct CacheRequest;

    class IAccountBlockList;

    /** @brief 파티와 로비 연산 종류입니다. */
    enum class PartyLobbyOperation : uint8
    {
        PartyCreate = 0,
        PartyInvite,
        PartyAccept,
        PartyLeave,
        PartyKick,
        PartySetTicket, ///< 대기열이 쓰며 완료는 없다(잡기의 결과는 델리게이트). 기록의 티켓이 `_expectedTicketID` 일 때만 바꾼다
        PartyFind,      ///< 대기열이 쓰며 결과는 델리게이트로 전달한다
        LobbyCreate,
        LobbyList,
        LobbyJoin,
        LobbyLeave,
        LobbyReady,
        LobbyStart,
        LobbyReopen, ///< 배정에 실패했을 때 쓰며 완료는 없다
        LobbyKick,
        LobbyVoteKick
    };
} // namespace sw

namespace sw
{
    /** @brief 요청 하나의 완료입니다. 요청 태그가 0인 요청도 오며, 계정이 떠나서 서버가 낸 요청이 그렇습니다. */
    struct PartyLobbyCompletion
    {
        vector<LobbySnapshot>    _listLobby{}; ///< LobbyList
        PartySnapshot            _party{};
        LobbySnapshot            _lobby{};
        uint64                   _requestTag{ 0 };
        MatchmakingServiceResult _result{ MatchmakingResult::Ok };
        PartyLobbyOperation      _operation{ PartyLobbyOperation::PartyCreate };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 받는 계정들에게 같은 내용으로 갈 알림입니다. `_pushName` 이 무엇을 싣는지 정하며 파티 스냅샷, 로비 스냅샷, 초대 중 하나입니다.
     * @details 스냅샷은 한 번만 담고 바인딩이 한 번 인코딩해 받는 계정마다 보낸다. 멤버마다 스냅샷을 복사하면 로비(최대 32 명) 변경 하나가 멤버 수의 제곱만큼 복사가 된다.
     */
    struct PartyLobbyNotification
    {
        PartySnapshot       _party{};
        LobbySnapshot       _lobby{};
        PartyInvite         _invite{};
        vector<AccountID>   _listRecipientID{};
        MatchmakingPushName _pushName{ MatchmakingPushName::Party };
    };
} // namespace sw

namespace sw
{
    /**
     * @class PartyLobbyLogic
     * @brief 파티와 로비 로직입니다.
     */
    class SW_KIT_SERVER_API PartyLobbyLogic
    {
    public:
        using PartyFoundDelegate = Delegate<void( uint64, MatchmakingServiceResult, const PartySnapshot& )>; ///< 인자는 (요청 태그, 결과, 파티)이다

        // 초대 한도는 보낸 사람 몰아 보내기 · 한 사람 겨냥 둘 다 막는다. 사람이 손으로 보내는 속도보다 넉넉히 둔다.
        static constexpr int32    kInviteBurst          = 10;                          ///< 보낸 계정이 한 번에 보낼 수 있는 초대 수
        static constexpr Duration kInviteRefill         = Duration::fromSeconds( 6 );  ///< 보낸 계정의 한도가 하나 차는 간격
        static constexpr int32    kInviteReceivedBurst  = 5;                           ///< 받는 계정이 한 번에 받을 수 있는 초대 수
        static constexpr Duration kInviteReceivedRefill = Duration::fromSeconds( 12 ); ///< 받는 계정의 한도가 하나 차는 간격
        // 서버 전체 셈(`SharedWindowCounter`)의 고정 창이다. 창 경계에 몰아 보내도 위 버킷보다 많이 지나가지 않게 옮긴다(`SharedWindowLimit::fromBucket`).
        static constexpr SharedWindowLimit kInviteSentLimit     = SharedWindowLimit::fromBucket( kInviteBurst, kInviteRefill );                 ///< 보낸 계정의 서버 전체 한도(5 번 / 30 초)
        static constexpr SharedWindowLimit kInviteReceivedLimit = SharedWindowLimit::fromBucket( kInviteReceivedBurst, kInviteReceivedRefill ); ///< 받는 계정의 서버 전체 한도(2 번 / 24 초)
        static_assert( kInviteSentLimit.isValid() && kInviteReceivedLimit.isValid(), "초대 버스트는 2 이상이어야 고정 창으로 옮길 수 있다" );

        /** @brief 요청 하나의 컨텍스트입니다. 캐시 단계와 바꾸기 객체가 가지고 다니며 키트 안에서만 씁니다. */
        struct Request
        {
            LobbySnapshot       _lobby{}; ///< LobbyCreate 의 요청이다
            PartyFoundDelegate  _onPartyFound{};
            vector<AccountID>   _listExpectedMember{}; ///< PartySetTicket 으로 티켓을 잡을 때 기록의 멤버가 이것과 같아야 한다
            string              _modeID{};
            AccountID           _instigatorID{ kInvalidAccountID };
            AccountID           _targetID{ kInvalidAccountID };
            uint64              _partyID{ 0 };
            uint64              _lobbyID{ 0 };
            uint64              _ticketID{ 0 };
            uint64              _expectedTicketID{ 0 }; ///< PartySetTicket 이 바꾸기 전 기록에 있어야 할 티켓이다
            uint64              _requestTag{ 0 };
            UnixMilliseconds    _now{ 0 };
            PartyLobbyOperation _operation{ PartyLobbyOperation::PartyCreate };
            KickReason          _kickReason{ KickReason::None };
            uint8               _bReady{ SW_FALSE };
            uint8               _bBlockedByTarget{ SW_FALSE }; ///< PartyInvite 의 받는 계정이 보낸 계정을 막았다. 초대를 쓰지도 알리지도 않고 Ok 로 끝낸다(막음을 드러내지 않는다)
        };

        PartyLobbyLogic();
        ~PartyLobbyLogic();

        PartyLobbyLogic( const PartyLobbyLogic& )            = delete;
        PartyLobbyLogic& operator=( const PartyLobbyLogic& ) = delete;

        /**
         * @brief @p pRouter 는 빌려 씁니다. 새 파티와 로비의 id 는 @p serverID 를 32비트 왼쪽으로 민 값에 순번을 합친 것이며 서버끼리 겹치지 않습니다.
         * @details @p maxPartySize 가 [`PartyLobbyLimit::kMinPartySize`, `kMaxPartySize`] 밖이면 오류를 남기고 false 를 반환하며 라우터를 잡지 않는다.
         *          예전에는 범위 안으로 조용히 맞췄다(폴백 금지 원칙).
         * @param pStore 초대의 차단 읽기(`setBlockList`)를 맡길 저장소입니다. 빌려 쓰며 null 이면 차단을 보지 않습니다.
         */
        [[nodiscard]] bool initialize( CacheStoreRouter* pRouter, ServiceStore* pStore, uint64 serverID, const PartyLobbyPolicy& policy, int32 maxPartySize );
        /** @brief 기다리던 캐시 요청을 취소하고 맡긴 차단 읽기를 거둡니다. 라우터 · 저장소보다 먼저 종료될 때 부릅니다. */
        void shutdown();
        /**
         * @brief 초대가 볼 차단 목록(친구 키트)을 겁니다. 빌려 쓰며 `initialize` 의 저장소에서 읽는다. 목록이나 저장소가 null 이면 차단을 보지 않습니다(친구 키트가 없는 조립).
         * @details 받는 계정이 보낸 계정을 막았으면 초대 기록과 알림을 만들지 않고 Ok 로 답하며, 받는 계정의 초대 창도 세지 않는다(막힌 사람이 막은 사람의 창을 채우지 못한다).
         *          받는 계정이 다른 서버에 있어도 답하도록 저장소에서 읽는다. 읽지 못하면 `kUnavailable` 이다(길드 · 거래 초대와 같다).
         */
        void setBlockList( const IAccountBlockList* pBlockList ) { _pBlockList = pBlockList; }

        // 파티
        void createParty( AccountID accountID, uint64 requestTag );
        /**
         * @brief 초대를 보냅니다. 보낸 계정 · 받는 계정마다 속도 제한(`kInviteSentLimit` …)을 넘으면 `kRateLimited` 입니다. 초대마다 캐시 키와 푸시가 생겨 도배가 된다.
         * @details 한도는 서버 전체 창(`mm/pinvs/<보낸 계정>` · `mm/pinvr/<받는 계정>`, INCR + TTL)에서 센다. 서버를 옮겨 다녀도 한도가 곱해지지 않고, 캐시가 세지 못하면 `kUnavailable` 이다.
         *          보낸 창 다음에 차단을 본다(`setBlockList`). 받는 계정이 막은 사람의 초대는 받는 창에 세지 않는다.
         */
        void inviteToParty( AccountID leaderID, AccountID targetID, UnixMilliseconds now, uint64 requestTag );
        void acceptPartyInvite( AccountID accountID, uint64 partyID, uint64 requestTag );
        void leaveParty( AccountID accountID, uint64 requestTag );
        void kickFromParty( AccountID leaderID, AccountID targetID, uint64 requestTag );
        /**
         * @brief 줄 서지 않은 파티에 대기열 티켓을 잡습니다. 결과는 나중에 @p onReserved( @p ticketID, 결과, 파티 )로 한 번 전달합니다.
         * @details 기록이 "누가 줄 섰는가" 의 원본이라 티켓은 이 답이 Ok 인 뒤에만 대기열에 들어간다 — 먼저 넣으면 빠지기의 정리가 잡기보다 먼저 닿아 기록에 없는 티켓이 남는다.
         *          이미 티켓이 있으면 AlreadyQueued, 멤버가 @p listMember 와 다르면(찾은 뒤 들어오거나 떠났다) kBusy 이다. 떠난 사람이 든 티켓이 서지 않는다.
         */
        void reservePartyTicket( uint64 partyID, uint64 ticketID, const vector<AccountID>& listMember, const PartyFoundDelegate& onReserved );
        /**
         * @brief 기록의 티켓이 @p ticketID 일 때만 지웁니다. 완료는 없습니다.
         * @details 비교 후 지우기라 늦게 온 정리(죽은 서버의 티켓을 다른 서버가 풀었고, 낸 서버도 뒤늦게 지우는 경우)가 그사이 새로 선 티켓을 지우지 않는다.
         */
        void clearPartyTicket( uint64 partyID, uint64 ticketID );
        /** @brief 계정의 파티를 찾습니다. 결과는 나중에 @p onFound( @p lookupTag, Ok 나 NotInParty 나 Unavailable, 파티 )로 한 번 전달합니다. */
        void findPartyOfAccount( AccountID accountID, uint64 lookupTag, const PartyFoundDelegate& onFound );

        // 로비
        /** @brief @p request 의 이름, 모드, 정원, 설정으로 로비를 만듭니다. 만든 사람이 방장입니다. */
        void createLobby( AccountID accountID, const LobbySnapshot& request, UnixMilliseconds now, uint64 requestTag );
        void listLobbies( string_view modeID, uint64 requestTag );
        void joinLobby( AccountID accountID, uint64 lobbyID, uint64 requestTag );
        void leaveLobby( AccountID accountID, uint64 lobbyID, uint64 requestTag );
        void setLobbyReady( AccountID accountID, uint64 lobbyID, bool bReady, uint64 requestTag );
        void startLobby( AccountID accountID, uint64 lobbyID, uint64 requestTag );
        /**
         * @brief 방장이 @p targetID 를 내보냅니다. 내보낸 계정은 그 로비에 다시 들어오지 못합니다(`BannedFromLobby`).
         * @details 방장만 부를 수 있고(`NotLobbyOwner`) 자신은 대상이 아닙니다. 시작 중인 로비는 거절합니다. 새 권한이 아니라 이미 시작을 쥔 방장의 일입니다.
         */
        void kickFromLobby( AccountID ownerID, uint64 lobbyID, AccountID targetID, KickReason reason, uint64 requestTag );
        /**
         * @brief 멤버 @p voterID 가 @p targetID 를 내보내자는 표를 던집니다. 대상을 뺀 멤버의 과반이고 두 표 이상이면 그때 내보내고 재입장을 막습니다.
         * @details 방장과 자신은 대상이 아닙니다(`kInvalidRequest`). 한 사람은 표 하나이며 다시 던지면 옮깁니다. 통과시킨 표의 사유가 알림에 실립니다.
         */
        void voteKickFromLobby( AccountID voterID, uint64 lobbyID, AccountID targetID, KickReason reason, uint64 requestTag );
        /** @brief 시작한 로비를 다시 Open 으로 되돌립니다. 배정에 실패했을 때 부르며 완료는 없고 멤버에게 알립니다. */
        void reopenLobby( uint64 lobbyID );

        /** @brief 계정이 이 서버에서 떠났을 때 부릅니다. 파티와, 이 서버가 들여보낸 로비에서 뺍니다. */
        void removeAccount( AccountID accountID );

        void takeCompletions( vector<PartyLobbyCompletion>& outListCompletion ) { _completionBuffer.moveAllTo( outListCompletion ); }
        void pollNotifications( vector<PartyLobbyNotification>& outListNotification ) { _notificationBuffer.moveAllTo( outListNotification ); }
        /** @brief 시작한 로비입니다. 대기열 서비스의 전용 서버 배정이 받으며, 실패하면 `reopenLobby` 를 부릅니다. */
        void pollLobbyStarts( vector<LobbySnapshot>& outListLobby ) { _lobbyStartBuffer.moveAllTo( outListLobby ); }
        /** @brief 멤버가 바뀌어 대기열에서 빠져야 할 파티 티켓입니다. */
        void pollBrokenTickets( vector<uint64>& outListTicketID ) { _brokenTicketBuffer.moveAllTo( outListTicketID ); }

        int32 getPendingCount() const;

        /** @brief 바꾸기 객체가 부릅니다. 키트 안에서만 씁니다. */
        void  finishParty( const Request& request, MatchmakingServiceResult result, const PartySnapshot& party, AccountID removedID, uint64 brokenTicketID );
        void  finishLobby( const Request& request, MatchmakingServiceResult result, const LobbySnapshot& lobby, AccountID removedID, bool bErased );
        int32 getMaxPartySize() const { return _maxPartySize; }
        /** @brief 운영 값입니다(`initialize`). */
        const PartyLobbyPolicy& getPolicy() const { return _policy; }

    private:
        ENUM()
        enum class StepKind : uint8
        {
            IndexReserve = 0, ///< 계정 인덱스를 IfAbsent 로 쓴다. 파티 만들기와 초대 수락에서 쓴다
            IndexRead,        ///< 계정 인덱스를 읽는다. 초대, 떠나기, 내보내기, 찾기에서 쓴다
            InviteRead,       ///< 초대 키를 읽는다. 수락에서 쓴다
            PartyRead,        ///< 파티를 읽는다. 찾기에서 쓴다
            ListRange,        ///< 로비 목록 정렬 집합을 읽는다
            ListGet           ///< 목록의 로비 하나를 읽는다
        };

        struct PendingStep
        {
            Request  _request{};
            uint64   _listID{ 0 };
            int32    _slot{ 0 };
            StepKind _kind{ StepKind::IndexRead };
        };

        struct PendingList
        {
            vector<LobbySnapshot> _listLobby{};
            vector<uint8>         _listFound{};
            string                _modeID{};
            uint64                _requestTag{ 0 };
            int32                 _remainingCount{ 0 };
        };

        struct RecordUpdate; ///< 기록 하나의 비교 후 쓰기 반복 상태(.cpp)

        static constexpr int32 kMaxRecordAttempt = 4;

        void submitStep( const CacheRequest& cacheRequest, StepKind kind, const Request& request, uint64 listID = 0, int32 slot = 0 );
        void submitFireAndForget( const CacheRequest& cacheRequest );
        void onStepReply( const PendingStep& step, const CacheReply& reply );
        void handleIndexRead( const Request& request, const CacheReply& reply );
        void handleListGet( uint64 listID, int32 slot, const CacheReply& reply );
        void startPartyMutation( const Request& request );
        void startLobbyMutation( const Request& request );
        /** @brief 내보내기(@p operation 은 방장의 `LobbyKick` 또는 투표 `LobbyVoteKick`) 요청을 만들어 시작합니다. */
        void startLobbyKick( PartyLobbyOperation operation, AccountID accountID, uint64 lobbyID, AccountID targetID, KickReason reason, uint64 requestTag );
        /**
         * @brief @p key 의 기록을 @p mutation 으로 바꿉니다. 읽기, 바꾸기, CompareAndSet 순서이고 없던 기록은 IfAbsent Set, 지우기는 CompareAndErase 입니다.
         *        어긋나면 `kMaxRecordAttempt` 번까지 다시 읽습니다. 새로 쓰는 값의 만료 시간은 @p ttl 입니다(EOS · PlayFab 로비의 etag 조건 쓰기와 같은 구조).
         */
        void   updateRecord( string_view key, Duration ttl, unique_ptr<ICacheRecordMutation> mutation );
        void   readRecord( unique_ptr<RecordUpdate> update );
        void   onRecordRead( unique_ptr<RecordUpdate> update, const CacheReply& reply );
        void   onRecordWritten( unique_ptr<RecordUpdate> update, const CacheReply& reply );
        void   refreshIndexTTL( const PartySnapshot& party );
        void   notifyParty( const PartySnapshot& party, AccountID removedID );
        void   notifyLobby( const LobbySnapshot& lobby, AccountID removedID, KickReason removedReason = KickReason::None );
        void   completeParty( const Request& request, MatchmakingServiceResult result, const PartySnapshot& party );
        void   completeLobby( const Request& request, MatchmakingServiceResult result, const LobbySnapshot& lobby );
        uint64 allocateID() { return ( _serverID << 32 ) | ++_sequence; }
        /** @brief 계정의 로비를 기록합니다. 다른 로비에 있었으면 거기서 뺍니다. */
        void moveAccountToLobby( AccountID accountID, uint64 lobbyID );
        /** @brief 서버 전체 초대 창의 판정이 허용이 아니면 그 사유(`kRateLimited` · `kUnavailable`)로 끝내고 true 입니다. */
        [[nodiscard]] bool finishInviteIfRejected( const Request& request, const SharedWindowReply& windowReply );
        /** @brief 받는 계정이 보낸 계정을 막았는지 저장소에서 읽고 다음 단계로 갑니다. 막혔으면 받는 창을 건너뛰고 기록 없이 끝낼 요청으로 갑니다. */
        void readInviteBlock( const Request& request );
        /** @brief 받는 계정의 초대 창을 세고, 넘지 않았으면 파티장 인덱스를 읽습니다. */
        void recordReceivedInvite( const Request& request );

    private:
        unordered_map<uint64, PendingList>  _mapListIDToList;
        unordered_map<AccountID, uint64>    _mapAccountToLobby; ///< 이 서버가 들여보낸 로비이다
        EventBuffer<PartyLobbyCompletion>   _completionBuffer;
        EventBuffer<PartyLobbyNotification> _notificationBuffer;
        EventBuffer<LobbySnapshot>          _lobbyStartBuffer;
        EventBuffer<uint64>                 _brokenTicketBuffer;
        CacheStoreRouter*                   _pRouter;
        Subscription                        _replyOwner; ///< 라우터 답의 주인 몫(`initialize` 가 열고 `shutdown` 이 놓는다)
        uint64                              _serverID;
        IDAllocator<uint64>                 _lobbyListIDAllocator;
        SharedWindowCounter                 _inviteWindow; ///< 보낸 계정 · 받는 계정 초대 한도의 서버 전체 셈이다
        ServiceStoreTracker                 _store;        ///< 초대의 차단 읽기를 맡긴 저장소다(`initialize`)
        const IAccountBlockList*            _pBlockList;   ///< 친구 키트의 차단 목록이다. 없으면 null 이다
        int32                               _maxPartySize;
        PartyLobbyPolicy                    _policy; ///< 레코드 수명(`initialize`)
        uint32                              _sequence;
    };
} // namespace sw
