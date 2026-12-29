/**
 * @file FacialAnimationComponentTestAccess.h
 * @brief 테스트가 `FacialAnimationComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "FacialAnimationComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FacialAnimationComponentTestAccess @brief `FacialAnimationComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FacialAnimationComponentTestAccess
    {
        static constexpr const utf8* kGetFacialRigPath = "getFacialRigPath";
        static constexpr const utf8* kGetFacialRig = "getFacialRig";
        static constexpr const utf8* kRunAnimationPhase = "runAnimationPhase";

        static const string&    getFacialRigPath( const FacialAnimationComponent& self ) { return test::ReflectedMethod<const string&()>::call( self, kGetFacialRigPath ); }
        static const FacialRig& getFacialRig( const FacialAnimationComponent& self ) { return test::ReflectedMethod<const FacialRig&()>::call( self, kGetFacialRig ); }
        static void             runAnimationPhase( FacialAnimationComponent& self, AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context ) { test::ReflectedMethod<void( AnimationPhase, SkeletalMeshComponent&, const AnimationFrameContext& )>::call( self, kRunAnimationPhase, phase, skeletalMesh, context ); }
    };
} // namespace sw
