/**
 * @file CacheStoreTestAccess.h
 * @brief 테스트가 값 형식을 거치지 않고 휘발 저장소의 바이트를 쓰고 읽는 길입니다(저장소 구현 · 깨진 값 · 옛 빌드의 바이트를 본다). 배포 코드에는 이 형식이 없다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"

#include <utility>

namespace sw
{
    struct CacheStoreTestAccess
    {
        static CacheValue   makeValue( const vector<uint8>& bytes ) { return CacheValue{ SecretBytes( bytes.data(), bytes.size() ) }; }
        static CacheValue   makeTextValue( string_view text ) { return CacheValue{ SecretBytes( text.data(), text.size() ) }; }
        static CacheRequest makePublish( string_view channel, vector<uint8> bytes ) { return CacheRequest::makePublish( channel, std::move( bytes ) ); }
        /** @brief 바이트가 든 Get 답입니다(옛 빌드 · 깨진 값을 값 형식에 읽힌다). */
        static CacheReply makeReply( const vector<uint8>& bytes )
        {
            CacheReply reply;
            reply._value.assign( bytes.data(), bytes.size() );
            return reply;
        }
        /** @brief 답의 사본입니다. 답은 복사할 수 없어(값이 지우는 버퍼다) 테스트가 받은 답을 모아 둘 때 쓴다. */
        static CacheReply copyReply( const CacheReply& reply )
        {
            CacheReply copied;
            copied._listMember = reply._listMember;
            copied._requestID  = reply._requestID;
            copied._integer    = reply._integer;
            copied._score      = reply._score;
            copied._result     = reply._result;
            copied._operation  = reply._operation;
            copied._value.assign( reply._value.data(), reply._value.size() );
            return copied;
        }
        static vector<uint8>        getBytes( const CacheReply& reply ) { return vector<uint8>( reply._value.data(), reply._value.data() + reply._value.size() ); }
        static vector<uint8>        getBytes( const CacheMessage& message ) { return vector<uint8>( message._bytes.data(), message._bytes.data() + message._bytes.size() ); }
        static string_view          getText( const CacheReply& reply ) { return reply._value.view(); }
        static string_view          getText( const CacheMessage& message ) { return message._bytes.view(); }
        static const vector<uint8>& getBytes( const CacheValue& value ) { return value._bytes.reveal(); }
    };
} // namespace sw
