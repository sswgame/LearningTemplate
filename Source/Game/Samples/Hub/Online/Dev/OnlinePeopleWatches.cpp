/**
 * @file OnlinePeopleWatches.cpp
 * @brief 허브 사람들(친구 · 거래 · 로비)의 개발 명령과 감시 값입니다. 규칙은 서버 키트(소셜 · 거래 · 매칭)가 정하고, 흐름(`HubOnlineFlow`)이 요청과 답을 잇습니다. 로비 시나리오는 `net_pair/lobby_owner` · `lobby_voter` · `lobby_target`(`online-service-session lobby`).
 * @details 시나리오: `dev/automation/testbed/online_people.scenario.xml`(거절 길), 두 계정의 친구 · 거래는 `dev/automation/testbed/net_pair/people_first.scenario.xml` · `people_second`(`py -3 -m Scripts online-service-session people`).
 */
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatLog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/StorePurchaseFlow.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Samples/Hub/Online/Dev/HubOnlineDevParts.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 스토어 화면을 여는 데까지만 세는 다리입니다(실제 결제 없음). */
        class CountingBillingBridge final : public IStoreBillingBridge
        {
        public:
            int32 _openedCount{ 0 };

            const utf8* getStoreName() const override { return "dev"; }
            bool        beginPurchase( const StoreBillingRequest& /*request*/ ) override
            {
                ++_openedCount;
                return true;
            }
            void pollResults( vector<StoreBillingResult>& /*outListResult*/ ) override {}
            void finishPurchase( string_view /*receiptPayload*/ ) override {}
        };

        struct OnlinePeopleInternal
        {
            static inline CountingBillingBridge s_billing{};
            static inline uint16                s_chatErrorCode{ OnlineError::kOk };

            static DevCommandResult runStorePurchase( const vector<string>& listArgument )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevParts::tryFindParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevParts::kNoGameReply );
                const DataPath& offerCatalog = pSession->getGameSettings()._onlineOfferCatalog;
                if ( offerCatalog.isSet() == false )
                    return DevCommandFailure::make( "hub.online.storepurchase: no offer catalog setting" );
                const shared_ptr<const OfferCatalog> pOffers = SharedAssetCache<OfferCatalog>::acquire( offerCatalog.get() ).snapshot();
                if ( pOffers == nullptr )
                    return DevCommandFailure::make( "hub.online.storepurchase: offer catalog is not loaded" );
                // shortcut: 흐름이 명령 하나만 살아 "앞 결제 열림" 이 남지 않는다. 화면의 흐름이 막는 것은 단위 테스트가 본다
                StorePurchaseFlow purchase( s_billing, pSession->get<EconomyClient>(), *pOffers, StorePurchaseFlow::ReportDelegate{} );
                if ( purchase.begin( pSession->get<AccountClient>().getIdentity()._accountID, listArgument[0] ) == false )
                    return DevCommandFailure::make( "hub.online.storepurchase: refused" );
                return DevCommandReply::ok( "hub.online.storepurchase: opened" );
            }

            /** @brief 서버에 붙지 않은 채팅 기록으로 보내 봅니다. 연령 규칙이 막으면 `Forbidden`, 아니면 클라이언트가 없어 `Unavailable` 입니다. */
            static DevCommandResult runChat( const vector<string>& listArgument )
            {
                ChatLog log;
                (void)log.send( "world", listArgument[0] );
                s_chatErrorCode = log.getLastResult()._errorCode;
                return DevCommandReply::ok( "hub.online.chat: tried" );
            }

            [[nodiscard]] static bool tryGetStorePurchaseOpened( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( s_billing._openedCount );
                return true;
            }

            [[nodiscard]] static bool tryGetChatRefusal( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                outValue.setText( OnlineError::getName( s_chatErrorCode ) );
                return true;
            }

            static DevCommandResult runFriend( const vector<string>& listArgument )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevParts::tryFindParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevParts::kNoGameReply );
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
                        return DevCommandFailure::make( "hub.online.friend: the list is busy" );
                    return DevCommandReply::ok( "hub.online.friend: list sent" );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "hub.online.friend: sent" );
            }

            static constexpr int32 kMirrorSlotCount = 64;

            /** @brief 지갑 사본을 비춘 가방입니다(게임 인벤토리가 받는 것과 같은 길). 아이템 카탈로그가 없으면 비어 있습니다. */
            static optional<Inventory> makeMirrorBag( OnlineSessionSubsystem& session )
            {
                const ItemCatalog* const pCatalog = game::findSubsystem<const ItemCatalog>();
                if ( pCatalog == nullptr )
                    return nullopt;
                Inventory bag{ *pCatalog, kMirrorSlotCount };
                (void)session.get<EconomyClient>().applyLedgerInventory( bag, nullptr );
                return bag;
            }

            /** @brief 비춘 가방에서 정의 @p definition 의 서버 개체 칸들입니다. */
            static vector<int32> collectServerSlots( const Inventory& bag, string_view definition )
            {
                vector<int32> listSlot;
                for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
                {
                    const InventorySlot& held = bag.getSlot( slot );
                    if ( held._instanceID != 0 && definition == held._itemID.c_str() )
                        listSlot.push_back( slot );
                }
                return listSlot;
            }

            static bool tryMakeItemAssetID( const hashed_string& itemID, string& outAssetID )
            {
                outAssetID = "item.";
                outAssetID += itemID.c_str();
                return true;
            }

            static DevCommandResult runBuy( const vector<string>& listArgument )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevParts::tryFindParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevParts::kNoGameReply );
                EconomyPurchaseRequest request{};
                request._offerID = listArgument[0];
                request._count   = 1;
                (void)pSession->get<EconomyClient>().call<EconomyMethod::Purchase>( request, OnlineReplyDelegate<EconomyMethod::Purchase>{} );
                return DevCommandReply::ok( "hub.online.buy: sent" );
            }

            [[nodiscard]] static bool tryGetBagEquipmentCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                const optional<Inventory> bag = makeMirrorBag( *pSession );
                if ( bag.has_value() == false )
                    return false;
                outValue.setNumber( collectServerSlots( *bag, query._key ).size() );
                return true;
            }

            /** @brief 지갑에 있는 장비 개체 가운데 정의 @p definition 의 첫 것입니다. */
            static optional<LedgerAssetID> findOwnedEquipment( const EconomyClient& economy, string_view definition )
            {
                for ( const LedgerBalance& balance : economy.getBalances() )
                {
                    const bool bOwned = balance._assetID.getKind() == LedgerAssetKind::ItemInstance && balance._amount > 0;
                    if ( bOwned && balance._assetID.getDefinitionID().getName() == definition )
                        return balance._assetID;
                }
                return nullopt;
            }

            /** @brief 거래의 내 쪽(@p bOwnSide) 또는 상대 쪽입니다. 거래가 없으면 nullptr 입니다. */
            static const TradeSide* findTradeSide( OnlineSessionSubsystem& session, bool bOwnSide )
            {
                const TradeSnapshot&  snapshot  = session.get<TradeClient>().getSnapshot();
                const optional<int32> sideIndex = snapshot.findSideIndex( session.get<AccountClient>().getIdentity()._accountID );
                if ( sideIndex.has_value() == false )
                    return nullptr;
                return &snapshot._arrSide[bOwnSide ? *sideIndex : 1 - *sideIndex];
            }

            static DevCommandResult runTrade( const vector<string>& listArgument )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevParts::tryFindParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevParts::kNoGameReply );
                TradeClient&  trade          = pSession->get<TradeClient>();
                const uint64  tradeID        = trade.getSnapshot()._tradeID;
                const string& verb           = listArgument[0];
                const bool    bAlone         = listArgument.size() == 1;
                int32         amount         = 0;
                const bool    bOffer         = verb == "offer" && bAlone == false;
                const bool    bPair          = bOffer && listArgument.size() == 2;
                const bool    bNamed         = bOffer && listArgument.size() == 3;
                const bool    bItemOffer     = bNamed && listArgument[1] == "item";
                const bool    bBorrowedOffer = bPair && listArgument[1] == "borrowed";
                const bool    bGoldShape     = bPair && bBorrowedOffer == false;
                if ( verb == "invite" && bAlone == false )
                {
                    (void)trade.invite( listArgument[1] );
                }
                else if ( verb == "accept" && bAlone )
                {
                    (void)trade.respond( tradeID, true );
                }
                else if ( bItemOffer )
                {
                    const optional<Inventory> bag      = makeMirrorBag( *pSession );
                    const vector<int32>       listSlot = bag.has_value() ? collectServerSlots( *bag, listArgument[2] ) : vector<int32>{};
                    if ( listSlot.empty() )
                        return DevCommandFailure::make( "hub.online.trade: no such equipment in the inventory (run hub.online.wallet first)" );
                    vector<LedgerAssetAmount> listLeg;
                    if ( ( TradeClient::makeLegs( *bag, { listSlot.front() }, &tryMakeItemAssetID, listLeg ) == TradeResult::Ok ) == false )
                        return DevCommandFailure::make( "hub.online.trade: the inventory slot cannot be offered" );
                    (void)trade.setOffer( tradeID, listLeg );
                }
                else if ( bBorrowedOffer )
                {
                    // 상대가 올린 개체를 내 것처럼 올려 본다 — 서버가 소유를 보고 거절해야 한다
                    const TradeSide* const pPeer = findTradeSide( *pSession, false );
                    if ( pPeer == nullptr || pPeer->_listItem.empty() )
                        return DevCommandFailure::make( "hub.online.trade: the other player offers no equipment" );
                    (void)trade.setOffer( tradeID, vector<LedgerAssetAmount>{
                                                       LedgerAssetAmount{ pPeer->_listItem.front()._assetID, 1 }
                    } );
                }
                else if ( bGoldShape && DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 0, MathUtil::kMaxInt32, amount ) )
                {
                    const string&             currency = pSession->getGameSettings()._onlineSoftCurrency;
                    vector<LedgerAssetAmount> listLeg;
                    if ( amount > 0 && HubOnlineFlow::requireSetting( currency, "onlineSoftCurrency" ) == false )
                        return DevCommandFailure::make( "hub.online.trade: the game setting onlineSoftCurrency is empty" );
                    if ( amount > 0 )
                        listLeg.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( currency ), amount } ); // 규칙 밖 설정은 서버가 거절한다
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
                return DevCommandReply::ok( "hub.online.trade: sent" );
            }

            static DevCommandResult runLobby( const vector<string>& listArgument )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevParts::tryFindParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevParts::kNoGameReply );
                const string& verb          = listArgument[0];
                const bool    bRemoveMember = verb == "kick" || verb == "vote";
                const bool    bCreateShape  = listArgument.size() == 3 || listArgument.size() == 4; // 만들기는 정원, 넷째는 로비 경기의 미니게임
                const bool    bJoinShape    = listArgument.size() == 2 || listArgument.size() == 3; // 들어가기의 셋째는 로비 경기의 미니게임
                if ( verb == "create" && bCreateShape )
                {
                    int32 maxMemberCount = 0;
                    if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[2], PartyLobbyLimit::kMinLobbySize, PartyLobbyLimit::kMaxLobbySize, maxMemberCount ) == false )
                        return DevCommandFailure::invalidArguments();
                    pFlow->requestCreateLobby( *pSession, listArgument[1], maxMemberCount, listArgument.size() == 4 ? listArgument[3] : string{} );
                }
                else if ( verb == "join" && bJoinShape )
                {
                    pFlow->requestJoinFirstLobby( *pSession, listArgument[1], listArgument.size() == 3 ? listArgument[2] : string{} );
                }
                else if ( verb == "ready" && listArgument.size() == 1 )
                {
                    pFlow->requestReadyLobby( *pSession );
                }
                else if ( verb == "start" && listArgument.size() == 1 )
                {
                    pFlow->requestStartLobby( *pSession );
                }
                else if ( verb == "leave" && listArgument.size() == 1 )
                {
                    pFlow->requestLeaveLobby( *pSession );
                }
                else if ( bRemoveMember && listArgument.size() == 3 )
                {
                    int32                      memberIndex = 0;
                    const optional<KickReason> reason      = tryParseEnum<KickReason>( listArgument[2] );
                    if ( reason.has_value() == false || DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 0, PartyLobbyLimit::kMaxLobbySize - 1, memberIndex ) == false )
                        return DevCommandFailure::invalidArguments();
                    if ( pFlow->requestKickMember( *pSession, memberIndex, *reason, verb == "vote" ) == false )
                        return DevCommandFailure::make( "hub.online.lobby: there is no member with that number" );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "hub.online.lobby: sent" );
            }

            [[nodiscard]] static bool tryGetLobbyMemberCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& /*session*/, HubOnlineFlow& flow )
                { return flow.getLobby()._listMember.size(); } );
            }

            [[nodiscard]] static bool tryGetLobbyReadyCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& /*session*/, HubOnlineFlow& flow )
                {
                    const vector<LobbyMember>& listMember = flow.getLobby()._listMember;
                    return ContainerUtil::countIf( listMember, []( const LobbyMember& member )
                    { return member._bReady == SW_TRUE; } );
                } );
            }

            [[nodiscard]] static bool tryGetLobbyRemovedReason( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue.setEnum( pFlow->getLobbyRemovedReason() );
                return true;
            }

            [[nodiscard]] static bool tryGetQueueResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                const MatchmakingServiceResult& result = pFlow->getLastQueueResult();
                if ( result.isFailed() )
                    outValue.setText( OnlineError::getName( result._errorCode ) );
                else
                    outValue.setEnum( result._result );
                return true;
            }

            [[nodiscard]] static bool tryGetLiveEventOpen( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue.setNumber( pSession->get<LiveOpsClient>().hasEventKind( query._key ) ? 1.0 : 0.0 );
                return true;
            }

            [[nodiscard]] static bool tryGetLobbyResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                const MatchmakingServiceResult& result = pFlow->getLastLobbyResult();
                if ( result.isFailed() )
                    outValue.setText( OnlineError::getName( result._errorCode ) );
                else
                    outValue.setEnum( result._result );
                return true;
            }

            /** @brief 흐름에서 감시 값 하나를 읽습니다. */
            template <typename TRead>
            [[nodiscard]] static bool tryGetFlow( float64& outValue, TRead read )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevParts::tryFindParts( pSession, pFlow ) == false )
                    return false;
                outValue = static_cast<float64>( read( *pSession, *pFlow ) );
                return true;
            }

            [[nodiscard]] static bool tryGetFriendCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& /*session*/, HubOnlineFlow& flow )
                { return flow.getFriends().getEntries().size(); } );
            }

            [[nodiscard]] static bool tryGetFriendPendingCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& /*session*/, HubOnlineFlow& flow )
                { return flow.getFriends().getPendingRequestCount(); } );
            }

            /** @brief 거래 한쪽이 내놓은 금화입니다. 거래가 없으면 값이 없습니다. */
            [[nodiscard]] static bool tryGetOfferedGold( bool bOwnSide, float64& outValue )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevParts::tryFindParts( pSession, pFlow ) == false )
                    return false;
                const TradeSnapshot&  snapshot  = pSession->get<TradeClient>().getSnapshot();
                const optional<int32> sideIndex = snapshot.findSideIndex( pSession->get<AccountClient>().getIdentity()._accountID );
                if ( sideIndex.has_value() == false )
                    return false;
                const string& currency = pSession->getGameSettings()._onlineSoftCurrency;
                int64         gold     = 0;
                for ( const LedgerAssetAmount& leg : snapshot._arrSide[bOwnSide ? *sideIndex : 1 - *sideIndex]._listLeg )
                {
                    if ( leg._assetID.getText() == currency )
                        gold += leg._amount;
                }
                outValue = static_cast<float64>( gold );
                return true;
            }

            [[nodiscard]] static bool tryGetOwnOffer( const GameObjectManager* /*pManager*/, float64& outValue ) { return tryGetOfferedGold( true, outValue ); }
            [[nodiscard]] static bool tryGetPeerOffer( const GameObjectManager* /*pManager*/, float64& outValue ) { return tryGetOfferedGold( false, outValue ); }

            /** @brief 장비 개체의 `<정의>+<강화> <끼운 것,…>` 글입니다. */
            static void setItemText( const LedgerItem* pItem, AutomationWatchValue& outValue )
            {
                if ( pItem == nullptr )
                {
                    outValue.setText( "none" );
                    return;
                }
                StringBuilder<constant::buffer::kMax512> text;
                text.appendFormat( "%#+%#", pItem->_assetID.getDefinitionID().getName(), pItem->_state._enhanceLevel );
                const utf8* pSeparator = " ";
                for ( const string& socketed : pItem->_state._listSocketed )
                {
                    text.append( pSeparator );
                    text.append( socketed );
                    pSeparator = ",";
                }
                outValue.setText( text.toString() );
            }

            [[nodiscard]] static bool tryGetTradeItem( bool bOwnSide, AutomationWatchValue& outValue )
            {
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                const TradeSide* const pSide = findTradeSide( *pSession, bOwnSide );
                setItemText( pSide != nullptr && pSide->_listItem.empty() == false ? &pSide->_listItem.front() : nullptr, outValue );
                return true;
            }

            [[nodiscard]] static bool tryGetOwnItem( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue ) { return tryGetTradeItem( true, outValue ); }
            [[nodiscard]] static bool tryGetPeerItem( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue ) { return tryGetTradeItem( false, outValue ); }

            /** @brief 지금 가진 정의 `query._key` 의 장비 개체(마지막 지갑 응답의 상태)입니다. */
            [[nodiscard]] static bool tryGetOwnedEquipment( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                const EconomyClient&          economy = pSession->get<EconomyClient>();
                const optional<LedgerAssetID> owned   = findOwnedEquipment( economy, query._key );
                setItemText( owned.has_value() ? VectorUtil::findBy<&LedgerItem::_assetID>( economy.getItems(), *owned ) : nullptr, outValue );
                return true;
            }

            [[nodiscard]] static bool tryGetTradeLockedCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetFlow( outValue, []( OnlineSessionSubsystem& session, HubOnlineFlow& /*flow*/ )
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
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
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

    SW_DEV_COMMAND( HubOnlineFriend, "hub.online.friend", "hub.online.friend request <display name> | accept | list", "Ask a player to be a friend, accept every incoming request, or refresh the friend list",
                    &OnlinePeopleInternal::runFriend );
    SW_DEV_COMMAND( HubOnlineTrade, "hub.online.trade", "hub.online.trade invite <display name> | accept | offer <gold> | offer item <definition> | offer borrowed | lock | confirm | cancel",
                    "Run one step of a gold or equipment trade with a player who is online",
                    &OnlinePeopleInternal::runTrade );
    SW_DEV_COMMAND( HubOnlineBuy, "hub.online.buy", "hub.online.buy <offer>", "Buy one offer of the hub catalog with server currency", &OnlinePeopleInternal::runBuy );
    SW_AUTOMATION_QUERY_WATCH( hubOnlineBag, "Hub.OnlineBag", "Server equipment of definition key in an inventory mirrored from the wallet", &OnlinePeopleInternal::tryGetBagEquipmentCount, false, true, Simulation );
    SW_DEV_COMMAND( HubOnlineLobby, "hub.online.lobby", "hub.online.lobby create <mode> <max members> [minigame] | join <mode> [minigame] | ready | start | leave | kick <member> <reason> | vote <member> <reason>",
                    "Create or join a lobby, get ready, start its match, leave it, or remove a member as its owner or by vote", &OnlinePeopleInternal::runLobby );

    SW_AUTOMATION_WATCH( hubLobbyMemberCount, "Hub.LobbyMemberCount", "Members of the lobby this player is in (0 when in none)", &OnlinePeopleInternal::tryGetLobbyMemberCount, Simulation );
    SW_AUTOMATION_WATCH( hubLobbyReadyCount, "Hub.LobbyReadyCount", "Members of the lobby who said they are ready", &OnlinePeopleInternal::tryGetLobbyReadyCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubLobbyRemovedReason, "Hub.LobbyRemovedReason", "Why this player was last removed from a lobby (None unless kicked)", &OnlinePeopleInternal::tryGetLobbyRemovedReason, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubOnlineQueueResult, "Hub.OnlineQueueResult", "Result of the last queue join: a MatchmakingResult name or an OnlineError name", &OnlinePeopleInternal::tryGetQueueResult, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubLiveEventOpen, "Hub.LiveEventOpen", "1 while the live events received by this client include one of kind key", &OnlinePeopleInternal::tryGetLiveEventOpen, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubLobbyResult, "Hub.LobbyResult", "Result of the last lobby request: a MatchmakingResult name or an OnlineError name", &OnlinePeopleInternal::tryGetLobbyResult, false, false, Simulation );

    SW_DEV_COMMAND( HubOnlineStorePurchase, "hub.online.storepurchase", "hub.online.storepurchase <product>", "Start a store purchase through StorePurchaseFlow with a counting bridge (no real payment)",
                    &OnlinePeopleInternal::runStorePurchase );
    SW_DEV_COMMAND( HubOnlineChat, "hub.online.chat", "hub.online.chat <text>", "Send one chat line through a ChatLog that has no server, to see the age rule",
                    &OnlinePeopleInternal::runChat );
    SW_AUTOMATION_WATCH( hubStorePurchaseOpened, "Hub.StorePurchaseOpened", "Store purchases that reached the billing bridge", &OnlinePeopleInternal::tryGetStorePurchaseOpened, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubChatRefusal, "Hub.ChatRefusal", "OnlineError name of the last dev chat send", &OnlinePeopleInternal::tryGetChatRefusal, false, false, Simulation );

    SW_AUTOMATION_WATCH( hubFriendCount, "Hub.FriendCount", "Friends in the friend list model", &OnlinePeopleInternal::tryGetFriendCount, Simulation );
    SW_AUTOMATION_WATCH( hubFriendPendingCount, "Hub.FriendPendingCount", "Incoming friend requests in the friend list model", &OnlinePeopleInternal::tryGetFriendPendingCount, Simulation );
    SW_AUTOMATION_WATCH( hubTradeOwnOffer, "Hub.TradeOwnOffer", "Gold this player offers in the trade (no value without a trade)", &OnlinePeopleInternal::tryGetOwnOffer, Simulation );
    SW_AUTOMATION_WATCH( hubTradePeerOffer, "Hub.TradePeerOffer", "Gold the other player offers in the trade (no value without a trade)", &OnlinePeopleInternal::tryGetPeerOffer, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubTradeOwnItem, "Hub.TradeOwnItem", "Equipment this player offers in the trade, as definition+enhance sockets (none without one)", &OnlinePeopleInternal::tryGetOwnItem, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubTradePeerItem, "Hub.TradePeerItem", "Equipment the other player offers in the trade, as definition+enhance sockets (none without one)", &OnlinePeopleInternal::tryGetPeerItem, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubOnlineEquipment, "Hub.OnlineEquipment", "Owned equipment of definition key, as definition+enhance sockets (none when not owned)", &OnlinePeopleInternal::tryGetOwnedEquipment, false, true, Simulation );
    SW_AUTOMATION_WATCH( hubTradeLockedCount, "Hub.TradeLockedCount", "Sides of the trade that locked their offer (0 to 2)", &OnlinePeopleInternal::tryGetTradeLockedCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubTradeState, "Hub.TradeState", "State of the last trade the server sent (none, Invited, Open, Settled, Failed, Cancelled)", &OnlinePeopleInternal::tryGetTradeState, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubTradeRefusal, "Hub.TradeRefusal", "Result of the last refused trade call: a TradeResult name or an OnlineError name (Ok before one)", &OnlinePeopleInternal::tryGetTradeRefusal, false, false, Simulation );
    SW_AUTOMATION_WATCH( hubPeopleRefusedCount, "Hub.PeopleRefusedCount", "Friend requests and trade calls the server refused", &HubOnlineDevParts::readFlowGetter<&HubOnlineFlow::getPeopleRefusedCount>, Simulation );
    SW_AUTOMATION_WATCH( hubTradeSettledCount, "Hub.TradeSettledCount", "Trades the server has settled for this player", &HubOnlineDevParts::readFlowGetter<&HubOnlineFlow::getTradeSettledCount>, Simulation );
} // namespace sw
