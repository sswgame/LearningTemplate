/**
 * @file OnlineSocialWatches.cpp
 * @brief 허브 사람들(친구 · 거래 · 로비)의 개발 명령과 감시 값입니다. 규칙은 서버 키트(소셜 · 거래 · 매칭)가 정하고, 흐름(`HubOnlineFlow`)이 요청과 답을 잇습니다. 로비 시나리오는 `net_pair/lobby_owner` · `lobby_voter` · `lobby_target`(`online-service-session lobby`).
 * @details 시나리오: `dev/game/automation/hub/online_people.scenario.xml`(거절 길), 두 계정의 친구 · 거래는 `dev/game/automation/testbed/net_pair/people_first.scenario.xml` · `people_second`(`py -3 -m Scripts online-service-session people`).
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
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatLog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/StorePurchaseFlow.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Samples/Hub/Online/Dev/HubOnlineDevContext.h"
#include "Game/Samples/Hub/Online/HubServerBagComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 바로 결제되는 가짜 스토어입니다(실제 결제 없음). 영수증 글은 서버의 가짜 검증기(`FakeReceiptValidator`)가 읽는 꼴이고, 연 화면의 차례가 거래 id 입니다. */
        class FakeBillingBridge final : public IStoreBillingBridge
        {
        public:
            StoreBillingResult _paid{};
            string             _transactionID{ "none" };
            int32              _openedCount{ 0 };
            int32              _finishedCount{ 0 };

            const utf8* getStoreName() const override { return "fake"; }
            bool        beginPurchase( const StoreBillingRequest& request ) override
            {
                ++_openedCount;
                StringBuilder<constant::buffer::kMax32> transaction;
                transaction.appendFormat( "dev%#", _openedCount );
                _transactionID = transaction.toString();
                StringBuilder<constant::buffer::kMax128> receipt;
                receipt.appendFormat( "fake|%#|%#|ok", request._productID, _transactionID );
                _paid._receiptPayload = receipt.toString();
                _paid._status         = StoreBillingStatus::Purchased;
                return true;
            }
            void pollResults( vector<StoreBillingResult>& outListResult ) override
            {
                if ( _paid._status == StoreBillingStatus::Purchased )
                    outListResult.push_back( std::exchange( _paid, StoreBillingResult{} ) );
            }
            void finishPurchase( string_view /*receiptPayload*/ ) override { ++_finishedCount; }
        };

        /** @brief 개발 명령이 연 결제 하나입니다. 상품 표와 흐름은 답이 올 때까지 살아야 해 함께 듭니다. */
        struct StorePurchaseState
        {
            FakeBillingBridge              _bridge{};
            shared_ptr<const OfferCatalog> _pOffers{};
            unique_ptr<StorePurchaseFlow>  _flow{};
            string                         _result{ "none" }; ///< 상환 · 청약 철회의 마지막 답
        };

        struct OnlineSocialWatchesInternal
        {
            static constexpr const utf8* kPendingResult = "pending";

            static inline StorePurchaseState s_billing{};
            static inline uint16             s_chatErrorCode{ OnlineError::kOk };

            template <typename TResult>
            static void setStoreResult( uint16 errorCode, TResult result )
            {
                s_billing._result = errorCode != OnlineError::kOk ? OnlineError::getName( errorCode ) : getEnumName( result );
            }

            static void onStoreReport( const StorePurchaseReport& report ) { setStoreResult( report._result._errorCode, report._result._result ); }

            static void onStoreWithdrawn( const OnlineResult<EconomyWithdrawReply>& result ) { setStoreResult( result._errorCode, result._reply._result ); }

            /** @brief 가짜 스토어가 낸 영수증을 서버에 냅니다(`StorePurchaseFlow::update`). */
            static DevCommandResult runStoreRedeem( const vector<string>& /*listArgument*/ )
            {
                if ( s_billing._flow == nullptr || s_billing._result == kPendingResult )
                    return DevCommandFailure::make( "hub.online.storeredeem: no purchase to redeem" );
                s_billing._result = kPendingResult;
                s_billing._flow->update();
                return DevCommandReply::ok( "hub.online.storeredeem: sent" );
            }

            /** @brief 마지막 결제의 청약을 철회합니다. */
            static DevCommandResult runStoreWithdraw( const vector<string>& /*listArgument*/ )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                EconomyWithdrawRequest request;
                request._storeName     = s_billing._bridge.getStoreName();
                request._transactionID = s_billing._bridge._transactionID;
                s_billing._result      = kPendingResult;
                (void)pSession->get<EconomyClient>().call<EconomyMethod::WithdrawPurchase>( request, SW_DELEGATE_FUNCTION( OnlineReplyDelegate<EconomyMethod::WithdrawPurchase>, &onStoreWithdrawn ) );
                return DevCommandReply::ok( "hub.online.storewithdraw: sent" );
            }

            [[nodiscard]] static bool tryGetStoreResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                outValue.setText( s_billing._result );
                return true;
            }

            [[nodiscard]] static bool tryGetStoreFinished( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( s_billing._bridge._finishedCount );
                return true;
            }

            static DevCommandResult runStorePurchase( const vector<string>& listArgument )
            {
                if ( s_billing._result == kPendingResult )
                    return DevCommandFailure::make( "hub.online.storepurchase: the last receipt is not answered yet" );
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                const DataPath& offerCatalog = pSession->getGameSettings()._onlineOfferCatalog;
                if ( offerCatalog.isSet() == false )
                    return DevCommandFailure::make( "hub.online.storepurchase: no offer catalog setting" );
                s_billing._flow.reset(); // 앞 흐름은 앞 상품 표를 빌려 쓴다
                s_billing._pOffers = SharedAssetCache<OfferCatalog>::acquire( offerCatalog.get() ).snapshot();
                if ( s_billing._pOffers == nullptr )
                    return DevCommandFailure::make( "hub.online.storepurchase: offer catalog is not loaded" );
                // shortcut: 명령마다 흐름을 새로 세워 "앞 결제 열림" 이 남지 않는다. 화면의 흐름이 막는 것은 단위 테스트가 본다
                unique_ptr<StorePurchaseFlow> flow =
                    make_unique<StorePurchaseFlow>( s_billing._bridge, pSession->get<EconomyClient>(), *s_billing._pOffers, SW_DELEGATE_FUNCTION( StorePurchaseFlow::ReportDelegate, &onStoreReport ) );
                if ( flow->begin( pSession->get<AccountClient>().getIdentity()._accountID, listArgument[0] ) == false )
                    return DevCommandFailure::make( "hub.online.storepurchase: refused" );
                s_billing._flow = std::move( flow );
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
                outValue = static_cast<float64>( s_billing._bridge._openedCount );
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
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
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
                    if ( pFlow->getFriends().refresh() == false )
                        return DevCommandFailure::make( "hub.online.friend: the list is busy" );
                    return DevCommandReply::ok( "hub.online.friend: list sent" );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "hub.online.friend: sent" );
            }

            /** @brief 활성 씬의 서버 장비를 비추는 가방(`HubServerBagComponent`)입니다. 없으면 nullptr 입니다. */
            static const Inventory* findServerBag()
            {
                GameObjectManager* const           pManager = game::ActiveSceneUtil::findActiveObjectManager();
                const HubServerBagComponent* const pMirror  = pManager != nullptr ? pManager->getComponentRegistry().findUniqueActive<HubServerBagComponent>() : nullptr;
                return pMirror != nullptr ? pMirror->findBag() : nullptr;
            }

            /** @brief 가방에서 정의 @p definition 의 서버 개체 칸들입니다. */
            static vector<int32> collectServerSlots( const Inventory& bag, string_view definition )
            {
                vector<int32> listSlot;
                for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
                {
                    const InventorySlot& held = bag.getSlot( slot );
                    if ( held.isServerItem() && definition == held._itemID.c_str() )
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
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                EconomyPurchaseRequest request{};
                request._offerID = listArgument[0];
                request._count   = 1;
                (void)pSession->get<EconomyClient>().call<EconomyMethod::Purchase>( request, OnlineReplyDelegate<EconomyMethod::Purchase>{} );
                return DevCommandReply::ok( "hub.online.buy: sent" );
            }

            /** @brief 지갑에 있는 장비 개체 가운데 정의 @p definition 의 첫 것입니다. */
            static optional<LedgerAssetID> findOwnedEquipment( const EconomyClient& economy, string_view definition )
            {
                for ( const LedgerBalance& balance : economy.getBalances() )
                {
                    const bool bOwned = balance._assetID.getType() == LedgerAssetType::ItemInstance && balance._amount > 0;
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
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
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
                    const Inventory* const pBag     = findServerBag();
                    const vector<int32>    listSlot = pBag != nullptr ? collectServerSlots( *pBag, listArgument[2] ) : vector<int32>{};
                    if ( pBag == nullptr || listSlot.empty() )
                        return DevCommandFailure::make( "hub.online.trade: no such equipment in the inventory (run hub.online.wallet first)" );
                    vector<LedgerAssetAmount> listLeg;
                    if ( ( TradeClient::makeLegs( *pBag, { listSlot.front() }, &tryMakeItemAssetID, listLeg ) == TradeResult::Ok ) == false )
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
                    if ( amount > 0 && HubOnlineFlow::validateSetting( currency, "onlineSoftCurrency" ) == false )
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
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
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

            [[nodiscard]] static bool tryGetLiveEventOpen( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue.setNumber( pSession->get<LiveOpsClient>().hasEventType( query._key ) ? 1.0 : 0.0 );
                return true;
            }

            /** @brief 흐름에서 감시 값 하나를 읽습니다. */
            template <typename TRead>
            [[nodiscard]] static bool tryGetFlow( float64& outValue, TRead read )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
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
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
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
                for ( const LedgerAssetID& socketed : pItem->_state._listSocketed )
                {
                    text.append( pSeparator );
                    text.append( socketed.getName() );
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

            /** @brief 가진 정의 `query._key` 의 장비 개체에 원장이 적은 내구도입니다. 가방의 값과 달리 보고한 마모가 처리돼야 줄어듭니다. 갖지 않았으면 값이 없습니다. */
            [[nodiscard]] static bool tryGetOwnedDurability( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                const EconomyClient&          economy = pSession->get<EconomyClient>();
                const optional<LedgerAssetID> owned   = findOwnedEquipment( economy, query._key );
                const LedgerItem* const       pItem   = owned.has_value() ? VectorUtil::findBy<&LedgerItem::_assetID>( economy.getItems(), *owned ) : nullptr;
                if ( pItem == nullptr )
                    return false;
                outValue.setNumber( pItem->_state._durability );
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
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineFriend, "hub.online.friend", "hub.online.friend request <display name> | accept | list", "Ask a player to be a friend, accept every incoming request, or refresh the friend list",
                    &OnlineSocialWatchesInternal::runFriend );
    SW_DEV_COMMAND( HubOnlineTrade, "hub.online.trade", "hub.online.trade invite <display name> | accept | offer <gold> | offer item <definition> | offer borrowed | lock | confirm | cancel",
                    "Run one step of a gold or equipment trade with a player who is online",
                    &OnlineSocialWatchesInternal::runTrade );
    SW_DEV_COMMAND( HubOnlineBuy, "hub.online.buy", "hub.online.buy <offer>", "Buy one offer of the hub catalog with server currency", &OnlineSocialWatchesInternal::runBuy );
    SW_DEV_COMMAND( HubOnlineLobby, "hub.online.lobby", "hub.online.lobby create <mode> <max members> [minigame] | join <mode> [minigame] | ready | start | leave | kick <member> <reason> | vote <member> <reason>",
                    "Create or join a lobby, get ready, start its match, leave it, or remove a member as its owner or by vote", &OnlineSocialWatchesInternal::runLobby );

    SW_AUTOMATION_WATCH( hubLobbyMemberCount, "Hub.LobbyMemberCount", "Members of the lobby this player is in (0 when in none)", &OnlineSocialWatchesInternal::tryGetLobbyMemberCount, Simulation );
    SW_AUTOMATION_WATCH( hubLobbyReadyCount, "Hub.LobbyReadyCount", "Members of the lobby who said they are ready", &OnlineSocialWatchesInternal::tryGetLobbyReadyCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubLobbyRemovedReason, "Hub.LobbyRemovedReason", "Why this player was last removed from a lobby (None unless kicked)", &OnlineSocialWatchesInternal::tryGetLobbyRemovedReason, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubOnlineQueueResult, "Hub.OnlineQueueResult", "Result of the last queue join: a MatchmakingResult name or an OnlineError name", &HubOnlineDevContext::readFlowResult<&HubOnlineFlow::getLastQueueResult>, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubLiveEventOpen, "Hub.LiveEventOpen", "1 while the live events received by this client include one of kind key", &OnlineSocialWatchesInternal::tryGetLiveEventOpen, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubLobbyResult, "Hub.LobbyResult", "Result of the last lobby request: a MatchmakingResult name or an OnlineError name", &HubOnlineDevContext::readFlowResult<&HubOnlineFlow::getLastLobbyResult>, false, false, Simulation );

    SW_DEV_COMMAND( HubOnlineStorePurchase, "hub.online.storepurchase", "hub.online.storepurchase <product>", "Start a store purchase through StorePurchaseFlow with a fake store (no real payment)",
                    &OnlineSocialWatchesInternal::runStorePurchase );
    SW_DEV_COMMAND( HubOnlineStoreRedeem, "hub.online.storeredeem", "hub.online.storeredeem", "Send the receipt of the last fake store purchase to the server", &OnlineSocialWatchesInternal::runStoreRedeem );
    SW_DEV_COMMAND( HubOnlineStoreWithdraw, "hub.online.storewithdraw", "hub.online.storewithdraw", "Withdraw the last fake store purchase (cooling-off refund)", &OnlineSocialWatchesInternal::runStoreWithdraw );
    SW_DEV_COMMAND( HubOnlineChat, "hub.online.chat", "hub.online.chat <text>", "Send one chat line through a ChatLog that has no server, to see the age rule",
                    &OnlineSocialWatchesInternal::runChat );
    SW_AUTOMATION_WATCH( hubStorePurchaseOpened, "Hub.StorePurchaseOpened", "Store purchases that reached the billing bridge", &OnlineSocialWatchesInternal::tryGetStorePurchaseOpened, Simulation );
    SW_AUTOMATION_WATCH( hubStorePurchaseFinished, "Hub.StorePurchaseFinished", "Store transactions the purchase flow finished after the server granted them", &OnlineSocialWatchesInternal::tryGetStoreFinished,
                         Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubStoreResult, "Hub.StoreResult", "Last answer to storeredeem or storewithdraw: none, pending, an EconomyResult or an OnlineError name", &OnlineSocialWatchesInternal::tryGetStoreResult, false, false,
                               Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubChatRefusal, "Hub.ChatRefusal", "OnlineError name of the last dev chat send", &OnlineSocialWatchesInternal::tryGetChatRefusal, false, false, Simulation );

    SW_AUTOMATION_WATCH( hubFriendCount, "Hub.FriendCount", "Friends in the friend list model", &OnlineSocialWatchesInternal::tryGetFriendCount, Simulation );
    SW_AUTOMATION_WATCH( hubFriendPendingCount, "Hub.FriendPendingCount", "Incoming friend requests in the friend list model", &OnlineSocialWatchesInternal::tryGetFriendPendingCount, Simulation );
    SW_AUTOMATION_WATCH( hubTradeOwnOffer, "Hub.TradeOwnOffer", "Gold this player offers in the trade (no value without a trade)", &OnlineSocialWatchesInternal::tryGetOwnOffer, Simulation );
    SW_AUTOMATION_WATCH( hubTradePeerOffer, "Hub.TradePeerOffer", "Gold the other player offers in the trade (no value without a trade)", &OnlineSocialWatchesInternal::tryGetPeerOffer, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubTradeOwnItem, "Hub.TradeOwnItem", "Equipment this player offers in the trade, as definition+enhance sockets (none without one)", &OnlineSocialWatchesInternal::tryGetOwnItem, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubTradePeerItem, "Hub.TradePeerItem", "Equipment the other player offers in the trade, as definition+enhance sockets (none without one)", &OnlineSocialWatchesInternal::tryGetPeerItem, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubOnlineEquipment, "Hub.OnlineEquipment", "Owned equipment of definition key, as definition+enhance sockets (none when not owned)", &OnlineSocialWatchesInternal::tryGetOwnedEquipment, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubOnlineDurability, "Hub.OnlineDurability", "Durability the server last recorded for the owned equipment of definition key (no value when not owned)", &OnlineSocialWatchesInternal::tryGetOwnedDurability, false, true, Simulation );
    SW_AUTOMATION_WATCH( hubTradeLockedCount, "Hub.TradeLockedCount", "Sides of the trade that locked their offer (0 to 2)", &OnlineSocialWatchesInternal::tryGetTradeLockedCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubTradeState, "Hub.TradeState", "State of the last trade the server sent (none, Invited, Open, Settled, Failed, Cancelled)", &OnlineSocialWatchesInternal::tryGetTradeState, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubTradeRefusal, "Hub.TradeRefusal", "Result of the last refused trade call: a TradeResult name or an OnlineError name (Ok before one)", &HubOnlineDevContext::readFlowResult<&HubOnlineFlow::getLastTradeRefusal>, false, false, Simulation );
    SW_AUTOMATION_WATCH( hubPeopleRefusedCount, "Hub.PeopleRefusedCount", "Friend requests and trade calls the server refused", &HubOnlineDevContext::readFlowGetter<&HubOnlineFlow::getSocialRefusedCount>, Simulation );
    SW_AUTOMATION_WATCH( hubTradeSettledCount, "Hub.TradeSettledCount", "Trades the server has settled for this player", &HubOnlineDevContext::readFlowGetter<&HubOnlineFlow::getTradeSettledCount>, Simulation );
} // namespace sw
