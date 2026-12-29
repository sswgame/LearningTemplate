/**
 * @file CameraDirectorComponentTestAccess.h
 * @brief 테스트가 `CameraDirectorComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CameraDirectorComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CameraDirectorComponentTestAccess @brief `CameraDirectorComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CameraDirectorComponentTestAccess
    {
        static constexpr const utf8* kUpdateCamera = "updateCamera";

        static void updateCamera( CameraDirectorComponent& self, float32 deltaTime ) { test::ReflectedMethod<void( float32 )>::call( self, kUpdateCamera, deltaTime ); }
    };
} // namespace sw
