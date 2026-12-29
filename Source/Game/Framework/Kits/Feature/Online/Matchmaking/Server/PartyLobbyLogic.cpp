#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheRecordTable.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    struct PartyLobbyLogic::PendingStep
    {
        Request  _request{};
        uint64   _listID{ 0 };
        int32    _slot{ 0 };
        StepType _type{ StepType::IndexRead };
    };

    namespace
    {
        /** @brief 파티 기록 `mm/party/<파티 16진>` 입니다. */
        struct PartyKeyLayout
        {
            static constexpr const utf8* kLayout = "mm/party/%x";
        };
        /** @brief 계정 → 파티 색인 `mm/acct/<계정 16진>` 입니다. */
        struct PartyAccountKeyLayout
        {
            static constexpr const utf8* kLayout = "mm/acct/%x";
        };
        /** @brief 파티 초대 `mm/pinv/<받는 계정 16진>/<파티 16진>` 입니다. */
        struct PartyInviteKeyLayout
        {
            static constexpr const utf8* kLayout = "mm/pinv/%x/%x";
        };
        /** @brief 보낸 계정의 서버 전체 초대 창 `mm/pinvs/<보낸 계정 16진>` 입니다. 값은 창 안에서 센 수다. */
        struct PartyInviteSentWindowKeyLayout
        {
            static constexpr const utf8* kLayout = "mm/pinvs/%x";
        };
        /** @brief 받는 계정의 서버 전체 초대 창 `mm/pinvr/<받는 계정 16진>` 입니다. */
        struct PartyInviteReceivedWindowKeyLayout
        {
            static constexpr const utf8* kLayout = "mm/pinvr/%x";
        };
        /** @brief 로비 기록 `mm/lobby/<로비 16진>` 입니다. */
        struct LobbyKeyLayout
        {
            static constexpr const utf8* kLayout = "mm/lobby/%x";
        };
        /** @brief 모드별 로비 목록(정렬 집합) `mm/lobbies/<모드>` 입니다. */
        struct LobbyListKeyLayout
        {
            static constexpr const utf8* kLayout = "mm/lobbies/%s";
        };
        using PartyKey        = ServiceKey<PartyKeyLayout>;
        using PartyAccountKey = ServiceKey<PartyAccountKeyLayout>;
        using PartyInviteKey  = ServiceKey<PartyInviteKeyLayout>;
        using LobbyKey        = ServiceKey<LobbyKeyLayout>;
        using LobbyListKey    = ServiceKey<LobbyListKeyLayout>;

        using PartyInviteSentWindowKey     = ServiceKey<PartyInviteSentWindowKeyLayout>;
        using PartyInviteReceivedWindowKey = ServiceKey<PartyInviteReceivedWindowKeyLayout>;

        struct PartyLobbyLogicInternal
        {
            /**
             * @brief 만들기 요청이 `PROPERTY` 로 적을 수 없는 규칙(이름 있음, 정원 하한, 모드 id, 설정 키 글자)을 지키는지입니다.
             * @details 상한(이름 · 설정 수 · 값 길이 · 정원 위)은 `LobbySnapshot` 의 `PROPERTY( Max · MaxCount )` 가 원본이고, 요청 본문을 읽는 레이아웃 스키마가 막는다(`MatchmakingService`).
             *          여기 다시 적으면 범위가 두 곳이 된다. 정원 하한은 와이어 범위(`Min = 0`)가 와이어 형식이라 바꾸지 않고 여기서 본다.
             */
            static bool isValidLobbyRequest( const LobbySnapshot& request )
            {
                const bool bInvalidLobbyRequest = request._name.empty() || request._maxMemberCount < PartyLobbyLimit::kMinLobbySize || MatchmakingLimit::isValidMatchModeID( request._modeID ) == false;
                if ( bInvalidLobbyRequest )
                    return false;
                for ( const LobbySetting& setting : request._listSetting )
                {
                    if ( StringUtil::isTokenText( setting._key, PartyLobbyLimit::kMaxSettingKeySize, "_." ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 인원이 적은 팀을 반환합니다. 같으면 0번 팀입니다. */
            static int32 findSmallerTeam( const LobbySnapshot& lobby )
            {
                int32 arrCount[PartyLobbyLimit::kLobbyTeamCount] = {};
                for ( const LobbyMember& member : lobby._listMember )
                {
                    if ( 0 <= member._team && member._team < PartyLobbyLimit::kLobbyTeamCount )
                        ++arrCount[member._team];
                }
                int32 smallestTeam = 0;
                for ( int32 team = 1; team < PartyLobbyLimit::kLobbyTeamCount; ++team )
                {
                    if ( arrCount[team] < arrCount[smallestTeam] )
                        smallestTeam = team;
                }
                return smallestTeam;
            }

            /** @brief 연산 · 요청한 계정 · 요청 태그를 채운 요청입니다. 나머지 칸은 연산마다 부르는 쪽이 채운다. */
            static PartyLobbyLogic::Request makeRequest( PartyLobbyOperation operation, AccountID instigatorID, uint64 requestTag )
            {
                PartyLobbyLogic::Request request;
                request._operation    = operation;
                request._instigatorID = instigatorID;
                request._requestTag   = requestTag;
                return request;
            }

            /** @brief 스냅샷을 캐시 값으로 씁니다. 쓰지 못하면 잘못된 요청입니다. */
            template <typename TSnapshot>
            static MatchmakingServiceResult encodeSnapshot( const TSnapshot& snapshot, CacheValue& outValue )
            {
                return CacheRecordTable<TSnapshot>{}.tryMakeValue( snapshot, outValue ) ? MatchmakingResult::Ok : MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
            }

            /** @brief 성공해 마지막에 쓴 값이 있으면 그 값을, 아니면 @p fallback 을 스냅샷으로 씁니다. */
            template <typename TSnapshot>
            static TSnapshot pickFinalSnapshot( MatchmakingServiceResult result, const CacheValue& finalValue, const TSnapshot& fallback )
            {
                TSnapshot snapshot = fallback;
                if ( result == MatchmakingResult::Ok && finalValue.empty() == false )
                    (void)CacheRecordTable<TSnapshot>{}.decode( finalValue, snapshot );
                return snapshot;
            }

            /** @brief 요청 하나의 완료입니다. 성공했을 때만 스냅샷을 @p kSnapshot 칸에 싣는다. */
            template <auto kSnapshot, typename TSnapshot>
            static PartyLobbyCompletion makeCompletion( const PartyLobbyLogic::Request& request, MatchmakingServiceResult result, const TSnapshot& snapshot )
            {
                PartyLobbyCompletion completion;
                completion._operation  = request._operation;
                completion._requestTag = request._requestTag;
                completion._result     = result;
                if ( result == MatchmakingResult::Ok )
                    completion.*kSnapshot = snapshot;
                return completion;
            }

            /**
             * @brief 멤버에게 스냅샷 알림을, 빠진 계정(@p removedID)에게 id 만 든 @p removedSnapshot 알림을 넣습니다.
             * @details 받는 쪽은 멤버가 빈 스냅샷을 "이 파티 · 로비에서 빠졌다" 로 읽는다.
             */
            template <auto kSnapshot, typename TSnapshot>
            static void pushNotifications( EventBuffer<PartyLobbyNotification>& buffer, uint16 pushType, const TSnapshot& snapshot, vector<AccountID> listRecipientID,
                                           AccountID removedID, const TSnapshot& removedSnapshot )
            {
                if ( listRecipientID.empty() == false )
                {
                    PartyLobbyNotification notification;
                    notification._listRecipientID = std::move( listRecipientID );
                    notification._pushType        = pushType;
                    notification.*kSnapshot       = snapshot;
                    buffer.push( std::move( notification ) );
                }
                if ( removedID == kInvalidAccountID )
                    return;
                PartyLobbyNotification removed;
                removed._listRecipientID.push_back( removedID );
                removed._pushType  = pushType;
                removed.*kSnapshot = removedSnapshot;
                buffer.push( std::move( removed ) );
            }
        };
    } // namespace

    /**
     * @class ICacheRecordMutation
     * @brief 기록 하나를 바꾸는 규칙입니다(`PartyLobbyLogic::updateRecord`).
     * @details 순수해야 한다. 다시 시도할 때 새로 읽은 값으로 다시 불리기 때문이다. 끝나면 `onFinished` 를 정확히 한 번 부른다(`shutdown` 으로 버린 요청은 빼고).
     *          규칙 실패(`mutate` 가 Ok 가 아님)는 그때 읽은 값으로 판정하고 쓰지 않는다. 낙관적 방식이며 다시 요청하면 새 값으로 판정한다.
     */
    class ICacheRecordMutation
    {
    public:
        virtual ~ICacheRecordMutation() = default;
        /**
         * @brief 이전 값으로 새 값을 정합니다. Ok 가 아니면 쓰지 않고 끝냅니다.
         * @param bExists 기록이 있었는지 나타냅니다.
         * @param outbRemove 참이면 기록을 지웁니다. 비교 후 지우기로 처리합니다.
         */
        virtual MatchmakingServiceResult mutate( bool bExists, const CacheValue& oldValue, CacheValue& outNewValue, bool& outbRemove ) = 0;
        /** @brief 끝났을 때 불립니다. 결과와 마지막에 쓴 값을 받으며, 지웠으면 빈 값이고 규칙이 실패했으면 읽은 값입니다. */
        virtual void onFinished( MatchmakingServiceResult result, const CacheValue& finalValue ) = 0;
    };

    struct PartyLobbyLogic::RecordUpdate
    {
        unique_ptr<ICacheRecordMutation> _mutation{};
        CacheValue                       _oldValue{};
        CacheValue                       _newValue{};
        string                           _key{};
        Duration                         _ttl{};
        int32                            _attempt{ 0 };
        uint8                            _bExists{ SW_FALSE };
        uint8                            _bRemove{ SW_FALSE };
    };

    /** @brief 파티 기록 하나를 바꾸는 규칙입니다. 연산마다 순수한 규칙이며 끝나면 서비스에 넘깁니다. 계정 인덱스는 서비스가 성공이나 실패 뒤에 따로 맞춥니다. */
    class PartyMutation final : public ICacheRecordMutation
    {
    public:
        PartyMutation( PartyLobbyLogic* pService, PartyLobbyLogic::Request request )
            : _request{ std::move( request ) }
            , _snapshot{}
            , _pService{ pService }
            , _removedID{ kInvalidAccountID }
            , _brokenTicketID{ 0 }
        {
        }

        MatchmakingServiceResult mutate( bool bExists, const CacheValue& oldValue, CacheValue& outNewValue, bool& outbRemove ) override
        {
            PartySnapshot party;
            _removedID      = kInvalidAccountID;
            _brokenTicketID = 0;
            if ( _request._operation == PartyLobbyOperation::PartyCreate )
            {
                if ( bExists )
                    return MatchmakingServiceResult::fail( OnlineError::kBusy ); // id 가 겹쳤다. 서버 id 와 순번으로 만들므로 생길 수 없는 경우이다
                party._partyID        = _request._partyID;
                party._maxMemberCount = _pService->getMaxPartySize();
                party._listMemberID.push_back( _request._instigatorID );
                _snapshot = party;
                return PartyLobbyLogicInternal::encodeSnapshot( party, outNewValue );
            }
            if ( bExists == false || CacheRecordTable<PartySnapshot>{}.decode( oldValue, party ) == false )
            {
                _snapshot          = PartySnapshot{};
                _snapshot._partyID = _request._partyID;
                return MatchmakingResult::NotInParty;
            }
            _snapshot = party;
            switch ( _request._operation )
            {
                case PartyLobbyOperation::PartyInvite:
                {
                    if ( party.getLeaderID() != _request._instigatorID )
                        return MatchmakingResult::NotPartyLeader;
                    if ( party.hasMember( _request._targetID ) )
                        return MatchmakingResult::AlreadyInParty;
                    if ( static_cast<int32>( party._listMemberID.size() ) >= party._maxMemberCount )
                        return MatchmakingResult::PartyFull;
                    outNewValue = oldValue; // 같은 값으로 비교 후 쓰기를 한다. 만료를 연장하고 그사이 해산되지 않았음을 확인하는 것이다
                    return MatchmakingResult::Ok;
                }
                case PartyLobbyOperation::PartyAccept:
                {
                    if ( party.hasMember( _request._instigatorID ) )
                        return MatchmakingResult::AlreadyInParty;
                    if ( static_cast<int32>( party._listMemberID.size() ) >= party._maxMemberCount )
                        return MatchmakingResult::PartyFull;
                    if ( party._queuedTicketID != 0 )
                        return MatchmakingResult::AlreadyQueued; // 줄을 서 있는 동안은 들어올 수 없다
                    party._listMemberID.push_back( _request._instigatorID );
                    break;
                }
                case PartyLobbyOperation::PartyLeave:
                case PartyLobbyOperation::PartyKick:
                {
                    const bool      bKick   = _request._operation == PartyLobbyOperation::PartyKick;
                    const AccountID leaving = bKick ? _request._targetID : _request._instigatorID;
                    if ( bKick && party.getLeaderID() != _request._instigatorID )
                        return MatchmakingResult::NotPartyLeader;
                    if ( bKick && leaving == _request._instigatorID )
                        return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest ); // 파티장은 자신을 내보낼 수 없다. 떠나기를 써야 한다
                    if ( party.hasMember( leaving ) == false )
                        return MatchmakingResult::NotInParty;
                    VectorUtil::removeSingle( party._listMemberID, leaving ); // 순서를 지킨다. 파티장이 나가면 다음 사람이 첫 항목이 되어 파티장이 된다
                    _brokenTicketID       = party._queuedTicketID;            // 멤버가 바뀌면 대기열에서 빠진다
                    party._queuedTicketID = 0;
                    _removedID            = leaving;
                    outbRemove            = party._listMemberID.empty();
                    break;
                }
                case PartyLobbyOperation::PartySetTicket:
                {
                    if ( party._queuedTicketID != _request._expectedTicketID )
                        return _request._expectedTicketID == 0 ? MatchmakingResult::AlreadyQueued : MatchmakingResult::NotQueued; // 그사이 다른 티켓이 섰거나 이미 풀렸다
                    if ( _request._ticketID != 0 && party._listMemberID != _request._listExpectedMember )
                        return MatchmakingServiceResult::fail( OnlineError::kBusy ); // 파티를 찾은 뒤 멤버가 바뀌었다 — 옛 명단의 티켓을 세우지 않는다
                    party._queuedTicketID = _request._ticketID;
                    break;
                }
                default:
                {
                    return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
                }
            }
            _snapshot = party;
            return PartyLobbyLogicInternal::encodeSnapshot( party, outNewValue );
        }

        void onFinished( MatchmakingServiceResult result, const CacheValue& finalValue ) override
        {
            const bool bApplied = result == MatchmakingResult::Ok;
            _pService->finishParty( _request, result, PartyLobbyLogicInternal::pickFinalSnapshot( result, finalValue, _snapshot ), bApplied ? _removedID : kInvalidAccountID,
                                    bApplied ? _brokenTicketID : 0 );
        }

    private:
        PartyLobbyLogic::Request _request;
        PartySnapshot            _snapshot;
        PartyLobbyLogic*         _pService;
        AccountID                _removedID;
        uint64                   _brokenTicketID;
    };

    /** @brief 로비 기록 하나를 바꾸는 규칙입니다. 파티와 같은 구조입니다. */
    class LobbyMutation final : public ICacheRecordMutation
    {
    public:
        LobbyMutation( PartyLobbyLogic* pService, PartyLobbyLogic::Request request )
            : _request{ std::move( request ) }
            , _snapshot{}
            , _pService{ pService }
            , _removedID{ kInvalidAccountID }
            , _bErased{ SW_FALSE }
        {
        }

        MatchmakingServiceResult mutate( bool bExists, const CacheValue& oldValue, CacheValue& outNewValue, bool& outbRemove ) override
        {
            LobbySnapshot lobby;
            _removedID = kInvalidAccountID;
            _bErased   = SW_FALSE;
            if ( _request._operation == PartyLobbyOperation::LobbyCreate )
            {
                if ( bExists )
                    return MatchmakingServiceResult::fail( OnlineError::kBusy );
                lobby          = _request._lobby;
                lobby._lobbyID = _request._lobbyID;
                lobby._state   = LobbyState::Open;
                lobby._listMember.clear();
                lobby._voteKickState = VoteKickState{}; // 만들기 요청이 적어 온 서버 칸은 버린다
                lobby._removedReason = KickReason::None;
                lobby._listMember.push_back( LobbyMember{ _request._instigatorID, 0, SW_FALSE } );
                _snapshot = lobby;
                return PartyLobbyLogicInternal::encodeSnapshot( lobby, outNewValue );
            }
            if ( bExists == false || CacheRecordTable<LobbySnapshot>{}.decode( oldValue, lobby ) == false )
            {
                _snapshot          = LobbySnapshot{};
                _snapshot._lobbyID = _request._lobbyID;
                return MatchmakingResult::NotInLobby;
            }
            _snapshot = lobby;
            switch ( _request._operation )
            {
                case PartyLobbyOperation::LobbyJoin:
                {
                    if ( lobby.hasMember( _request._instigatorID ) )
                    {
                        outNewValue = oldValue; // 이미 들어 있으므로 같은 값으로 쓴다. 만료를 연장하는 효과가 있다
                        return MatchmakingResult::Ok;
                    }
                    if ( lobby.isBanned( _request._instigatorID ) )
                        return MatchmakingResult::BannedFromLobby;
                    if ( lobby._state != LobbyState::Open )
                        return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
                    if ( lobby.isFull() )
                        return MatchmakingResult::LobbyFull;
                    lobby._listMember.push_back( LobbyMember{ _request._instigatorID, PartyLobbyLogicInternal::findSmallerTeam( lobby ), SW_FALSE } );
                    break;
                }
                case PartyLobbyOperation::LobbyLeave:
                {
                    // 순서를 지킨다. 방장이 나가면 다음 사람이 방장이 된다
                    if ( lobby.removeMember( _request._instigatorID ) == false )
                        return MatchmakingResult::NotInLobby;
                    _removedID = _request._instigatorID;
                    outbRemove = lobby._listMember.empty();
                    _bErased   = outbRemove ? SW_TRUE : SW_FALSE;
                    break;
                }
                case PartyLobbyOperation::LobbyKick:
                case PartyLobbyOperation::LobbyVoteKick:
                {
                    const bool      bVote    = _request._operation == PartyLobbyOperation::LobbyVoteKick;
                    const AccountID targetID = _request._targetID;
                    if ( bVote && lobby.hasMember( _request._instigatorID ) == false )
                        return MatchmakingResult::NotInLobby;
                    if ( bVote == false && lobby.getOwnerID() != _request._instigatorID )
                        return MatchmakingResult::NotLobbyOwner;
                    const bool bProtected = targetID == _request._instigatorID || targetID == lobby.getOwnerID();
                    if ( bProtected || lobby._state != LobbyState::Open )
                        return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
                    if ( lobby.hasMember( targetID ) == false )
                        return MatchmakingResult::NotInLobby;
                    if ( bVote && lobby.castKickVote( _request._instigatorID, targetID, _pService->getPolicy()._minKickVote ) == false )
                        break; // 표만 남긴다
                    if ( lobby.kickMember( targetID, _pService->getPolicy()._maxLobbyBan ) == false )
                        return MatchmakingResult::NotInLobby;
                    _removedID = targetID;
                    break;
                }
                case PartyLobbyOperation::LobbyReady:
                {
                    LobbyMember* pMember = VectorUtil::findBy<&LobbyMember::_accountID>( lobby._listMember, _request._instigatorID );
                    if ( pMember == nullptr )
                        return MatchmakingResult::NotInLobby;
                    pMember->_bReady = _request._bReady;
                    break;
                }
                case PartyLobbyOperation::LobbyStart:
                {
                    if ( lobby.getOwnerID() != _request._instigatorID )
                        return MatchmakingResult::NotLobbyOwner;
                    if ( lobby._state != LobbyState::Open )
                        return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
                    if ( lobby.isEveryoneReady() == false )
                        return MatchmakingResult::LobbyNotReady;
                    lobby._state = LobbyState::Starting;
                    break;
                }
                case PartyLobbyOperation::LobbyReopen:
                {
                    lobby._state = LobbyState::Open;
                    break;
                }
                default:
                {
                    return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
                }
            }
            _snapshot = lobby;
            return PartyLobbyLogicInternal::encodeSnapshot( lobby, outNewValue );
        }

        void onFinished( MatchmakingServiceResult result, const CacheValue& finalValue ) override
        {
            const bool bApplied = result == MatchmakingResult::Ok;
            _pService->finishLobby( _request, result, PartyLobbyLogicInternal::pickFinalSnapshot( result, finalValue, _snapshot ), bApplied ? _removedID : kInvalidAccountID,
                                    bApplied && _bErased != SW_FALSE );
        }

    private:
        PartyLobbyLogic::Request _request;
        LobbySnapshot            _snapshot;
        PartyLobbyLogic*         _pService;
        AccountID                _removedID;
        uint8                    _bErased;
    };

    PartyLobbyLogic::PartyLobbyLogic()
        : _mapListIDToList{}
        , _mapAccountToLobby{}
        , _completionBuffer{}
        , _notificationBuffer{}
        , _lobbyStartBuffer{}
        , _brokenTicketBuffer{}
        , _pRouter{ nullptr }
        , _serverID{ 0 }
        , _lobbyListIDAllocator{}
        , _inviteWindow{}
        , _store{}
        , _pBlockList{ nullptr }
        , _maxPartySize{ 4 }
        , _sequence{ 0 }
    {
    }

    PartyLobbyLogic::~PartyLobbyLogic()
    {
        shutdown();
    }

    bool PartyLobbyLogic::initialize( CacheStoreRouter* pRouter, ServiceStore* pStore, uint64 serverID, const PartyLobbySettings& policy, int32 maxPartySize )
    {
        // 실패하면 라우터 없는 서비스로 남긴다. 값을 범위 안으로 맞춰 돌지 않는다.
        _inviteWindow.shutdown();
        _pRouter                = nullptr;
        const bool bPartySizeOk = PartyLobbyLimit::kMinPartySize <= maxPartySize && maxPartySize <= PartyLobbyLimit::kMaxPartySize;
        if ( bPartySizeOk == false )
        {
            SW_LOG_ERROR_ID( "PartyLobbyLogic.PartyLobbyLogicRefusedStartMax", "PartyLobbyLogic: refused to start - max party size %# is outside [%#, %#]", maxPartySize, PartyLobbyLimit::kMinPartySize,
                             PartyLobbyLimit::kMaxPartySize );
            return false;
        }
        SW_ASSERT( policy.getInviteSentLimit().isValid() && policy.getInviteReceivedLimit().isValid() ); // 설정 읽기가 범위(PROPERTY)를 지켰다. 코드로 만든 값이 틀리면 조립 실수다
        _store.linkStore( pStore );
        _pRouter      = pRouter;
        _replyOwner   = pRouter != nullptr ? pRouter->createReplySubscription() : Subscription{};
        _serverID     = serverID;
        _maxPartySize = maxPartySize;
        _policy       = policy;
        _sequence     = static_cast<uint32>( SecureRandom::nextUint64() ); // 순번은 난수에서 시작한다 — 0 에서 시작하면 재시작 뒤 캐시에 살아 있는 옛 기록(파티 30 분 · 로비 2 시간 · 티켓)과 id 가 겹친다(감사 O-7). 32 비트 순번이 한 바퀴 돌 때까지 겹치지 않는다
        if ( pRouter != nullptr )
            _inviteWindow.initialize( *pRouter );
        return true;
    }

    void PartyLobbyLogic::shutdown()
    {
        _store.flushUntilIdle(); // 맡긴 차단 읽기의 완료가 잡은 `this` 를 부르기 전에 거둔다
        _store.linkStore( nullptr );
        _pBlockList = nullptr;
        _replyOwner.reset(); // 기다리던 캐시 답(기록 바꾸기 포함)이 이 객체를 부르지 않게 지운다. 바꾸기 객체는 `onFinished` 없이 버린다
        _inviteWindow.shutdown();
        _mapListIDToList.clear();
        _pRouter = nullptr;
    }

    int32 PartyLobbyLogic::getPendingCount() const
    {
        return _inviteWindow.getPendingCount() + _store.getOpenCount() + ( _pRouter != nullptr ? _pRouter->getPendingCount( _replyOwner ) : 0 );
    }

    void PartyLobbyLogic::submitStep( const CacheRequest& cacheRequest, StepType type, const Request& request, uint64 listID, int32 slot )
    {
        if ( _pRouter == nullptr )
            return;
        PendingStep step;
        step._request = request;
        step._type    = type;
        step._listID  = listID;
        step._slot    = slot;
        _pRouter->submit( cacheRequest, _replyOwner, [this, step = std::move( step )]( const CacheReply& reply )
        { onStepReply( step, reply ); } );
    }

    void PartyLobbyLogic::submitFireAndForget( const CacheRequest& cacheRequest )
    {
        if ( _pRouter != nullptr )
            _pRouter->submit( cacheRequest );
    }

    void PartyLobbyLogic::createParty( AccountID accountID, uint64 requestTag )
    {
        Request request  = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::PartyCreate, accountID, requestTag );
        request._partyID = allocateID();
        submitStep( CacheRequest::makeSet( PartyAccountKey{ accountID }.view(), CacheValue::makeID( request._partyID ), _policy._partyTTL,
                                           CacheCondition::IfAbsent ),
                    StepType::IndexReserve, request );
    }

    void PartyLobbyLogic::inviteToParty( AccountID leaderID, AccountID targetID, UnixMilliseconds now, uint64 requestTag )
    {
        Request request   = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::PartyInvite, leaderID, requestTag );
        request._targetID = targetID;
        request._now      = now;
        if ( targetID == kInvalidAccountID || targetID == leaderID )
        {
            completeParty( request, MatchmakingServiceResult::fail( OnlineError::kInvalidRequest ), PartySnapshot{} );
            return;
        }
        // 보낸 계정 창을 먼저 세고 넘지 않았을 때만 받는 계정 창을 센다. 한도를 넘긴 쪽이 남의 받는 창을 채우지 못한다.
        _inviteWindow.record( PartyInviteSentWindowKey{ leaderID }.view(), _policy.getInviteSentLimit(), [this, request]( const SharedWindowDecision& sent )
        {
            if ( finishInviteIfRejected( request, sent ) )
                return;
            readInviteBlock( request );
        } );
    }

    void PartyLobbyLogic::readInviteBlock( const Request& request )
    {
        if ( _pBlockList == nullptr || _store.hasStore() == false )
        {
            recordReceivedInvite( request );
            return;
        }
        // 메모리 `getBlockState` 은 이 서버에 접속한 계정만 알아 다른 서버의 받는 계정이면 Unknown 이다. 저장소의 관계 줄을 읽는다.
        _store.submit( [pBlockList = _pBlockList, ownerID = request._targetID, otherID = request._instigatorID]( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<AccountBlockState> read;
            read._result = pBlockList->readBlockState( connection, ownerID, otherID, read._value );
            return read;
        }, [this, request]( const ServiceStoreRead<AccountBlockState>& read )
        {
            if ( read.isOk() == false || read._value == AccountBlockState::Unknown )
            {
                completeParty( request, MatchmakingServiceResult::fail( OnlineError::kUnavailable ), PartySnapshot{} ); // 막음을 없는 것으로 읽지 않는다
                return;
            }
            if ( read._value == AccountBlockState::NotBlocked )
            {
                recordReceivedInvite( request );
                return;
            }
            // 막힌 초대도 파티장 확인까지는 같은 길로 가서 같은 답을 받는다. 다른 답이면 보낸 사람이 막힌 것을 안다.
            Request blocked           = request;
            blocked._bBlockedByTarget = SW_TRUE;
            submitStep( CacheRequest::makeGet( PartyAccountKey{ blocked._instigatorID }.view() ), StepType::IndexRead, blocked );
        } );
    }

    void PartyLobbyLogic::recordReceivedInvite( const Request& request )
    {
        _inviteWindow.record( PartyInviteReceivedWindowKey{ request._targetID }.view(), _policy.getInviteReceivedLimit(), [this, request]( const SharedWindowDecision& received )
        {
            if ( finishInviteIfRejected( request, received ) )
                return;
            submitStep( CacheRequest::makeGet( PartyAccountKey{ request._instigatorID }.view() ), StepType::IndexRead, request );
        } );
    }

    bool PartyLobbyLogic::finishInviteIfRejected( const Request& request, const SharedWindowDecision& windowReply )
    {
        if ( windowReply.isAllowed() )
            return false;
        PartyLobbyCompletion completion = PartyLobbyLogicInternal::makeCompletion<&PartyLobbyCompletion::_party>( request, MatchmakingServiceResult::fail( windowReply.getError() ), PartySnapshot{} );
        completion._retryAfter          = windowReply._retryAfter;
        _completionBuffer.push( std::move( completion ) );
        return true;
    }

    void PartyLobbyLogic::acceptPartyInvite( AccountID accountID, uint64 partyID, uint64 requestTag )
    {
        Request request  = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::PartyAccept, accountID, requestTag );
        request._partyID = partyID;
        submitStep( CacheRequest::makeGet( PartyInviteKey{ accountID, partyID }.view() ), StepType::InviteRead, request );
    }

    void PartyLobbyLogic::leaveParty( AccountID accountID, uint64 requestTag )
    {
        submitStep( CacheRequest::makeGet( PartyAccountKey{ accountID }.view() ), StepType::IndexRead,
                    PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::PartyLeave, accountID, requestTag ) );
    }

    void PartyLobbyLogic::kickFromParty( AccountID leaderID, AccountID targetID, uint64 requestTag )
    {
        Request request   = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::PartyKick, leaderID, requestTag );
        request._targetID = targetID;
        submitStep( CacheRequest::makeGet( PartyAccountKey{ leaderID }.view() ), StepType::IndexRead, request );
    }

    void PartyLobbyLogic::reservePartyTicket( uint64 partyID, uint64 ticketID, const vector<AccountID>& listMember, const PartyFoundDelegate& onReserved )
    {
        Request request;
        request._operation          = PartyLobbyOperation::PartySetTicket;
        request._partyID            = partyID;
        request._ticketID           = ticketID;
        request._listExpectedMember = listMember;
        request._onPartyFound       = onReserved;
        startPartyMutation( request );
    }

    void PartyLobbyLogic::clearPartyTicket( uint64 partyID, uint64 ticketID )
    {
        Request request;
        request._operation        = PartyLobbyOperation::PartySetTicket;
        request._partyID          = partyID;
        request._expectedTicketID = ticketID;
        startPartyMutation( request );
    }

    void PartyLobbyLogic::submitFindPartyOfAccount( AccountID accountID, uint64 lookupTag, const PartyFoundDelegate& onFound )
    {
        Request request       = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::PartyFind, accountID, lookupTag );
        request._onPartyFound = onFound;
        if ( _pRouter == nullptr )
        {
            if ( onFound.isBound() )
                onFound( lookupTag, MatchmakingServiceResult::fail( OnlineError::kUnavailable ), PartySnapshot{} );
            return;
        }
        submitStep( CacheRequest::makeGet( PartyAccountKey{ accountID }.view() ), StepType::IndexRead, request );
    }

    void PartyLobbyLogic::createLobby( AccountID accountID, const LobbySnapshot& lobbyRequest, UnixMilliseconds now, uint64 requestTag )
    {
        Request request         = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::LobbyCreate, accountID, requestTag );
        request._lobby          = lobbyRequest;
        request._lobby._created = now;
        request._lobbyID        = allocateID();
        request._now            = now;
        if ( PartyLobbyLogicInternal::isValidLobbyRequest( lobbyRequest ) == false )
        {
            completeLobby( request, MatchmakingServiceResult::fail( OnlineError::kInvalidRequest ), LobbySnapshot{} );
            return;
        }
        startLobbyMutation( request );
    }

    void PartyLobbyLogic::listLobbies( string_view modeID, uint64 requestTag )
    {
        Request request = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::LobbyList, kInvalidAccountID, requestTag );
        request._modeID = string( modeID );
        if ( MatchmakingLimit::isValidMatchModeID( modeID ) == false )
        {
            completeLobby( request, MatchmakingResult::UnknownMode, LobbySnapshot{} );
            return;
        }
        submitStep( CacheRequest::makeScoreRange( LobbyListKey{ modeID }.view(), 0, PartyLobbyLimit::kMaxLobbyList ), StepType::ListRange, request );
    }

    void PartyLobbyLogic::joinLobby( AccountID accountID, uint64 lobbyID, uint64 requestTag )
    {
        Request request  = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::LobbyJoin, accountID, requestTag );
        request._lobbyID = lobbyID;
        startLobbyMutation( request );
    }

    void PartyLobbyLogic::leaveLobby( AccountID accountID, uint64 lobbyID, uint64 requestTag )
    {
        Request request  = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::LobbyLeave, accountID, requestTag );
        request._lobbyID = lobbyID;
        startLobbyMutation( request );
    }

    void PartyLobbyLogic::setLobbyReady( AccountID accountID, uint64 lobbyID, bool bReady, uint64 requestTag )
    {
        Request request  = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::LobbyReady, accountID, requestTag );
        request._lobbyID = lobbyID;
        request._bReady  = bReady ? SW_TRUE : SW_FALSE;
        startLobbyMutation( request );
    }

    void PartyLobbyLogic::startLobby( AccountID accountID, uint64 lobbyID, uint64 requestTag )
    {
        Request request  = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::LobbyStart, accountID, requestTag );
        request._lobbyID = lobbyID;
        startLobbyMutation( request );
    }

    void PartyLobbyLogic::kickFromLobby( AccountID ownerID, uint64 lobbyID, AccountID targetID, KickReason reason, uint64 requestTag )
    {
        startLobbyKick( PartyLobbyOperation::LobbyKick, ownerID, lobbyID, targetID, reason, requestTag );
    }

    void PartyLobbyLogic::voteKickFromLobby( AccountID voterID, uint64 lobbyID, AccountID targetID, KickReason reason, uint64 requestTag )
    {
        startLobbyKick( PartyLobbyOperation::LobbyVoteKick, voterID, lobbyID, targetID, reason, requestTag );
    }

    void PartyLobbyLogic::startLobbyKick( PartyLobbyOperation operation, AccountID accountID, uint64 lobbyID, AccountID targetID, KickReason reason, uint64 requestTag )
    {
        Request request     = PartyLobbyLogicInternal::makeRequest( operation, accountID, requestTag );
        request._lobbyID    = lobbyID;
        request._targetID   = targetID;
        request._kickReason = reason;
        startLobbyMutation( request );
    }

    void PartyLobbyLogic::reopenLobby( uint64 lobbyID )
    {
        Request request  = PartyLobbyLogicInternal::makeRequest( PartyLobbyOperation::LobbyReopen, kInvalidAccountID, 0 );
        request._lobbyID = lobbyID;
        startLobbyMutation( request );
    }

    void PartyLobbyLogic::removeAccount( AccountID accountID )
    {
        leaveParty( accountID, 0 );
        const auto lobbyIt = _mapAccountToLobby.find( accountID );
        if ( lobbyIt != _mapAccountToLobby.end() )
            leaveLobby( accountID, lobbyIt->second, 0 );
    }

    void PartyLobbyLogic::startPartyMutation( const Request& request )
    {
        updateRecord( PartyKey{ request._partyID }.view(), _policy._partyTTL, make_unique<PartyMutation>( this, request ) );
    }

    void PartyLobbyLogic::startLobbyMutation( const Request& request )
    {
        updateRecord( LobbyKey{ request._lobbyID }.view(), _policy._lobbyTTL, make_unique<LobbyMutation>( this, request ) );
    }

    void PartyLobbyLogic::updateRecord( string_view key, Duration ttl, unique_ptr<ICacheRecordMutation> mutation )
    {
        if ( _pRouter == nullptr )
        {
            mutation->onFinished( MatchmakingServiceResult::fail( OnlineError::kUnavailable ), CacheValue{} );
            return;
        }
        unique_ptr<RecordUpdate> update = make_unique<RecordUpdate>();
        update->_mutation               = std::move( mutation );
        update->_key                    = string( key );
        update->_ttl                    = ttl;
        readRecord( std::move( update ) );
    }

    void PartyLobbyLogic::readRecord( unique_ptr<RecordUpdate> update )
    {
        const CacheRequest read = CacheRequest::makeGet( update->_key );
        _pRouter->submit( read, _replyOwner, [this, update = std::move( update )]( const CacheReply& reply ) mutable
        { onRecordRead( std::move( update ), reply ); } );
    }

    void PartyLobbyLogic::onRecordRead( unique_ptr<RecordUpdate> update, const CacheReply& reply )
    {
        if ( ServiceStoreResultInfo::isReadAnswered( reply._result ) == false )
        {
            update->_mutation->onFinished( MatchmakingServiceResult::fail( OnlineError::kUnavailable ), CacheValue{} );
            return;
        }
        update->_bExists                       = reply._result == ServiceStoreResult::Ok ? SW_TRUE : SW_FALSE;
        update->_oldValue                      = CacheValue::of( reply );
        update->_newValue                      = CacheValue{};
        bool                           bRemove = false;
        const MatchmakingServiceResult result  = update->_mutation->mutate( update->_bExists != SW_FALSE, update->_oldValue, update->_newValue, bRemove );
        if ( result != MatchmakingResult::Ok )
        {
            update->_mutation->onFinished( result, update->_oldValue );
            return;
        }
        if ( bRemove && update->_bExists == SW_FALSE )
        {
            update->_mutation->onFinished( MatchmakingResult::Ok, CacheValue{} ); // 이미 없는 기록이다
            return;
        }
        update->_bRemove = bRemove ? SW_TRUE : SW_FALSE;
        CacheRequest write;
        if ( bRemove )
            write = CacheRequest::makeCompareAndErase( update->_key, update->_oldValue );
        else if ( update->_bExists != SW_FALSE )
            write = CacheRequest::makeCompareAndSet( update->_key, update->_oldValue, update->_newValue, update->_ttl );
        else
            write = CacheRequest::makeSet( update->_key, update->_newValue, update->_ttl, CacheCondition::IfAbsent );
        _pRouter->submit( write, _replyOwner, [this, update = std::move( update )]( const CacheReply& writeReply ) mutable
        { onRecordWritten( std::move( update ), writeReply ); } );
    }

    void PartyLobbyLogic::onRecordWritten( unique_ptr<RecordUpdate> update, const CacheReply& reply )
    {
        if ( reply._result == ServiceStoreResult::Ok )
        {
            update->_mutation->onFinished( MatchmakingResult::Ok, update->_bRemove != SW_FALSE ? CacheValue{} : update->_newValue );
            return;
        }
        // 다른 곳이 먼저 바꿨다. CAS 가 Conflict 이거나 비교 대상이 사라져 NotFound 이면 다시 읽고 다시 시도한다
        const bool bRaced = reply._result == ServiceStoreResult::Conflict || reply._result == ServiceStoreResult::NotFound;
        if ( bRaced && ++update->_attempt < kMaxRecordAttempt )
        {
            readRecord( std::move( update ) );
            return;
        }
        update->_mutation->onFinished( bRaced ? MatchmakingServiceResult::fail( OnlineError::kBusy ) : MatchmakingServiceResult::fail( OnlineError::kUnavailable ), {} );
    }

    void PartyLobbyLogic::onStepReply( const PendingStep& step, const CacheReply& reply )
    {
        const bool bUnavailable = ServiceStoreResultInfo::isReadAnswered( reply._result ) == false && reply._result != ServiceStoreResult::Conflict;
        switch ( step._type )
        {
            case StepType::IndexReserve:
            {
                if ( reply._result == ServiceStoreResult::Conflict )
                    completeParty( step._request, MatchmakingResult::AlreadyInParty, PartySnapshot{} );
                else if ( reply._result != ServiceStoreResult::Ok )
                    completeParty( step._request, MatchmakingServiceResult::fail( OnlineError::kUnavailable ), PartySnapshot{} );
                else
                    startPartyMutation( step._request );
                break;
            }
            case StepType::IndexRead:
            {
                handleIndexRead( step._request, reply );
                break;
            }
            case StepType::InviteRead:
            {
                if ( bUnavailable )
                {
                    completeParty( step._request, MatchmakingServiceResult::fail( OnlineError::kUnavailable ), PartySnapshot{} );
                    break;
                }
                if ( reply._result != ServiceStoreResult::Ok )
                {
                    completeParty( step._request, MatchmakingResult::InviteMissing, PartySnapshot{} );
                    break;
                }
                submitStep( CacheRequest::makeSet( PartyAccountKey{ step._request._instigatorID }.view(), CacheValue::makeID( step._request._partyID ),
                                                   _policy._partyTTL, CacheCondition::IfAbsent ),
                            StepType::IndexReserve, step._request );
                break;
            }
            case StepType::PartyRead:
            {
                PartySnapshot            party;
                MatchmakingServiceResult result = MatchmakingResult::Ok;
                if ( bUnavailable )
                {
                    result = MatchmakingServiceResult::fail( OnlineError::kUnavailable );
                }
                else
                {
                    const bool bNotInParty = reply._result != ServiceStoreResult::Ok || CacheRecordTable<PartySnapshot>{}.decode( reply, party ) == false ||
                                             party.hasMember( step._request._instigatorID ) == false;
                    if ( bNotInParty )
                        result = MatchmakingResult::NotInParty; // 인덱스만 남았다. 파티가 만료됐다
                }
                if ( step._request._onPartyFound.isBound() )
                    step._request._onPartyFound( step._request._requestTag, result, party );
                break;
            }
            case StepType::ListRange:
            {
                if ( ServiceStoreResultInfo::isReadAnswered( reply._result ) == false )
                {
                    completeLobby( step._request, MatchmakingServiceResult::fail( OnlineError::kUnavailable ), LobbySnapshot{} );
                    break;
                }
                if ( reply._listMember.empty() )
                {
                    completeLobby( step._request, MatchmakingResult::Ok, LobbySnapshot{} );
                    break;
                }
                const uint64 listID  = _lobbyListIDAllocator.allocate();
                PendingList& list    = _mapListIDToList[listID];
                list._modeID         = step._request._modeID;
                list._requestTag     = step._request._requestTag;
                list._remainingCount = static_cast<int32>( reply._listMember.size() );
                list._listLobby.resize( reply._listMember.size() );
                list._listFound.assign( reply._listMember.size(), SW_FALSE );
                for ( size_t index = 0; index < reply._listMember.size(); ++index )
                {
                    uint64 lobbyID = 0;
                    if ( ServiceKeyUtil::parseHex64( reply._listMember[index]._member, lobbyID ) == false )
                        lobbyID = 0;
                    list._listLobby[index]._lobbyID = lobbyID;
                }
                vector<uint64> listLobbyID;
                for ( const LobbySnapshot& lobby : list._listLobby )
                {
                    listLobbyID.push_back( lobby._lobbyID );
                }
                for ( size_t index = 0; index < listLobbyID.size(); ++index ) // 맡기지 못한 요청은 그 자리에서 끝나 목록을 지울 수 있다 — 목록을 다시 보지 않는다
                {
                    Request getRequest  = step._request;
                    getRequest._lobbyID = listLobbyID[index];
                    submitStep( CacheRequest::makeGet( LobbyKey{ getRequest._lobbyID }.view() ), StepType::ListGet, getRequest, listID, static_cast<int32>( index ) );
                }
                break;
            }
            case StepType::ListGet:
            {
                handleListGet( step._listID, step._slot, reply );
                break;
            }
        }
    }

    void PartyLobbyLogic::handleIndexRead( const Request& request, const CacheReply& reply )
    {
        const bool               bFind   = request._operation == PartyLobbyOperation::PartyFind;
        uint64                   partyID = 0;
        MatchmakingServiceResult result  = MatchmakingResult::Ok;
        if ( reply._result != ServiceStoreResult::Ok && reply._result != ServiceStoreResult::NotFound )
            result = MatchmakingServiceResult::fail( OnlineError::kUnavailable );
        else if ( reply._result == ServiceStoreResult::NotFound || CacheValue::readID( reply, partyID ) == false )
            result = MatchmakingResult::NotInParty;
        if ( result != MatchmakingResult::Ok )
        {
            if ( bFind )
            {
                if ( request._onPartyFound.isBound() )
                    request._onPartyFound( request._requestTag, result, PartySnapshot{} );
            }
            else
            {
                completeParty( request, result, PartySnapshot{} );
            }
            return;
        }
        Request next  = request;
        next._partyID = partyID;
        if ( bFind )
        {
            submitStep( CacheRequest::makeGet( PartyKey{ partyID }.view() ), StepType::PartyRead, next );
            return;
        }
        startPartyMutation( next );
    }

    void PartyLobbyLogic::handleListGet( uint64 listID, int32 slot, const CacheReply& reply )
    {
        const auto listIt = _mapListIDToList.find( listID );
        if ( listIt == _mapListIDToList.end() )
            return;
        PendingList&  list    = listIt->second;
        const size_t  index   = static_cast<size_t>( slot );
        const uint64  lobbyID = list._listLobby[index]._lobbyID;
        LobbySnapshot lobby;
        if ( reply._result == ServiceStoreResult::Ok && CacheRecordTable<LobbySnapshot>{}.decode( reply, lobby ) )
        {
            lobby.clearServerData();
            list._listLobby[index] = std::move( lobby );
            list._listFound[index] = SW_TRUE;
        }
        else if ( reply._result == ServiceStoreResult::NotFound )
        {
            submitFireAndForget( CacheRequest::makeScoreRemove( LobbyListKey{ list._modeID }.view(), ServiceKeyUtil::makeHex64( lobbyID ) ) ); // 만료로 사라진 로비이다
        }
        if ( --list._remainingCount > 0 )
            return;
        PartyLobbyCompletion completion;
        completion._operation  = PartyLobbyOperation::LobbyList;
        completion._requestTag = list._requestTag;
        completion._result     = MatchmakingResult::Ok;
        for ( size_t found = 0; found < list._listLobby.size(); ++found )
        {
            if ( list._listFound[found] != SW_FALSE )
                completion._listLobby.push_back( std::move( list._listLobby[found] ) );
        }
        _mapListIDToList.erase( listIt );
        _completionBuffer.push( std::move( completion ) );
    }

    void PartyLobbyLogic::finishParty( const Request& request, MatchmakingServiceResult result, const PartySnapshot& party, AccountID removedID, uint64 brokenTicketID )
    {
        const CacheValue indexValue = CacheValue::makeID( request._partyID );
        if ( result == MatchmakingResult::Ok )
            refreshIndexTTL( party ); // 바꾸기는 모두 파티 기록의 수명을 늘린다 — 인덱스를 따로 두면 먼저 사라져 멤버가 파티에 든 채 찾지도 떠나지도 못한다
        switch ( request._operation )
        {
            case PartyLobbyOperation::PartyCreate:
            case PartyLobbyOperation::PartyAccept:
            {
                if ( result != MatchmakingResult::Ok )
                {
                    submitFireAndForget( CacheRequest::makeCompareAndErase( PartyAccountKey{ request._instigatorID }.view(), indexValue ) ); // 잡아 둔 인덱스를 되돌린다
                    break;
                }
                if ( request._operation == PartyLobbyOperation::PartyAccept )
                    submitFireAndForget( CacheRequest::makeErase( PartyInviteKey{ request._instigatorID, request._partyID }.view() ) );
                notifyParty( party, kInvalidAccountID ); // 만든 사람에게도 보낸다. 클라이언트의 "내 파티" 는 알림이 원본이기 때문이다
                break;
            }
            case PartyLobbyOperation::PartyInvite:
            {
                if ( result != MatchmakingResult::Ok || request._bBlockedByTarget != SW_FALSE )
                    break; // 막힌 초대는 Ok 로 답하되 초대 기록과 알림을 만들지 않는다(길드 · 거래 초대와 같다)
                submitFireAndForget( CacheRequest::makeSet( PartyInviteKey{ request._targetID, request._partyID }.view(), CacheValue::makeID( request._instigatorID ),
                                                            _policy._inviteTTL ) );
                PartyLobbyNotification notification;
                notification._listRecipientID.push_back( request._targetID );
                notification._pushType          = MatchmakingProtocol::Table::getPushTypeOf<MatchmakingPartyInvitePush>();
                notification._invite._partyID   = request._partyID;
                notification._invite._inviterID = request._instigatorID;
                _notificationBuffer.push( std::move( notification ) );
                break;
            }
            case PartyLobbyOperation::PartyLeave:
            case PartyLobbyOperation::PartyKick:
            {
                const bool bStaleLeaveIndex = result == MatchmakingResult::NotInParty && request._operation == PartyLobbyOperation::PartyLeave && party._listMemberID.empty();
                if ( bStaleLeaveIndex )
                {
                    // 인덱스만 남았다. 파티 기록이 만료된 것이며 인덱스를 지우면 떠난 것과 같다
                    submitFireAndForget( CacheRequest::makeCompareAndErase( PartyAccountKey{ request._instigatorID }.view(), indexValue ) );
                    result = MatchmakingResult::Ok;
                    break;
                }
                if ( result != MatchmakingResult::Ok )
                    break;
                submitFireAndForget( CacheRequest::makeCompareAndErase( PartyAccountKey{ removedID }.view(), indexValue ) );
                if ( brokenTicketID != 0 )
                    _brokenTicketBuffer.push( brokenTicketID );
                notifyParty( party, removedID );
                break;
            }
            case PartyLobbyOperation::PartySetTicket:
            {
                if ( result == MatchmakingResult::Ok )
                    notifyParty( party, kInvalidAccountID );
                if ( request._onPartyFound.isBound() )
                    request._onPartyFound( request._ticketID, result, party ); // 잡기의 결과다. 풀기는 기다리는 쪽이 없다
                return;                                                        // 완료는 없다
            }
            default:
            {
                break;
            }
        }
        completeParty( request, result, party );
    }

    void PartyLobbyLogic::finishLobby( const Request& request, MatchmakingServiceResult result, const LobbySnapshot& lobby, AccountID removedID, bool bErased )
    {
        // NotInLobby 인 떠나기(로비가 시한으로 사라졌거나 이미 빠졌다)도 계정은 그 로비에 없다. 표에 남기면 로그아웃 뒤에도 남고 다음 로비로 옮길 때 헛 떠나기를 또 보낸다.
        const bool      bLeft   = request._operation == PartyLobbyOperation::LobbyLeave && ( result == MatchmakingResult::Ok || result == MatchmakingResult::NotInLobby );
        const AccountID goneID  = bLeft ? request._instigatorID : removedID; // 내보낸 계정도 이 서버의 표에서 지운다
        const auto      lobbyIt = goneID != kInvalidAccountID ? _mapAccountToLobby.find( goneID ) : _mapAccountToLobby.end();
        if ( lobbyIt != _mapAccountToLobby.end() && lobbyIt->second == request._lobbyID )
            _mapAccountToLobby.erase( lobbyIt );
        if ( result == MatchmakingResult::Ok )
        {
            switch ( request._operation )
            {
                case PartyLobbyOperation::LobbyCreate:
                {
                    const LobbyListKey listKey{ lobby._modeID };
                    submitFireAndForget( CacheRequest::makeScoreSet( listKey.view(), ServiceKeyUtil::makeHex64( lobby._lobbyID ), lobby._created.count() ) );
                    moveAccountToLobby( request._instigatorID, lobby._lobbyID );
                    break;
                }
                case PartyLobbyOperation::LobbyJoin:
                {
                    moveAccountToLobby( request._instigatorID, lobby._lobbyID );
                    notifyLobby( lobby, kInvalidAccountID );
                    break;
                }
                case PartyLobbyOperation::LobbyLeave:
                {
                    if ( bErased )
                        submitFireAndForget( CacheRequest::makeScoreRemove( LobbyListKey{ lobby._modeID }.view(), ServiceKeyUtil::makeHex64( request._lobbyID ) ) );
                    notifyLobby( lobby, removedID );
                    break;
                }
                case PartyLobbyOperation::LobbyKick:
                case PartyLobbyOperation::LobbyVoteKick:
                {
                    notifyLobby( lobby, removedID, removedID != kInvalidAccountID ? request._kickReason : KickReason::None );
                    break;
                }
                case PartyLobbyOperation::LobbyStart:
                {
                    notifyLobby( lobby, kInvalidAccountID );
                    _lobbyStartBuffer.push( lobby );
                    break;
                }
                default:
                {
                    notifyLobby( lobby, kInvalidAccountID );
                    break;
                }
            }
            if ( bErased == false ) // 목록도 살아 있는 로비만큼만 유지한다
                submitFireAndForget( CacheRequest::makeExpire( LobbyListKey{ lobby._modeID }.view(), _policy._lobbyTTL ) );
        }
        if ( request._operation == PartyLobbyOperation::LobbyReopen )
            return; // 완료는 없다
        completeLobby( request, result, lobby );
    }

    void PartyLobbyLogic::moveAccountToLobby( AccountID accountID, uint64 lobbyID )
    {
        // 한 계정은 로비 하나에 든다(Steam 로비와 같다). 앞 로비에 남으면 준비하지 않는 유령 멤버가 되어 그 로비를 시작하지 못한다.
        const auto lobbyIt = _mapAccountToLobby.find( accountID );
        if ( lobbyIt != _mapAccountToLobby.end() && lobbyIt->second != lobbyID )
            leaveLobby( accountID, lobbyIt->second, 0 );
        _mapAccountToLobby[accountID] = lobbyID;
    }

    void PartyLobbyLogic::refreshIndexTTL( const PartySnapshot& party )
    {
        for ( const AccountID memberID : party._listMemberID )
        {
            submitFireAndForget( CacheRequest::makeExpire( PartyAccountKey{ memberID }.view(), _policy._partyTTL ) ); // 파티 기록과 함께 연장한다
        }
    }

    void PartyLobbyLogic::notifyParty( const PartySnapshot& party, AccountID removedID )
    {
        PartySnapshot removed;
        removed._partyID = party._partyID;
        PartyLobbyLogicInternal::pushNotifications<&PartyLobbyNotification::_party>( _notificationBuffer, MatchmakingProtocol::Table::getPushTypeOf<MatchmakingPartyPush>(), party, party._listMemberID, removedID, removed );
    }

    void PartyLobbyLogic::notifyLobby( const LobbySnapshot& lobby, AccountID removedID, KickReason removedReason )
    {
        vector<AccountID> listRecipientID;
        listRecipientID.reserve( lobby._listMember.size() );
        for ( const LobbyMember& member : lobby._listMember )
        {
            listRecipientID.push_back( member._accountID );
        }
        LobbySnapshot removed;
        removed._lobbyID       = lobby._lobbyID;
        removed._removedReason = removedReason;
        LobbySnapshot visible  = lobby;
        visible.clearServerData();
        PartyLobbyLogicInternal::pushNotifications<&PartyLobbyNotification::_lobby>( _notificationBuffer, MatchmakingProtocol::Table::getPushTypeOf<MatchmakingLobbyPush>(), visible, std::move( listRecipientID ), removedID, removed );
    }

    void PartyLobbyLogic::completeParty( const Request& request, MatchmakingServiceResult result, const PartySnapshot& party )
    {
        _completionBuffer.push( PartyLobbyLogicInternal::makeCompletion<&PartyLobbyCompletion::_party>( request, result, party ) );
    }

    void PartyLobbyLogic::completeLobby( const Request& request, MatchmakingServiceResult result, const LobbySnapshot& lobby )
    {
        PartyLobbyCompletion completion = PartyLobbyLogicInternal::makeCompletion<&PartyLobbyCompletion::_lobby>( request, result, lobby );
        completion._lobby.clearServerData();
        _completionBuffer.push( std::move( completion ) );
    }
} // namespace sw
