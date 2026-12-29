// EXPECT-GEN: #if !defined( SW_SHIPPING )
// EXPECT-GEN: struct DescProvider<sw::fixture::DevReflectType>
// EXPECT-GEN: static constexpr PropertyDesc kArrDevProperty[] =
// EXPECT-GEN: offsetof( Self, _hidden )
// EXPECT-GEN: .withDevProperties( kArrDevProperty )
// EXPECT-GEN: static constexpr TypeDesc::DevMethodDesc kArrDevMethod[] =
// EXPECT-GEN: ::sw::DevMethodSignature<decltype( &Self::addHidden )>::kKey
// EXPECT-GEN: ::sw::DevMethodSignature<decltype( &Self::readFixed )>::invoke( ppArgument, pResult, []
// EXPECT-GEN: .withDevMethods( kArrDevMethod )
// EXPECT-GEN: TypeDescFlag::DevReflect
// EXPECT-NOT-TYPE: sw::fixture::DevReflectType
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 개발 전용 형식(`REFLECT( DevReflect )`)은 등록기 전체가 `#if !defined( SW_SHIPPING )` 안이다 — 배포 구성은 이 형식을 모른다.
    REFLECT( DevReflect )
    struct DevReflectType
    {
        REFLECT_BODY( DevReflect );

    private:
        // 개발 메서드(`FUNCTION( TestCallable )`)는 비공개여도 된다 — 서명은 선언에서 읽고 인자 · 반환 형식은 반사 형식이 아니어도 된다.
        FUNCTION( TestCallable )
        void addHidden( uint32 amount, const DevReflectType& other ) { _hidden += amount + other._hidden; }
        FUNCTION( TestCallable )
        static uint32 readFixed() { return 7u; }

        PROPERTY( NoSave )
        uint32 _hidden{ 0 };
    };
} // namespace sw::fixture
