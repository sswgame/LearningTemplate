#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/unordered_set.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Renderer/Extension/IRenderExtension.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/Resource/MaterialPSOVariantManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/PreparedGraphicsPSO.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/Scene/GPUMaterialRegistry.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 패스 서술이 없는 PSO(`pPassDesc` 없음)의 깊이 · 블렌드 · 컬을 표에서 정합니다. 파이프라인 패스와 대신 그리는 슬롯은 XML 값이 그대로 들어간다(`applyPassRenderState`). */
        void applyInternalPassRenderState( RHIPipelineStateDesc& desc, const RenderPassTypeInfo& info )
        {
            RenderState& state       = desc._renderState;
            state                    = RenderState{};
            state._bEnableDepthTest  = info.usesDepthTest() ? SW_TRUE : SW_FALSE;
            state._bEnableDepthWrite = ( info.usesDepthTest() && info.writesDepth() ) ? SW_TRUE : SW_FALSE;
            if ( info.usesDepthCompareAlways() )
                state._depthCompare = CompareOp::Always;
            switch ( info.getBlend() )
            {
                case RenderPassBlend::None:
                    break;
                case RenderPassBlend::Straight:
                    state.setAllBlendTargets( BlendTargetState::makeStraightAlpha() );
                    break;
                case RenderPassBlend::Premultiplied:
                    state.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
                    break;
            }
            // 풀스크린 삼각형의 와인딩에는 앞뒤 의미가 없다. 컬링하면 화면이 빈다.
            if ( info.shouldDrawSceneMeshes() == false )
                state._cullMode = CullMode::None;
            else
                state._cullMode = info.usesFrontCulling() ? CullMode::Front : CullMode::Back;
        }

        /**
         * @brief 깊이 테스트에 맞춰 깊이 형식을 정합니다.
         * @details 뎁스를 쓰지 않는 패스(풀스크린)는 렌더 패스에 DSV 를 붙이지 않는데, desc 의 기본값이 D24 라서
         *          PSO 는 "뎁스 있음" 으로 만들어졌다. DX12 는 null DSV 를 PSO 뎁스 포맷이 UNKNOWN 일 때만 허용하므로 그런 패스의 드로우마다 검증 오류가 났다.
         */
        void finishPassRenderState( RHIPipelineStateDesc& desc )
        {
            desc._depthStencilFormat = ( desc._renderState._bEnableDepthTest != SW_FALSE ) ? constant::render::kDepthStencilFormat : RHIFormat::Unknown;
        }

        /**
         * @brief 패스 셰이더가 실제로 읽는 엔진 역할(`g_<역할>Index`, 리플렉션의 `Used`)이 그 패스 형식의 입력 계약 안인지 봅니다. 밖이면 오류이고 false 입니다.
         * @details 계약에 없는 역할은 그래프가 걸지 않아 무효 인덱스다 — 셰이더의 판정이 조용히 상수가 된다(SSR 이 계약 밖 GBufferAlbedo 를 읽던 545d9cf099).
         *          엔진 PassCB 는 모든 역할의 인덱스 칸을 가지므로 칸이 있는 것이 아니라 읽는 것을 본다. 쓰임을 모르는 리플렉션(SPIR-V · GLSL · 쿠킹 매니페스트)은 건너뛴다 —
         *          DX 백엔드의 개발 실행 · 시나리오가 잡는다(언리얼 RDG 가 패스 파라미터 밖 자원 접근을 검증 단계에서 잡는 자리).
         */
        bool validatePassInputContract( const hashed_string& passType, uint64 readableRoleMask, const ShaderBindingLayout& layout )
        {
            if ( readableRoleMask == RenderPassTypeInfo::kAnyRoleMask )
                return true;
            bool bInside = true;
            for ( const ShaderBindingSlot& slot : layout.getSlots() )
            {
                for ( const ShaderVariableInfo& member : slot._listCbMember )
                {
                    EngineTextureRole role       = EngineTextureRole::Invalid;
                    const bool        bReadsRole = member._usage == ShaderVariableUsage::Used && RenderPassInputSignature::tryParseRoleIndexVariable( member._name, role );
                    if ( bReadsRole == false || ( ( readableRoleMask >> static_cast<uint32>( role ) ) & 1u ) != 0 )
                        continue;
                    SW_LOG_ERROR_ID( "FramePSOManager.PassReadsRoleOutsideContract",
                                     "Pass %# reads engine role '%#' (%#) but its input contract does not have it - the graph binds no texture there and the shader reads an invalid index; add the role to the contract (RenderPassTypeInfo) and the pipeline inputs",
                                     passType, RenderPassInputSignature::getEngineTextureRoleName( role ), member._name.c_str() );
                    bInside = false;
                }
            }
            return bInside;
        }

        /**
         * @brief 앞 패스 @p earlier 의 PSO 를 @p pass 가 함께 쓸 수 있는 조건입니다(서술 지문은 부르는 쪽이 견준다). 종류가 다르면 실행 · 머티리얼 변형 규칙이 다르다.
         * @details 머티리얼 거르기는 PSO 서술에 들지 않는다 — 거르기가 다른 두 패스가 PSO 를 함께 쓰면 변형은 앞 패스의 거르기로만 만들어져 뒤 패스가 그리는 배치의 변형이 빠진다.
         */
        bool isSamePassPSO( const RenderGraphPassDesc& earlier, const RenderGraphPassDesc& pass )
        {
            return earlier._type == pass._type && earlier._resolvedMaterialFilter == pass._resolvedMaterialFilter;
        }
    } // namespace

    void FramePSOManager::applyPassRenderState( RHIPipelineStateDesc& desc, const hashed_string& passType, const RenderGraphPassDesc* pPassDesc )
    {
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( passType );
        if ( pPassDesc != nullptr )
            desc._renderState = pPassDesc->_resolvedRenderState; // 조합은 읽을 때 검사했다(`RenderPipelineAsset::validate`)
        else
            applyInternalPassRenderState( desc, info );
        // 대신 그리는 슬롯은 프리패스가 쓴 같은 깊이를 다시 그린다 — 패스의 상태 가운데 깊이만 엔진이 정한다(쓰지 않고, 같은 값이 통과하게 견준다).
        // 패스가 적은 Less 를 물려받으면 모두 탈락한다. 유니티 URP 의 depth priming · 언리얼 베이스 패스도 프리패스 뒤의 깊이 상태를 덮는다.
        if ( info.getTargetSourceType() != hashed_string{} )
        {
            desc._renderState._bEnableDepthWrite = SW_FALSE;
            desc._renderState._depthCompare      = CompareOp::LessEqual;
        }
        finishPassRenderState( desc );
    }

    struct FramePSOManager::Impl
    {
        /** @brief 셋업이 만들 그래픽스 패스 PSO 하나입니다. `_outputFormat` 이 `Unknown` 이면 엔진 패스 PSO, 아니면 그 대상 포맷의 출력 패스 변형입니다. */
        struct PassPSOJob
        {
            RHIPipelineStateDesc       _desc{};
            hashed_string              _passType{ hashed_string{} };
            RHIFormat                  _outputFormat{ RHIFormat::Unknown };
            hashed_string              _pipelinePassName;      ///< 파이프라인 패스면 그 이름입니다(PSO 의 열쇠). 비면 엔진 슬롯 `_passType` 이다
            uint64                     _readableRoleMask{ 0 }; ///< 셰이더가 읽어도 되는 역할(`RenderPassTypeInfo::getReadableRoleMask` — 패스면 그 서술의 기록 칸이 든다). 0 은 아무것도 읽지 못한다
            const RenderGraphPassDesc* _pPassDesc{ nullptr };  ///< 파이프라인 패스면 그 서술(파이프라인 에셋이 관리자보다 오래 산다). 풀스크린 패스의 이름 칸을 PSO 리플렉션과 견준다
            PreparedGraphicsPSO        _prepared{};            ///< 앞단(작업 풀)이 지은 스테이지 · 레이아웃
        };
        /** @brief 셋업이 만들 컴퓨트 패스 PSO 하나입니다(셰이더 경로 · define 은 쿠커와 같은 `RenderPassTypeInfo::selectShader`). */
        struct ComputePSOJob
        {
            string                      _shaderPath;
            string                      _entryPoint; ///< 비면 스테이지 기본값입니다
            vector<string>              _listDefine;
            hashed_string               _pipelinePassName; ///< 파이프라인 컴퓨트 패스면 그 이름입니다(비면 엔진 슬롯 `_passType`)
            hashed_string               _passType{ hashed_string{} };
            ComputeShaderParameterTable _parameters{};       ///< 셰이더의 매개변수 표(PSO 를 만들 때 리플렉션에 푼다)
            RHICompiledShaderStage      _stage{};            ///< 앞단(작업 풀)이 지은 스테이지(`IRHIDevice::compileComputeStage`)
            RHIPipelineStateDesc        _layoutDesc{};       ///< 레이아웃 · 핫 리로드 대조에 적는 서술(컴퓨트 경로 · 진입점 · define 만)
            const ShaderBindingLayout*  _pLayout{ nullptr }; ///< `_layoutDesc` 의 레이아웃. 셰이더 컴파일이 지면 nullptr 이다(`PreparedGraphicsPSO::_pLayout` 과 같다)
            bool                        _bCompiled{ false };
        };

        IRHIDevice* const&         _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조합니다(생성자 참고). nullptr 이면 아무것도 만들지 않는다
        const RenderPipelineAsset& _pipeline;
        const GPUScene&            _gpuScene;
        const RenderFrameSettings& _frameSettings; ///< 렌더러의 프레임 설정 사본(`FrameRenderState::_settings`) — 빌더 스레드 사용(`_bPSOAsync`)
        /// @brief 이 관리자가 소유하는 저장소입니다(엔진 패스 PSO, 출력 PSO, 머티리얼 변형과 그 바인딩 레이아웃). 빌려 쓰는 관리자는 이것을 비워 둔다.
        RenderPSOCache _cache;
        /// @brief 찾고 넣는 저장소입니다. 주 렌더러는 자기 `_cache`, 미리보기 씬 렌더러는 주 렌더러의 것입니다(`shareCache`).
        RenderPSOCache* _pCache;
        /// @brief 파이프라인 패스(`_listPass` 차례)마다 그 PSO 를 가진 패스의 이름입니다 — 자기 이름이거나, 서술 · 머티리얼 필터가 같은 앞 패스의 이름이다. 비면 PSO 가 없다(`createPassPSOs` 가 정한다).
        vector<hashed_string> _listPassPSOOwner;
        /// @brief 머티리얼 PSO 변형(배치 조건 · 변형 생성 · 비동기 빌더 · 배치 PSO 표)입니다. 위 저장소 · 패스 PSO 주인을 참조로 읽는다.
        MaterialPSOVariantManager _variants;
        /// @brief `warmGraphicsShaders` 가 지었고 `getOrCreateGlobalPSO` 가 아직 꺼내지 않은 코드 PSO 의 앞단입니다(키 = 서술 지문, 렌더 스레드만 쓴다).
        ///        핫 리로드 · 해제가 비운다 — 옛 바이트코드 · 버린 레이아웃을 들고 있다.
        unordered_map<uint64, PreparedGraphicsPSO> _mapPreparedGlobalPSO;
        Impl( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene, const RenderFrameSettings& frameSettings )
            : _pDevice{ pDevice }
            , _pipeline{ pipeline }
            , _gpuScene{ gpuScene }
            , _frameSettings{ frameSettings }
            , _cache{}
            , _pCache{ &_cache }
            , _listPassPSOOwner{}
            , _variants{ pDevice, _pCache, pipeline, gpuScene, frameSettings, _listPassPSOOwner }
            , _mapPreparedGlobalPSO{}
        {
        }

        /** @brief 패스 PSO 를 만들지 못한 이유를 남긴다. 그 패스는 그리지 않는다(다른 패스의 PSO 로 대신하지 않는다). */
        static void logPassPSOFailed( const hashed_string& passType, const utf8* pShaderPath )
        {
            SW_LOG_ERROR_ID( "FramePSOManager.EnginePSOPassCould", "Engine PSO for pass %# could not be created (shader '%#') - the pass draws nothing", passType, pShaderPath );
        }

        /**
         * @brief 새 PSO 를 만들지 못한 칸에 셰이더 핫 리로드 앞의 PSO 를 되돌렸으면(@p previous 가 0 이 아니다) 그 패스가 옛 PSO 로 계속 돈다고 알리고 true 다.
         * @details 되돌린 값은 `RenderPSOCache::restore*PSO` 의 답이다. 리로드가 아닌 첫 생성은 맡아 둔 것이 없어 늘 false 다. 로그와 함께 저장소의 되돌림 알림(개발 도구의 리로드 알림)에도 싣는다.
         */
        [[nodiscard]] bool reportPassPSOKept( RHIPipelineStateHandle previous, const hashed_string& passType, const RHIPipelineStateDesc& desc ) const
        {
            if ( previous == nullptr )
                return false;
            SW_LOG_ERROR_ID( "FramePSOManager.PassPSOKeptPrevious", "패스 %# 의 PSO 를 셰이더 리로드 뒤에 다시 만들지 못했다(셰이더 '%#') - 앞서 만든 PSO 로 계속 그린다", passType,
                             desc._computeShaderPath.empty() ? desc._vertexShaderPath : desc._computeShaderPath );
            _pCache->notifyKeptPrevious( desc, passType.view() );
            return true;
        }

        /** @brief 컴퓨트 패스 PSO 를 만들지 못했다 — 셰이더 핫 리로드가 맡아 둔 옛 PSO 가 있으면 그 칸(패스 이름이나 엔진 슬롯)에 되돌리고 알린다. 되돌렸으면 true 다. */
        [[nodiscard]] bool restoreComputePSO( const ComputePSOJob& job ) const
        {
            const RHIPipelineStateHandle previous =
                job._pipelinePassName.empty() == false ? _pCache->restorePipelineComputePSO( job._pipelinePassName, job._pLayout ) : _pCache->restoreEnginePSO( job._passType, job._pLayout );
            return reportPassPSOKept( previous, job._passType, job._layoutDesc );
        }

        void collectOutputPSOJobs( vector<PassPSOJob>& inoutListJob )
        {
            // 주 출력에 그리는 패스(Present · Canvas · Present 를 대신하는 FSR 의 RCAS)의 대상은 백버퍼(디바이스가 실제 채택한 포맷), 오프스크린 렌더 타깃(에디터 씬 뷰 · 게임 뷰 등,
            // 계약값 kOffscreenColorFormat), 스크린샷 캡처 텍스처(계약값 kBackBufferFormat)다. 모두 셋업에서 만들어 둔다.
            // 출력 패스는 표의 OutputPass 가 정하고, 파이프라인에 Tonemap 이 있으면 그것도 더한다(덧그릴 것이 없는 뷰는 출력에 바로 그린다 — `FrameRecorder::canDrawTonemapToOutput`).
            // HDR 을 받는 모니터면 장면 출력 RT(`FrameDisplayEncode` — Present · RCAS 가 그린다)의 포맷도 더한다. 실행 중 HDR 을 켜도 셋업의 이 PSO 를 쓴다. 받지 않으면 Unknown(건너뛴다).
            const RHICapabilities caps        = _pDevice->getCapabilities();
            const bool            bDisplayHDR = caps.hasHDRDisplayOutput();
            // 첫 칸은 화면 UI 대상 포맷(SDR 이면 백버퍼 포맷)이다 — HDR 이면 백버퍼(R10G10B10A2 · R16F)에 그리는 출력 패스는 인코딩 하나뿐이라 그 포맷의 변형을 만들지 않는다.
            const RHIFormat arrTargetFormat[] = { _pDevice->getUITargetFormat(), constant::render::kOffscreenColorFormat, constant::render::kBackBufferFormat,
                                                  bDisplayHDR ? RHIFormat::R16G16B16A16_FLOAT : RHIFormat::Unknown };
            for ( const RenderPassTypeInfo& info : RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType )
            {
                const hashed_string        passType{ info.getName() };
                const RenderGraphPassDesc* pTonemap       = info.isTonemapStage() ? _pipeline.findUniquePass( passType ) : nullptr;
                const bool                 bDirectTonemap = pTonemap != nullptr && pTonemap->hasOptionalStage() == false;
                if ( info.isOutputPass() == false && bDirectTonemap == false )
                    continue;
                for ( const RHIFormat format : arrTargetFormat )
                {
                    RHIPipelineStateHandle existing{ 0 };
                    if ( format == RHIFormat::Unknown || _pCache->tryGetOutputPSO( passType, format, existing ) )
                        continue;
                    // 백버퍼 포맷과 캡처 포맷이 같을 수 있다 — 같은 변형을 두 번 만들지 않는다.
                    bool bQueued{ false };
                    for ( const PassPSOJob& queued : inoutListJob )
                    {
                        bQueued = bQueued || ( queued._passType == passType && queued._outputFormat == format );
                    }
                    if ( bQueued )
                        continue;
                    PassPSOJob job;
                    job._passType         = passType;
                    job._outputFormat     = format;
                    job._readableRoleMask = info.getReadableRoleMask();
                    // 주 출력에 그리는 PSO 다 — 없으면 화면에 아무것도 낼 수 없고, 다른 PSO · 복사로 대신하지 않으므로 여기서 멈춘다.
                    if ( tryMakePassPSODesc( passType, _pipeline.findUniquePass( passType ), format, job._desc ) == false )
                        FatalFormat::reportFatalError( "Output pass %# could not create its PSO for target format %# - nothing can be presented", passType, static_cast<uint32>( format ) );
                    inoutListJob.push_back( std::move( job ) );
                }
            }
        }

        /** @brief @p outputFormat 은 주 출력에 그리는 패스의 대상 포맷입니다 — 대상은 그 하나뿐이라 표의 컬러 대상 수를 읽지 않습니다. */
        bool tryMakePassPSODesc( const hashed_string& passType, const RenderGraphPassDesc* pPassDesc, optional<RHIFormat> outputFormat, RHIPipelineStateDesc& outDesc ) const
        {
            // 파이프라인 패스는 XML 의 값(셰이더 · 진입점 · 렌더 상태 · 퍼뮤테이션 · 타깃)이 그대로 들어간다. 표는 XML 이 비운 셰이더의 기본값, 패스 define, XML 에 없는 내부 슬롯의 값이다.
            // 셰이더와 define 은 쿠커와 같은 함수(RenderPassTypeInfo::selectShader)로 정한다. 어긋나면 Shipping 에서 매니페스트 미스가 난다.
            const RenderPassTypeInfo& info = RenderPassTypeInfo::find( passType );
            // 스테이지(경로 · 진입점 · define)는 쿠커와 같은 함수(`RenderPassTypeInfo::enumerateShaderStages`)로 정한다. 어긋나면 Shipping 에서 매니페스트 미스가 난다.
            const RenderPassTypeInfo::ShaderStages stages = RenderPassTypeInfo::enumerateShaderStages( passType, pPassDesc, _pipeline.getDesc()._listAttachment, engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>() );

            RHIPipelineStateDesc& desc = outDesc;
            desc                       = RHIPipelineStateDesc{};
            applyPassRenderState( desc, passType, pPassDesc );
            for ( const RenderPassTypeInfo::ShaderStages::Stage& stage : stages._listStage )
            {
                desc._listShaderDefine = stage._listDefine; // 그래픽스 스테이지는 같은 define 을 쓴다
                if ( stage._stage == ShaderStage::Vertex )
                {
                    desc._vertexShaderPath = stage._shaderPath;
                    desc._vertexEntryPoint = stage._entryPoint;
                }
                else if ( stage._stage == ShaderStage::Pixel )
                {
                    desc._pixelShaderPath = stage._shaderPath;
                    desc._pixelEntryPoint = stage._entryPoint;
                }
                else if ( stage._stage == ShaderStage::Geometry )
                {
                    desc._geometryEntryPoint = stage._entryPoint;
                }
                else if ( stage._stage == ShaderStage::Hull )
                {
                    desc._hullEntryPoint = stage._entryPoint;
                    desc._topology       = RHIPrimitiveTopology::PatchList3;
                }
                else if ( stage._stage == ShaderStage::Domain )
                {
                    desc._domainEntryPoint = stage._entryPoint;
                }
            }
            const RHIFormat* const pFormats    = outputFormat.has_value() ? &*outputFormat : info.getColorFormats();
            const uint32           targetCount = outputFormat.has_value() ? 1u : info.getColorTargetCount();
            if ( fillPassRenderTargetFormats( desc, pPassDesc, pFormats, targetCount ) == false )
            {
                SW_LOG_ERROR_ID( "FramePSOManager.PassNoRenderTarget", "Pass %# has no render target format (no fixed format, and no color output declaration with a known format) - no PSO is created", passType );
                return false;
            }
            desc._sampleCount = outputFormat.has_value() ? 1u : findTargetSampleCount( pPassDesc );
            // 픽셀 스테이지는 스테이지 목록이 컬러 RT 수로 정했다 — 여기서 센 RT 수와 같은 답이어야 이 desc 를 물려받는 머티리얼 변형(createMaterialPSOVariant)도 쿠커가 구운 조합이다.
            SW_ASSERT( desc._pixelEntryPoint.empty() == ( desc._renderTargetCount == 0 && info.writesPixelDepth() == false ) );
            return true;
        }

        /** @brief 패스가 여는 첨부의 샘플 수입니다. 한 패스의 첨부는 모두 같으므로(로드 검증) 처음 찾은 선언이 답한다. 선언한 첨부가 없으면(스왑체인 · 고정 포맷) 1 입니다. */
        uint32 findTargetSampleCount( const RenderGraphPassDesc* pPassDesc ) const
        {
            if ( pPassDesc == nullptr )
                return 1;
            const RenderPassAttachment* pAttachment = _pipeline.getDesc().findAttachment( pPassDesc->_depthAttachment );
            for ( const hashed_string& output : pPassDesc->_listOutput )
            {
                if ( pAttachment == nullptr )
                    pAttachment = _pipeline.getDesc().findAttachment( output );
            }
            return pAttachment != nullptr ? pAttachment->_sampleCount : 1u;
        }

        bool fillPassRenderTargetFormats( RHIPipelineStateDesc& desc, const RenderGraphPassDesc* pPassDesc, const RHIFormat* pRTVFormats,
                                          uint32 renderTargetCount ) const
        {
            desc._renderTargetCount = MathUtil::min( renderTargetCount, kMaxColorAttachments );
            if ( pRTVFormats != nullptr )
            {
                for ( uint32 rtIndex = 0; rtIndex < desc._renderTargetCount; ++rtIndex )
                {
                    desc._arrRTVFormat[rtIndex] = pRTVFormats[rtIndex];
                }
                return true;
            }
            if ( pPassDesc != nullptr && pPassDesc->_listOutput.empty() == false )
            {
                // 출력 선언에서 컬러 RT 를 센다. 쿠커가 픽셀 스테이지 유무를 판정하는 것과 같은 함수다. Swapchain 출력은 포맷을 모른다(Unknown) —
                // 그 포맷은 출력 패스의 대상 포맷(pRTVFormats)으로만 정하므로 여기까지 오면 근거가 없다.
                desc._renderTargetCount = pPassDesc->collectColorOutputFormats( _pipeline.getDesc()._listAttachment, desc._arrRTVFormat, kMaxColorAttachments, renderTargetCount );
                for ( uint32 rtIndex = 0; rtIndex < desc._renderTargetCount; ++rtIndex )
                {
                    if ( desc._arrRTVFormat[rtIndex] == RHIFormat::Unknown )
                        return false;
                }
                return true;
            }
            // 고정 포맷도 출력 선언도 없다 — 컬러가 없는 패스만 맞다(RGBA8 로 짐작하지 않는다).
            return desc._renderTargetCount == 0;
        }

        static bool hasRenderTargetFormatSource( const RenderPassTypeInfo& info, const RenderGraphPassDesc* pPassDesc )
        {
            const bool bDeclared = pPassDesc != nullptr && pPassDesc->_listOutput.empty() == false;
            return info.getColorFormats() != nullptr || info.getColorTargetCount() == 0 || bDeclared;
        }

        bool shouldCreatePassPSO( const hashed_string& passType, const RHICapabilities& caps ) const
        {
            const RenderPassTypeInfo& info = RenderPassTypeInfo::find( passType );
            // 진단 패스는 요청한 실행에서만 만든다.
            if ( info.isDiagnostic() && RenderPassTypeInfo::isDiagnosticRequested( passType ) == false )
                return false;
            // HDR 화면 출력 패스는 모니터가 HDR 을 받을 때만 만든다(능력 표가 정한 길 — HDR 이 없는 기계는 PSO 도 패스도 없다). 실행 중 HDR 을 켜도 셋업의 이 PSO 를 쓴다.
            if ( info.isDisplayOutputPass() && caps.hasHDRDisplayOutput() == false )
                return false;
            // 출력 패스는 엔진 PSO 가 없다 — 대상 포맷마다 collectOutputPSOJobs 가 만든다.
            return info.isOutputPass() == false;
        }
    };

    FramePSOManager::FramePSOManager( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene, const RenderFrameSettings& frameSettings )
        : _impl{ make_unique<Impl>( pDevice, pipeline, gpuScene, frameSettings ) }
    {
    }

    FramePSOManager::~FramePSOManager() = default;

    void FramePSOManager::shareCache( FramePSOManager& owner )
    {
        _impl->_pCache = owner._impl->_pCache;
    }

    bool FramePSOManager::hasOwnCache() const
    {
        return _impl->_pCache == &_impl->_cache;
    }

    RenderPSOCache& FramePSOManager::getCache()
    {
        return *_impl->_pCache;
    }

    const RenderPSOCache& FramePSOManager::getCache() const
    {
        return *_impl->_pCache;
    }

    void FramePSOManager::createPassPSOs()
    {
        if ( _impl->_pDevice == nullptr )
            return;
        // 그래픽스 · 컴퓨트 패스는 desc 를 먼저 모으고(아래 1), 앞단(컴파일 · 레이아웃)을 워커가 나눠 지은 뒤(2), PSO 를 이 스레드가 차례로 만든다(3).
        vector<Impl::PassPSOJob>    listJob;
        vector<Impl::ComputePSOJob> listComputeJob;
        // 엔진 PSO 는 패스 종류의 표(RenderPassTypeInfo)를 줄 차례로 훑어 만든다. 셰이더 경로는 파이프라인 XML 패스 설정이 먼저이고
        // 표의 EngineDefaultAssets 경로는 마지막 폴백일 뿐이다. 셰이더 쿠커가 같은 표를 훑는다.
        // 저장소에 이미 있는 패스는 만들지 않는다 — 미리보기 씬 렌더러는 주 렌더러의 저장소를 함께 쓰고(`shareCache`), 주 렌더러가 같은 파이프라인으로 먼저 만들었다.
        const EngineDefaultAssets& engineDefaultAssets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
        const RHICapabilities      caps                = _impl->_pDevice->getCapabilities();
        for ( const RenderPassTypeInfo& info : RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType )
        {
            const hashed_string passType{ info.getName() };
            const bool          bMissing = info.hasDefaultShader() && _impl->_pCache->findEnginePSO( passType ) == nullptr;
            if ( bMissing == false || _impl->shouldCreatePassPSO( passType, caps ) == false )
                continue;
            const bool bGraphics = info.isComputePass() == false;
            // 파이프라인이 선언한 그래픽스 종류는 아래 패스 단계가 패스마다 만든다(열쇠 = 패스 이름). 종류 하나에 PSO 하나면 같은 종류 둘째 패스의 서술이 버려진다.
            // 셰이더가 파이프라인의 퍼뮤테이션을 요구하는 패스(RequiresPassDesc)는 그래서 이 단계에서 늘 빠진다(서술이 없으면 실행도 없다).
            if ( bGraphics && _impl->_pipeline.hasPass( passType ) )
                continue;
            if ( info.needsPassDesc() && _impl->_pipeline.hasPass( passType ) == false )
                continue;
            // 프레임 패스(컬링 · 그리드 · 스키닝 등)는 파이프라인이 `_listFramePass` 에 선언할 때만 돈다 — 선언이 없으면 PSO 도 만들지 않는다.
            // 실행 쪽은 PSO 가 아니라 선언으로 가른다(`RenderPipelineAsset::hasFramePass`) — 미리보기 렌더러는 주 렌더러의 저장소를 함께 써 PSO 가 있어도 선언이 없을 수 있다.
            if ( info.isFramePass() && _impl->_pipeline.hasFramePass( passType ) == false )
                continue;
            // 표만으로 만드는 그래픽스 슬롯은 표의 판정 하나가 고른다(쿠커와 같은 함수) — 뷰 패스 종류는 선언한 파이프라인에만 PSO 가 있고(위의 패스 단계),
            // 컬러 포맷을 정할 근거(표의 고정 포맷 · 대신 그리는 패스의 출력 선언)가 없는 슬롯은 RGBA8 로 짐작해 만들지 않는다.
            // 대신 그리는 슬롯은 대신 그리는 패스의 서술로 짓는다. 그 밖의 슬롯은 서술이 없다.
            const RenderGraphPassDesc* pReplacedPass   = _impl->_pipeline.findReplacedPass( info );
            const bool                 bTargetDeclared = pReplacedPass != nullptr && pReplacedPass->_listOutput.empty() == false;
            if ( bGraphics && info.hasEngineGraphicsSlot( bTargetDeclared ) == false )
                continue;

            if ( bGraphics )
            {
                Impl::PassPSOJob job;
                job._passType         = passType;
                job._readableRoleMask = pReplacedPass != nullptr ? info.getReadableRoleMask( *pReplacedPass ) : info.getReadableRoleMask();
                if ( _impl->tryMakePassPSODesc( passType, pReplacedPass, nullopt, job._desc ) )
                    listJob.push_back( std::move( job ) );
                else
                    Impl::logPassPSOFailed( passType, info.findDefaultShader( engineDefaultAssets )->c_str() ); // 기본 셰이더가 있는 줄만 여기 온다(bMissing)
                continue;
            }
            // 컬링 · 정렬은 간접 인자 버퍼 능력(_bGPUCulling)을, 애니메이션 · 모프는 구조버퍼 UAV(_bCompute)만 요구한다.
            const bool bCapable = info.needsGPUCulling() ? caps._bGPUCulling != SW_FALSE : caps._bCompute != SW_FALSE;
            if ( bCapable == false )
                continue; // 능력이 없는 백엔드는 이 디스패치를 쓰지 않는다(능력 질의로 가린 것이지 실패가 아니다)
            // 셰이더 경로 · 진입점 · define 은 쿠커와 같은 함수가 정한다(셰이더 assert 변형이 define 으로 온다). 컴퓨트 종류는 CS 하나다.
            RenderPassTypeInfo::ShaderStages stages = RenderPassTypeInfo::enumerateShaderStages( passType, nullptr, _impl->_pipeline.getDesc()._listAttachment, engineDefaultAssets );
            if ( stages._listStage.empty() )
                continue;
            Impl::ComputePSOJob& computeJob = listComputeJob.emplace_back();
            computeJob._shaderPath          = std::move( stages._listStage.front()._shaderPath );
            computeJob._entryPoint          = std::move( stages._listStage.front()._entryPoint );
            computeJob._listDefine          = std::move( stages._listStage.front()._listDefine );
            computeJob._passType            = passType;
            computeJob._parameters          = info.getComputeParameterTable();
            // 웨이브 없는 장치는 같은 커널의 원자 연산 변형을 쓴다(쿠커가 두 변형을 모두 굽는다).
            RenderPassTypeInfo::appendWaveOperationDefine( passType, caps._bWaveOperations != SW_FALSE, computeJob._listDefine );
        }

        // 파이프라인 그래픽스 패스는 패스마다 제 서술로 PSO 를 만든다(열쇠 = 패스 이름). 서술이 앞 패스와 같은 같은 종류의 패스(방향광 · 점광 그림자)는
        // 그 패스의 PSO 를 함께 쓴다. 같은 PSO 와 그 위의 머티리얼 변형(열쇠가 패스 PSO 핸들이다)을 두 벌 만들지 않는다.
        const vector<RenderGraphPassDesc>& listGraphPass = _impl->_pipeline.getDesc()._listPass;
        _impl->_listPassPSOOwner.assign( listGraphPass.size(), hashed_string{} );
        vector<uint64> listPassDescHash( listGraphPass.size(), 0 );
        for ( size_t passIndex = 0; passIndex < listGraphPass.size(); ++passIndex )
        {
            const RenderGraphPassDesc& pass = listGraphPass[passIndex];
            const RenderPassTypeInfo&  info = RenderPassTypeInfo::find( pass._type );
            // 표에 기본 셰이더가 없는 종류(Fullscreen)는 패스가 고른 셰이더로 만든다 — 둘 다 없으면 검증이 로드 오류로 알렸다.
            const bool bHasShader = info.hasDefaultShader() || pass._shaderPath.empty() == false;
            const bool bSkipped   = bHasShader == false || info.isComputePass() || _impl->shouldCreatePassPSO( pass._type, caps ) == false ||
                                    Impl::hasRenderTargetFormatSource( info, &pass ) == false;
            if ( bSkipped )
                continue;
            Impl::PassPSOJob job;
            job._passType         = pass._type;
            job._readableRoleMask = info.getReadableRoleMask( pass ); // 서술이 덮은 기록 칸(`_historyRole`)도 읽는다
            job._pPassDesc        = &pass;
            if ( _impl->tryMakePassPSODesc( pass._type, &pass, nullopt, job._desc ) == false )
            {
                Impl::logPassPSOFailed( pass._type, RenderPassTypeInfo::selectShader( pass._type, &pass, engineDefaultAssets )._shaderPath.c_str() );
                continue;
            }
            const uint64  descHash = job._desc.computeHash();
            hashed_string owner    = pass._name;
            for ( size_t earlierIndex = 0; earlierIndex < passIndex; ++earlierIndex )
            {
                const bool bSameDesc = isSamePassPSO( listGraphPass[earlierIndex], pass ) && listPassDescHash[earlierIndex] == descHash;
                if ( bSameDesc && _impl->_listPassPSOOwner[earlierIndex].empty() == false )
                {
                    owner = _impl->_listPassPSOOwner[earlierIndex];
                    break;
                }
            }
            listPassDescHash[passIndex]         = descHash;
            _impl->_listPassPSOOwner[passIndex] = owner;
            RHIPipelineStateHandle existing{ 0 };
            if ( ( owner == pass._name ) == false || _impl->_pCache->tryGetPipelinePassPSO( owner, existing ) )
                continue; // 앞 패스의 PSO 를 함께 쓰거나 저장소에 이미 있다
            job._pipelinePassName = owner;
            listJob.push_back( std::move( job ) );
        }

        // 파이프라인 컴퓨트 패스는 셰이더가 패스마다 달라 표가 아니라 그래프를 돈다. 컴퓨트 능력이 없는 백엔드는 이 패스를 돌리지 못한다.
        // 이미 있는 패스는 만들지 않는다 — 다시 부르는 자리(백버퍼 형식 변경 · 셰이더 핫 리로드)에서 덮어쓰면 옛 PSO 가 파괴되지 않고 남는다.
        for ( const RenderGraphPassDesc& pass : _impl->_pipeline.getDesc()._listPass )
        {
            ComputePipeline existingCompute{};
            if ( _impl->_pCache->tryGetPipelineComputePSO( pass._name, existingCompute ) )
                continue;
            // 일반 풀스크린 패스의 컴퓨트 구현은 네이티브 bindless 에서만 만든다(에뮬 백엔드는 픽셀 구현이 돌고 그 PSO 는 위의 패스 단계가 만든다). 키는 패스 이름이다.
            const bool bComputeImplementation = pass.usesComputeImplementation( _impl->_pDevice->supportsNativeBindlessSampling() );
            if ( bComputeImplementation == false && RenderPassTypeInfo::find( pass._type ).isPipelineComputePass() == false )
                continue;
            RenderPassTypeInfo::ShaderStages stages = RenderPassTypeInfo::enumerateShaderStages( pass._type, &pass, _impl->_pipeline.getDesc()._listAttachment, engineDefaultAssets );
            if ( bComputeImplementation ? stages._computeImplementation.has_value() == false : stages._listStage.empty() )
                continue; // 셰이더가 없는 패스는 로드 검증이 거절했다
            RenderPassTypeInfo::ShaderStages::Stage& stage      = bComputeImplementation ? *stages._computeImplementation : stages._listStage.front();
            Impl::ComputePSOJob&                     computeJob = listComputeJob.emplace_back();
            computeJob._shaderPath                              = std::move( stage._shaderPath );
            computeJob._entryPoint                              = std::move( stage._entryPoint );
            computeJob._listDefine                              = std::move( stage._listDefine );
            computeJob._pipelinePassName                        = pass._name;
            computeJob._passType                                = pass._type; // 매개변수 표는 비어 있다 — 첨부는 RW 칸(`bindComputeRWTexture`)과 루트 상수의 번호로만 읽는다
        }

        // 출력 패스(Present · Canvas)의 포맷별 변종도 PSO 등록 단계에서 만든다. 기록 중에는 PSO 를 만들 수 없다(findOutputPSO 주석 참고).
        _impl->collectOutputPSOJobs( listJob );

        // 2) 앞단 — 스테이지 컴파일 · 정점 리플렉션 · 바인딩 레이아웃을 작업 풀이 나눈다. 렌더 스레드에서 하면 그 하나하나가 디스크 금지 범위라 셰이더 로드 스레드를 기다린다.
        //    본문은 제 잡의 서술을 읽고 제 칸만 쓴다(공유 쓰기는 셰이더 · 레이아웃 캐시 안의 잠금). 기능이 서술을 든 PSO(조명 타일 · 입자 · 쿠키 아틀라스 · 층 굽기)는
        //    그 기능이 `warmGraphicsShaders` 로 데운다.
        {
            SW_PROFILE_SCOPE( "RT.PSO.compileStages" );
            const IRHIDevice&         device  = *_impl->_pDevice;
            ShaderBindingLayoutCache& layouts = _impl->_pCache->getBindingLayoutCache();
            EngineThreadAccess::parallelFor( span<Impl::PassPSOJob>( listJob ), ParallelSchedule::byCost(), [&device, &layouts]( uint32, Impl::PassPSOJob& job )
            { job._prepared.prepare( device, job._desc, layouts ); } );
            EngineThreadAccess::parallelFor( span<Impl::ComputePSOJob>( listComputeJob ), ParallelSchedule::byCost(), [&device, &layouts]( uint32, Impl::ComputePSOJob& computeJob )
            {
                computeJob._bCompiled = device.compileComputeStage( computeJob._shaderPath, string_view( computeJob._entryPoint ), computeJob._listDefine, computeJob._stage );
                if ( computeJob._stage.isPresent() == false )
                    return;
                computeJob._layoutDesc._computeShaderPath = computeJob._shaderPath;
                computeJob._layoutDesc._computeEntryPoint = computeJob._entryPoint;
                computeJob._layoutDesc._listShaderDefine  = computeJob._listDefine;
                computeJob._pLayout                       = &layouts.getOrCreate( computeJob._layoutDesc, device.getBackendType(), device.getCapabilities() );
            } );
        }

        // 3) PSO 생성 — 이 스레드가 모은 차례로. 핸들 칸 번호가 만드는 차례를 따르고(결정적 실행의 결과가 같아야 한다), GL 은 컨텍스트가 이 스레드에 묶인다.
        //    직렬로 남는 몫은 드라이버 호출뿐이다(병렬 생성 이득 9 % 로 기각, `MaterialPSOBuilder.h`).
        for ( const Impl::ComputePSOJob& computeJob : listComputeJob )
        {
            RHIPipelineState pso;
            // 다른 패스의 PSO 로 대신하지 않는다 — 이 패스는 그리지 않고 여기서 이유를 한 번 남긴다. 셰이더 핫 리로드가 맡아 둔 이 패스의 옛 PSO 가 있으면 그것으로 계속 돈다.
            const bool bCreated = computeJob._bCompiled && pso.createCompute( *_impl->_pDevice, computeJob._stage, computeJob._shaderPath );
            if ( bCreated == false )
            {
                if ( _impl->restoreComputePSO( computeJob ) == false )
                    Impl::logPassPSOFailed( computeJob._passType, computeJob._shaderPath.c_str() );
                continue;
            }
            // 레이아웃을 적는다 — 셰이더 핫 리로드가 그 셰이더의 PSO 만 빼고(`RenderPSOCache::invalidatePSOsUsingShader`), 매개변수 표를 여기서 한 번 리플렉션에 푼다(기록은 이름을 찾지 않는다).
            const ShaderBindingLayout& layout = *computeJob._pLayout;
            ComputeShaderBindings      bindings;
            // 셰이더가 선언한 자원을 표가 모르면 그 PSO 를 쓰지 않는다 — 걸지 않은 칸을 읽는 디스패치를 만들지 않는다(이름은 resolve 가 남겼다).
            if ( ComputeShaderBindings::tryResolve( layout, computeJob._parameters, computeJob._shaderPath, bindings ) == false )
            {
                pso.release( _impl->_pDevice );
                // 되돌렸으면 그 사실을 알렸다(옛 PSO 는 제 매개변수 표와 맞는다). 되돌리지 못했을 때만 그리지 않는다고 남긴다.
                if ( _impl->restoreComputePSO( computeJob ) == false )
                {
                    SW_LOG_ERROR_ID( "FramePSOManager.ComputeParametersUnresolved", "Compute PSO for pass %# (shader '%#') does not match its parameter table - the pass draws nothing", computeJob._passType,
                                     computeJob._shaderPath.c_str() );
                }
                continue;
            }
            _impl->_pCache->linkLayout( pso._handle, layout, computeJob._layoutDesc );
            if ( computeJob._pipelinePassName.empty() == false )
                _impl->_pCache->setPipelineComputePSO( _impl->_pDevice, computeJob._pipelinePassName, std::move( pso ), bindings ); // 패스 이름이 키다
            else
                _impl->_pCache->setEnginePSO( _impl->_pDevice, computeJob._passType, std::move( pso ), bindings );
        }
        for ( const Impl::PassPSOJob& job : listJob )
        {
            RHIPipelineState                 pso     = job._prepared.create( *_impl->_pDevice ); // 실패는 아래가 패스와 함께 알린다
            const ShaderBindingLayout* const pLayout = job._prepared.findLayout( pso );
            if ( pLayout != nullptr )
            {
                _impl->_pCache->linkLayout( pso._handle, *pLayout, job._desc );
                (void)validatePassInputContract( job._passType, job._readableRoleMask, *pLayout ); // 오류는 남겼다 — 그래도 그린다(다른 패스로 대신하지 않는다)
            }
            const bool bHasLayout      = pLayout != nullptr && pLayout->isEmpty() == false;
            const bool bFullscreenPass = job._pPassDesc != nullptr && RenderPassTypeInfo::find( job._pPassDesc->_type ).usesNamedInputs();
            if ( bHasLayout && bFullscreenPass )
            {
                static const vector<ShaderVariableInfo> kListNoMember{};
                const ShaderBindingSlot* const          pPassCb = pLayout->find( hashed_string( shaderslot::cbname::kPass ) );
                (void)job._pPassDesc->validateNamedPassCBParams( pPassCb != nullptr ? pPassCb->_listCbMember : kListNoMember ); // 오류는 남겼다 — 그래도 그린다. 삼항의 값 복사로 PassCB 멤버 목록을 사본으로 만들지 않는다
            }
            if ( job._outputFormat != RHIFormat::Unknown )
            {
                // 주 출력에 그리는 PSO 다 — 없으면 화면에 아무것도 낼 수 없고, 다른 PSO · 복사로 대신하지 않으므로 여기서 멈춘다.
                // 셰이더 핫 리로드가 맡아 둔 같은 패스 · 포맷의 옛 PSO 가 있으면 멈추지 않고 그것으로 계속 낸다(고치던 셰이더 하나가 실행을 끝내지 않는다).
                if ( pso.isValid() == false )
                {
                    if ( _impl->reportPassPSOKept( _impl->_pCache->restoreOutputPSO( job._passType, job._outputFormat, job._prepared._pLayout ), job._passType, job._desc ) )
                        continue;
                    FatalFormat::reportFatalError( "Output pass %# could not create its PSO for target format %# - nothing can be presented", job._passType, static_cast<uint32>( job._outputFormat ) );
                }
                _impl->_pCache->setOutputPSO( _impl->_pDevice, job._passType, job._outputFormat, std::move( pso ) );
                continue;
            }
            // 다른 패스의 PSO 로 대신하지 않는다 — 이 패스는 그리지 않고(drawFullscreen 은 PSO 없이 그리지 않는다) 여기서 이유를 한 번 남긴다.
            // 셰이더 핫 리로드가 맡아 둔 이 패스의 옛 PSO 가 있으면 그것으로 계속 그린다.
            if ( pso.isValid() == false )
            {
                const RHIPipelineStateHandle previous =
                    job._pipelinePassName.empty() == false ? _impl->_pCache->restorePipelinePassPSO( job._pipelinePassName, job._prepared._pLayout ) : _impl->_pCache->restoreEnginePSO( job._passType, job._prepared._pLayout );
                if ( _impl->reportPassPSOKept( previous, job._passType, job._desc ) == false )
                    Impl::logPassPSOFailed( job._passType, job._desc._vertexShaderPath.c_str() );
                continue;
            }
            if ( job._pipelinePassName.empty() == false )
                _impl->_pCache->setPipelinePassPSO( _impl->_pDevice, job._pipelinePassName, std::move( pso ) ); // 패스 이름이 열쇠다
            else
                _impl->_pCache->setEnginePSO( _impl->_pDevice, job._passType, std::move( pso ) );
        }
    }

    void FramePSOManager::release()
    {
        // PSO 는 저장소가 순서대로 놓는다: 변형(소유한 것만) → 패스 → Present → 레이아웃 표.
        // 빌려 쓰는 저장소(미리보기 씬 렌더러)는 소유자인 주 렌더러가 놓는다 — 다른 미리보기 창과 주 시점이 아직 그 PSO 로 그린다.
        if ( hasOwnCache() )
            _impl->_pCache->releaseAll( _impl->_pDevice );
        _impl->_mapPreparedGlobalPSO.clear(); // 레이아웃 표가 비었다 — 앞단의 레이아웃 포인터를 남기지 않는다
    }

    void FramePSOManager::onShaderRecompiled( string_view shaderPath )
    {
        _impl->_mapPreparedGlobalPSO.clear(); // 옛 바이트코드다 — 다음 데우기 · 생성이 새로 짓는다(어느 셰이더인지 가리지 않는다, 핫 리로드는 드물다)
        // 빌려 쓰는 저장소(미리보기 씬 렌더러)는 소유자인 주 렌더러가 이미 뺐다 — 빌린 쪽은 자기 파이프라인에서 빠진 것만 채운다(`createPassPSOs`).
        if ( hasOwnCache() )
            (void)_impl->_pCache->invalidatePSOsUsingShader( shaderPath ); // 뺀 수는 쓰지 않는다 — 빈 자리는 createPassPSOs · 지연 생성이 채우고, 만들지 못하면 옛 PSO 를 되돌린다
    }

    ComputePipeline FramePSOManager::findPipelineComputePSO( const hashed_string& passName ) const
    {
        ComputePipeline pipeline{};
        (void)_impl->_pCache->tryGetPipelineComputePSO( passName, pipeline ); // 없으면 pipeline 은 빈 값 그대로다 — 삼항으로 한 번 더 복사하지 않는다
        return pipeline;
    }

    RHIPipelineStateHandle FramePSOManager::getEnginePSO( const hashed_string& passType ) const
    {
        // 프레임 패스는 이 파이프라인이 선언했을 때만 있다 — 함께 쓰는 저장소(미리보기 렌더러)에 주 렌더러가 만든 PSO 가 있어도 0 이다.
        // 그래서 "PSO 가 있으면 준비한다" 고 묻는 모든 곳(간접 인자를 컬링에 맡김 · GPU 라이트 그리드 · 볼륨 안개 · 프로브 · 입자 · 깊이 히스토리)이 선언을 따른다.
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( passType );
        if ( info.isFramePass() && _impl->_pipeline.hasFramePass( passType ) == false )
            return nullptr;
        // 이 파이프라인이 선언한 그래픽스 종류는 패스 PSO 다 — 함께 쓰는 저장소에 다른 렌더러가 표로 만든 같은 종류의 PSO 가 있어도 자기 패스의 것을 준다.
        // 여러 번 둘 수 있는 종류는 "그 종류의 패스" 가 없어 0 이다(뷰 패스 종류는 표의 엔진 슬롯도 없다) — 패스는 `getPassPSO` 로 고른다.
        const bool                 bUniqueViewType = info.isViewPass() && info.isRepeatableViewPass() == false;
        const RenderGraphPassDesc* pPass           = bUniqueViewType ? _impl->_pipeline.findUniquePass( passType ) : nullptr;
        if ( pPass != nullptr && info.isComputePass() == false )
            return getPassPSO( *pPass );
        return _impl->_pCache->findEnginePSO( passType );
    }

    RHIPipelineStateHandle FramePSOManager::getPassPSO( const RenderGraphPassDesc& pass ) const
    {
        const vector<RenderGraphPassDesc>& listPass = _impl->_pipeline.getDesc()._listPass;
        // 이 파이프라인의 패스 서술만 받는다 — 순번은 서술의 자리에서 나온다(이름으로 찾지 않는다).
        const bool bOutsideList = listPass.empty() || &pass < listPass.data() || &pass >= listPass.data() + listPass.size();
        if ( bOutsideList )
            return nullptr;
        const size_t passIndex = static_cast<size_t>( &pass - listPass.data() );
        if ( passIndex >= _impl->_listPassPSOOwner.size() )
            return nullptr;
        RHIPipelineStateHandle pso{ 0 };
        return _impl->_pCache->tryGetPipelinePassPSO( _impl->_listPassPSOOwner[passIndex], pso ) ? pso : RHIPipelineStateHandle{ 0 };
    }

    ComputePipeline FramePSOManager::getComputePSO( const hashed_string& passType ) const
    {
        // `getEnginePSO` 와 같은 규칙 — 이 파이프라인이 선언하지 않은 프레임 패스는 빈 값이다.
        if ( RenderPassTypeInfo::find( passType ).isFramePass() && _impl->_pipeline.hasFramePass( passType ) == false )
            return ComputePipeline{};
        return _impl->_pCache->findEngineComputePSO( passType );
    }

    RHIPipelineStateHandle FramePSOManager::findOutputPSO( const hashed_string& passType, RHIFormat targetFormat ) const
    {
        // 조회만 한다. 없다고 여기서 만들면 안 된다 — 이 함수는 패스 실행 중 = 태스크 워커에서
        // 불린다. PSO 생성은 장치의 자원 핸들 표(`SlotHandleTable`, 읽기에 락 없음)와 Vulkan 렌더 패스 캐시(락 없음)를 건드리므로, 같은
        // 레벨의 다른 패스가 드로우하며 그 표를 읽는 중이면 레이스다. requireRegistryMutableNow 는 bindless
        // 레지스트리만 감시해서 이 경우를 못 잡는다. 변종은 collectOutputPSOJobs 가 셋업에서 만든다.
        // 셋업에 없는 포맷(장치가 알리지 않은 Unknown 포함)의 대상은 설정 결함이다 — 다른 포맷의 PSO · 복사로 대신 그리지 않고 멈춘다(collectOutputPSOJobs 의 목록에 더한다).
        RHIPipelineStateHandle pso{ 0 };
        const bool             bFound = _impl->_pCache->tryGetOutputPSO( passType, targetFormat, pso ) && pso != nullptr;
        if ( bFound == false )
            FatalFormat::reportFatalError( "Output pass %# has no PSO for target format %# from setup - add the format to collectOutputPSOJobs", passType, static_cast<uint32>( targetFormat ) );
        return pso;
    }

    RHIPipelineStateHandle FramePSOManager::getOrCreateGlobalPSO( const RHIPipelineStateDesc& desc, const utf8* pPurpose )
    {
        if ( _impl->_pDevice == nullptr )
            return nullptr;
        const uint64           descHash = desc.computeHash();
        RHIPipelineStateHandle existing{ 0 };
        if ( _impl->_pCache->tryGetGlobalPSO( descHash, existing ) )
            return existing;
        // 데운 앞단이 있으면 드라이버 생성만 남았다(`warmGraphicsShaders`). 없으면 앞단부터 이 스레드가 한다.
        PreparedGraphicsPSO prepared;
        const auto          itPrepared = _impl->_mapPreparedGlobalPSO.find( descHash );
        if ( itPrepared != _impl->_mapPreparedGlobalPSO.end() )
        {
            prepared = std::move( itPrepared->second );
            _impl->_mapPreparedGlobalPSO.erase( itPrepared );
        }
        else
        {
            SW_PROFILE_SCOPE( "RT.PSO.compileStages" );
            prepared.prepare( *_impl->_pDevice, desc, _impl->_pCache->getBindingLayoutCache() );
        }
        RHIPipelineState                 pso     = prepared.create( *_impl->_pDevice );
        const ShaderBindingLayout* const pLayout = prepared.findLayout( pso );
        const RHIPipelineStateHandle     handle  = pso._handle;
        if ( pLayout == nullptr )
        {
            // 셰이더 핫 리로드가 맡아 둔 같은 서술의 옛 PSO 가 있으면 그것으로 계속 그린다 — 칸에 되돌려 두므로 다음 조회는 만들기를 되풀이하지 않는다.
            const RHIPipelineStateHandle previous = _impl->_pCache->restoreGlobalPSO( descHash, prepared._pLayout );
            if ( previous != nullptr )
            {
                SW_LOG_ERROR_ID( "FramePSOManager.GlobalPSOKeptPrevious", "%# PSO 를 셰이더 리로드 뒤에 '%#' 로 다시 만들지 못했다(위 셰이더 오류 참고) - 앞서 만든 PSO 로 계속 그린다", pPurpose, desc._pixelShaderPath );
                _impl->_pCache->notifyKeptPrevious( desc, pPurpose );
                return previous;
            }
            SW_LOG_ERROR_ID( "FramePSOManager.GlobalPSOCouldNot", "The %# PSO could not be created from '%#' (see the shader error above) - it is not drawn", pPurpose, desc._pixelShaderPath );
        }
        else
        {
            _impl->_pCache->linkLayout( handle, *pLayout, desc );
        }
        _impl->_pCache->setGlobalPSO( _impl->_pDevice, descHash, std::move( pso ) );
        return handle;
    }

    void FramePSOManager::warmGraphicsShaders( const vector<RHIPipelineStateDesc>& listDesc )
    {
        if ( _impl->_pDevice == nullptr )
            return;
        struct WarmSlot
        {
            const RHIPipelineStateDesc* _pDesc{ nullptr };
            uint64                      _descHash{ 0 };
            PreparedGraphicsPSO         _prepared{};
        };
        vector<WarmSlot>      listSlot;
        unordered_set<uint64> uniqueQueued;
        for ( const RHIPipelineStateDesc& desc : listDesc )
        {
            const uint64           descHash = desc.computeHash();
            RHIPipelineStateHandle existing{ 0 };
            const bool             bPending = ContainerUtil::contains( _impl->_mapPreparedGlobalPSO, descHash );
            const bool             bKnown   = bPending || _impl->_pCache->tryGetGlobalPSO( descHash, existing );
            if ( bKnown || uniqueQueued.insert( descHash ).second == false )
                continue; // 이미 PSO 나 앞단이 있거나 이번 목록에 먼저 나왔다
            WarmSlot& slot = listSlot.emplace_back();
            slot._pDesc    = &desc;
            slot._descHash = descHash;
        }
        if ( listSlot.empty() )
            return;
        // 앞단(컴파일 · 정점 리플렉션 · 레이아웃)만 작업 풀이 나눈다. PSO 는 기능이 `getOrCreateGlobalPSO` 로 제 차례에 만든다 — 만드는 차례가 바뀌지 않아 핸들 값이 그대로다.
        {
            SW_PROFILE_SCOPE( "RT.PSO.compileStages" );
            const IRHIDevice&         device  = *_impl->_pDevice;
            ShaderBindingLayoutCache& layouts = _impl->_pCache->getBindingLayoutCache();
            EngineThreadAccess::parallelFor( span<WarmSlot>( listSlot ), ParallelSchedule::byCost(), [&device, &layouts]( uint32, WarmSlot& slot )
            { slot._prepared.prepare( device, *slot._pDesc, layouts ); } );
        }
        for ( WarmSlot& slot : listSlot )
        {
            _impl->_mapPreparedGlobalPSO.insert_or_assign( slot._descHash, std::move( slot._prepared ) );
        }
    }

    RHIPipelineStateHandle FramePSOManager::findGlobalPSO( uint64 descHash ) const
    {
        RHIPipelineStateHandle pso{ 0 };
        return _impl->_pCache->tryGetGlobalPSO( descHash, pso ) ? pso : RHIPipelineStateHandle{ 0 };
    }

    void FramePSOManager::ensureMaterialPSOs( uint32 viewModeMask )
    {
        _impl->_variants.ensureMaterialPSOs( viewModeMask );
    }

    void FramePSOManager::warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask )
    {
        _impl->_variants.warmPinnedMaterialPSOs( pinnedMaterials, viewModeMask );
    }

    void FramePSOManager::pollMaterialPSOBuilds()
    {
        _impl->_variants.pollMaterialPSOBuilds();
    }

    void FramePSOManager::populateBatchPSOTable( uint32 viewModeMask )
    {
        _impl->_variants.populateBatchPSOTable( viewModeMask );
    }

    bool FramePSOManager::tryGetBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& pOutPSO,
                                             span<const uint32>& outListVariant ) const
    {
        return _impl->_variants.tryGetBatchPSORow( passPSO, bTransparentBatch, viewMode, pOutPSO, outListVariant );
    }
} // namespace sw
