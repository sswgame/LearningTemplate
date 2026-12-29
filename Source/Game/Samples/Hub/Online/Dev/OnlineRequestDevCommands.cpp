/**
 * @file OnlineRequestDevCommands.cpp
 * @brief 화면이 아직 부르지 않는 온라인 요청(채팅 · 친구 관리 · 게스트 · 우편 관리 · 파티 · 순위표 상세)의 개발 명령과 감시 값입니다. 판정은 서버 키트가 하고 여기는 요청을 보내고 답을 듭니다.
 * @details 시나리오: `testbed/online_account` · `online_guild_roles` · `online_mail_manage` · `online_queue_leave`, 두 프로세스는 `testbed/net_pair/chat_*` · `friend_manage_*` · `party_*`(`online-service-session chat · friends · party`),
 *          순위표 상세는 `net_pair/match_round_trip` 이다. 답은 요청을 보낼 때 "pending" 으로 되돌려 앞 요청의 답을 새 답으로 읽지 않게 한다.
 */
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/SecureRandom.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatClient.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingClient.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Samples/Hub/Online/Dev/HubOnlineDevContext.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 개발 명령이 받은 답과 알림입니다. 게임 스레드에서만 씁니다. */
        struct OnlineRequestState
        {
            ConsumerToken           _chatToken{};
            ConsumerToken           _partyToken{};
            ConsumerToken           _inviteToken{};
            ChatMessage             _lastChat{}; ///< 남이 보낸 마지막 메시지
            PartySnapshot           _party{};
            PartyInvite             _invite{};
            string                  _chatResult{ "none" };
            string                  _peerResult{ "none" };
            string                  _mailResult{ "none" };
            string                  _partyResult{ "none" };
            string                  _boardResult{ "none" };
            vector<LeaderboardStat> _stats{};
            AccountID               _peerID{ kInvalidAccountID }; ///< 마지막으로 관계를 바꾼 상대(막음 풀기가 쓴다)
            int32                   _chatCount{ 0 };              ///< 남이 보내 이 클라이언트가 받은 메시지 수
            int32                   _historyCount{ 0 };
            int32                   _blockedCount{ 0 };
            int32                   _aroundCount{ 0 };
            int32                   _ownRank{ 0 };
            int32                   _achievementCount{ 0 };
        };

        struct OnlineRequestDevCommandsInternal
        {
            static constexpr int32       kMaxMailIndex  = 99;
            static constexpr int32       kHistoryCount  = 20;
            static constexpr int32       kMaxSeasonID   = 1000000;
            static constexpr const utf8* kPendingResult = "pending";

            static inline OnlineRequestState s_state{};

            template <typename TResultEnum>
            static string makeResultText( uint16 errorCode, TResultEnum result )
            {
                return errorCode != OnlineError::kOk ? OnlineError::getName( errorCode ) : getEnumName( result );
            }

            template <typename TReply, string OnlineRequestState::* Slot>
            static void onReply( const OnlineResult<TReply>& result )
            {
                s_state.*Slot = makeResultText( result._errorCode, result._reply._result );
            }

            /** @brief 채널에 들어가기 · 말하기의 답입니다. 두 프로세스 실행기가 이 로그를 보고 상대를 움직인다(서로의 화면은 볼 수 없다). */
            template <typename TReply>
            static void onChatStep( const OnlineResult<TReply>& result )
            {
                onReply<TReply, &OnlineRequestState::_chatResult>( result );
                SW_LOG_INFO_ID( "Hub.ChatStepAnswered", "[Hub] 채팅 요청의 답: %#", s_state._chatResult.c_str() );
            }

            /** @brief 요청을 보내고 답을 @p Function 이 받게 합니다. 답이 올 때까지 @p Slot 은 "pending" 입니다. */
            template <typename TKey, string OnlineRequestState::* Slot, auto Function, typename TClient>
            static void send( TClient& client, const typename TClient::template MethodOf<TKey>::Request& request )
            {
                using Reply   = OnlineReplyDelegate<typename TClient::template MethodOf<TKey>::Reply>;
                s_state.*Slot = kPendingResult;
                (void)client.template call<TKey>( request, SW_DELEGATE_FUNCTION( Reply, Function ) );
            }
            /** @brief 요청을 보내고 답의 결과 이름을 @p Slot 에 적게 합니다. */
            template <typename TKey, string OnlineRequestState::* Slot, typename TClient>
            static void send( TClient& client, const typename TClient::template MethodOf<TKey>::Request& request )
            {
                send<TKey, Slot, &onReply<typename TClient::template MethodOf<TKey>::Reply, Slot>>( client, request );
            }

            static AccountID getOwnID( const OnlineSessionSubsystem& session ) { return session.get<AccountClient>().getIdentity()._accountID; }

            /** @brief 받은 채팅과 파티 알림을 꺼냅니다. 명령과 감시 값이 읽기 전에 부릅니다. */
            static void pollNotifications( OnlineSessionSubsystem& session )
            {
                const AccountID ownID = getOwnID( session );
                ChatClient&     chat  = session.get<ChatClient>();
                if ( chat.makeMessagePoller().claim( s_state._chatToken ) )
                {
                    vector<ChatMessage> messages;
                    chat.makeMessagePoller().takeAll( s_state._chatToken, messages );
                    for ( ChatMessage& message : messages )
                    {
                        if ( message._senderID == ownID )
                            continue; // 자기 말도 채널 알림으로 온다
                        s_state._lastChat = std::move( message );
                        ++s_state._chatCount;
                    }
                }
                MatchmakingClient& matchmaking = session.get<MatchmakingClient>();
                if ( matchmaking.makePartyPoller().claim( s_state._partyToken ) )
                {
                    vector<PartySnapshot> parties;
                    matchmaking.makePartyPoller().takeAll( s_state._partyToken, parties );
                    if ( parties.empty() == false )
                        s_state._party = std::move( parties.back() );
                }
                if ( matchmaking.makeInvitePoller().claim( s_state._inviteToken ) )
                {
                    vector<PartyInvite> invites;
                    matchmaking.makeInvitePoller().takeAll( s_state._inviteToken, invites );
                    if ( invites.empty() == false )
                        s_state._invite = invites.back();
                }
            }

            /** @brief 세션과 흐름을 찾고 쌓인 알림을 꺼냅니다. 게임이 없으면 false 입니다. */
            [[nodiscard]] static bool tryBegin( OnlineSessionSubsystem*& pOutSession, HubOnlineFlow*& pOutFlow )
            {
                if ( HubOnlineDevContext::tryGetContext( pOutSession, pOutFlow ) == false )
                    return false;
                pollNotifications( *pOutSession );
                return true;
            }

            /** @brief 개발 명령의 상대입니다 — 첫 친구, 없으면 마지막으로 말한 사람, 그것도 없으면 마지막으로 관계를 바꾼 계정입니다. */
            static AccountID findPeer( const HubOnlineFlow& flow )
            {
                const vector<SocialPresence>& friends = flow.getFriends().getEntries();
                if ( friends.empty() == false )
                    return friends.front()._accountID;
                return s_state._lastChat._senderID != kInvalidAccountID ? s_state._lastChat._senderID : s_state._peerID;
            }

            static DevCommandResult runChat( const vector<string>& arguments )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                ChatClient&   client = pSession->get<ChatClient>();
                const string& verb   = arguments[0];
                const bool    bPair  = arguments.size() == 2;
                if ( verb == "join" && bPair )
                {
                    send<ChatJoinMethod, &OnlineRequestState::_chatResult, &onChatStep<ChatResultReply>>( client, ChatChannelRequest{ arguments[1] } );
                }
                else if ( verb == "say" && arguments.size() == 3 )
                {
                    send<ChatSendMethod, &OnlineRequestState::_chatResult, &onChatStep<ChatSendReply>>( client, ChatSendRequest{ arguments[1], arguments[2] } );
                }
                else if ( verb == "whisper" && bPair )
                {
                    const AccountID peerID = findPeer( *pFlow );
                    if ( peerID == kInvalidAccountID )
                        return DevCommandFailure::make( "hub.online.talk: 말을 걸 상대를 모른다(친구나 받은 메시지가 없다)" );
                    send<ChatWhisperMethod, &OnlineRequestState::_chatResult>( client, ChatWhisperRequest{ peerID, arguments[1] } );
                }
                else if ( verb == "history" && bPair )
                {
                    ChatHistoryRequest request;
                    request._channelID    = arguments[1];
                    request._maxCount     = kHistoryCount;
                    s_state._historyCount = 0;
                    send<ChatHistoryMethod, &OnlineRequestState::_chatResult, &onHistory>( client, request );
                }
                else if ( verb == "report" && bPair )
                {
                    if ( s_state._lastChat._sequence == 0 )
                        return DevCommandFailure::make( "hub.online.talk: 신고할 받은 메시지가 없다" );
                    ChatReportRequest request;
                    request._channelID = s_state._lastChat._channelID;
                    request._reason    = arguments[1];
                    request._sent      = s_state._lastChat._sent;
                    request._serverID  = s_state._lastChat._serverID;
                    request._sequence  = s_state._lastChat._sequence;
                    send<ChatReportMethod, &OnlineRequestState::_chatResult>( client, request );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "hub.online.talk: sent" );
            }

            static void onHistory( const OnlineResult<ChatHistoryReply>& result )
            {
                onReply<ChatHistoryReply, &OnlineRequestState::_chatResult>( result );
                s_state._historyCount = static_cast<int32>( result._reply._histories.size() );
            }

            static DevCommandResult runPeer( const vector<string>& arguments )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                SocialClient& client = pSession->get<SocialClient>();
                const string& verb   = arguments[0];
                if ( verb == "presence" && arguments.size() == 2 )
                {
                    send<SocialSetPresenceMethod, &OnlineRequestState::_peerResult>( client, SocialPresenceRequest{ arguments[1], SocialPresenceStatus::InGame } );
                    return DevCommandReply::ok( "hub.online.peer: sent" );
                }
                if ( arguments.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                if ( verb == "list" )
                {
                    send<SocialListLinksMethod, &OnlineRequestState::_peerResult, &onLinks>( client, OnlineNoBody{} );
                    return DevCommandReply::ok( "hub.online.peer: sent" );
                }
                const AccountID peerID = verb == "unblock" ? s_state._peerID : findPeer( *pFlow );
                if ( peerID == kInvalidAccountID )
                    return DevCommandFailure::make( "hub.online.peer: 상대를 모른다(친구나 받은 메시지가 없다)" );
                s_state._peerID = peerID;
                const SocialAccountRequest request{ peerID };
                if ( verb == "remove" )
                    send<SocialRemoveFriendMethod, &OnlineRequestState::_peerResult>( client, request );
                else if ( verb == "block" )
                    send<SocialBlockMethod, &OnlineRequestState::_peerResult>( client, request );
                else if ( verb == "unblock" )
                    send<SocialUnblockMethod, &OnlineRequestState::_peerResult>( client, request );
                else
                    return DevCommandFailure::invalidArguments();
                return DevCommandReply::ok( "hub.online.peer: sent" );
            }

            static void onLinks( const OnlineResult<SocialLinksReply>& result )
            {
                s_state._peerResult = result.isOk() ? "Ok" : OnlineError::getName( result._errorCode );
                if ( result.isOk() )
                    s_state._blockedCount = VectorUtil::countBy<&SocialLink::_state>( result._reply._links, SocialLinkState::Blocked );
                SW_LOG_INFO_ID( "Hub.PeerLinks", "[Hub] 관계 목록의 답: %#, 막은 사람 %#", s_state._peerResult.c_str(), s_state._blockedCount );
            }

            static DevCommandResult runGuest( const vector<string>& /*arguments*/ )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                // 장치 비밀을 저장하지 않는다 — 부를 때마다 새 장치의 게스트다
                uint8 deviceSecrets[LoginConstant::kDeviceSecretSize];
                SecureRandom::fill( deviceSecrets, sizeof( deviceSecrets ) );
                (void)pSession->get<AccountClient>().guestLogin( deviceSecrets );
                return DevCommandReply::ok( "hub.online.guest: sent" );
            }

            static DevCommandResult runLinkCredential( const vector<string>& arguments )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                (void)pSession->get<AccountClient>().linkCredential( arguments[0], arguments[1] );
                return DevCommandReply::ok( "hub.online.linkname: sent" );
            }

            static DevCommandResult runDeletion( const vector<string>& arguments )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                if ( arguments[0] == "request" && arguments.size() == 2 )
                    (void)pSession->get<AccountClient>().requestDeletion( arguments[1] );
                else if ( arguments[0] == "cancel" && arguments.size() == 1 )
                    (void)pSession->get<AccountClient>().cancelDeletion();
                else
                    return DevCommandFailure::invalidArguments();
                return DevCommandReply::ok( "hub.online.deletion: sent" );
            }

            static DevCommandResult runMail( const vector<string>& arguments )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                MailboxClient&          client = pSession->get<MailboxClient>();
                const vector<MailView>& mails  = client.getMails();
                int32                   index  = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( arguments[1], 0, kMaxMailIndex, index ) == false )
                    return DevCommandFailure::invalidArguments();
                if ( static_cast<size_t>( index ) >= mails.size() )
                    return DevCommandFailure::make( "hub.online.mail: 받은 목록에 그 차례의 우편이 없다(hub.online.listmail 먼저)" );
                const MailView&          mail = mails[static_cast<size_t>( index )];
                const MailboxMailRequest request{ mail._mailKey, mail._type };
                if ( arguments[0] == "read" )
                    send<MailboxMarkReadMethod, &OnlineRequestState::_mailResult>( client, request );
                else if ( arguments[0] == "delete" )
                    send<MailboxDeleteMethod, &OnlineRequestState::_mailResult>( client, request );
                else
                    return DevCommandFailure::invalidArguments();
                return DevCommandReply::ok( "hub.online.mail: sent" );
            }

            static void onParty( const OnlineResult<MatchmakingPartyReply>& result )
            {
                s_state._partyResult = makeResultText( result._errorCode, result._reply._result );
                if ( result.isOk() && result._reply._result == MatchmakingResult::Ok )
                    s_state._party = result._reply._party;
            }

            static DevCommandResult runParty( const vector<string>& arguments )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                MatchmakingClient& client = pSession->get<MatchmakingClient>();
                const string&      verb   = arguments[0];
                if ( verb == "queue" && arguments.size() == 2 )
                {
                    MatchmakingModeRequest request;
                    request._modeID = arguments[1];
                    request._region = pSession->getGameSettings()._onlineRegion;
                    send<MatchmakingQueueJoinMethod, &OnlineRequestState::_partyResult>( client, request );
                    return DevCommandReply::ok( "hub.online.party: sent" );
                }
                if ( verb == "kick" && arguments.size() == 2 )
                {
                    int32 member = 0;
                    if ( DevCommandRegistrySubsystem::readIntArgument( arguments[1], 0, kMaxMailIndex, member ) == false )
                        return DevCommandFailure::invalidArguments();
                    if ( static_cast<size_t>( member ) >= s_state._party._memberIDs.size() )
                        return DevCommandFailure::make( "hub.online.party: 그 차례의 파티원이 없다" );
                    send<MatchmakingPartyKickMethod, &OnlineRequestState::_partyResult, &onParty>( client, MatchmakingIDRequest{ s_state._party._memberIDs[static_cast<size_t>( member )] } );
                    return DevCommandReply::ok( "hub.online.party: sent" );
                }
                if ( arguments.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                if ( verb == "create" )
                    send<MatchmakingPartyCreateMethod, &OnlineRequestState::_partyResult, &onParty>( client, OnlineNoBody{} );
                else if ( verb == "invite" )
                    send<MatchmakingPartyInviteMethod, &OnlineRequestState::_partyResult, &onParty>( client, MatchmakingIDRequest{ findPeer( *pFlow ) } );
                else if ( verb == "accept" )
                    send<MatchmakingPartyAcceptMethod, &OnlineRequestState::_partyResult, &onParty>( client, MatchmakingIDRequest{ s_state._invite._partyID } );
                else if ( verb == "unqueue" )
                    send<MatchmakingQueueLeaveMethod, &OnlineRequestState::_partyResult>( client, OnlineNoBody{} );
                else
                    return DevCommandFailure::invalidArguments();
                return DevCommandReply::ok( "hub.online.party: sent" );
            }

            static void onAround( const OnlineResult<LeaderboardEntriesReply>& result )
            {
                onReply<LeaderboardEntriesReply, &OnlineRequestState::_boardResult>( result );
                s_state._aroundCount                         = static_cast<int32>( result._reply._entries.size() );
                s_state._ownRank                             = 0;
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                const LeaderboardEntry* const       pOwn     = pSession != nullptr ? VectorUtil::findBy<&LeaderboardEntry::_accountID>( result._reply._entries, getOwnID( *pSession ) ) : nullptr;
                if ( pOwn != nullptr )
                    s_state._ownRank = pOwn->_rank;
            }

            static void onStats( const OnlineResult<LeaderboardStatsReply>& result )
            {
                s_state._boardResult = result.isOk() ? "Ok" : OnlineError::getName( result._errorCode );
                s_state._stats       = result._reply._stats;
            }

            static void onAchievements( const OnlineResult<LeaderboardAchievementsReply>& result )
            {
                s_state._boardResult      = result.isOk() ? "Ok" : OnlineError::getName( result._errorCode );
                s_state._achievementCount = static_cast<int32>( result._reply._achievements.size() );
            }

            static DevCommandResult runBoard( const vector<string>& arguments )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                LeaderboardClient& client   = pSession->get<LeaderboardClient>();
                const string&      verb     = arguments[0];
                const bool         bHasText = arguments.size() == 3;
                int32              number   = 0;
                if ( verb == "around" && bHasText )
                {
                    if ( DevCommandRegistrySubsystem::readIntArgument( arguments[2], 0, LeaderboardLimit::kMaxPage, number ) == false )
                        return DevCommandFailure::invalidArguments();
                    send<LeaderboardGetAroundMethod, &OnlineRequestState::_boardResult, &onAround>( client, LeaderboardAroundRequest{ arguments[1], number } );
                }
                else if ( verb == "season" && bHasText )
                {
                    if ( DevCommandRegistrySubsystem::readIntArgument( arguments[2], 1, kMaxSeasonID, number ) == false )
                        return DevCommandFailure::invalidArguments();
                    send<LeaderboardGetSeasonResultMethod, &OnlineRequestState::_boardResult>( client, LeaderboardSeasonRequest{ arguments[1], static_cast<uint32>( number ) } );
                }
                else if ( verb == "stats" && arguments.size() == 1 )
                {
                    send<LeaderboardGetStatsMethod, &OnlineRequestState::_boardResult, &onStats>( client, LeaderboardListPageRequest{} );
                }
                else if ( verb == "achievements" && arguments.size() == 1 )
                {
                    send<LeaderboardGetAchievementsMethod, &OnlineRequestState::_boardResult, &onAchievements>( client, LeaderboardListPageRequest{} );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "hub.online.board: sent" );
            }

            /** @brief 쌓인 알림을 꺼낸 뒤 상태의 수 @p Member 를 읽습니다. */
            template <int32 OnlineRequestState::* Member>
            [[nodiscard]] static bool readCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return false;
                outValue = static_cast<float64>( s_state.*Member );
                return true;
            }

            /** @brief 마지막 요청의 결과 이름입니다. 보내기 전에는 "none", 답을 기다리는 동안은 "pending" 입니다. */
            template <string OnlineRequestState::* Member>
            [[nodiscard]] static bool readResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                outValue.setText( s_state.*Member );
                return true;
            }

            [[nodiscard]] static bool readChatText( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return false;
                outValue.setText( s_state._lastChat._text );
                return true;
            }

            [[nodiscard]] static bool readPartyMembers( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return false;
                outValue = static_cast<float64>( s_state._party._memberIDs.size() );
                return true;
            }

            [[nodiscard]] static bool readPartyQueued( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return false;
                outValue = s_state._party._queuedTicketID != 0 ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readPartyInvited( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( tryBegin( pSession, pFlow ) == false )
                    return false;
                outValue = s_state._invite._partyID != 0 ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readFriendOnline( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue = static_cast<float64>( ContainerUtil::countIf( pFlow->getFriends().getEntries(), []( const SocialPresence& presence )
                { return presence._status != SocialPresenceStatus::Offline; } ) );
                return true;
            }

            [[nodiscard]] static bool readFriendActivity( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                const vector<SocialPresence>& friends = pFlow->getFriends().getEntries();
                outValue.setText( friends.empty() ? string_view{ "none" } : string_view{ friends.front()._activity } );
                return true;
            }

            /** @brief 이름이 `query._key` 인 내 통계입니다. 받은 목록에 없으면 0 입니다. */
            [[nodiscard]] static bool readStat( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const LeaderboardStat* const pStat = VectorUtil::findBy<&LeaderboardStat::_name>( s_state._stats, query._key );
                outValue.setNumber( pStat != nullptr ? static_cast<float64>( pStat->_value ) : 0.0 );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineTalk, "hub.online.talk", "hub.online.talk join <channel> | say <channel> <text> | whisper <text> | history <channel> | report <reason>",
                    "Join a chat channel, talk in it, whisper to the peer, read the history or report the last received message", &OnlineRequestDevCommandsInternal::runChat );
    SW_DEV_COMMAND( HubOnlinePeer, "hub.online.peer", "hub.online.peer list | remove | block | unblock | presence <activity>", "Remove or block the first friend (or the last player who talked), or set the own activity",
                    &OnlineRequestDevCommandsInternal::runPeer );
    SW_DEV_COMMAND( HubOnlineGuest, "hub.online.guest", "hub.online.guest", "Log in as a new guest device", &OnlineRequestDevCommandsInternal::runGuest );
    SW_DEV_COMMAND( HubOnlineLinkName, "hub.online.linkname", "hub.online.linkname <name> <password>", "Give the guest account a login name", &OnlineRequestDevCommandsInternal::runLinkCredential );
    SW_DEV_COMMAND( HubOnlineDeletion, "hub.online.deletion", "hub.online.deletion request <password> | cancel", "Schedule the deletion of this account or cancel it", &OnlineRequestDevCommandsInternal::runDeletion );
    SW_DEV_COMMAND( HubOnlineMail, "hub.online.mail", "hub.online.mail read|delete <index>", "Mark a mail of the cached list as read, or delete it", &OnlineRequestDevCommandsInternal::runMail );
    SW_DEV_COMMAND( HubOnlineParty, "hub.online.party", "hub.online.party create | invite | accept | kick <member> | queue <mode> | unqueue", "Form a party with the peer and queue it for a match mode",
                    &OnlineRequestDevCommandsInternal::runParty );
    SW_DEV_COMMAND( HubOnlineBoard, "hub.online.board", "hub.online.board around <board> <radius> | season <board> <season> | stats | achievements", "Ask the leaderboard kit for the entries around this player, a season result, the own stats or achievements",
                    &OnlineRequestDevCommandsInternal::runBoard );

    SW_AUTOMATION_WATCH( hubChatMessageCount, "Hub.ChatMessageCount", "Chat messages received from other players", &OnlineRequestDevCommandsInternal::readCount<&OnlineRequestState::_chatCount>, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubChatLastText, "Hub.ChatLastText", "Text of the last chat message from another player", &OnlineRequestDevCommandsInternal::readChatText, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubChatResult, "Hub.ChatResult", "Result of the last hub.online.talk request (pending until answered)", &OnlineRequestDevCommandsInternal::readResult<&OnlineRequestState::_chatResult>, false, false, Simulation );
    SW_AUTOMATION_WATCH( hubChatHistoryCount, "Hub.ChatHistoryCount", "Messages in the last chat history reply", &OnlineRequestDevCommandsInternal::readCount<&OnlineRequestState::_historyCount>, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubPeerResult, "Hub.PeerResult", "Result of the last hub.online.peer request (pending until answered)", &OnlineRequestDevCommandsInternal::readResult<&OnlineRequestState::_peerResult>, false, false, Simulation );
    SW_AUTOMATION_WATCH( hubBlockedCount, "Hub.BlockedCount", "Blocked players in the last link list", &OnlineRequestDevCommandsInternal::readCount<&OnlineRequestState::_blockedCount>, Simulation );
    SW_AUTOMATION_WATCH( hubFriendOnlineCount, "Hub.FriendOnlineCount", "Friends who are not offline", &OnlineRequestDevCommandsInternal::readFriendOnline, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubFriendActivity, "Hub.FriendActivity", "Activity text of the first friend (none without one)", &OnlineRequestDevCommandsInternal::readFriendActivity, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubOnlineMailResult, "Hub.OnlineMailResult", "Result of the last hub.online.mail request (pending until answered)", &OnlineRequestDevCommandsInternal::readResult<&OnlineRequestState::_mailResult>, false, false, Simulation );
    SW_AUTOMATION_WATCH( hubPartyMemberCount, "Hub.PartyMemberCount", "Members of the own party (0 without one)", &OnlineRequestDevCommandsInternal::readPartyMembers, Simulation );
    SW_AUTOMATION_WATCH( hubPartyQueued, "Hub.PartyQueued", "1 while the own party waits in a match queue", &OnlineRequestDevCommandsInternal::readPartyQueued, Simulation );
    SW_AUTOMATION_WATCH( hubPartyInvited, "Hub.PartyInvited", "1 once a party invite arrived", &OnlineRequestDevCommandsInternal::readPartyInvited, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubPartyResult, "Hub.PartyResult", "Result of the last hub.online.party request (pending until answered)", &OnlineRequestDevCommandsInternal::readResult<&OnlineRequestState::_partyResult>, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubBoardResult, "Hub.OnlineBoardResult", "Result of the last hub.online.board request (pending until answered)", &OnlineRequestDevCommandsInternal::readResult<&OnlineRequestState::_boardResult>, false, false, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineAroundCount, "Hub.OnlineAroundCount", "Entries in the last around list", &OnlineRequestDevCommandsInternal::readCount<&OnlineRequestState::_aroundCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineOwnRank, "Hub.OnlineOwnRank", "Own rank in the last around list (0 when absent)", &OnlineRequestDevCommandsInternal::readCount<&OnlineRequestState::_ownRank>, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubOnlineStat, "Hub.OnlineStat", "Own stat named key in the last stat list (0 when absent)", &OnlineRequestDevCommandsInternal::readStat, false, true, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineAchievementCount, "Hub.OnlineAchievementCount", "Unlocked achievements in the last list", &OnlineRequestDevCommandsInternal::readCount<&OnlineRequestState::_achievementCount>, Simulation );
} // namespace sw
