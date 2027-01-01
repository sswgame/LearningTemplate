/**
 * @file NetBodyTestUtil.h
 * @brief 넷 메시지 본문(`NetMessageBodyDesc`)의 왕복 · 잘림 · 남는 바이트 · 범위 밖을 메시지마다 같은 규칙으로 확인합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeLookupCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Layout/LayoutSerializerTestAccess.h"
#include "Unit/Engine/Data/Serialization/WireBytesTestUtil.h"

namespace sw::test
{
    struct NetBodyTestUtil
    {
        /** @brief 메시지 표에 줄이 없는 형식(판 복제가 바이트로 싣는 상태 · 명령)을 아래 확인에 넘길 때의 서술자입니다. */
        template <typename TBody>
        using MessageOf = NetMessageBodyDesc<TBody, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, TBody>;

        /** @brief @p payload 를 스키마 해시와 함께 쓴 바이트입니다(판 복제 메시지가 본문의 바이트 칸에 싣는 것). */
        template <typename TPayload>
        static vector<uint8> packPayload( const TPayload& payload )
        {
            BitWriter writer;
            SW_EXPECT_TRUE( LayoutSerializer::write( payload, writer ) );
            return writer.getBytes();
        }

        /** @brief 나눠 보내는 상태 @p payload 가 쓴 바이트에서 같은 값으로 돌아오는지 봅니다. 크기가 신뢰 메시지 하나를 넘어도 된다. */
        template <typename TPayload>
        static void expectPayloadRoundTrips( const TPayload& payload )
        {
            const vector<uint8> bytes = packPayload( payload );
            TPayload            received{};
            SW_EXPECT_TRUE( LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), received ) == LayoutReadResult::Ok );
            SW_EXPECT_TRUE( sw::LayoutSerializerTestAccess::equals( payload, received ) );
        }

        /** @brief 종류 바이트 없이 본문만 쓴 바이트입니다. 쓰지 못하면 확인이 진다. */
        template <typename TMessage>
        static vector<uint8> write( const typename TMessage::Body& body )
        {
            BitWriter writer;
            SW_EXPECT_TRUE( TMessage::writeBody( body, writer ) );
            return writer.getBytes();
        }

        /** @brief 앞 @p byteCount 바이트를 본문 하나로 읽습니다. */
        template <typename TMessage>
        [[nodiscard]] static bool read( const vector<uint8>& bytes, size_t byteCount, typename TMessage::Body& outBody )
        {
            BitReader reader( bytes.data(), static_cast<int32>( byteCount ) );
            return TMessage::readBody( reader, outBody );
        }

        /** @brief @p body 가 같은 값으로 돌아오고, 어느 바이트에서 잘려도 · 뒤에 한 바이트가 더 붙어도 거절되는지 봅니다. */
        template <typename TMessage>
        static void expectStrict( const typename TMessage::Body& body )
        {
            vector<uint8>           bytes = write<TMessage>( body );
            typename TMessage::Body received{};
            SW_EXPECT_TRUE( read<TMessage>( bytes, bytes.size(), received ) );
            SW_EXPECT_TRUE( sw::LayoutSerializerTestAccess::equals( body, received ) );
            // 바이트 고정 테스트(`WireBytesTest`)가 형식 없이 쓰는 길이 이 메시지의 실제 쓰기와 같은 바이트를 낸다
            const TypeInfo* pBodyType = TypeLookupCache{}.find( ReflectTypeName::typeFullyQualifiedName<typename TMessage::Body>() );
            vector<uint8>   reflectedBytes;
            SW_EXPECT_TRUE( pBodyType != nullptr && WireBytesTestUtil::writeBody( *pBodyType, &body, reflectedBytes ) );
            SW_EXPECT_TRUE( reflectedBytes == bytes );
            size_t acceptedShortCount = 0;
            for ( size_t byteCount = 0; byteCount < bytes.size(); ++byteCount )
            {
                typename TMessage::Body truncated{};
                acceptedShortCount += read<TMessage>( bytes, byteCount, truncated ) ? 1u : 0u;
            }
            SW_EXPECT_EQUAL( size_t{ 0 }, acceptedShortCount );
            bytes.push_back( 0 );
            SW_EXPECT_FALSE( read<TMessage>( bytes, bytes.size(), received ) );
        }

        /** @brief 상한 · 범위를 넘은 @p body 는 쓰지 못합니다. 부르는 케이스가 `SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" )` 를 적는다. */
        template <typename TMessage>
        static void expectWriteRefused( const typename TMessage::Body& body )
        {
            BitWriter writer;
            SW_EXPECT_FALSE( TMessage::writeBody( body, writer ) );
        }

        /** @brief 손으로 짠 비트(조작한 상대의 흉내)를 값 때문에 거절하는지 봅니다 — 스트림이 모자라서 진 것이면 확인이 진다. 나쁜 값 뒤의 칸도 채워 넘긴다. */
        template <typename TMessage>
        static void expectReadRefused( const BitWriter& crafted )
        {
            typename TMessage::Body received{};
            BitReader               reader( crafted.getBytes().data(), crafted.getByteCount() );
            SW_EXPECT_FALSE( TMessage::readBody( reader, received ) );
            SW_EXPECT_FALSE( reader.hasFailed() );
        }
    };
} // namespace sw::test
