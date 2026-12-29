/**
 * @file RenderGraphTestAccess.h
 * @brief 테스트가 `RenderGraph` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "RenderGraphTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RenderGraphTestAccess @brief `RenderGraph` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderGraphTestAccess
    {
        static constexpr const utf8* kImportResource = "importResource";
        static constexpr const utf8* kHasPendingAsync = "hasPendingAsync";
        static constexpr const utf8* kIsPendingResource = "isPendingResource";
        static constexpr const utf8* kGetResourceType = "getResourceType";

        static void                    importResource( RenderGraph& self, const hashed_string& name, RHIViewableType type, RenderGraphAccess initialAccess ) { test::ReflectedMethod<void( const hashed_string&, RHIViewableType, RenderGraphAccess )>::call( self, kImportResource, name, type, initialAccess ); }
        static bool                    hasPendingAsync( const RenderGraph& self ) { return test::ReflectedMethod<bool()>::call( self, kHasPendingAsync ); }
        static bool                    isPendingResource( const RenderGraph& self, const hashed_string& name ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kIsPendingResource, name ); }
        static RenderGraphResourceType getResourceType( const RenderGraph& self, const hashed_string& name ) { return test::ReflectedMethod<RenderGraphResourceType( const hashed_string& )>::call( self, kGetResourceType, name ); }
    };
} // namespace sw
