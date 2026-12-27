/**
 * @file ComputePassExecutor.cpp
 * @brief 파이프라인 컴퓨트 패스(`_type="Compute"`)의 실행 원형입니다 — 첨부를 RW 텍스처로 묶고 출력 크기만큼 디스패치한다(`compute_pass.hlsli` 의 루트 상수).
 * @details 이름 바인딩(`RenderPassInputBinding::Name`)이면 루트 상수를 선언 차례로 채운다. 일반 풀스크린 종류의 컴퓨트 구현은 `FrameRecorder::prepareGenericFullscreenPass` 가 돌린다.
 */
#include "pch.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/BitUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHITextureParameter.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct ComputePassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 파이프라인 컴퓨트 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<ComputePassExecutor>
    {
        /** @brief 파이프라인 컴퓨트 패스입니다. 첨부를 RW 텍스처로 묶고 출력 크기만큼 디스패치합니다(`compute_pass.hlsli` 의 루트 상수). */
        static void executeComputePass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            // compute_pass.hlsli 의 SwRootConstants 와 같은 배치다.
            struct RootConstants
            {
                uint32 _outputIndex{ 0 };
                uint32 _arrInputIndex[2]{ kInvalidDescriptorIndex, kInvalidDescriptorIndex };
                uint32 _width{ 0 };
                uint32 _height{ 0 };
            };
            FramePassContext&                          context  = input._context;
            const RenderGraphPassDesc&                 passDesc = input._passDesc;
            const hashed_string&                       target   = input._listDeclaredColor[0]._attachment;
            ComputePipeline                            pipeline;
            const TransientAttachmentPool::Attachment* pOutput = nullptr;
            if ( recorder.tryGetComputeOutput( input, pipeline, pOutput ) == false )
                return;
            const TransientAttachmentPool::Attachment& output = *pOutput;
            if ( passDesc._inputBinding == RenderPassInputBinding::Name )
            {
                executeNamedComputePass( input, pipeline, output );
                return;
            }
            // 출력 · 입력은 컴퓨트 패스 셰이더의 RW 칸이다(Bindless::storeRwTexture2D · loadRwTexture2D).
            // 출력은 UAV, 입력은 UAV 읽기로 이 패스가 선언했다 — 레벨 콜백이 RW 텍스처 상태로 옮기고, 앞 컴퓨트의 쓰기 뒤면 텍스처 UAV 배리어로 기다린다(`registerPassCallbacks`).
            RootConstants constants{};
            constants._width  = recorder._pActiveView->scaleToRect( output, true ); // 사각형 밖은 디스패치하지 않는다
            constants._height = recorder._pActiveView->scaleToRect( output, false );
            static_assert( SW_COUNT_OF( ComputePassShader::kArrInputSlot ) == SW_COUNT_OF( constants._arrInputIndex ), "compute pass inputs and RW slots differ" );
            const TransientAttachmentPool::Attachment* arrSource[SW_COUNT_OF( constants._arrInputIndex )]{};
            const size_t                               inputCount = passDesc._listResolvedInput.size();
            for ( uint32 inputIndex = 0; inputIndex < inputCount; ++inputIndex )
            {
                arrSource[inputIndex] = &recorder.getActivePool().find( passDesc._listResolvedInput[inputIndex]._attachment );
                if ( arrSource[inputIndex]->_uav == kInvalidDescriptorIndex )
                {
                    SW_LOG_ERROR_ONCE_ID( "FrameRecorder.ComputePassInputNotReady", "Compute pass '%#' input %# has no RW view - it does not run", passDesc._name, inputIndex );
                    return;
                }
            }
            context._pCmd->setComputePipelineState( pipeline._pso );
            constants._outputIndex = context._pCmd->bindComputeRWTexture( ComputePassShader::kOutputSlot, output._uav );
            for ( uint32 inputIndex = 0; inputIndex < inputCount; ++inputIndex )
            {
                constants._arrInputIndex[inputIndex] = context._pCmd->bindComputeRWTexture( ComputePassShader::kArrInputSlot[inputIndex], arrSource[inputIndex]->_uav );
            }
            context._pCmd->setComputeRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
            context._pCmd->dispatchThreads( constants._width, constants._height, 1 );
            // 뒤 패스가 샘플하면 레벨 콜백이 셰이더 읽기로 옮긴다. 컴퓨트가 칠했으니 이번 프레임 첫 렌더 패스가 지우면 안 된다.
            (void)recorder.markAttachmentCleared( target );
        }

        /** @brief 이름 바인딩 컴퓨트 패스(`RenderPassInputBinding::Name`)를 돌립니다 — 루트 상수를 선언 차례로 채워 출력 크기만큼 디스패치한다(`executeComputePass` 가 부른다). */
        static void executeNamedComputePass( const ViewPassExecuteContext& input, const ComputePipeline& pipeline, const TransientAttachmentPool::Attachment& output )
        {
            FrameRecorder& recorder = input._recorder;
            // 루트 상수를 선언 차례로 채운다(`RenderPassInputBinding::Name` — 셰이더의 SwRootConstants 가 같은 차례다): 크기 둘 · 출력 RW · 출력 기록 · 입력 · 값.
            // 기록 · 입력은 그 차례로 머티리얼 칸 띠를 빌린다(`executeFullscreenPass` 와 같은 규약 — 에뮬은 t16+k 에 걸고 서수 k, 네이티브는 SRV 번호). 셰이더는 PassTexture::loadNamed 로 읽는다.
            // 띠에 드는 칸 수는 로드 검증이 본다(`PassNamedTexturesFull`).
            FramePassContext&          context  = input._context;
            const RenderGraphPassDesc& passDesc = input._passDesc;
            uint32                     arrWord[shaderslot::kRootConstantDwords]{};
            uint32                     wordCount = 0;
            const auto                 push      = [&arrWord, &wordCount]( uint32 word )
            {
                if ( wordCount < shaderslot::kRootConstantDwords ) // 로드 검증이 칸 수를 봤다(`countNamedRootConstants`)
                    arrWord[wordCount++] = word;
            };
            IRHIPassCommandList& cmd = *context._pCmd;
            cmd.setComputePipelineState( pipeline._pso );                             // 칸은 PSO 뒤에 건다
            const uint32 width  = recorder._pActiveView->scaleToRect( output, true ); // 사각형 밖은 디스패치하지 않는다
            const uint32 height = recorder._pActiveView->scaleToRect( output, false );
            push( width );
            push( height );
            push( cmd.bindComputeRWTexture( ComputePassShader::kOutputSlot, output._uav ) );
            uint32     ordinal   = 0;
            const auto pushNamed = [&push, &ordinal, &cmd]( bool bBound, RHITextureSRVIndex srv )
            {
                // 걸지 않는 칸(빠진 입력 · 버린 기록)은 무효 번호다 — 셰이더가 기본값을 쓴다. 칸 차례는 그래도 하나 넘긴다.
                push( bBound ? static_cast<uint32>( cmd.bindComputeTextureParameter( RHITextureParameter::makeMaterialSlot( ordinal ), srv ) ) : constant::invalid_index::kUint32 );
                ++ordinal;
            };
            const RenderGraphPassDesc::ResolvedAttachment& target = input._listDeclaredColor[0];
            if ( target._historyResource.empty() == false )
            {
                const RHITextureSRVIndex historySRV = recorder.transitionOutputHistoryForRead( context, passDesc );
                pushNamed( historySRV != kInvalidDescriptorIndex, historySRV );
            }
            for ( const RenderGraphPassDesc::ResolvedAttachment& sourceInput : passDesc._listResolvedInput )
            {
                const TransientAttachmentPool::Attachment& source = recorder.getActivePool().find( sourceInput._attachment );
                pushNamed( source._texture != nullptr, source._srv );
            }
            for ( const RenderPassValue& value : passDesc._listValue )
            {
                push( BitUtil::floatToBits( value._resolvedValue ) );
            }
            cmd.setComputeRootConstants( wordCount, arrWord, 0 );
            cmd.dispatchThreads( width, height, 1 );
            (void)recorder.markAttachmentCleared( target._attachment ); // 컴퓨트가 칠했으니 이번 프레임 첫 렌더 패스가 지우면 안 된다
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_computeExecutor{ "Compute", &PassExecutorBody<ComputePassExecutor>::executeComputePass };
    } // namespace
} // namespace sw
