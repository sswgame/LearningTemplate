/**
 * @file ReflectedXMLAssetTestAccess.h
 * @brief 테스트가 `ReflectedXMLAsset` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#if defined( SW_SHIPPING )
    #error "ReflectedXMLAssetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ReflectedXMLAssetTestAccess @brief `ReflectedXMLAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectedXMLAssetTestAccess
    {
        /** @brief 데이터 에셋 @p self 를 디스크 파일에서 읽습니다. */
        template <typename TAsset>
        static bool loadFromFile( TAsset& self, const DiskPath& diskPath )
        {
            return ReflectedXMLFile::loadAssetFromDiskFile( diskPath, self );
        }
    };
} // namespace sw
