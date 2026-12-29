/**
 * @file SkeletonTestAccess.h
 * @brief 테스트가 `Skeleton` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SkeletonTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SkeletonTestAccess @brief `Skeleton` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkeletonTestAccess
    {
        static constexpr const utf8* kApplyVariant = "applyVariant";
        static constexpr const utf8* kToXML = "toXML";

        static bool   applyVariant( Skeleton& self, const SkeletonVariant& variant, const Skeleton& base, string_view sourceLabel ) { return test::ReflectedMethod<bool( const SkeletonVariant&, const Skeleton&, string_view )>::call( self, kApplyVariant, variant, base, sourceLabel ); }
        static string toXML( const Skeleton& self ) { return test::ReflectedMethod<string()>::call( self, kToXML ); }
    };
} // namespace sw
