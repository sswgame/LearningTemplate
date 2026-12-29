#include "pch.h"

#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"

#include "Core/Algorithm/ContainerUtil.h"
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
                string_view text      = StringUtil::viewBytes( bytes );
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

            using ScoreItem = map<string, int64>::value_type;

            /** @brief 순위 순서의 한 정의입니다: 점수 내림차순, 같은 점수는 멤버 바이트 내림차순. `ScoreRank` 와 `ScoreRange` 가 함께 쓴다. */
            [[nodiscard]] static bool isRankedBefore( const ScoreItem& lhs, const ScoreItem& rhs )
            {
                return lhs.second > rhs.second || ( lhs.second == rhs.second && lhs.first > rhs.first );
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

    MemoryCacheDatabase::MemoryCacheDatabase( ClockReference clock )
        : _clock{ clock }
        , _mutex{}
        , _mapValue{}
        , _mapScoreSet{}
        , _sweepThreshold{ kMinSweepThreshold }
        , _messageBroker{}
    {
    }

    CacheReply MemoryCacheDatabase::execute( const CacheRequest& request )
    {
        CacheReply reply;
        reply._operation = request._operation;
        scoped_lock<mutex>          lock{ _mutex };
        const MonotonicMilliseconds now = _clock.nowMilliseconds(); // 만료는 같은 시계 안의 차이로만 잰다
        if ( _mapValue.size() + _mapScoreSet.size() >= _sweepThreshold )
            removeExpired( now );
        // 키의 종류(값 · 정렬 집합 · 채널)는 연산 목록(`SW_CACHE_OPERATION_LIST`)의 셋째 칸이다 — 그 종류의 `execute<종류>` 가 연산을 맡는다.
        using Execute                          = void ( MemoryCacheDatabase::* )( const CacheRequest&, MonotonicMilliseconds, CacheReply& );
        static constexpr Execute kArrExecute[] = {
#define SW_CACHE_OPERATION_EXECUTE( id, carried, keyType ) &MemoryCacheDatabase::execute##keyType,
            SW_CACHE_OPERATION_LIST( SW_CACHE_OPERATION_EXECUTE )
#undef SW_CACHE_OPERATION_EXECUTE
        };
        const size_t index = static_cast<size_t>( request._operation );
        if ( index < std::size( kArrExecute ) )
            ( this->*kArrExecute[index] )( request, now, reply );
        return reply;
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
        ContainerUtil::removeIf( _mapValue, [now]( const auto& entry )
        { return MemoryCacheStoreInternal::isExpired( entry.second._expiresAt, now ); } );
        ContainerUtil::removeIf( _mapScoreSet, [now]( const auto& entry )
        { return MemoryCacheStoreInternal::isExpired( entry.second._expiresAt, now ) || entry.second._mapMemberToScore.empty(); } );
        const size_t doubledCount = ( _mapValue.size() + _mapScoreSet.size() ) * 2;
        _sweepThreshold           = doubledCount > kMinSweepThreshold ? doubledCount : kMinSweepThreshold;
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
            case CacheOperation::DecrementClamped:
            {
                if ( pValue == nullptr )
                {
                    // 없는 키는 만들지 않는다(음수 셈이 생기지 않는다). 정렬 집합 키는 `Increment` 와 같이 Invalid 다
                    outReply._result = findScoreSet( request._key, now ) != nullptr ? ServiceStoreResult::Invalid : ServiceStoreResult::NotFound;
                    break;
                }
                int64 current = 0;
                if ( MemoryCacheStoreInternal::parseInteger( pValue->_bytes.reveal(), current ) == false )
                {
                    outReply._result = ServiceStoreResult::Invalid;
                    break;
                }
                int64 next = current; // 이미 0 이하인 셈은 건드리지 않는다
                if ( current > 0 )
                    next = current > request._delta ? current - request._delta : 0;
                if ( next != current )
                    pValue->_bytes = MemoryCacheStoreInternal::makeIntegerText( next ); // 만료는 그대로다(RESP `INCRBY` 와 같다)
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
                const auto targetIt = pScoreSet->_mapMemberToScore.find( request._member );
                if ( targetIt == pScoreSet->_mapMemberToScore.end() )
                    break;
                // 순위는 `isRankedBefore` 순서에서 앞서는 멤버 수다 — 집합을 복사해 정렬하지 않고 한 번 훑어 센다
                const int64 rank  = ContainerUtil::countIf( pScoreSet->_mapMemberToScore, [&targetIt]( const MemoryCacheStoreInternal::ScoreItem& item )
                { return MemoryCacheStoreInternal::isRankedBefore( item, *targetIt ); } );
                outReply._result  = ServiceStoreResult::Ok;
                outReply._integer = rank;
                outReply._score   = targetIt->second;
                break;
            }
            case CacheOperation::ScoreRange:
            {
                if ( pScoreSet == nullptr )
                    break;
                const map<string, int64>& mapMemberToScore = pScoreSet->_mapMemberToScore;
                const size_t              beginIndex       = MathUtil::min( static_cast<size_t>( request._offset ), mapMemberToScore.size() );
                const size_t              endIndex         = MathUtil::min( beginIndex + static_cast<size_t>( request._count ), mapMemberToScore.size() );
                if ( beginIndex == endIndex )
                    break;
                // 리더보드 상위 N 읽기가 잦아 집합을 다 정렬 · 복사하지 않는다: 포인터만 모아 앞 endIndex 개만 부분 정렬하고 쪽만 복사한다
                vector<const MemoryCacheStoreInternal::ScoreItem*> listItem;
                listItem.reserve( mapMemberToScore.size() );
                for ( const auto& item : mapMemberToScore )
                {
                    listItem.push_back( &item );
                }
                // NOLINTNEXTLINE(bugprone-nondeterministic-pointer-iteration-order): 포인터 값이 아니라 가리키는 항목을 견준다(`isRankedBefore`)
                std::partial_sort( listItem.begin(), listItem.begin() + static_cast<ptrdiff_t>( endIndex ), listItem.end(),
                                   []( const MemoryCacheStoreInternal::ScoreItem* pLhs, const MemoryCacheStoreInternal::ScoreItem* pRhs )
                { return MemoryCacheStoreInternal::isRankedBefore( *pLhs, *pRhs ); } );
                outReply._listMember.reserve( endIndex - beginIndex );
                for ( size_t index = beginIndex; index < endIndex; ++index )
                {
                    CacheReply::ScoredMember& scored = outReply._listMember.emplace_back();
                    scored._member                   = listItem[index]->first;
                    scored._score                    = listItem[index]->second;
                }
                break;
            }
            default:
            {
                outReply._result = ServiceStoreResult::Invalid;
                break;
            }
        }
    }

    void MemoryCacheDatabase::executePublish( const CacheRequest& request, MonotonicMilliseconds, CacheReply& outReply )
    {
        // 데이터 잠금을 쥔 채 브로커 잠금을 잡는다(브로커는 데이터를 부르지 않아 거꾸로 잡는 길이 없다). 발행 순서가 실행 순서와 같다.
        outReply._integer = _messageBroker.deliver( request._key, [&request]
        {
            CacheMessage message;
            message._bytes.assign( request._value.reveal().data(), request._value.size() );
            message._channel = request._key;
            return message;
        } );
    }

    MemoryCacheStore::MemoryCacheStore( MemoryCacheDatabase* pDatabase )
        : _replyBuffer{}
        , _pDatabase{ pDatabase }
        , _subscriberID{ 0 }
        , _subscriberRegistration{ pDatabase->registerSubscriber( _subscriberID ) }
        , _requestIDAllocator{}
        , _bShutdown{ SW_FALSE }
    {
    }

    MemoryCacheStore::~MemoryCacheStore() = default; // 구독자는 구독이 지운다(`shutdown` 했으면 이미 풀렸다)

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
        return static_cast<int32>( _replyBuffer.takeAll( outListReply ) );
    }

    void MemoryCacheStore::subscribe( string_view channel )
    {
        if ( _bShutdown == SW_FALSE && CacheRequest::isValidKey( channel ) )
            _pDatabase->subscribe( _subscriberID, channel );
    }

    void MemoryCacheStore::unsubscribe( string_view channel )
    {
        if ( _bShutdown == SW_FALSE )
            _pDatabase->unsubscribe( _subscriberID, channel );
    }

    int32 MemoryCacheStore::pollMessages( vector<CacheMessage>& outListMessage )
    {
        if ( _bShutdown == SW_TRUE )
            return 0;
        return _pDatabase->takeMessages( _subscriberID, outListMessage );
    }

    void MemoryCacheStore::shutdown()
    {
        if ( _bShutdown == SW_TRUE )
            return;
        _bShutdown = SW_TRUE;
        _subscriberRegistration.reset();
    }
} // namespace sw
