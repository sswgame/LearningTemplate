#include "pch.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    CacheStoreRouter::CacheStoreRouter()
        : _replyScratchList{}
        , _messageScratchList{}
        , _dispatchScratchList{}
        , _subscribers{}
        , _replies{}
        , _pStore{ nullptr }
        , _subscriptionIDAllocator{}
    {
    }

    CacheStoreRouter::~CacheStoreRouter()
    {
        shutdown();
    }

    void CacheStoreRouter::initialize( ICacheStore& store )
    {
        _pStore = &store;
    }

    void CacheStoreRouter::shutdown()
    {
        if ( _pStore == nullptr )
            return;
        _subscriptions.detachAll(); // 남은 구독은 무효로 — 뒤늦은 해제가 내린 앞을 부르지 않는다
        vector<string> channels;
        for ( const ChannelSubscriber& subscriber : _subscribers )
        {
            channels.push_back( subscriber._channel );
        }
        VectorUtil::sortUnique( channels ); // 채널마다 한 번 푼다
        for ( const string& channel : channels )
        {
            _pStore->unsubscribe( channel );
        }
        _subscribers.clear();

        _pStore = nullptr;
        _replies.answerAll( CacheReply::makeUnavailable() );
    }

    int32 CacheStoreRouter::poll()
    {
        if ( _pStore == nullptr )
            return 0;
        int32 dispatchCount = 0;

        _replyScratchList.clear();
        (void)_pStore->pollReplies( _replyScratchList );
        for ( const CacheReply& reply : _replyScratchList )
        {
            if ( _replies.answer( reply._requestID, reply ) )
                ++dispatchCount; // 모르는 번호는 주인이 몫을 놓았거나 답을 보지 않는 쓰기다
        }

        _messageScratchList.clear();
        (void)_pStore->pollMessages( _messageScratchList );
        for ( const CacheMessage& message : _messageScratchList )
        {
            _dispatchScratchList.clear();
            for ( const ChannelSubscriber& subscriber : _subscribers )
            {
                if ( subscriber._channel == message._channel )
                    _dispatchScratchList.push_back( subscriber._onMessage );
            }
            for ( const MessageDelegate& onMessage : _dispatchScratchList )
            {
                onMessage( message );
                ++dispatchCount;
            }
        }
        return dispatchCount;
    }

    void CacheStoreRouter::submit( const CacheRequest& request )
    {
        (void)::sw::internal::LowLevelReportUtil::requireNonNull( _pStore, SW_FUNCTION_SIGNATURE ).submit( request ); // 답은 poll 가 주인 없는 id 로 보고 버린다
    }

    uint64 CacheStoreRouter::submitOwned( const CacheRequest& request, const Subscription& owner, uint64& outOwnerID )
    {
        ICacheStore& store = ::sw::internal::LowLevelReportUtil::requireNonNull( _pStore, SW_FUNCTION_SIGNATURE );
        outOwnerID         = _subscriptions.findIssued( owner );
        if ( outOwnerID != 0 )
            return store.submit( request );
        SW_LOG_ERROR_ID( "CacheStoreRouter.SubmitRefused", "CacheStoreRouter: submit without a live reply owner of this router - nothing is submitted" );
        return 0;
    }

    Subscription CacheStoreRouter::subscribe( string_view channel, const MessageDelegate& onMessage )
    {
        const bool bCannotSubscribe = _pStore == nullptr || onMessage.isBound() == false;
        if ( bCannotSubscribe )
        {
            SW_LOG_ERROR_ID( "CacheStoreRouter.SubscribeRefused", "CacheStoreRouter: subscribe('%#') %# - nothing is subscribed", channel, _pStore == nullptr ? "before initialize" : "with an empty delegate" );
            return Subscription{};
        }
        if ( hasChannelSubscriber( channel ) == false )
            _pStore->subscribe( channel );
        ChannelSubscriber& subscriber = _subscribers.emplace_back();
        subscriber._channel           = string( channel );
        subscriber._onMessage         = onMessage;
        subscriber._subscriptionID    = _subscriptionIDAllocator.allocate();
        return _subscriptions.issue( subscriber._subscriptionID );
    }

    void CacheStoreRouter::releaseSubscription( uint64 id )
    {
        _replies.discardOwnedBy( id ); // 주인 몫이었으면 그 답들을 버린다
        const optional<size_t> index = VectorUtil::findIndexBy<&ChannelSubscriber::_subscriptionID>( _subscribers, id );
        if ( index.has_value() == false )
            return;
        const string channel = std::move( _subscribers[*index]._channel );
        VectorUtil::removeAt( _subscribers, static_cast<size_t>( *index ) );
        if ( _pStore != nullptr && hasChannelSubscriber( channel ) == false )
            _pStore->unsubscribe( channel );
    }

    bool CacheStoreRouter::hasChannelSubscriber( string_view channel ) const
    {
        return VectorUtil::containsBy<&ChannelSubscriber::_channel>( _subscribers, channel );
    }
} // namespace sw
