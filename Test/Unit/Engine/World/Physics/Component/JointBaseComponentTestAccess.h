/**
 * @file JointBaseComponentTestAccess.h
 * @brief 테스트가 `JointBaseComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Base/PhysicsHandle.h"
#include "Engine/World/Physics/Component/JointBaseComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "JointBaseComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct JointBaseComponentTestAccess @brief `JointBaseComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct JointBaseComponentTestAccess
    {
        static constexpr const utf8* kGetJointHandle = "getJointHandle";

        static PhysicsJointHandle getJointHandle( const JointBaseComponent& self ) { return test::ReflectedMethod<PhysicsJointHandle()>::call( self, kGetJointHandle ); }
    };
} // namespace sw
