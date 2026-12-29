/**
 * @file RenderPassTypeInfoTestAccess.h
 * @brief 테스트가 `RenderPassTypeInfo` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "RenderPassTypeInfoTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RenderPassTypeInfoTestAccess @brief `RenderPassTypeInfo` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderPassTypeInfoTestAccess
    {
        static constexpr const utf8* kWritesVelocityTo = "writesVelocityTo";
        static constexpr const utf8* kGetPassDefine = "getPassDefine";

        static bool          writesVelocityTo( const hashed_string& type, const RenderGraphPassDesc* pPassDesc ) { return test::ReflectedMethod<bool( const hashed_string&, const RenderGraphPassDesc* )>::callStatic<RenderPassTypeInfo>( kWritesVelocityTo, type, pPassDesc ); }
        static const string& getPassDefine( const RenderPassTypeInfo& self ) { return test::ReflectedMethod<const string&()>::call( self, kGetPassDefine ); }
    };
} // namespace sw
