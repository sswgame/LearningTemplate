/**
 * @file FacialAnimationComponentTestAccess.h
 * @brief 테스트가 `FacialAnimationComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"

#if defined( SW_SHIPPING )
    #error "FacialAnimationComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FacialAnimationComponentTestAccess @brief `FacialAnimationComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FacialAnimationComponentTestAccess
    {
        static const string&    getFacialRigPath( const FacialAnimationComponent& self ) { return self.getFacialRigPath(); }
        static const FacialRig& getFacialRig( const FacialAnimationComponent& self ) { return self.getFacialRig(); }
        static void             runAnimationPhase( FacialAnimationComponent& self, AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context ) { self.runAnimationPhase( phase, skeletalMesh, context ); }
    };
} // namespace sw
