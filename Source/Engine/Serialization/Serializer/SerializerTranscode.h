/**
 * @file SerializerTranscode.h
 * @brief 리플렉션 객체 하나를 형식 사이(JSON · XML ↔ 바이너리)로 옮겨 씁니다.
 * @details 세 형식 직렬화기(`BinarySerializer` · `JSONSerializer` · `XMLSerializer`)를 모두 부르므로 값 하나를 다루는 도우미(`ValueSerializer`)가 아니라 이 형식에 둡니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"

namespace sw
{
    struct TypeInfo;

    /** @brief JSON · XML 과 바이너리 사이를 임시 인스턴스 하나를 거쳐 옮겨 씁니다. 글 형식은 `SerializeFormat` 인자로 고릅니다. */
    struct SW_API SerializerTranscode
    {
        /** @brief 글 형식 @p format(JSON · XML)의 @p text 를 바이너리 버퍼로 옮깁니다. 읽지 못하거나 `Binary` 면 false 이고 그때 @p outBinary 는 건드리지 않습니다. */
        static bool transcodeToBinary( string_view text, SerializeFormat format, const TypeInfo& typeInfo, vector<uint8>& outBinary,
                                       const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief 바이너리 데이터를 글 형식 @p format(JSON · XML)으로 옮깁니다. 읽지 못하거나 `Binary` 면 빈 문자열입니다.
         * @param options 글 쓰기 옵션입니다(들여쓰기 `withIndent` 는 JSON 만 본다).
         */
        static string transcodeFromBinary( const uint8* pData, size_t dataSize, const TypeInfo& typeInfo, SerializeFormat format, const SerializeWriteOptions& options = {},
                                           const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
    };
} // namespace sw
