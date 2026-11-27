#include "pch.h"

#include "Engine/Renderer/Frame/Resource/FramePSOManager.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Memory/IdentityToken.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskManager.h"

#include "Engine/Config/EngineConfig.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Foundation/DeterministicRun.h"
#include "Engine/Foundation/EngineParallel.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialCache.h"
#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Graphics/Material/MaterialPacking.h"
#include "Engine/Graphics/Material/MaterialPermutation.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshVertex.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/RHI/RHIStructuredBuffer.h"
#include "Engine/Graphics/Shader/Binding/EngineComputeShaders.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Graphics/Shader/Compile/ShaderCache.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Profiling/FrameProfiler.h"
#include "Engine/Reflection/EnumName.h"
#include "Engine/Renderer/Extension/RenderExtension.h"
#include "Engine/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Renderer/Frame/RenderPassNames.h"
#include "Engine/Renderer/Frame/Resource/MaterialFallbackBufferSet.h"
#include "Engine/Renderer/Frame/Resource/MaterialPSOVariantSet.h"
#include "Engine/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Renderer/Scene/GPUMaterialRegistry.h"
#include "Engine/Renderer/Scene/GPUMeshBatchPSO.h"
#include "Engine/Renderer/Scene/GPUScene.h"
#include "Engine/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{

    namespace
    {
        /** @brief 파이프라인에 없는 내부 슬롯(`pPassDesc` 없음)의 깊이 · 블렌드 · 컬을 표에서 정합니다. 파이프라인 패스는 XML 값이 그대로 들어간다(`applyPassRenderState`). */
        void applyInternalPassRenderState( RHIPipelineStateDesc& desc, const RenderPassKindInfo& info, RenderPassKind passType )
        {
            RenderState& state       = desc._renderState;
            state                    = RenderState{};
            state._bEnableDepthTest  = info.usesDepthTest() ? SW_TRUE : SW_FALSE;
            state._bEnableDepthWrite = ( info.usesDepthTest() && info.writesDepth() ) ? SW_TRUE : SW_FALSE;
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
            if ( getRenderPassKindInfo( passType ).shouldDrawSceneMeshes() == false )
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

        /** @brief 셋업의 셰이더 미리 데우기 잡입니다(`FramePSOManager::warmShaders`). 워커는 요청 배열을 읽기만 하고, 캐시는 자기 잠금으로 같은 요청을 한 번만 컴파일한다. */
        struct ShaderWarmJob
        {
            const ShaderCompileDesc* _pShader{ nullptr };
            ShaderCache*             _pShaders{ nullptr };

            void run( uint32 start, uint32 end )
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    // 결과는 버린다 — 실패는 뒤의 PSO 생성이 같은 요청으로 다시 받아 경로와 함께 알린다.
                    (void)_pShaders->getOrCompile( _pShader[index] );
                }
            }
        };

        /** @brief 입자 PSO 의 desc 입니다 — 투명 패스 PSO 의 렌더 상태(@p transparentDesc)를 물려받고 셰이더만 입자 셰이더로 바꾼다(`ensureParticlePSO` · 셋업의 셰이더 데우기). */
        RHIPipelineStateDesc makeParticlePSODesc( const RHIPipelineStateDesc& transparentDesc, const string& shaderPath )
        {
            RHIPipelineStateDesc desc = transparentDesc;
            desc._vertexShaderPath    = shaderPath;
            desc._pixelShaderPath     = shaderPath;
            desc._vertexEntryPoint    = string( resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
            desc._pixelEntryPoint     = string( resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
            desc._listShaderDefine.clear();
            desc._renderState._cullMode = CullMode::None;
            desc._renderState._fillMode = FillMode::Solid;
            desc._renderState.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
            desc._renderState._bEnableDepthWrite = SW_FALSE;
            return desc;
        }

        /** @brief 확장 프로그램 PSO 의 desc 입니다(진입점은 스테이지 기본값, define 없음 — 쿠커가 그 한 벌만 굽는다). */
        RHIPipelineStateDesc makeExtensionProgramDesc( const ExtensionProgramDesc& program, RHIFormat colorFormat, bool bDepthTest )
        {
            RHIPipelineStateDesc desc{};
            desc._vertexShaderPath   = program._shaderPath;
            desc._pixelShaderPath    = program._shaderPath;
            desc._vertexEntryPoint   = string( resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
            desc._pixelEntryPoint    = string( resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
            desc._numRenderTargets   = 1;
            desc._arrRTVFormat[0]    = colorFormat;
            desc._depthStencilFormat = bDepthTest ? constant::render::kDepthStencilFormat : RHIFormat::Unknown;
            RenderState& state       = desc._renderState;
            state._bEnableDepthTest  = bDepthTest ? SW_TRUE : SW_FALSE;
            state._bEnableDepthWrite = ( bDepthTest && program._bDepthWrite ) ? SW_TRUE : SW_FALSE;
            state._cullMode          = program._bCullBack ? CullMode::Back : CullMode::None;
            if ( program._bBlend )
                state.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
            return desc;
        }

        /** @brief 2D 빛 쿠키 아틀라스 칸에 옮겨 그리는 PSO 의 desc 입니다 — 전체 화면 블릿 셰이더를 @p atlasFormat 으로(`getOrCreateCookieAtlasPSO` · 셋업의 셰이더 데우기). */
        RHIPipelineStateDesc makeCookieAtlasPSODesc( const string& shaderPath, RHIFormat atlasFormat )
        {
            RHIPipelineStateDesc desc{};
            desc._vertexShaderPath               = shaderPath;
            desc._pixelShaderPath                = shaderPath;
            desc._vertexEntryPoint               = string( resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
            desc._pixelEntryPoint                = string( resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
            desc._numRenderTargets               = 1;
            desc._arrRTVFormat[0]                = atlasFormat;
            desc._depthStencilFormat             = RHIFormat::Unknown;
            desc._renderState._bEnableDepthWrite = SW_FALSE;
            return desc;
        }

        /** @brief UV 공간 층 굽기 PSO 의 desc 입니다 — 층 굽기 셰이더, 타깃 둘(알베도 · 표면 덮어쓰기)을 같은 포맷으로(`getOrCreateLayerBakePSO` · 셋업의 셰이더 데우기). */
        RHIPipelineStateDesc makeLayerBakePSODesc( const string& shaderPath, RHIFormat targetFormat )
        {
            RHIPipelineStateDesc desc{};
            desc._vertexShaderPath               = shaderPath;
            desc._pixelShaderPath                = shaderPath;
            desc._vertexEntryPoint               = string( resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
            desc._pixelEntryPoint                = string( resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
            desc._numRenderTargets               = 2;
            desc._arrRTVFormat[0]                = targetFormat;
            desc._arrRTVFormat[1]                = targetFormat;
            desc._depthStencilFormat             = RHIFormat::Unknown;
            desc._renderState._bEnableDepthWrite = SW_FALSE;
            return desc;
        }

        /**
         * @brief 패스 셰이더가 실제로 읽는 엔진 역할(`g_<역할>Index`, 리플렉션의 `Used`)이 그 패스 형식의 입력 계약 안인지 봅니다. 밖이면 오류이고 false 입니다.
         * @details 계약에 없는 역할은 그래프가 걸지 않아 무효 인덱스다 — 셰이더의 판정이 조용히 상수가 된다(SSR 이 계약 밖 GBufferAlbedo 를 읽던 545d9cf099).
         *          엔진 PassCB 는 모든 역할의 인덱스 칸을 가지므로 칸이 있는 것이 아니라 읽는 것을 본다. 쓰임을 모르는 리플렉션(SPIR-V · GLSL · 쿠킹 매니페스트)은 건너뛴다 —
         *          DX 백엔드의 개발 실행 · 시나리오가 잡는다(언리얼 RDG 가 패스 파라미터 밖 자원 접근을 검증 단계에서 잡는 자리).
         */
        bool validatePassInputContract( RenderPassKind passType, uint64 readableRoleMask, const ShaderBindingLayout& layout )
        {
            if ( readableRoleMask == RenderPassKindInfo::kAnyRoleMask )
                return true;
            bool bInside = true;
            for ( const ShaderBindingSlot& slot : layout.getSlots() )
            {
                for ( const ShaderVariableInfo& member : slot._listCbMember )
                {
                    RenderPassInputRole role = RenderPassInputRole::Invalid;
                    if ( member._usage != ShaderVariableUsage::Used || tryParseRoleIndexVariable( member._name, role ) == false || ( ( readableRoleMask >> static_cast<uint32>( role ) ) & 1u ) != 0 )
                        continue;
                    SW_LOG_ERROR_ID( "FramePSOManager.PassReadsRoleOutsideContract",
                                     "Pass %# reads engine role '%#' (%#) but its input contract does not have it - the graph binds no texture there and the shader reads an invalid index; add the role to the contract (RenderPassKindInfo) and the pipeline inputs",
                                     getEnumName( passType ), getRenderPassInputRoleName( role ), member._name.c_str() );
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

    void FramePSOManager::applyPassRenderState( RHIPipelineStateDesc& desc, RenderPassKind passType, const RenderGraphPassDesc* pPassDesc )
    {
        if ( pPassDesc != nullptr )
            desc._renderState = pPassDesc->_resolvedRenderState; // 조합은 읽을 때 검사했다(`RenderPipelineAsset::validate`)
        else
            applyInternalPassRenderState( desc, getRenderPassKindInfo( passType ), passType );
        finishPassRenderState( desc );
    }

    struct FramePSOManager::Impl
    {
        /** @brief 셋업이 만들 그래픽스 패스 PSO 하나입니다. `_outputFormat` 이 `Unknown` 이면 엔진 패스 PSO, 아니면 그 대상 포맷의 출력 패스 변형입니다. */
        struct PassPSOJob
        {
            RHIPipelineStateDesc _desc{};
            RenderPassKind       _passType{ RenderPassKind::Invalid };
            RHIFormat            _outputFormat{ RHIFormat::Unknown };
            hashed_string        _pipelinePassName;      ///< 파이프라인 패스면 그 이름입니다(PSO 의 열쇠). 비면 엔진 슬롯 `_passType` 이다
            uint64               _readableRoleMask{ 0 }; ///< 셰이더가 읽어도 되는 역할(`RenderPassKindInfo::getReadableRoleMask` — 패스면 그 서술의 기록 칸이 든다). 0 은 아무것도 읽지 못한다
        };
        /** @brief 셋업이 만들 컴퓨트 패스 PSO 하나입니다(셰이더 경로 · define 은 쿠커와 같은 `selectRenderPassShader`). */
        struct ComputePSOJob
        {
            string                      _shaderPath;
            string                      _entryPoint; ///< 비면 스테이지 기본값입니다
            vector<string>              _listDefine;
            hashed_string               _pipelinePassName; ///< 파이프라인 컴퓨트 패스면 그 이름입니다(비면 엔진 슬롯 `_passType`)
            RenderPassKind              _passType{ RenderPassKind::Invalid };
            ComputeShaderParameterTable _parameters{}; ///< 셰이더의 매개변수 표(PSO 를 만들 때 리플렉션에 푼다)
        };

        IRHIDevice* const&         _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조합니다(생성자 참고). nullptr 이면 아무것도 만들지 않는다
        const RenderPipelineAsset& _pipeline;
        const GPUScene&            _gpuScene;
        const RenderFrameSettings& _frameSettings; ///< 렌더러의 프레임 설정 사본(`FrameRenderState::_settings`) — 빌더 스레드 사용(`_bPSOAsync`)
        /// @brief 이 관리자가 소유하는 저장소입니다(엔진 패스 PSO, 출력 PSO, 머티리얼 변형과 그 바인딩 레이아웃). 빌려 쓰는 관리자는 이것을 비워 둔다.
        RenderPSOCache _cache;
        /// @brief 찾고 넣는 저장소입니다. 주 렌더러는 자기 `_cache`, 미리보기 씬 렌더러는 주 렌더러의 것입니다(`shareCache`).
        RenderPSOCache* _pCache;
        /// @brief 입자 PSO 서술을 지은 투명 패스 PSO 입니다(`ensureParticlePSO` — 바뀌면 서술 · 지문을 다시 짓는다). 입자가 없거나 투명 패스가 없으면 0 입니다.
        RHIPipelineStateHandle _particleSourcePSO{ 0 };
        /// @brief 입자 PSO 의 서술체 지문(`RHIPipelineStateDesc::computeHash` — 코드가 짓는 PSO 저장소의 키)입니다. 0 이면 그리지 않는다.
        uint64 _particlePSODescHash{ 0 };
        /// @brief 파이프라인 패스(`getGraphPass` 차례)마다 그 PSO 를 가진 패스의 이름입니다 — 자기 이름이거나, 서술 · 머티리얼 필터가 같은 앞 패스의 이름이다. 비면 PSO 가 없다(`createPassPSOs` 가 정한다).
        vector<hashed_string> _listPassPSOOwner;
        /// @brief 머티리얼 PSO 변형(배치 조건 · 변형 생성 · 비동기 빌더 · 배치 PSO 표)입니다. 위 저장소 · 패스 PSO 주인을 참조로 읽는다.
        MaterialPSOVariantSet _variants;
        /// @brief 머티리얼이 없는 배치가 거는 폴백 머티리얼 버퍼입니다(레이아웃마다 원소 하나).
        MaterialFallbackBufferSet _materialFallback;
        /// @brief 디퍼드 조명 타일 종류마다의 PSO 서술체 지문입니다(`createPassPSOs` 가 정한다 — 0 이면 그 종류의 PSO 가 없다).
        uint64 _arrDeferredTileDescHash[kDeferredTileClassCount]{};

        Impl( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene, const RenderFrameSettings& frameSettings )
            : _pDevice{ pDevice }
            , _pipeline{ pipeline }
            , _gpuScene{ gpuScene }
            , _frameSettings{ frameSettings }
            , _cache{}
            , _pCache{ &_cache }
            , _listPassPSOOwner{}
            , _variants{ pDevice, _pCache, pipeline, gpuScene, frameSettings, _listPassPSOOwner }
            , _materialFallback{}
        {
        }

        /** @brief 이 관리자가 저장소를 소유하면 true 입니다(빌려 쓰면 false). */
        bool hasOwnCache() const { return _pCache == &_cache; }

        void createPassPSOs()
        {
            if ( _pDevice == nullptr )
                return;
            // 그래픽스 · 컴퓨트 패스는 desc 를 먼저 모으고(아래 1), 셰이더를 워커가 나눠 데운 뒤(2), PSO 를 이 스레드가 차례로 만든다(3).
            vector<PassPSOJob>    listJob;
            vector<ComputePSOJob> listComputeJob;
            // 엔진 PSO 는 패스 종류의 표(RenderPassKindInfo)를 enum 순서로 훑어 만든다. 셰이더 경로는 파이프라인 XML 패스 설정이 먼저이고
            // 표의 EngineDefaultAssets 경로는 마지막 폴백일 뿐이다. 셰이더 쿠커가 같은 표를 훑는다.
            // 저장소에 이미 있는 패스는 만들지 않는다 — 미리보기 씬 렌더러는 주 렌더러의 저장소를 함께 쓰고(`shareCache`), 주 렌더러가 같은 파이프라인으로 먼저 만들었다.
            const EngineDefaultAssets& engineDefaultAssets = engine::getSubsystem<EngineDefaultAssets>();
            const RHICapabilities      caps                = _pDevice->getCapabilities();
            for ( uint32 typeIndex = 0; typeIndex < kRenderPassKindCount; ++typeIndex )
            {
                const RenderPassKind      passType = static_cast<RenderPassKind>( typeIndex );
                const RenderPassKindInfo& info     = getRenderPassKindInfo( passType );
                const bool                bMissing = info.getDefaultShader() != nullptr && _pCache->findEnginePSO( passType ) == 0;
                if ( bMissing == false || shouldCreatePassPSO( passType, caps ) == false )
                    continue;
                const bool bGraphics = info.isComputePass() == false;
                // 파이프라인이 선언한 그래픽스 종류는 아래 패스 단계가 패스마다 만든다(열쇠 = 패스 이름). 종류 하나에 PSO 하나면 같은 종류 둘째 패스의 서술이 버려진다.
                // 셰이더가 파이프라인의 퍼뮤테이션을 요구하는 패스(kRequiresPassDesc)는 그래서 이 단계에서 늘 빠진다(서술이 없으면 실행도 없다).
                if ( bGraphics && _pipeline.hasPass( passType ) )
                    continue;
                if ( info.requiresPassDesc() && _pipeline.hasPass( passType ) == false )
                    continue;
                // 프레임 패스(컬링 · 그리드 · 스키닝 등)는 파이프라인이 `_listFramePass` 에 선언할 때만 돈다 — 선언이 없으면 PSO 도 만들지 않는다.
                // 실행 쪽은 PSO 가 아니라 선언으로 가른다(`RenderPipelineAsset::hasFramePass`) — 미리보기 렌더러는 주 렌더러의 저장소를 함께 써 PSO 가 있어도 선언이 없을 수 있다.
                if ( isFramePassType( passType ) && _pipeline.hasFramePass( passType ) == false )
                    continue;
                // 컬러 포맷을 정할 근거(표의 고정 포맷 · 대신 그리는 패스의 출력 선언)가 없는 그래픽스 슬롯은 이 파이프라인에서 실행되지 않는다. RGBA8 로 짐작해 만들지 않는다.
                const RenderGraphPassDesc* pTargetDesc = info.getTargetSourceType() != RenderPassKind::Invalid ? _pipeline.findUniquePass( info.getTargetSourceType() ) : nullptr;
                if ( bGraphics && hasRenderTargetFormatSource( info, pTargetDesc ) == false )
                    continue;

                if ( bGraphics )
                {
                    PassPSOJob job;
                    job._passType         = passType;
                    job._readableRoleMask = info.getReadableRoleMask();
                    if ( makePassPSODesc( passType, nullptr, nullptr, job._desc ) )
                        listJob.push_back( std::move( job ) );
                    else
                        SW_LOG_ERROR_ID( "FramePSOManager.EnginePSOPassCould", "Engine PSO for pass %# could not be created (shader '%#') - the pass draws nothing", passType,
                                         ( engineDefaultAssets.*info.getDefaultShader() ).c_str() );
                    continue;
                }
                // 컬링 · 정렬은 간접 인자 버퍼 능력(_bGPUCulling)을, 애니메이션 · 모프는 구조버퍼 UAV(_bCompute)만 요구한다.
                // DX11 은 한 버퍼에 STRUCTURED 와 DRAWINDIRECT_ARGS 를 같이 못 걸어 _bGPUCulling 이 0 이지만 _bCompute 는 1 이다.
                const bool bCapable = info.requiresGPUCulling() ? caps._bGPUCulling != SW_FALSE : caps._bCompute != SW_FALSE;
                if ( bCapable == false )
                    continue; // 능력이 없는 백엔드는 이 디스패치를 쓰지 않는다(능력 질의로 가린 것이지 실패가 아니다)
                // 셰이더 경로 · 진입점 · define 은 쿠커와 같은 함수가 정한다(셰이더 assert 변형이 define 으로 온다). 컴퓨트 종류는 CS 하나다.
                RenderPassShaderStages stages = enumeratePassShaderStages( passType, nullptr, nullptr, _pipeline.getDesc()._listAttachment, engineDefaultAssets );
                if ( stages._listStage.empty() )
                    continue;
                ComputePSOJob& computeJob = listComputeJob.emplace_back();
                computeJob._shaderPath    = std::move( stages._listStage.front()._shaderPath );
                computeJob._entryPoint    = std::move( stages._listStage.front()._entryPoint );
                computeJob._listDefine    = std::move( stages._listStage.front()._listDefine );
                computeJob._passType      = passType;
                computeJob._parameters    = ComputeShaderParameterTable{ info.getComputeParameters(), info.getComputeParameterCount() };
            }

            // 파이프라인 그래픽스 패스는 패스마다 제 서술로 PSO 를 만든다(열쇠 = 패스 이름). 서술이 앞 패스와 같은 같은 종류의 패스(방향광 · 점광 그림자)는
            // 그 패스의 PSO 를 함께 쓴다. 같은 PSO 와 그 위의 머티리얼 변형(열쇠가 패스 PSO 핸들이다)을 두 벌 만들지 않는다.
            const vector<RenderGraphPassDesc>& listGraphPass = _pipeline.getGraphPass();
            _listPassPSOOwner.assign( listGraphPass.size(), hashed_string{} );
            vector<uint64> listPassDescHash( listGraphPass.size(), 0 );
            for ( size_t passIndex = 0; passIndex < listGraphPass.size(); ++passIndex )
            {
                const RenderGraphPassDesc& pass = listGraphPass[passIndex];
                const RenderPassKindInfo&  info = getRenderPassKindInfo( pass._type );
                // 표에 기본 셰이더가 없는 종류(Fullscreen)는 패스가 고른 셰이더로 만든다 — 둘 다 없으면 검증이 로드 오류로 알렸다.
                const bool bHasShader = info.getDefaultShader() != nullptr || pass._shaderPath.empty() == false;
                const bool bSkipped   = bHasShader == false || info.isComputePass() || shouldCreatePassPSO( pass._type, caps ) == false ||
                                      hasRenderTargetFormatSource( info, &pass ) == false;
                if ( bSkipped )
                    continue;
                PassPSOJob job;
                job._passType         = pass._type;
                job._readableRoleMask = info.getReadableRoleMask( pass ); // 서술이 덮은 기록 칸(`_historyRole`)도 읽는다
                if ( makePassPSODesc( pass._type, &pass, nullptr, job._desc ) == false )
                {
                    SW_LOG_ERROR_ID( "FramePSOManager.EnginePSOPassCould", "Engine PSO for pass %# could not be created (shader '%#') - the pass draws nothing", pass._type,
                                     selectRenderPassShader( pass._type, &pass, &pass, engineDefaultAssets )._shaderPath.c_str() );
                    continue;
                }
                const uint64  descHash = job._desc.computeHash();
                hashed_string owner    = pass._resolvedName;
                for ( size_t earlierIndex = 0; earlierIndex < passIndex; ++earlierIndex )
                {
                    if ( isSamePassPSO( listGraphPass[earlierIndex], pass ) && listPassDescHash[earlierIndex] == descHash && _listPassPSOOwner[earlierIndex].empty() == false )
                    {
                        owner = _listPassPSOOwner[earlierIndex];
                        break;
                    }
                }
                listPassDescHash[passIndex]  = descHash;
                _listPassPSOOwner[passIndex] = owner;
                RHIPipelineStateHandle existing{ 0 };
                if ( ( owner == pass._resolvedName ) == false || _pCache->findPipelinePassPSO( owner, existing ) )
                    continue; // 앞 패스의 PSO 를 함께 쓰거나 저장소에 이미 있다
                job._pipelinePassName = owner;
                listJob.push_back( std::move( job ) );
            }

            // 파이프라인 컴퓨트 패스는 셰이더가 패스마다 달라 표가 아니라 그래프를 돈다. 컴퓨트 능력이 없는 백엔드는 이 패스를 돌리지 못한다.
            // 이미 있는 패스는 만들지 않는다 — 다시 부르는 자리(백버퍼 형식 변경 · 셰이더 핫 리로드)에서 덮어쓰면 옛 PSO 가 파괴되지 않고 남는다.
            for ( const RenderGraphPassDesc& pass : _pipeline.getGraphPass() )
            {
                ComputePipeline existingCompute{};
                if ( _pCache->findPipelineComputePSO( hashed_string( pass._name.c_str() ), existingCompute ) )
                    continue;
                // 일반 풀스크린 패스의 컴퓨트 구현은 네이티브 bindless 에서만 만든다(에뮬 백엔드는 픽셀 구현이 돌고 그 PSO 는 위의 패스 단계가 만든다). 키는 패스 이름이다.
                const bool bComputeImplementation = passRunsComputeImplementation( pass, _pDevice->supportsNativeBindlessSampling() );
                if ( bComputeImplementation == false && getRenderPassKindInfo( pass._type ).isPipelineComputePass() == false )
                    continue;
                RenderPassShaderStages stages = enumeratePassShaderStages( pass._type, &pass, &pass, _pipeline.getDesc()._listAttachment, engineDefaultAssets );
                if ( bComputeImplementation ? stages._computeImplementation.has_value() == false : stages._listStage.empty() )
                    continue; // 셰이더가 없는 패스는 로드 검증이 거절했다
                RenderPassShaderStage& stage      = bComputeImplementation ? *stages._computeImplementation : stages._listStage.front();
                ComputePSOJob&         computeJob = listComputeJob.emplace_back();
                computeJob._shaderPath            = std::move( stage._shaderPath );
                computeJob._entryPoint            = std::move( stage._entryPoint );
                computeJob._listDefine            = std::move( stage._listDefine );
                computeJob._pipelinePassName      = hashed_string( pass._name.c_str() );
                computeJob._passType              = pass._type;
                computeJob._parameters            = ComputePassShader::kParameters;
            }

            // 출력 패스(Present · Canvas)의 포맷별 변종도 PSO 등록 단계에서 만든다. 기록 중에는 PSO 를 만들 수 없다(findOutputPSO 주석 참고).
            collectOutputPSOJobs( listJob );

            // 디퍼드 조명 타일 종류 변형 — 조명 패스 서술 그대로에 종류 define 과 타일 정점 진입점(deferred_lighting.hlsl VSTile). 분류 컴퓨트와 같은 조건(네이티브 bindless · 간접 인자)에서만 만든다.
            // 키는 서술체 지문이다(코드가 짓는 다른 PSO 와 같은 저장소 — 파이프라인마다 조명 서술이 달라도 섞이지 않는다). 종류마다의 지문은 조회(`findDeferredTilePSO`)가 쓴다.
            struct DeferredTilePSOJob
            {
                uint64               _descHash{ 0 };
                RHIPipelineStateDesc _desc{};
            };
            vector<DeferredTilePSOJob> listTileJob;
            const RenderGraphPassDesc* pLightingDesc = _pipeline.findUniquePass<RenderPassKind::Lighting>();
            const bool                 bTileCapable  = pLightingDesc != nullptr && _pDevice->supportsNativeBindlessSampling() && caps._bGPUCulling != SW_FALSE;
            for ( uint32 tileClass = 0; tileClass < kDeferredTileClassCount; ++tileClass )
            {
                _arrDeferredTileDescHash[tileClass] = 0;
                DeferredTilePSOJob tileJob;
                if ( bTileCapable == false || makePassPSODesc( RenderPassKind::Lighting, pLightingDesc, nullptr, tileJob._desc ) == false )
                    continue;
                tileJob._desc._listShaderDefine     = selectDeferredTileLightingShader( *pLightingDesc, tileClass, engineDefaultAssets )._listDefine;
                tileJob._desc._vertexEntryPoint     = kDeferredTileVertexEntryPoint;
                tileJob._descHash                   = tileJob._desc.computeHash();
                _arrDeferredTileDescHash[tileClass] = tileJob._descHash;
                RHIPipelineStateHandle existing{ 0 };
                if ( _pCache->findGlobalPSO( tileJob._descHash, existing ) == false )
                    listTileJob.push_back( std::move( tileJob ) );
            }

            // 2) 셰이더 데우기 — 패스 PSO 셋과, 처음 그리는 프레임에 만드는 PSO(입자 · 쿠키 아틀라스)의 셰이더를 한 번에 나눈다.
            //    입자 PSO 는 투명 패스의 desc 를 물려받으므로 이번에 만들 투명 패스 desc 가 있을 때만 넣는다(이미 있으면 처음 셋업이 데웠다).
            vector<ShaderCompileDesc> listShader;
            for ( const DeferredTilePSOJob& tileJob : listTileJob )
            {
                RHIShaderRequest::appendGraphicsStages( _pDevice->getShaderTargetFormat(), tileJob._desc, listShader );
            }
            for ( const PassPSOJob& job : listJob )
            {
                RHIShaderRequest::appendGraphicsStages( _pDevice->getShaderTargetFormat(), job._desc, listShader );
                if ( job._passType == RenderPassKind::Transparent && job._outputFormat == RHIFormat::Unknown )
                    RHIShaderRequest::appendGraphicsStages( _pDevice->getShaderTargetFormat(), makeParticlePSODesc( job._desc, engineDefaultAssets._shaderParticle.get() ), listShader );
            }
            if ( listJob.empty() == false )
            {
                // 아틀라스 포맷은 셰이더 바이트코드에 들지 않는다(RT 수만 든다, `RHIShaderRequest::resolveGraphics`). 그래서 아틀라스와 같은 RGBA8 로 데운다.
                RHIShaderRequest::appendGraphicsStages( _pDevice->getShaderTargetFormat(), makeCookieAtlasPSODesc( engineDefaultAssets._shaderFullscreenBlit.get(), RHIFormat::R8G8B8A8_UNORM ), listShader );
                RHIShaderRequest::appendGraphicsStages( _pDevice->getShaderTargetFormat(), makeLayerBakePSODesc( engineDefaultAssets._shaderLayerBake.get(), constant::render::kOffscreenColorFormat ), listShader );
            }
            const ShaderTargetFormat targetFormat = _pDevice->getShaderTargetFormat();
            for ( const ComputePSOJob& computeJob : listComputeJob )
            {
                listShader.push_back( RHIShaderRequest::resolveCompute( computeJob._shaderPath, string_view( computeJob._entryPoint ), computeJob._listDefine, targetFormat ) );
            }
            warmShaders( listShader );

            // 3) PSO 생성 — 이 스레드가 차례로(드라이버 생성은 직렬이고 GL 은 컨텍스트가 이 스레드에 묶인다).
            for ( const ComputePSOJob& computeJob : listComputeJob )
            {
                RHIPipelineState pso;
                // 다른 패스의 PSO 로 대신하지 않는다 — 이 패스는 그리지 않고 여기서 이유를 한 번 남긴다.
                if ( pso.createCompute( *_pDevice, computeJob._shaderPath, string_view( computeJob._entryPoint ), computeJob._listDefine ) == false )
                {
                    SW_LOG_ERROR_ID( "FramePSOManager.EnginePSOPassCould", "Engine PSO for pass %# could not be created (shader '%#') - the pass draws nothing", computeJob._passType, computeJob._shaderPath.c_str() );
                    continue;
                }
                // 레이아웃을 적는다 — 셰이더 핫 리로드가 그 셰이더의 PSO 만 놓고(`RenderPSOCache::releasePSOsUsingShader`), 매개변수 표를 여기서 한 번 리플렉션에 푼다(기록은 이름을 찾지 않는다).
                RHIPipelineStateDesc computeDesc{};
                computeDesc._computeShaderPath = computeJob._shaderPath;
                computeDesc._computeEntryPoint = computeJob._entryPoint;
                computeDesc._listShaderDefine  = computeJob._listDefine;
                registerLayout( pso._handle, computeDesc );
                const ShaderBindingLayout* const pLayout = findLayout( pso._handle );
                ComputeShaderBindings            bindings;
                // 셰이더가 선언한 자원을 표가 모르면 그 PSO 를 쓰지 않는다 — 걸지 않은 칸을 읽는 디스패치를 만들지 않는다(이름은 resolve 가 남겼다).
                if ( pLayout == nullptr || ComputeShaderBindings::resolve( *pLayout, computeJob._parameters, computeJob._shaderPath, bindings ) == false )
                {
                    SW_LOG_ERROR_ID( "FramePSOManager.ComputeParametersUnresolved", "Compute PSO for pass %# (shader '%#') does not match its parameter table - the pass draws nothing", computeJob._passType,
                                     computeJob._shaderPath.c_str() );
                    pso.release( _pDevice );
                    continue;
                }
                if ( computeJob._pipelinePassName.empty() == false )
                    _pCache->setPipelineComputePSO( _pDevice, computeJob._pipelinePassName, std::move( pso ), bindings ); // 패스 이름이 키다
                else
                    _pCache->setEnginePSO( _pDevice, computeJob._passType, std::move( pso ), bindings );
            }
            for ( const PassPSOJob& job : listJob )
            {
                RHIPipelineState pso = RenderPSOCache::createPipelineStateTimed( *_pDevice, job._desc );
                registerLayout( pso._handle, job._desc );
                const ShaderBindingLayout* const pLayout = pso.isValid() ? findLayout( pso._handle ) : nullptr;
                if ( pLayout != nullptr )
                    (void)validatePassInputContract( job._passType, job._readableRoleMask, *pLayout ); // 오류는 남겼다 — 그래도 그린다(다른 패스로 대신하지 않는다)
                if ( job._outputFormat != RHIFormat::Unknown )
                {
                    // 주 출력에 그리는 PSO 다 — 없으면 화면에 아무것도 낼 수 없고, 다른 PSO · 복사로 대신하지 않으므로 여기서 멈춘다.
                    if ( pso.isValid() == false )
                        reportFatalError( "Output pass %# could not create its PSO for target format %# - nothing can be presented", job._passType, static_cast<uint32>( job._outputFormat ) );
                    _pCache->setOutputPSO( _pDevice, job._passType, job._outputFormat, std::move( pso ) );
                    continue;
                }
                // 다른 패스의 PSO 로 대신하지 않는다 — 이 패스는 그리지 않고(drawFullscreen 은 PSO 없이 그리지 않는다) 여기서 이유를 한 번 남긴다.
                if ( pso.isValid() == false )
                {
                    SW_LOG_ERROR_ID( "FramePSOManager.EnginePSOPassCould", "Engine PSO for pass %# could not be created (shader '%#') - the pass draws nothing", job._passType, job._desc._vertexShaderPath.c_str() );
                    continue;
                }
                if ( job._pipelinePassName.empty() == false )
                    _pCache->setPipelinePassPSO( _pDevice, job._pipelinePassName, std::move( pso ) ); // 패스 이름이 열쇠다
                else
                    _pCache->setEnginePSO( _pDevice, job._passType, std::move( pso ) );
            }
            for ( const DeferredTilePSOJob& tileJob : listTileJob )
            {
                // 못 만들면 그 이유를 남기고 조명은 풀스크린 한 장(모든 엽 — 같은 그림)으로 그린다(`FrameRecorder::executeTiledLighting` 이 종류 하나라도 없으면 타일을 쓰지 않는다).
                RHIPipelineState pso = RenderPSOCache::createPipelineStateTimed( *_pDevice, tileJob._desc );
                if ( pso.isValid() == false )
                    SW_LOG_ERROR_ID( "FramePSOManager.DeferredTilePSOCould", "Deferred lighting tile PSO could not be created (shader '%#') - lighting draws one fullscreen triangle with every lobe",
                                     tileJob._desc._vertexShaderPath.c_str() );
                else
                    registerLayout( pso._handle, tileJob._desc );
                _pCache->setGlobalPSO( _pDevice, tileJob._descHash, std::move( pso ) ); // 실패(0)도 적는다 — 셋업이 다시 부를 때 되풀이하지 않는다
            }
            // 폴백 원소는 PSO 를 모두 등록한 뒤에 만든다. 필요한 stride 를 레이아웃에서 읽어야 하고, 기록 중에는 만들 수 없다.
            _materialFallback.ensure( _pDevice, *_pCache );
        }

        RHIPipelineStateHandle findDeferredTilePSO( uint32 tileClass ) const
        {
            RHIPipelineStateHandle pso{ 0 };
            const uint64           descHash = tileClass < kDeferredTileClassCount ? _arrDeferredTileDescHash[tileClass] : 0;
            return descHash != 0 && _pCache->findGlobalPSO( descHash, pso ) ? pso : RHIPipelineStateHandle{ 0 };
        }

        void release()
        {
            // PSO 는 저장소가 순서대로 놓는다: 변형(소유한 것만) → 패스 → Present → 레이아웃 표.
            // 빌려 쓰는 저장소(미리보기 씬 렌더러)는 소유자인 주 렌더러가 놓는다 — 다른 미리보기 창과 주 시점이 아직 그 PSO 로 그린다.
            if ( hasOwnCache() )
                _pCache->releaseAll( _pDevice );
            _materialFallback.release( _pDevice );
            _particleSourcePSO   = 0;
            _particlePSODescHash = 0;
        }

        void onShaderRecompiled( string_view shaderPath )
        {
            // 빌려 쓰는 저장소(미리보기 씬 렌더러)는 소유자인 주 렌더러가 이미 놓았다 — 빌린 쪽은 자기 파이프라인에서 빠진 것만 채운다(`createPassPSOs`).
            if ( hasOwnCache() )
                (void)_pCache->releasePSOsUsingShader( _pDevice, shaderPath ); // 놓은 수는 쓰지 않는다 — 빈 자리는 createPassPSOs · 지연 생성이 채운다
        }

        ComputePipeline findPipelineComputePSO( const hashed_string& passName ) const
        {
            ComputePipeline pipeline{};
            return _pCache->findPipelineComputePSO( passName, pipeline ) ? pipeline : ComputePipeline{};
        }

        RHIPipelineStateHandle getEnginePSO( RenderPassKind passType ) const
        {
            // 프레임 패스는 이 파이프라인이 선언했을 때만 있다 — 함께 쓰는 저장소(미리보기 렌더러)에 주 렌더러가 만든 PSO 가 있어도 0 이다.
            // 그래서 "PSO 가 있으면 준비한다" 고 묻는 모든 곳(간접 인자를 컬링에 맡김 · GPU 라이트 그리드 · 볼륨 안개 · 프로브 · 입자 · 깊이 히스토리)이 선언을 따른다.
            if ( isFramePassType( passType ) && _pipeline.hasFramePass( passType ) == false )
                return 0;
            // 이 파이프라인이 선언한 그래픽스 종류는 패스 PSO 다 — 함께 쓰는 저장소에 다른 렌더러가 표로 만든 같은 종류의 PSO 가 있어도 자기 패스의 것을 준다.
            // 여러 번 둘 수 있는 종류는 "그 종류의 패스" 가 없다 — 표의 엔진 슬롯(그 종류를 선언하지 않은 파이프라인)만 답한다. 패스는 `getPassPSO` 로 고른다.
            if ( isRepeatablePassType( passType ) && _pipeline.hasPass( passType ) )
                return 0;
            const bool                 bUniqueViewType = isViewPassType( passType ) && isRepeatablePassType( passType ) == false;
            const RenderGraphPassDesc* pPass           = bUniqueViewType ? _pipeline.findUniquePass( passType ) : nullptr;
            if ( pPass != nullptr && getRenderPassKindInfo( passType ).isComputePass() == false )
                return getPassPSO( *pPass );
            return _pCache->findEnginePSO( passType );
        }

        RHIPipelineStateHandle getDirectionalShadowPSO( const RenderGraphPassDesc*& outPass ) const
        {
            // 그림자는 여러 번 둘 수 있는 종류다 — "첫 그림자 패스" 가 아니라 깊이 역할로 방향광 패스를 고른다. 없으면(2D) 표의 엔진 슬롯이다.
            outPass = _pipeline.findUniquePassByDepthRole( RenderPassKind::Shadow, static_cast<uint8>( RenderPassInputRole::ShadowMap ) );
            return outPass != nullptr ? getPassPSO( *outPass ) : getEnginePSO( RenderPassKind::Shadow );
        }

        RHIPipelineStateHandle getPassPSO( const RenderGraphPassDesc& pass ) const
        {
            const vector<RenderGraphPassDesc>& listPass = _pipeline.getGraphPass();
            // 이 파이프라인의 패스 서술만 받는다 — 순번은 서술의 자리에서 나온다(이름으로 찾지 않는다).
            if ( listPass.empty() || &pass < listPass.data() || &pass >= listPass.data() + listPass.size() )
                return 0;
            const size_t passIndex = static_cast<size_t>( &pass - listPass.data() );
            if ( passIndex >= _listPassPSOOwner.size() )
                return 0;
            RHIPipelineStateHandle pso{ 0 };
            return _pCache->findPipelinePassPSO( _listPassPSOOwner[passIndex], pso ) ? pso : RHIPipelineStateHandle{ 0 };
        }

        ComputePipeline getComputePSO( RenderPassKind passType ) const
        {
            // `getEnginePSO` 와 같은 규칙 — 이 파이프라인이 선언하지 않은 프레임 패스는 빈 값이다.
            if ( isFramePassType( passType ) && _pipeline.hasFramePass( passType ) == false )
                return ComputePipeline{};
            return _pCache->findEngineComputePSO( passType );
        }

        RHIPipelineStateHandle findOutputPSO( RenderPassKind passType, RHIFormat targetFormat ) const
        {
            // 조회만 한다. 없다고 여기서 만들면 안 된다 — 이 함수는 패스 실행 중 = 태스크 워커에서
            // 불린다. PSO 생성은 RHIHandleTable(락 없음)과 Vulkan 렌더 패스 캐시(락 없음)를 건드리므로, 같은
            // 레벨의 다른 패스가 드로우하며 그 표를 읽는 중이면 레이스다. requireRegistryMutableNow 는 bindless
            // 레지스트리만 감시해서 이 경우를 못 잡는다. 변종은 collectOutputPSOJobs 가 셋업에서 만든다.
            // 셋업에 없는 포맷(장치가 알리지 않은 Unknown 포함)의 대상은 설정 결함이다 — 다른 포맷의 PSO · 복사로 대신 그리지 않고 멈춘다(collectOutputPSOJobs 의 목록에 더한다).
            RHIPipelineStateHandle pso{ 0 };
            const bool             bFound = _pCache->findOutputPSO( passType, targetFormat, pso ) && pso != 0;
            if ( bFound == false )
                reportFatalError( "Output pass %# has no PSO for target format %# from setup - add the format to collectOutputPSOJobs", passType, static_cast<uint32>( targetFormat ) );
            return pso;
        }

        const ShaderBindingLayout* findLayout( RHIPipelineStateHandle pso ) const
        {
            return _pCache->findLayout( pso );
        }

        RHIFormat findDepthStencilFormat( RHIPipelineStateHandle pso ) const
        {
            return _pCache->findDepthStencilFormat( pso );
        }

        bool findDesc( RHIPipelineStateHandle pso, RHIPipelineStateDesc& outDesc ) const
        {
            return _pCache->findDesc( pso, outDesc );
        }

        void registerLayout( RHIPipelineStateHandle pso, const RHIPipelineStateDesc& desc )
        {
            if ( pso == 0 || _pDevice == nullptr )
                return;
            // gv_rhiBackend(전역) 대신 이 관리자가 실제로 물려 있는 디바이스의 백엔드를 넘긴다.
            // 한 프로세스에 여러 IRHIDevice 가 동시에 있으면 전역값이 어긋날 수 있다.
            _pCache->registerLayout( pso, desc, _pDevice->getShaderTargetFormat() );
        }

        void warmShaders( const vector<ShaderCompileDesc>& listShader ) const
        {
            // 셰이더 읽기 · 컴파일(DXC · FXC, 병렬 쿠킹이 이미 워커에서 돌린다)은 디바이스를 쓰지 않아 모든 백엔드에서 워커로 나눈다. PSO 생성은 나누지 않는다 —
            // 드라이버 생성이 직렬이라 병렬 이득이 9 % 로 기각됐고(`MaterialPSOBuilder.h`), GL 은 컨텍스트가 이 스레드에 묶여 워커가 만들 수 없다
            // (언리얼도 셰이더 컴파일은 ShaderCompileWorker 로 나누고 PSO 는 RHI 스레드가 만든다).
            if ( listShader.empty() || engine::areEngineSubsystemsBound() == false )
                return;
            SW_PROFILE_SCOPE( "RT.PSO.prewarmShaders" );
            ShaderWarmJob warmJob{};
            warmJob._pShader  = listShader.data();
            warmJob._pShaders = &engine::getSubsystem<ShaderCache>();
            engine::runParallelByCost( static_cast<uint32>( listShader.size() ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &ShaderWarmJob::run, &warmJob ) );
        }

        void collectOutputPSOJobs( vector<PassPSOJob>& inoutListJob )
        {
            // 주 출력에 그리는 패스(Present · Canvas · Present 를 대신하는 FSR 의 RCAS)의 대상은 백버퍼(디바이스가 실제 채택한 포맷), 오프스크린 렌더 타깃(에디터 씬 뷰 · 게임 뷰 등,
            // 계약값 kOffscreenColorFormat), 스크린샷 캡처 텍스처(계약값 kBackBufferFormat)다. 모두 셋업에서 만들어 둔다.
            // 출력 패스는 표의 kOutputPass 가 정한다.
            // 화면 회전 출력(kSurfaceRotation)은 스왑체인 이미지에만 그려 백버퍼 포맷 하나이고, 서피스를 돌릴 수 있는 장치에서만 만든다(데스크톱은 없다).
            // HDR 을 받는 모니터면 장면 출력 RT(`FrameDisplayEncode` — Present · RCAS 가 그린다)의 포맷도 더한다. 실행 중 HDR 을 켜도 셋업의 이 PSO 를 쓴다. 받지 않으면 Unknown(건너뛴다).
            const RHICapabilities caps        = _pDevice->getCapabilities();
            const bool            bDisplayHDR = caps.hasHDRDisplayOutput();
            // 첫 칸은 화면 UI 대상 포맷(SDR 이면 백버퍼 포맷)이다 — HDR 이면 백버퍼(R10G10B10A2 · R16F)에 그리는 출력 패스는 인코딩 하나뿐이라 그 포맷의 변형을 만들지 않는다.
            const RHIFormat arrTargetFormat[]   = { _pDevice->getUITargetFormat(), constant::render::kOffscreenColorFormat, constant::render::kBackBufferFormat,
                                                  bDisplayHDR ? RHIFormat::R16G16B16A16_FLOAT : RHIFormat::Unknown };
            const bool      bSurfacePreRotation = caps._bSurfacePreRotation != SW_FALSE;
            for ( uint32 typeIndex = 0; typeIndex < kRenderPassKindCount; ++typeIndex )
            {
                const RenderPassKind      passType = static_cast<RenderPassKind>( typeIndex );
                const RenderPassKindInfo& info     = getRenderPassKindInfo( passType );
                if ( info.isOutputPass() == false )
                    continue;
                const bool bSurfaceRotation = info.isSurfaceRotation();
                if ( bSurfaceRotation && bSurfacePreRotation == false )
                    continue;
                // 화면 회전 출력은 스왑체인 이미지(백버퍼 포맷) 하나에만 그린다.
                const RHIFormat arrRotationFormat[] = { _pDevice->getBackBufferFormat() };
                const uint32    formatCount         = bSurfaceRotation ? 1u : static_cast<uint32>( SW_COUNT_OF( arrTargetFormat ) );
                for ( uint32 formatIndex = 0; formatIndex < formatCount; ++formatIndex )
                {
                    const RHIFormat        format = bSurfaceRotation ? arrRotationFormat[formatIndex] : arrTargetFormat[formatIndex];
                    RHIPipelineStateHandle existing{ 0 };
                    if ( format == RHIFormat::Unknown || _pCache->findOutputPSO( passType, format, existing ) )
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
                    job._passType                  = passType;
                    job._outputFormat              = format;
                    job._readableRoleMask          = getRenderPassKindInfo( passType ).getReadableRoleMask();
                    const RHIFormat arrRTVFormat[] = { format };
                    // 주 출력에 그리는 PSO 다 — 없으면 화면에 아무것도 낼 수 없고, 다른 PSO · 복사로 대신하지 않으므로 여기서 멈춘다.
                    if ( makePassPSODesc( passType, _pipeline.findUniquePass( passType ), arrRTVFormat, job._desc ) == false )
                        reportFatalError( "Output pass %# could not create its PSO for target format %# - nothing can be presented", passType, static_cast<uint32>( format ) );
                    inoutListJob.push_back( std::move( job ) );
                }
            }
        }

        RHIPipelineStateHandle getOrCreateGlobalPSO( const RHIPipelineStateDesc& desc, const utf8* pPurpose )
        {
            if ( _pDevice == nullptr )
                return 0;
            const uint64           descHash = desc.computeHash();
            RHIPipelineStateHandle existing{ 0 };
            if ( _pCache->findGlobalPSO( descHash, existing ) )
                return existing;
            RHIPipelineState             pso    = RenderPSOCache::createPipelineStateTimed( *_pDevice, desc );
            const RHIPipelineStateHandle handle = pso._handle;
            if ( handle == 0 )
                SW_LOG_ERROR_ID( "FramePSOManager.GlobalPSOCouldNot", "The %# PSO could not be created from '%#' (see the shader error above) - it is not drawn", pPurpose, desc._pixelShaderPath );
            else
                registerLayout( handle, desc );
            _pCache->setGlobalPSO( _pDevice, descHash, std::move( pso ) );
            return handle;
        }

        RHIPipelineStateHandle getOrCreateCookieAtlasPSO( RHIFormat atlasFormat )
        {
            // 칸에 옮겨 그리는 PSO — 전체 화면 블릿 셰이더(쿠킹되는 Present 기본 셰이더)를 아틀라스 포맷으로. 셰이더는 셋업이 데웠다(`createPassPSOS`).
            return getOrCreateGlobalPSO( makeCookieAtlasPSODesc( engine::getSubsystem<EngineDefaultAssets>()._shaderFullscreenBlit.get(), atlasFormat ), "2D light cookie atlas" );
        }

        RHIPipelineStateHandle getOrCreateLayerBakePSO( RHIFormat targetFormat )
        {
            return getOrCreateGlobalPSO( makeLayerBakePSODesc( engine::getSubsystem<EngineDefaultAssets>()._shaderLayerBake.get(), targetFormat ), "UV layer bake" );
        }

        void warmExtensionPrograms( const vector<ExtensionProgramRequest>& listRequest ) const
        {
            if ( _pDevice == nullptr )
                return;
            vector<ShaderCompileDesc> listShader;
            for ( const ExtensionProgramRequest& request : listRequest )
            {
                RHIPipelineStateHandle existing{ 0 };
                const bool             bNoProgram = request._pProgram == nullptr || request._pProgram->_shaderPath.empty();
                if ( bNoProgram )
                    continue;
                const RHIPipelineStateDesc desc = makeExtensionProgramDesc( *request._pProgram, request._colorFormat, request._bDepthTest );
                if ( _pCache->findGlobalPSO( desc.computeHash(), existing ) )
                    continue;
                RHIShaderRequest::appendGraphicsStages( _pDevice->getShaderTargetFormat(), desc, listShader );
            }
            warmShaders( listShader );
        }

        RHIPipelineStateHandle getOrCreateExtensionProgramPSO( const ExtensionProgramDesc& program, RHIFormat colorFormat, bool bDepthTest )
        {
            // 모듈 확장 패스의 프로그램(ExtensionRenderPass M3)이다. 셰이더 · 고정 상태 · 타깃 포맷이 같으면 한 PSO 를 나눈다. 기록 중에는 만들 수 없으므로 셋업(`FrameExtensionHost::collectFrame`)만 부른다.
            // 실패(0)도 기록한다 — 매 프레임 같은 컴파일을 되풀이하지 않고, 부르는 쪽이 0 을 보고 오류를 남기고 그리지 않는다(다른 셰이더로 대신 그리지 않는다).
            // 셰이더는 부르는 쪽이 이번 프레임의 프로그램과 함께 데웠다(`warmExtensionPrograms`) — 여기는 드라이버 생성만 남는다.
            if ( program._shaderPath.empty() )
                return 0;
            return getOrCreateGlobalPSO( makeExtensionProgramDesc( program, colorFormat, bDepthTest ), "extension program" );
        }

        bool makePassPSODesc( RenderPassKind passType, const RenderGraphPassDesc* pPassDesc, const RHIFormat* pRTVFormatOverride, RHIPipelineStateDesc& outDesc ) const
        {
            // 파이프라인 패스는 XML 의 값(셰이더 · 진입점 · 렌더 상태 · 퍼뮤테이션 · 타깃)이 그대로 들어간다. 표는 XML 이 비운 셰이더의 기본값, 패스 define, XML 에 없는 내부 슬롯의 값이다.
            // 셰이더와 define 은 쿠커와 같은 함수(selectRenderPassShader)로 정한다. 어긋나면 Shipping 에서 매니페스트 미스가 난다.
            const RenderPassKindInfo& info = getRenderPassKindInfo( passType );
            // 내부 슬롯은 대신 그리는 파이프라인 패스의 출력 선언으로 포맷 · 화면 속도 쓰기를 정한다(`_targetSourceType`).
            const RenderGraphPassDesc* pTargetDesc =
                ( pPassDesc == nullptr && info.getTargetSourceType() != RenderPassKind::Invalid ) ? _pipeline.findUniquePass( info.getTargetSourceType() ) : pPassDesc;
            // 스테이지(경로 · 진입점 · define)는 쿠커와 같은 함수(`enumeratePassShaderStages`)로 정한다. 어긋나면 Shipping 에서 매니페스트 미스가 난다.
            const RenderPassShaderStages stages = enumeratePassShaderStages( passType, pPassDesc, pTargetDesc, _pipeline.getDesc()._listAttachment, engine::getSubsystem<EngineDefaultAssets>() );

            RHIPipelineStateDesc& desc = outDesc;
            desc                       = RHIPipelineStateDesc{};
            applyPassRenderState( desc, passType, pPassDesc );
            for ( const RenderPassShaderStage& stage : stages._listStage )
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
            if ( fillPassRenderTargetFormats( desc, pTargetDesc, pRTVFormatOverride != nullptr ? pRTVFormatOverride : info.getColorFormats(), info.getColorTargetCount() ) == false )
            {
                SW_LOG_ERROR_ID( "FramePSOManager.PassNoRenderTarget", "Pass %# has no render target format (no fixed format, and no color output declaration with a known format) - no PSO is created", passType );
                return false;
            }
            // 픽셀 스테이지는 스테이지 목록이 컬러 RT 수로 정했다 — 여기서 센 RT 수와 같은 답이어야 이 desc 를 물려받는 머티리얼 변형(createMaterialPSOVariant)도 쿠커가 구운 조합이다.
            SW_ASSERT( desc._pixelEntryPoint.empty() == ( desc._numRenderTargets == 0 && info.writesPixelDepth() == false ) );
            return true;
        }

        bool fillPassRenderTargetFormats( RHIPipelineStateDesc& desc, const RenderGraphPassDesc* pPassDesc, const RHIFormat* pRTVFormats,
                                          uint32 numRenderTargets ) const
        {
            desc._numRenderTargets = numRenderTargets;
            if ( desc._numRenderTargets > kMaxColorAttachments )
                desc._numRenderTargets = kMaxColorAttachments;
            if ( pRTVFormats != nullptr )
            {
                for ( uint32 rtIndex = 0; rtIndex < desc._numRenderTargets; ++rtIndex )
                {
                    desc._arrRTVFormat[rtIndex] = pRTVFormats[rtIndex];
                }
                return true;
            }
            if ( pPassDesc != nullptr && pPassDesc->_listOutput.empty() == false )
            {
                // 출력 선언에서 컬러 RT 를 센다. 쿠커가 픽셀 스테이지 유무를 판정하는 것과 같은 함수다. Swapchain 출력은 포맷을 모른다(Unknown) —
                // 그 포맷은 출력 패스의 대상 포맷(pRTVFormats)으로만 정하므로 여기까지 오면 근거가 없다.
                desc._numRenderTargets = pPassDesc->collectColorOutputFormats( _pipeline.getDesc()._listAttachment, desc._arrRTVFormat, kMaxColorAttachments, numRenderTargets );
                for ( uint32 rtIndex = 0; rtIndex < desc._numRenderTargets; ++rtIndex )
                {
                    if ( desc._arrRTVFormat[rtIndex] == RHIFormat::Unknown )
                        return false;
                }
                return true;
            }
            // 고정 포맷도 출력 선언도 없다 — 컬러가 없는 패스만 맞다(RGBA8 로 짐작하지 않는다).
            return desc._numRenderTargets == 0;
        }

        static bool hasRenderTargetFormatSource( const RenderPassKindInfo& info, const RenderGraphPassDesc* pTargetDesc )
        {
            const bool bDeclared = pTargetDesc != nullptr && pTargetDesc->_listOutput.empty() == false;
            return info.getColorFormats() != nullptr || info.getColorTargetCount() == 0 || bDeclared;
        }

        bool shouldCreatePassPSO( RenderPassKind passType, const RHICapabilities& caps ) const
        {
            const RenderPassKindInfo& info = getRenderPassKindInfo( passType );
            // 진단 패스는 요청한 실행에서만 만든다. 네이티브 bindless 가 필요한 패스는 에뮬 백엔드에서 쓰지 않는다(능력 질의로 가린 것이지 실패가 아니다).
            if ( info.isDiagnostic() && isDiagnosticPassRequested( passType ) == false )
                return false;
            if ( info.requiresNativeBindless() && _pDevice->supportsNativeBindlessSampling() == false )
                return false;
            // HDR 화면 출력 패스는 모니터가 HDR 을 받을 때만 만든다(능력 표가 정한 길 — HDR 이 없는 기계는 PSO 도 패스도 없다). 실행 중 HDR 을 켜도 셋업의 이 PSO 를 쓴다.
            if ( isDisplayOutputPassType( passType ) && caps.hasHDRDisplayOutput() == false )
                return false;
            // 출력 패스는 엔진 PSO 가 없다 — 대상 포맷마다 collectOutputPSOJobs 가 만든다.
            return info.isOutputPass() == false;
        }

        void pollMaterialPSOBuilds()
        {
            _variants.pollMaterialPSOBuilds();
            // 새 변형의 레이아웃은 폴백 stride 를 모으던 시점에는 없었다. 그 셰이더가 다른 크기의 MaterialData 를 선언하면 그 stride 의 폴백이 없고, 머티리얼 없는 배치가
            // 그 PSO 로 그려질 때 registerMaterialBuffer 가 t5 를 비운 채 드로우를 낸다. Vulkan 이 초기화되지 않은 디스크립터를 읽어 디바이스를 잃는 그 경로다.
            // 저장소는 렌더러가 함께 쓰므로 새 레이아웃은 다른 렌더러의 호출이 먼저 합쳤을 수 있다 — 합친 수가 아니라 등록 번호로 안다. 기록 앞이라 버퍼를 만들 수 있다.
            if ( _pDevice != nullptr && _materialFallback.isStale( *_pCache ) )
                _materialFallback.ensure( _pDevice, *_pCache );
        }

        void ensureParticlePSO()
        {
            const RHIPipelineStateHandle transparentPSO  = getEnginePSO( RenderPassKind::Transparent );
            const bool                   bNoParticlePass = _pDevice == nullptr || transparentPSO == 0 || _gpuScene.getParticleBatches().empty();
            if ( bNoParticlePass )
            {
                _particleSourcePSO   = 0;
                _particlePSODescHash = 0;
                return;
            }
            // 키는 서술체 지문이다(투명 패스의 렌더 상태 + 입자 셰이더). 서술을 다시 짓는 것은 투명 패스 PSO 가 바뀌었거나 저장소가 그 PSO 를 놓았을 때(셰이더 핫 리로드)뿐이다 —
            // 프레임마다는 지문 조회 하나다. 투명 서술이 없던 투명 PSO 는 지문 0 으로 기억해 오류를 되풀이하지 않는다.
            RHIPipelineStateHandle existing{ 0 };
            if ( transparentPSO == _particleSourcePSO && ( _particlePSODescHash == 0 || _pCache->findGlobalPSO( _particlePSODescHash, existing ) ) )
                return;
            _particleSourcePSO   = transparentPSO;
            _particlePSODescHash = 0;
            RHIPipelineStateDesc transparentDesc{};
            if ( _pCache->findDesc( transparentPSO, transparentDesc ) == false )
            {
                SW_LOG_ERROR_ID( "FramePSOManager.TransparentPassPSONo", "Transparent pass PSO has no recorded desc - particles are not drawn" );
                return;
            }
            // 셰이더는 셋업이 투명 패스와 함께 데웠다(`createPassPSOS`) — 여기는 드라이버 생성만 남는다.
            const RHIPipelineStateDesc desc = makeParticlePSODesc( transparentDesc, engine::getSubsystem<EngineDefaultAssets>()._shaderParticle.get() );
            _particlePSODescHash            = desc.computeHash();
            (void)getOrCreateGlobalPSO( desc, "particle" ); // 못 만들면 이유를 남기고 0 을 적는다 — 입자를 그리지 않는다
        }

        RHIPipelineStateHandle findParticlePSO() const
        {
            RHIPipelineStateHandle pso{ 0 };
            return _particlePSODescHash != 0 && _pCache->findGlobalPSO( _particlePSODescHash, pso ) ? pso : RHIPipelineStateHandle{ 0 };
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
        return _impl->hasOwnCache();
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
        _impl->createPassPSOs();
    }

    RHIPipelineStateHandle FramePSOManager::findDeferredTilePSO( uint32 tileClass ) const
    {
        return _impl->findDeferredTilePSO( tileClass );
    }

    void FramePSOManager::release()
    {
        _impl->release();
    }

    void FramePSOManager::onShaderRecompiled( string_view shaderPath )
    {
        _impl->onShaderRecompiled( shaderPath );
    }

    ComputePipeline FramePSOManager::findPipelineComputePSO( const hashed_string& passName ) const
    {
        return _impl->findPipelineComputePSO( passName );
    }

    RHIPipelineStateHandle FramePSOManager::getEnginePSO( RenderPassKind passType ) const
    {
        return _impl->getEnginePSO( passType );
    }

    RHIPipelineStateHandle FramePSOManager::getDirectionalShadowPSO( const RenderGraphPassDesc*& outPass ) const
    {
        return _impl->getDirectionalShadowPSO( outPass );
    }

    RHIPipelineStateHandle FramePSOManager::getPassPSO( const RenderGraphPassDesc& pass ) const
    {
        return _impl->getPassPSO( pass );
    }

    ComputePipeline FramePSOManager::getComputePSO( RenderPassKind passType ) const
    {
        return _impl->getComputePSO( passType );
    }

    RHIPipelineStateHandle FramePSOManager::findOutputPSO( RenderPassKind passType, RHIFormat targetFormat ) const
    {
        return _impl->findOutputPSO( passType, targetFormat );
    }

    const ShaderBindingLayout* FramePSOManager::findLayout( RHIPipelineStateHandle pso ) const
    {
        return _impl->findLayout( pso );
    }

    RHIFormat FramePSOManager::findDepthStencilFormat( RHIPipelineStateHandle pso ) const
    {
        return _impl->findDepthStencilFormat( pso );
    }

    bool FramePSOManager::findDesc( RHIPipelineStateHandle pso, RHIPipelineStateDesc& outDesc ) const
    {
        return _impl->findDesc( pso, outDesc );
    }

    const RHIStructuredBuffer* FramePSOManager::findMaterialFallback( const ShaderBindingLayout* pLayout ) const
    {
        return _impl->_materialFallback.find( pLayout );
    }

    RHIPipelineStateHandle FramePSOManager::getOrCreateCookieAtlasPSO( RHIFormat atlasFormat )
    {
        return _impl->getOrCreateCookieAtlasPSO( atlasFormat );
    }

    RHIPipelineStateHandle FramePSOManager::getOrCreateLayerBakePSO( RHIFormat targetFormat )
    {
        return _impl->getOrCreateLayerBakePSO( targetFormat );
    }

    void FramePSOManager::warmExtensionPrograms( const vector<ExtensionProgramRequest>& listRequest ) const
    {
        _impl->warmExtensionPrograms( listRequest );
    }

    RHIPipelineStateHandle FramePSOManager::getOrCreateExtensionProgramPSO( const ExtensionProgramDesc& program, RHIFormat colorFormat, bool bDepthTest )
    {
        return _impl->getOrCreateExtensionProgramPSO( program, colorFormat, bDepthTest );
    }

    void FramePSOManager::ensureMaterialPSOs( uint32 viewModeMask )
    {
        _impl->_variants.ensureMaterialPSOs( viewModeMask );
    }

    void FramePSOManager::warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask )
    {
        _impl->_variants.warmPinnedMaterialPSOs( pinnedMaterials, viewModeMask );
    }

    bool FramePSOManager::usesAsyncMaterialPSOBuilder() const
    {
        return _impl->_variants.usesAsyncMaterialPSOBuilder();
    }

    void FramePSOManager::pollMaterialPSOBuilds()
    {
        _impl->pollMaterialPSOBuilds();
    }

    void FramePSOManager::ensureParticlePSO()
    {
        _impl->ensureParticlePSO();
    }

    RHIPipelineStateHandle FramePSOManager::findParticlePSO() const
    {
        return _impl->findParticlePSO();
    }

    void FramePSOManager::buildBatchPSOTable( uint32 viewModeMask )
    {
        _impl->_variants.buildBatchPSOTable( viewModeMask );
    }

    bool FramePSOManager::findBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& outPSO,
                                           span<const uint32>& outListVariant ) const
    {
        return _impl->_variants.findBatchPSORow( passPSO, bTransparentBatch, viewMode, outPSO, outListVariant );
    }

} // namespace sw
