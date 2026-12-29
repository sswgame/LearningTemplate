/**
 * @file SequenceAssetTestAccess.h
 * @brief 테스트가 `SequenceAsset` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"

#if defined( SW_SHIPPING )
    #error "SequenceAssetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SequenceAssetTestAccess @brief `SequenceAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SequenceAssetTestAccess
    {
        static constexpr uint32 getItemTypeCount() { return static_cast<uint32>( SequenceItemType::Count ); }
    };
} // namespace sw
