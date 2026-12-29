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
        /** @brief 기억하는 대상 가운데 id 가 @p id 인 것입니다. 없으면 nullptr 입니다. */
        static const AIPerceivedTarget* findTarget( const AIPerception& self, uint64 id )
        {
            for ( const AIPerceivedTarget& target : self.getTargets() )
            {
                if ( target._id == id )
                    return &target;
            }
            return nullptr;
        }
    };
} // namespace sw
