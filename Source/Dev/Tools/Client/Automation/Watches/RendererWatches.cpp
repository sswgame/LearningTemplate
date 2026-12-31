/**
 * @file RendererWatches.cpp
 * @brief 주 렌더러가 올린 값의 자동화 감시 값입니다: 자동 렌더 배율 · 뷰 사각형 · 풀, 2 단계 HZB 가림, PSO 대신 그리기, 패스 빼기, 대기 LUT 굽기, 컬링 통계,
 *        추가 뷰 수집(`RenderView.*`), 볼륨 안개(`Render.FogVolumeState`), GPU 시간(`GPU.FrameMs`), GPU 메시 입자(`VFX.GPUMesh*`), 상자 안 입자 수(`VFX.ParticlesInBox`).
 * @details 시나리오 · 통합 측정만 읽는 값이라 렌더러 TU 가 아니라 이 파일에 둔다. 값은 렌더 스레드 · 패킷 빌더가 원자값으로 올린 것이다(`FrameWatchValues` ·
 *          `RenderPacketViewSetup`). 감시 값만 읽는 칸은 getter 없이 `PrivateField` 로 읽는다. 렌더러가 없는 실행(서버 · 테스트)에는 값이 없다. 정착 조건 블록은 `RenderStabilityWatches.cpp` 에 있다.
 */
#include "pch.h"

#include "Core/Math/MatrixMath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Client/Render/GPUTimingRow.h"
#include "Dev/Tools/Client/Render/RenderDebugRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketBuilder.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameFog.h"
#include "Engine/Rendering/Renderer/Frame/View/RealtimeReflectionCapture.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUMeshReadback.h"
#include "Engine/Rendering/Renderer/VFX/VFXParticleReadback.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일이 읽는 비공개 멤버입니다(`PrivateField`). */
        template <typename TName>
        constexpr UnboundPrivateField kRendererWatchField{};
        template <>
        constexpr PrivateField<&FrameRenderer::_state> kRendererWatchField<struct State>{};
        template <>
        constexpr PrivateField<&PassVisibilityReadback::_frustumOverrideFrames> kRendererWatchField<struct FrustumOverrideFrames>{};
        template <>
        constexpr PrivateField<&PassVisibilityReadback::_hiddenDrawnFrames> kRendererWatchField<struct HiddenDrawnFrames>{};
        template <>
        constexpr PrivateField<&RenderPacketViewSetup::_lastAutoRenderScale> kRendererWatchField<struct LastAutoRenderScale>{};
        template <>
        constexpr PrivateField<&RenderPacketViewSetup::_lastDrawnViewCount> kRendererWatchField<struct LastDrawnViewCount>{};
        template <>
        constexpr PrivateField<&RenderPacketViewSetup::_lastHiddenViewCount> kRendererWatchField<struct LastHiddenViewCount>{};
        template <>
        constexpr PrivateField<&RenderPacketViewSetup::_lastOverflowViewCount> kRendererWatchField<struct LastOverflowViewCount>{};
        template <>
        constexpr PrivateField<&RenderPacketViewSetup::_reflectionCapture> kRendererWatchField<struct ReflectionCapture>{};

        struct RendererWatchesInternal
        {
            /** @brief 주 렌더러가 올린 진단 값 하나(`FrameWatchValues` 의 칸 @p kValue)를 읽습니다. */
            template <auto kValue>
            [[nodiscard]] static bool tryGetPublished( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                outValue = AutomationWatchUtil::toWatchNumber( pSubsystem->getFrameRenderer().getWatchValues().*kValue );
                return true;
            }

            [[nodiscard]] static bool tryGetWaterRippleSteps( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                outValue = AutomationWatchUtil::toWatchNumber( kRendererWatchField<State>.read( pSubsystem->getFrameRenderer() )._waterRipple.getStepCount() );
                return true;
            }

            /** @brief 주 렌더러의 패킷 빌더 뷰 설정이 지난 수집에서 남긴 값 하나(`RenderPacketViewSetup` 의 멤버 @p kField)를 읽습니다. */
            template <auto kField>
            [[nodiscard]] static bool tryGetPacketValue( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                outValue = AutomationWatchUtil::toWatchNumber( kField->read( pSubsystem->getPacketBuilder().getViewSetup() ) );
                return true;
            }

            /** @brief 감시 값 `Render.RealtimeReflectionUpdates` 입니다 — 실시간 반사 프로브의 데이터를 갈아 끼운 누계다. 켠 프로브가 한 번도 없었으면 0 이다. */
            [[nodiscard]] static bool tryGetRealtimeReflectionUpdates( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                const unique_ptr<RealtimeReflectionCapture>& capture = kRendererWatchField<ReflectionCapture>.read( pSubsystem->getPacketBuilder().getViewSetup() );
                outValue                                             = capture != nullptr ? static_cast<float64>( capture->getUpdateCount() ) : 0.0;
                return true;
            }

            /** @brief 감시 값 `GPU.NanCheckActive` 입니다. */
            [[nodiscard]] static bool tryGetNanCheckActive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                outValue                                            = pRegistry != nullptr && pRegistry->isNanCheckActive() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `GPU.NanPixelCount` 입니다. 감시가 꺼져 있으면 값이 없다(0 을 주면 깨끗하다고 읽힌다). */
            [[nodiscard]] static bool tryGetNanPixelCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pRegistry == nullptr || pRegistry->isNanCheckActive() == false )
                    return false;
                outValue = static_cast<float64>( pRegistry->getNanTexelCount() );
                return true;
            }

            /** @brief 패스 빼기 판정의 누계 하나(`PassVisibilityReadback` 의 멤버 @p kField)를 읽습니다. */
            template <auto kField>
            [[nodiscard]] static bool tryGetPassVisibility( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                outValue = AutomationWatchUtil::toWatchNumber( kField->read( pSubsystem->getFrameRenderer().getPassVisibility() ) );
                return true;
            }

            /** @brief 주 시점 컬링 통계 하나를 읽습니다. 읽을 때마다 빠진 수 나누기를 요청한다(렌더 디버거와 같은 길 — 요청한 동안만 컬링이 센다). 아직 값이 없으면 false 다. */
            template <typename TRead>
            [[nodiscard]] static bool tryGetCullStats( float64& outValue, TRead read )
            {
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                const PassVisibilityReadback& visibility = pSubsystem->getFrameRenderer().getPassVisibility();
                visibility.requestCullReasons();
                const RenderCullStats stats = visibility.getCullStats();
                if ( stats._bValid == SW_FALSE || stats._bCullReasonsValid == SW_FALSE )
                    return false;
                outValue = static_cast<float64>( read( stats ) );
                return true;
            }

            [[nodiscard]] static bool tryGetCullFrustumCulled( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetCullStats( outValue, []( const RenderCullStats& stats )
                { return stats._frustumCulled; } );
            }

            [[nodiscard]] static bool tryGetCullOccluded( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetCullStats( outValue, []( const RenderCullStats& stats )
                { return stats._occluded; } );
            }

            [[nodiscard]] static bool tryGetMeshletsCulled( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetCullStats( outValue, []( const RenderCullStats& stats )
                { return stats._meshletCulled; } );
            }

            [[nodiscard]] static bool tryGetCullReasonGap( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                // 후보 - 그린 수 - (절두체 밖 + 가림). LOD 크로스페이드 · GPU 메시 입자 빈 칸이 없으면 0 이다.
                return tryGetCullStats( outValue, []( const RenderCullStats& stats )
                {
                    return static_cast<int64>( stats._candidateInstances ) - static_cast<int64>( stats._visibleInstances ) - static_cast<int64>( stats._frustumCulled ) -
                           static_cast<int64>( stats._occluded );
                } );
            }

            /** @brief 컬링한 시점 수입니다(장면 + 그림자). 세는 값이라 빠진 수처럼 읽을 때 요청하고, 아직 되읽지 않았으면 false 다. */
            [[nodiscard]] static bool tryGetCulledViews( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return false;
                const PassVisibilityReadback& visibility = pSubsystem->getFrameRenderer().getPassVisibility();
                visibility.requestCullReasons();
                vector<RenderViewCullStats> listView;
                visibility.copyViewCullStats( listView );
                outValue = static_cast<float64>( listView.size() );
                return listView.empty() == false;
            }

            [[nodiscard]] static bool tryGetFogVolumeState( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
            {
                outValue.setEnum( FrameFog::getLastMainVolumeState() );
                return true;
            }

            /** @brief `GPUPassTimeline` 이 프로파일러에 넣은 프레임 GPU 시간입니다. 프로파일러 계측이 꺼져 있으면 타임스탬프를 쓰지 않아 0 이다(`gpu.timings on` 이 켠다). */
            [[nodiscard]] static bool tryGetGPUFrameMilliseconds( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const FrameProfilerSubsystem* const pProfiler = engine::EngineScopeUtil::findSubsystem<FrameProfilerSubsystem>();
                return pProfiler != nullptr && GPUTimingRow::tryGetFrameMilliseconds( *pProfiler, outValue );
            }

            /**
             * @brief 주 렌더러의 GPU 메시 입자 되읽기입니다. 렌더러가 없거나 사본이 아직 없으면 nullptr 입니다.
             * @details 값은 렌더 스레드가 프레임 끝에 GPU 에서 되읽어 원자값으로 낸 것이다(`VFXGPUMeshReadback`) — 몇 프레임 늦다.
             */
            [[nodiscard]] static const VFXGPUMeshReadback* findMeshReadback()
            {
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return nullptr;
                const VFXGPUMeshReadback& readback = kRendererWatchField<State>.read( pSubsystem->getFrameRenderer() )._vfxMeshReadback;
                return readback.hasValue() ? &readback : nullptr;
            }

            /** @brief 같은 되읽기의 산 입자 · 그린 인스턴스 수입니다. 되읽기가 없으면 false 입니다. */
            [[nodiscard]] static bool tryReadMeshCounts( float64& outAlive, float64& outDrawn )
            {
                const VFXGPUMeshReadback* const pReadback = findMeshReadback();
                if ( pReadback == nullptr )
                    return false;
                uint32 alive = 0;
                uint32 drawn = 0;
                pReadback->readCounts( alive, drawn );
                outAlive = static_cast<float64>( alive );
                outDrawn = static_cast<float64>( drawn );
                return true;
            }

            [[nodiscard]] static bool tryGetMeshEmitters( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXGPUMeshReadback* const pReadback = findMeshReadback();
                if ( pReadback == nullptr )
                    return false;
                outValue = static_cast<float64>( pReadback->getEmitterCount() );
                return true;
            }

            [[nodiscard]] static bool tryGetMeshAlive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                float64 drawn = 0.0;
                return tryReadMeshCounts( outValue, drawn );
            }

            [[nodiscard]] static bool tryGetMeshDrawn( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                float64 alive = 0.0;
                return tryReadMeshCounts( alive, outValue );
            }

            [[nodiscard]] static bool tryGetMeshDrawnOverAlive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                float64 alive = 0.0;
                float64 drawn = 0.0;
                if ( tryReadMeshCounts( alive, drawn ) == false )
                    return false;
                outValue = drawn - alive;
                return true;
            }

            /**
             * @brief 감시 값 `VFX.ParticlesInBox` 입니다. 대상 효과의 살아 있는 입자 가운데 월드 상자 key("최소 x y z 최대 x y z") 안에 있는 수입니다.
             * @details 입자는 GPU 에만 있어 물은 재생을 되읽는다(`VFXParticleReadback` — 몇 프레임 늦다). 첫 사본이 오기 전에는 false 다. 재생하지 않는 방출기는 0 이다.
             */
            [[nodiscard]] static bool tryGetParticlesInBox( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const VFXComponent* const pEffect = query.findTargetComponent<VFXComponent>( outValue );
                if ( pEffect == nullptr )
                    return false;
                float32 arrBound[6]{};
                if ( StringUtil::parseExactFloats( query._key, " ", arrBound, SW_COUNT_OF( arrBound ) ) == false )
                {
                    outValue.setText( "key must be 'minX minY minZ maxX maxY maxZ'" );
                    return false;
                }
                const FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                {
                    outValue.setText( "no renderer" );
                    return false;
                }
                const VFXParticleReadback& readback = kRendererWatchField<State>.read( pSubsystem->getFrameRenderer() )._vfxParticleReadback;
                vector<GPUParticle>        listParticle;
                uint32                     count  = 0;
                bool                       bReady = true; // 모든 방출기를 한 번에 물어야 되읽기가 함께 시작한다
                for ( uint32 emitterIndex = 0; emitterIndex < pEffect->getEmitterCount(); ++emitterIndex )
                {
                    const VFXGPUEmitterRequest* const pRequest = pEffect->findEmitterGPURequest( emitterIndex );
                    if ( pRequest == nullptr )
                        continue;
                    if ( readback.tryCopyParticles( pRequest->_pRunToken, listParticle ) == false )
                    {
                        bReady = false;
                        continue;
                    }
                    const float4x4 world = pEffect->getEmitterWorldMatrix( emitterIndex );
                    for ( const GPUParticle& particle : listParticle )
                    {
                        const float3 position = float3::transform( float3{ particle._positionSize._x, particle._positionSize._y, particle._positionSize._z }, world );
                        const bool   bAbove   = position._x >= arrBound[0] && position._y >= arrBound[1] && position._z >= arrBound[2];
                        const bool   bBelow   = position._x <= arrBound[3] && position._y <= arrBound[4] && position._z <= arrBound[5];
                        count += bAbove && bBelow ? 1u : 0u;
                    }
                }
                if ( bReady == false )
                {
                    outValue.setText( "no particle readback yet" );
                    return false;
                }
                outValue.setNumber( count );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( renderPSOBaseFallbackBatches, "Render.PSOBaseFallbackBatches",
                         "Batch groups drawn last frame with the base material variant while their own PSO was still building (0 = every batch drew its own variant)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_psoBaseFallbackBatches>, Render );
    SW_AUTOMATION_WATCH( renderPSOBaseFallbackBatchesTotal, "Render.PSOBaseFallbackBatchesTotal", "Batch groups drawn with the base material variant since start (cumulative)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_psoBaseFallbackBatchesTotal>, Render );
    SW_AUTOMATION_WATCH( renderVisibilitySkippedPasses, "Render.VisibilitySkippedPasses",
                         "Main view passes left out last frame because the batches they need (refraction, distortion) were not seen on screen within EngineConfig _render._passVisibilityHoldFrames",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_visibilitySkippedPasses>, Render );
    SW_AUTOMATION_WATCH( renderUnreadCulledPasses, "Render.UnreadCulledPasses", "Main view passes left out last frame because no running pass read their output",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_unreadCulledPasses>, Render );
    SW_AUTOMATION_WATCH( renderSkyLUTBakedPasses, "Render.SkyLUTBakedPasses",
                         "Atmosphere LUT passes the main view baked last frame (0..4; 0 while the atmosphere, sun and camera stay the same)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_skyLUTBakedPasses>, Render );
    SW_AUTOMATION_WATCH( renderCloudFarBakes, "Render.CloudFarBakes",
                         "Distant cloud map bakes by the main view so far (flat while the clouds, lights and quantized wind stay the same; 0 while gv_cloudFarBake is off)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_cloudFarBakes>, Render );
    SW_AUTOMATION_WATCH( renderCullFrustumCulled, "Render.CullFrustumCulled", "Main view instances the GPU cull dropped as outside the frustum (read back a few frames late; reading asks the cull to count)",
                         &RendererWatchesInternal::tryGetCullFrustumCulled, Render );
    SW_AUTOMATION_WATCH( renderCullOccluded, "Render.CullOccluded", "Main view instances the GPU cull dropped as occluded by the HZB (final test of two-phase occlusion)",
                         &RendererWatchesInternal::tryGetCullOccluded, Render );
    SW_AUTOMATION_WATCH( renderCullReasonGap, "Render.CullReasonGap",
                         "Candidates minus drawn minus (frustum + occluded) for the main view cull - 0 when no LOD crossfade or empty GPU mesh particle slot is in the scene",
                         &RendererWatchesInternal::tryGetCullReasonGap, Render );
    SW_AUTOMATION_WATCH( renderCulledViews, "Render.CulledViews", "Views the GPU cull counted in the last read back frame: scene views, their shadow volumes, cascades and local shadow tiles",
                         &RendererWatchesInternal::tryGetCulledViews, Render );
    SW_AUTOMATION_WATCH( renderVisibilityFrustumOverrides, "Render.VisibilityFrustumOverrides",
                         "Frames since start where the readback still called a batch type hidden but a batch of it overlapped the main view frustum, so its passes ran (cumulative)",
                         &RendererWatchesInternal::tryGetPassVisibility<&kRendererWatchField<FrustumOverrideFrames>>, Render );
    SW_AUTOMATION_WATCH( renderVisibilityHiddenDrawnFrames, "Render.VisibilityHiddenDrawnFrames",
                         "Frames since start where the GPU drew a batch type whose passes were left out that frame (cumulative, must stay 0)",
                         &RendererWatchesInternal::tryGetPassVisibility<&kRendererWatchField<HiddenDrawnFrames>>, Render );
    SW_AUTOMATION_WATCH( renderAutoRenderScale, "Render.AutoRenderScale", "Auto render scale applied to the main view last frame (1 = off; gv_autoRenderScaleForce pins it)",
                         &RendererWatchesInternal::tryGetPacketValue<&kRendererWatchField<LastAutoRenderScale>>, Render );
    SW_AUTOMATION_WATCH( renderViewRectWidth, "Render.ViewRectWidth", "Width (px) of the rectangle the main view drew inside its pool last frame",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_viewRectWidth>, Render );
    SW_AUTOMATION_WATCH( renderViewRectHeight, "Render.ViewRectHeight", "Height (px) of the rectangle the main view drew inside its pool last frame",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_viewRectHeight>, Render );
    SW_AUTOMATION_WATCH( renderViewPoolWidth, "Render.ViewPoolWidth", "Width (px) of the main view attachment pool last frame (an auto scale step must not change it)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_viewPoolWidth>, Render );
    SW_AUTOMATION_WATCH( renderViewTransientRebuildCount, "Render.ViewTransientRebuildCount", "Times the main view attachment pool was rebuilt since start (an auto scale step must not add one)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_viewTransientRebuildCount>, Render );
    SW_AUTOMATION_WATCH( renderOcclusionTilesBuilt, "Render.OcclusionTilesBuilt", "1 when the main view built occlusion tiles last frame (stays on below auto scale 1)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_occlusionTilesBuilt>, Render );
    SW_AUTOMATION_WATCH( renderOcclusionTwoPhase, "Render.OcclusionTwoPhase",
                         "1 when two-phase HZB occlusion was usable last frame (occlusion on, EngineConfig _render._occlusionCulling, pipeline with a LateOcclusion pass, culling and multi-draw-indirect backend)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_occlusionTwoPhase>, Render );
    SW_AUTOMATION_WATCH( renderOcclusionLatePhase, "Render.OcclusionLatePhase", "1 when the main view recorded the two-phase late occlusion cull last frame (after the depth prepass)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_occlusionLatePhase>, Render );
    SW_AUTOMATION_WATCH( renderMeshletDraws, "Render.MeshletDraws", "Main view indirect draws issued from meshlet cull arguments last frame, one per batch per pass (0 = off, unsupported backend or no eligible mesh)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_meshletDraws>, Render );
    SW_AUTOMATION_WATCH( renderMeshletShadowDraws, "Render.MeshletShadowDraws", "Shadow cascade indirect draws issued from meshlet cull arguments last frame (0 = no sun cascades, off or unsupported)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_meshletShadowDraws>, Render );
    SW_AUTOMATION_WATCH( renderVirtualShadowPages, "Render.VirtualShadowPages", "Virtual shadow map pages resident in the pool last frame (0 = gv_virtualShadowMap off, unsupported backend or no shadow-casting sun)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_virtualShadowPages>, Render );
    SW_AUTOMATION_WATCH( renderVirtualShadowPagesDrawn, "Render.VirtualShadowPagesDrawn", "Virtual shadow map pages drawn last frame (settles to 0 while the camera and static casters stay still)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_virtualShadowPagesDrawn>, Render );
    SW_AUTOMATION_WATCH( renderStrandHairStrands, "Render.StrandHairStrands", "Hair strands simulated and drawn last frame (0 = gv_strandHair off, no groom or no compute)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_strandHairStrands>, Render );
    SW_AUTOMATION_WATCH( renderStrandHairShadowDraws, "Render.StrandHairShadowDraws", "Shadow tiles the hair strands were drawn into last frame (0 = no shadow-casting light, no groom or gv_strandHair off)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_strandHairShadowDraws>, Render );
    SW_AUTOMATION_WATCH( renderWaterRippleSources, "Render.WaterRippleSources", "Water wake sources that pressed the ripple layer last frame (0 = nothing moving on water, gv_waterRipple off or no compute)",
                         &RendererWatchesInternal::tryGetPublished<&FrameWatchValues::_waterRippleSources>, Render );
    SW_AUTOMATION_WATCH( renderWaterRippleSteps, "Render.WaterRippleSteps", "Water ripple simulation steps dispatched since start (cumulative)",
                         &RendererWatchesInternal::tryGetWaterRippleSteps, Render );
    SW_AUTOMATION_WATCH( renderMeshletsCulled, "Render.MeshletsCulled", "Main view (instance, meshlet) pairs the meshlet cull dropped (read back a few frames late; reading asks the cull to count)",
                         &RendererWatchesInternal::tryGetMeshletsCulled, Render );
    SW_AUTOMATION_WATCH( renderViewOverflowCount, "RenderView.OverflowCount", "Extra views that got no view slot last frame (more cameras than EngineConfig _render._maxExtraViewCount)",
                         &RendererWatchesInternal::tryGetPacketValue<&kRendererWatchField<LastOverflowViewCount>>, DrawnFrame );
    SW_AUTOMATION_WATCH( renderViewHiddenCount, "RenderView.HiddenCount", "Extra views the visibility test rested last frame (monitor off screen, behind a wall or too small)",
                         &RendererWatchesInternal::tryGetPacketValue<&kRendererWatchField<LastHiddenViewCount>>, Render );
    SW_AUTOMATION_WATCH( gpuNanCheckActive, "GPU.NanCheckActive", "1 when the GPU NaN check runs (-gv_nanCheck=1 on a backend with compute)", &RendererWatchesInternal::tryGetNanCheckActive, Render );
    SW_AUTOMATION_WATCH( gpuNanPixelCount, "GPU.NanPixelCount", "NaN and Inf texels found in pass outputs so far (read back a few frames late, no value while the check is off)",
                         &RendererWatchesInternal::tryGetNanPixelCount, Render );
    SW_AUTOMATION_WATCH( renderViewDrawnCount, "RenderView.DrawnCount", "Extra views drawn last frame after update rates and the budget (gv_renderViewBudget, gv_renderViewMegapixelBudget)",
                         &RendererWatchesInternal::tryGetPacketValue<&kRendererWatchField<LastDrawnViewCount>>, Render );
    SW_AUTOMATION_WALL_WATCH( renderRealtimeReflectionUpdates, "Render.RealtimeReflectionUpdates", "Times a realtime reflection probe got newly captured data since the renderer started",
                              &RendererWatchesInternal::tryGetRealtimeReflectionUpdates, nullptr, Render );
    SW_AUTOMATION_WATCH( renderFogVolumeState, "Render.FogVolumeState", "FogVolumeState name of the main view volumetric fog last frame (Active when it ran)", &RendererWatchesInternal::tryGetFogVolumeState,
                         Render );
    SW_AUTOMATION_WATCH( gpuFrameMs, "GPU.FrameMs", "GPU time of the last measured frame in milliseconds (0 while the profiler is off - gpu.timings on)", &RendererWatchesInternal::tryGetGPUFrameMilliseconds,
                         Render );
    SW_AUTOMATION_WATCH( vfxGPUMeshEmitters, "VFX.GPUMeshEmitters", "GPU mesh emitters counted by the last GPU readback (frames late; no value before the first readback)",
                         &RendererWatchesInternal::tryGetMeshEmitters, Render );
    SW_AUTOMATION_WATCH( vfxGPUMeshAlive, "VFX.GPUMeshAlive", "Live particles of the GPU mesh emitters in the last GPU readback (the simulation's alive count)", &RendererWatchesInternal::tryGetMeshAlive,
                         Render );
    SW_AUTOMATION_WATCH( vfxGPUMeshDrawn, "VFX.GPUMeshDrawn", "Instances the main view drew for the GPU mesh emitters' batches in the last GPU readback (culled indirect instance count)",
                         &RendererWatchesInternal::tryGetMeshDrawn, Render );
    SW_AUTOMATION_WATCH( vfxGPUMeshDrawnOverAlive, "VFX.GPUMeshDrawnOverAlive", "Drawn minus alive from the same GPU readback - above 0 means dead slots were drawn",
                         &RendererWatchesInternal::tryGetMeshDrawnOverAlive, Render );
    SW_AUTOMATION_QUERY_WATCH( vfxParticlesInBox, "VFX.ParticlesInBox",
                               "Live particles of the target's effect inside the world box key 'minX minY minZ maxX maxY maxZ' (read back from the GPU a few frames late; no value before the first readback)",
                               &RendererWatchesInternal::tryGetParticlesInBox, true, true, Render );
} // namespace sw
