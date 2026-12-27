/**
 * @file LightingPassExecutor.cpp
 * @brief 디퍼드 조명의 실행 원형입니다 — 타일 분류를 쓸 수 있으면 종류마다 타일 사각형만 그리고, 아니면 일반 풀스크린 한 장(모든 엽 — 같은 그림)이다.
 * @details 분류를 돌릴 수 있는 뷰만 타일 버퍼를 등록한다(`FrameRecorder::isTiledLightingReady` — 뷰 자원 등록이 본다).
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

namespace sw
{
    namespace
    {
        struct LightingPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 디퍼드 조명 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<LightingPassExecutor>
    {
        /** @brief 디퍼드 조명 패스입니다. 타일 분류를 쓸 수 있으면 타일로(`executeTiledLighting`), 아니면 일반 풀스크린 한 장으로 그립니다. */
        static void executeLightingPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            if ( recorder.prepareGenericFullscreenPass( input ) == false )
                return;
            const hashed_string& target = input._listDeclaredColor[0]._attachment;
            // 디퍼드 조명은 타일 분류를 쓸 수 있으면 종류마다 타일 사각형만 그린다 — 아니면 아래 풀스크린 한 장(모든 엽)이다(능력이 정한 길, 같은 그림).
            if ( executeTiledLighting( input, target ) )
                return;
            recorder.executeFullscreenInto( input._context, recorder._psoManager.getPassPSO( input._passDesc ), target );
        }

        /**
         * @brief 디퍼드 조명을 타일 분류로 그립니다(언리얼 Substrate 타일 · 유니티 HDRP 디퍼드 타일). 분류 컴퓨트가 8² 타일마다 종류를 골라 목록 · 간접 인자를 쓰고,
         *        렌더 패스를 열어 종류마다 그 종류의 엽만 컴파일한 PSO 로 타일 사각형을 간접 그리기 한다. 그린 것이 없는 타일은 어느 목록에도 없다.
         * @return 타일로 그렸으면 true 입니다. 분류를 쓸 수 없으면(에뮬 백엔드 · 버퍼 · PSO 없음) false 이고 부르는 쪽이 풀스크린 한 장(모든 엽 — 같은 그림)으로 그린다.
         */
        [[nodiscard]] static bool executeTiledLighting( const ViewPassExecuteContext& input, const hashed_string& target )
        {
            FrameRecorder&   recorder      = input._recorder;
            constexpr uint32 kModeClear    = SW_DEFERRED_TILE_MODE_CLEAR;
            constexpr uint32 kModeClassify = SW_DEFERRED_TILE_MODE_CLASSIFY;

            FramePassContext&                              context      = input._context;
            const RenderGraphPassContext&                  graphPass    = *context._pGraphPass;
            const FrameViewTarget&                         view         = *recorder._pActiveView;
            const RenderGraphPassDesc::ResolvedAttachment* pAlbedoInput = input._passDesc.findInputByRole( EngineTextureRole::GBufferAlbedo );
            // 분류를 돌릴 수 있는 뷰만 등록했다(`registerViewResources` · `isTiledLightingReady`) — 판정을 다시 하지 않는다. 둘은 레벨 콜백이 UAV 로 옮겼다(이 패스의 선언).
            const bool bTileBuffersRegistered = graphPass.isRegistered( ViewGraphResource::getDeferredTileArgs() ) && graphPass.isRegistered( ViewGraphResource::getDeferredTileList() );
            if ( bTileBuffersRegistered == false || pAlbedoInput == nullptr )
                return false;
            const TransientAttachmentPool::Attachment& albedo = recorder.getActivePool().find( pAlbedoInput->_attachment );
            shadermath::DeferredTileRootConstants      constants{};
            constants._width     = view.scaleToRect( albedo, true );
            constants._height    = view.scaleToRect( albedo, false );
            constants._capacity  = view._deferredTileCapacity;
            const uint32 columns = MathUtil::divideAndRoundUp( constants._width, kDeferredTileSize );
            const uint32 rows    = MathUtil::divideAndRoundUp( constants._height, kDeferredTileSize );
            // 목록은 풀 크기로 만들었다 — 사각형은 풀 안이라 넘지 않는다. 넘는다면(풀을 다시 만들기 전 한 프레임) 그 프레임은 풀스크린으로 그린다.
            const bool bTileCountUnusable = columns * rows > view._deferredTileCapacity || columns == 0 || rows == 0;
            if ( albedo._srv == kInvalidDescriptorIndex || bTileCountUnusable )
                return false;

            // 1) 분류 — 간접 인자를 지우고(그룹 하나) 타일마다 그룹 하나. 렌더 패스 밖이다. G버퍼 알베도는 그래프가 이 패스의 입력으로 셰이더 읽기 상태로 옮겨 두었다.
            IRHIPassCommandList&                                cmd = *context._pCmd;
            ComputeShaderParameters<DeferredTileClassifyShader> parameters;
            parameters.set( DeferredTileClassifyShader::TileArgs, graphPass.getBufferUAV( ViewGraphResource::getDeferredTileArgs() ) );
            parameters.set( DeferredTileClassifyShader::TileList, graphPass.getBufferUAV( ViewGraphResource::getDeferredTileList() ) );
            if ( parameters.apply( cmd, recorder._psoManager.getComputePSO( "DeferredTileClassify" ) ) == false )
                return false;
            constants._albedoIndex = cmd.bindComputeTextureParameter( EngineTextureRole::GBufferAlbedo, albedo._srv );
            constants._mode        = kModeClear;
            cmd.setComputeRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
            cmd.dispatchCompute( 1, 1, 1 );
            graphPass.uavBarrier( ViewGraphResource::getDeferredTileArgs() );
            constants._mode = kModeClassify;
            cmd.setComputeRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
            cmd.dispatchCompute( columns, rows, 1 );
            graphPass.transition( ViewGraphResource::getDeferredTileArgs(), RenderGraphAccess::IndirectArgs );
            graphPass.transition( ViewGraphResource::getDeferredTileList(), RenderGraphAccess::ShaderRead );

            // 2) 종류마다 간접 그리기 — 인스턴스 하나가 타일 하나(정점 여섯). 타일 목록은 패스 전용 구조버퍼 칸(t11)에 PSO · 공통 바인딩 뒤에 건다(렌즈 플레어와 같다).
            if ( recorder.beginColorPass( context, target, hashed_string{}, recorder.getColorLoadFor( target ), RHIRenderPassLoadOp::Load ) == false )
                return true;
            context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::DeferredTileCapacity ), view._deferredTileCapacity );
            const RHIBufferSRVIndex tileListSRV = graphPass.getBufferSRV( ViewGraphResource::getDeferredTileList() );
            const RHIBufferHandle   tileArgs    = graphPass.getBuffer( ViewGraphResource::getDeferredTileArgs() );
            for ( uint32 tileClass = 0; tileClass < kDeferredTileClassCount; ++tileClass )
            {
                const RHIPipelineStateHandle tilePSO = recorder._state._deferredTilePSOs.find( recorder._psoManager, tileClass );
                context.setPipeline( tilePSO );
                if ( recorder.bindForDraw( context, tilePSO, kInvalidDescriptorIndex ) == false )
                    continue;
                cmd.bindStructuredBuffer( tileListSRV, shaderslot::kPassBuffer );
                cmd.drawIndirect( tileArgs, tileClass * static_cast<uint32>( sizeof( RHIDrawIndirectCommand ) ), 1, nullptr, 0 );
            }
            context.endRenderPass(); // 렌더 패스 병합 표시(`_bSuspendRenderPass`)를 다른 패스와 같이 따른다
            return true;
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_lightingExecutor{ "Lighting", &PassExecutorBody<LightingPassExecutor>::executeLightingPass };
    } // namespace
} // namespace sw
