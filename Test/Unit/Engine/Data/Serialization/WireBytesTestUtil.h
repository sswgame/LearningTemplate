/**
 * @file WireBytesTestUtil.h
 * @brief 넷 메시지 본문과 영속 레코드의 바이트를 C++ 형식 없이 `TypeInfo` 만으로 씁니다. 형식을 모두 훑는 바이트 고정 테스트(`WireBytesTest`)가 쓴다.
 * @details 실제 경로(`NetMessageBodyDesc::writeBody` · `ServiceRecordCodec::encode`)와 같은 바이트인지는 형식을 아는 테스트(`NetBodyTestUtil::expectStrict` · `ServiceRecordCodecTest`)가 견준다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::test
{
    struct WireBytesTestUtil
    {
        /** @brief 메시지 본문 @p pBody(형식 @p type)의 바이트입니다(종류 바이트 · 스키마 해시 없이). 레이아웃 스키마가 없거나 범위 밖 값이면 false 입니다. */
        [[nodiscard]] static bool writeBody( const TypeInfo& type, const void* pBody, vector<uint8>& outBytes )
        {
            const LayoutSchema* pSchema = static_cast<const LayoutSchema*>( type._pLayoutSchema );
            if ( pSchema == nullptr || LayoutSerializer::validateSchema( *pSchema ).has_value() == false )
                return false;
            BitWriter writer;
            // 스키마를 받는 `writeFull` 은 객체의 주소만 쓴다
            const bool bWritten = ReplicatedLayout::writeFull( *pSchema, *static_cast<const uint8*>( pBody ), writer );
            outBytes            = writer.getBytes();
            return bWritten;
        }

        /** @brief 영속 레코드 @p pRecord(형식 @p type)의 저장소 바이트입니다(판 머리 포함). 이진 쓰기가 거절하면 false 입니다. */
        [[nodiscard]] static bool writeRecord( const TypeInfo& type, const void* pRecord, vector<uint8>& outBytes )
        {
            SecretBytes bytes;
            const bool  bWritten = BinarySerializer::serializeSecret( pRecord, type, BinarySerializer::kMaxSecretObjectSize, bytes, SerializeWriteParams::versioned( type._metadata->getVersion() ),
                                                                      SerializeContext::getDefault( SerializePurpose::Snapshot ) );
            outBytes             = bytes.reveal();
            return bWritten;
        }
    };
} // namespace sw::test
