#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/MaterialPSOVariantManager.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/LogOnce.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/Resource/MaterialPSOBuilder.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/Scene/GPUMaterialRegistry.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/System/Config/EngineConfig.h"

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
            const utf8* pViewModeDefine = info._pShaderDefine;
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

        /** @brief @p viewModeMask 에 켜진 보기 모드마다 @p fn( viewMode ) 를 부른다. */
        template <typename TFunction>
        void forEachViewMode( uint32 viewModeMask, TFunction&& fn )
        {
            for ( uint32 modeIndex = 0; modeIndex < kEnumCount<RenderViewMode>; ++modeIndex )
            {
                if ( ( viewModeMask & ( 1u << modeIndex ) ) != 0 )
                    fn( static_cast<RenderViewMode>( modeIndex ) );
            }
        }
    } // namespace

    MaterialPSOVariantManager::MaterialPSOVariantManager( IRHIDevice* const& pDevice, RenderPSOCache* const& pCache, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene,
                                                          const RenderFrameSettings& frameSettings, const vector<hashed_string>& listPassPSOOwner )
        : _listOpaquePSORequestScratch{}
        , _listTransparentPSORequestScratch{}
        , _listOpaqueVariant{}
        , _listTransparentVariant{}
        , _mapRequestIndexScratch{}
        , _listBatchPSORow{}
        , _listBatchPSO{}
        , _listPSOWarmEntryScratch{}
        , _pDelay{ IMaterialPSODelayQueue::create() } // 개발 도구가 만들기 함수를 걸지 않았으면(배포 · 전용 서버) nullptr
        , _pDevice{ pDevice }
        , _pCache{ pCache }
        , _pipeline{ pipeline }
        , _gpuScene{ gpuScene }
        , _frameSettings{ frameSettings }
        , _listPassPSOOwner{ listPassPSOOwner }
    {
    }

    void MaterialPSOVariantManager::requestShaders( const RHIPipelineStateDesc& desc ) const
    {
        // PSO 를 만드는 스레드는 하나라(`MaterialPSOBuilder.h`) 그 안에서 셰이더를 처음 컴파일하면 변형들의 컴파일(한 건 수백 ms)이 한 줄로 선다 — 셰이더는 백그라운드 로드 워커가 나눠 얻고,
        // 만드는 쪽은 같은 요청에 합류해 남은 것만 기다린다(언리얼도 셰이더 컴파일 작업과 PSO 생성을 나눈다).
        // 결정적 실행은 빌더가 앞단을 작업 풀로 나눠 짓고 기다린다(`MaterialPSOBuilder::createOnCaller`) — 미리 청해도 나눠지는 것이 없다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false || DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            return;
        vector<ShaderCompileDesc> listShader;
        RHIShaderRequest::appendGraphicsStages( _pDevice->getBackendType(), _pDevice->getCapabilities(), desc, listShader );
        ShaderCacheSubsystem& shaderCache = engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>();
        for ( const ShaderCompileDesc& shader : listShader )
        {
            (void)shaderCache.request( shader ); // 결과는 캐시에 남는다 — 실패는 뒤의 PSO 생성이 경로와 함께 알린다
        }
    }

    template <typename TFunction>
    void MaterialPSOVariantManager::forEachSceneMeshPassPSO( TFunction&& fn ) const
    {
        for ( const auto& [passType, passState] : _pCache->getEnginePSOs() )
        {
            const RenderPassTypeInfo& info = RenderPassTypeInfo::find( passType );
            if ( passState._pso._handle == nullptr || info.shouldDrawSceneMeshes() == false )
                continue;
            // 대신 그리는 슬롯은 대신 그리는 패스의 거르기다(변형이 그 패스와 같은 배치를 받는다). 서술이 없으면 표의 거르기다.
            const RenderGraphPassDesc* const pReplacedPass = _pipeline.findReplacedPass( info );
            fn( passState._pso._handle, passType, pReplacedPass != nullptr ? pReplacedPass->_resolvedMaterialFilter : info.getDefaultMaterialFilter() );
        }
        const vector<RenderGraphPassDesc>& listPass = _pipeline.getDesc()._listPass;
        for ( size_t passIndex = 0; passIndex < listPass.size() && passIndex < _listPassPSOOwner.size(); ++passIndex )
        {
            const RenderGraphPassDesc& pass = listPass[passIndex];
            // 앞 패스와 PSO 를 함께 쓰는 패스는 그 패스 차례에 이미 불렀다(같은 변형을 두 번 만들지 않는다).
            if ( ( _listPassPSOOwner[passIndex] == pass._name ) == false || RenderPassTypeInfo::find( pass._type ).shouldDrawSceneMeshes() == false )
                continue;
            RHIPipelineStateHandle pso{ 0 };
            if ( _pCache->tryGetPipelinePassPSO( pass._name, pso ) && pso != nullptr )
                fn( pso, pass._type, pass._resolvedMaterialFilter );
        }
    }

    RenderPSOCache::MaterialPSOEntry MaterialPSOVariantManager::createMaterialPSOVariant( RHIPipelineStateHandle passPSO, const hashed_string& passType,
                                                                                          const GPUShaderPermutation* pPermutation, RenderViewMode viewMode, bool bReverseCulling,
                                                                                          MeshVertexFormat vertexFormat, RHIPipelineStateDesc& outDeferredDesc ) const
    {
        if ( passPSO == nullptr || _pDevice == nullptr )
            return RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr );

        // 패스가 정한 렌더 상태를 통째로 물려받는다. 블렌드, 뎁스, RT 포맷은 패스의 사실이지 머티리얼의 것이 아니다.
        RHIPipelineStateDesc desc{};
        if ( _pCache->tryGetDesc( passPSO, desc ) == false )
        {
            // desc 를 모르는 PSO 다 — 변형을 만들 근거가 없다. 패스 PSO 로 다른 그림을 그리지 않고 이 조합은 그리지 않는다.
            SW_LOG_ERROR_ID( "FramePSOManager.MaterialPSOVariantPass", "Material PSO variant: pass PSO of pass type %# has no recorded desc - these batches are not drawn", passType.c_str() );
            return RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr );
        }

        const RenderPassTypeInfo& passInfo = RenderPassTypeInfo::find( passType );
        bool                      bChanged{ false };
        if ( pPermutation != nullptr )
        {
            // 패스 → 머티리얼 순서로 합친다. 무엇을 덮는지는 패스 종류의 표가 정한다(`RenderStateOverride::Scope`). 값이 같으면 PSO 를 더 만들지 않는다.
            RenderState merged = pPermutation->_renderStateOverride.applyTo( desc._renderState, passInfo.getMaterialStateScope() );
            // 반투명의 기록 칸(속도 · 반응 마스크)은 패스의 블렌드 그대로다 — 머티리얼의 블렌드는 색(슬롯 0)에만 건다.
            if ( passInfo.writesTranslucentHistory() )
            {
                for ( uint32 targetIndex = 1; targetIndex < kMaxColorAttachments; ++targetIndex )
                {
                    merged._arrBlendTarget[targetIndex] = desc._renderState._arrBlendTarget[targetIndex];
                }
            }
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
                    return RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr );
                }
                desc._hullEntryPoint   = string( ShaderStageInfo::find( ShaderStage::Hull )._pEntryPoint );
                desc._domainEntryPoint = string( ShaderStageInfo::find( ShaderStage::Domain )._pEntryPoint );
                desc._topology         = RHIPrimitiveTopology::PatchList3;
                bChanged               = true;
            }
            // 깊이 패스의 PSO 에는 픽셀 스테이지가 없다. 픽셀을 버리는 변형(등장 디더 · 컷오프)은 기본 패스와 같은 픽셀을 버리도록 붙인다(쿠커와 같은 판정).
            // 머티리얼의 셰이더가 패스의 셰이더와 같은 파일이면(외곽선 깊이) 위의 경로 교체가 붙여 주지 않는다.
            const bool bNeedsDepthPixelStage = passInfo.hasMaterialDepthPixelStage( &pPermutation->_listDefine ) || passInfo.needsFadeDitherPixelStage( &pPermutation->_listDefine );
            if ( bNeedsDepthPixelStage && desc._pixelShaderPath.empty() )
            {
                desc._pixelShaderPath = desc._vertexShaderPath;
                if ( desc._pixelEntryPoint.empty() )
                    desc._pixelEntryPoint = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
                bChanged = true;
            }
            // 머티리얼 셰이더로 그리는 배치만 머티리얼 define 을 모두 받는다(패스의 MATERIAL_TEXTURE_COUNT=0 → 머티리얼 칸 수). 패스 셰이더로 그리는 배치는 깊이 패스의 등장 디더뿐이라
            // 머티리얼마다 같은 셰이더를 다시 요청하지 않고, 렌더 상태도 같으면 아래에서 패스 PSO 를 그대로 쓴다 — 쿠커와 같은 함수다.
            if ( passInfo.mergeMaterialDefines( pPermutation->_listDefine, desc._listShaderDefine ) )
                bChanged = true;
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

        // 셰이더 컴파일 · 드라이버 생성은 호출자가 desc 를 받아 빌더 줄에 넣는다(`Pending` 으로 돌려준다). 합치는 쪽이 같은 규칙으로 `Ready` · `Failed` 를 정한다.
        // 동기로 만드는 길은 빌더의 `createOnCaller` 하나다.
        outDeferredDesc = std::move( desc );
        return RenderPSOCache::MaterialPSOEntry::makeBuilding();
    }

    void MaterialPSOVariantManager::ensureMaterialPSOs( uint32 viewModeMask )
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

        // 입력(요청 · 패스 PSO · 저장소 변경 번호)이 앞 올림과 같으면 모든 키가 이미 저장소에 있다 — 키마다 잠금 조회(`beginMaterialPSO`)를 되풀이하지 않는다.
        // 키는 올리기 앞에서 접는다 — 올리는 사이 저장소를 바꾼 쪽(이 올림 자신 · 다른 스레드)의 변경 번호는 다음 프레임 키와 어긋나 한 번 더 올리고 끝난다.
        // 끝에서 접으면 렌더 스레드만 저장소를 쓴다는 전제에 기대, 사이에 낀 쓰기를 놓친 채 건너뛴다.
        collectBatchTableKey( viewModeMask, _listBatchTableKeyScratch );
        if ( _listBatchTableKeyScratch == _listEnsureKey )
        {
            SW_PROFILE_COUNT( "RT.PSO.ensureReused", 1 );
            return;
        }
        _listEnsureKey.swap( _listBatchTableKeyScratch );

        forEachSceneMeshPassPSO( [&]( RHIPipelineStateHandle passPSO, const hashed_string& passType, const MaterialPassFilter& filter )
        {
            const RenderPassTypeInfo&         passInfo         = RenderPassTypeInfo::find( passType );
            const bool                        bTransparentPass = passInfo.usesTransparentBatch();
            const vector<MaterialPSORequest>& listRequest      = bTransparentPass ? listTransparentRequest : listOpaqueRequest;
            const uint32                      passViewModeMask = getPassViewModeMask( passInfo, viewModeMask ); // 패스마다 한 번 — 요청마다 표를 다시 찾지 않는다
            for ( const MaterialPSORequest& request : listRequest )
            {
                ensureRequestMaterialPSOs( passPSO, passType, filter, request, passViewModeMask );
            }
        } );
    }

    void MaterialPSOVariantManager::warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask )
    {
        // 머티리얼이 읽힐 때 그 변형 PSO 를 미리 짓는다(언리얼 5 PSO 프리캐싱 자리). 실행에서 기록한 PSO 번들(언리얼 FShaderPipelineCache · 유니티 GraphicsStateCollection)은 두지 않는다:
        // 키가 머티리얼 · 패스 서술에서 나오므로 기록 없이 같은 집합을 얻고, 드라이버 컴파일은 디스크 블롭(`RHIPipelineCacheFile`)이 다음 실행에 덮는다.
        // 줄은 하나라 호스트가 건 렌더러만 부른다(`FrameRenderer::Dependencies::_pPinnedMaterials`) — 화면 밖 렌더러가 꺼내 가면 주 렌더러가 만들지 못한다.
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
            for ( const bool bAppearanceDither : { false, true } )
            {
                if ( bAppearanceDither && RenderState::supportsFadeDither( entry._blendMode ) == false )
                    continue; // 그 배치는 디더하지 않고 쿠커도 굽지 않는다
                const GPUShaderPermutation permutation = GPUMaterialRegistry::makeShaderPermutation( entry, bAppearanceDither );
                forEachSceneMeshPassPSO( [&]( RHIPipelineStateHandle passPSO, const hashed_string& passType, const MaterialPassFilter& filter )
                {
                    const RenderPassTypeInfo& passInfo = RenderPassTypeInfo::find( passType );
                    if ( passInfo.shouldDrawBatchListOf( &permutation._listDefine ) == false || filter.shouldDraw( &permutation._listDefine ) == false )
                        return;
                    // 기본 변형은 급한 줄에 넣어 먼저 만든다(기동 때 대신 그릴 PSO) — 나머지는 낮은 줄이다.
                    const bool bBase = entry._bBaseVariant && bAppearanceDither == false;
                    forEachViewMode( getPassViewModeMask( passInfo, viewModeMask ), [&]( RenderViewMode viewMode )
                    { ensureMaterialPSOVariant( passPSO, passType, &permutation, permutation._psoHash, false, viewMode, MeshVertexFormat::Packed, bBase ? Priority::High : Priority::Low, bBase ); } );
                } );
            }
        }
        listEntry.clear();
    }

    void MaterialPSOVariantManager::collectMaterialPSORequests( vector_reference<const GPUMeshBatch> listBatch, vector<MaterialPSORequest>& outListRequest, vector<uint32>& outListVariant )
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

    bool MaterialPSOVariantManager::tryGetRequestPermutation( const MaterialPSORequest& request, const GPUShaderPermutation*& pOutPermutation ) const
    {
        pOutPermutation = request._shaderPermutation == kInvalidShaderPermutation ? nullptr : _gpuScene.findShaderPermutation( request._shaderPermutation );
        return request._shaderPermutation == kInvalidShaderPermutation || pOutPermutation != nullptr;
    }

    bool MaterialPSOVariantManager::usesPassPSOAsIs( const MaterialPSORequest& request, RenderViewMode viewMode )
    {
        return request._shaderPermutation == kInvalidShaderPermutation && viewMode == RenderViewMode::Lit && request._bReverseCulling == SW_FALSE &&
               request._vertexFormat == MeshVertexFormat::Packed;
    }

    void MaterialPSOVariantManager::ensureRequestMaterialPSOs( RHIPipelineStateHandle passPSO, const hashed_string& passType, const MaterialPassFilter& filter, const MaterialPSORequest& request,
                                                               uint32 passViewModeMask )
    {
        const bool                  bReverseCulling     = ( request._bReverseCulling != SW_FALSE );
        const GPUShaderPermutation* pRequestPermutation = nullptr;
        if ( tryGetRequestPermutation( request, pRequestPermutation ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "FramePSOManager.PermutationOutsideSnapshot", "Batch shader permutation %# is not in this frame's permutation list - the batch is not drawn",
                                  request._shaderPermutation );
            return;
        }
        // 이 패스가 그리지 않는 배치(외곽선을 켜지 않은 머티리얼)의 변형은 만들지 않는다. 쿠커도 그것을 쿠킹하지 않는다.
        if ( filter.shouldDraw( pRequestPermutation != nullptr ? &pRequestPermutation->_listDefine : nullptr ) == false )
            return;
        // 따로 둔 기본 변형이 없거나(런타임 스위치가 없거나 모두 꺼진 0 번 조합) 기본 변형과 PSO 키가 같으면 이 변형이 곧 기본 변형이다.
        const GPUShaderPermutation* pBase =
            pRequestPermutation != nullptr && pRequestPermutation->_basePermutation != kInvalidShaderPermutation ? _gpuScene.findShaderPermutation( pRequestPermutation->_basePermutation ) : nullptr;
        const bool bOwnBaseVariant = pBase == nullptr || pBase->_psoHash == pRequestPermutation->_psoHash;
        forEachViewMode( passViewModeMask, [&]( RenderViewMode viewMode )
        {
            if ( usesPassPSOAsIs( request, viewMode ) )
                return;
            // 퍼뮤테이션이 없는 배치의 변형은 보기 모드 · 컬 반전 · 정점 형식만 적용한다(키의 퍼뮤테이션 해시 0).
            // 기본 변형은 개발 지연(`IMaterialPSODelayQueue`)에 넣지 않는다. 같은 키가 다른 머티리얼의 기본 변형일 수 있어(PSO 키는 셰이더 · define · 렌더 상태만 본다) 늦추면 그 키로 대신 그릴 배치가 빈다.
            ensureMaterialPSOVariant( passPSO, passType, pRequestPermutation, pRequestPermutation != nullptr ? pRequestPermutation->_psoHash : 0, bReverseCulling, viewMode,
                                      request._vertexFormat, Priority::High, bOwnBaseVariant, &filter );
        } );
    }

    void MaterialPSOVariantManager::ensureBaseMaterialPSOVariant( RHIPipelineStateHandle passPSO, const hashed_string& passType, const MaterialPassFilter& filter, const GPUShaderPermutation& permutation,
                                                                  bool bReverseCulling, RenderViewMode viewMode, MeshVertexFormat vertexFormat )
    {
        // 처음 보는 변형이면 그 기본 변형을 먼저 급한 줄에 넣는다 — 변형보다 먼저 만들어져 그동안 대신 그린다(`resolveBatchPSO`). 부르는 쪽(`ensureMaterialPSOVariant`)이
        // 변형 키를 방금 올린 뒤에만 부르므로 이미 있는 변형은 여기까지 오지 않는다.
        if ( permutation._basePermutation == kInvalidShaderPermutation )
            return;
        const GPUShaderPermutation* pBase = _gpuScene.findShaderPermutation( permutation._basePermutation );
        if ( pBase != nullptr && filter.shouldDraw( &pBase->_listDefine ) )
            ensureMaterialPSOVariant( passPSO, passType, pBase, pBase->_psoHash, bReverseCulling, viewMode, vertexFormat, Priority::High, true );
    }

    void MaterialPSOVariantManager::ensureMaterialPSOVariant( RHIPipelineStateHandle passPSO, const hashed_string& passType, const GPUShaderPermutation* pPermutation,
                                                              uint64 permutationHash, bool bReverseCulling, RenderViewMode viewMode, MeshVertexFormat vertexFormat, Priority priority, bool bBaseVariant,
                                                              const MaterialPassFilter* pBaseFilter )
    {
        // 키를 `Pending` 으로 올린 쪽만 만든다(`beginMaterialPSO`). 셰이더 컴파일이 낄 수 있는 변형은 desc 만 정해 빌더 줄에 넣고(렌더 스레드의 임계 경로에서 뺀다),
        // 결과는 `pollMaterialPSOBuilds` 가 기록 전에 합친다. 드로우 경로는 `Pending` 배치를 이번 프레임만 건너뛴다(`RT.PSO.pendingBatches`).
        const MaterialPSOKey key{ passPSO, permutationHash, viewMode, vertexFormat, static_cast<uint8>( bReverseCulling ? SW_TRUE : SW_FALSE ) };
        SW_PROFILE_COUNT( "RT.PSO.beginMaterialCalls", 1 ); // 키를 묻는 횟수(이미 있는 키는 읽기 잠금만 건다)
        if ( _pCache->beginMaterialPSO( key ) == false )
        {
            // 이미 올린 키다. 다른 쪽이 같은 키를 기본이 아닌 변형으로 먼저 올려 지연 줄에 있으면, 기본 변형으로 묻는 지금 바로 낸다.
            if ( bBaseVariant )
                releaseHeldPSORequest( key );
            return;
        }
        // 키를 처음 올린 변형만 기본 변형을 먼저 급한 줄에 넣는다 — 이미 있는 키는 위 조회 한 번으로 끝낸다.
        if ( pBaseFilter != nullptr && pPermutation != nullptr )
            ensureBaseMaterialPSOVariant( passPSO, passType, *pBaseFilter, *pPermutation, bReverseCulling, viewMode, vertexFormat );
        RHIPipelineStateDesc             deferredDesc{};
        RenderPSOCache::MaterialPSOEntry entry = createMaterialPSOVariant( passPSO, passType, pPermutation, viewMode, bReverseCulling, vertexFormat, deferredDesc );
        if ( entry._state == AsyncLoadState::Pending )
        {
            requestShaders( deferredDesc );
            // 개발 장치(`-gv_psoVariantDelayFrames`)는 기본 변형이 아닌 변형의 생성을 몇 프레임 늦춘다 — 결정적 실행에서도 대신 그리기가 일어나는지 시나리오가 본다.
            const bool bDelayRequested = _pDelay != nullptr && bBaseVariant == false;
            if ( bDelayRequested && _pDelay->tryHold( key, deferredDesc, priority, _pDevice->getFrameNumber() ) )
                return;
            _pCache->requestMaterialPSO( _pDevice, key, std::move( deferredDesc ), priority, getMaterialPSOBuildPlacement() );
            return;
        }
        (void)_pCache->setMaterialPSO( _pDevice, key, std::move( entry ) ); // 만들 근거가 없는 실패는 위에서 알렸다 — 리로드가 맡아 둔 옛 변형이 있으면 저장소가 되돌린다
    }

    bool MaterialPSOVariantManager::usesAsyncMaterialPSOBuilder() const
    {
        // GL 은 컨텍스트가 스레드에 묶여 빌더 스레드에서 만들 수 없다 — 빌더 스레드가 앞단을 짓고 렌더 스레드가 예산 안에서 만든다.
        // 결정적 실행(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)은 빌더 스레드를 쓰지 않는다 — 변형이 언제 준비되느냐가 컴파일 시간(셰이더 캐시가 비었는가)에 달린다.
        return _frameSettings._bPSOAsync != SW_FALSE && DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() == false && _pDevice != nullptr && _pDevice->getCapabilities()._bThreadSafeResourceCreation != SW_FALSE;
    }

    TaskExecutionThread MaterialPSOVariantManager::getMaterialPSOBuildPlacement() const
    {
        return usesAsyncMaterialPSOBuilder() ? TaskExecutionThread::Worker : TaskExecutionThread::CallingThread;
    }

    void MaterialPSOVariantManager::pollMaterialPSOBuilds()
    {
        if ( _pDevice == nullptr )
            return;
        SW_PROFILE_SCOPE( "RT.PSO.pumpBuilds" );
        submitHeldPSORequests();
        // 렌더 스레드가 드라이버 생성을 할 때: `-gv_psoAsync=0` 은 앞단이 선 것 전부(A/B 측정), 그 밖(GL)은 프레임당 시간 예산(선 것이 있으면 최소 하나)이다.
        // 예산은 `EngineConfig::_render`(Config/Engine/EngineConfig.json)가 정본이다 — 0 이면 로드의 범위 검사(Min 1)가 막는다.
        const bool   bBuildAll          = _frameSettings._bPSOAsync == SW_FALSE; // 결정적 실행은 캐시의 `FrameTimeBudget` 이 예산을 무제한으로 바꾼다
        const uint32 budgetMicroseconds = bBuildAll ? 0u : engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._psoBuildBudgetMicroseconds;
        (void)_pCache->pollMaterialPSOBuilds( _pDevice, getMaterialPSOBuildPlacement(), budgetMicroseconds );
    }

    void MaterialPSOVariantManager::finishFrameBuilds()
    {
        if ( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            pollMaterialPSOBuilds();
    }

    void MaterialPSOVariantManager::requestGlobalPSO( const RHIPipelineStateDesc& desc, const uint64 descHash, const utf8* pPurpose )
    {
        requestShaders( desc );
        _pCache->requestGlobalPSO( _pDevice, desc, descHash, pPurpose, getMaterialPSOBuildPlacement() );
    }

    void MaterialPSOVariantManager::submitHeldPSORequests()
    {
        if ( _pDelay == nullptr )
            return;
        vector<IMaterialPSODelayQueue::HeldRequest> listDue;
        _pDelay->takeDue( _pDevice->getFrameNumber(), listDue );
        for ( IMaterialPSODelayQueue::HeldRequest& request : listDue )
        {
            // 그 사이 핫 리로드가 키를 지웠으면 버린다 — 새로 올린 쪽이 따로 만든다.
            if ( _pCache->findMaterialPSO( request._key )._state == AsyncLoadState::Pending )
                _pCache->requestMaterialPSO( _pDevice, request._key, std::move( request._desc ), request._priority, getMaterialPSOBuildPlacement() );
        }
    }

    void MaterialPSOVariantManager::releaseHeldPSORequest( const MaterialPSOKey& key )
    {
        IMaterialPSODelayQueue::HeldRequest request;
        if ( _pDelay != nullptr && _pDelay->tryTake( key, request ) )
            _pCache->requestMaterialPSO( _pDevice, request._key, std::move( request._desc ), Priority::High, getMaterialPSOBuildPlacement() );
    }

    GPUMeshBatchPSO MaterialPSOVariantManager::resolveBatchPSO( RHIPipelineStateHandle passPSO, const MaterialPSORequest& request, RenderViewMode viewMode ) const
    {
        const auto makeBatchPSO = [this]( RHIPipelineStateHandle pso, AsyncLoadState state )
        {
            return GPUMeshBatchPSO{ pso, pso != nullptr ? _pCache->findLayout( pso ) : nullptr, state };
        };
        const GPUShaderPermutation* pPermutation = nullptr;
        if ( tryGetRequestPermutation( request, pPermutation ) == false )
            return makeBatchPSO( nullptr, AsyncLoadState::Failed ); // 목록 밖 번호 — 만드는 쪽이 오류를 남겼다
        // 적용할 것이 하나도 없는 조합이다. 만드는 쪽도 이 키를 만들지 않는다.
        if ( usesPassPSOAsIs( request, viewMode ) )
            return makeBatchPSO( passPSO, AsyncLoadState::Ready );
        const uint64 permutationHash = pPermutation != nullptr ? pPermutation->_psoHash : 0;
        const uint64 fallbackHash    = pPermutation != nullptr ? pPermutation->_fallbackPSOHash : 0;

        // `Ready` 가 아닌 변형(만드는 중 · 실패 · 없음)은 그리지 않는다 — 패스 PSO 로 바꿔 그리면 머티리얼 · 보기 모드가 다른 그림이 된다. ensureMaterialPSOs 가 기록 전에
        // 채우므로 동기 생성에서는 항상 `Ready` 나 `Failed` 이고(`Failed` 는 그때 오류를 남겼다), `Pending` 은 빌더 스레드가 아직 못 끝낸 배치다.
        MaterialPSOKey                  key{ passPSO, permutationHash, viewMode, request._vertexFormat, request._bReverseCulling };
        const RenderPSOCache::PSOLookup found = _pCache->findMaterialPSO( key );
        if ( found._state != AsyncLoadState::Pending )
            return makeBatchPSO( found._pso, found._state );
        // 런타임 스위치로 새 변형이 막 생긴 배치는 빌더가 끝낼 때까지 직전 변형으로 그린다(사라짐 대신 늦은 전환). 직전 변형도 `Ready` 가 아니면 그리지 않는다.
        key._permutationHash                     = fallbackHash;
        const RHIPipelineStateHandle fallbackPSO = fallbackHash != 0 ? _pCache->findMaterialPSO( key )._pso : RHIPipelineStateHandle{ 0 };
        if ( fallbackPSO != nullptr )
        {
            SW_PROFILE_COUNT( "RT.PSO.fallbackVariants", 1 );
            // 상태는 `Pending` 그대로다 — 그려지지만 이 변형의 그림이 아니다(그림자 캐시가 이 그림을 굳히지 않게).
            return makeBatchPSO( fallbackPSO, AsyncLoadState::Pending );
        }
        // 직전 변형이 없으면(첫 기동 · 새 머티리얼) 기본 변형으로 그린다. 기본 변형도 준비 전이면 이번 프레임은 건너뛴다.
        const GPUShaderPermutation* pBase    = pPermutation != nullptr && pPermutation->_basePermutation != kInvalidShaderPermutation ? _gpuScene.findShaderPermutation( pPermutation->_basePermutation ) : nullptr;
        key._permutationHash                 = pBase != nullptr ? pBase->_psoHash : 0;
        const RHIPipelineStateHandle basePSO = pBase != nullptr ? _pCache->findMaterialPSO( key )._pso : RHIPipelineStateHandle{ 0 };
        GPUMeshBatchPSO              result  = makeBatchPSO( basePSO, AsyncLoadState::Pending );
        result._bBaseFallback                = basePSO != nullptr ? SW_TRUE : SW_FALSE;
        return result;
    }

    void MaterialPSOVariantManager::populateBatchPSOTable( uint32 viewModeMask )
    {
        SW_PROFILE_SCOPE( "RT.PSO.batchTable" );
        if ( _pDevice == nullptr )
        {
            _listBatchPSO.clear();
            _listBatchPSORow.clear();
            _listBatchTableKey.clear();
            return;
        }
        // 입력(요청 · 패스 PSO · 저장소 변경 번호)이 앞 프레임과 같으면 칸마다의 잠금 조회 결과도 같다 — 표를 그대로 쓴다. 정상 상태의 대부분 프레임이 여기서 끝난다.
        collectBatchTableKey( viewModeMask, _listBatchTableKeyScratch );
        if ( _listBatchTableKeyScratch == _listBatchTableKey )
        {
            SW_PROFILE_COUNT( "RT.PSO.batchTableReused", 1 );
            return;
        }
        _listBatchTableKey.swap( _listBatchTableKeyScratch );
        _listBatchPSO.clear();
        _listBatchPSORow.clear();
        forEachSceneMeshPassPSO( [&]( RHIPipelineStateHandle passPSO, const hashed_string& passType, const MaterialPassFilter& )
        {
            const RenderPassTypeInfo&         passInfo         = RenderPassTypeInfo::find( passType );
            const bool                        bTransparentPass = passInfo.usesTransparentBatch();
            const bool                        bPassDepthShader = passInfo.isDepthOnly() && passInfo.usesMaterialShader() == false;
            const vector<MaterialPSORequest>& listRequest      = bTransparentPass ? _listTransparentPSORequestScratch : _listOpaquePSORequestScratch;
            forEachViewMode( getPassViewModeMask( passInfo, viewModeMask ), [&]( RenderViewMode viewMode )
            {
                BatchPSORowRange row{};
                row._passPSO           = passPSO;
                row._first             = static_cast<uint32>( _listBatchPSO.size() );
                row._viewMode          = viewMode;
                row._bAppliesViewMode  = passInfo.shouldApplyViewMode() ? SW_TRUE : SW_FALSE;
                row._bTransparentBatch = bTransparentPass ? SW_TRUE : SW_FALSE;
                _listBatchPSORow.push_back( row );
                for ( const MaterialPSORequest& request : listRequest )
                {
                    GPUMeshBatchPSO batchPSO = resolveBatchPSO( passPSO, request, viewMode );
                    // 대신 그리는 변형(직전 · 기본)은 요청과 셰이더가 다를 수 있어 요청의 define 이 아니라 실제로 걸 PSO 로 정한다.
                    batchPSO._bPositionOnly = bPassDepthShader && batchPSO._pso != nullptr && _pCache->hasSameVertexShader( batchPSO._pso, passPSO ) ? SW_TRUE : SW_FALSE;
                    _listBatchPSO.push_back( batchPSO );
                }
            } );
        } );
        SW_PROFILE_COUNT( "RT.PSO.batchTableEntries", _listBatchPSO.size() ); // 칸마다 캐시 공유 잠금 조회가 하나(변형 항목)에 레이아웃 하나 붙는다(`resolveBatchPSO`)
    }

    void MaterialPSOVariantManager::collectBatchTableKey( uint32 viewModeMask, vector<uint64>& outListKey ) const
    {
        outListKey.clear();
        // 저장소가 바뀌면(미리보기 렌더러가 바꿔 끼운다) 변경 번호가 우연히 같아도 다른 표다.
        outListKey.push_back( viewModeMask );
        outListKey.push_back( static_cast<uint64>( reinterpret_cast<uintptr_t>( _pCache ) ) );
        outListKey.push_back( _pCache->getGeneration() );
        forEachSceneMeshPassPSO( [&]( RHIPipelineStateHandle passPSO, const hashed_string& passType, const MaterialPassFilter& )
        {
            outListKey.push_back( passPSO.getPacked() );
            outListKey.push_back( passType.getIndex() ); // 종류 이름의 intern 번호(프로세스 안의 키라 저장하지 않는다)
        } );
        // 요청의 퍼뮤테이션 번호는 이번 스냅샷 목록의 번호라 같은 번호가 다른 해시를 가리킬 수 있다 — 표가 읽는 해시 셋을 함께 접는다(`resolveBatchPSO`).
        const auto appendRequests = [&]( const vector<MaterialPSORequest>& listRequest )
        {
            outListKey.push_back( listRequest.size() );
            for ( const MaterialPSORequest& request : listRequest )
            {
                const GPUShaderPermutation* pPermutation = nullptr;
                const bool                  bFound       = tryGetRequestPermutation( request, pPermutation );
                const GPUShaderPermutation* pBase =
                    pPermutation != nullptr && pPermutation->_basePermutation != kInvalidShaderPermutation ? _gpuScene.findShaderPermutation( pPermutation->_basePermutation ) : nullptr;
                outListKey.push_back( ( static_cast<uint64>( request._shaderPermutation ) << 16 ) | ( static_cast<uint64>( request._vertexFormat ) << 8 ) | ( request._bReverseCulling != SW_FALSE ? 2u : 0u ) |
                                      ( bFound ? 1u : 0u ) );
                outListKey.push_back( pPermutation != nullptr ? pPermutation->_psoHash : 0 );
                outListKey.push_back( pPermutation != nullptr ? pPermutation->_fallbackPSOHash : 0 );
                outListKey.push_back( pBase != nullptr ? pBase->_psoHash : 0 );
            }
        };
        appendRequests( _listOpaquePSORequestScratch );
        appendRequests( _listTransparentPSORequestScratch );
    }

    bool MaterialPSOVariantManager::tryGetBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& pOutPSO,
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
            pOutPSO                           = _listBatchPSO.data() + row._first;
            outListVariant                    = span<const uint32>( listVariant.data(), listVariant.size() );
            return true;
        }
        return false;
    }

    uint32 MaterialPSOVariantManager::getPassViewModeMask( const RenderPassTypeInfo& passInfo, uint32 viewModeMask )
    {
        // 보기 모드를 적용하지 않는 패스(그림자 · 깊이)는 모드마다 같은 PSO 다 — Lit 한 벌만 둔다(모드를 키에 섞으면 같은 PSO 를 또 만들고, 머티리얼 없는 배치는 찾는 키가 없어 그려지지 않았다).
        return passInfo.shouldApplyViewMode() ? viewModeMask : EnumUtil::bit<uint32>( RenderViewMode::Lit );
    }
} // namespace sw
