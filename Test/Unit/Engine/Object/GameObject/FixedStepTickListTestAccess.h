/**
 * @file FixedStepTickListTestAccess.h
 * @brief 테스트가 고정 스텝 목록(`FixedStepTickList`)의 구성원 수를 읽는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 운영 코드는 구성원 수를 묻지 않아 공개 API 에 없다(`FixedStepTickList.h`).
 */
#pragma once
#include "Engine/Object/GameObject/Tick/FixedStepTickList.h"

#if defined( SW_SHIPPING )
    #error "FixedStepTickListTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FixedStepTickListTestAccess @brief 고정 스텝 목록의 private 칸을 테스트에 엽니다. */
    struct FixedStepTickListTestAccess
    {
        /** @brief 구성원 수입니다(꺼진 것 포함). */
        static uint32 getMemberCount( const FixedStepTickList& list ) { return static_cast<uint32>( list._mapLocation.size() ); }
    };
} // namespace sw
