/**
 * @file SkeletonTestAccess.h
 * @brief 테스트가 `Skeleton` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Animation/Skeletal/Skeleton.h"

#if defined( SW_SHIPPING )
    #error "SkeletonTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SkeletonTestAccess @brief `Skeleton` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkeletonTestAccess
    {
        static bool   applyVariant( Skeleton& self, const SkeletonVariant& variant, const Skeleton& base, string_view sourceLabel ) { return self.applyVariant( variant, base, sourceLabel ); }
        static string toXML( const Skeleton& self ) { return self.toXML(); }
    };
} // namespace sw
