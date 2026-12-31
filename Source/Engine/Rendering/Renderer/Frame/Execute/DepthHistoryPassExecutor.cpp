/**
 * @file DepthHistoryPassExecutor.cpp
 * @brief 깊이 히스토리와 HZB 의 프레임 패스 실행 원형입니다 — 뷰마다 지난 장면 깊이를 R32 사본으로 옮기고(`DepthHistory`), 그 사본에서 HZB 를 짓는다(`HZBBuild`).
 * @details 옮길 수 있는지 · 짓는지의 판정은 프레임 시작의 자원 등록과 같은 함수를 본다(`FramePassExecutor::canCopyDepthHistory` · `shouldBuildFrameHZB`).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGPUCulling.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

namespace sw
{
    namespace
    {
        struct DepthHistoryPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 깊이 히스토리 · HZB 원형의 몸통입니다. 프레임 패스 실행기의 상태를 쓴다. */
    template <>
    struct PassExecutorBody<DepthHistoryPassExecutor>
    {
        /** @brief 뷰마다 지난 장면 깊이를 깊이 히스토리로 옮기는 풀스크린을 기록합니다(depth_history.hlsl). 프레임 패스 `DepthHistory` 의 일입니다. */
        static void recordDepthHistories( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&            executor     = pass._executor;
            const RenderGraphPassContext& graphContext = pass._graph;
            IRHIPassCommandList&          cmd          = *graphContext.getCommandList();
            if ( executor._pDevice == nullptr )
                return;
            // 주 시점과 추가 뷰: 장면 깊이 첨부는 프레임 사이에 그대로 남아 있다(이번 프레임 뷰 그래프가 쓰기 전이다). 칸은 HZB 와 같다(뷰 번호, 주 시점이 0).
            for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( executor._state._listView.size() ); ++viewIndex )
            {
                executor.recordDepthHistory( graphContext, *executor._state._listView[viewIndex], viewIndex );
            }
            // 비 가림 맵 — 지난 프레임에 그린 맵을 GPU 강수가 읽는 R32 로 옮긴다(뷰 다음 칸). 상태 규칙은 장면 깊이와 같다.
            const uint32 rainSlot = static_cast<uint32>( executor._state._listView.size() );
            if ( executor.canCopyRainOcclusion() && graphContext.isRegistered( ViewGraphResource::getDepthHistory(), rainSlot ) )
            {
                executor.drawDepthCopy( cmd, executor._state._rainOcclusion.getDepth()._srv, executor._state._rainOcclusion.getParticleDepth() );
                graphContext.transition( ViewGraphResource::getDepthHistory(), RenderGraphAccess::UnorderedAccessRead, rainSlot );
            }
        }

        /**
         * @brief 뷰마다 깊이 히스토리(지난 장면 깊이)에서 HZB 를 짓고 주 시점 가림 타일 되읽기를 요청합니다(hzb_build.hlsl). 프레임 패스 `HZBBuild` 의 일입니다.
         * @details 가림 판정을 켠 프레임에 컬링이 있는 백엔드에서만 짓는다(화면 공간 반사는 이번 프레임 깊이로 따로 짓는다 — `recordSceneDepthHZB`). 기록을 버리는 프레임(처음 · 컷)은
         *          지난 깊이가 다른 장면이라 짓지 않는다. 쉬는 추가 뷰는 컬링하지 않으므로 짓지 않는다.
         */
        static void recordFrameHZBs( const FramePassExecuteContext& pass )
        {
            FramePassExecutor&            executor     = pass._executor;
            const RenderGraphPassContext& graphContext = pass._graph;
            if ( executor._pDevice == nullptr )
                return;
            // HZB 는 옮긴 깊이 히스토리(지난 장면 깊이)에서 짓는다 — 컬링(GPUCull 패스)이 `HZB` 를 읽어 이 뒤에 온다. 전이는 그래프가 냈다(`beginFrame` 이 등록한 칸).
            const ComputePipeline pipeline = executor._psoManager.getComputePSO( "HZBBuild" );
            // 지난 프레임 사각형만 읽는다(자동 렌더 배율 — 사각형 밖은 옛 깊이다).
            const auto recordView = [&executor, &graphContext, &pipeline]( FrameViewTarget& view, uint32 viewSlot, bool bWriteTiles )
            {
                if ( executor.shouldBuildFrameHZB( view ) == false )
                    return false;
                const TransientAttachmentPool::Attachment& depth = view.findSceneDepth();
                view._depthHistory._framePyramid =
                    executor._gpuCulling.getOcclusion().record( graphContext, viewSlot, pipeline, view.scaleToPreviousRect( depth._width, true ),
                                                                view.scaleToPreviousRect( depth._height, false ), view._depthHistory._viewProj, bWriteTiles, view );
                return view._depthHistory._framePyramid.isValid();
            };
            // 주 시점만 가림 타일(16 px 밉)도 쓴다 — 게임 스레드의 가림 질의가 되읽는다(복사는 그래프 뒤 `endFrame`).
            for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( executor._state._listView.size() ); ++viewIndex )
            {
                FrameViewTarget& view = *executor._state._listView[viewIndex];
                if ( view._bRenderThisFrame == SW_FALSE )
                    continue;
                const bool bMainView = &view == &executor._state.getMainView();
                if ( recordView( view, viewIndex, bMainView ) && bMainView )
                    view._depthHistory._bOcclusionTilesThisFrame = SW_TRUE;
            }
        }

        static inline const FramePassExecutorRegistration s_depthHistoryExecutor{ "DepthHistory", &PassExecutorBody<DepthHistoryPassExecutor>::recordDepthHistories };
        static inline const FramePassExecutorRegistration s_hzbBuildExecutor{ "HZBBuild", &PassExecutorBody<DepthHistoryPassExecutor>::recordFrameHZBs };
    };
} // namespace sw
