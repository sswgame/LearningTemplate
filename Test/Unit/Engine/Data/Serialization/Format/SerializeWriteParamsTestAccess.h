/**
 * @file SerializeWriteParamsTestAccess.h
 * @brief 테스트가 `SerializeWriteParams` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"

#include "Foundation/Compression/CompressionCodecType.h"

#if defined( SW_SHIPPING )
    #error "SerializeWriteParamsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SerializeWriteParamsTestAccess @brief `SerializeWriteParams` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SerializeWriteParamsTestAccess
    {
        static constexpr SerializeWriteParams withCompression( const SerializeWriteParams& self, const CompressionCodecType codec )
        {
            SerializeWriteParams params = self;
            params._compression         = codec;
            return params;
        }
    };
} // namespace sw
