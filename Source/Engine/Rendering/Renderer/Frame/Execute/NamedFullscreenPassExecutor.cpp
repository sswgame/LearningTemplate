/**
 * @file NamedFullscreenPassExecutor.cpp
 * @brief 이름 바인딩 풀스크린 패스(`_type="Fullscreen"`)의 실행 원형입니다 — 입력 · 출력 기록 · 값을 PassCB 끝 칸에 이름으로 걸고 첫 컬러 출력에 풀스크린 삼각형 하나를 그린다.
 * @details 역할로 거는 일반 풀스크린 원형은 GenericFullscreenPassExecutor.cpp 다.
 */
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHITextureParameter.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct NamedFullscreenPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 이름 바인딩 풀스크린 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<NamedFullscreenPassExecutor>
    {
        /** @brief 이름 바인딩 풀스크린 패스(`Fullscreen`)를 그립니다 — 입력 · 출력 기록 · 값을 PassCB 끝 칸에 이름으로 걸고 선언한 컬러 출력에 풀스크린 삼각형 하나를 그린다. */
        static void executeFullscreenPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            // 셰이더가 PassCB 끝에 적은 칸(`SW_PASS_CB_USER_PARAMS`)을 이름으로 채운다: 입력 `g_<입력>Index` · 출력 기록 `g_<출력>HistoryIndex` 는 텍스처 번호, 값 `g_<이름>` 은 패스 상수다.
            // 열쇠는 모두 로드가 intern 했다(`ResolvedAttachment::_indexConstant` · `RenderPassValue::_resolvedConstant`).
            // 텍스처는 입력 차례 다음 기록으로 머티리얼 칸 띠를 빌린다(칸 k). 에뮬 백엔드는 t16+k 에 걸고 셰이더는 서수 k 를, 네이티브는 SRV 번호를 받는다 — 같은 규약을 머티리얼 칸이 이미 쓴다.
            // 엔진 역할은 이름이 정해진 텍스처의 칸이고 여기 입력의 이름은 파이프라인 데이터가 짓는다 — 머티리얼을 읽지 않는 이 패스가 서수로 고르는 머티리얼 띠를 쓴다.
            static_assert( RenderGraphPassDesc::kMaxNamedPassCBParams <= shaderslot::kMaterialTextureCount, "named fullscreen textures must fit the material texture band" );
            FramePassContext&                              context  = input._context;
            const RenderGraphPassDesc&                     passDesc = input._passDesc;
            const RenderGraphPassDesc::ResolvedAttachment& target   = input._listDeclaredColor[0];
            const RHIPipelineStateHandle                   pso      = executor._psoManager.getPassPSO( passDesc );
            if ( pso == nullptr )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.FullscreenPassNotReady", "Fullscreen pass '%#' has no PSO (its shader did not build - see the FramePSOManager error) - it does not run", passDesc._name );
                return;
            }
            // 출력에 섞는 패스는 읽을 것이 하나도 없으면(앞 패스가 이 뷰에서 모두 빠졌다) 얹을 것이 없다 — 출력이 그대로 답이다.
            const TransientAttachmentPool& pool           = context._pView->_transientPool;
            const bool                     bAnyInput      = ContainerUtil::containsIf( passDesc._listResolvedInput, [&pool]( const RenderGraphPassDesc::ResolvedAttachment& sourceInput )
            { return pool.find( sourceInput._attachment )._texture != nullptr; } );
            const bool                     bMissingInputs = bAnyInput == false && passDesc._listResolvedInput.empty() == false;
            if ( bMissingInputs && passDesc._resolvedRenderState.isAnyBlendEnabled() )
                return;
            RHITextureSRVIndex arrNamedSRV[shaderslot::kMaterialTextureCount]{}; // 기본값이 무효 번호다
            const bool         bNativeBindless = executor._pDevice->supportsNativeBindlessSampling();
            uint32             ordinal         = 0;
            // 걸지 않는 칸(이 뷰에서 빠진 패스의 출력 · 버린 기록)은 셰이더가 kInvalidIndex 를 본다.
            const auto bindNamed = [&arrNamedSRV, &ordinal, &context, bNativeBindless]( const hashed_string& indexConstant, RHITextureSRVIndex srv )
            {
                const bool bBound    = srv != kInvalidDescriptorIndex;
                arrNamedSRV[ordinal] = srv;
                context._passValues.setUint( indexConstant, bBound ? RHITextureParameter::makeMaterialSlot( ordinal ).getShaderIndex( bNativeBindless, srv ) : constant::InvalidIndex::kUint32 );
                ++ordinal;
            };
            for ( const RenderGraphPassDesc::ResolvedAttachment& sourceInput : passDesc._listResolvedInput )
            {
                const TransientAttachmentPool::Attachment& source = pool.find( sourceInput._attachment );
                bindNamed( sourceInput._indexConstant, source._texture != nullptr ? source._srv : RHITextureSRVIndex{} );
            }
            if ( target._historyResource.empty() == false )
                bindNamed( target._indexConstant, executor.transitionOutputHistoryForRead( context, passDesc ) );
            for ( const RenderPassValue& value : passDesc._listValue )
            {
                context._passValues.setFloat( value._resolvedConstant, value._resolvedValue );
            }
            // 선언한 컬러 출력 모두에 그린다(첫째가 색, 둘째는 OIT 합성의 반응 마스크).
            if ( executor.beginDeclaredColorPass( input ) == false )
                return;
            executor.drawFullscreen( context, pso, 0, arrNamedSRV );
            context.endRenderPass();
        }

        static inline const ViewPassExecutorRegistration s_namedFullscreenExecutor{ "NamedFullscreen", &PassExecutorBody<NamedFullscreenPassExecutor>::executeFullscreenPass };
    };
} // namespace sw
