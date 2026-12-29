/**
 * @file AIPerceptionTestAccess.h
 * @brief 테스트가 `AIPerception` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/AI/AIPerception.h"

#if defined( SW_SHIPPING )
    #error "AIPerceptionTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AIPerceptionTestAccess @brief `AIPerception` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AIPerceptionTestAccess
    {
        static const AIPerceivedTarget* findTarget( const AIPerception& self, uint64 id ) { return self.findTarget( id ); }
    };
} // namespace sw
