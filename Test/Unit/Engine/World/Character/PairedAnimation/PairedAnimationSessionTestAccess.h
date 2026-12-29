/**
 * @file PairedAnimationSessionTestAccess.h
 * @brief 테스트가 `PairedAnimationSession` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Character/PairedAnimation/PairedAnimationSession.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "PairedAnimationSessionTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PairedAnimationSessionTestAccess @brief `PairedAnimationSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PairedAnimationSessionTestAccess
    {
        static constexpr const utf8* kAnchorTimeField = "_anchorTime";

        static float32 getTime( const PairedAnimationSession& self ) { return test::ReflectedFieldRead::read<float32>( self, kAnchorTimeField ); }
    };
} // namespace sw
