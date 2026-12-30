/**
 * @file AssetIdentityScanTestAccess.h
 * @brief 테스트가 `AssetIdentityScan` 의 비공개 함수를 부르고 그 층을 색인으로 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityScan.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetIdentityScanTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetIdentityScanTestAccess @brief 파일 목록으로 지은 층과 그 층 하나의 색인입니다. */
    struct AssetIdentityScanTestAccess
    {
        static constexpr const utf8* kCreate = "create";

        static AssetIdentityScan create( const vector<AssetIdentityFile>& listFile, const AssetIdentityRules& rules ) { return test::ReflectedMethod<AssetIdentityScan( const vector<AssetIdentityFile>&, const AssetIdentityRules& )>::callStatic<AssetIdentityScan>( kCreate, listFile, rules ); }
        /** @brief 층 하나를 런타임과 같은 길(`AssetIndex::merge`)로 합칩니다. 같은 GUID · 에셋 id 가 두 번 든 층이면 여기서 진다. */
        static AssetIndex makeIndex( const AssetIdentityScan& scan ) { return std::move( *AssetIndex::merge( vector<AssetIndexLayer>{ scan._layer } ) ); }
    };
} // namespace sw
