/**
 * @file PinnedValueTestUtil.h
 * @brief 값 하나가 실리는 바이트와 글을 적어 둔 기대값과 견주는 테스트 도우미입니다. 값 형식마다 그 형식 층의 테스트가 부른다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    /** @brief 저작 목적의 기본 문맥에서 값 하나의 쓰기 · 읽기를 기대값과 견줍니다. */
    struct PinnedValueTestUtil
    {
        /** @brief 값 하나의 이진 바이트 · 저장 글 · 사람용 글이 기대값과 같고, 그 바이트와 글이 같은 값으로 읽히는지 봅니다. 한 바이트가 모자라면 읽지 않는다. */
        template <typename T>
        static void expectValue( const T& value, const vector<uint8>& expectedBytes, const utf8* pExpectedText, const utf8* pExpectedLabel )
        {
            const hashed_string typeName = ReflectBuiltinInfo::getReflectTypeName<T>();
            vector<uint8>       bytes;
            SW_EXPECT_TRUE_MSG( ValueSerializer::serializeValueBinary( ValueAddress{ &value }, typeName, bytes, SerializeContext::getDefault( SerializePurpose::Authoring ) ), typeName.c_str() );
            SW_EXPECT_TRUE_MSG( bytes == expectedBytes, typeName.c_str() );
            SW_EXPECT_EQUAL( string( pExpectedText ), ValueSerializer::formatValueText( ValueAddress{ &value }, typeName, SerializeContext::getDefault( SerializePurpose::Authoring ) ) );
            SW_EXPECT_EQUAL( string( pExpectedLabel ), ReflectedValue::make( value ).toText() );

            T      fromBytes{};
            size_t offset{ 0 };
            SW_EXPECT_TRUE( ValueSerializer::deserializeValueBinary( MutableValueAddress{ &fromBytes }, typeName, expectedBytes.data(), expectedBytes.size(), offset, SerializeContext::getDefault( SerializePurpose::Authoring ) ) == FieldReadResult::Read );
            SW_EXPECT_EQUAL( expectedBytes.size(), offset );
            SW_EXPECT_TRUE( fromBytes == value );
            T fromText{};
            SW_EXPECT_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &fromText }, typeName, pExpectedText, SerializeContext::getDefault( SerializePurpose::Authoring ) ) );
            SW_EXPECT_TRUE( fromText == value );

            offset = 0;
            SW_EXPECT_TRUE( ValueSerializer::deserializeValueBinary( MutableValueAddress{ &fromBytes }, typeName, expectedBytes.data(), expectedBytes.size() - 1, offset, SerializeContext::getDefault( SerializePurpose::Authoring ) ) == FieldReadResult::FieldFailed );
            SW_EXPECT_TRUE( fromBytes == value );
        }

        /** @brief @p listText 의 글마다 읽기가 거절되고 값이 그대로인지 봅니다. */
        template <typename T>
        static void expectReject( const T& original, const vector<string>& listText )
        {
            for ( const string& text : listText )
            {
                T value = original;
                SW_EXPECT_FALSE_MSG( ValueSerializer::parseTextValue( MutableValueAddress{ &value }, ReflectBuiltinInfo::getReflectTypeName<T>(), text, SerializeContext::getDefault( SerializePurpose::Authoring ) ), text.c_str() );
                SW_EXPECT_TRUE_MSG( value == original, text.c_str() );
            }
        }
    };
} // namespace sw::test
