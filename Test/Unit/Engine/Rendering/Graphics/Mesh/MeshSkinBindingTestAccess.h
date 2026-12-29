/**
 * @file MeshSkinBindingTestAccess.h
 * @brief 테스트가 `MeshSkinBinding` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MeshSkinBindingTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MeshSkinBindingTestAccess @brief `MeshSkinBinding` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshSkinBindingTestAccess
    {
        static constexpr const utf8* kMatches = "matches";

        static bool matches( const MeshSkinBinding& self, const MeshSkinBinding& other ) { return test::ReflectedMethod<bool( const MeshSkinBinding& )>::call( self, kMatches, other ); }
    };
} // namespace sw
