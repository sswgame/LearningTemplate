/**
 * @file RenderFrameSink.cpp
 * @brief 주 렌더러의 프레임 기록(`IRenderFrameSink`)입니다. 프레임 디버거 · 통계 · 그래프 사본은 우편함(`RenderDebugRegistrySubsystem`)에, 픽셀 선택은 검사기(`GPUPixelInspectorSubsystem`)에서, 창이 보는 첨부는 렌더 타깃 목록(`RenderTargetRegistrySubsystem`)에서, 끈 기능은 표시 플래그(`RenderShowFlags`)에서 온다.
 */
#include "pch.h"

#include "Dev/Tools/Client/Render/GPUPixelInspectorSubsystem.h"
#include "Dev/Tools/Client/Render/RenderDebugRegistrySubsystem.h"
#include "Dev/Tools/Client/Render/RenderShowFlags.h"
#include "Dev/Tools/Client/Render/RenderTargetRegistrySubsystem.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameSink.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphSnapshot.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

namespace sw
{
    namespace
    {
        /** @class RenderFrameSink @brief 멤버가 없어 기록 워커가 함께 부릅니다. 상태는 두 서브시스템이 잠금 아래에 든다. */
        class RenderFrameSink final : public IRenderFrameSink
        {
        public:
            void onPacketBuilt( RenderFramePacket& inoutPacket ) const override { RenderShowFlags::applyToPacket( inoutPacket ); }

            void onPassSelected( const RenderPassTypeInfo& type, bool& inoutbEffectOff ) const override { inoutbEffectOff = inoutbEffectOff || RenderShowFlags::isPassHidden( type ); }

            void onFrameBegin( RenderFrameDevSettings& inoutSettings ) const override
            {
                if ( RenderTargetRegistrySubsystem* const pRenderTargets = engine::EngineScopeUtil::findSubsystem<RenderTargetRegistrySubsystem>() )
                {
                    const RenderTargetRegistrySubsystem::FrameRequest request = pRenderTargets->beginFrame();
                    inoutSettings._extractedAttachment                        = request._extractedTarget;
                    inoutSettings._capturedPass                               = request._capturedPass;
                }
                const GPUPixelInspectorSubsystem* const pInspector = engine::EngineScopeUtil::findSubsystem<GPUPixelInspectorSubsystem>();
                if ( pInspector == nullptr )
                    return;
                inoutSettings._messageSelection = pInspector->getSelection();
                string attachment;
                if ( pInspector->tryGetVisualizedAttachment( attachment ) )
                    inoutSettings._visualizedAttachment = hashed_string( attachment ); // 없는 이름도 넘긴다. 렌더러가 그 이름으로 알린다
            }

            void onGraphsReady( const RenderGraph& viewGraph, const RenderGraph& frameGraph, RenderFrameDevSettings& inoutSettings ) const override
            {
                RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return;
                pRegistry->beginFrame( viewGraph.getExecutionOrder() );
                inoutSettings._bRecordDraws = pRegistry->isRecording() ? SW_TRUE : SW_FALSE;
                if ( pRegistry->getGraphCaptureRequest().take() )
                    pRegistry->publishGraphs( { RenderGraphSnapshot::capture( viewGraph, "view" ), RenderGraphSnapshot::capture( frameGraph, "frame" ) } );
            }

            // 삼각형 수는 GPU 컬링 전의 상한이다.
            void onDrawGroup( const RenderDrawGroupParams& params, bool& inoutbIssueDraw ) const override
            {
                RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return;
                uint64 triangleCount = 0;
                for ( const GPUMeshBatch& batch : params._listBatch )
                {
                    triangleCount += computeTriangleCount( batch );
                }
                inoutbIssueDraw = pRegistry->recordDraw( params._passName, params._pso._pso.getPacked(), params._pso._pLayout, params._listBatch.front()._indexCount,
                                                         static_cast<uint32>( params._listBatch.size() ), triangleCount );
                if ( inoutbIssueDraw == false )
                    return;
                pRegistry->recordGroupBreak( params._break );
                for ( const GPUMeshBatch& batch : params._listBatch )
                {
                    pRegistry->recordBatch( batch._mesh->getSourceAssetHash(), batch._mesh->getSourceAsset().view(), getMaterialName( params._scene, batch ), computeTriangleCount( batch ) );
                }
            }

            void onShadowViews( uint32 viewCount ) const override
            {
                if ( RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>() )
                    pRegistry->recordShadowViews( viewCount );
            }

            void onFrameEnd() const override
            {
                if ( RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>() )
                    pRegistry->endFrame();
            }

        private:
            static uint64 computeTriangleCount( const GPUMeshBatch& batch ) { return static_cast<uint64>( batch._indexCount / 3u ) * batch._visibleCapacity; }

            /** @brief 배치의 머티리얼 이름입니다. 머티리얼이 없거나 이름을 싣지 않는 구성(벤치)이면 "(none)" 입니다. */
            static string_view getMaterialName( [[maybe_unused]] const GPUScene& scene, [[maybe_unused]] const GPUMeshBatch& batch )
            {
#if defined( SW_DO_CHECKS )
                const vector<GPUMaterialGroup>& listGroup    = scene.getMaterialGroups();
                const bool                      bHasMaterial = batch._materialGroup < listGroup.size() && batch._materialIndex < listGroup[batch._materialGroup]._listEntry.size();
                if ( bHasMaterial )
                {
                    const shared_ptr<const MaterialRenderSnapshot>& data = listGroup[batch._materialGroup]._listEntry[batch._materialIndex]._binding._data;
                    if ( data != nullptr && data->_debugName.empty() == false )
                        return data->_debugName.c_str();
                }
#endif
                return "(none)";
            }
        };

        const RenderFrameSink                                                s_renderFrameSink{};
        const DevCallRegistration<&DevCallTable::_renderFrame>::AutoRegister s_renderFrameSinkAutoRegister{ &s_renderFrameSink };
    } // namespace
} // namespace sw
