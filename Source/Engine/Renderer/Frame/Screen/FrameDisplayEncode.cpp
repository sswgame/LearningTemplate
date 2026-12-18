/**
 * @file FrameDisplayEncode.cpp
 * @brief HDR 화면 출력입니다 — 장면 출력 RT · SDR UI RT 의 수명과 끝의 UI 합성 · 인코딩 패스(display_encode.hlsl).
 */
#include "pch.h"

#include "Engine/Renderer/Frame/Screen/FrameDisplayEncode.h"

#include "Core/Math/DisplayEncoding.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct FrameDisplayEncodeInternal
        {
            /// display_encode.hlsl 의 루트 상수입니다 — `SwRootConstants` 와 같은 순서 · 크기다.
            struct RootConstants
            {
                uint32  _source{ 0 };
                float32 _sourceWidth{ 0.0f };
                float32 _sourceHeight{ 0.0f };
                float32 _scale{ 1.0f };
                uint32  _quarterTurns{ 0 }; ///< 미리 돌린 백버퍼에 쓸 때의 회전 수(fullscreen.hlsli)
            };
            static_assert( sizeof( RootConstants ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/display_encode.hlsl", shaderslot::cbname::kRootConstants ),
                           "display_encode.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kGPUStructSizes)" );

            /// 장면 출력 RT 의 포맷 — `RenderPassKind::DisplayCompositeUI` · scRGB 인코딩의 고정 포맷과 같다(RenderPassKindInfo.cpp).
            static constexpr RHIFormat kSceneFormat = RHIFormat::R16G16B16A16_FLOAT;
            /// SDR 화면이 신호를 보이는 감마의 역 — display_encode.hlsli `kDisplaySignalGamma` 와 같은 정의다.
            static constexpr float32 kInverseSignalGamma = 1.0f / SW_DISPLAY_SIGNAL_GAMMA;
            /// display_encode.hlsli 가 쓰는 Rec.709 → BT.2020 행렬(binding_slots.hlsli, 행 우선)입니다.
            static constexpr float32 kArrShaderRec709ToRec2020[3][3] = {
                {SW_DISPLAY_REC709_TO_REC2020_00, SW_DISPLAY_REC709_TO_REC2020_01, SW_DISPLAY_REC709_TO_REC2020_02},
                {SW_DISPLAY_REC709_TO_REC2020_10, SW_DISPLAY_REC709_TO_REC2020_11, SW_DISPLAY_REC709_TO_REC2020_12},
                {SW_DISPLAY_REC709_TO_REC2020_20, SW_DISPLAY_REC709_TO_REC2020_21, SW_DISPLAY_REC709_TO_REC2020_22},
            };

            /** @brief 셰이더 행렬이 CPU 거울 `DisplayEncoding::kArrRec709ToRec2020` 과 원소마다 같으면 true 입니다. */
            static constexpr bool isShaderRec709ToRec2020Same()
            {
                for ( uint32 row = 0; row < 3; ++row )
                {
                    for ( uint32 column = 0; column < 3; ++column )
                    {
                        if ( kArrShaderRec709ToRec2020[row][column] != DisplayEncoding::kArrRec709ToRec2020[row][column] )
                            return false;
                    }
                }
                return true;
            }
        };

        // 셰이더 인코딩(display_encode.hlsli, 값은 binding_slots.hlsli)과 CPU 거울 DisplayEncoding(Core 라 셰이더 헤더를 보지 못한다)이 같은 상수를 쓰는지 여기서 견준다.
        // PQ 상수는 분모가 2 의 거듭제곱인 분수라 float 리터럴과 float64 정의가 정확히 같다.
        static_assert( DisplayEncoding::kPQMaxNits == SW_DISPLAY_PQ_MAX_NITS && DisplayEncoding::kScRGBReferenceNits == SW_DISPLAY_SCRGB_REFERENCE_NITS,
                       "display_encode.hlsli 의 휘도 상수가 DisplayEncoding 과 다르다" );
        static_assert( DisplayEncoding::kPQInputExponent == SW_DISPLAY_PQ_M1 && DisplayEncoding::kPQOutputExponent == SW_DISPLAY_PQ_M2, "display_encode.hlsli 의 PQ 지수가 DisplayEncoding 과 다르다" );
        static_assert( DisplayEncoding::kPQOffset == SW_DISPLAY_PQ_C1 && DisplayEncoding::kPQNumeratorScale == SW_DISPLAY_PQ_C2 && DisplayEncoding::kPQDenominatorScale == SW_DISPLAY_PQ_C3,
                       "display_encode.hlsli 의 PQ 계수가 DisplayEncoding 과 다르다" );
        static_assert( FrameDisplayEncodeInternal::isShaderRec709ToRec2020Same(), "display_encode.hlsli 의 Rec.709 → BT.2020 행렬이 DisplayEncoding 과 다르다" );
    } // namespace

    FrameDisplayEncode::FrameDisplayEncode( IRHIDevice* const& pDevice, const FramePSOManager& psoManager )
        : _pDevice{ pDevice }
        , _psoManager{ psoManager }
        , _sceneTarget{}
        , _uiTarget{}
        , _output{}
        , _bClearPending{ SW_FALSE }
    {
    }

    void FrameDisplayEncode::release()
    {
        _sceneTarget.release( _pDevice );
        _uiTarget.release( _pDevice );
        _bClearPending = SW_FALSE;
    }

    RHIFormat FrameDisplayEncode::getSceneFormat()
    {
        return FrameDisplayEncodeInternal::kSceneFormat;
    }

    void FrameDisplayEncode::prepare( uint32 width, uint32 height, const DisplayOutputDesc& output )
    {
        // SDR 은 여기서 물러난다 — RT 도 패스도 없다(비용 0).
        const RHIColorSpace colorSpace = _pDevice != nullptr ? _pDevice->getBackBufferColorSpace() : RHIColorSpace::SRGBNonLinear;
        const bool          bHDR       = colorSpace != RHIColorSpace::SRGBNonLinear && width > 0 && height > 0;
        if ( bHDR == false )
        {
            release();
            return;
        }
        _output = output;

        const RHITextureEnsureResult scene = ensureTarget( _sceneTarget, FrameDisplayEncodeInternal::kSceneFormat, width, height, "DisplaySceneTarget" );
        // UI 는 SDR 화면과 같은 포맷이다(BGRA8 백버퍼면 BGRA8) — 화면에 쓰는 PSO(Canvas · 개발 겹치기 · 렌더 스레드 UI)가 모두 이 포맷으로 만들어져 있다.
        const RHITextureEnsureResult ui = ensureTarget( _uiTarget, _pDevice->getUITargetFormat(), width, height, "DisplayUITarget" );
        if ( scene == RHITextureEnsureResult::Created || ui == RHITextureEnsureResult::Created )
            _bClearPending = SW_TRUE;
    }

    void FrameDisplayEncode::recordPendingClear( IRHICommandList& cmd )
    {
        if ( _bClearPending == SW_FALSE )
            return;
        _bClearPending = SW_FALSE;
        cmd.prepareTextureForRenderTarget( _sceneTarget._texture );
        cmd.clearRenderTargets( RHIRenderPassBeginInfo::color( _sceneTarget._texture, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 1.0f } ).setExtent( RHIPhysicalExtent{ getWidth(), getHeight() } ) );
        cmd.prepareTextureForRenderTarget( _uiTarget._texture );
        cmd.clearRenderTargets( RHIRenderPassBeginInfo::color( _uiTarget._texture, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 0.0f } ).setExtent( RHIPhysicalExtent{ getWidth(), getHeight() } ) );
    }

    RHITextureEnsureResult FrameDisplayEncode::ensureTarget( RHITextureSlot& target, RHIFormat format, uint32 width, uint32 height, const utf8* pDebugName ) const
    {
        RHITextureDesc desc{};
        desc._width             = width;
        desc._height            = height;
        desc._format            = format;
        desc._bIsRenderTarget   = SW_TRUE;
        desc._bIsShaderResource = SW_TRUE;

        const RHITextureEnsureResult result = target.ensure( *_pDevice, desc, pDebugName );
        if ( result == RHITextureEnsureResult::Failed )
            reportFatalError( "Failed to create the HDR display target %# (%#x%#, format %#) - the HDR back buffer cannot be presented", pDebugName, width, height, RHIFormatInfo::getName( format ) );
        return result;
    }

    bool FrameDisplayEncode::isActive() const
    {
        return _uiTarget.isValid() && _pDevice != nullptr && _pDevice->getBackBufferColorSpace() != RHIColorSpace::SRGBNonLinear;
    }

    float32 FrameDisplayEncode::getToneShoulder() const
    {
        if ( isActive() == false )
            return 1.0f;
        // 곡선은 선형 값에 걸고 그 뒤에 부호화하므로 어깨도 선형 휘도 비다(display_encode.hlsli applyToneCurve).
        const float32 peakRatio = _output._maxLuminanceNits / MathUtil::max( _output._paperWhiteNits, 1.0f );
        return MathUtil::max( peakRatio, 1.0f );
    }

    void FrameDisplayEncode::recordToSwapchain( IRHICommandList& cmd )
    {
        if ( isActive() == false )
            return;
        // 1) UI 합성 — UI 신호(1 = 종이 흰색)를 장면 신호(1 = 최대 휘도)로 옮겨 장면 출력 RT 위에 미리 곱한 알파로 섞는다.
        const RHIPipelineStateHandle composePSO = _psoManager.getEnginePSO( RenderPassKind::DisplayCompositeUI );
        // 인코딩 PSO 의 대상 포맷(HDR10 은 R10G10B10A2, scRGB 는 R16F)은 지금 백버퍼의 색 공간으로 고른다. HDR10 ↔ scRGB 로 바뀐 그리지 않은 프레임도 맞는 PSO 를 받는다.
        const RenderPassKind         encodeKind = _pDevice->getBackBufferColorSpace() == RHIColorSpace::HDR10ST2084 ? RenderPassKind::DisplayEncodeHDR10 : RenderPassKind::DisplayEncodeScRGB;
        const RHIPipelineStateHandle encodePSO  = _psoManager.getEnginePSO( encodeKind );
        // 백버퍼가 HDR 이면 셋업이 이 PSO 를 만들었다(모니터 능력이 HDR 일 때 — `FramePSOManager::createPassPSOs`). 없으면 HDR 백버퍼에 낼 길이 없다.
        if ( composePSO == nullptr || encodePSO == nullptr )
            reportFatalError( "HDR display output has no %# PSO - the HDR back buffer cannot be presented", composePSO == nullptr ? RenderPassKind::DisplayCompositeUI : encodeKind );
        const float32 paperWhiteRatio = _output._paperWhiteNits / MathUtil::max( _output._maxLuminanceNits, 1.0f );
        const float32 uiScale         = MathUtil::pow( MathUtil::min( paperWhiteRatio, 1.0f ), FrameDisplayEncodeInternal::kInverseSignalGamma );

        cmd.prepareTextureForShaderRead( _uiTarget._texture );
        cmd.beginRenderPass( RHIRenderPassBeginInfo::color( _sceneTarget._texture, RHIRenderPassLoadOp::Load ).setExtent( RHIPhysicalExtent{ getWidth(), getHeight() } ) );
        drawFullscreen( cmd, composePSO, _uiTarget._srv, uiScale, 0 );
        cmd.endRenderPass();

        // 2) 인코딩 — 장면 출력 RT 를 nits 로 풀어 백버퍼 값(HDR10 PQ · scRGB 선형)으로 쓴다.
        cmd.prepareTextureForShaderRead( _sceneTarget._texture );
        // 이 프레임에 아무도 쓰지 않은 스왑체인 이미지(Vulkan 레이아웃 UNDEFINED)는 Load 로 열 수 없다. 렌더 영역은 이미지 전체다.
        // HDR 이면 이 인코딩이 화면에 쓰는 마지막 그리기라 여기서만 돌린다. 두 RT 는 논리 방향이고(대상이 텍스처라 Identity), 클립 위치만 돌려 미리 돌린 이미지에 쓴다.
        const RHISurfaceRotation rotation{ _pDevice->findTargetTransform( kRHIBackBufferTexture ), _pDevice->getBackBufferExtent() };
        cmd.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 1.0f } ) );
        drawFullscreen( cmd, encodePSO, _sceneTarget._srv, _output._maxLuminanceNits, rotation.getQuarterTurns() );
        cmd.endRenderPass();
        cmd.prepareTextureForRenderTarget( _sceneTarget._texture );
        // 3) UI RT 를 비운다 — 다음 프레임의 화면 쓰기(Canvas · 렌더 스레드 UI)는 Load 로 열고, 아무도 쓰지 않은 프레임은 투명한 UI 를 합성한다.
        cmd.prepareTextureForRenderTarget( _uiTarget._texture );
        cmd.clearRenderTargets( RHIRenderPassBeginInfo::color( _uiTarget._texture, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 0.0f } ).setExtent( RHIPhysicalExtent{ getWidth(), getHeight() } ) );
    }

    void FrameDisplayEncode::drawFullscreen( IRHICommandList& cmd, RHIPipelineStateHandle pso, RHITextureSRVIndex srv, float32 scale, uint32 quarterTurns ) const
    {
        cmd.setPipelineState( pso );
        FrameDisplayEncodeInternal::RootConstants constants{};
        constants._source       = cmd.bindTextureParameter( EngineTextureRole::SourceColor, srv );
        constants._sourceWidth  = static_cast<float32>( getWidth() );
        constants._sourceHeight = static_cast<float32>( getHeight() );
        constants._scale        = scale;
        constants._quarterTurns = quarterTurns;
        cmd.setGraphicsRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
        cmd.draw( 3, 0 );
    }
} // namespace sw
