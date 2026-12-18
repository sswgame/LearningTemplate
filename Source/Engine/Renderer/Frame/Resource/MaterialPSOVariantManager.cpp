#include "pch.h"

#include "Engine/Renderer/Frame/Resource/MaterialPSOVariantManager.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/LogOnce.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Graphics/Material/MaterialCache.h"
#include "Engine/Graphics/Material/MaterialPermutation.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshVertex.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Renderer/Frame/Resource/MaterialPSOBuilder.h"
#include "Engine/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Renderer/Scene/GPUMaterialRegistry.h"
#include "Engine/Renderer/Scene/GPUMeshBatchPSO.h"
#include "Engine/Renderer/Scene/GPUScene.h"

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
            const RenderViewModeInfo& info = RenderViewModeInfo::find( viewMode );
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
                // 프리멀티플라이(색 One / InvSourceAlpha)에 셰이더가 알파 0을 내면 그것이 더하기다.
                desc._renderState.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
                desc._renderState._bEnableDepthWrite = SW_FALSE;
                desc._renderState._cullMode          = CullMode::None;
                bChanged                             = true;
            }

            // 셰이딩을 바꾸는 모드(Unlit, Normals, Depth, Overdraw)는 조명 항을 셰이더에서 컴파일 아웃한다. 런타임 분기가 아니라 퍼뮤테이션이다.
            // define 은 쿠커와 같은 원본(findViewModeDefine)에서 얻는다. 쿠커가 쿠킹하지 않은 define 은 Shipping 에서 PSO 를 만들 수 없다.
            const utf8* pViewModeDefine = RenderViewModeInfo::find( viewMode )._pShaderDefine;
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
    } // namespace

    struct MaterialPSOVariantManager::Impl
    {
        /** @brief 이번 프레임 배치가 쓰는 PSO 변형 하나의 조건(퍼뮤테이션, 컬 반전)입니다. 퍼뮤테이션이 없으면 kInvalidShaderPermutation 입니다. */
        struct MaterialPSORequest
        {
            uint32           _shaderPermutation{ kInvalidShaderPermutation };
            uint8            _bReverseCulling{ SW_FALSE };
            MeshVertexFormat _vertexFormat{ MeshVertexFormat::Packed }; ///< 배치 메시의 정점 형식(입력 레이아웃이 다른 변형)
        };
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
            Priority             _priority{ Priority::Low };
        };
        vector<DelayedPSORequest>    _listDelayedPSORequest;
        IRHIDevice* const&           _pDevice;
        RenderPSOCache* const&       _pCache;
        const RenderPipelineAsset&   _pipeline;
        const GPUScene&              _gpuScene;
        const RenderFrameSettings&   _frameSettings;
        const vector<hashed_string>& _listPassPSOOwner;

        Impl( IRHIDevice* const& pDevice, RenderPSOCache* const& pCache, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene, const RenderFrameSettings& frameSettings,
              const vector<hashed_string>& listPassPSOOwner )
            : _pDevice{ pDevice }
            , _pCache{ pCache }
            , _pipeline{ pipeline }
            , _gpuScene{ gpuScene }
            , _frameSettings{ frameSettings }
            , _listPassPSOOwner{ listPassPSOOwner }
        {
        }

        void requestShaders( const RHIPipelineStateDesc& desc ) const
        {
            // PSO 를 만드는 스레드는 하나라(`MaterialPSOBuilder.h`) 그 안에서 셰이더를 처음 컴파일하면 변형들의 컴파일(한 건 수백 ms)이 한 줄로 선다 — 셰이더는 백그라운드 로드 워커가 나눠 얻고,
            // 만드는 쪽은 같은 요청에 합류해 남은 것만 기다린다(언리얼도 셰이더 컴파일 작업과 PSO 생성을 나눈다).
            if ( engine::isEveryEngineSubsystemBound() == false )
                return;
            vector<ShaderCompileDesc> listShader;
            RHIShaderRequest::appendGraphicsStages( _pDevice->getBackendType(), desc, listShader );
            ShaderCacheSubsystem& shaderCache = engine::getSubsystem<ShaderCacheSubsystem>();
            for ( const ShaderCompileDesc& shader : listShader )
            {
                (void)shaderCache.request( shader ); // 결과는 캐시에 남는다 — 실패는 뒤의 PSO 생성이 경로와 함께 알린다
            }
        }

        template <typename TFunction>
        void forEachSceneMeshPassPSO( TFunction&& fn ) const
        {
            for ( const auto& [passType, passState] : _pCache->getEnginePSOs() )
            {
                const RenderPassKindInfo& info = RenderPassKindInfo::find( passType );
                if ( passState._pso._handle != nullptr && info.shouldDrawSceneMeshes() )
                    fn( passState._pso._handle, passType, info.getDefaultMaterialFilter() ); // 서술이 없는 엔진 슬롯은 표의 거르기다
            }
            const vector<RenderGraphPassDesc>& listPass = _pipeline.getGraphPass();
            for ( size_t passIndex = 0; passIndex < listPass.size() && passIndex < _listPassPSOOwner.size(); ++passIndex )
            {
                const RenderGraphPassDesc& pass = listPass[passIndex];
                // 앞 패스와 PSO 를 함께 쓰는 패스는 그 패스 차례에 이미 불렀다(같은 변형을 두 번 만들지 않는다).
                if ( ( _listPassPSOOwner[passIndex] == pass._name ) == false || RenderPassKindInfo::find( pass._type ).shouldDrawSceneMeshes() == false )
                    continue;
                RHIPipelineStateHandle pso{ 0 };
                if ( _pCache->findPipelinePassPSO( pass._name, pso ) && pso != nullptr )
                    fn( pso, pass._type, pass._resolvedMaterialFilter );
            }
        }

        RenderPSOCache::MaterialPSOEntry createMaterialPSOVariant( RHIPipelineStateHandle passPSO, RenderPassKind passType,
                                                                   const GPUShaderPermutation* pPermutation, RenderViewMode viewMode, bool bReverseCulling,
                                                                   MeshVertexFormat vertexFormat, RHIPipelineStateDesc* pOutDeferredDesc ) const
        {
            if ( passPSO == nullptr || _pDevice == nullptr )
                return RenderPSOCache::MaterialPSOEntry::failed();

            // 패스가 정한 렌더 상태를 통째로 물려받는다. 블렌드, 뎁스, RT 포맷은 패스의 사실이지 머티리얼의 것이 아니다.
            RHIPipelineStateDesc desc{};
            if ( _pCache->findDesc( passPSO, desc ) == false )
            {
                // desc 를 모르는 PSO 다 — 변형을 만들 근거가 없다. 패스 PSO 로 다른 그림을 그리지 않고 이 조합은 그리지 않는다.
                SW_LOG_ERROR_ID( "FramePSOManager.MaterialPSOVariantPass", "Material PSO variant: pass PSO of pass type %# has no recorded desc - these batches are not drawn", static_cast<uint32>( passType ) );
                return RenderPSOCache::MaterialPSOEntry::failed();
            }

            const RenderPassKindInfo& passInfo = RenderPassKindInfo::find( passType );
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
                    desc._hullEntryPoint   = string( ShaderStageInfo::find( ShaderStage::Hull )._pEntryPoint );
                    desc._domainEntryPoint = string( ShaderStageInfo::find( ShaderStage::Domain )._pEntryPoint );
                    desc._topology         = RHIPrimitiveTopology::PatchList3;
                    bChanged               = true;
                }
                // 등장 디더 변형은 패스 셰이더의 깊이 패스에도 픽셀 스테이지가 있어야 한다 — 기본 패스와 같은 픽셀을 버린다(쿠커와 같은 판정).
                if ( passInfo.needsAppearanceDitherPixelStage( &pPermutation->_listDefine ) && desc._pixelShaderPath.empty() )
                {
                    desc._pixelShaderPath = desc._vertexShaderPath;
                    if ( desc._pixelEntryPoint.empty() )
                        desc._pixelEntryPoint = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
                    bChanged = true;
                }
                // 같은 이름은 머티리얼 값으로 바꾼다(패스의 MATERIAL_TEXTURE_COUNT=0 → 머티리얼 칸 수) — 쿠커와 같은 함수(MaterialPermutation::mergeDefine).
                for ( const string& defineString : pPermutation->_listDefine )
                {
                    if ( VectorUtil::contains( desc._listShaderDefine, defineString ) )
                        continue;
                    MaterialPermutation::mergeDefine( desc._listShaderDefine, defineString );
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

            RHIPipelineState pso = RenderPSOCache::createPipelineStateTimed( *_pDevice, desc );
            if ( pso.isValid() == false )
            {
                // 컴파일 실패다. 패스 PSO(다른 셰이더 · 다른 보기 모드)로 그리면 틀린 그림이 통과하므로 이 조합은 그리지 않고 오류를 남긴다.
                SW_LOG_ERROR_ID( "FramePSOManager.MaterialPSOVariantView", "Material PSO variant '%#' (view mode %#) failed to build - these batches are not drawn", desc._vertexShaderPath,
                                 RenderViewModeInfo::find( viewMode )._pName );
                return RenderPSOCache::MaterialPSOEntry::failed();
            }
            _pCache->registerLayout( pso._handle, desc, _pDevice->getBackendType() );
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
                const bool                        bTransparentPass = RenderPassKindInfo::find( passType ).usesTransparentBatch();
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
                        const bool bTransparentPass = RenderPassKindInfo::find( passType ).usesTransparentBatch();
                        if ( bTransparentPass != bTransparentMaterial || filter.shouldDraw( &permutation._listDefine ) == false )
                            return;
                        const uint32 passModeMask = getPassViewModeMask( RenderPassKindInfo::find( passType ), viewModeMask );
                        for ( uint32 modeIndex = 0; modeIndex < kEnumCount<RenderViewMode>; ++modeIndex )
                        {
                            if ( ( passModeMask & ( 1u << modeIndex ) ) == 0 )
                                continue;
                            // 기본 변형은 급한 줄에 넣어 먼저 만든다(기동 때 대신 그릴 PSO) — 나머지는 낮은 줄이다.
                            const bool bBase = entry._bBaseVariant && bAppearanceDither == false;
                            ensureMaterialPSOVariant( passPSO, passType, &permutation, permutation._hash, false, static_cast<RenderViewMode>( modeIndex ), MeshVertexFormat::Packed, bBase ? Priority::High : Priority::Low, bBase );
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

        /**
         * @brief 요청의 퍼뮤테이션을 찾아 @p outPermutation 에 담습니다. 퍼뮤테이션이 없는 배치(머티리얼 없는 메시)는 true 이고 nullptr 입니다.
         * @details 번호가 이번 스냅샷의 목록 밖이면 false 다 — 그 배치는 그리지 않는다(패스 PSO 로 대신 그리면 머티리얼 스위치가 빠진 그림이 오류 없이 나온다).
         *          만드는 쪽(`ensureRequestMaterialPSOs`)과 읽는 쪽(`resolveBatchPSO`)이 이것과 `usesPassPSOAsIs` 만 본다.
         */
        [[nodiscard]] bool findRequestPermutation( const MaterialPSORequest& request, const GPUShaderPermutation*& outPermutation ) const
        {
            outPermutation = request._shaderPermutation == kInvalidShaderPermutation ? nullptr : _gpuScene.findShaderPermutation( request._shaderPermutation );
            return request._shaderPermutation == kInvalidShaderPermutation || outPermutation != nullptr;
        }

        /** @brief 패스 PSO 를 그대로 쓰는 조합(퍼뮤테이션 없음 · Lit · 거울 아님 · 기본 정점 형식)이면 true 입니다. 이 조합은 변형을 만들지도 찾지도 않는다. */
        static bool usesPassPSOAsIs( const MaterialPSORequest& request, RenderViewMode viewMode )
        {
            return request._shaderPermutation == kInvalidShaderPermutation && viewMode == RenderViewMode::Lit && request._bReverseCulling == SW_FALSE &&
                   request._vertexFormat == MeshVertexFormat::Packed;
        }

        void ensureRequestMaterialPSOs( RHIPipelineStateHandle passPSO, RenderPassKind passType, const MaterialPassFilter& filter, const MaterialPSORequest& request,
                                        uint32 viewModeMask )
        {
            const bool                  bReverseCulling     = ( request._bReverseCulling != SW_FALSE );
            const GPUShaderPermutation* pRequestPermutation = nullptr;
            if ( findRequestPermutation( request, pRequestPermutation ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "FramePSOManager.PermutationOutsideSnapshot", "Batch shader permutation %# is not in this frame's permutation list - the batch is not drawn",
                                      request._shaderPermutation );
                return;
            }
            // 이 패스가 그리지 않는 배치(외곽선을 켜지 않은 머티리얼)의 변형은 만들지 않는다. 쿠커도 그것을 쿠킹하지 않는다.
            if ( filter.shouldDraw( pRequestPermutation != nullptr ? &pRequestPermutation->_listDefine : nullptr ) == false )
                return;
            const uint32 passModeMask = getPassViewModeMask( RenderPassKindInfo::find( passType ), viewModeMask );
            for ( uint32 modeIndex = 0; modeIndex < kEnumCount<RenderViewMode>; ++modeIndex )
            {
                if ( ( passModeMask & ( 1u << modeIndex ) ) == 0 )
                    continue;
                const RenderViewMode viewMode = static_cast<RenderViewMode>( modeIndex );
                if ( usesPassPSOAsIs( request, viewMode ) )
                    continue;
                if ( pRequestPermutation != nullptr )
                    ensureBaseMaterialPSOVariant( passPSO, passType, filter, *pRequestPermutation, bReverseCulling, viewMode, request._vertexFormat );
                // 퍼뮤테이션이 없는 배치의 변형은 보기 모드 · 컬 반전 · 정점 형식만 적용한다(키의 퍼뮤테이션 해시 0).
                // 따로 둔 기본 변형이 없는 퍼뮤테이션(런타임 스위치가 없거나 모두 꺼진 0 번 조합)은 그 자체가 기본 변형이라 개발 지연(`-gv_psoVariantDelayFrames`)에 넣지 않는다.
                // 같은 키가 다른 머티리얼의 기본 변형일 수 있다(PSO 키는 셰이더 · define · 렌더 상태만 본다). 늦추면 그 키로 대신 그릴 배치가 빈다.
                const bool bOwnBaseVariant = pRequestPermutation == nullptr || pRequestPermutation->_basePermutation == kInvalidShaderPermutation;
                ensureMaterialPSOVariant( passPSO, passType, pRequestPermutation, pRequestPermutation != nullptr ? pRequestPermutation->_hash : 0, bReverseCulling, viewMode,
                                          request._vertexFormat, Priority::High, bOwnBaseVariant );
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
                ensureMaterialPSOVariant( passPSO, passType, pBase, pBase->_hash, bReverseCulling, viewMode, vertexFormat, Priority::High, true );
        }

        void ensureMaterialPSOVariant( RHIPipelineStateHandle passPSO, RenderPassKind passType, const GPUShaderPermutation* pPermutation,
                                       uint64 permutationHash, bool bReverseCulling, RenderViewMode viewMode, MeshVertexFormat vertexFormat, Priority priority = Priority::High, bool bBaseVariant = false )
        {
            // 키를 `Building` 으로 올린 쪽만 만든다(`beginMaterialPSO`). 셰이더 컴파일이 낄 수 있는 변형은 desc 만 정해 빌더 줄에 넣고(렌더 스레드의 임계 경로에서 뺀다),
            // 결과는 `pollMaterialPSOBuilds` 가 기록 전에 합친다. 드로우 경로는 `Building` 배치를 이번 프레임만 건너뛴다(`RT.PSO.pendingBatches`).
            const MaterialPSOKey key{ passPSO, permutationHash, viewMode, vertexFormat, static_cast<uint8>( bReverseCulling ? SW_TRUE : SW_FALSE ) };
            SW_PROFILE_COUNT( "RT.PSO.beginMaterialCalls", 1 ); // 배타 잠금을 거는 횟수(이미 있는 키도 센다)
            if ( _pCache->beginMaterialPSO( key ) == false )
            {
                // 이미 올린 키다. 다른 쪽이 같은 키를 기본이 아닌 변형으로 먼저 올려 지연 줄에 있으면, 기본 변형으로 묻는 지금 바로 낸다.
                if ( bBaseVariant )
                    releaseDelayedPSORequest( key );
                return;
            }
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
                    _listDelayedPSORequest.push_back( DelayedPSORequest{ key, std::move( deferredDesc ), _pDevice->getFrameNumber() + delayFrames, priority } );
                    return;
                }
                _pCache->requestMaterialPSO( _pDevice, key, std::move( deferredDesc ), priority, getMaterialPSOBuildPlacement() );
                return;
            }
            _pCache->setMaterialPSO( key, std::move( entry ) );
        }

        bool usesAsyncMaterialPSOBuilder() const
        {
            // GL 은 컨텍스트가 스레드에 묶여 빌더 스레드에서 만들 수 없다 — 렌더 스레드가 같은 줄을 예산 안에서 만든다.
            // 결정적 실행(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)은 빌더 스레드를 쓰지 않는다 — 변형이 언제 준비되느냐가 컴파일 시간(셰이더 캐시가 비었는가)에 달린다.
            return _frameSettings._bPSOAsync != SW_FALSE && engine::getRunPolicy().shouldFinishAssetJobsEachFrame() == false && _pDevice != nullptr && _pDevice->getCapabilities()._bThreadSafeResourceCreation != SW_FALSE;
        }

        ExecutionPlacement getMaterialPSOBuildPlacement() const
        {
            return usesAsyncMaterialPSOBuilder() ? ExecutionPlacement::Worker : ExecutionPlacement::CallingThread;
        }

        void pollMaterialPSOBuilds()
        {
            if ( _pDevice == nullptr )
                return;
            SW_PROFILE_SCOPE( "RT.PSO.pumpBuilds" );
            submitDelayedPSORequests();
            // 빌더 스레드를 쓰지 않을 때: `-gv_psoAsync=0` 은 전부(옛 동작, A/B 측정), 그 밖(GL)은 프레임당 시간 예산(줄이 있으면 최소 하나)이다.
            // 예산은 `EngineConfig::_render`(Config/Engine/EngineConfig.json)가 정본이다 — 0 이면 로드의 범위 검사(Min 1)가 막는다.
            const bool   bBuildAll          = _frameSettings._bPSOAsync == SW_FALSE; // 결정적 실행은 캐시의 `FrameTimeBudget` 이 예산을 무제한으로 바꾼다
            const uint32 budgetMicroseconds = bBuildAll ? 0u : engine::getSubsystem<EngineConfig>()._render._psoBuildBudgetMicroseconds;
            (void)_pCache->pollMaterialPSOBuilds( _pDevice, getMaterialPSOBuildPlacement(), budgetMicroseconds ); // 폴백 버퍼 맞추기는 FramePSOManager 가 뒤이어 한다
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
                    _pCache->requestMaterialPSO( _pDevice, request._key, std::move( request._desc ), request._priority, getMaterialPSOBuildPlacement() );
                _listDelayedPSORequest.erase( _listDelayedPSORequest.begin() + static_cast<std::ptrdiff_t>( index ) );
            }
        }

        void releaseDelayedPSORequest( const MaterialPSOKey& key )
        {
            for ( size_t index = 0; index < _listDelayedPSORequest.size(); ++index )
            {
                DelayedPSORequest& request = _listDelayedPSORequest[index];
                if ( ( request._key == key ) == false )
                    continue;
                _pCache->requestMaterialPSO( _pDevice, request._key, std::move( request._desc ), Priority::High, getMaterialPSOBuildPlacement() );
                _listDelayedPSORequest.erase( _listDelayedPSORequest.begin() + static_cast<std::ptrdiff_t>( index ) );
                return;
            }
        }

        GPUMeshBatchPSO resolveBatchPSO( RHIPipelineStateHandle passPSO, const MaterialPSORequest& request, RenderViewMode viewMode ) const
        {
            const auto makeBatchPSO = [this]( RHIPipelineStateHandle pso, RenderPSOCache::MaterialPSOState state )
            {
                return GPUMeshBatchPSO{ pso, pso != nullptr ? _pCache->findLayout( pso ) : nullptr, state };
            };
            const GPUShaderPermutation* pPermutation = nullptr;
            if ( findRequestPermutation( request, pPermutation ) == false )
                return makeBatchPSO( nullptr, RenderPSOCache::MaterialPSOState::Failed ); // 목록 밖 번호 — 만드는 쪽이 오류를 남겼다
            // 적용할 것이 하나도 없는 조합이다. 만드는 쪽도 이 키를 만들지 않는다.
            if ( usesPassPSOAsIs( request, viewMode ) )
                return makeBatchPSO( passPSO, RenderPSOCache::MaterialPSOState::Ready );
            const uint64 permutationHash = pPermutation != nullptr ? pPermutation->_hash : 0;
            const uint64 fallbackHash    = pPermutation != nullptr ? pPermutation->_fallbackHash : 0;

            // `Ready` 가 아닌 변형(만드는 중 · 실패 · 없음)은 그리지 않는다 — 패스 PSO 로 바꿔 그리면 머티리얼 · 보기 모드가 다른 그림이 된다. ensureMaterialPSOs 가 기록 전에
            // 채우므로 동기 생성에서는 항상 `Ready` 나 `Failed` 이고(`Failed` 는 그때 오류를 남겼다), `Building` 은 빌더 스레드(U12)가 아직 못 끝낸 배치다.
            MaterialPSOKey                         key{ passPSO, permutationHash, viewMode, request._vertexFormat, request._bReverseCulling };
            const RenderPSOCache::MaterialPSOState state = _pCache->findMaterialPSOState( key );
            if ( state != RenderPSOCache::MaterialPSOState::Building )
                return makeBatchPSO( _pCache->findMaterialPSO( key ), state );
            // 런타임 스위치로 새 변형이 막 생긴 배치는 빌더가 끝낼 때까지 직전 변형으로 그린다(사라짐 대신 늦은 전환). 직전 변형도 `Ready` 가 아니면 그리지 않는다.
            key._permutationHash                     = fallbackHash;
            const RHIPipelineStateHandle fallbackPSO = fallbackHash != 0 ? _pCache->findMaterialPSO( key ) : RHIPipelineStateHandle{ 0 };
            if ( fallbackPSO != nullptr )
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
            result._bBaseFallback                = basePSO != nullptr ? SW_TRUE : SW_FALSE;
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
                const RenderPassKindInfo&         passInfo         = RenderPassKindInfo::find( passType );
                const bool                        bTransparentPass = passInfo.usesTransparentBatch();
                const vector<MaterialPSORequest>& listRequest      = bTransparentPass ? _listTransparentPSORequestScratch : _listOpaquePSORequestScratch;
                const uint32                      passModeMask     = getPassViewModeMask( passInfo, viewModeMask );
                for ( uint32 modeIndex = 0; modeIndex < kEnumCount<RenderViewMode>; ++modeIndex )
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
            SW_PROFILE_COUNT( "RT.PSO.batchTableEntries", _listBatchPSO.size() ); // 칸마다 캐시 공유 잠금 조회가 두 번 붙는다(`resolveBatchPSO`)
        }

        bool findBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& outPSO,
                              span<const uint32>& outListVariant ) const
        {
            const RenderViewMode pipelineMode = RenderViewModeInfo::getPipelineMode( viewMode ); // Lit 과 같은 PSO 인 모드(MarkerSlots)는 Lit 변형을 그대로 쓴다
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

    MaterialPSOVariantManager::MaterialPSOVariantManager( IRHIDevice* const& pDevice, RenderPSOCache* const& pCache, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene,
                                                          const RenderFrameSettings& frameSettings, const vector<hashed_string>& listPassPSOOwner )
        : _impl{ make_unique<Impl>( pDevice, pCache, pipeline, gpuScene, frameSettings, listPassPSOOwner ) }
    {
    }

    MaterialPSOVariantManager::~MaterialPSOVariantManager() = default;

    void MaterialPSOVariantManager::ensureMaterialPSOs( uint32 viewModeMask )
    {
        _impl->ensureMaterialPSOs( viewModeMask );
    }

    void MaterialPSOVariantManager::warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask )
    {
        _impl->warmPinnedMaterialPSOs( pinnedMaterials, viewModeMask );
    }

    bool MaterialPSOVariantManager::usesAsyncMaterialPSOBuilder() const
    {
        return _impl->usesAsyncMaterialPSOBuilder();
    }

    void MaterialPSOVariantManager::pollMaterialPSOBuilds()
    {
        _impl->pollMaterialPSOBuilds();
    }

    void MaterialPSOVariantManager::buildBatchPSOTable( uint32 viewModeMask )
    {
        _impl->buildBatchPSOTable( viewModeMask );
    }

    bool MaterialPSOVariantManager::findBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& outPSO,
                                                     span<const uint32>& outListVariant ) const
    {
        return _impl->findBatchPSORow( passPSO, bTransparentBatch, viewMode, outPSO, outListVariant );
    }
} // namespace sw
