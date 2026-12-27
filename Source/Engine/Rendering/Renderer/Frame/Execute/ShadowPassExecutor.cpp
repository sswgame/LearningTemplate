/**
 * @file ShadowPassExecutor.cpp
 * @brief 그림자 패스의 실행 원형입니다 — 깊이 첨부의 역할이 그릴 타일을 고른다(ShadowMap 이면 방향광 캐스케이드, LocalShadowMap 이면 점광 · 스폿 타일).
 * @details 타일 그리기 · 캐시 층(`drawCascadeShadowTiles` · `drawLocalShadowTiles` · `prepareShadowCacheLayer`)은 비 가림 맵 · 가상 그림자와 함께 쓰는 실행기의 일이라 `FrameRecorder` 에 있다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct ShadowPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 그림자 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<ShadowPassExecutor>
    {
        /** @brief 그림자 패스입니다. 깊이 첨부의 역할이 그릴 타일을 고른다(ShadowMap 이면 방향광 캐스케이드, LocalShadowMap 이면 점광 · 스폿 타일). */
        static void executeShadowPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // 클리어 값은 실제로 바인딩하는 뎁스 첨부의 선언에서 읽는다(이름 ShadowMap 으로 찾지 않는다).
            // 깊이 첨부의 역할이 그릴 타일을 고른다 — ShadowMap 이면 방향광 캐스케이드, LocalShadowMap 이면 점광 · 스폿 타일(아틀라스 둘, 감사 RN-4).
            // 그림자 캐시 층은 점광 · 스폿 아틀라스 패스 앞에 다시 그리고(다른 깊이 대상이다) 셰이더 읽기로 돌린다 — 렌더 패스 안에서는 상태를 바꿀 수 없다.
            FramePassContext&    context      = input._context;
            const hashed_string& passDepth    = input._passDepth;
            const bool           bShadows     = recorder._pActiveView->_settings._bShadows == SW_TRUE;
            const bool           bLocalShadow = input._passDesc._resolvedDepthRole == EngineTextureRole::LocalShadowMap;
            const bool           bCacheLayer  = bShadows && bLocalShadow && recorder.prepareShadowCacheLayer( context, passDepth, input._bTransparentBatch );
            recorder.beginDepthOnlyPass( context, passDepth, recorder.getColorLoadFor( passDepth ) );
#if defined( SW_DO_CHECKS )
            RenderDebugRegistrySubsystem* const pDebug     = recorder._state._pRenderDebug;
            const bool                          bRecording = pDebug != nullptr && pDebug->isRecording();
            const bool                          bCounted   = bRecording && recorder.isRenderingExtraView() == false; // 주 시점만 센다
            if ( bShadows && bCounted )
                pDebug->recordShadowViews( recorder.computeShadowTileCountPerView() );
#endif
            // 그림자를 끈 뷰는 지우기만 한다. 깊이 1(가장 멀다)이면 모두 빛을 받는다.
            if ( bShadows && bLocalShadow )
                recorder.drawLocalShadowTiles( context, input._bTransparentBatch, bCacheLayer );
            else if ( bShadows )
                recorder.drawCascadeShadowTiles( context, input._bTransparentBatch );
            // 가닥은 타일의 메시 · 캐시 복원 뒤에 그린다 — 늘 움직이므로 캐시 층에 넣지 않는다.
            if ( bShadows && input._bTransparentBatch == false )
                drawStrandHairShadows( recorder, context, bLocalShadow );
            context.endRenderPass();
        }

        /** @brief 열린 그림자 패스의 타일마다 가닥을 그립니다(@p bLocalShadow 면 점광 · 스폿 타일, 아니면 캐스케이드). */
        static void drawStrandHairShadows( FrameRecorder& recorder, FramePassContext& context, bool bLocalShadow )
        {
            if ( recorder._state._listFrameStrandHair.empty() )
                return;
            const ViewShadowData& shadow    = recorder._pActiveView->_shadow;
            const uint32          tileCount = bLocalShadow ? static_cast<uint32>( recorder._state._frameShadow._listLocalTile.size() )
                                                           : MathUtil::min( shadow._cascadeCount, static_cast<uint32>( shaderslot::kShadowCascadeMax ) );
            for ( uint32 tileIndex = 0; tileIndex < tileCount; ++tileIndex )
            {
                const ShadowTileDraw& tile = bLocalShadow ? recorder._state._frameShadow._listLocalTile[tileIndex] : shadow._arrCascadeTile[tileIndex];
                recorder.beginShadowTile( context, tile );
                if ( recorder.drawStrandHairDepth( context, 2.0f / static_cast<float32>( tile._cell._size ) ) )
                    recorder._state._strandHairRenderer.recordShadowDraw();
            }
            context._drawRoot._matrix = shadow._lightViewProj;
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_shadowExecutor{ "Shadow", &PassExecutorBody<ShadowPassExecutor>::executeShadowPass };
    } // namespace
} // namespace sw
