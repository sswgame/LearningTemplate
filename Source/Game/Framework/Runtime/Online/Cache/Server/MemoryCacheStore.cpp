#include "pch.h"

#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include <algorithm>
#include <charconv>
#include <limits>

namespace sw
{
    namespace
    {
        struct MemoryCacheStoreInternal
        {

            static bool isExpired( MonotonicMilliseconds expiresAt, MonotonicMilliseconds now ) { return expiresAt != MonotonicMilliseconds{} && now >= expiresAt; }

            static MonotonicMilliseconds makeExpiresAt( Duration ttl, MonotonicMilliseconds now ) { return ttl > Duration::zero() ? now + ttl : MonotonicMilliseconds{}; }

            /** @brief 부호 있는 10 진 정수 글을 읽습니다(RESP `INCRBY` 와 같은 엄격함 — 공백 · `+` · 빈 글은 아니다). */
            [[nodiscard]] static bool parseInteger( const vector<uint8>& bytes, int64& outValue )
            {
                string_view text( reinterpret_cast<const char*>( bytes.data() ), bytes.size() );
                const bool  bNegative = text.empty() == false && text.front() == '-';
                if ( bNegative )
                    text.remove_prefix( 1 );
                const uint64 maxMagnitude = static_cast<uint64>( std::numeric_limits<int64>::max() ) + ( bNegative ? 1u : 0u );
                uint64       magnitude    = 0;
                if ( StringUtil::parseDecimalDigits( text, magnitude, maxMagnitude ) == false )
                    return false;
                outValue = bNegative ? static_cast<int64>( 0 - magnitude ) : static_cast<int64>( magnitude );
                return true;
            }

            static SecretBytes makeIntegerText( int64 value )
            {
                utf8                       arrBuffer[constant::buffer::kMax32];
                const std::to_chars_result result = std::to_chars( arrBuffer, arrBuffer + constant::buffer::kMax32, value );
                return SecretBytes( arrBuffer, static_cast<size_t>( result.ptr - arrBuffer ) );
            }

            /** @brief 넘침 없이 더할 수 있으면 true 입니다. */
            [[nodiscard]] static bool tryAdd( int64 left, int64 right, int64& outSum )
            {
                const bool bOverflow = ( right > 0 && left > std::numeric_limits<int64>::max() - right ) || ( right < 0 && left < std::numeric_limits<int64>::min() - right );
                if ( bOverflow )
                    return false;
                outSum = left + right;
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    MemoryCacheDatabase::MemoryCacheDatabase( const IClock& clock )
        : _clock{ clock }
        , _mutex{}
        , _mapValue{}
        , _mapScoreSet{}
        , _mapInbox{}
        , _inboxIDAllocator{}
        , _sweepThreshold{ kMinSweepThreshold }
    {
    }

    CacheReply MemoryCacheDatabase::execute( const CacheRequest& request )
    {
        CacheReply reply;
        reply._operation = request._operation;
        ScopedLock<mutex>           lock{ _mutex };
        const MonotonicMilliseconds now = _clock.nowMilliseconds(); // 만료는 같은 시계 안의 차이로만 잰다
        if ( _mapValue.size() + _mapScoreSet.size() >= _sweepThreshold )
            removeExpired( now );
        switch ( request._operation )
        {
            case CacheOperation::Get:
            case CacheOperation::Set:
            case CacheOperation::Erase:
            case CacheOperation::CompareAndSet:
            case CacheOperation::CompareAndErase:
            case CacheOperation::Increment:
            case CacheOperation::Expire:
            {
                executeValue( request, now, reply );
                break;
            }
            case CacheOperation::ScoreSet:
            case CacheOperation::ScoreAdd:
            case CacheOperation::ScoreRemove:
            case CacheOperation::ScoreRank:
            case CacheOperation::ScoreRange:
            {
                executeScore( request, now, reply );
                break;
            }
            case CacheOperation::Publish:
            {
                executePublish( request, reply );
                break;
            }
        }
        return reply;
    }

    Subscription MemoryCacheDatabase::registerInbox( uint64& outInboxID )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            outInboxID            = _inboxIDAllocator.allocate();
            _mapInbox[outInboxID] = Inbox{};
        }
        return _subscriptions.issue( outInboxID );
    }

    void MemoryCacheDatabase::releaseSubscription( uint64 id )
    {
        ScopedLock<mutex> lock{ _mutex };
        _mapInbox.erase( id );
    }

    void MemoryCacheDatabase::subscribe( uint64 inboxID, string_view channel )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        inboxIt = _mapInbox.find( inboxID );
        if ( inboxIt == _mapInbox.end() )
            return;
        vector<string>& listChannel = inboxIt->second._listChannel;
        VectorUtil::addUnique( listChannel, channel );
    }

    void MemoryCacheDatabase::unsubscribe( uint64 inboxID, string_view channel )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        inboxIt = _mapInbox.find( inboxID );
        if ( inboxIt == _mapInbox.end() )
            return;
        vector<string>& listChannel = inboxIt->second._listChannel;
        VectorUtil::removeIf( listChannel, [&channel]( const string& subscribed )
        { return subscribed == channel; } );
    }

    int32 MemoryCacheDatabase::takeMessages( uint64 inboxID, vector<CacheMessage>& outListMessage )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        inboxIt = _mapInbox.find( inboxID );
        if ( inboxIt == _mapInbox.end() )
            return 0;
        vector<CacheMessage>& listMessage = inboxIt->second._listMessage;
        const int32           takenCount  = static_cast<int32>( listMessage.size() );
        for ( CacheMessage& message : listMessage )
        {
            outListMessage.push_back( std::move( message ) );
        }
        listMessage.clear();
        return takenCount;
    }

    void MemoryCacheDatabase::clearData()
    {
        ScopedLock<mutex> lock{ _mutex };
        _mapValue.clear();
        _mapScoreSet.clear();
    }

    MemoryCacheDatabase::ValueEntry* MemoryCacheDatabase::findValue( const string& key, MonotonicMilliseconds now )
    {
        const auto valueIt = _mapValue.find( key );
        if ( valueIt == _mapValue.end() )
            return nullptr;
        if ( MemoryCacheStoreInternal::isExpired( valueIt->second._expiresAt, now ) )
        {
            _mapValue.erase( valueIt );
            return nullptr;
        }
        return &valueIt->second;
    }

    MemoryCacheDatabase::ScoreSetEntry* MemoryCacheDatabase::findScoreSet( const string& key, MonotonicMilliseconds now )
    {
        const auto setIt = _mapScoreSet.find( key );
        if ( setIt == _mapScoreSet.end() )
            return nullptr;
        const bool bGone = MemoryCacheStoreInternal::isExpired( setIt->second._expiresAt, now ) || setIt->second._mapMemberToScore.empty();
        if ( bGone )
        {
            _mapScoreSet.erase( setIt );
            return nullptr;
        }
        return &setIt->second;
    }

    void MemoryCacheDatabase::removeExpired( MonotonicMilliseconds now )
    {
        for ( auto valueIt = _mapValue.begin(); valueIt != _mapValue.end(); )
        {
            if ( MemoryCacheStoreInternal::isExpired( valueIt->second._expiresAt, now ) )
                valueIt = _mapValue.erase( valueIt );
            else
                ++valueIt;
        }
        for ( auto setIt = _mapScoreSet.begin(); setIt != _mapScoreSet.end(); )
        {
            if ( MemoryCacheStoreInternal::isExpired( setIt->second._expiresAt, now ) || setIt->second._mapMemberToScore.empty() )
                setIt = _mapScoreSet.erase( setIt );
            else
                ++setIt;
        }
        const size_t doubledCount = ( _mapValue.size() + _mapScoreSet.size() ) * 2;
        _sweepThreshold           = doubledCount > kMinSweepThreshold ? doubledCount : kMinSweepThreshold;
    }

    size_t MemoryCacheDatabase::getStoredKeyCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _mapValue.size() + _mapScoreSet.size();
    }

    vector<CacheScoredMember> MemoryCacheDatabase::makeRanking( const ScoreSetEntry& entry )
    {
        vector<CacheScoredMember> listMember;
        listMember.reserve( entry._mapMemberToScore.size() );
        for ( const auto& [member, score] : entry._mapMemberToScore )
        {
            CacheScoredMember& scored = listMember.emplace_back();
            scored._member            = member;
            scored._score             = score;
        }
        VectorUtil::sort( listMember, Descending<&CacheScoredMember::_score, &CacheScoredMember::_member>{} );
        return listMember;
    }

    // 연산마다 짧은 분기인 switch 디스패처라 나누지 않는다. 연산 하나의 규칙(RESP 와 같은 동작)을 한곳에서 읽는다.
    void MemoryCacheDatabase::executeValue( const CacheRequest& request, MonotonicMilliseconds now, CacheReply& outReply )
    {
        ValueEntry* pValue = findValue( request._key, now );
        switch ( request._operation )
        {
            case CacheOperation::Get:
            {
                if ( pValue == nullptr )
                {
                    outReply._result = ServiceStoreResult::NotFound;
                    break;
                }
                outReply._value.assign( pValue->_bytes.reveal().data(), pValue->_bytes.size() );
                break;
            }
            case CacheOperation::Set:
            {
                // 조건은 키의 종류를 가리지 않는다(RESP `SET NX` · `XX` 와 같다). 값만 보면 IfAbsent 가 정렬 집합을 덮어쓴다
                const bool bExists  = pValue != nullptr || findScoreSet( request._key, now ) != nullptr;
                const bool bBlocked = ( request._condition == CacheCondition::IfAbsent && bExists ) || ( request._condition == CacheCondition::IfPresent && bExists == false );
                if ( bBlocked )
                {
                    outReply._result = ServiceStoreResult::Conflict;
                    break;
                }
                _mapScoreSet.erase( request._key ); // 같은 키의 다른 종류는 덮어쓴다(RESP `SET` 과 같다)
                ValueEntry& entry = _mapValue[request._key];
                entry._bytes      = request._value;
                entry._expiresAt  = MemoryCacheStoreInternal::makeExpiresAt( request._ttl, now );
                break;
            }
            case CacheOperation::Erase:
            {
                const bool bHadValue = pValue != nullptr;
                const bool bHadSet   = findScoreSet( request._key, now ) != nullptr;
                _mapValue.erase( request._key );
                _mapScoreSet.erase( request._key );
                if ( bHadValue == false && bHadSet == false )
                    outReply._result = ServiceStoreResult::NotFound;
                break;
            }
            case CacheOperation::CompareAndSet:
            {
                if ( pValue == nullptr || pValue->_bytes.isEqual( request._expected ) == false )
                {
                    outReply._result = ServiceStoreResult::Conflict;
                    break;
                }
                pValue->_bytes     = request._value;
                pValue->_expiresAt = MemoryCacheStoreInternal::makeExpiresAt( request._ttl, now );
                break;
            }
            case CacheOperation::CompareAndErase:
            {
                if ( pValue == nullptr || pValue->_bytes.isEqual( request._expected ) == false )
                {
                    outReply._result = ServiceStoreResult::Conflict;
                    break;
                }
                _mapValue.erase( request._key );
                break;
            }
            case CacheOperation::Increment:
            {
                if ( pValue == nullptr && findScoreSet( request._key, now ) != nullptr )
                {
                    outReply._result = ServiceStoreResult::Invalid; // 정렬 집합 키의 증감(RESP `INCRBY` 의 WRONGTYPE 과 같다) — 값을 만들면 집합이 가려진다
                    break;
                }
                int64 current = 0;
                if ( pValue != nullptr && MemoryCacheStoreInternal::parseInteger( pValue->_bytes.reveal(), current ) == false )
                {
                    outReply._result = ServiceStoreResult::Invalid; // 정수가 아닌 값(RESP `ERR value is not an integer` 와 같다)
                    break;
                }
                int64 next = 0;
                if ( MemoryCacheStoreInternal::tryAdd( current, request._delta, next ) == false )
                {
                    outReply._result = ServiceStoreResult::Invalid;
                    break;
                }
                if ( pValue == nullptr )
                {
                    ValueEntry& entry = _mapValue[request._key];
                    entry._expiresAt  = MemoryCacheStoreInternal::makeExpiresAt( request._ttl, now ); // 새 창만 만료를 건다
                    pValue            = &entry;
                }
                pValue->_bytes    = MemoryCacheStoreInternal::makeIntegerText( next );
                outReply._integer = next;
                break;
            }
            case CacheOperation::Expire:
            {
                ScoreSetEntry* pScoreSet = findScoreSet( request._key, now );
                if ( pValue == nullptr && pScoreSet == nullptr )
                {
                    outReply._result = ServiceStoreResult::NotFound;
                    break;
                }
                if ( request._ttl <= Duration::zero() ) // RESP `PEXPIRE 0` 과 같이 바로 지운다
                {
                    _mapValue.erase( request._key );
                    _mapScoreSet.erase( request._key );
                    break;
                }
                const MonotonicMilliseconds expiresAt = now + request._ttl;
                if ( pValue != nullptr )
                    pValue->_expiresAt = expiresAt;
                if ( pScoreSet != nullptr )
                    pScoreSet->_expiresAt = expiresAt;
                break;
            }
            default:
            {
                outReply._result = ServiceStoreResult::Invalid;
                break;
            }
        }
    }

    void MemoryCacheDatabase::executeScore( const CacheRequest& request, MonotonicMilliseconds now, CacheReply& outReply )
    {
        if ( findValue( request._key, now ) != nullptr )
        {
            outReply._result = ServiceStoreResult::Invalid; // 값 키에 정렬 집합 연산(RESP `WRONGTYPE`)
            return;
        }
        ScoreSetEntry* pScoreSet = findScoreSet( request._key, now );
        switch ( request._operation )
        {
            case CacheOperation::ScoreSet:
            {
                _mapScoreSet[request._key]._mapMemberToScore[request._member] = request._score;
                break;
            }
            case CacheOperation::ScoreAdd:
            {
                int64 current = 0;
                if ( pScoreSet != nullptr )
                {
                    const auto memberIt = pScoreSet->_mapMemberToScore.find( request._member );
                    if ( memberIt != pScoreSet->_mapMemberToScore.end() )
                        current = memberIt->second;
                }
                const int64 next = current + request._score; // 둘 다 ±2^53 안이라 넘치지 않는다
                if ( next < -ICacheStore::kMaxAbsScore || ICacheStore::kMaxAbsScore < next )
                {
                    outReply._result = ServiceStoreResult::Invalid;
                    break;
                }
                _mapScoreSet[request._key]._mapMemberToScore[request._member] = next;
                outReply._integer                                             = next;
                outReply._score                                               = next;
                break;
            }
            case CacheOperation::ScoreRemove:
            {
                const bool bRemoved = pScoreSet != nullptr && pScoreSet->_mapMemberToScore.erase( request._member ) > 0;
                if ( bRemoved == false )
                    outReply._result = ServiceStoreResult::NotFound;
                break;
            }
            case CacheOperation::ScoreRank:
            {
                outReply._result = ServiceStoreResult::NotFound;
                if ( pScoreSet == nullptr )
                    break;
                const vector<CacheScoredMember> listRanked = makeRanking( *pScoreSet );
                for ( size_t rankIndex = 0; rankIndex < listRanked.size(); ++rankIndex )
                {
                    if ( listRanked[rankIndex]._member != request._member )
                        continue;
                    outReply._result  = ServiceStoreResult::Ok;
                    outReply._integer = static_cast<int64>( rankIndex );
                    outReply._score   = listRanked[rankIndex]._score;
                    break;
                }
                break;
            }
            case CacheOperation::ScoreRange:
            {
                if ( pScoreSet == nullptr )
                    break;
                const vector<CacheScoredMember> listRanked = makeRanking( *pScoreSet );
                const size_t                    beginIndex = MathUtil::min( static_cast<size_t>( request._offset ), listRanked.size() );
                const size_t                    endIndex   = MathUtil::min( beginIndex + static_cast<size_t>( request._count ), listRanked.size() );
                outReply._listMember.assign( listRanked.begin() + static_cast<ptrdiff_t>( beginIndex ), listRanked.begin() + static_cast<ptrdiff_t>( endIndex ) );
                break;
            }
            default:
            {
                outReply._result = ServiceStoreResult::Invalid;
                break;
            }
        }
    }

    void MemoryCacheDatabase::executePublish( const CacheRequest& request, CacheReply& outReply )
    {
        int64 receiverCount = 0;
        for ( auto& [inboxID, inbox] : _mapInbox )
        {
            (void)inboxID;
            if ( VectorUtil::contains( inbox._listChannel, request._key ) == false )
                continue;
            CacheMessage& message = inbox._listMessage.emplace_back();
            message._bytes.assign( request._value.reveal().data(), request._value.size() );
            message._channel = request._key;
            ++receiverCount;
        }
        outReply._integer = receiverCount;
    }
} // namespace sw

namespace sw
{
    MemoryCacheStore::MemoryCacheStore( MemoryCacheDatabase* pDatabase )
        : _replyBuffer{}
        , _pDatabase{ pDatabase }
        , _inboxID{ 0 }
        , _inboxSubscription{ pDatabase->registerInbox( _inboxID ) }
        , _requestIDAllocator{}
        , _bShutdown{ SW_FALSE }
    {
    }

    MemoryCacheStore::~MemoryCacheStore() = default; // 받은편지함은 구독이 지운다(`shutdown` 했으면 이미 풀렸다)

    uint64 MemoryCacheStore::submit( const CacheRequest& request )
    {
        const uint64 requestID = _requestIDAllocator.allocate();
        CacheReply   reply;
        if ( _bShutdown == SW_TRUE )
            reply._result = ServiceStoreResult::Unavailable;
        else if ( request.isWellFormed() == false )
            reply._result = ServiceStoreResult::Invalid;
        else
            reply = _pDatabase->execute( request );
        reply._requestID = requestID;
        reply._operation = request._operation;
        _replyBuffer.push( std::move( reply ) );
        return requestID;
    }

    int32 MemoryCacheStore::pollReplies( vector<CacheReply>& outListReply )
    {
        const int32 replyCount = static_cast<int32>( _replyBuffer.getCount() );
        _replyBuffer.moveAllTo( outListReply );
        return replyCount;
    }

    void MemoryCacheStore::subscribe( string_view channel )
    {
        if ( _bShutdown == SW_FALSE && CacheRequest::isValidKey( channel ) )
            _pDatabase->subscribe( _inboxID, channel );
    }

    void MemoryCacheStore::unsubscribe( string_view channel )
    {
        if ( _bShutdown == SW_FALSE )
            _pDatabase->unsubscribe( _inboxID, channel );
    }

    int32 MemoryCacheStore::pollMessages( vector<CacheMessage>& outListMessage )
    {
        if ( _bShutdown == SW_TRUE )
            return 0;
        return _pDatabase->takeMessages( _inboxID, outListMessage );
    }

    void MemoryCacheStore::shutdown()
    {
        if ( _bShutdown == SW_TRUE )
            return;
        _bShutdown = SW_TRUE;
        _inboxSubscription.reset();
    }
} // namespace sw
