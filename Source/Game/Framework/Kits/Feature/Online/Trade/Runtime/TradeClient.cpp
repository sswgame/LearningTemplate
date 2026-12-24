#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    TradeClient::TradeClient()
        : _replyBuffer{}
        , _updateBuffer{}
        , _snapshot{}
        , _accountID{ kInvalidAccountID }
    {
    }

    uint64 TradeClient::invite( string_view peerDisplayName, const NetIdempotencyKey& key )
    {
        if ( isTradeAllowed() == false )
            return refuse( TradeMethod::Invite::kID );
        TradeInviteRequest request;
        request._peerDisplayName = string( peerDisplayName );
        return send<TradeMethod::Invite>( request, key );
    }

    uint64 TradeClient::respond( uint64 tradeID, bool bAccept, const NetIdempotencyKey& key )
    {
        if ( bAccept && isTradeAllowed() == false )
            return refuse( TradeMethod::Respond::kID );
        TradeRespondRequest request;
        request._tradeID = tradeID;
        request._bAccept = bAccept ? SW_TRUE : SW_FALSE;
        return send<TradeMethod::Respond>( request, key );
    }

    uint64 TradeClient::setOffer( uint64 tradeID, const vector<LedgerAssetAmount>& listLeg, const NetIdempotencyKey& key )
    {
        TradeOfferRequest request;
        request._listLeg = listLeg;
        request._tradeID = tradeID;
        return send<TradeMethod::SetOffer>( request, key );
    }

    uint64 TradeClient::lock( uint64 tradeID, const NetIdempotencyKey& key )
    {
        return send<TradeMethod::Lock>( TradeIDRequest{ tradeID }, key );
    }

    uint64 TradeClient::confirm( uint64 tradeID, const NetIdempotencyKey& key )
    {
        const optional<int32> sideIndex    = _snapshot._tradeID == tradeID ? _snapshot.findSideIndex( _accountID ) : optional<int32>{};
        const uint32          ownRevision  = sideIndex.has_value() ? _snapshot._arrSide[*sideIndex]._offerRevision : 0;
        const uint32          peerRevision = sideIndex.has_value() ? _snapshot._arrSide[1 - *sideIndex]._offerRevision : 0;
        return confirmSeen( tradeID, ownRevision, peerRevision, key );
    }

    uint64 TradeClient::confirmSeen( uint64 tradeID, uint32 seenOwnRevision, uint32 seenPeerRevision, const NetIdempotencyKey& key )
    {
        TradeConfirmRequest request;
        request._tradeID          = tradeID;
        request._seenOwnRevision  = seenOwnRevision;
        request._seenPeerRevision = seenPeerRevision;
        return send<TradeMethod::Confirm>( request, key );
    }

    uint64 TradeClient::cancel( uint64 tradeID, const NetIdempotencyKey& key )
    {
        return send<TradeMethod::Cancel>( TradeIDRequest{ tradeID }, key );
    }

    int32 TradeClient::pollReplies( vector<TradeClientReply>& outListReply )
    {
        return static_cast<int32>( _replyBuffer.moveAllTo( outListReply ) );
    }

    int32 TradeClient::pollUpdates( vector<TradeClientUpdate>& outListUpdate )
    {
        return static_cast<int32>( _updateBuffer.moveAllTo( outListUpdate ) );
    }

    void TradeClient::onPush( TradeMethod::Invited, const TradeNotification& body )
    {
        if ( isTradeAllowed() ) // 막힌 기기에는 초대가 오지 않은 것과 같다(서버의 초대는 시한이 닫는다)
            recordUpdate( TradeMethod::Invited::kKind, body );
    }

    bool TradeClient::isTradeAllowed()
    {
        static const hashed_string s_tradeRule( "social.trade" );
        return ContentRatingSubsystem::isAllowed( s_tradeRule );
    }

    uint64 TradeClient::refuse( uint16 method )
    {
        TradeClientReply reply;
        reply._method    = method;
        reply._errorCode = OnlineError::kForbidden;
        _replyBuffer.push( std::move( reply ) );
        return 0;
    }

    void TradeClient::onPush( TradeMethod::Update, const TradeNotification& body )
    {
        recordUpdate( TradeMethod::Update::kKind, body );
    }

    void TradeClient::onPush( TradeMethod::Closed, const TradeNotification& body )
    {
        recordUpdate( TradeMethod::Closed::kKind, body );
    }

    void TradeClient::recordUpdate( uint16 kind, const TradeNotification& body )
    {
        TradeClientUpdate update;
        update._kind        = kind;
        update._snapshot    = body._snapshot;
        update._listBalance = body._listBalance;
        observe( update._snapshot );
        _updateBuffer.push( std::move( update ) );
    }

    template <typename TMethod>
    uint64 TradeClient::send( const typename TMethod::Request& request, const NetIdempotencyKey& key )
    {
        return call<TMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<TMethod>, &TradeClient::onReply, this ), key );
    }

    void TradeClient::onReply( const OnlineResult<TradeReply>& result )
    {
        TradeClientReply reply;
        reply._requestID      = result._requestID;
        reply._method         = result._method;
        reply._idempotencyKey = result._idempotencyKey;
        reply._errorCode      = result._errorCode;
        reply._result         = result._reply._result; // 공통 범주면 기본값이고 `_errorCode` 가 이유다
        if ( result._errorCode == OnlineError::kOk )
        {
            reply._snapshot    = result._reply._snapshot;
            reply._listBalance = result._reply._listBalance;
            observe( reply._snapshot );
        }
        _replyBuffer.push( std::move( reply ) );
    }

    void TradeClient::observe( const TradeSnapshot& snapshot )
    {
        if ( snapshot._tradeID == 0 )
            return;
        const bool bNewer = snapshot._tradeID != _snapshot._tradeID || snapshot._updated >= _snapshot._updated;
        if ( bNewer )
            _snapshot = snapshot;
    }
} // namespace sw

namespace sw
{
    TradeServiceResult TradeClient::makeLegs( const Inventory& inventory, const vector<int32>& listSlot, AssetIDFromItem pAssetIDFromItem, vector<LedgerAssetAmount>& outListLeg )
    {
        outListLeg.clear();
        const bool bDuplicateSlot = VectorUtil::findDuplicate( listSlot ) != nullptr;
        if ( pAssetIDFromItem == nullptr || bDuplicateSlot )
            return TradeServiceResult::fail( OnlineError::kInvalidRequest );
        for ( const int32 slot : listSlot )
        {
            if ( slot < 0 || slot >= inventory.getSlotCount() )
                return TradeServiceResult::fail( OnlineError::kInvalidRequest );
            const InventorySlot& stack = inventory.getSlot( slot );
            if ( stack.isEmpty() )
                return TradeServiceResult::fail( OnlineError::kInvalidRequest );
            const bool bBound      = inventory.getCatalog().isBound( stack._itemID );                                  // 화면이 미리 거른다. 서버의 판정은 원장 정책(`isTradable`)이다
            const bool bServerItem = stack._instanceID != 0;                                                           // 상태는 원장 개체 레코드가 함께 옮긴다
            const bool bLocalState = bServerItem == false && ( stack.hasInstanceState() || stack._durability > 0.0f ); // 원장은 id 와 수량만 옮긴다
            if ( bBound || bLocalState )
                return TradeResult::NotTradable;
            string assetText;
            if ( pAssetIDFromItem( stack._itemID, assetText ) == false )
                return TradeResult::NotTradable;
            const optional<LedgerAssetID> assetID = bServerItem ? LedgerAssetID::makeItemInstance( LedgerAssetID::parseOrEmpty( assetText ).getName(), stack._instanceID )
                                                                : LedgerAssetID::tryParse( assetText );
            if ( assetID.has_value() == false )
                return TradeResult::NotTradable;
            LedgerAssetAmount* pLeg = VectorUtil::findBy<&LedgerAssetAmount::_assetID>( outListLeg, *assetID );
            if ( pLeg == nullptr )
            {
                pLeg           = &outListLeg.emplace_back();
                pLeg->_assetID = *assetID;
            }
            pLeg->_amount += stack._count;
        }
        return static_cast<int32>( outListLeg.size() ) > TradeConstant::kMaxLegsPerSide ? TradeServiceResult{ TradeResult::TooManyLegs } : TradeServiceResult{ TradeResult::Ok };
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( TradeClient );
} // namespace sw
