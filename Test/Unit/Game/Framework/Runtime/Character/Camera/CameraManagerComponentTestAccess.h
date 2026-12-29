/**
 * @file CameraManagerComponentTestAccess.h
 * @brief 테스트가 `CameraManagerComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"

#if defined( SW_SHIPPING )
    #error "CameraManagerComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CameraManagerComponentTestAccess @brief `CameraManagerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CameraManagerComponentTestAccess
    {
        static void setViewTarget( CameraManagerComponent& self, const GameObjectHandle& target ) { self.setViewTarget( target ); }
        static bool hasPendingView( const CameraManagerComponent& self ) { return self.hasPendingView(); }
        static void updateCamera( CameraManagerComponent& self, float32 deltaTime ) { self.updateCamera( deltaTime ); }
    };
} // namespace sw
