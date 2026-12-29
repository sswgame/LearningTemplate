#include "pch.h"

#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"

#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"

namespace sw
{
    namespace
    {
        struct ICacheStoreInternal
        {
            static CacheRequest makeKeyed( CacheOperation operation, string_view key )
            {
                CacheRequest request;
                request._key       = string{ key };
                request._operation = operation;
                return request;
            }

            static bool isScoreInRange( int64 score ) { return -ICacheStore::kMaxAbsScore <= score && score <= ICacheStore::kMaxAbsScore; }

            static bool isValidMember( const string& member ) { return member.empty() == false && member.size() <= static_cast<size_t>( OnlineLimit::kMaxKeySize ); }

            // 연산 목록(`SW_CACHE_OPERATION_LIST`)의 둘째 칸마다 하나다 — 그 연산이 싣는 칸의 검사(키 · 값 크기는 `isWellFormed` 가 먼저 본다)
            static bool isWellFormedKeyOnly( const CacheRequest& ) { return true; }
            static bool isWellFormedTTL( const CacheRequest& request ) { return request._ttl >= Duration::zero(); }
            static bool isWellFormedCount( const CacheRequest& request ) { return request._delta > 0; }
            static bool isWellFormedMemberScore( const CacheRequest& request ) { return isValidMember( request._member ) && isScoreInRange( request._score ); }
            static bool isWellFormedMember( const CacheRequest& request ) { return isValidMember( request._member ); }
            static bool isWellFormedRange( const CacheRequest& request ) { return request._offset >= 0 && request._count >= 0; }
        };
    } // namespace

    CacheRequest CacheRequest::makeGet( string_view key )
    {
        return ICacheStoreInternal::makeKeyed( CacheOperation::Get, key );
    }

    CacheValue CacheValue::of( const CacheReply& reply )
    {
        return CacheValue{ SecretBytes( reply._value.data(), reply._value.size() ) };
    }

    CacheValue CacheValue::makeID( uint64 id )
    {
        SW_ASSERT( id != 0 && "a cached id is never 0 - 0 reads as absent" );
        BitWriter writer;
        writer.writeVarUint( id );
        const vector<uint8>& bytes = writer.getBytes();
        return CacheValue{ SecretBytes( bytes.data(), bytes.size() ) };
    }

    bool CacheValue::readID( const CacheReply& reply, uint64& outID )
    {
        if ( reply._result != ServiceStoreResult::Ok )
            return false;
        BitReader    reader( reply._value.data(), static_cast<int32>( reply._value.size() ) );
        const uint64 id = reader.readVarUint();
        if ( reader.hasFailed() || id == 0 )
            return false;
        outID = id;
        return true;
    }

    CacheValue CacheValue::makeMarker()
    {
        const uint8 marker = 1;
        return CacheValue{ SecretBytes( &marker, sizeof( marker ) ) };
    }

    bool CacheValue::readCounter( const CacheReply& reply, int64& outValue )
    {
        if ( reply._result != ServiceStoreResult::Ok )
            return false;
        return StringUtil::parseInt64( reply._value.view(), outValue );
    }

    CacheRequest CacheRequest::makeSet( string_view key, CacheValue value, Duration ttl, CacheCondition condition )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::Set, key );
        request._value       = std::move( value._bytes );
        request._ttl         = ttl;
        request._condition   = condition;
        return request;
    }

    CacheRequest CacheRequest::makeErase( string_view key )
    {
        return ICacheStoreInternal::makeKeyed( CacheOperation::Erase, key );
    }

    CacheRequest CacheRequest::makeCompareAndSet( string_view key, CacheValue expected, CacheValue value, Duration ttl )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::CompareAndSet, key );
        request._expected    = std::move( expected._bytes );
        request._value       = std::move( value._bytes );
        request._ttl         = ttl;
        return request;
    }

    CacheRequest CacheRequest::makeCompareAndErase( string_view key, CacheValue expected )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::CompareAndErase, key );
        request._expected    = std::move( expected._bytes );
        return request;
    }

    CacheRequest CacheRequest::makeIncrement( string_view key, int64 delta, Duration ttlWhenCreated )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::Increment, key );
        request._delta       = delta;
        request._ttl         = ttlWhenCreated;
        return request;
    }

    CacheRequest CacheRequest::makeDecrementClamped( string_view key, int64 count )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::DecrementClamped, key );
        request._delta       = count;
        return request;
    }

    CacheRequest CacheRequest::makeExpire( string_view key, Duration ttl )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::Expire, key );
        request._ttl         = ttl;
        return request;
    }

    CacheRequest CacheRequest::makeScoreSet( string_view key, string_view member, int64 score )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::ScoreSet, key );
        request._member      = string{ member };
        request._score       = score;
        return request;
    }

    CacheRequest CacheRequest::makeScoreAdd( string_view key, string_view member, int64 delta )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::ScoreAdd, key );
        request._member      = string{ member };
        request._score       = delta;
        return request;
    }

    CacheRequest CacheRequest::makeScoreRemove( string_view key, string_view member )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::ScoreRemove, key );
        request._member      = string{ member };
        return request;
    }

    CacheRequest CacheRequest::makeScoreRank( string_view key, string_view member )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::ScoreRank, key );
        request._member      = string{ member };
        return request;
    }

    CacheRequest CacheRequest::makeScoreRange( string_view key, int32 offset, int32 count )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::ScoreRange, key );
        request._offset      = offset;
        request._count       = count;
        return request;
    }

    CacheRequest CacheRequest::makePublish( string_view channel, vector<uint8> messageBytes )
    {
        CacheRequest request = ICacheStoreInternal::makeKeyed( CacheOperation::Publish, channel );
        request._value       = SecretBytes( messageBytes.data(), messageBytes.size() );
        return request;
    }

    bool CacheRequest::isWellFormed() const
    {
        if ( isValidKey( _key ) == false )
            return false;
        const bool bValueFits = _value.size() <= static_cast<size_t>( OnlineLimit::kMaxRecordSize ) &&
                                _expected.size() <= static_cast<size_t>( OnlineLimit::kMaxRecordSize );
        if ( bValueFits == false )
            return false;
        using Check                        = bool ( * )( const CacheRequest& );
        static constexpr Check kArrCheck[] = {
#define SW_CACHE_OPERATION_CHECK( id, carried, keyType ) &ICacheStoreInternal::isWellFormed##carried,
            SW_CACHE_OPERATION_LIST( SW_CACHE_OPERATION_CHECK )
#undef SW_CACHE_OPERATION_CHECK
        };
        const size_t index = static_cast<size_t>( _operation );
        return index < std::size( kArrCheck ) && kArrCheck[index]( *this ); // 열거 밖 값은 깨진 요청
    }

    bool CacheRequest::isValidKey( string_view key )
    {
        return StringUtil::isTokenText( key, OnlineLimit::kMaxKeySize, "_.:/-" );
    }
} // namespace sw
