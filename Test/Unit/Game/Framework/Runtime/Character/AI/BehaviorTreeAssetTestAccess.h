/**
 * @file BehaviorTreeAssetTestAccess.h
 * @brief 테스트가 `BehaviorTreeAsset` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "BehaviorTreeAssetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct BehaviorTreeAssetTestAccess @brief `BehaviorTreeAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BehaviorTreeAssetTestAccess
    {
        static constexpr const utf8* kLoadFromDetachedTextWithSource = "loadFromDetachedTextWithSource";

        static bool loadFromDetachedText( BehaviorTreeAsset& self, string_view xmlText, string_view sourceName, DataInheritanceSource& source ) { return test::ReflectedMethod<bool( string_view, string_view, DataInheritanceSource& )>::call( self, kLoadFromDetachedTextWithSource, xmlText, sourceName, source ); }
    };
} // namespace sw
