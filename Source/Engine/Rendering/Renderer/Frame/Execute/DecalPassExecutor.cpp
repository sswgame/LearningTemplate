/**
 * @file DecalPassExecutor.cpp
 * @brief DBuffer 데칼의 실행 원형입니다 — DBufferA · B · C 를 지우고 이번 프레임 데칼마다 상자 뒷면을 그려 프리멀티플라이로 쌓는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct DecalPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 데칼 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<DecalPassExecutor>
    {
        /**
         * @brief DBuffer 데칼 패스입니다 — DBufferA · B · C 를 지우고 이번 프레임 데칼(`FrameRenderState::_listFrameDecalDraw`, 그리는 차례)마다 상자 뒷면을 그려 프리멀티플라이로 쌓습니다.
         * @details 베이스 패스(G버퍼 · 포워드 불투명)가 셋을 읽어 셰이딩 전에 표면에 섞는다(언리얼 DBuffer). 데칼이 없는 뷰 · 표면 값 보기는 뷰 패스 고르기가 이 패스를 뺀다.
         */
        static void executeDecalPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // DBuffer 데칼이다(언리얼 DBuffer). 깊이 프리패스 뒤 · 베이스 패스 앞에 DBufferA · B · C 를 지우고(클리어 (0, 0, 0, 1) = 덮지 않음) 데칼마다 상자 뒷면을 그려 프리멀티플라이로 쌓는다.
            // 데칼이 없는 뷰 · 표면 값 보기는 뷰 패스 고르기가 이 패스를 빼고 출력도 없다(베이스 패스가 걸지 않는다). 여기 온 뒤에는 PSO 가 없어도 지우기는 한다 —
            // 출력이 있는데 지우지 않으면 베이스 패스가 지난 프레임 값을 섞는다.
            const RHIPipelineStateHandle                    pso       = recorder._psoManager.getPassPSO( input._passDesc );
            const vector<FrameRenderState::FrameDecalDraw>& listDecal = recorder._state._listFrameDecalDraw;
            FramePassContext&                               context   = input._context;
            recorder.registerDeclaredInputs( context, input._passDesc );
            // 선언한 컬러 출력 셋이 MRT 다(검증 3-9: DBuffer 역할 셋 — 이 차례). 깊이 붙임은 없다(장면 깊이를 입력으로 읽는다).
            hashed_string       arrColor[3];
            RHIRenderPassLoadOp arrLoad[3];
            const uint32        colorCount = static_cast<uint32>( MathUtil::min( input._listDeclaredColor.size(), static_cast<size_t>( 3 ) ) );
            for ( uint32 colorIndex = 0; colorIndex < colorCount; ++colorIndex )
            {
                arrColor[colorIndex] = input._listDeclaredColor[colorIndex]._attachment;
                arrLoad[colorIndex]  = recorder.getColorLoadFor( arrColor[colorIndex] );
            }
            if ( recorder.beginColorPassMrt( context, arrColor, arrLoad, colorCount, hashed_string{}, RHIRenderPassLoadOp::Load ) == false )
                return;
            // 데칼 원소는 셋업이 구조 버퍼 하나에 올렸다(`FrameRenderer::prepareFrameDecals`) — 묶음마다 인스턴스 그리기 하나다. 인스턴스는 차례대로 래스터되므로
            // 프리멀티플라이 쌓기의 순서가 데칼마다 그리던 때와 같다. 에뮬 백엔드는 텍스처를 머티리얼 칸에 걸어야 해서 텍스처가 같은 이웃끼리만 묶는다(네이티브 bindless 는 모두 하나).
            const uint32 decalCount     = static_cast<uint32>( listDecal.size() );
            const bool   bDecalBuffer   = recorder._state._decalBuffer._buffer != nullptr && recorder._state._decalBuffer._srv != kInvalidDescriptorIndex;
            const bool   bCanDrawDecals = pso != nullptr && bDecalBuffer;
            if ( bCanDrawDecals && decalCount > 0 )
            {
                const bool bNativeBindless = recorder._pDevice->supportsNativeBindlessSampling();
                context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Decals, recorder._state._decalBuffer );
                context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::DecalCount ), decalCount );
                const uint32 viewLayerMask = recorder._pActiveView->_settings._renderLayerMask;
                uint32       first         = 0;
                while ( first < decalCount )
                {
                    if ( listDecal[first].isInLayers( viewLayerMask ) == false )
                    {
                        ++first; // 이 뷰의 카메라가 보지 않는 레이어의 데칼
                        continue;
                    }
                    const uint32 end         = FrameRenderState::FrameDecalDraw::findDrawRunEnd( listDecal, first, viewLayerMask, bNativeBindless );
                    context._drawRoot._first = first; // decal.hlsl g_SwDrawFirst
                    context.setPipeline( pso );
                    // 상자 하나 = 삼각형 12 개(정점 버퍼 없이 SV_VertexID — decal.hlsl VSMain), 인스턴스 하나 = 데칼 하나. 앞면은 XML 의 컬(Front)이 버린다(거울 상자는 VSMain 이 감김을 되돌린다).
                    if ( recorder.bindForDraw( context, pso, kInvalidDescriptorIndex, listDecal[first]._arrTextureSRV ) )
                    {
                        context._pCmd->drawInstanced( SW_DECAL_BOX_VERTEX_COUNT, end - first, 0, 0 );
                        SW_PROFILE_COUNT( "RT.Draw.decalDraws", 1 ); // 데칼 인스턴스 그리기 묶음 수(네이티브 bindless 는 패스에 하나)
                    }
                    first = end;
                }
            }
            context.endRenderPass();
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_decalExecutor{ "Decal", &PassExecutorBody<DecalPassExecutor>::executeDecalPass };
    } // namespace
} // namespace sw
