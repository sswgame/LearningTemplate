/**
 * @file SharedAssetRefTestAccess.h
 * @brief 테스트가 `SharedAssetRef` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#if defined( SW_SHIPPING )
    #error "SharedAssetRefTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SharedAssetRefTestAccess @brief `SharedAssetRef` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SharedAssetRefTestAccess
    {
        /** @brief 테스트가 지은 값을 소유하지 않고 가리키는 참조입니다. @p pAsset 은 참조보다 오래 산다. */
        template <typename T>
        static SharedAssetRef<T> borrow( const T* pAsset )
        {
            return SharedAssetRef<T>{ shared_ptr<const T>{ shared_ptr<const T>{}, pAsset }, nullptr }; // 소유하지 않는 별칭과 판 없음 — `shareLive` 가 캐시 밖 객체에 주는 참조와 같다
        }
    };
} // namespace sw
