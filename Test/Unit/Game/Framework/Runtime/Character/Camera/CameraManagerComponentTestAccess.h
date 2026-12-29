/**
 * @file CameraManagerComponentTestAccess.h
 * @brief 테스트가 `CameraManagerComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CameraManagerComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CameraManagerComponentTestAccess @brief `CameraManagerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CameraManagerComponentTestAccess
    {
        static constexpr const utf8* kBlendToViewTarget = "blendToViewTarget";

        static constexpr const utf8* kHasPendingView = "hasPendingView";
        static constexpr const utf8* kUpdateCamera = "updateCamera";

        static void setViewTarget( CameraManagerComponent& self, const GameObjectHandle& target ) { test::ReflectedMethod<void( const GameObjectHandle& )>::call( self, kBlendToViewTarget, target ); }
        static bool hasPendingView( const CameraManagerComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kHasPendingView ); }
        static void updateCamera( CameraManagerComponent& self, float32 deltaTime ) { test::ReflectedMethod<void( float32 )>::call( self, kUpdateCamera, deltaTime ); }
    };
} // namespace sw
