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
        /**
         * @brief 뷰 모드를 PSO 디스크립터에 적용합니다. 바꾼 것이 있으면 true 입니다.
         * @details Lit 는 아무것도 하지 않는다. 그것이 패스가 이미 만들어 둔 상태다.
         */
        [[nodiscard]] bool applyViewModeToDesc( RHIPipelineStateDesc& desc, RenderViewMode viewMode )
        {
            bool                      bChanged{ false };
            const RenderViewModeInfo& info = RenderViewModeUtil::getInfo( viewMode );
            if ( info._bWireframe )
            {
                desc._renderState._fillMode = FillMode::Wireframe;
                // 와이어프레임은 뒷면도 보여야 형태를 읽을 수 있다. 컬링을 남기면 뒤쪽 선이 사라져
                // 상자가 열린 것처럼 보인다. 에디터의 와이어프레임은 관례적으로 양면이다.
                desc._renderState._cullMode = CullMode::None;
                bChanged                    = true;
            }
            if ( info._bOverlay )
            {
                // 겹침(ShadedWireframe)은 Lit 으로 그린 같은 삼각형 위에 선을 그린다. 선의 래스터 깊이는 면과 조금씩 달라 LessEqual 만으로는
                // z-fighting 한다 — 카메라 쪽으로 미는 바이어스를 걸고, 선이 면의 깊이를 바꾸지 않게 깊이 쓰기를 끈다.
                static constexpr int32   kOverlayDepthBias            = -4;
                static constexpr float32 kOverlaySlopeScaledDepthBias = -1.0f;
                desc._renderState._depthBias                          = kOverlayDepthBias;
                desc._renderState._slopeScaledDepthBias               = kOverlaySlopeScaledDepthBias;
                desc._renderState._bEnableDepthWrite                  = SW_FALSE;
                bChanged                                              = true;
            }
            if ( info._bAdditiveNoDepth )
            {
                // 겹쳐 그린 수를 세려면 가려진 것도 그려야 한다. 깊이를 쓰지 않고 단색을 더한다(유니티 Overdraw 와 같다).
                // 깊이 테스트는 남긴다. 패스가 깊이를 클리어(1)하고 아무도 쓰지 않으니 모든 면이 통과한다. 테스트를 끄면 백엔드가 깊이 첨부 없는
                // PSO 로 만들어(Vulkan 렌더 패스 호환) 깊이를 바인딩한 패스에서 검증 오류가 난다. 깊이 프리패스가 있는 파이프라인에서는 보이는 면만 센다.
                // 프리멀티플라이(색 One / InvSrcAlpha)에 셰이더가 알파 0을 내면 그것이 더하기다.
                desc._renderState.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
                desc._renderState._bEnableDepthWrite = SW_FALSE;
                desc._renderState._cullMode          = CullMode::None;
                bChanged                             = true;
            }

            // 셰이딩을 바꾸는 모드(Unlit, Normals, Depth, Overdraw)는 조명 항을 셰이더에서 컴파일 아웃한다. 런타임 분기가 아니라 퍼뮤테이션이다.
            // define 은 쿠커와 같은 원본(findViewModeDefine)에서 얻는다. 쿠커가 쿠킹하지 않은 define 은 Shipping 에서 PSO 를 만들 수 없다.
            const utf8* pViewModeDefine = RenderViewModeUtil::getInfo( viewMode )._pShaderDefine;
            if ( pViewModeDefine == nullptr )
                return bChanged;
            for ( const string& existing : desc._listShaderDefine )
            {
                if ( existing == pViewModeDefine )
                    return bChanged;
            }
            desc._listShaderDefine.push_back( pViewModeDefine );
            return true;
        }

        /**
         * @brief 컬 모드의 Back 과 Front 를 맞바꿉니다. 바꾼 것이 있으면 true 입니다(None 은 그대로라 false).
         * @details 거울 변환(월드 행렬식 < 0)은 삼각형 감김을 뒤집는다. 언리얼이 `bReverseCulling` 으로 프리미티브의 컬 모드를 뒤집는 것에 해당한다.
         *          셰이더의 `SV_IsFrontFace` 를 뒤집는 것으로는 안 된다. 컬링은 래스터라이저가 픽셀 셰이더보다 먼저 한다.
         */
        bool reverseCullMode( RHIPipelineStateDesc& desc )
        {
            if ( desc._renderState._cullMode == CullMode::Back )
            {
                desc._renderState._cullMode = CullMode::Front;
                return true;
            }
            if ( desc._renderState._cullMode == CullMode::Front )
            {
                desc._renderState._cullMode = CullMode::Back;
                return true;
            }
            return false;
        }

        /** @brief 파이프라인에 없는 내부 슬롯(`pPassDesc` 없음)의 깊이 · 블렌드 · 컬을 표에서 정합니다. 파이프라인 패스는 XML 값이 그대로 들어간다(`applyPassRenderState`). */
        void applyInternalPassRenderState( RHIPipelineStateDesc& desc, const RenderPassKindInfo& info, RenderPassKind passType )
        {
            RenderState& state       = desc._renderState;
            state                    = RenderState{};
            state._bEnableDepthTest  = info.hasFlag( RenderPassTraitFlag::kDepthTest ) ? SW_TRUE : SW_FALSE;
            state._bEnableDepthWrite = ( info.hasFlag( RenderPassTraitFlag::kDepthTest ) && info.hasFlag( RenderPassTraitFlag::kDepthWrite ) ) ? SW_TRUE : SW_FALSE;
            switch ( info._blend )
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
                state._cullMode = info.hasFlag( RenderPassTraitFlag::kCullFront ) ? CullMode::Front : CullMode::Back;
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

        /** @brief PSO 를 동기로 만듭니다(셰이더 컴파일 · 드라이버 생성을 렌더 스레드가 기다리는 시간을 `RT.PSO.create` 로 잰다). */
        [[nodiscard]] RHIPipelineState createPipelineStateTimed( IRHIDevice& device, const RHIPipelineStateDesc& desc )
        {
            SW_PROFILE_SCOPE( "RT.PSO.create" );
            RHIPipelineState pso;
            (void)pso.createGraphics( device, desc ); // 실패는 빈 값이다 — 부르는 쪽이 이유를 남긴다
            return pso;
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
        /** @brief 이번 프레임 배치가 쓰는 PSO 변형 하나의 조건(퍼뮤테이션, 컬 반전)입니다. 퍼뮤테이션이 없으면 kInvalidShaderPermutation 입니다. */
        struct MaterialPSORequest
        {
            uint32           _shaderPermutation{ kInvalidShaderPermutation };
            uint8            _bReverseCulling{ SW_FALSE };
            MeshVertexFormat _vertexFormat{ MeshVertexFormat::Packed }; ///< 배치 메시의 정점 형식(입력 레이아웃이 다른 변형)
        };
        /**
         * @brief 머티리얼이 없는 배치에 바인딩하는 원소 하나짜리 구조 버퍼입니다. 내용이 다른 원소마다 하나씩 있습니다.
         * @details DX12 에서 아무것도 바인딩하지 않은 t5 를 읽으면 GPU 폴트(디바이스 제거)가 난다. 어떤 드로우도 빈 슬롯으로 나가지 않도록 항상 유효한 버퍼를 바인딩한다
         *          (언리얼의 기본 머티리얼 · RDG 더미 버퍼 `CreateStructuredDesc( sizeof( FElement ), 1 )`). 원소 하나를 모든 셰이더에 공용으로 걸면 셰이더의 `MaterialData`
         *          stride 와 어긋나 DX11 디버그 레이어가 드로우마다 경고를 낸다. 원소는 0 이지만 텍스처 인덱스 필드만 `kInvalidDescriptorIndex` 다(`MaterialPacking::makeFallbackElement`).
         */
        struct MaterialFallback
        {
            vector<uint8>       _bytes;
            RHIStructuredBuffer _buffer;
        };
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
        /// @brief `ensureMaterialPSOs` 가 이번 프레임 배치에서 모으는 변형 조건입니다. 중복이 없고, 프레임마다 다시 채웁니다.
        vector<MaterialPSORequest> _listOpaquePSORequestScratch;
        vector<MaterialPSORequest> _listTransparentPSORequestScratch;
        /// @brief 배치 번호 → 변형 조건 번호입니다(위 두 목록의 순번).
        vector<uint32> _listOpaqueVariant;
        vector<uint32> _listTransparentVariant;
        /// @brief 조건을 모으는 동안의 중복 찾기 표입니다(조건을 접은 값 → 순번). 프레임마다 비운다(저장소는 남는다).
        unordered_map<uint64, uint32> _mapRequestIndexScratch;
        /// @brief 배치 PSO 표의 한 줄이 시작하는 자리입니다(줄의 길이는 그 줄의 변형 조건 수).
        struct BatchPSORowRange
        {
            RHIPipelineStateHandle _passPSO{ 0 };
            uint32                 _first{ 0 };
            RenderViewMode         _viewMode{ RenderViewMode::Lit };
            uint8                  _bAppliesViewMode  : 1; ///< 0 이면 보기 모드와 상관없는 패스다(어느 모드로 물어도 이 줄)
            uint8                  _bTransparentBatch : 1;
        };
        vector<BatchPSORowRange> _listBatchPSORow;
        vector<GPUMeshBatchPSO>  _listBatchPSO;
        /// @brief `warmPinnedMaterialPSOs` 가 줄에서 꺼낸 미리 만들기 값입니다(게임 스레드가 머티리얼에서 읽었다). 프레임마다 비운다(저장소만 재사용한다).
        vector<MaterialPSOWarmEntry> _listPSOWarmEntryScratch;
        /// @brief `-gv_psoVariantDelayFrames` 가 늦춘 변형 생성 요청입니다(개발 장치 — 배포는 늘 비어 있다). `pollMaterialPSOBuilds` 가 때가 된 것을 빌더 줄에 넣는다.
        struct DelayedPSORequest
        {
            MaterialPSOKey       _key{};
            RHIPipelineStateDesc _desc{};
            uint64               _releaseFrame{ 0 };
            bool                 _bUrgent{ false };
        };
        vector<DelayedPSORequest> _listDelayedPSORequest;
        vector<MaterialFallback>  _listMaterialFallback;
        /// @brief 바인딩 레이아웃 정체성(`ShaderBindingLayout::getIdentity`) → `_listMaterialFallback` 순번입니다. 주소가 아니라 정체성이라 핫 리로드가 같은 자리에 다시 지은 레이아웃은 옛 폴백을 집지 않는다.
        unordered_map<IdentityToken, uint32> _mapLayoutMaterialFallback;
        uint64                               _fallbackLayoutSerial{ 0 }; ///< 폴백을 맞춘 저장소의 레이아웃 번호(`RenderPSOCache::getLayoutSerial`)
        /// @brief 입자 PSO 서술을 지은 투명 패스 PSO 입니다(`ensureParticlePSO` — 바뀌면 서술 · 지문을 다시 짓는다). 입자가 없거나 투명 패스가 없으면 0 입니다.
        RHIPipelineStateHandle _particleSourcePSO{ 0 };
        /// @brief 입자 PSO 의 서술체 지문(`RHIPipelineStateDesc::computeHash` — 코드가 짓는 PSO 저장소의 키)입니다. 0 이면 그리지 않는다.
        uint64 _particlePSODescHash{ 0 };
        /// @brief 파이프라인 패스(`getGraphPass` 차례)마다 그 PSO 를 가진 패스의 이름입니다 — 자기 이름이거나, 서술 · 머티리얼 필터가 같은 앞 패스의 이름이다. 비면 PSO 가 없다(`createPassPSOs` 가 정한다).
        vector<hashed_string> _listPassPSOOwner;
        /// @brief 디퍼드 조명 타일 종류마다의 PSO 서술체 지문입니다(`createPassPSOs` 가 정한다 — 0 이면 그 종류의 PSO 가 없다).
        uint64 _arrDeferredTileDescHash[kDeferredTileClassCount]{};

        Impl( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene, const RenderFrameSettings& frameSettings )
            : _pDevice{ pDevice }
            , _pipeline{ pipeline }
            , _gpuScene{ gpuScene }
            , _frameSettings{ frameSettings }
            , _cache{}
            , _pCache{ &_cache }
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
                const bool                bMissing = info._pDefaultShader != nullptr && _pCache->findEnginePSO( passType ) == 0;
                if ( bMissing == false || shouldCreatePassPSO( passType, caps ) == false )
                    continue;
                const bool bGraphics = info.isComputePass() == false;
                // 파이프라인이 선언한 그래픽스 종류는 아래 패스 단계가 패스마다 만든다(열쇠 = 패스 이름). 종류 하나에 PSO 하나면 같은 종류 둘째 패스의 서술이 버려진다.
                // 셰이더가 파이프라인의 퍼뮤테이션을 요구하는 패스(kRequiresPassDesc)는 그래서 이 단계에서 늘 빠진다(서술이 없으면 실행도 없다).
                if ( bGraphics && _pipeline.hasPass( passType ) )
                    continue;
                if ( info.hasFlag( RenderPassTraitFlag::kRequiresPassDesc ) && _pipeline.hasPass( passType ) == false )
                    continue;
                // 프레임 패스(컬링 · 그리드 · 스키닝 등)는 파이프라인이 `_listFramePass` 에 선언할 때만 돈다 — 선언이 없으면 PSO 도 만들지 않는다.
                // 실행 쪽은 PSO 가 아니라 선언으로 가른다(`RenderPipelineAsset::hasFramePass`) — 미리보기 렌더러는 주 렌더러의 저장소를 함께 써 PSO 가 있어도 선언이 없을 수 있다.
                if ( isFramePassType( passType ) && _pipeline.hasFramePass( passType ) == false )
                    continue;
                // 컬러 포맷을 정할 근거(표의 고정 포맷 · 대신 그리는 패스의 출력 선언)가 없는 그래픽스 슬롯은 이 파이프라인에서 실행되지 않는다. RGBA8 로 짐작해 만들지 않는다.
                const RenderGraphPassDesc* pTargetDesc = info._targetSourceType != RenderPassKind::Invalid ? _pipeline.findUniquePass( info._targetSourceType ) : nullptr;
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
                                         ( engineDefaultAssets.*info._pDefaultShader ).c_str() );
                    continue;
                }
                // 컬링 · 정렬은 간접 인자 버퍼 능력(_bGPUCulling)을, 애니메이션 · 모프는 구조버퍼 UAV(_bCompute)만 요구한다.
                // DX11 은 한 버퍼에 STRUCTURED 와 DRAWINDIRECT_ARGS 를 같이 못 걸어 _bGPUCulling 이 0 이지만 _bCompute 는 1 이다.
                const bool bCapable = info.hasFlag( RenderPassTraitFlag::kRequiresGPUCulling ) ? caps._bGPUCulling != SW_FALSE : caps._bCompute != SW_FALSE;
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
                computeJob._parameters    = ComputeShaderParameterTable{ info._pComputeParameters, info._computeParameterCount };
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
                const bool bHasShader = info._pDefaultShader != nullptr || pass._shaderPath.empty() == false;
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
                appendShaderWarm( tileJob._desc, listShader );
            }
            for ( const PassPSOJob& job : listJob )
            {
                appendShaderWarm( job._desc, listShader );
                if ( job._passType == RenderPassKind::Transparent && job._outputFormat == RHIFormat::Unknown )
                    appendShaderWarm( makeParticlePSODesc( job._desc, engineDefaultAssets._shaderParticle.get() ), listShader );
            }
            if ( listJob.empty() == false )
            {
                // 아틀라스 포맷은 셰이더 바이트코드에 들지 않는다(RT 수만 든다, `RHIShaderRequest::resolveGraphics`). 그래서 아틀라스와 같은 RGBA8 로 데운다.
                appendShaderWarm( makeCookieAtlasPSODesc( engineDefaultAssets._shaderFullscreenBlit.get(), RHIFormat::R8G8B8A8_UNORM ), listShader );
                appendShaderWarm( makeLayerBakePSODesc( engineDefaultAssets._shaderLayerBake.get(), constant::render::kOffscreenColorFormat ), listShader );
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
                RHIPipelineState pso = createPipelineStateTimed( *_pDevice, job._desc );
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
                RHIPipelineState pso = createPipelineStateTimed( *_pDevice, tileJob._desc );
                if ( pso.isValid() == false )
                    SW_LOG_ERROR_ID( "FramePSOManager.DeferredTilePSOCould", "Deferred lighting tile PSO could not be created (shader '%#') - lighting draws one fullscreen triangle with every lobe",
                                     tileJob._desc._vertexShaderPath.c_str() );
                else
                    registerLayout( pso._handle, tileJob._desc );
                _pCache->setGlobalPSO( _pDevice, tileJob._descHash, std::move( pso ) ); // 실패(0)도 적는다 — 셋업이 다시 부를 때 되풀이하지 않는다
            }
            // 폴백 원소는 PSO 를 모두 등록한 뒤에 만든다. 필요한 stride 를 레이아웃에서 읽어야 하고, 기록 중에는 만들 수 없다.
            ensureMaterialFallbackBuffers();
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
            for ( MaterialFallback& fallback : _listMaterialFallback )
            {
                fallback._buffer.release( _pDevice );
            }
            _listMaterialFallback.clear();
            _mapLayoutMaterialFallback.clear();
            _fallbackLayoutSerial = 0;
            _particleSourcePSO    = 0;
            _particlePSODescHash  = 0;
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

        const RHIStructuredBuffer* findMaterialFallback( const ShaderBindingLayout* pLayout ) const
        {
            if ( pLayout == nullptr )
                return nullptr;
            const auto it = _mapLayoutMaterialFallback.find( pLayout->getIdentity() );
            return ( it != _mapLayoutMaterialFallback.end() ) ? &_listMaterialFallback[it->second]._buffer : nullptr;
        }

        void registerLayout( RHIPipelineStateHandle pso, const RHIPipelineStateDesc& desc )
        {
            if ( pso == 0 || _pDevice == nullptr )
                return;
            // gv_rhiBackend(전역) 대신 이 관리자가 실제로 물려 있는 디바이스의 백엔드를 넘긴다.
            // 한 프로세스에 여러 IRHIDevice 가 동시에 있으면 전역값이 어긋날 수 있다.
            _pCache->registerLayout( pso, desc, _pDevice->getShaderTargetFormat() );
        }

        void ensureMaterialFallbackBuffers()
        {
            if ( _pDevice == nullptr || _pDevice->getResourceFactory() == nullptr )
                return;

            // 등록된 PSO 레이아웃마다 머티리얼 폴백 원소를 만든다. stride 와 텍스처 인덱스 필드 위치는 셰이더 타입마다 다를 수 있고, 레이아웃은
            // 이 디바이스의 백엔드로 빌드된 것이다(SPIR-V 도 지금은 `-fvk-use-dx-layout` 으로 DX 규칙을 따른다). 내용이 같은 원소는 버퍼 하나를 나눠 쓴다.
            _fallbackLayoutSerial = _pCache->getLayoutSerial();
            vector<RenderPSOCache::RegisteredLayout> listLayout;
            _pCache->collectLayouts( listLayout );
            for ( const RenderPSOCache::RegisteredLayout& registered : listLayout )
            {
                const RHIPipelineStateHandle     pso     = registered._pso;
                const ShaderBindingLayout* const pLayout = registered._pLayout;
                if ( pLayout == nullptr || _mapLayoutMaterialFallback.find( pLayout->getIdentity() ) != _mapLayoutMaterialFallback.end() )
                    continue;
                const ShaderBindingSlot* pSlot = pLayout->find( passConstantNames()._swMaterials );
                if ( pSlot == nullptr )
                    continue; // 이 셰이더는 머티리얼 버퍼를 선언하지 않는다(풀스크린 등). 걸 것이 없다.
                if ( pSlot->_elementStride == 0 )
                {
                    // 선언은 있는데 원소 레이아웃이 없다 = 리플렉션 공백. 그대로 두면 머티리얼 없는 배치가 슬롯을 비운 채
                    // 그리게 되고(Vulkan 은 partially-bound 슬롯을 읽으면 정의되지 않는다) 원인을 찾기 어렵다.
                    SW_LOG_ERROR_ID( "FramePSOManager.MaterialBufferElementStride", "The material buffer element stride of PSO %# is 0 - reflection did not provide the g_SwMaterials element layout.", pso.getPacked() );
                    continue;
                }

                vector<uint8> bytes         = MaterialPacking::makeFallbackElement( pSlot->_listElementMember, pSlot->_elementStride );
                uint32        fallbackIndex = static_cast<uint32>( _listMaterialFallback.size() );
                for ( uint32 index = 0; index < static_cast<uint32>( _listMaterialFallback.size() ); ++index )
                {
                    if ( _listMaterialFallback[index]._bytes == bytes )
                    {
                        fallbackIndex = index;
                        break;
                    }
                }
                if ( fallbackIndex == _listMaterialFallback.size() )
                {
                    const uint32        stride = pSlot->_elementStride;
                    RHIStructuredBuffer buffer{};
                    if ( buffer.ensureCapacity( _pDevice, stride, 1, RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource, true, false, bytes.data() ) == false )
                    {
                        SW_LOG_ERROR_ID( "FramePSOManager.FailedCreateMaterialFallback", "Failed to create the material fallback buffer (stride %#).", stride );
                        continue;
                    }
                    buffer.upload( _pDevice, bytes.data(), stride );
                    MaterialFallback& fallback = _listMaterialFallback.emplace_back();
                    fallback._bytes            = std::move( bytes );
                    fallback._buffer           = std::move( buffer );
                }
                _mapLayoutMaterialFallback.insert_or_assign( pLayout->getIdentity(), fallbackIndex );
            }
        }

        void appendShaderWarm( const RHIPipelineStateDesc& desc, vector<ShaderCompileDesc>& inoutListShader ) const
        {
            // 백엔드 팩토리와 같은 해석이다(`RHIShaderRequest::resolveGraphics`) — 캐시 키가 같아 뒤의 생성이 적중한다.
            RHIGraphicsShaderRequest request = RHIShaderRequest::resolveGraphics( desc, _pDevice->getShaderTargetFormat() );
            inoutListShader.push_back( std::move( request._vertex ) );
            if ( request._bHasPixelShader != SW_FALSE )
                inoutListShader.push_back( std::move( request._pixel ) );
            if ( request._bHasTessellation != SW_FALSE )
            {
                inoutListShader.push_back( std::move( request._hull ) );
                inoutListShader.push_back( std::move( request._domain ) );
            }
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

        void requestShaders( const RHIPipelineStateDesc& desc ) const
        {
            // PSO 를 만드는 스레드는 하나라(`MaterialPSOBuilder.h`) 그 안에서 셰이더를 처음 컴파일하면 변형들의 컴파일(한 건 수백 ms)이 한 줄로 선다 — 셰이더는 백그라운드 로드 워커가 나눠 얻고,
            // 만드는 쪽은 같은 요청에 합류해 남은 것만 기다린다(언리얼도 셰이더 컴파일 작업과 PSO 생성을 나눈다).
            if ( engine::areEngineSubsystemsBound() == false )
                return;
            vector<ShaderCompileDesc> listShader;
            appendShaderWarm( desc, listShader );
            ShaderCache& shaderCache = engine::getSubsystem<ShaderCache>();
            for ( const ShaderCompileDesc& shader : listShader )
            {
                (void)shaderCache.request( shader ); // 결과는 캐시에 남는다 — 실패는 뒤의 PSO 생성이 경로와 함께 알린다
            }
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
                if ( info.hasFlag( RenderPassTraitFlag::kOutputPass ) == false )
                    continue;
                const bool bSurfaceRotation = info.hasFlag( RenderPassTraitFlag::kSurfaceRotation );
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
            RHIPipelineState             pso    = createPipelineStateTimed( *_pDevice, desc );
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
                appendShaderWarm( desc, listShader );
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
                ( pPassDesc == nullptr && info._targetSourceType != RenderPassKind::Invalid ) ? _pipeline.findUniquePass( info._targetSourceType ) : pPassDesc;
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
            if ( fillPassRenderTargetFormats( desc, pTargetDesc, pRTVFormatOverride != nullptr ? pRTVFormatOverride : info._pColorFormat, info._colorTargetCount ) == false )
            {
                SW_LOG_ERROR_ID( "FramePSOManager.PassNoRenderTarget", "Pass %# has no render target format (no fixed format, and no color output declaration with a known format) - no PSO is created", passType );
                return false;
            }
            // 픽셀 스테이지는 스테이지 목록이 컬러 RT 수로 정했다 — 여기서 센 RT 수와 같은 답이어야 이 desc 를 물려받는 머티리얼 변형(createMaterialPSOVariant)도 쿠커가 구운 조합이다.
            SW_ASSERT( desc._pixelEntryPoint.empty() == ( desc._numRenderTargets == 0 && info.hasFlag( RenderPassTraitFlag::kWritesPixelDepth ) == false ) );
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
            return info._pColorFormat != nullptr || info._colorTargetCount == 0 || bDeclared;
        }

        bool shouldCreatePassPSO( RenderPassKind passType, const RHICapabilities& caps ) const
        {
            const RenderPassKindInfo& info = getRenderPassKindInfo( passType );
            // 진단 패스는 요청한 실행에서만 만든다. 네이티브 bindless 가 필요한 패스는 에뮬 백엔드에서 쓰지 않는다(능력 질의로 가린 것이지 실패가 아니다).
            if ( info.hasFlag( RenderPassTraitFlag::kDiagnostic ) && isDiagnosticPassRequested( passType ) == false )
                return false;
            if ( info.hasFlag( RenderPassTraitFlag::kRequiresNativeBindless ) && _pDevice->supportsNativeBindlessSampling() == false )
                return false;
            // HDR 화면 출력 패스는 모니터가 HDR 을 받을 때만 만든다(능력 표가 정한 길 — HDR 이 없는 기계는 PSO 도 패스도 없다). 실행 중 HDR 을 켜도 셋업의 이 PSO 를 쓴다.
            if ( isDisplayOutputPassType( passType ) && caps.hasHDRDisplayOutput() == false )
                return false;
            // 출력 패스는 엔진 PSO 가 없다 — 대상 포맷마다 collectOutputPSOJobs 가 만든다.
            return info.hasFlag( RenderPassTraitFlag::kOutputPass ) == false;
        }

        template <typename TFunction>
        void forEachSceneMeshPassPSO( TFunction&& fn ) const
        {
            for ( const auto& [passType, passState] : _pCache->getEnginePSOs() )
            {
                const RenderPassKindInfo& info = getRenderPassKindInfo( passType );
                if ( passState._pso._handle != 0 && info.shouldDrawSceneMeshes() )
                    fn( passState._pso._handle, passType, info.getDefaultMaterialFilter() ); // 서술이 없는 엔진 슬롯은 표의 거르기다
            }
            const vector<RenderGraphPassDesc>& listPass = _pipeline.getGraphPass();
            for ( size_t passIndex = 0; passIndex < listPass.size() && passIndex < _listPassPSOOwner.size(); ++passIndex )
            {
                const RenderGraphPassDesc& pass = listPass[passIndex];
                // 앞 패스와 PSO 를 함께 쓰는 패스는 그 패스 차례에 이미 불렀다(같은 변형을 두 번 만들지 않는다).
                if ( ( _listPassPSOOwner[passIndex] == pass._resolvedName ) == false || getRenderPassKindInfo( pass._type ).shouldDrawSceneMeshes() == false )
                    continue;
                RHIPipelineStateHandle pso{ 0 };
                if ( _pCache->findPipelinePassPSO( pass._resolvedName, pso ) && pso != 0 )
                    fn( pso, pass._type, pass._resolvedMaterialFilter );
            }
        }

        RenderPSOCache::MaterialPSOEntry createMaterialPSOVariant( RHIPipelineStateHandle passPSO, RenderPassKind passType,
                                                                   const GPUShaderPermutation* pPermutation, RenderViewMode viewMode, bool bReverseCulling,
                                                                   MeshVertexFormat vertexFormat, RHIPipelineStateDesc* pOutDeferredDesc )
        {
            if ( passPSO == 0 || _pDevice == nullptr )
                return RenderPSOCache::MaterialPSOEntry::failed();

            // 패스가 정한 렌더 상태를 통째로 물려받는다. 블렌드, 뎁스, RT 포맷은 패스의 사실이지 머티리얼의 것이 아니다.
            RHIPipelineStateDesc desc{};
            if ( _pCache->findDesc( passPSO, desc ) == false )
            {
                // desc 를 모르는 PSO 다 — 변형을 만들 근거가 없다. 패스 PSO 로 다른 그림을 그리지 않고 이 조합은 그리지 않는다.
                SW_LOG_ERROR_ID( "FramePSOManager.MaterialPSOVariantPass", "Material PSO variant: pass PSO of pass type %# has no recorded desc - these batches are not drawn", static_cast<uint32>( passType ) );
                return RenderPSOCache::MaterialPSOEntry::failed();
            }

            const RenderPassKindInfo& passInfo = getRenderPassKindInfo( passType );
            bool                      bChanged{ false };
            if ( pPermutation != nullptr )
            {
                // 패스 → 머티리얼 순서로 합친다. 무엇을 덮는지는 패스 종류의 표가 정한다(`RenderStateOverride::Scope`). 값이 같으면 PSO 를 더 만들지 않는다.
                const RenderState merged = pPermutation->_renderStateOverride.applyTo( desc._renderState, passInfo.getMaterialStateScope() );
                if ( merged != desc._renderState )
                {
                    desc._renderState = merged;
                    bChanged          = true;
                }
                // 머티리얼 셰이더를 쓰는 패스만 경로를 교체한다. 그림자와 뎁스는 자기 지오메트리 셰이더가 기준이고, 모양을 머티리얼 코드가 정하는
                // 배치(알파 컷오프 · 정점 변형)만 머티리얼 셰이더의 깊이 퍼뮤테이션으로 그린다(usesMaterialShaderForDepth — 쿠커와 같은 판정).
                const bool bMaterialDepthShader = passInfo.usesMaterialShaderForDepth( &pPermutation->_listDefine );
                const bool bReplaceShaderPath   = ( passInfo.usesMaterialShader() || bMaterialDepthShader ) && pPermutation->_shaderPath.empty() == false &&
                                                pPermutation->_shaderPath != desc._vertexShaderPath;
                if ( bReplaceShaderPath )
                {
                    desc._vertexShaderPath = pPermutation->_shaderPath;
                    desc._pixelShaderPath  = pPermutation->_shaderPath;
                    // 깊이 패스는 컬러 출력이 없다 — 픽셀 스테이지는 알파 컷오프의 버리기에만 둔다.
                    if ( bMaterialDepthShader && passInfo.hasMaterialDepthPixelStage( &pPermutation->_listDefine ) == false )
                        desc._pixelShaderPath.clear();
                    bChanged = true;
                }
                // 변위 머티리얼은 머티리얼 셰이더의 헐 · 도메인을 붙인다(쿠커와 같은 판정). 테셀레이션이 없는 백엔드에서는 평면으로 대신 그리지 않고 이 조합을 그리지 않는다.
                if ( passInfo.isMaterialTessellated( &pPermutation->_listDefine ) )
                {
                    if ( _pDevice->getCapabilities()._bMaterialTessellation == SW_FALSE )
                    {
                        SW_LOG_ERROR_ID( "FramePSOManager.DisplacementUnsupported",
                                         "Material '%#' uses MATERIAL_DISPLACEMENT but backend %# has no material tessellation (RHICapabilities::_bMaterialTessellation) - these batches are not drawn",
                                         pPermutation->_shaderPath, static_cast<uint32>( _pDevice->getBackendType() ) );
                        return RenderPSOCache::MaterialPSOEntry::failed();
                    }
                    desc._hullEntryPoint   = string( getShaderStageInfo( ShaderStage::Hull )._pEntryPoint );
                    desc._domainEntryPoint = string( getShaderStageInfo( ShaderStage::Domain )._pEntryPoint );
                    desc._topology         = RHIPrimitiveTopology::PatchList3;
                    bChanged               = true;
                }
                // 등장 디더 변형은 패스 셰이더의 깊이 패스에도 픽셀 스테이지가 있어야 한다 — 기본 패스와 같은 픽셀을 버린다(쿠커와 같은 판정).
                if ( passInfo.needsAppearanceDitherPixelStage( &pPermutation->_listDefine ) && desc._pixelShaderPath.empty() )
                {
                    desc._pixelShaderPath = desc._vertexShaderPath;
                    if ( desc._pixelEntryPoint.empty() )
                        desc._pixelEntryPoint = string( resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
                    bChanged = true;
                }
                // 같은 이름은 머티리얼 값으로 바꾼다(패스의 MATERIAL_TEXTURE_COUNT=0 → 머티리얼 칸 수) — 쿠커와 같은 함수(MaterialPermutation::mergeDefine).
                for ( const string& defineStr : pPermutation->_listDefine )
                {
                    if ( VectorUtil::contains( desc._listShaderDefine, defineStr ) )
                        continue;
                    MaterialPermutation::mergeDefine( desc._listShaderDefine, defineStr );
                    bChanged = true;
                }
            }

            // 메시 정점 형식이 다르면 입력 레이아웃만 다른 PSO 다(지형의 Full 형식).
            if ( desc._meshVertexFormat != vertexFormat )
            {
                desc._meshVertexFormat = vertexFormat;
                bChanged               = true;
            }

            // 뷰 모드는 머티리얼 퍼뮤테이션 뒤에 적용한다. 순서가 반대면 머티리얼이 셰이더 경로를
            // 교체할 때 방금 넣은 define 이 다른 셰이더로 넘어가 의미가 달라진다.
            if ( passInfo.shouldApplyViewMode() && applyViewModeToDesc( desc, viewMode ) )
                bChanged = true;

            // 거울 변환 배치는 감김이 뒤집혀 있다. 패스의 컬 모드를 맞바꿔야 같은 면(바깥 면)이 남는다. 와이어프레임처럼 컬링이 없는
            // 패스(None)는 바꿀 것이 없다. 뷰 모드 뒤에 둔다. 뷰 모드가 컬링을 끄면 뒤집을 것도 없다.
            if ( bReverseCulling && reverseCullMode( desc ) )
                bChanged = true;

            // 적용할 것이 없다는 것은 패스 PSO 가 이미 이 머티리얼의 셰이더이고 모드도 Lit 이고 컬 모드도 그대로라는 뜻이다. 똑같은 PSO 를 하나 더 만들 이유가 없다.
            if ( bChanged == false )
                return RenderPSOCache::MaterialPSOEntry::makeFromPass( passPSO );

            // 셰이더 컴파일 · 드라이버 생성은 호출자가 desc 를 받아 빌더 줄에 넣는다(`Building` 으로 돌려준다). 합치는 쪽이 같은 규칙으로 `Ready` · `Failed` 를 정한다.
            if ( pOutDeferredDesc != nullptr )
            {
                *pOutDeferredDesc = std::move( desc );
                return RenderPSOCache::MaterialPSOEntry::building();
            }

            RHIPipelineState pso = createPipelineStateTimed( *_pDevice, desc );
            if ( pso.isValid() == false )
            {
                // 컴파일 실패다. 패스 PSO(다른 셰이더 · 다른 보기 모드)로 그리면 틀린 그림이 통과하므로 이 조합은 그리지 않고 오류를 남긴다.
                SW_LOG_ERROR_ID( "FramePSOManager.MaterialPSOVariantView", "Material PSO variant '%#' (view mode %#) failed to build - these batches are not drawn", desc._vertexShaderPath,
                                 RenderViewModeUtil::getInfo( viewMode )._pName );
                return RenderPSOCache::MaterialPSOEntry::failed();
            }
            registerLayout( pso._handle, desc );
            return RenderPSOCache::MaterialPSOEntry::ready( std::move( pso ) );
        }

        void ensureMaterialPSOs( uint32 viewModeMask )
        {
            SW_PROFILE_SCOPE( "RT.PSO.ensureMaterial" );
            if ( _pDevice == nullptr )
                return;

            // 이번 프레임 배치가 실제로 쓰는 (퍼뮤테이션, 컬 반전) 조합만 본다. 불투명 패스와 반투명 패스는 배치 목록이 다르므로
            // 유리 머티리얼의 변형을 그림자 패스까지 만들어 두는 낭비가 없다.
            vector<MaterialPSORequest>& listOpaqueRequest      = _listOpaquePSORequestScratch;
            vector<MaterialPSORequest>& listTransparentRequest = _listTransparentPSORequestScratch;
            collectMaterialPSORequests( _gpuScene.getOpaqueBatches(), listOpaqueRequest, _listOpaqueVariant );
            collectMaterialPSORequests( _gpuScene.getTransparentBatches(), listTransparentRequest, _listTransparentVariant );
            if ( listOpaqueRequest.empty() && listTransparentRequest.empty() )
                return;

            forEachSceneMeshPassPSO( [&]( RHIPipelineStateHandle passPSO, RenderPassKind passType, const MaterialPassFilter& filter )
            {
                const bool                        bTransparentPass = getRenderPassKindInfo( passType ).hasFlag( RenderPassTraitFlag::kDrawsTransparentBatch );
                const vector<MaterialPSORequest>& listRequest      = bTransparentPass ? listTransparentRequest : listOpaqueRequest;
                for ( const MaterialPSORequest& request : listRequest )
                {
                    ensureRequestMaterialPSOs( passPSO, passType, filter, request, viewModeMask );
                }
            } );
        }

        void warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask )
        {
            // 머티리얼이 읽힐 때 그 변형 PSO 를 미리 짓는다(언리얼 5 PSO 프리캐싱 자리). 실행에서 기록한 PSO 번들(언리얼 FShaderPipelineCache · 유니티 GraphicsStateCollection)은 두지 않는다:
            // 키가 머티리얼 · 패스 서술에서 나오므로 기록 없이 같은 집합을 얻고, 드라이버 컴파일은 디스크 블롭(`RHIPipelineCacheFile`)이 다음 실행에 덮는다.
            // 줄은 하나라 호스트가 건 렌더러만 부른다(`FrameRendererHost::_pPinnedMaterials`) — 화면 밖 렌더러가 꺼내 가면 주 렌더러가 만들지 못한다.
            if ( _pDevice == nullptr )
                return;
            vector<MaterialPSOWarmEntry>& listEntry = _listPSOWarmEntryScratch;
            pinnedMaterials.takePSOWarmEntries( listEntry );
            if ( listEntry.empty() )
                return;
            SW_PROFILE_SCOPE( "RT.PSO.warmPinned" );
            // 씬 배치와 같은 키로 만든다(`GPUMaterialRegistry::makeShaderPermutation`) — 그 머티리얼이 씬에 들어오는 프레임에는 이미 캐시에 있다.
            // 비동기로 읽혀 나타나는 메시는 등장 디더 변형으로 먼저 그려지므로 그 변형도 만든다. 거울 배치(컬 반전)는 드물어 그 프레임에 만든다.
            for ( const MaterialPSOWarmEntry& entry : listEntry )
            {
                const bool bTransparentMaterial = entry._bTransparent;
                for ( const bool bAppearanceDither : { false, true } )
                {
                    const GPUShaderPermutation permutation = GPUMaterialRegistry::makeShaderPermutation( entry, bAppearanceDither );
                    forEachSceneMeshPassPSO( [&]( RHIPipelineStateHandle passPSO, RenderPassKind passType, const MaterialPassFilter& filter )
                    {
                        const bool bTransparentPass = getRenderPassKindInfo( passType ).hasFlag( RenderPassTraitFlag::kDrawsTransparentBatch );
                        if ( bTransparentPass != bTransparentMaterial || filter.shouldDraw( &permutation._listDefine ) == false )
                            return;
                        const uint32 passModeMask = getPassViewModeMask( getRenderPassKindInfo( passType ), viewModeMask );
                        for ( uint32 modeIndex = 0; modeIndex < static_cast<uint32>( RenderViewMode::Count ); ++modeIndex )
                        {
                            if ( ( passModeMask & ( 1u << modeIndex ) ) == 0 )
                                continue;
                            // 기본 변형은 급한 줄에 넣어 먼저 만든다(기동 때 대신 그릴 PSO) — 나머지는 낮은 줄이다.
                            const bool bBase = entry._bBaseVariant && bAppearanceDither == false;
                            ensureMaterialPSOVariant( passPSO, passType, &permutation, permutation._hash, false, static_cast<RenderViewMode>( modeIndex ), MeshVertexFormat::Packed, bBase, bBase );
                        }
                    } );
                }
            }
            listEntry.clear();
        }

        void collectMaterialPSORequests( vector_reference<const GPUMeshBatch> listBatch, vector<MaterialPSORequest>& outListRequest, vector<uint32>& outListVariant )
        {
            // 퍼뮤테이션이 없는 배치(머티리얼을 붙이지 않은 메시)도 모은다. Lit 이 아니거나 거울 배치면 그 배치에도
            // 변형이 필요하다. 그냥 건너뛰면 머티리얼 없는 메시만 뷰 모드와 컬 반전이 적용되지 않아 화면이 섞인다.
            outListRequest.clear();
            outListVariant.clear();
            outListVariant.reserve( listBatch.size() );
            _mapRequestIndexScratch.clear();
            for ( const GPUMeshBatch& batch : listBatch )
            {
                const MeshVertexFormat batchFormat = batch._mesh != nullptr ? batch._mesh->getVertexFormat() : MeshVertexFormat::Packed;
                const uint64           packed      = ( static_cast<uint64>( batch._shaderPermutation ) << 16 ) | ( static_cast<uint64>( batchFormat ) << 8 ) | ( batch._bReverseCulling != SW_FALSE ? 1u : 0u );
                const auto             found       = _mapRequestIndexScratch.try_emplace( packed, static_cast<uint32>( outListRequest.size() ) );
                if ( found.second )
                    outListRequest.push_back( MaterialPSORequest{ batch._shaderPermutation, batch._bReverseCulling, batchFormat } );
                outListVariant.push_back( found.first->second );
            }
        }

        void ensureRequestMaterialPSOs( RHIPipelineStateHandle passPSO, RenderPassKind passType, const MaterialPassFilter& filter, const MaterialPSORequest& request,
                                        uint32 viewModeMask )
        {
            const bool bReverseCulling = ( request._bReverseCulling != SW_FALSE );
            // 이 패스가 그리지 않는 배치(외곽선을 켜지 않은 머티리얼)의 변형은 만들지 않는다. 쿠커도 그것을 쿠킹하지 않는다.
            const GPUShaderPermutation* pRequestPermutation =
                ( request._shaderPermutation == kInvalidShaderPermutation ) ? nullptr : _gpuScene.findShaderPermutation( request._shaderPermutation );
            if ( filter.shouldDraw( pRequestPermutation != nullptr ? &pRequestPermutation->_listDefine : nullptr ) == false )
                return;
            const uint32 passModeMask = getPassViewModeMask( getRenderPassKindInfo( passType ), viewModeMask );
            for ( uint32 modeIndex = 0; modeIndex < static_cast<uint32>( RenderViewMode::Count ); ++modeIndex )
            {
                if ( ( passModeMask & ( 1u << modeIndex ) ) == 0 )
                    continue;
                const RenderViewMode viewMode = static_cast<RenderViewMode>( modeIndex );
                if ( request._shaderPermutation == kInvalidShaderPermutation )
                {
                    // 퍼뮤테이션이 없는 배치를 위한 변형이다. 적용하는 것이 뷰 모드와 컬 반전뿐이다. Lit 이고 거울이 아니면 만들 것이 없다
                    // (그때는 패스 PSO 가 그대로 정답이고 resolveBatchPSO 도 캐시를 보지 않는다).
                    const bool bNeedsVariant = viewMode != RenderViewMode::Lit || bReverseCulling || request._vertexFormat != MeshVertexFormat::Packed;
                    if ( bNeedsVariant )
                        ensureMaterialPSOVariant( passPSO, passType, nullptr, 0, bReverseCulling, viewMode, request._vertexFormat );
                    continue;
                }
                if ( pRequestPermutation == nullptr )
                    continue;
                ensureBaseMaterialPSOVariant( passPSO, passType, filter, *pRequestPermutation, bReverseCulling, viewMode, request._vertexFormat );
                ensureMaterialPSOVariant( passPSO, passType, pRequestPermutation, pRequestPermutation->_hash, bReverseCulling, viewMode, request._vertexFormat );
            }
        }

        void ensureBaseMaterialPSOVariant( RHIPipelineStateHandle passPSO, RenderPassKind passType, const MaterialPassFilter& filter, const GPUShaderPermutation& permutation,
                                           bool bReverseCulling, RenderViewMode viewMode, MeshVertexFormat vertexFormat )
        {
            // 처음 보는 변형이면 그 기본 변형을 먼저 급한 줄에 넣는다 — 변형보다 먼저 만들어져 그동안 대신 그린다(`resolveBatchPSO`). 이미 있는 변형은 묻지 않는다.
            if ( permutation._basePermutation == kInvalidShaderPermutation )
                return;
            const MaterialPSOKey variantKey{ passPSO, permutation._hash, viewMode, vertexFormat, static_cast<uint8>( bReverseCulling ? SW_TRUE : SW_FALSE ) };
            if ( _pCache->hasMaterialPSO( variantKey ) )
                return;
            const GPUShaderPermutation* pBase = _gpuScene.findShaderPermutation( permutation._basePermutation );
            if ( pBase != nullptr && filter.shouldDraw( &pBase->_listDefine ) )
                ensureMaterialPSOVariant( passPSO, passType, pBase, pBase->_hash, bReverseCulling, viewMode, vertexFormat, true, true );
        }

        void ensureMaterialPSOVariant( RHIPipelineStateHandle passPSO, RenderPassKind passType, const GPUShaderPermutation* pPermutation,
                                       uint64 permutationHash, bool bReverseCulling, RenderViewMode viewMode, MeshVertexFormat vertexFormat, bool bUrgent = true, bool bBaseVariant = false )
        {
            // 키를 `Building` 으로 올린 쪽만 만든다(`beginMaterialPSO`). 셰이더 컴파일이 낄 수 있는 변형은 desc 만 정해 빌더 줄에 넣고(렌더 스레드의 임계 경로에서 뺀다),
            // 결과는 `pollMaterialPSOBuilds` 가 기록 전에 합친다. 드로우 경로는 `Building` 배치를 이번 프레임만 건너뛴다(`RT.PSO.pendingBatches`).
            const MaterialPSOKey key{ passPSO, permutationHash, viewMode, vertexFormat, static_cast<uint8>( bReverseCulling ? SW_TRUE : SW_FALSE ) };
            if ( _pCache->beginMaterialPSO( key ) == false )
                return;
            RHIPipelineStateDesc             deferredDesc{};
            RenderPSOCache::MaterialPSOEntry entry = createMaterialPSOVariant( passPSO, passType, pPermutation, viewMode, bReverseCulling, vertexFormat, &deferredDesc );
            if ( entry._state == RenderPSOCache::MaterialPSOState::Building )
            {
                requestShaders( deferredDesc );
                // 개발 장치(`-gv_psoVariantDelayFrames`)는 기본 변형이 아닌 변형의 생성을 몇 프레임 늦춘다 — 결정적 실행에서도 대신 그리기가 일어나는지 시나리오가 본다.
                const uint32 delayFrames = _frameSettings._psoVariantDelayFrames;
                if ( delayFrames > 0 && bBaseVariant == false )
                {
                    // 핫 리로드가 지운 뒤 다시 올린 키면 옛 요청을 버린다(같은 키를 두 번 만들지 않게).
                    (void)VectorUtil::removeIf( _listDelayedPSORequest, [&key]( const DelayedPSORequest& delayed )
                    { return delayed._key == key; } );
                    _listDelayedPSORequest.push_back( DelayedPSORequest{ key, std::move( deferredDesc ), _pDevice->getFrameNumber() + delayFrames, bUrgent } );
                    return;
                }
                _pCache->requestMaterialPSO( _pDevice, key, std::move( deferredDesc ), bUrgent, usesAsyncMaterialPSOBuilder() );
                return;
            }
            _pCache->setMaterialPSO( key, std::move( entry ) );
        }

        bool usesAsyncMaterialPSOBuilder() const
        {
            // GL 은 컨텍스트가 스레드에 묶여 빌더 스레드에서 만들 수 없다 — 렌더 스레드가 같은 줄을 예산 안에서 만든다.
            // 결정적 실행(`DeterministicRunPolicy::_bFinishAssetJobsEachFrame`)은 빌더 스레드를 쓰지 않는다 — 변형이 언제 준비되느냐가 컴파일 시간(셰이더 캐시가 비었는가)에 달린다.
            return _frameSettings._bPSOAsync != SW_FALSE && engine::getSubsystem<DeterministicRun>().getPolicy()._bFinishAssetJobsEachFrame == SW_FALSE && _pDevice != nullptr && _pDevice->getCapabilities()._bThreadSafeResourceCreation != SW_FALSE;
        }

        void pollMaterialPSOBuilds()
        {
            if ( _pDevice == nullptr )
                return;
            SW_PROFILE_SCOPE( "RT.PSO.pumpBuilds" );
            submitDelayedPSORequests();
            // 빌더 스레드를 쓰지 않을 때: `-gv_psoAsync=0` 은 전부(옛 동작, A/B 측정), 그 밖(GL)은 프레임당 시간 예산(줄이 있으면 최소 하나)이다.
            // 예산은 `EngineConfig::_render`(Config/Engine/EngineConfig.json)가 정본이다 — 0 이면 로드의 범위 검사(Min 1)가 막는다.
            const bool   bBuildAll          = _frameSettings._bPSOAsync == SW_FALSE || engine::getSubsystem<DeterministicRun>().getPolicy()._bFinishAssetJobsEachFrame == SW_TRUE; // 결정적 실행은 시간 예산 없이 이 프레임에 모두 만든다
            const uint32 budgetMicroseconds = bBuildAll ? 0u : engine::getSubsystem<EngineConfig>()._render._psoBuildBudgetMicroseconds;
            (void)_pCache->pollMaterialPSOBuilds( _pDevice, usesAsyncMaterialPSOBuilder(), budgetMicroseconds );
            // 새 변형의 레이아웃은 폴백 stride 를 모으던 시점에는 없었다. 그 셰이더가 다른 크기의 MaterialData 를 선언하면 그 stride 의 폴백이 없고, 머티리얼 없는 배치가
            // 그 PSO 로 그려질 때 registerMaterialBuffer 가 t5 를 비운 채 드로우를 낸다. Vulkan 이 초기화되지 않은 디스크립터를 읽어 디바이스를 잃는 그 경로다.
            // 저장소는 렌더러가 함께 쓰므로 새 레이아웃은 다른 렌더러의 호출이 먼저 합쳤을 수 있다 — 이 호출이 합친 수가 아니라 등록 번호로 안다. 기록 앞이라 버퍼를 만들 수 있다.
            if ( _fallbackLayoutSerial != _pCache->getLayoutSerial() )
                ensureMaterialFallbackBuffers();
        }

        void submitDelayedPSORequests()
        {
            if ( _listDelayedPSORequest.empty() )
                return;
            const uint64 frameNumber = _pDevice->getFrameNumber();
            for ( size_t index = 0; index < _listDelayedPSORequest.size(); )
            {
                DelayedPSORequest& request = _listDelayedPSORequest[index];
                if ( request._releaseFrame > frameNumber )
                {
                    ++index;
                    continue;
                }
                // 그 사이 핫 리로드가 키를 지웠으면 버린다 — 새로 올린 쪽이 따로 만든다.
                if ( _pCache->findMaterialPSOState( request._key ) == RenderPSOCache::MaterialPSOState::Building )
                    _pCache->requestMaterialPSO( _pDevice, request._key, std::move( request._desc ), request._bUrgent, usesAsyncMaterialPSOBuilder() );
                _listDelayedPSORequest.erase( _listDelayedPSORequest.begin() + static_cast<std::ptrdiff_t>( index ) );
            }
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

        GPUMeshBatchPSO resolveBatchPSO( RHIPipelineStateHandle passPSO, const MaterialPSORequest& request, RenderViewMode viewMode ) const
        {
            const auto makeBatchPSO = [this]( RHIPipelineStateHandle pso, RenderPSOCache::MaterialPSOState state )
            {
                return GPUMeshBatchPSO{ pso, pso != 0 ? findLayout( pso ) : nullptr, state };
            };
            uint64                      permutationHash{ 0 };
            uint64                      fallbackHash{ 0 };
            const GPUShaderPermutation* pPermutation = ( request._shaderPermutation != kInvalidShaderPermutation ) ? _gpuScene.findShaderPermutation( request._shaderPermutation ) : nullptr;
            if ( pPermutation != nullptr )
            {
                permutationHash = pPermutation->_hash;
                fallbackHash    = pPermutation->_fallbackHash;
            }

            // 적용할 것이 하나도 없는 조합이다. ensureMaterialPSOs 도 이 키를 만들지 않는다.
            // (해시 0은 퍼뮤테이션 없음을 뜻한다. 실제 퍼뮤테이션 해시가 0이 되더라도 같은 키로
            //  떨어지는데, 그 둘이 만드는 디스크립터는 어차피 같으므로 해롭지 않다.)
            const bool bDefaultPassPSO = permutationHash == 0 && viewMode == RenderViewMode::Lit && request._bReverseCulling == SW_FALSE && request._vertexFormat == MeshVertexFormat::Packed;
            if ( bDefaultPassPSO )
                return makeBatchPSO( passPSO, RenderPSOCache::MaterialPSOState::Ready );

            // `Ready` 가 아닌 변형(만드는 중 · 실패 · 없음)은 그리지 않는다 — 패스 PSO 로 바꿔 그리면 머티리얼 · 보기 모드가 다른 그림이 된다. ensureMaterialPSOs 가 기록 전에
            // 채우므로 동기 생성에서는 항상 `Ready` 나 `Failed` 이고(`Failed` 는 그때 오류를 남겼다), `Building` 은 빌더 스레드(U12)가 아직 못 끝낸 배치다.
            MaterialPSOKey                         key{ passPSO, permutationHash, viewMode, request._vertexFormat, request._bReverseCulling };
            const RenderPSOCache::MaterialPSOState state = _pCache->findMaterialPSOState( key );
            if ( state != RenderPSOCache::MaterialPSOState::Building )
                return makeBatchPSO( _pCache->findMaterialPSO( key ), state );
            // 런타임 스위치로 새 변형이 막 생긴 배치는 빌더가 끝낼 때까지 직전 변형으로 그린다(사라짐 대신 늦은 전환). 직전 변형도 `Ready` 가 아니면 그리지 않는다.
            key._permutationHash                     = fallbackHash;
            const RHIPipelineStateHandle fallbackPSO = fallbackHash != 0 ? _pCache->findMaterialPSO( key ) : RHIPipelineStateHandle{ 0 };
            if ( fallbackPSO != 0 )
            {
                SW_PROFILE_COUNT( "RT.PSO.fallbackVariants", 1 );
                // 상태는 `Building` 그대로다 — 그려지지만 이 변형의 그림이 아니다(그림자 캐시가 이 그림을 굳히지 않게).
                return makeBatchPSO( fallbackPSO, RenderPSOCache::MaterialPSOState::Building );
            }
            // 직전 변형이 없으면(첫 기동 · 새 머티리얼) 기본 변형으로 그린다. 기본 변형도 준비 전이면 이번 프레임은 건너뛴다.
            const GPUShaderPermutation* pBase    = pPermutation != nullptr && pPermutation->_basePermutation != kInvalidShaderPermutation ? _gpuScene.findShaderPermutation( pPermutation->_basePermutation ) : nullptr;
            key._permutationHash                 = pBase != nullptr ? pBase->_hash : 0;
            const RHIPipelineStateHandle basePSO = pBase != nullptr ? _pCache->findMaterialPSO( key ) : RHIPipelineStateHandle{ 0 };
            GPUMeshBatchPSO              result  = makeBatchPSO( basePSO, RenderPSOCache::MaterialPSOState::Building );
            result._bBaseFallback                = basePSO != 0 ? SW_TRUE : SW_FALSE;
            return result;
        }

        void buildBatchPSOTable( uint32 viewModeMask )
        {
            SW_PROFILE_SCOPE( "RT.PSO.batchTable" );
            _listBatchPSO.clear();
            _listBatchPSORow.clear();
            if ( _pDevice == nullptr )
                return;
            forEachSceneMeshPassPSO( [&]( RHIPipelineStateHandle passPSO, RenderPassKind passType, const MaterialPassFilter& )
            {
                const RenderPassKindInfo&         passInfo         = getRenderPassKindInfo( passType );
                const bool                        bTransparentPass = passInfo.hasFlag( RenderPassTraitFlag::kDrawsTransparentBatch );
                const vector<MaterialPSORequest>& listRequest      = bTransparentPass ? _listTransparentPSORequestScratch : _listOpaquePSORequestScratch;
                const uint32                      passModeMask     = getPassViewModeMask( passInfo, viewModeMask );
                for ( uint32 modeIndex = 0; modeIndex < static_cast<uint32>( RenderViewMode::Count ); ++modeIndex )
                {
                    if ( ( passModeMask & ( 1u << modeIndex ) ) == 0 )
                        continue;
                    BatchPSORowRange row{};
                    row._passPSO           = passPSO;
                    row._first             = static_cast<uint32>( _listBatchPSO.size() );
                    row._viewMode          = static_cast<RenderViewMode>( modeIndex );
                    row._bAppliesViewMode  = passInfo.shouldApplyViewMode() ? SW_TRUE : SW_FALSE;
                    row._bTransparentBatch = bTransparentPass ? SW_TRUE : SW_FALSE;
                    _listBatchPSORow.push_back( row );
                    for ( const MaterialPSORequest& request : listRequest )
                    {
                        _listBatchPSO.push_back( resolveBatchPSO( passPSO, request, row._viewMode ) );
                    }
                }
            } );
        }

        bool findBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& outPSO,
                              span<const uint32>& outListVariant ) const
        {
            const RenderViewMode pipelineMode = RenderViewModeUtil::getPipelineMode( viewMode ); // Lit 과 같은 PSO 인 모드(MarkerSlots)는 Lit 변형을 그대로 쓴다
            for ( const BatchPSORowRange& row : _listBatchPSORow )
            {
                if ( row._passPSO != passPSO || ( row._bTransparentBatch != SW_FALSE ) != bTransparentBatch )
                    continue;
                if ( row._bAppliesViewMode != SW_FALSE && row._viewMode != pipelineMode )
                    continue;
                const vector<uint32>& listVariant = bTransparentBatch ? _listTransparentVariant : _listOpaqueVariant;
                outPSO                            = _listBatchPSO.data() + row._first;
                outListVariant                    = span<const uint32>( listVariant.data(), listVariant.size() );
                return true;
            }
            return false;
        }

        static uint32 getPassViewModeMask( const RenderPassKindInfo& passInfo, uint32 viewModeMask )
        {
            // 보기 모드를 적용하지 않는 패스(그림자 · 깊이)는 모드마다 같은 PSO 다 — Lit 한 벌만 둔다(모드를 키에 섞으면 같은 PSO 를 또 만들고, 머티리얼 없는 배치는 찾는 키가 없어 그려지지 않았다).
            return passInfo.shouldApplyViewMode() ? viewModeMask : ( 1u << static_cast<uint32>( RenderViewMode::Lit ) );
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
        return _impl->findMaterialFallback( pLayout );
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
        _impl->ensureMaterialPSOs( viewModeMask );
    }

    void FramePSOManager::warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask )
    {
        _impl->warmPinnedMaterialPSOs( pinnedMaterials, viewModeMask );
    }

    bool FramePSOManager::usesAsyncMaterialPSOBuilder() const
    {
        return _impl->usesAsyncMaterialPSOBuilder();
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
        _impl->buildBatchPSOTable( viewModeMask );
    }

    bool FramePSOManager::findBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& outPSO,
                                           span<const uint32>& outListVariant ) const
    {
        return _impl->findBatchPSORow( passPSO, bTransparentBatch, viewMode, outPSO, outListVariant );
    }

} // namespace sw
