/**
 * @file FramePSOManagerTestAccess.h
 * @brief 테스트가 `FramePSOManager` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "FramePSOManagerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FramePSOManagerTestAccess @brief `FramePSOManager` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FramePSOManagerTestAccess
    {
        static constexpr const utf8* kApplyPassRenderState = "applyPassRenderState";

        static const RenderPSOCache& getCache( const FramePSOManager& self ) { return const_cast<FramePSOManager&>( self ).getCache(); }
        static void                  applyPassRenderState( RHIPipelineStateDesc& desc, const hashed_string& passType, const RenderGraphPassDesc* pPassDesc ) { test::ReflectedMethod<void( RHIPipelineStateDesc&, const hashed_string&, const RenderGraphPassDesc* )>::callStatic<FramePSOManager>( kApplyPassRenderState, desc, passType, pPassDesc ); }
    };
} // namespace sw
