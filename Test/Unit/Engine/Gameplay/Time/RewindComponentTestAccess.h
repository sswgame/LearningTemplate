/**
 * @file RewindComponentTestAccess.h
 * @brief 테스트가 `RewindComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Gameplay/Time/RewindComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "RewindComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RewindComponentTestAccess @brief `RewindComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RewindComponentTestAccess
    {
        static constexpr const utf8* kRetiredField = "_bRetired";

        static bool isRetired( const RewindComponent& self ) { return test::ReflectedFieldRead::read<bool>( self, kRetiredField ); }
    };
} // namespace sw
