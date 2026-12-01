/**
 * @file RenderScaleWatches.cpp
 * @brief 자동 렌더 배율 · 뷰 사각형의 자동화 감시 값입니다(`Render.AutoRenderScale` · `Render.ViewRectWidth` · `Render.ViewRectHeight` · `Render.ViewPoolWidth` ·
 *        `Render.ViewTransientRebuildCount` · `Render.OcclusionTilesBuilt`)과 2 단계 HZB 가림(`Render.OcclusionTwoPhase` · `Render.OcclusionLatePhase`), PSO 대신 그리기(`Render.PSOBaseFallbackBatches*`) · 패스 빼기(`Render.VisibilitySkippedPasses` · `Render.UnreadCulledPasses`) · 대기 LUT 굽기(`Render.SkyLUTBakedPasses`)입니다.
 * @details 시나리오(game/playground/automation/renderscalestep · occlusion_twophase)만 읽는 값이라 렌더러 TU 가 아니라 이 파일에 둔다(`RenderViewWatches.cpp` 와 같은 모양).
 *          배율은 게임 스레드의 패킷 빌더가, 사각형 · 풀 · 가림 타일은 렌더 스레드가 원자값으로 올린 것이다(`FrameRenderer::getPublished*`).
 */
#include "pch.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Renderer/Frame/FrameRenderer.h"
#include "Engine/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Renderer/Frame/Packet/RenderPacketBuilder.h"

#include "EngineDev/Automation/AutomationWatchRegistration.h"

namespace sw
{
    namespace
    {
        /** @brief 주 렌더러 서브시스템입니다. 렌더러가 없는 실행(서버 · 테스트)에는 값이 없다. */
        const FrameRendererSubsystem* findFrameRendererSubsystem()
        {
            return engine::findSubsystem<FrameRendererSubsystem>();
        }

        [[nodiscard]] bool tryGetAutoRenderScale( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( pSubsystem->getPacketBuilder().getLastAutoRenderScale() );
            return true;
        }

        [[nodiscard]] bool tryGetViewRectWidth( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( pSubsystem->getFrameRenderer().getPublishedViewRectWidth() );
            return true;
        }

        [[nodiscard]] bool tryGetViewRectHeight( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( pSubsystem->getFrameRenderer().getPublishedViewRectHeight() );
            return true;
        }

        [[nodiscard]] bool tryGetViewPoolWidth( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( pSubsystem->getFrameRenderer().getPublishedViewPoolWidth() );
            return true;
        }

        [[nodiscard]] bool tryGetViewTransientRebuildCount( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( pSubsystem->getFrameRenderer().getPublishedViewTransientRebuildCount().get() );
            return true;
        }

        [[nodiscard]] bool tryGetOcclusionTilesBuilt( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( pSubsystem->getFrameRenderer().getPublishedOcclusionTilesBuilt() );
            return true;
        }

        [[nodiscard]] bool tryGetOcclusionTwoPhase( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( pSubsystem->getFrameRenderer().getPublishedOcclusionTwoPhase() );
            return true;
        }

        [[nodiscard]] bool tryGetOcclusionLatePhase( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( pSubsystem->getFrameRenderer().getPublishedOcclusionLatePhase() );
            return true;
        }
        /** @brief 주 렌더러가 올린 값 하나를 읽습니다(`FrameRenderer::getPublished*`). 렌더러가 없는 실행에는 값이 없다. */
        template <typename TRead>
        [[nodiscard]] bool readPublished( float64& outValue, TRead read )
        {
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            outValue = static_cast<float64>( read( pSubsystem->getFrameRenderer() ) );
            return true;
        }

        [[nodiscard]] bool tryGetPSOBaseFallbackBatches( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return readPublished( outValue, []( const FrameRenderer& renderer )
            { return renderer.getPublishedPSOBaseFallbackBatches(); } );
        }

        [[nodiscard]] bool tryGetPSOBaseFallbackBatchesTotal( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return readPublished( outValue, []( const FrameRenderer& renderer )
            { return renderer.getPublishedPSOBaseFallbackBatchesTotal().get(); } );
        }

        [[nodiscard]] bool tryGetVisibilitySkippedPasses( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return readPublished( outValue, []( const FrameRenderer& renderer )
            { return renderer.getPublishedVisibilitySkippedPasses(); } );
        }

        [[nodiscard]] bool tryGetUnreadCulledPasses( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return readPublished( outValue, []( const FrameRenderer& renderer )
            { return renderer.getPublishedUnreadCulledPasses(); } );
        }

        [[nodiscard]] bool tryGetSkyLUTBakedPasses( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return readPublished( outValue, []( const FrameRenderer& renderer )
            { return renderer.getPublishedSkyLUTBakedPasses(); } );
        }

        /** @brief 주 시점 컬링 통계 하나를 읽습니다. 읽을 때마다 빠진 수 나누기를 요청한다(렌더 디버거와 같은 길 — 요청한 동안만 컬링이 센다). 아직 값이 없으면 false 다. */
        template <typename TRead>
        [[nodiscard]] bool tryGetCullStats( float64& outValue, TRead read )
        {
            const FrameRendererSubsystem* const pSubsystem = findFrameRendererSubsystem();
            if ( pSubsystem == nullptr )
                return false;
            FrameRenderer& renderer = pSubsystem->getFrameRenderer();
            renderer.requestCullReasons();
            const PassVisibilityReadback::CullStats stats = renderer.getCullStats();
            if ( stats._bValid == SW_FALSE || stats._bCullReasonsValid == SW_FALSE )
                return false;
            outValue = static_cast<float64>( read( stats ) );
            return true;
        }

        [[nodiscard]] bool tryGetCullFrustumCulled( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetCullStats( outValue, []( const PassVisibilityReadback::CullStats& stats )
            { return stats._frustumCulled; } );
        }

        [[nodiscard]] bool tryGetCullOccluded( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetCullStats( outValue, []( const PassVisibilityReadback::CullStats& stats )
            { return stats._occluded; } );
        }

        [[nodiscard]] bool tryGetCullReasonGap( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            // 후보 - 그린 수 - (절두체 밖 + 가림). LOD 크로스페이드 · GPU 메시 입자 빈 칸이 없으면 0 이다.
            return tryGetCullStats( outValue, []( const PassVisibilityReadback::CullStats& stats )
            {
                return static_cast<int64>( stats._candidateInstances ) - static_cast<int64>( stats._visibleInstances ) - static_cast<int64>( stats._frustumCulled ) -
                       static_cast<int64>( stats._occluded );
            } );
        }

        [[nodiscard]] bool tryGetVisibilityFrustumOverrides( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return readPublished( outValue, []( const FrameRenderer& renderer )
            { return renderer.getPassVisibility().getFrustumOverrideFrames().get(); } );
        }

        [[nodiscard]] bool tryGetVisibilityHiddenDrawnFrames( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return readPublished( outValue, []( const FrameRenderer& renderer )
            { return renderer.getPassVisibility().getHiddenDrawnFrames().get(); } );
        }
    } // namespace

    SW_AUTOMATION_WATCH( renderPSOBaseFallbackBatches, "Render.PSOBaseFallbackBatches",
                         "Batch groups drawn last frame with the base material variant while their own PSO was still building (0 = every batch drew its own variant)", &tryGetPSOBaseFallbackBatches, Render );
    SW_AUTOMATION_WATCH( renderPSOBaseFallbackBatchesTotal, "Render.PSOBaseFallbackBatchesTotal", "Batch groups drawn with the base material variant since start (cumulative)",
                         &tryGetPSOBaseFallbackBatchesTotal, Render );
    SW_AUTOMATION_WATCH( renderVisibilitySkippedPasses, "Render.VisibilitySkippedPasses",
                         "Main view passes left out last frame because the batches they need (refraction, distortion) were not seen on screen within EngineConfig _render._passVisibilityHoldFrames",
                         &tryGetVisibilitySkippedPasses, Render );
    SW_AUTOMATION_WATCH( renderUnreadCulledPasses, "Render.UnreadCulledPasses", "Main view passes left out last frame because no running pass read their output", &tryGetUnreadCulledPasses, Render );
    SW_AUTOMATION_WATCH( renderSkyLUTBakedPasses, "Render.SkyLUTBakedPasses",
                         "Atmosphere LUT passes the main view baked last frame (0..4; 0 while the atmosphere, sun and camera stay the same)", &tryGetSkyLUTBakedPasses, Render );
    SW_AUTOMATION_WATCH( renderCullFrustumCulled, "Render.CullFrustumCulled", "Main view instances the GPU cull dropped as outside the frustum (read back a few frames late; reading asks the cull to count)",
                         &tryGetCullFrustumCulled, Render );
    SW_AUTOMATION_WATCH( renderCullOccluded, "Render.CullOccluded", "Main view instances the GPU cull dropped as occluded by the HZB (final test of two-phase occlusion)", &tryGetCullOccluded, Render );
    SW_AUTOMATION_WATCH( renderCullReasonGap, "Render.CullReasonGap",
                         "Candidates minus drawn minus (frustum + occluded) for the main view cull - 0 when no LOD crossfade or empty GPU mesh particle slot is in the scene",
                         &tryGetCullReasonGap, Render );
    SW_AUTOMATION_WATCH( renderVisibilityFrustumOverrides, "Render.VisibilityFrustumOverrides",
                         "Frames since start where the readback still called a batch kind hidden but a batch of it overlapped the main view frustum, so its passes ran (cumulative)",
                         &tryGetVisibilityFrustumOverrides, Render );
    SW_AUTOMATION_WATCH( renderVisibilityHiddenDrawnFrames, "Render.VisibilityHiddenDrawnFrames",
                         "Frames since start where the GPU drew a batch kind whose passes were left out that frame (cumulative, must stay 0)", &tryGetVisibilityHiddenDrawnFrames, Render );
    SW_AUTOMATION_WATCH( renderAutoRenderScale, "Render.AutoRenderScale", "Auto render scale applied to the main view last frame (1 = off; gv_autoRenderScaleForce pins it)",
                         &tryGetAutoRenderScale, Render );
    SW_AUTOMATION_WATCH( renderViewRectWidth, "Render.ViewRectWidth", "Width (px) of the rectangle the main view drew inside its pool last frame", &tryGetViewRectWidth, Render );
    SW_AUTOMATION_WATCH( renderViewRectHeight, "Render.ViewRectHeight", "Height (px) of the rectangle the main view drew inside its pool last frame", &tryGetViewRectHeight, Render );
    SW_AUTOMATION_WATCH( renderViewPoolWidth, "Render.ViewPoolWidth", "Width (px) of the main view attachment pool last frame (an auto scale step must not change it)",
                         &tryGetViewPoolWidth, Render );
    SW_AUTOMATION_WATCH( renderViewTransientRebuildCount, "Render.ViewTransientRebuildCount",
                         "Times the main view attachment pool was rebuilt since start (an auto scale step must not add one)", &tryGetViewTransientRebuildCount, Render );
    SW_AUTOMATION_WATCH( renderOcclusionTilesBuilt, "Render.OcclusionTilesBuilt", "1 when the main view built occlusion tiles last frame (stays on below auto scale 1)",
                         &tryGetOcclusionTilesBuilt, Render );
    SW_AUTOMATION_WATCH( renderOcclusionTwoPhase, "Render.OcclusionTwoPhase",
                         "1 when two-phase HZB occlusion was usable last frame (occlusion on, EngineConfig _render._occlusionCulling, culling and multi-draw-indirect backend)",
                         &tryGetOcclusionTwoPhase, Render );
    SW_AUTOMATION_WATCH( renderOcclusionLatePhase, "Render.OcclusionLatePhase", "1 when the main view recorded the two-phase late occlusion cull last frame (after the depth prepass)",
                         &tryGetOcclusionLatePhase, Render );
} // namespace sw
