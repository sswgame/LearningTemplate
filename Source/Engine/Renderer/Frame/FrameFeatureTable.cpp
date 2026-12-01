#include "pch.h"

#include "Core/Foundation/EnumUtil.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIConstants.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Graphics/Texture/TextureLayerBakeRequest.h"
#include "Engine/Renderer/Frame/FrameRenderer.h"
#include "Engine/Renderer/Frame/View/FrameViewTarget.h"

namespace sw
{
    namespace FrameFeatureTableInternal
    {
        /**
         * @enum FrameFeature
         * @brief 렌더러 기능 표의 한 줄입니다. 값은 차례 의존(`Row::_afterMask`)의 비트 번호다. 부르는 차례는 표(`kArrRow`)의 줄 차례다.
         */
        enum class FrameFeature : uint8
        {
            LightBuffer,
            RainOcclusion,
            VolumetricFog,
            RealtimeProbes,
            LensFlare,
            DecalBuffer,
            LightCookieAtlas,
            PathTextures,
            PostProcessMaterials,
            ShadowCache,
            ShadowTileViews,
            DeferredTileLighting,
            TextureLayerBake,
            Canvas,
            Particles,
            Count
        };

        // 표(`kArrRow`)의 초기식에서 부르므로 표를 든 형식 밖에 둔다 — 형식 안의 constexpr 함수는 형식이 끝나기 전에 상수식에 쓸 수 없다.
        constexpr uint32 computeFeatureBit( FrameFeature feature )
        {
            return EnumUtil::bit<uint32>( feature );
        }
    } // namespace FrameFeatureTableInternal

    /**
     * @struct FrameRenderer::FeatureHooks
     * @brief 렌더러 기능마다의 단계 훅 표입니다. 기능은 단계(`FrameFeaturePhase`)마다 함수 하나를 걸고, 렌더러는 단계마다 표를 차례대로 돈다(`FrameRenderer::runFeaturePhase`).
     * @details 언리얼 `FSceneViewExtension` 목록처럼 기능이 같은 단계 계약을 걸고 렌더러는 목록을 돌 뿐이다. 차례 의존은 줄의 `_afterMask` 로 드러내고, 의존이 앞 줄에 있는지 ·
     *          기능마다 줄이 하나인지를 컴파일 때 본다(`isOrderValid` — runFeaturePhase 의 static_assert). 렌더러의 private 칸을 읽으므로 렌더러의 안쪽 형식이다.
     */
    struct FrameRenderer::FeatureHooks
    {
        using FrameFeature = FrameFeatureTableInternal::FrameFeature;
        using DeviceFn     = void ( * )( FrameRenderer& renderer, IRHIDevice& device );
        using WarmFn       = void ( * )( FrameRenderer& renderer, vector<RHIPipelineStateDesc>& inoutListDesc );
        using UploadFn     = void ( * )( FrameRenderer& renderer, const RHIUploadPhase& phase ); ///< 프레임 단계(그래프 앞) — 업로드 토큰을 받는다
        using ReleaseFn    = void ( * )( FrameRenderer& renderer, IRHIDevice* pDevice );

        /** @brief 기능 하나의 단계 훅입니다. 걸지 않은 단계는 nullptr 이다. */
        struct Row
        {
            FrameFeature _feature;
            uint32       _afterMask; ///< 이 기능보다 앞에 돌아야 하는 기능(`computeFeatureBit`)의 합 — 앞 줄이어야 한다
            DeviceFn     _pCreateDeviceResources;
            WarmFn       _pCollectWarmPSODescs;
            UploadFn     _pBeginRenderFrame;
            UploadFn     _pPreRenderFrame;
            ReleaseFn    _pReleaseDeviceResources;
            ReleaseFn    _pDiscardHistory; ///< 프레임을 넘어 쌓는 시간 누적을 버린다. 누적이 없는 기능은 nullptr
        };

        // --- 라이트 버퍼 · 볼륨 안개 · 실시간 프로브: 프로브는 라이트 버퍼(프로브 버퍼의 UAV)가 올라간 뒤에 갖춘다 ---
        // 라이트 버퍼는 뷰가 정해진 뒤에 올린다 — 뷰마다 라이트 그리드가 붙는다(주 시점과 이번 프레임에 그리는 추가 뷰).
        static void beginLightBuffer( FrameRenderer& renderer, const RHIUploadPhase& phase ) { renderer.updateLightBuffer( phase ); }
        static void releaseLightBuffer( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._lightBuffer.release( pDevice ); }
        static void releaseRainOcclusion( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._rainOcclusion.release( pDevice ); }
        // 볼륨 안개는 froxel 패스 둘(뷰 그래프)이 그린다. 켤지는 패스 고르기(`prepareViewPassSceneState`)가, 지역 볼륨 버퍼는 주 시점 뷰-투영이 정해진 뒤(`uploadLocalFogVolumes`)가 올린다.
        static void releaseVolumetricFog( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._localFogVolumeBuffer.release( pDevice ); }
        static void beginRealtimeProbes( FrameRenderer& renderer, const RHIUploadPhase& phase ) { renderer.prepareRealtimeProbes( phase ); }
        static void releaseRealtimeProbes( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._probeUpdater.release( pDevice ); }
        static void discardRealtimeProbeHistory( FrameRenderer& renderer, IRHIDevice* /*pDevice*/ ) { renderer._state._probeUpdater.discardHistory(); }

        // --- 디바이스 자원만 쥔 기능 ---
        static void releaseLensFlare( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._lensFlare.release( pDevice ); }
        static void releaseDecalBuffer( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._decalBuffer.release( pDevice ); }
        static void releasePathTextures( FrameRenderer& renderer, IRHIDevice* /*pDevice*/ ) { renderer._state._pathTextures.release(); }
        static void releasePostProcessMaterials( FrameRenderer& renderer, IRHIDevice* /*pDevice*/ ) { renderer._postProcessMaterials.release(); }
        static void releaseShadowCache( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._shadowCache.releaseLayer( pDevice ); }
        // 그림자 타일 표: 뷰마다의 캐스케이드가 정해진 뒤(뷰 준비) 올린다. 그림자 패스가 타일을 한 묶음으로 그릴 때 정점 셰이더가 읽는다(`FrameRecorder::drawShadowTiles`).
        static void beginShadowTileViews( FrameRenderer& renderer, const RHIUploadPhase& phase )
        {
            FrameRenderState& state = renderer._state;
            FrameShadowData::collectLocalTileViews( state._frameShadow._listLocalTile, state._listShadowTileView );
            for ( const unique_ptr<FrameViewTarget>& pView : state._listView )
            {
                pView->_cascadeTileView = FrameShadowData::appendCascadeTileViews( pView->_shadow, state._listShadowTileView );
            }
            constexpr RHIBufferUsage kReadUsage = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource;
            constexpr uint32         kStride    = static_cast<uint32>( sizeof( float4x4 ) );
            const uint32             count      = static_cast<uint32>( state._listShadowTileView.size() );
            const bool               bUploaded  = state._shadowTileViews.ensureCapacity( &phase.getDevice(), kStride, count, kReadUsage, true, false, nullptr ) &&
                                   state._shadowTileViews.upload( phase, state._listShadowTileView.data(), count * kStride ) == RHISubmitResult::Accepted;
            // 못 올린 프레임은 표 없이 타일마다 따로 그린다(그림은 같다).
            if ( bUploaded == false )
                state._listShadowTileView.clear();
        }
        static void releaseShadowTileViews( FrameRenderer& renderer, IRHIDevice* pDevice )
        {
            renderer._state._shadowTileViews.release( pDevice );
            renderer._state._listShadowTileView.clear();
        }

        // --- PSO 서술을 든 기능 ---
        static void warmLightCookieAtlas( FrameRenderer& /*renderer*/, vector<RHIPipelineStateDesc>& inoutListDesc )
        {
            // 아틀라스 포맷은 셰이더 바이트코드에 들지 않는다(RT 수만 든다, `RHIShaderRequest::resolveGraphics`). 그래서 아틀라스와 같은 RGBA8 로 데운다.
            inoutListDesc.push_back( LightCookieAtlas::makeCellPSODesc( engine::getSubsystem<EngineDefaultAssets>()._shaderFullscreenBlit.get(), RHIFormat::R8G8B8A8_UNORM ) );
        }
        static void releaseLightCookieAtlas( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._cookieAtlas.release( pDevice ); }
        static void createDeferredTileLighting( FrameRenderer& renderer, IRHIDevice& device ) { renderer._state._deferredTilePSOs.create( renderer._psoManager, renderer._pipelineResource, device ); }
        static void warmTextureLayerBake( FrameRenderer& /*renderer*/, vector<RHIPipelineStateDesc>& inoutListDesc )
        {
            inoutListDesc.push_back( TextureLayerBakeRequest::makePSODesc( engine::getSubsystem<EngineDefaultAssets>()._shaderLayerBake.get(), constant::render::kOffscreenColorFormat ) );
        }
        static void preRenderCanvas( FrameRenderer& renderer, const RHIUploadPhase& phase )
        {
            // 캔버스의 아틀라스 텍스처, 사각형 버퍼, 렌더 텍스처 대상을 기록 전에 갖춘다(Canvas 패스와 대상 그리기는 그리기만 한다).
            renderer._state._canvasRenderer.prepareFrame( phase, renderer._state._canvasFrame, renderer._psoManager.getCache() );
        }
        // 캔버스 거울은 남고 디바이스 자원만 놓는다 — 다음 프레임의 preRenderCanvas 가 다시 올린다.
        static void releaseCanvas( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._canvasRenderer.release( pDevice ); }
        static void warmParticles( FrameRenderer& renderer, vector<RHIPipelineStateDesc>& inoutListDesc )
        {
            // 입자 PSO 는 투명 패스 PSO 의 서술 위에 짓는다 — 투명 패스가 없는 파이프라인은 데울 것이 없다.
            RHIPipelineStateDesc transparentDesc{};
            if ( renderer._psoManager.findDesc( renderer._psoManager.getEnginePSO( RenderPassKind::Transparent ), transparentDesc ) )
                inoutListDesc.push_back( VFXParticleRenderer::makePSODesc( transparentDesc, engine::getSubsystem<EngineDefaultAssets>()._shaderParticle.get() ) );
        }
        static void preRenderParticles( FrameRenderer& renderer, const RHIUploadPhase& phase )
        {
            // 입자 버퍼 · 입자 텍스처 · 입자 PSO 를 기록 전에 갖춘다(투명 패스는 그리기만 한다).
            FrameRenderState& state = renderer._state;
            state._particleRenderer.ensurePSO( renderer._psoManager, state._gpuScene.getParticleBatches().empty() == false );
            state._particleRenderer.prepareFrame( phase, state._gpuScene.getParticleBatches(), vector_reference<const uint32>( state._gpuScene.getParticleOrder() ), state._gpuScene.getVFXMeshEmitters(),
                                                  vector_reference<const VFXGPUParticleSortJob>( state._gpuScene.getGPUParticleSortJobs() ), state._gpuScene.getGPUParticleOrderCount(),
                                                  renderer._passExecutor.getFramePassRecorder().makeVFXSimulationInput() );
        }
        static void releaseParticles( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._particleRenderer.release( pDevice ); }

        // clang-format off
        static constexpr Row kArrRow[] = {
            { FrameFeature::LightBuffer,          0,                                  nullptr,                    nullptr,              &beginLightBuffer,    nullptr,             &releaseLightBuffer, nullptr },
            { FrameFeature::RainOcclusion,        0,                                  nullptr,                    nullptr,              nullptr,              nullptr,             &releaseRainOcclusion, nullptr },
            { FrameFeature::VolumetricFog,        0,                                  nullptr,                    nullptr,              nullptr,              nullptr,             &releaseVolumetricFog, nullptr },
            { FrameFeature::RealtimeProbes,       FrameFeatureTableInternal::computeFeatureBit( FrameFeature::LightBuffer ), nullptr,                    nullptr,              &beginRealtimeProbes, nullptr,             &releaseRealtimeProbes, &discardRealtimeProbeHistory },
            { FrameFeature::LensFlare,            0,                                  nullptr,                    nullptr,              nullptr,              nullptr,             &releaseLensFlare, nullptr },
            { FrameFeature::DecalBuffer,          0,                                  nullptr,                    nullptr,              nullptr,              nullptr,             &releaseDecalBuffer, nullptr },
            { FrameFeature::LightCookieAtlas,     0,                                  nullptr,                    &warmLightCookieAtlas, nullptr,             nullptr,             &releaseLightCookieAtlas, nullptr },
            { FrameFeature::PathTextures,         0,                                  nullptr,                    nullptr,              nullptr,              nullptr,             &releasePathTextures, nullptr },
            { FrameFeature::PostProcessMaterials, 0,                                  nullptr,                    nullptr,              nullptr,              nullptr,             &releasePostProcessMaterials, nullptr },
            { FrameFeature::ShadowCache,          0,                                  nullptr,                    nullptr,              nullptr,              nullptr,             &releaseShadowCache, nullptr },
            { FrameFeature::ShadowTileViews,      0,                                  nullptr,                    nullptr,              &beginShadowTileViews, nullptr,            &releaseShadowTileViews, nullptr },
            { FrameFeature::DeferredTileLighting, 0,                                  &createDeferredTileLighting, nullptr,             nullptr,              nullptr,             nullptr, nullptr },
            { FrameFeature::TextureLayerBake,     0,                                  nullptr,                    &warmTextureLayerBake, nullptr,             nullptr,             nullptr, nullptr },
            { FrameFeature::Canvas,               0,                                  nullptr,                    nullptr,              nullptr,              &preRenderCanvas,    &releaseCanvas, nullptr },
            { FrameFeature::Particles,            0,                                  nullptr,                    &warmParticles,       nullptr,              &preRenderParticles, &releaseParticles, nullptr },
        };
        // clang-format on

        /** @brief 기능마다 줄이 정확히 하나이고, 줄의 차례 의존이 모두 앞 줄이면 true 입니다(줄 차례가 단계마다 부르는 차례다). */
        static constexpr bool isOrderValid()
        {
            constexpr uint32 kRowCount = static_cast<uint32>( sizeof( kArrRow ) / sizeof( kArrRow[0] ) );
            if ( kRowCount != static_cast<uint32>( FrameFeature::Count ) )
                return false;
            uint32 earlierMask = 0;
            for ( const Row& row : kArrRow )
            {
                const uint32 bit = FrameFeatureTableInternal::computeFeatureBit( row._feature );
                if ( ( earlierMask & bit ) != 0 || ( row._afterMask & ~earlierMask ) != 0 )
                    return false;
                earlierMask |= bit;
            }
            return true;
        }
    };

    void FrameRenderer::runFeaturePhase( FrameFeaturePhase phase, IRHIDevice* pDevice )
    {
        static_assert( FeatureHooks::isOrderValid(), "렌더러 기능 표는 기능마다 한 줄이고, 차례 의존(_afterMask)은 앞 줄이어야 한다" );
        if ( phase == FrameFeaturePhase::ReleaseDeviceResources || phase == FrameFeaturePhase::DiscardHistory )
        {
            for ( const FeatureHooks::Row& row : FeatureHooks::kArrRow )
            {
                const FeatureHooks::ReleaseFn pHook = phase == FrameFeaturePhase::DiscardHistory ? row._pDiscardHistory : row._pReleaseDeviceResources;
                if ( pHook != nullptr )
                    pHook( *this, pDevice );
            }
            return;
        }
        if ( pDevice == nullptr )
            return;
        if ( phase == FrameFeaturePhase::CollectWarmPSODescs )
        {
            // 처음 그리는 프레임에 만드는 PSO 의 셰이더를 한 묶음으로 데운다 — 그 프레임에는 드라이버 생성만 남는다.
            vector<RHIPipelineStateDesc> listWarm;
            for ( const FeatureHooks::Row& row : FeatureHooks::kArrRow )
            {
                if ( row._pCollectWarmPSODescs != nullptr )
                    row._pCollectWarmPSODescs( *this, listWarm );
            }
            _psoManager.warmGraphicsShaders( listWarm );
            return;
        }
        // 프레임 단계는 업로드 토큰을 받는 쪽(`runFrameFeaturePhase`)이다. 여기 오면 부른 쪽의 결함이다.
        SW_ASSERT( phase == FrameFeaturePhase::CreateDeviceResources );
        for ( const FeatureHooks::Row& row : FeatureHooks::kArrRow )
        {
            if ( row._pCreateDeviceResources != nullptr )
                row._pCreateDeviceResources( *this, *pDevice );
        }
    }

    void FrameRenderer::runFrameFeaturePhase( FrameFeaturePhase phase, const RHIUploadPhase& uploadPhase )
    {
        SW_ASSERT( phase == FrameFeaturePhase::BeginRenderFrame || phase == FrameFeaturePhase::PreRenderFrame );
        for ( const FeatureHooks::Row& row : FeatureHooks::kArrRow )
        {
            const FeatureHooks::UploadFn pHook = phase == FrameFeaturePhase::BeginRenderFrame ? row._pBeginRenderFrame : row._pPreRenderFrame;
            if ( pHook != nullptr )
                pHook( *this, uploadPhase );
        }
    }
} // namespace sw
