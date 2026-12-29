/**
 * @file RigAssetTestAccess.h
 * @brief 테스트가 `RigAsset` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Animation/Rig/RigAsset.h"

#if defined( SW_SHIPPING )
    #error "RigAssetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RigAssetTestAccess @brief `RigAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RigAssetTestAccess
    {
        static optional<uint32> findTargetIndex( const RigAsset& self, const hashed_string& name ) { return self.findTargetIndex( name ); }
    };
} // namespace sw
