/**
 * @file CacheStoreTestAccess.h
 * @brief 테스트가 값 형식을 거치지 않고 휘발 저장소의 바이트를 쓰고 읽는 길입니다(저장소 구현 · 깨진 값 · 옛 빌드의 바이트를 본다). 배포 코드에는 이 형식이 없다.
 * @details 값 · 요청 · 답 · 메시지의 바이트 칸은 개발 구성 칸(`PROPERTY( Transient )`)으로 읽고 쓴다. 공개 접근자 · friend 는 없다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#include <utility>

namespace sw
{
    struct CacheStoreTestAccess
    {
        static constexpr const utf8* kValueBytesField   = "_bytes";
        static constexpr const utf8* kRequestValueField = "_value";
        static constexpr const utf8* kReplyValueField   = "_value";
        static constexpr const utf8* kMessageBytesField = "_bytes";

        /** @brief 바이트가 든 값입니다(값 형식의 `of` 가 답의 바이트를 그대로 옮긴다). */
        static CacheValue makeValue( const vector<uint8>& bytes ) { return CacheValue::of( makeReply( bytes ) ); }
        static CacheValue makeTextValue( string_view text )
        {
            CacheReply reply;
            test::ReflectedFieldRead::edit<SecretBuffer>( reply, kReplyValueField ).assign( reinterpret_cast<const uint8*>( text.data() ), text.size() );
            return CacheValue::of( reply );
        }
        /** @brief 발행 요청입니다(`CacheRequest::makePublish` 와 같은 칸을 채운다 — 그 함수는 버스만 부른다). */
        static CacheRequest makePublish( string_view channel, vector<uint8> bytes )
        {
            CacheRequest request;
            request._key       = string{ channel };
            request._operation = CacheOperation::Publish;
            test::ReflectedFieldRead::edit<SecretBytes>( request, kRequestValueField ) = SecretBytes( bytes.data(), bytes.size() );
            return request;
        }
        /** @brief 바이트가 든 Get 답입니다(옛 빌드 · 깨진 값을 값 형식에 읽힌다). */
        static CacheReply makeReply( const vector<uint8>& bytes )
        {
            CacheReply reply;
            test::ReflectedFieldRead::edit<SecretBuffer>( reply, kReplyValueField ).assign( bytes.data(), bytes.size() );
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
            const SecretBuffer& value = test::ReflectedFieldRead::readReference<SecretBuffer>( reply, kReplyValueField );
            test::ReflectedFieldRead::edit<SecretBuffer>( copied, kReplyValueField ).assign( value.data(), value.size() );
            return copied;
        }
        static vector<uint8> getBytes( const CacheReply& reply )
        {
            const SecretBuffer& value = test::ReflectedFieldRead::readReference<SecretBuffer>( reply, kReplyValueField );
            return vector<uint8>( value.data(), value.data() + value.size() );
        }
        static vector<uint8> getBytes( const CacheMessage& message )
        {
            const SecretBuffer& bytes = test::ReflectedFieldRead::readReference<SecretBuffer>( message, kMessageBytesField );
            return vector<uint8>( bytes.data(), bytes.data() + bytes.size() );
        }
        static string_view getText( const CacheReply& reply ) { return test::ReflectedFieldRead::readReference<SecretBuffer>( reply, kReplyValueField ).view(); }
        static string_view getText( const CacheMessage& message ) { return test::ReflectedFieldRead::readReference<SecretBuffer>( message, kMessageBytesField ).view(); }
        static const vector<uint8>& getBytes( const CacheValue& value ) { return test::ReflectedFieldRead::readReference<SecretBytes>( value, kValueBytesField ).reveal(); }
    };
} // namespace sw
