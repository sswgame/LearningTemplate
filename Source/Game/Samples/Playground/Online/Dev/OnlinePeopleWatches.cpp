/**
 * @file OnlinePeopleWatches.cpp
 * @brief 허브 사람들(친구 · 거래)의 개발 명령과 감시 값입니다. 규칙은 서버 키트(소셜 · 거래)가 정하고, 흐름(`PlaygroundOnlineFlow`)이 요청과 답을 잇습니다.
 * @details 시나리오: `game/playground/automation/online_people.scenario.xml`(거절 길), 두 계정의 친구 · 거래는 `game/playground/automation/netpair/people_first.scenario.xml` · `people_second`(`py -3 -m Scripts online-service-session people`).
 */
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Playground/Online/PlaygroundOnlineFlow.h"

namespace sw
{
    namespace
    {
        struct OnlinePeopleInternal
        {
            static constexpr const utf8* kNoGameReply = "playground.online: no Playground game instance";

            [[nodiscard]] static bool findParts( OnlineSessionSubsystem*& pOutSession, PlaygroundOnlineFlow*& pOutFlow )
            {
                pOutSession = game::findSubsystem<OnlineSessionSubsystem>();
                pOutFlow    = game::findSubsystem<PlaygroundOnlineFlow>();
                return pOutSession != nullptr && pOutFlow != nullptr;
            }

            static DevCommandResult runFriend( const vector<string>& listArgument )
            {
                if ( listArgument.empty() || listArgument.size() > 2 )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                PlaygroundOnlineFlow*   pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                if ( listArgument[0] == "request" && listArgument.size() == 2 )
                {
                    pFlow->requestFriend( *pSession, listArgument[1] );
                }
                else if ( listArgument[0] == "accept" && listArgument.size() == 1 )
                {
                    pFlow->requestAcceptFriends( *pSession );
                }
                else if ( listArgument[0] == "list" && listArgument.size() == 1 )
                {
                    if ( ( pFlow->getFriends().refresh() ) == false )
                        return DevCommandFailure::make( "playground.online.friend: the list is busy" );
                    return DevCommandReply::ok( "playground.online.friend: list sent" );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "playground.online.friend: sent" );
            }

            static DevCommandResult runTrade( const vector<string>& listArgument )
            {
                if ( listArgument.empty() || listArgument.size() > 2 )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                PlaygroundOnlineFlow*   pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                TradeClient&  trade   = pSession->get<TradeClient>();
                const uint64  tradeID = trade.getSnapshot()._tradeID;
                const string& verb    = listArgument[0];
                const bool    bAlone  = listArgument.size() == 1;
                int32         amount  = 0;
                if ( verb == "invite" && bAlone == false )
                {
                    (void)trade.invite( listArgument[1] );
                }
                else if ( verb == "accept" && bAlone )
                {
                    (void)trade.respond( tradeID, true );
                }
                else if ( verb == "offer" && bAlone == false && StringUtil::parseInt( listArgument[1], amount ) && amount >= 0 )
                {
                    const string&    currency = pSession->getGameSettings()._onlineSoftCurrency;
                    vector<TradeLeg> listLeg;
                    if ( amount > 0 && PlaygroundOnlineFlow::requireSetting( currency, "onlineSoftCurrency" ) == false )
                        return DevCommandFailure::invalidArguments();
                    if ( amount > 0 )
                        listLeg.push_back( TradeLeg{ LedgerAssetID::parseOrEmpty( currency ), amount } ); // 규칙 밖 설정은 서버가 거절한다
                    (void)trade.setOffer( tradeID, listLeg );
                }
                else if ( verb == "lock" && bAlone )
                {
                    (void)trade.lock( tradeID );
                }
                else if ( verb == "confirm" && bAlone )
                {
                    (void)trade.confirm( tradeID );
                }
                else if ( verb == "cancel" && bAlone )
                {
                    (void)trade.cancel( tradeID );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "playground.online.trade: sent" );
            }

            /** @brief 흐름에서 감시 값 하나를 읽습니다. */
            template <typename TRead>
            [[nodiscard]] static bool tryGetFlow( float64& outValue, TRead read )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                PlaygroundOnlineFlow*   pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return false;
                outValue = static_cast<float64>( read( *pSession, *pFlow ) );
                return true;
            }

            [[nodiscard]] static bool tryGetFriendCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& /*session*/, PlaygroundOnlineFlow& flow )
                { return flow.getFriends().getEntries().size(); } );
            }

            [[nodiscard]] static bool tryGetRefusedCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& /*session*/, PlaygroundOnlineFlow& flow )
                { return flow.getPeopleRefusedCount(); } );
            }

            [[nodiscard]] static bool tryGetTradeSettledCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& /*session*/, PlaygroundOnlineFlow& flow )
                { return flow.getTradeSettledCount(); } );
            }

            [[nodiscard]] static bool tryGetFriendPendingCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& /*session*/, PlaygroundOnlineFlow& flow )
                { return flow.getFriends().getPendingRequestCount(); } );
            }

            /** @brief 거래 한쪽이 내놓은 금화입니다. 거래가 없으면 값이 없습니다. */
            [[nodiscard]] static bool tryGetOfferedGold( bool bOwnSide, float64& outValue )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                PlaygroundOnlineFlow*   pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return false;
                const TradeSnapshot&  snapshot  = pSession->get<TradeClient>().getSnapshot();
                const optional<int32> sideIndex = snapshot.findSideIndex( pSession->get<AccountClient>().getIdentity()._accountID );
                if ( sideIndex.has_value() == false )
                    return false;
                const string& currency = pSession->getGameSettings()._onlineSoftCurrency;
                int64         gold     = 0;
                for ( const TradeLeg& leg : snapshot._arrSide[bOwnSide ? *sideIndex : 1 - *sideIndex]._listLeg )
                {
                    if ( leg._assetID.getText() == currency )
                        gold += leg._amount;
                }
                outValue = static_cast<float64>( gold );
                return true;
            }

            [[nodiscard]] static bool tryGetOwnOffer( const GameObjectManager* /*pManager*/, float64& outValue ) { return tryGetOfferedGold( true, outValue ); }
            [[nodiscard]] static bool tryGetPeerOffer( const GameObjectManager* /*pManager*/, float64& outValue ) { return tryGetOfferedGold( false, outValue ); }

            [[nodiscard]] static bool tryGetTradeLockedCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& session, PlaygroundOnlineFlow& /*flow*/ )
                {
                    const TradeSnapshot& snapshot = session.get<TradeClient>().getSnapshot();
                    return static_cast<int32>( snapshot._arrSide[0]._bLocked ) + static_cast<int32>( snapshot._arrSide[1]._bLocked );
                } );
            }

            [[nodiscard]] static bool tryGetTradeState( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                const TradeSnapshot& snapshot = pSession->get<TradeClient>().getSnapshot();
                if ( snapshot._tradeID == 0 )
                    outValue.setText( "none" );
                else
                    outValue.setEnum( snapshot._state );
                return true;
            }

            [[nodiscard]] static bool tryGetTradeRefusal( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const PlaygroundOnlineFlow* const pFlow = game::findSubsystem<PlaygroundOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                const TradeServiceResult& refusal = pFlow->getLastTradeRefusal();
                if ( refusal.isFailed() )
                    outValue.setText( OnlineError::getName( refusal._errorCode ) );
                else
                    outValue.setEnum( refusal._result );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( PlaygroundOnlineFriend, "playground.online.friend", "playground.online.friend request <display name> | accept | list", "Ask a player to be a friend, accept every incoming request, or refresh the friend list",
                    &OnlinePeopleInternal::runFriend );
    SW_DEV_COMMAND( PlaygroundOnlineTrade, "playground.online.trade", "playground.online.trade invite <display name> | accept | offer <gold> | lock | confirm | cancel", "Run one step of a gold trade with a player who is online",
                    &OnlinePeopleInternal::runTrade );

    SW_AUTOMATION_WATCH( playgroundFriendCount, "Playground.FriendCount", "Friends in the friend list model", &OnlinePeopleInternal::tryGetFriendCount, Simulation );
    SW_AUTOMATION_WATCH( playgroundFriendPendingCount, "Playground.FriendPendingCount", "Incoming friend requests in the friend list model", &OnlinePeopleInternal::tryGetFriendPendingCount, Simulation );
    SW_AUTOMATION_WATCH( playgroundTradeOwnOffer, "Playground.TradeOwnOffer", "Gold this player offers in the trade (no value without a trade)", &OnlinePeopleInternal::tryGetOwnOffer, Simulation );
    SW_AUTOMATION_WATCH( playgroundTradePeerOffer, "Playground.TradePeerOffer", "Gold the other player offers in the trade (no value without a trade)", &OnlinePeopleInternal::tryGetPeerOffer, Simulation );
    SW_AUTOMATION_WATCH( playgroundTradeLockedCount, "Playground.TradeLockedCount", "Sides of the trade that locked their offer (0 to 2)", &OnlinePeopleInternal::tryGetTradeLockedCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( playgroundTradeState, "Playground.TradeState", "State of the last trade the server sent (none, Invited, Open, Settled, Failed, Cancelled)", &OnlinePeopleInternal::tryGetTradeState, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( playgroundTradeRefusal, "Playground.TradeRefusal", "Result of the last refused trade call: a TradeResult name or an OnlineError name (Ok before one)", &OnlinePeopleInternal::tryGetTradeRefusal, false, false, Simulation );
    SW_AUTOMATION_WATCH( playgroundPeopleRefusedCount, "Playground.PeopleRefusedCount", "Friend requests and trade calls the server refused", &OnlinePeopleInternal::tryGetRefusedCount, Simulation );
    SW_AUTOMATION_WATCH( playgroundTradeSettledCount, "Playground.TradeSettledCount", "Trades the server has settled for this player", &OnlinePeopleInternal::tryGetTradeSettledCount, Simulation );
} // namespace sw
