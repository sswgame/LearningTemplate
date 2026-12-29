/**
 * @file RenderGraphTestAccess.h
 * @brief 테스트가 `RenderGraph` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

#if defined( SW_SHIPPING )
    #error "RenderGraphTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RenderGraphTestAccess @brief `RenderGraph` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderGraphTestAccess
    {
        static void                    importResource( RenderGraph& self, const hashed_string& name, RenderGraphViewableType type, RenderGraphAccess initialAccess ) { self.importResource( name, type, initialAccess ); }
        static bool                    hasPendingAsync( const RenderGraph& self ) { return self.hasPendingAsync(); }
        static bool                    isPendingResource( const RenderGraph& self, const hashed_string& name ) { return self.isPendingResource( name ); }
        static RenderGraphResourceType getResourceType( const RenderGraph& self, const hashed_string& name ) { return self.getResourceType( name ); }
    };
} // namespace sw
