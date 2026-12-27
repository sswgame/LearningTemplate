/**
 * @file RenderPassKindInfo.h
 * @brief 패스 종류 하나에 대한 사실을 한 항목에 모은 테이블입니다. 종류의 정체는 줄의 이름이다(파이프라인 XML 의 `_type`).
 * @details 기본 셰이더, PSO 상태, 패스 define, 그리는 대상(씬 메시, 풀스크린, 컴퓨트), 입력 계약이 여기 있습니다.
 *          엔진 PSO 등록(`FrameRenderer::ensurePassResources`), 셰이더 쿠킹 요청(`ShaderBatchCooker`), 패스 실행
 *          (`FrameRecorder::executePass`), 파이프라인 검증(`RenderPipelineAsset::validate`)이 모두 이 테이블을 이름으로 읽습니다(`RenderPassKindInfo::find( "GPUCull" )`).
 *          패스 종류를 하나 추가하려면 표(`RenderPassKindTable::makeTable`)에 줄 하나를 더합니다 — 고치는 곳은 그 줄 하나다. 뷰에서 켜지는 조건(`viewCondition`)과 실행 원형(`executor`)도 그 줄이 고른다.
 *          새 실행 원형이 필요할 때만 실행기의 원형 표(`FrameRecorder::findPassExecutor` · `FramePassRecorder::findPassExecutor`)에 줄을 더한다. 줄이 적은 이름이 그 표에 없으면 static_assert 가 멈춘다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineSharedPCH.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/Debug/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassEngineResource.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "shared/lighting/deferred_tile_class.hlsli"

namespace sw
{
    struct ComputeShaderParameterInfo;
    struct ComputeShaderParameterTable;
    enum class ShaderStage : uint8; // ShaderCompiler.h — 스테이지 목록(`RenderPassShaderStage`)만 쓰므로 컴파일러 헤더를 끌어오지 않는다
    /**
     * @brief G버퍼 패스가 머티리얼 셰이더에 추가하는 define 입니다. 픽셀 출력 서명을 MRT 로 바꿉니다.
     * @details 머티리얼이 셰이더 경로를 정하므로 디퍼드의 G버퍼 패스도 머티리얼의 `.hlsl` 로 그립니다. 그 셰이더가
     *          `SV_TARGET` 하나만 내면 노멀 타깃이 클리어 값 그대로 남고, 디퍼드 조명은 화면 전체를 같은 노멀로 계산합니다.
     *          언리얼이 같은 머티리얼을 패스별 셰이더 타입으로 감싸는 역할을 이 엔진에서는 define 이 맡습니다.
     * @note 이 문자열과 `binding.hlsli` 의 `#if defined( SW_PASS_GBUFFER )` 가 어긋나면 컴파일은 되고 화면만 틀린다.
     */
    inline constexpr const utf8* kPassGBufferDefine = "SW_PASS_GBUFFER=1";

    /**
     * @brief 깊이 프리패스가 그림자와 같은 셰이더 파일(shadow_depth.hlsl)을 카메라 행렬로 그리게 하는 define 입니다.
     * @details 이 define 이 없으면 프리패스가 광원 행렬(`g_LightViewProj`)로 그려 장면 깊이에 광원 공간의 깊이가 들어갑니다.
     *          언리얼의 EarlyZ 패스, 유니티 URP 의 Depth Priming 에 해당합니다.
     */
    inline constexpr const utf8* kPassDepthPrepassDefine = "SW_PASS_DEPTH_PREPASS=1";

    /** @brief SSAO 패스가 G버퍼 노멀 대신 장면 깊이에서 노멀을 복원하게 하는 퍼뮤테이션입니다(gtao.hlsl). 포워드 파이프라인이 XML 에 적는다(로드 검증이 노멀 입력과 짝을 본다). */
    inline constexpr const utf8* kAmbientOcclusionNormalFromDepthDefine = "SW_AO_NORMAL_FROM_DEPTH=1";

    /**
     * @brief 메시 외곽선 패스가 머티리얼 셰이더에 추가하는 define 입니다. 정점을 노멀 방향으로 밀고 외곽선 색 하나를 내는 퍼뮤테이션을 고릅니다(toon.hlsl).
     */
    inline constexpr const utf8* kPassMeshOutlineDefine = "SW_PASS_MESH_OUTLINE=1";
    /** @brief 메시 외곽선 깊이 패스의 define 입니다. 외곽선과 같은 자리로 정점을 밀고 색은 내지 않는다(binding.hlsli 가 `SW_PASS_MESH_OUTLINE` 도 켠다). */
    inline constexpr const utf8* kPassMeshOutlineDepthDefine = "SW_PASS_MESH_OUTLINE_DEPTH=1";

    /** @brief 감각 모드 강조 패스가 강조 셰이더(highlight_outline.hlsl)에 추가하는 define 입니다. Sense 인스턴스만 남기는 퍼뮤테이션을 고릅니다. */
    inline constexpr const utf8* kPassHighlightSenseDefine = "SW_PASS_HIGHLIGHT_SENSE=1";
    /** @brief 실루엣 마스크 패스의 define 입니다. 실루엣 인스턴스를 껍질 없이 그리고 외곽선 실루엣은 가장 가까운 깊이를 낸다. */
    inline constexpr const utf8* kPassHighlightOccludedMaskDefine = "SW_PASS_HIGHLIGHT_OCCLUDED_MASK=1";
    /** @brief 실루엣 그리기 패스의 define 입니다. 단색 실루엣은 몸 그대로, 외곽선 실루엣은 껍질을 밀어 불투명도와 함께 그린다. */
    inline constexpr const utf8* kPassHighlightOccludedDefine = "SW_PASS_HIGHLIGHT_OCCLUDED=1";

    /**
     * @brief 블룸 다운샘플 패스가 블룸 셰이더(post_bloom.hlsl)에 추가하는 define 입니다. 합성 대신 반해상도의 밝은 부분만 내는 퍼뮤테이션을 고릅니다.
     * @details 언리얼의 블룸 셋업과 다운샘플 체인처럼 밝은 부분은 낮은 해상도에서 구하고, Bloom 패스가 원래 해상도에서 업샘플해 더합니다.
     */
    inline constexpr const utf8* kPassBloomDownsampleDefine = "SW_PASS_BLOOM_DOWNSAMPLE=1";

    /** @brief 블룸 업 단계(`BloomUpsample`)가 블룸 셰이더(post_bloom.hlsl)에 추가하는 define 입니다. 아래 단계를 텐트로 키워 산란만큼 섞는 퍼뮤테이션을 고릅니다. */
    inline constexpr const utf8* kPassBloomUpsampleDefine = "SW_PASS_BLOOM_UPSAMPLE=1";

    /** @brief 볼륨 안개 누적 패스가 volumetric_fog.hlsl 에 추가하는 define 입니다. 없으면 같은 파일이 froxel 주입이다(`VolumetricFogIntegrate`). */
    inline constexpr const utf8* kPassVolumetricFogIntegrateDefine = "SW_PASS_VOLUMETRIC_FOG_INTEGRATE=1";

    /**
     * @brief 화면 속도 출력(Velocity 역할 컬러 출력)을 선언한 불투명 지오메트리 패스가 셰이더에 추가하는 define 입니다. 포워드는 픽셀 출력 서명에 `SV_TARGET1` 속도를 더합니다(binding_output.hlsli).
     * @details 출력 선언(데이터)이 정하므로 속도를 읽는 패스(TAA · 모션 블러)가 없는 파이프라인은 첨부도 쓰기도 없다(유니티 URP 가 모션 벡터를 요청한 기능이 있을 때만 그리는 것과 같다).
     *          G버퍼는 명세(`GBufferLayout`)가 속도를 늘 넷째 MRT 로 가지므로 출력 서명이 이 define 과 무관하다. 쿠커와 런타임은 같은 함수(`RenderPassKindInfo::selectShader`)로 붙인다.
     */
    inline constexpr const utf8* kPassVelocityDefine = "SW_PASS_VELOCITY=1";

    /** @brief 왜곡 누적 패스가 머티리얼 셰이더에 추가하는 define 입니다. 픽셀 출력을 왜곡 오프셋 하나로 바꾸고 왜곡 훅(`computeMaterialDistortion`)을 부른다(material_shader_main.hlsli). */
    inline constexpr const utf8* kPassDistortionDefine = "SW_PASS_DISTORTION=1";
    /** @brief 가중 누적 패스(`WeightedTransparent`)가 머티리얼 셰이더에 추가하는 define 입니다. 픽셀 출력을 가중 색 · 투과율과 무게 두 타깃으로 바꾼다(binding_output.hlsli). */
    inline constexpr const utf8* kPassWeightedTransparentDefine = "SW_PASS_WEIGHTED_TRANSPARENT=1";

    /** @brief 컴퓨트 구현(`RenderPassExecutionMode::Compute`)이 패스 셰이더에 추가하는 define 입니다. 같은 파일의 `CSMain` 이 이 define 아래에 있다. */
    inline constexpr const utf8* kPassComputeImplementationDefine = "SW_PASS_COMPUTE=1";

    /// @brief 하늘 셰이더(sky.hlsl)를 대기 LUT 패스로 만드는 define 입니다(전달률 · 다중 산란 · 하늘 보기 · 공중 원근). 없으면 같은 파일이 스카이 패스다.
    inline constexpr const utf8* kPassSkyTransmittanceLUTDefine   = "SW_PASS_SKY_TRANSMITTANCE_LUT=1";
    inline constexpr const utf8* kPassSkyMultiScatteringLUTDefine = "SW_PASS_SKY_MULTI_SCATTERING_LUT=1";
    inline constexpr const utf8* kPassSkyViewLUTDefine            = "SW_PASS_SKY_VIEW_LUT=1";
    inline constexpr const utf8* kPassSkyAerialPerspectiveDefine  = "SW_PASS_SKY_AERIAL_PERSPECTIVE=1";
    /// @brief 볼륨 구름 셰이더(volumetric_clouds.hlsl)를 구름 그림자 맵 굽기로 만드는 define 입니다(`CloudShadow`).
    inline constexpr const utf8* kPassCloudShadowDefine = "SW_PASS_CLOUD_SHADOW=1";
    /// @brief 볼륨 구름 셰이더(volumetric_clouds.hlsl)를 먼 구름 맵 굽기로 만드는 define 입니다(`CloudFarBake`).
    inline constexpr const utf8* kPassCloudFarBakeDefine = "SW_PASS_CLOUD_FAR_BAKE=1";

    /** @brief FSR 1 의 RCAS 단계가 fsr1.hlsl 에 추가하는 define 입니다. 없으면 같은 파일이 EASU 단계입니다. */
    inline constexpr const utf8* kPassFSRRcasDefine = "SW_PASS_FSR_RCAS=1";
    /// @brief 컬링 셰이더(gpu_cull.hlsl)를 간접 인자 개수 되돌리기 커널로 만든다(`IndirectArgsReset`).
    inline constexpr const utf8* kPassIndirectArgsResetDefine = "SW_CULL_RESET_ARGS=1";
    /// @brief 컬링 셰이더(gpu_cull.hlsl)를 차례 보존 압축의 블록 시작 커널로 만든다(`VisibleInstanceBlockOffsets`).
    inline constexpr const utf8* kPassVisibleInstanceBlockOffsetsDefine = "SW_CULL_BLOCK_OFFSETS=1";
    /// @brief 컬링 셰이더(gpu_cull.hlsl)를 차례 보존 압축의 흩뿌리기 커널로 만든다(`VisibleInstanceCompact`).
    inline constexpr const utf8* kPassVisibleInstanceCompactDefine = "SW_CULL_COMPACT_INSTANCES=1";
    /// @brief 컬링 셰이더(gpu_cull.hlsl)를 간접 인자 압축 커널로 만든다(`IndirectArgsCompact`).
    inline constexpr const utf8* kPassIndirectArgsCompactDefine = "SW_CULL_COMPACT_ARGS=1";
    /// @brief 투명 정렬 셰이더(instance_sort.hlsl)를 다단 정렬 커널로 만든다(`InstanceSortMultiPass`). 없으면 같은 파일이 워크그룹 하나짜리 정렬이다.
    inline constexpr const utf8* kPassInstanceSortMultiPassDefine = "SW_SORT_MULTI_PASS=1";
    /// @brief 자동 노출 셰이더(auto_exposure.hlsl)를 히스토그램 컴퓨트 커널로 만든다(`AutoExposureHistogram`). 없으면 같은 파일이 1x1 풀스크린이다.
    inline constexpr const utf8* kPassAutoExposureHistogramDefine = "SW_PASS_AUTO_EXPOSURE_HISTOGRAM=1";
    /// @brief 화면 출력 인코딩의 퍼뮤테이션입니다(display_encode.hlsli — 1 HDR10 PQ, 2 scRGB 선형. 0 SDR 은 인코딩 패스가 없다).
    inline constexpr const utf8* kPassDisplayOutputHDR10Define = "SW_DISPLAY_OUTPUT=1";
    inline constexpr const utf8* kPassDisplayOutputScRGBDefine = "SW_DISPLAY_OUTPUT=2";
    /// @brief display_encode.hlsl 을 UI 합성 패스로 만든다(`DisplayCompositeUI`). 없으면 같은 파일이 인코딩이다.
    inline constexpr const utf8* kPassDisplayUICompositeDefine = "SW_DISPLAY_UI_COMPOSITE=1";

    /** @brief Present 패스의 define 입니다. 같은 셰이더(fullscreen_blit · post_chain)가 다른 패스에서도 그려, 화면에 내는 색을 셰이더 메시지로 적는 자리를 Present 로 가른다(present_output.hlsli). */
    inline constexpr const utf8* kPassPresentDefine = "SW_PASS_PRESENT=1";

    /** @brief 그림자 패스가 셰이더에 추가하는 define 입니다. 깊이 패스를 머티리얼 셰이더로 그릴 때 그 셰이더가 빛 행렬로 투영하는 퍼뮤테이션을 고릅니다. */
    inline constexpr const utf8* kPassShadowDefine = "SW_PASS_SHADOW=1";

    /**
     * @brief 등장 중인 인스턴스(`GPUInstance::_appearance` < 1)의 퍼뮤테이션 define 입니다. 셰이더가 등장 비율만큼의 픽셀만 남긴다(binding.hlsli 8-1).
     * @details 머티리얼 에셋이 아니라 빌더가 붙인다(`GPUMaterialRegistry::computePermutationHashFor`). 등장 중인 인스턴스만 이 변형이라 다 보이는 물체는
     *          픽셀 버리기 없이 그린다. 깊이만 쓰는 패스도 이 변형에는 픽셀 스테이지를 붙인다(`RenderPassKindInfo::needsFadeDitherPixelStage`).
     */
    inline constexpr const utf8* kAppearanceDitherDefine = "SW_APPEARANCE_DITHER";

    // 머티리얼이 내는 기능 define(`kMaterialForwardOnlyDefine` · `kMaterialDistortionDefine` · `kMaterialOutlineDefine` · `kMaterialVertexDeformDefine` · `kMaterialDisplacementDefine` ·
    // `kMaterialDomainPostProcessDefine`)은 MaterialPermutation.h 에 있다 — 머티리얼 읽기가 조합을 검사한다(`MaterialPermutation::validateFeatures`).

    /** @brief 그림자를 드리우지 않는 머티리얼의 define 입니다. 그림자 패스의 머티리얼 거르기(`getDefaultMaterialFilter`)가 그 배치를 뺍니다. */
    inline constexpr const utf8* kMaterialShadowCastOffDefine = "MATERIAL_SHADOW_CAST_OFF";

    /**
     * @brief 후처리 체인(post_chain.hlsl)이 톤맵까지 하게 하는 퍼뮤테이션 이름입니다(값을 붙인 `SW_POST_TONEMAP=1` 도 켠 것이다). 파이프라인 XML 의 톤맵 자리(Tonemap — 포워드 계열)나 Present 패스(개발 파이프라인)가 적습니다.
     * @details 자동 노출은 톤맵하는 패스 앞에서 측정한다(`RenderGraphPassDesc::usesTonemap`). 이 철자와 post_chain.hlsl 의 `#if defined( SW_POST_TONEMAP )` 이 어긋나면 노출을 재지 않는다.
     */
    inline constexpr const utf8* kPostTonemapDefine = "SW_POST_TONEMAP";
    /** @brief 톤맵 없는 후처리 체인(2D · 툰)이 선형 장면 색을 표시 신호로 부호화만 하게 하는 퍼뮤테이션 이름입니다. 이 체인도 보기 모드의 화면 버퍼를 합성한다(`RenderGraphPassDesc::supportsScreenBufferView`). */
    inline constexpr const utf8* kPostDisplayEncodeDefine = "SW_POST_DISPLAY_ENCODE";

    /**
     * @brief 웨이브 연산이 없는 장치(`RHICapabilities::_bWaveOperations` 거짓)의 변형 define 입니다(gpu_cull.hlsl). `kUsesWaveOperations` 패스에만 붙는다.
     * @details 값까지 컴파일러가 DX11(FXC 매크로) · WebGPU(DXC 인자)에 늘 넣는 `SW_NO_WAVE_OPS=1`(`ShaderBackendRunResult`)과 같은 글이라 두 정의가 겹쳐도 같은 매크로다.
     */
    inline constexpr const utf8* kNoWaveOperationsDefine = "SW_NO_WAVE_OPS=1";

    /** @brief 디퍼드 조명 타일 분류의 종류 수 · 타일 한 변(px)입니다 — 셰이더와 같은 표(deferred_tile_class.hlsli)의 값입니다. */
    inline constexpr uint32 kDeferredTileClassCount = SW_DEFERRED_TILE_CLASS_COUNT;
    inline constexpr uint32 kDeferredTileSize       = SW_DEFERRED_TILE_SIZE;
    /** @brief 디퍼드 조명 타일 변형의 정점 진입점입니다(deferred_lighting.hlsl `VSTile` — 타일 목록의 사각형). 픽셀 진입점은 조명 패스의 것 그대로입니다. */
    inline constexpr const utf8* kDeferredTileVertexEntryPoint = "VSTile";

    /**
     * @struct RenderPassTraitFlag
     * @brief `RenderPassKindInfo::_flags` 의 비트입니다.
     */
    struct RenderPassTraitFlag
    {
        static constexpr uint32 kDepthTest  = BitUtil::bit( 0 ); ///< PSO 기본값으로 깊이 테스트를 쓴다(XML 로 끌 수는 있어도 켤 수는 없다).
        static constexpr uint32 kDepthWrite = BitUtil::bit( 1 ); ///< PSO 기본값으로 깊이 쓰기를 한다. 없는 종류는 XML 이 깊이 쓰기를 켤 수 없다(로드 오류 `PassDepthWriteNotWritable`).
        // 비트 2 · 13 은 비워 둔다 — 블렌드는 깃발이 아니라 `RenderPassKindInfo::_blend` 칸 하나다(프리멀티플라이인데 블렌드가 꺼진 줄을 적을 수 없다).
        // 여러 번 둘 수 있는 종류는 깃발이 아니라 표의 범위(`RenderPassScope::RepeatableView`)다 — `RenderPassKindInfo::isRepeatableViewPass` 이 컴파일 때 그것을 본다.
        // 비트 28 도 비어 있다 — 컴퓨트인지는 깃발이 아니라 실행 종류 칸 하나(`RenderPassKindInfo::isComputePass`)가 답한다.
        /**
         * @brief 셰이더가 웨이브 연산을 쓰는 컴퓨트 패스다(gpu_cull.hlsl 의 가시 목록 · 가린 목록 쓰기). 장치에 웨이브 능력이 없으면 `kNoWaveOperationsDefine` 변형으로 만든다.
         * @details 쿠커는 두 변형을 모두 굽고 런타임은 장치 능력으로 하나를 고른다(`RenderPassKindInfo::appendWaveOperationDefine`). 언리얼 Nanite · 인스턴스 컬링의 웨이브 퍼뮤테이션과 같은 자리다.
         */
        static constexpr uint32 kUsesWaveOperations    = BitUtil::bit( 9 );
        static constexpr uint32 kDepthOnly             = BitUtil::bit( 3 );  ///< 깊이만 쓴다. 출력 선언이 없을 때 컬러 RT 수가 0이 되는 근거다.
        static constexpr uint32 kDrawsSceneMeshes      = BitUtil::bit( 4 );  ///< 씬 메시(GPUScene 배치)를 그린다. 머티리얼 변형 PSO 를 만들 대상이다.
        static constexpr uint32 kDrawsTransparentBatch = BitUtil::bit( 5 );  ///< 씬 메시 중 반투명 배치 목록을 그린다(아니면 불투명 목록을 그린다).
        static constexpr uint32 kUsesMaterialShader    = BitUtil::bit( 6 );  ///< 머티리얼이 선언한 `.hlsl` 로 교체한다(아니면 패스 셰이더에 define 만 적용한다).
        static constexpr uint32 kAppliesViewMode       = BitUtil::bit( 7 );  ///< 뷰 모드(Unlit, Wireframe)를 받는다.
        static constexpr uint32 kGenericFullscreen     = BitUtil::bit( 8 );  ///< 선언한 입력을 역할로 바인딩하고 첫 출력에 풀스크린 삼각형 하나를 그린다.
        static constexpr uint32 kRequiresGPUCulling    = BitUtil::bit( 10 ); ///< 컴퓨트 PSO 를 `_bGPUCulling` 일 때만 만든다(아니면 `_bCompute`).
        static constexpr uint32 kHasInputContract      = BitUtil::bit( 11 ); ///< `_inputContract` 가 이 패스의 입력을 검사한다. 표의 `contract` 가 켠다.
        static constexpr uint32 kCullFront             = BitUtil::bit( 12 ); ///< PSO 기본값으로 앞면 컬링을 쓴다(인버티드 헐 외곽선). XML 은 None 으로만 바꿀 수 있다(Back 은 로드 오류 `PassCullFrontKind`).
        /**
         * @brief 프레임 그래프의 비동기 컴퓨트 결과를 읽지 않는 뷰 패스다(그림자 · 깊이 프리패스 · 하늘 LUT · 구름 그림자) — 그 앞에서 조인하지 않아 컴퓨트와 겹친다.
         * @details 뷰 패스는 프레임 그래프의 결과를 입력으로 적지 않으므로(bindless 로 읽는다) 선언 접근만으로는 알 수 없다. 표시가 없는 패스는 늘 조인한다.
         */
        static constexpr uint32 kOverlapsAsyncCompute = BitUtil::bit( 14 );
        // 꺼지는 효과인지는 깃발이 아니라 빠지는 방법 깃발 둘(`kBypassesToSource` · `kOmittedWhenOff`)이 답한다(`RenderPassKindInfo::shouldSkipWithoutPostProcess`).
        /**
         * @brief 파이프라인이 선언한 컬러 출력에 그린다 — 선언이 없으면 로드가 실패한다(`RenderPipelineAsset::validate` 3-1).
         * @details 실행은 이름(SceneColor · TAAColor 등)으로 타깃을 짐작하지 않는다. 짐작하던 길은 없는 첨부의 핸들 0(그때는 백버퍼)을 열었다.
         *          `kGenericFullscreen` 패스도 같은 규칙이다(`RenderPassKindInfo::usesDeclaredColor` 가 두 깃발을 함께 본다).
         */
        static constexpr uint32 kDrawsDeclaredColor = BitUtil::bit( 15 );
        /**
         * @brief 패스 셰이더가 파이프라인 XML 의 패스 퍼뮤테이션(데이터)을 요구한다 — 패스 서술 없이 표만으로 PSO 를 만들지 않는다.
         * @details 엔진 PSO 등록(`FrameRenderer` 의 패스 자원 준비)과 쿠커의 표 단계(`ShaderCookRequest` 2단계)가 이 비트를 보고 건너뛴다.
         *          그 패스가 없는 파이프라인에서는 PSO 가 없고 실행도 없다. 강조 외곽선의 두께(`SW_HIGHLIGHT_WIDTH`)처럼 기본값을 코드에 두지 않는 값이 그 예다.
         */
        static constexpr uint32 kRequiresPassDesc = BitUtil::bit( 16 );
        /**
         * @brief 꺼진 뷰에서는 패스를 기록하지 않고 출력 이름이 원본(SourceColor 입력)을 가리킨다 — 출력 타깃도 처음 켜질 때까지 만들지 않는다(블룸 · 외곽선 · 피사계 심도 · 모션 블러 · TAA).
         * @details 원본을 복사하거나 셰이더가 원본을 고르던 길은 꺼져 있어도 전 화면을 한 번 읽고 쓰고, 출력 타깃이 늘 메모리를 차지했다.
         *          뷰마다 프레임에 한 번 정한다(`FrameViewResources::applyViewPassSelection`).
         *          출력이 원본과 형식 · 크기가 같아야 하고 그 출력을 쓰는 패스가 하나뿐이어야 한다 — 로드가 검사한다(`RenderPipelineAsset::validate` 3-6).
         */
        static constexpr uint32 kBypassesToSource = BitUtil::bit( 17 );
        /**
         * @brief 꺼진 뷰에서는 패스를 기록하지 않고 출력이 없다 — 원본 색이 없는 효과(SSAO)다. 읽는 쪽은 그 역할을 바인딩하지 않아 셰이더 기본값(AO = 1, 가림 없음)을 쓴다.
         * @details 지우기만 하던 길은 꺼져 있어도 타깃을 한 번 쓰고 늘 메모리를 차지했다. 출력을 쓰는 패스가 하나이고, 읽는 패스가 모두 그 역할을 선택 입력으로만 받는지
         *          로드가 검사한다(`RenderPipelineAsset::validate` 3-7).
         */
        static constexpr uint32 kOmittedWhenOff = BitUtil::bit( 18 );
        /**
         * @brief 주 출력(Swapchain · 오프스크린 출력 · 캡처 텍스처)에 그리는 출력 패스다(Present · Canvas · FSR RCAS).
         * @details 렌더 타깃 포맷이 대상마다 달라 PSO 는 셋업이 대상 포맷마다 만들고(`FramePSOManager::collectOutputPSOJobs`) 엔진 PSO 는 없다.
         *          파이프라인에서 Swapchain 을 출력으로 적을 수 있는 패스는 이 비트가 있는 패스뿐이다(`RenderPipelineAsset::validate`).
         */
        static constexpr uint32 kOutputPass = BitUtil::bit( 19 );
        // 비트 20 은 비어 있다 — 셰이더 메시지는 패스를 가리지 않는다(메시지 변형이면 모든 패스가 `kGPUMessagesDefine` 을 받는다).
        // 진단 패스인지는 깃발이 아니라 그 패스를 켜는 진단 정책 칸(`RenderPassKindInfo::_pDiagnosticRequest`)이 답한다.
        /** @brief HDR 화면 출력 패스다(인코딩 둘 · UI 합성). 모니터가 HDR 을 받을 때만 PSO 를 만든다(`FramePSOManager::createPassPSOs`). */
        static constexpr uint32 kDisplayOutput = BitUtil::bit( 21 );
        /** @brief 내부 패스가 깊이 비교를 Always 로 쓴다(가상 그림자 페이지의 칸 지우기 — 이미 든 깊이를 1 로 덮는다). `kDepthTest` · `kDepthWrite` 와 함께 쓴다. */
        static constexpr uint32 kDepthCompareAlways = BitUtil::bit( 22 );
        /**
         * @brief 컬러 출력 밖에도 남는 일(바깥 UAV 쓰기 · 되읽기 · 캡처)을 하는 패스다. 출력을 읽는 패스가 없어도 뷰 패스 고르기가 빼지 않는다(언리얼 RDG `ERDGPassFlags::NeverCull` 자리).
         * @details 읽는 쪽 수로 빼는 판정(`FrameViewResources::applyViewPassSelection`)은 출력을 혼자 쓰는 패스 모두에 돈다. 기록 첨부를 쓰는 패스와 깊이를 쓰는 패스는 칸 없이도 빼지 않는다(다음 프레임 · 뒤 패스가 읽는다).
         */
        static constexpr uint32 kHasSideEffects = BitUtil::bit( 23 );
        /**
         * @brief 머티리얼이 렌더 타깃과 상관없는 렌더 상태(깊이 · 스텐실 · 채우기)를 덮을 수 있는 색 패스다. 없는 씬 메시 패스(그림자 · 깊이 프리패스 · 외곽선)는 컬 · 앞면 방향만 받는다.
         * @details 그림자 · 프리패스에 머티리얼의 깊이 비교 · 스텐실이 들어가면 깊이의 모양이 색 패스와 어긋난다. 언리얼도 머티리얼의 Two Sided 만 깊이 패스에 넘긴다(기억에 의존한 비교).
         */
        static constexpr uint32 kMaterialFixedState = BitUtil::bit( 24 );
        /** @brief 머티리얼이 블렌드까지 덮을 수 있는 색 패스다(한 첨부에 그리는 포워드 · 반투명). G버퍼는 첨부 셋의 의미가 정해져 있어 받지 않는다. */
        static constexpr uint32 kMaterialBlend = BitUtil::bit( 25 );
        /**
         * @brief 깊이를 쓰는 불투명 지오메트리 패스라 화면 속도(Velocity 역할 출력)를 쓸 수 있다(G버퍼 · 포워드 불투명 · 포워드 전용 불투명). 이 비트가 없는 패스가 속도 출력을 선언하면 읽기 오류다.
         * @details 속도는 깊이와 같은 픽셀의 것이어야 TAA · 모션 블러가 깊이와 짝지어 읽는다 — 깊이를 쓰지 않는 반투명 · 외곽선은 쓰지 않는다(언리얼 기본값도 반투명은 속도를 쓰지 않는다).
         *          G버퍼는 명세가 속도를 넷째 MRT 로 늘 가지고, 포워드는 출력 선언이 있을 때만 `kPassVelocityDefine` 으로 둘째 타깃에 쓴다.
         */
        static constexpr uint32 kWritesVelocity = BitUtil::bit( 26 );
        /**
         * @brief 컬러 출력 없이 픽셀 스테이지가 깊이(SV_Depth)를 쓰는 내부 패스다(그림자 캐시 복원). 컬러가 없는 패스는 픽셀 스테이지가 없는데(`RenderPassKindInfo::enumerateShaderStages`)
         *        이 패스만 남긴다. 런타임 PSO 와 쿠커가 같은 스테이지 목록을 본다.
         */
        static constexpr uint32 kWritesPixelDepth = BitUtil::bit( 27 );
        /**
         * @brief 읽는 쪽을 위해서만 도는 생산 패스다(장면 색 사본) — 출력을 혼자 쓰고, 출력을 읽는 패스가 이번 뷰에 모두 쉬면 뷰 패스 고르기가 출력을 빼고 실행은 기록하지 않는다.
         * @details 일반 풀스크린 패스(장면 깊이 사본)는 이 표시 없이도 같은 규칙을 탄다. 읽는 쪽이 누구인지는 파이프라인 선언과 그 패스의 이번 뷰 판정이 정한다 — 생산 패스가 읽는 쪽을 알지 않는다(언리얼 RDG 의 소비자 없는 패스 컬링).
         */
        static constexpr uint32 kCullWhenUnconsumed = BitUtil::bit( 30 );
        /**
         * @brief 풀스크린 삼각형 대신 그리기마다 상자 볼륨(정점 36 개, 정점 버퍼 없음)을 그린다(DBuffer 데칼). 파이프라인 XML 의 `_cullMode` 는 Front 여야 한다 —
         *        뒷면만 그려야 픽셀마다 한 번 섞이고 카메라가 상자 안에 있어도 덮는다(언리얼 데칼의 카메라 안쪽 판정을 뒷면 하나로 줄인 모양).
         */
        static constexpr uint32 kDrawsBoxVolume = BitUtil::bit( 31 );
    };

    /**
     * @enum RenderPassBlend
     * @brief 패스 종류의 PSO 기본 블렌드입니다 — 끔 · 곧은 알파 · 미리 곱한 알파 중 하나다. 파이프라인 패스는 XML 의 `_blendPreset` 이 우선한다.
     * @details 예전에는 블렌드 깃발과 미리 곱한 알파 깃발 둘이라 "미리 곱한 알파인데 블렌드 꺼짐" 을 적을 수 있었고, 그렇게 적은 HDR UI 합성이 장면을 덮어썼다.
     */
    ENUM()
    enum class RenderPassBlend : uint8
    {
        None,          ///< 블렌드 없음(덮어쓴다)
        Straight,      ///< 곧은 알파(src × a + dst × (1 - a))
        Premultiplied, ///< 미리 곱한 알파(src + dst × (1 - a))
    };

    /**
     * @enum RenderPassExecution
     * @brief 패스 종류가 GPU 에서 도는 방식입니다. "컴퓨트인가" 는 이 칸 하나가 답한다(언리얼 RDG `ERDGPassFlags::Raster · Compute`, 유니티 `AddRasterRenderPass` · `AddComputePass` 와 같은 자리).
     */
    ENUM()
    enum class RenderPassExecution : uint8
    {
        Graphics,          ///< 그래픽스 PSO 로 그린다
        GraphicsOrCompute, ///< 그래픽스가 기본이고, XML `_implementation="Compute"` 면 같은 셰이더 파일의 `CSMain`(define `SW_PASS_COMPUTE`)이 네이티브 bindless 에서 돈다(블룸 다운샘플 · 피사계 심도)
        EngineCompute,     ///< 표의 셰이더로 도는 컴퓨트 PSO 다(`CSMain`)
        PipelineCompute,   ///< XML 이 셰이더를 고르는 컴퓨트 PSO 다(`Compute`). 셰이더가 패스마다 달라 PSO 를 패스 이름으로 찾는다(`FramePSOManager::findPipelineComputePSO`)
    };

    /**
     * @enum RenderPassScope
     * @brief 패스 종류를 파이프라인 XML 의 어디에 적을 수 있는지입니다. 표가 줄마다 적는다 — 열거자 순서로 짐작하지 않는다.
     */
    ENUM()
    enum class RenderPassScope : uint8
    {
        Unset,          ///< 표가 적지 않았다 — 표 검사(`isTableConsistent`)가 거절한다
        View,           ///< 뷰 그래프(`_listPass`). 뷰마다 다시 돌고 한 파이프라인에 한 번 둔다
        RepeatableView, ///< 뷰 그래프에 여럿 둘 수 있다(`RenderPassKindInfo::isRepeatableViewPass`) — 실행과 PSO 가 종류가 아니라 패스 서술로 갈린다
        Frame,          ///< 프레임 그래프(`_listFramePass`). 프레임에 한 번 모든 뷰의 몫을 기록한다(`FramePassRecorder`)
        Internal,       ///< XML 에 적을 수 없다 — 엔진 내부 슬롯 · 다른 패스 안의 디스패치 · Invalid
    };

    /**
     * @enum RenderPassVisibility
     * @brief 패스가 할 일이 있으려면 주 시점 화면에 보여야 하는 배치 종류입니다(패스 종류 표의 칸 `_requiredVisibleBatches`). 판정은 GPU 컬링 되읽기다(`PassVisibilityReadback`).
     * @details 그 종류의 배치가 씬에 있어도 유지 프레임(`RenderSettings::_passVisibilityHoldFrames`) 동안 한 번도 보이지 않았으면 뷰 패스 고르기가 패스를 뺀다.
     *          Spartan 엔진이 바다 픽셀 되읽기로 바다 · 반사 패스를 끄는 자리이고, 빼는 판정은 언리얼 RDG 처럼 패스 고르기 한 곳에서 한다.
     */
    ENUM()
    enum class RenderPassVisibility : uint8
    {
        None = 0,   ///< 보이는지와 상관없다
        Refraction, ///< 굴절 머티리얼(`MATERIAL_REFRACTION`: 물 · 유리) 배치. 반투명 패스의 장면 사본 입력이 이것에 달렸다
        Distortion, ///< 왜곡 머티리얼(`MATERIAL_DISTORTION`) 배치
        Count,
    };

    /**
     * @enum RenderPassCacheInputs
     * @brief 지난 프레임에 구운 출력을 다시 읽어도 되는 패스가 기대는 프레임 값입니다(패스 종류 표의 칸 `_cacheInputs`). 그 값이 지난번과 같으면 뷰 패스 고르기가 패스를 빼고 남은 출력을 읽힌다.
     * @details `AtmosphereLightView` 까지는 뒤 값이 앞 값을 모두 포함한다(차례로 견준다 — `FrameViewResources::applyViewPassSelection`). 값은 대기 LUT 넷이 읽는 `SkyLUTInputs` · 뷰-투영이다.
     *          `CloudLayer` 는 차례에 들지 않고 `CloudFarInputs` 를 따로 견준다. 언리얼은 대기 LUT 를 프레임마다 굽는다. 여기서는 모바일 타일 GPU 의 패스 수 · 대역폭 때문에 값이 그대로인 프레임을 건너뛴다.
     */
    ENUM()
    enum class RenderPassCacheInputs : uint8
    {
        None = 0,            ///< 늘 다시 굽는다
        Atmosphere,          ///< 대기 칸(`SkyLUTInputs::_arrAtmosphere`)만 본다(전달률 · 다중 산란 LUT)
        AtmosphereLight,     ///< 대기 칸과 해 방향(하늘 보기 LUT)
        AtmosphereLightView, ///< 대기 칸 · 해 방향 · 뷰-투영(공중 원근 LUT)
        CloudLayer,          ///< 차례 밖 — 구름 · 빛 값과 바람이 흘린 칸(`CloudFarInputs`)만 본다. 시선 · 카메라는 보지 않는다(먼 구름 맵)
    };

    /**
     * @enum RenderPassViewCondition
     * @brief 뷰 패스가 이번 뷰에서 할 일이 있는 조건입니다(패스 종류 표의 칸 `_viewCondition`). 값을 읽어 판정하는 곳은 뷰 패스 고르기 하나다(`FrameViewResources::applyViewPassSelection`).
     * @details 종류마다 `case` 를 두던 자리다 — 종류를 더할 때 고르기 코드를 고치지 않고 표의 줄이 조건을 고른다. 조건이 보는 값은 뷰 설정 · 프레임 설정 · 씬 상태(`ViewPassSceneState`)다.
     *          "장면을 그리는 뷰" 는 값 보기 · 와이어프레임이 아닌 뷰다(`RenderViewModeInfo::usesSceneEffects`).
     */
    ENUM()
    enum class RenderPassViewCondition : uint8
    {
        Always = 0,              ///< 늘 돈다
        ShadowTiles,             ///< 점광 · 스폿 아틀라스 패스(깊이 역할 LocalShadowMap)는 그림자 칸을 받은 빛이 있을 때만, 방향광 패스는 늘
        ShadowMomentFilter,      ///< 그림자 필터가 모멘트 맵을 읽는다(지수 · 분산)
        FilledSurfaces,          ///< 면을 채워 그리는 뷰다(겹침이 아닌 와이어프레임은 선만 그려 깊이를 먼저 쓰지 않는다)
        ContactShadows,          ///< 접촉 그림자를 켠 빛이 이 뷰에 닿는다
        TemporalAntiAliasing,    ///< 안티에일리어싱이 TAA 다
        DepthOfField,            ///< 설정이 켰고 조리개가 있고 원근 투영이다
        MotionBlur,              ///< 설정이 켰고 카메라나 물체가 움직였다(컷은 끈다)
        DistortionBatches,       ///< 장면을 그리는 뷰에 왜곡 배치가 있다
        OrderIndependentBatches, ///< 순서 무관 반투명 배치가 있다(보기 모드와 무관하다)
        ScreenSpaceReflection,   ///< 후처리를 켠 뷰의 반사 세기가 0 보다 크다
        Decals,                  ///< 장면을 그리는 뷰에 데칼이 걸친다
        PostProcessMaterials,    ///< 패스의 블렌더블 자리에 그릴 머티리얼이 있다
        VolumetricClouds,        ///< 장면을 그리는 뷰의 하늘에 볼륨 구름이 있다
        CloudShadows,            ///< 볼륨 구름이 있고 구름 그림자를 켰다
        CloudFarBake,            ///< 볼륨 구름이 있고 먼 구름 맵을 켰다
        SkyAtmosphere,           ///< 장면을 그리는 뷰의 하늘이 대기 모드다
        VolumetricFog,           ///< 장면을 그리는 뷰가 볼륨 안개를 계산한다
    };

    struct RenderPassKindTable;
    struct RenderPassShaderSelection;
    struct RenderPassShaderStages;

    /**
     * @struct RenderPassKindKey
     * @brief 패스 종류의 이름 열쇠입니다(이름 해시 하나, 대소문자 무시). 글자 리터럴은 컴파일 때, 데이터에서 온 이름(`RenderGraphPassDesc::_type`)은 intern 표의 해시로 만든다.
     * @details 종류를 가리키는 코드는 열거자 대신 이름을 적는다(`RenderPassKindInfo::find( "GPUCull" )`) — 종류를 더할 때 고치는 곳이 표의 줄 하나다(유니티 `ShaderTagId` · 언리얼 `FName` 상수 자리).
     *          `HashedNameLiteral` 을 상속하지 않는다 — 그 형식은 리터럴만 받고 이 열쇠는 데이터의 이름도 받는다. 빈 이름은 Invalid 줄의 열쇠다(종류를 적지 않은 패스).
     */
    struct RenderPassKindKey
    {
        static constexpr string_view kInvalidName{ "Invalid" };

        NameHash _hash;

        template <size_t N>
        constexpr RenderPassKindKey( const utf8 ( &name )[N] ) noexcept
            : _hash{ hashed_string::computeHash( string_view{ name, N - 1 } ) }
        {
        }
        RenderPassKindKey( const hashed_string& name ) noexcept
            : _hash{ name.empty() ? hashed_string::computeHash( kInvalidName ) : name.getHash() }
        {
        }
    };

    /**
     * @struct RenderPassKindInfo
     * @brief 패스 종류 하나의 사실입니다. `find` 가 이름 열쇠로 찾습니다.
     * @details 종류 이름으로 묻는 판정 · 셰이더 고르기도 이 형식의 정적 함수다(`RHIFormatInfoTable::find` 와 같은 꼴).
     */
    struct RenderPassKindInfo
    {
        /** @brief 패스 종류의 사실을 반환합니다. 표에 없는 이름이면 오류로 멈춘다(`RenderPassKindInfo::reportUnknownKind`). 표가 헤더에 있어 리터럴 이름은 컴파일 때도 답한다(없는 이름은 컴파일 오류). */
        [[nodiscard]] static constexpr const RenderPassKindInfo& find( RenderPassKindKey kind );
        /** @brief 이름 열쇠의 줄입니다. 표에 없으면 nullptr 입니다 — 로드 검증이 데이터의 철자를 거절할 때 쓴다(`RenderPipelineAsset::validate`). */
        [[nodiscard]] static constexpr const RenderPassKindInfo* tryGet( RenderPassKindKey kind );
        /** @brief 표에 없는 종류 이름(코드의 오타 · 검증을 지나지 않은 데이터)을 오류로 남기고 멈춥니다. 조용히 Invalid 줄로 물러나면 그 패스가 아무것도 안 하는 채로 지나간다. */
        [[noreturn]] SW_API static void reportUnknownKind( NameHash nameHash );

        /**
         * @brief 패스 PSO 의 셰이더 경로와 define 을 정합니다. 런타임 PSO 생성과 셰이더 쿠커가 함께 부릅니다.
         * @details 경로는 패스 서술의 `_shaderPath` 가 우선이고, 비어 있으면 테이블의 기본 셰이더를 씁니다. define 은 패스 서술의
         *          `_listPermutation` 뒤에 테이블의 패스 define 을 (겹치지 않게) 붙인 것입니다. 둘이 어긋나면 런타임이 찾는 해시를
         *          아무도 쿠킹하지 않아 Shipping 에서 그 패스의 드로우가 사라집니다.
         *          화면 속도를 쓰는 패스(`writesVelocityTo`)는 `kPassVelocityDefine` 을 붙입니다.
         * @param pPassDesc 파이프라인의 패스 서술입니다. nullptr 이면 테이블의 기본값만 씁니다.
         * @param pTargetDesc 컬러 출력을 정하는 서술입니다(`writesVelocityTo`). 파이프라인 패스는 @p pPassDesc 와 같고, 내부 슬롯은 대신 그리는 파이프라인 패스의 서술입니다.
         */
        SW_API static RenderPassShaderSelection selectShader( hashed_string type, const RenderGraphPassDesc* pPassDesc, const RenderGraphPassDesc* pTargetDesc,
                                                              const EngineDefaultAssets& engineDefaultAssets );

        /**
         * @brief 패스가 화면 속도를 쓰는지 반환합니다. 패스 종류가 `kWritesVelocity` 이고 @p pTargetDesc 의 컬러 출력에 Velocity 역할이 있어야 한다.
         * @param pTargetDesc 컬러 타깃을 정하는 서술입니다. 파이프라인 패스는 자기 서술, 내부 슬롯(`ForwardOpaqueNoDepthWrite`)은 대신 그리는 패스(`getTargetSourceKind`)의 서술입니다. nullptr 이면 false 입니다.
         */
        SW_API static bool writesVelocityTo( hashed_string type, const RenderGraphPassDesc* pTargetDesc );

        /**
         * @brief 패스 하나가 컴파일하는 셰이더 스테이지(경로 · 진입점 · define)를 정합니다. 런타임 PSO 생성(`FramePSOManager`)과 셰이더 쿠커(`ShaderCookRequestCollector`)가 이 답 하나로 돈다.
         * @details 두 곳이 단계 목록을 따로 셈하면 한쪽이 PSO 를 만드는 패스를 다른 쪽이 굽지 않아 Shipping 에서 PSO 가 없다. 언리얼 `ShouldCompilePermutation` 을 쿠커와 런타임이 같이 부르는 자리다.
         *          경로 · define 은 `selectShader` 다. 픽셀 스테이지는 컬러 RT 수(고정 포맷이면 표의 수, 아니면 @p pTargetDesc 의 출력 선언)가 0 보다 크거나 픽셀 깊이를 쓰는 종류(`kWritesPixelDepth`)에만 있다.
         * @param pPassDesc   파이프라인의 패스 서술입니다. nullptr 이면 표만으로 정한다(엔진 슬롯).
         * @param pTargetDesc 컬러 출력을 정하는 서술입니다. 파이프라인 패스는 @p pPassDesc 와 같고, 내부 슬롯은 대신 그리는 패스의 서술입니다.
         * @param listAttachment 파이프라인의 첨부 선언입니다(컬러 출력 수를 센다).
         */
        SW_API static RenderPassShaderStages enumerateShaderStages( hashed_string type, const RenderGraphPassDesc* pPassDesc, const RenderGraphPassDesc* pTargetDesc,
                                                                    const vector<RenderPassAttachment>& listAttachment, const EngineDefaultAssets& engineDefaultAssets );

        /** @brief 진단 패스(`isDiagnostic`)를 켜는 정책 칸이 이 실행에서 켜졌는지 반환합니다(NanCheck 는 `-gv_nanCheck`). 진단 패스가 아니면 false 입니다. */
        SW_API static bool isDiagnosticRequested( hashed_string type );

        /**
         * @brief 웨이브 연산을 쓰는 패스(`kUsesWaveOperations`)에 장치가 웨이브 능력이 없으면(@p bWaveOperations 거짓) `kNoWaveOperationsDefine` 을 더합니다.
         * @details 런타임 PSO 생성은 장치 능력으로, 쿠커는 참 · 거짓 둘 다로 부른다 — 장치 능력은 쿠킹 때 모르므로 두 변형을 모두 굽는다.
         */
        SW_API static void appendWaveOperationDefine( hashed_string type, bool bWaveOperations, vector<string>& inoutListDefine );

        // 표의 칸은 모두 private 이고 아래 게터 · 질의로만 읽는다 — 칸을 직접 읽으면 표의 뜻(예: 고정 포맷이 없으면 선언을 본다)을 쓰는 곳마다 다시 풀었다.
        /** @brief 파이프라인 XML 이 `_shaderPath` 를 적지 않았을 때 쓰는 셰이더(EngineDefaultAssets 의 항목)입니다. nullptr 이면 엔진 PSO 가 없습니다. */
        constexpr DataPath EngineDefaultAssets::* getDefaultShader() const { return _pDefaultShader; }
        /** @brief 패스가 셰이더에 더하는 define 입니다(XML 의 `_listPermutation` 뒤에 붙는다). nullptr 이면 없습니다. */
        constexpr const utf8* getPassDefine() const { return _pPassDefine; }
        /**
         * @brief 그리는 배치의 머티리얼 퍼뮤테이션에 있어야 하는 define 의 기본값입니다. nullptr 이면 모든 배치를 그린다.
         * @details 파이프라인 패스 서술의 `_requiredMaterialDefine` 이 덮는다(`RenderGraphPassDesc::_resolvedMaterialFilter`). 판정은 `MaterialPassFilter` 하나다(`getDefaultMaterialFilter`).
         */
        constexpr const utf8* getRequiredMaterialDefine() const { return _pRequiredMaterialDefine; }
        /** @brief 빼는 배치의 머티리얼 define 의 기본값입니다(G버퍼의 `MATERIAL_FORWARD_ONLY`, 그림자의 `MATERIAL_SHADOW_CAST_OFF`, 서술의 `_excludedMaterialDefine` 이 덮는다). nullptr 이면 빼지 않는다. */
        constexpr const utf8* getExcludedMaterialDefine() const { return _pExcludedMaterialDefine; }
        /** @brief 고정 컬러 포맷(`getColorTargetCount` 개)입니다. nullptr 이면 패스가 선언한 출력의 포맷을 쓴다. */
        constexpr const RHIFormat* getColorFormats() const { return _pColorFormat; }
        /** @brief PSO 기본 블렌드입니다(패스 서술이 있으면 그 값이 우선한다). */
        constexpr RenderPassBlend getBlend() const { return _blend; }
        /** @brief 이 종류가 읽는 입력의 역할입니다. `hasInputContract` 일 때만 뜻이 있다. */
        constexpr const RenderPassInputSignature& getInputContract() const { return _inputContract; }
        /**
         * @brief 첫 출력의 지난 프레임 기록을 거는 엔진 칸의 기본 역할입니다(Invalid 면 없음). 패스 서술의 `_historyRole` 이 덮는다(`RenderGraphPassDesc::_resolvedHistoryRole`).
         * @details TAA · 볼륨 구름은 `GBufferAlbedo` 칸에 건다. 기록 전용 칸을 두면 에뮬 백엔드의 엔진 칸이 하나 는다. 서술 없이 표만으로 만드는 PSO 의 계약 검사도 이 값을 본다.
         */
        constexpr EngineTextureRole getDefaultHistoryRole() const { return _defaultHistoryRole; }
        /** @brief 이 줄의 종류 이름입니다(파이프라인 XML 의 `_type` 철자, 글자 상수라 프로그램 내내 산다). */
        constexpr const utf8* getName() const { return _pName; }
        /** @brief 표에서 이 줄의 번호입니다(0 은 Invalid 줄). 종류마다 칸 하나인 배열(`PassExecutorTable` · 파이프라인의 조회 표)의 번호다. 저장하지 않는다 — 줄 차례가 바뀌면 달라진다. */
        constexpr uint32 getIndex() const { return _index; }
        /**
         * @brief 엔진 내부 슬롯이 대신 그리는 파이프라인 패스 종류의 이름입니다 — PSO 의 컬러 출력 포맷을 그 패스의 선언에서 읽는다. 빈 이름이면 자기 선언을 쓴다.
         * @details 내부 슬롯(`ForwardOpaqueNoDepthWrite`)은 XML 에 나오지 않아 자기 선언이 없다. 선언 없이 만들면 포맷을 알 수 없어 장면 색이 HDR 일 때
         *          PSO(RGBA8)와 렌더 타깃이 어긋났다(D3D12 ExecuteIndirect 검증 · Vulkan 렌더 패스 비호환). 셰이더 · 깊이 · 블렌드는 그대로 자기 표에서 정한다(쿠커와 같은 답).
         */
        hashed_string getTargetSourceKind() const { return _pTargetSourceKind != nullptr ? hashed_string{ _pTargetSourceKind } : hashed_string{}; }
        /**
         * @brief 컴퓨트 셰이더의 매개변수 표(셰이더 형식의 `kParameters`, `ComputeShaderParameters.h`)입니다. PSO 를 만들 때 리플렉션에 풀어 PSO 옆에 둔다(`ComputeShaderBindings::resolve`).
         * @details 빈 표는 이름으로 거는 자원이 없는 셰이더(루트 상수 · bindless 만)다 — 셰이더가 자원을 선언하면 PSO 생성이 오류로 멈춘다. 정의는 표 뒤(형식이 그때 완전하다).
         */
        constexpr ComputeShaderParameterTable getComputeParameterTable() const;
        /** @brief 출력 선언이 없을 때의 컬러 RT 수입니다. */
        constexpr uint32 getColorTargetCount() const { return _colorTargetCount; }
        /** @brief 이 패스가 할 일이 있으려면 주 시점에 보여야 하는 배치 종류입니다(None 이면 보이는지와 상관없다). 뷰 패스 고르기가 본다(`FrameViewResources::applyViewPassSelection`). */
        constexpr RenderPassVisibility getRequiredVisibleBatches() const { return _requiredVisibleBatches; }
        /** @brief 이 패스가 그리는 인스턴스 강조 방식의 비트(`1 << InstanceHighlightStyle`)입니다. 0 이 아니면 이 비트가 있는 배치만 그린다(`FrameRecorder::shouldDrawHighlightBatch`). */
        constexpr uint8 getHighlightStyleMask() const { return _highlightStyleMask; }
        /** @brief 컬러 출력 밖에도 남는 일(바깥 UAV 쓰기 · 되읽기 · 캡처)을 해서 읽는 쪽이 없어도 패스 고르기가 빼지 않는지 반환합니다. */
        constexpr bool hasSideEffects() const { return hasFlag( RenderPassTraitFlag::kHasSideEffects ); }
        /** @brief 지난 프레임 출력을 다시 읽어도 되는지 정하는 프레임 값입니다(None 이면 늘 굽는다). 뷰 패스 고르기가 본다. */
        constexpr RenderPassCacheInputs getCacheInputs() const { return _cacheInputs; }
        /** @brief 이 패스가 이번 뷰에서 할 일이 있는 조건입니다(Always 면 늘 돈다). 뷰 패스 고르기가 본다. */
        constexpr RenderPassViewCondition getViewCondition() const { return _viewCondition; }
        /**
         * @brief 이 종류를 그리는 실행 원형의 이름입니다. nullptr 이면 일반 풀스크린 깃발이 원형을 고르거나 파이프라인 패스가 아니다.
         * @details 이 표는 파이프라인 층(쿠커도 읽는다)이라 프레임 층 실행기의 멤버를 모른다 — 이름만 적는다. 이름과 함수의 짝은 실행기 쪽 표가 컴파일 때 맞춘다
         *          (`PassExecutorTable` — `FrameRecorder::findPassExecutor` · `FramePassRecorder::findPassExecutor`. 표에 없는 이름은 static_assert 가 멈춘다).
         */
        constexpr const utf8* getExecutorName() const { return _pExecutor; }

        // 깃발(`RenderPassTraitFlag`)은 private 칸이고 아래 이름 있는 질의로만 읽는다 — 깃발을 직접 묻던 곳이 같은 질문을 서로 다른 깃발 조합으로 물어 갈라졌다.
        // 깃발 하나를 읽는 질의의 뜻은 그 깃발 상수의 설명이다. 깃발 둘 이상에서 나오는 질의만 따로 적는다.
        constexpr bool usesDepthTest() const { return hasFlag( RenderPassTraitFlag::kDepthTest ); }
        constexpr bool writesDepth() const { return hasFlag( RenderPassTraitFlag::kDepthWrite ); }
        constexpr bool usesTransparentBatch() const { return hasFlag( RenderPassTraitFlag::kDrawsTransparentBatch ); }
        constexpr bool isGenericFullscreen() const { return hasFlag( RenderPassTraitFlag::kGenericFullscreen ); }
        constexpr bool needsGPUCulling() const { return hasFlag( RenderPassTraitFlag::kRequiresGPUCulling ); }
        constexpr bool usesWaveOperations() const { return hasFlag( RenderPassTraitFlag::kUsesWaveOperations ); }
        constexpr bool hasInputContract() const { return hasFlag( RenderPassTraitFlag::kHasInputContract ); }
        constexpr bool usesFrontCulling() const { return hasFlag( RenderPassTraitFlag::kCullFront ); }
        /**
         * @brief 후처리를 끈 뷰(CCTV, 표면 값 보기)와 품질(`_minPostQuality`)로 꺼지는 효과 패스(SSAO, 블룸, 외곽선, 피사계 심도, 모션 블러, TAA)인지 반환합니다.
         * @details 빠지는 방법(`kBypassesToSource` · `kOmittedWhenOff`)이 있는 패스가 곧 꺼지는 효과다. 조명과 톤맵은 이미지를 만드는 단계라 둘 다 없다.
         */
        constexpr bool shouldSkipWithoutPostProcess() const { return hasFlag( RenderPassTraitFlag::kBypassesToSource | RenderPassTraitFlag::kOmittedWhenOff ); }
        /** @brief 파이프라인이 선언한 컬러 출력에 그리는지 반환합니다(선언이 없으면 로드 오류). 일반 풀스크린 패스는 늘 그렇다. */
        constexpr bool usesDeclaredColor() const { return hasFlag( RenderPassTraitFlag::kDrawsDeclaredColor | RenderPassTraitFlag::kGenericFullscreen ); }
        constexpr bool needsPassDesc() const { return hasFlag( RenderPassTraitFlag::kRequiresPassDesc ); }
        constexpr bool shouldBypassToSource() const { return hasFlag( RenderPassTraitFlag::kBypassesToSource ); }
        constexpr bool isOmittedWhenOff() const { return hasFlag( RenderPassTraitFlag::kOmittedWhenOff ); }
        constexpr bool isOutputPass() const { return hasFlag( RenderPassTraitFlag::kOutputPass ); }
        constexpr bool writesVelocity() const { return hasFlag( RenderPassTraitFlag::kWritesVelocity ); }
        constexpr bool writesPixelDepth() const { return hasFlag( RenderPassTraitFlag::kWritesPixelDepth ); }
        constexpr bool usesDepthCompareAlways() const { return hasFlag( RenderPassTraitFlag::kDepthCompareAlways ); }
        constexpr bool shouldCullWhenUnconsumed() const { return hasFlag( RenderPassTraitFlag::kCullWhenUnconsumed ); }
        constexpr bool usesBoxVolume() const { return hasFlag( RenderPassTraitFlag::kDrawsBoxVolume ); }
        constexpr bool overlapsAsyncCompute() const { return hasFlag( RenderPassTraitFlag::kOverlapsAsyncCompute ); }
        /** @brief 요청한 실행에서만 PSO 를 만드는 진단 패스인지 반환합니다(Shipping 은 정책이 늘 기본값이라 PSO 도 디스패치도 없다). */
        constexpr bool isDiagnostic() const { return _pDiagnosticRequest != nullptr; }

        // 아래 판정은 드로우 루프 · 머티리얼 PSO 변형(`FramePSOManager`) · 셰이더 쿠커(`ShaderCookRequestCollector`)가 같은 답을 보려고 이 표 하나에 둔다.
        // @p pListMaterialDefine 은 배치 머티리얼의 define 목록이고, nullptr 이면 머티리얼이 없는 배치다.

        constexpr bool isDepthOnly() const { return hasFlag( RenderPassTraitFlag::kDepthOnly ); }

        /**
         * @brief 이 패스가 씬 메시(GPUScene 배치)를 그리는지 반환합니다.
         * @details 머티리얼 퍼뮤테이션 PSO 를 미리 만들어 둘 대상이 이 패스들이다. 풀스크린 패스는 배치를 쓰지 않는다.
         */
        constexpr bool shouldDrawSceneMeshes() const { return hasFlag( RenderPassTraitFlag::kDrawsSceneMeshes ); }

        /**
         * @brief 이 패스가 머티리얼의 셰이더로 그리는지(아니면 패스 자신의 셰이더인지) 반환합니다.
         * @details 언리얼에서는 패스가 셰이더 타입(TShadowDepthVS 같은)을 정하고 머티리얼이 그 타입의
         *          퍼뮤테이션을 준다. 그림자와 뎁스 패스는 지오메트리만 그리므로 자기 셰이더가 기준이고, 머티리얼은
         *          define 만 적용한다. 여기서 true 인 패스만 머티리얼이 선언한 .hlsl 로 교체한다.
         */
        constexpr bool usesMaterialShader() const { return hasFlag( RenderPassTraitFlag::kUsesMaterialShader ); }

        // 실행 종류 · 범위는 private 칸이고 아래 이름 있는 질의로만 읽는다 — 같은 질문을 깃발 · 종류 비교 · 구현 칸으로 따로 묻던 곳이 갈라져 Compute 종류를 그래픽스로 본 결함이 났다.

        /** @brief 컴퓨트 PSO 로 도는 종류인지 반환합니다(표의 엔진 컴퓨트 · XML 이 셰이더를 고르는 `Compute`). 그래픽스 PSO 를 만들지 않는다. */
        constexpr bool isComputePass() const { return _execution == RenderPassExecution::EngineCompute || _execution == RenderPassExecution::PipelineCompute; }
        /** @brief XML 이 컴퓨트 셰이더를 고르는 종류(`Compute`)인지 반환합니다. 첨부를 RW 텍스처로 묶고 PSO 를 패스 이름으로 찾는다. */
        constexpr bool isPipelineComputePass() const { return _execution == RenderPassExecution::PipelineCompute; }
        /** @brief 그래픽스 패스지만 컴퓨트 구현(`_implementation="Compute"`)을 고를 수 있는 종류인지 반환합니다. 구현을 실제로 고른 패스인지는 `RenderGraphPassDesc::usesComputeImplementation` 이다. */
        constexpr bool hasComputeImplementation() const { return _execution == RenderPassExecution::GraphicsOrCompute; }

        /** @brief 뷰 그래프(`_listPass`)의 `_type` 으로 쓸 수 있는 종류인지 반환합니다. 뷰마다 다시 도는 패스입니다(내부 슬롯 · 프레임 패스 · Invalid 는 제외합니다). */
        constexpr bool isViewPass() const { return _scope == RenderPassScope::View || _scope == RenderPassScope::RepeatableView; }
        /**
         * @brief 한 파이프라인에 이 종류의 뷰 패스를 여럿 둘 수 있으면 true 입니다(표의 범위 `RepeatableView`). 실행과 PSO 가 종류가 아니라 패스 서술로 갈린다.
         * @details 그림자는 깊이 첨부의 역할이 타일을 고르고(방향광 · 점광), Compute · Fullscreen 은 셰이더가 패스마다 다르고, 후처리 머티리얼은 블렌더블 자리가 패스마다 다르고, 블룸 다운 · 업은 피라미드 단계마다 패스다.
         *          나머지 종류를 두 번 선언하면 로드 오류다(`RenderPipelineAsset::validate`). 종류 하나의 패스를 찾는 조회(`RenderPipelineAsset::findUniquePass`)는 이 종류를 컴파일 때 거절한다.
         *          "그 종류의 첫 패스" 는 둘째 패스의 서술을 조용히 버리기 때문이다. 언리얼 RDG · 유니티 Render Graph 도 패스는 인스턴스 단위다.
         */
        constexpr bool isRepeatableViewPass() const { return _scope == RenderPassScope::RepeatableView; }
        /** @brief 이 종류가 엔진 자원 @p resource 를 쓰는지 반환합니다(XML 은 첨부만 적는다 — 그래프 접근은 `FrameRecorder::appendEngineResourceAccesses`). */
        constexpr bool usesEngineResource( RenderPassEngineResource resource ) const { return ( _engineResourceMask & EnumUtil::bit<uint32>( resource ) ) != 0; }
        /**
         * @brief 프레임 그래프(`_listFramePass`)의 `_type` 으로 쓸 수 있는 종류인지 반환합니다. 프레임에 한 번 모든 뷰의 몫을 기록하는 패스입니다(`FramePassRecorder`).
         * @details 이 종류들이 곧 "그래프 앞에 C++ 가 박아 두던 일" 의 전부다. 파이프라인이 선언하지 않은 종류는 PSO 도 없고 돌지 않는다(`FramePSOManager::createPassPSOs`).
         *          InstanceSort · InstanceSortMultiPass · IndirectArgsReset · VisibleInstanceBlockOffsets · VisibleInstanceCompact 는 GPUCull 패스 안의 다른 디스패치라 따로 선언하지 않는다(표의 범위가 Internal 이다). 입자 정렬 · 메시 쓰기는 시뮬레이션과 읽는 상태가 달라
         *          (렌더 입력 · 인자를 UAV 로 쓰고 셰이더 읽기로 읽는다) 따로 선언한다. 패스 몸통은 전이하지 않고 그래프가 패스 사이에 낸다(렌더 그래프 접근 핸들 ②).
         */
        constexpr bool isFramePass() const { return _scope == RenderPassScope::Frame; }
        /** @brief 파이프라인 XML 의 `_type` 으로 쓸 수 있는 종류인지 반환합니다(뷰 패스 또는 프레임 패스. 내부 슬롯과 Invalid 는 제외합니다). */
        constexpr bool isPipelinePass() const { return isViewPass() || isFramePass(); }
        /**
         * @brief HDR 화면 출력의 패스 종류(인코딩 둘 · UI 합성)면 true 입니다. 모니터가 HDR 을 받을 때(`RHICapabilities::_displayOutputSupport` 에 SDR 밖 비트가 있을 때)만 PSO 를 만든다
         *        (`FramePSOManager::createPassPSOs`). HDR 이 없는 기계 · SDR 만 내는 백엔드는 PSO 도 패스도 없다.
         */
        constexpr bool isDisplayOutputPass() const { return hasFlag( RenderPassTraitFlag::kDisplayOutput ); }

        /**
         * @brief 이 패스에 뷰 모드(Unlit, Wireframe, Normals, Depth, Overdraw)를 적용하는지 반환합니다.
         * @details 화면 색을 만드는 지오메트리 패스만 해당한다. 그림자와 뎁스 프리패스는 제외한다.
         *          와이어프레임으로 그림자를 구우면 그림자가 선 몇 개로 남고, 뎁스 프리패스를
         *          와이어프레임으로 채우면 이후 패스의 뎁스 테스트가 삼각형 내부를 모두 버려 화면이 빈다.
         *          둘 다 "보기 방식" 이 아니라 다음 패스의 입력이므로 항상 Solid, Lit 로 둔다.
         * @note 메시 외곽선 패스는 머티리얼 셰이더를 쓰지만 뷰 모드를 받지 않습니다. 외곽선은 보기 방식이 아니라 화면의 일부이기 때문입니다.
         */
        constexpr bool shouldApplyViewMode() const { return hasFlag( RenderPassTraitFlag::kAppliesViewMode ); }

        /** @brief 이 패스 종류가 머티리얼에게 내주는 렌더 상태의 범위입니다(표: `docs/agents/Rendering.md`). 그리는 쪽과 테스트가 같은 답을 본다. */
        RenderStateOverride::Scope getMaterialStateScope() const
        {
            if ( hasFlag( RenderPassTraitFlag::kMaterialBlend ) )
                return RenderStateOverride::Scope::FixedAndBlend;
            return hasFlag( RenderPassTraitFlag::kMaterialFixedState ) ? RenderStateOverride::Scope::FixedState : RenderStateOverride::Scope::CullOnly;
        }

        /**
         * @brief 이 종류의 기본 머티리얼 거르기(`_pRequiredMaterialDefine` · `_pExcludedMaterialDefine`)입니다. 서술이 없는 내부 슬롯과, 서술이 칸을 비운 파이프라인 패스가 쓴다.
         * @details 드로우 루프, 머티리얼 PSO 변형, 셰이더 쿠커가 같은 판정(`MaterialPassFilter::shouldDraw`)을 쓴다. 셋이 갈리면 쿠킹하지 않은 변형을 런타임이 찾거나,
         *          외곽선을 모르는 셰이더가 외곽선 패스의 앞면 컬링으로 그려져 뒷면이 화면을 덮는다. 값은 처음 물을 때 한 번 지은 표다(프레임마다 글을 만들지 않는다).
         */
        SW_API const MaterialPassFilter& getDefaultMaterialFilter() const;

        /// @brief `getReadableRoleMask` 가 "보지 않는다" 를 뜻하는 값입니다(입력 계약이 없는 종류 — 메시 패스 · Compute).
        static constexpr uint64 kAnyRoleMask = ~uint64{ 0 };
        /**
         * @brief 서술 없이 표만으로 만든 이 종류의 셰이더가 읽어도 되는 엔진 역할(`g_<Role>Index`)의 비트 집합입니다(비트 번호 = `EngineTextureRole` 값). 입력 계약의 필수 · 선택 역할과 기본 기록 칸이다.
         * @details 계약 밖 역할을 읽으면 그래프가 그 칸에 텍스처를 걸지 않아 셰이더가 무효 번호를 읽는다. 쿠커(쿠킹 오류)와 런타임 PSO 검사가 이 값을 본다. 입력 계약이 없는 종류는 `kAnyRoleMask` 다.
         */
        constexpr uint64 getReadableRoleMask() const { return getReadableRoleMask( _defaultHistoryRole ); }
        /** @brief 파이프라인 패스 @p pass 의 셰이더가 읽어도 되는 역할입니다. 기록 칸은 서술이 덮은 값(`_resolvedHistoryRole`)이다. */
        constexpr uint64 getReadableRoleMask( const RenderGraphPassDesc& pass ) const { return getReadableRoleMask( pass._resolvedHistoryRole ); }

        /**
         * @brief 이 패스가 그리는 배치 목록(반투명 · 불투명)이 이 머티리얼의 배치가 가는 목록인지 반환합니다. 머티리얼이 없는 배치(nullptr)는 불투명 목록이다.
         * @details 반투명 목록에는 `alphaMode="Blend"` 머티리얼만 가고, 그 머티리얼만 `MATERIAL_BLEND_TRANSLUCENT` 를 낸다(읽기 검사 `Material.DrawListMismatch`).
         *          다른 목록의 패스는 그 배치를 만나지 않으므로 변형 PSO 도 셰이더 바이너리도 필요 없다 — 유리 머티리얼의 G버퍼 · 그림자 변형, 불투명 머티리얼의 반투명 패스 변형.
         *          PSO 미리 만들기(`MaterialPSOVariantManager::warmPinnedMaterialPSOs`), 파이프라인의 머티리얼 패스 판정(`RenderPipelineAsset::findMissingMaterialPass`), 셰이더 쿠커가 같은 함수를 부른다.
         *          언리얼 `FMeshPassProcessor` 가 블렌드 모드로 메시 배치를 패스마다 거르는 자리다(베이스 패스는 반투명을, 반투명 패스는 불투명을 받지 않아 그 셰이더도 만들지 않는다).
         */
        bool shouldDrawBatchListOf( const vector<string>* pListMaterialDefine ) const
        {
            return usesTransparentBatch() == hasMaterialDefine( pListMaterialDefine, kMaterialTranslucentDefine );
        }

        /**
         * @brief 깊이만 쓰는 패스(그림자 · 깊이 프리패스)가 이 머티리얼의 배치를 패스 셰이더 대신 머티리얼의 셰이더로 그리는지 반환합니다.
         * @details 깊이 패스는 지오메트리만 그리므로 보통 자기 셰이더(shadow_depth.hlsl)가 기준이다. 덮는 모양이나 정점 자리를 머티리얼 코드가 정하면
         *          그 셰이더는 같은 모양을 못 만든다 — 알파 컷오프(머리카락 카드가 사각형 그림자를 드리운다)와 정점 변형(흔드는 식생의 그림자가 서 있다).
         *          언리얼이 Masked · World Position Offset 머티리얼만 자기 깊이 · 그림자 셰이더를 컴파일하고 나머지는 기본 머티리얼의 것을 나눠 쓰는 것과 같다.
         *          깊이 프리패스는 모양을 바꾸는 머티리얼(컷오프 · 변위 · 정점 변형)을 모두 갈아탄다. 프리패스가 돈 프레임의 불투명 패스는 깊이를 쓰지 않아
         *          (`ForwardOpaqueNoDepthWrite`) 프리패스에서 빠진 배치는 장면 깊이에 남지 않는다(지형이 빠지자 그 아래의 물이 지형을 덮었다).
         *          언리얼 EarlyZ(r.EarlyZPass 의 전체 불투명) · 유니티 URP Depth Priming 도 WPO 머티리얼을 자기 깊이 셰이더로 프리패스에 넣는다.
         *          외곽선 깊이 패스는 늘 머티리얼 셰이더다 — 껍질을 머티리얼 코드가 민다.
         *          갈아타는 머티리얼 셰이더는 `SW_PASS_SHADOW` · `SW_PASS_DEPTH_PREPASS` 퍼뮤테이션을 가져야 한다(뼈대 material_shader_main.hlsli 가 둘 다 만든다).
         *          런타임 PSO 변형(`MaterialPSOVariantManager::createMaterialPSOVariant`)과 셰이더 쿠커가 같은 함수를 부른다.
         */
        bool usesMaterialShaderForDepth( const vector<string>* pListMaterialDefine ) const
        {
            if ( isDepthOnly() == false )
                return false;
            if ( usesMaterialShader() )
                return true;
            return hasMaterialDefine( pListMaterialDefine, kMaterialAlphaCutoffDefine ) || hasMaterialDefine( pListMaterialDefine, kMaterialDisplacementDefine ) ||
                   hasMaterialDefine( pListMaterialDefine, kMaterialVertexDeformDefine );
        }

        /**
         * @brief 이 패스가 이 머티리얼의 배치를 헐 · 도메인 스테이지(머티리얼 셰이더의 `HSMain` · `DSMain`)를 붙여 그리는지 반환합니다.
         * @details 머티리얼 셰이더로 그리는 패스(본 · G버퍼 · 외곽선)와 머티리얼 셰이더로 갈아탄 깊이 패스가 변위 머티리얼(`MATERIAL_DISPLACEMENT`)을 그릴 때다.
         *          패스 셰이더로 그리는 배치는 머티리얼의 헐 · 도메인을 모른다. 런타임 PSO 변형(`MaterialPSOVariantManager::createMaterialPSOVariant`)과 셰이더 쿠커가 같은 함수를 부른다.
         */
        bool isMaterialTessellated( const vector<string>* pListMaterialDefine ) const
        {
            if ( hasMaterialDefine( pListMaterialDefine, kMaterialDisplacementDefine ) == false )
                return false;
            return usesMaterialShader() || usesMaterialShaderForDepth( pListMaterialDefine );
        }

        /**
         * @brief 깊이 패스가 머티리얼 셰이더로 그릴 때 픽셀 스테이지가 있는지 반환합니다 — 알파 컷오프 · 등장 디더만 있다(버리기가 픽셀에서 일어난다).
         * @details 정점 변형만이면 정점 스테이지뿐이다. 컬러 출력이 없으므로 픽셀 셰이더는 아무것도 쓰지 않고 `clip` 만 한다.
         *          등장 디더를 빼면 프리패스가 물체의 깊이를 다 써 기본 패스가 버린 픽셀 자리에 뒤의 물체가 그려지지 않는다(구멍 — 패스 셰이더 쪽 `needsFadeDitherPixelStage` 와 같다).
         */
        bool hasMaterialDepthPixelStage( const vector<string>* pListMaterialDefine ) const
        {
            return usesMaterialShaderForDepth( pListMaterialDefine ) &&
                   ( hasMaterialDefine( pListMaterialDefine, kMaterialAlphaCutoffDefine ) || hasMaterialDefine( pListMaterialDefine, kAppearanceDitherDefine ) );
        }

        /**
         * @brief 깊이만 쓰는 패스가 패스 셰이더(shadow_depth.hlsl)로 등장 디더 변형을 그릴 때 픽셀 스테이지를 붙이는지 반환합니다.
         * @details 패스 셰이더의 깊이 패스는 컬러 출력이 없어 픽셀 스테이지가 없다(`RenderPassKindInfo::enumerateShaderStages`). 등장 디더는 픽셀을 버리므로 그 변형에만 붙인다 —
         *          붙이지 않으면 프리패스가 물체의 깊이를 다 써 기본 패스가 버린 픽셀 자리에 뒤의 물체가 그려지지 않는다(구멍).
         *          머티리얼 셰이더로 그리는 깊이 배치는 `hasMaterialDepthPixelStage` 가 같은 까닭으로 픽셀 스테이지를 붙인다.
         *          런타임 PSO 변형(`MaterialPSOVariantManager::createMaterialPSOVariant`)과 셰이더 쿠커가 같은 함수를 부른다.
         */
        bool needsFadeDitherPixelStage( const vector<string>* pListMaterialDefine ) const
        {
            return isDepthOnly() && usesMaterialShaderForDepth( pListMaterialDefine ) == false && hasMaterialDefine( pListMaterialDefine, kAppearanceDitherDefine );
        }

        /** @brief 머티리얼 define 목록에 이 define 이 있는지 반환합니다. nullptr(머티리얼 없는 배치)이면 false 입니다. */
        static bool hasMaterialDefine( const vector<string>* pListMaterialDefine, const utf8* pDefine )
        {
            if ( pListMaterialDefine == nullptr )
                return false;
            return VectorUtil::contains( *pListMaterialDefine, pDefine );
        }

    private:
        friend struct RenderPassKindTable;

        /** @brief 깃발 @p flag 가 켜져 있는지 확인합니다(표 검사 · 위 질의만 쓴다). */
        constexpr bool hasFlag( uint32 flag ) const { return ( _flags & flag ) != 0; }

        /** @brief 입력 계약의 역할에 기록 칸 @p historyRole(Invalid 면 없음)을 더한 집합입니다. 표의 기본값과 서술이 덮은 값을 같은 식으로 센다. */
        constexpr uint64 getReadableRoleMask( EngineTextureRole historyRole ) const
        {
            if ( hasFlag( RenderPassTraitFlag::kHasInputContract ) == false )
                return kAnyRoleMask;
            uint64 mask = _inputContract.getRoleMask();
            if ( historyRole != EngineTextureRole::Invalid )
                mask |= EnumUtil::bit<uint64>( historyRole );
            return mask;
        }

    private:
        RenderPassExecution _execution{ RenderPassExecution::Graphics }; ///< GPU 에서 도는 방식입니다(표가 정한다)
        RenderPassScope     _scope{ RenderPassScope::Unset };            ///< XML 의 어디에 적는지입니다(표가 줄마다 적는다)
        uint32              _flags{ 0 };                                 ///< `RenderPassTraitFlag` 의 합입니다(표가 정한다)
        uint32              _engineResourceMask{ 0 };                    ///< 쓰는 엔진 자원(`RenderPassEngineResource` 비트)입니다(표가 정한다)
        // 칸의 뜻은 같은 이름의 getter 에 적는다.
        DataPath EngineDefaultAssets::*   _pDefaultShader{ nullptr };
        const utf8*                       _pPassDefine{ nullptr };
        const utf8*                       _pExecutor{ nullptr };
        const utf8*                       _pRequiredMaterialDefine{ nullptr };
        const utf8*                       _pExcludedMaterialDefine{ nullptr };
        const RHIFormat*                  _pColorFormat{ nullptr };
        RenderPassBlend                   _blend{ RenderPassBlend::None };
        RenderPassInputSignature          _inputContract{};
        EngineTextureRole                 _defaultHistoryRole{ EngineTextureRole::Invalid };
        const utf8*                       _pName{ nullptr };
        NameHash                          _nameHash{ 0 }; ///< `_pName` 의 열쇠 해시입니다(`RenderPassKindKey`). 표의 색인이 이 값으로 줄을 찾는다
        uint32                            _index{ 0 };
        const utf8*                       _pTargetSourceKind{ nullptr };
        const ComputeShaderParameterInfo* _pComputeParameters{ nullptr };
        uint32                            _computeParameterCount{ 0 };
        uint32                            _colorTargetCount{ 1 };
        RenderPassVisibility              _requiredVisibleBatches{ RenderPassVisibility::None };
        RenderPassCacheInputs             _cacheInputs{ RenderPassCacheInputs::None };
        RenderPassViewCondition           _viewCondition{ RenderPassViewCondition::Always };
        uint8 RenderDiagnosticsPolicy::* _pDiagnosticRequest{ nullptr }; ///< nullptr 이면 진단 패스가 아니다
        uint8                            _highlightStyleMask{ 0 };
    };

    /**
     * @struct RenderPassShaderSelection
     * @brief 패스 PSO 가 컴파일할 셰이더 경로와 define 목록입니다.
     */
    struct RenderPassShaderSelection
    {
        string         _shaderPath;
        vector<string> _listDefine;
    };

    /** @struct RenderPassShaderStage @brief 패스 PSO 하나가 컴파일하는 셰이더 스테이지 하나입니다. */
    struct RenderPassShaderStage
    {
        ShaderStage    _stage{};
        string         _shaderPath;
        string         _entryPoint; ///< 해석한 진입점입니다(XML 이 비우면 스테이지 기본값). 지오메트리 · 헐 · 도메인은 XML 이 적은 패스만 나온다
        vector<string> _listDefine;
    };

    /** @struct RenderPassShaderStages @brief 패스 하나가 컴파일하는 셰이더 스테이지 전부입니다(`RenderPassKindInfo::enumerateShaderStages`). */
    struct RenderPassShaderStages
    {
        /** @brief 패스 PSO 의 스테이지입니다 — 컴퓨트 종류는 CS 하나, 그래픽스는 VS 에 컬러 출력(또는 픽셀 깊이)이 있으면 PS, XML 이 적으면 GS · HS · DS 입니다. */
        vector<RenderPassShaderStage> _listStage;
        /** @brief 컴퓨트 구현(`_implementation="Compute"`)의 CS 입니다. 네이티브 bindless 에서만 돌지만(`RenderGraphPassDesc::usesComputeImplementation`) 쿠커는 늘 굽는다(에뮬 백엔드는 픽셀 구현이 돈다). */
        optional<RenderPassShaderStage> _computeImplementation;

        /** @brief 스테이지 @p stage 가 있으면 true 입니다. */
        [[nodiscard]] bool hasStage( ShaderStage stage ) const
        {
            return VectorUtil::containsBy<&RenderPassShaderStage::_stage>( _listStage, stage );
        }
    };
} // namespace sw

#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindTable.inl"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
