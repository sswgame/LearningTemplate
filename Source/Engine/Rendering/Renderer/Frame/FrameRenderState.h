/**
 * @file FrameRenderState.h
 * @brief 한 프레임을 셋업하는 쪽(`FrameRenderer`)과 기록하는 쪽(`FrameRecorder`)이 함께 보는 프레임 데이터입니다 — GPUScene, 그래프, 뷰, 라이트 · 그림자 · 하늘, 엔진 상수 링, 정점 변형, 캔버스 · 입자.
 * @details 셋업(기록 전)이 채우고 기록은 읽는다. 기록 중에 바뀌는 것은 뷰의 시간 기록(`_previousViewProj`)과 링의 커서뿐이고, 둘 다 패스 하나가 자기 뷰 · 슬롯만 만진다.
 *          소유는 렌더러가 하고 패스 실행은 참조로 받는다. 언리얼 `FSceneRenderer` 가 `FViewInfo` 목록과 장면 데이터를 들고, 패스(RDG 람다)가 그것을 잡아 읽는 나눔과 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Frustum.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUMessageChannel.h"
#include "Engine/Rendering/Graphics/Material/MaterialGlobals.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Canvas/CanvasRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameMeshDeformState.h"
#include "Engine/Rendering/Renderer/Frame/FramePassContext.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantRing.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FrameRainOcclusion.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FrameVirtualShadow.h"
#include "Engine/Rendering/Renderer/Frame/Resource/PathTextureSet.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUFrameTimer.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUPassTimeline.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Frame/View/PassVisibilityReadback.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphAliasPlan.h"
#include "Engine/Rendering/Renderer/Hair/StrandHairRenderer.h"
#include "Engine/Rendering/Renderer/Lighting/DeferredTileLightingPSOTable.h"
#include "Engine/Rendering/Renderer/Lighting/FrameShadowData.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/Rendering/Renderer/Lighting/LensFlareSpriteBuffer.h"
#include "Engine/Rendering/Renderer/Lighting/LightCookieAtlas.h"
#include "Engine/Rendering/Renderer/Lighting/RealtimeProbeUpdater.h"
#include "Engine/Rendering/Renderer/Lighting/ShadowCache.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUMeshReadback.h"
#include "Engine/Rendering/Renderer/VFX/VFXParticleRenderer.h"
#include "Engine/Rendering/Renderer/Water/WaterRippleRenderer.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/System/Config/OcclusionCullingSettings.h"
#include "Engine/World/Environment/Fog/LocalFogVolumeComponent.h"
#include "Engine/World/Environment/Sky/SkyGradient.h"
#include "Engine/World/Environment/Surface/SurfaceDeformBinding.h"
#include "Engine/World/Physics/Smoke/SmokeHole.h"

#include "shared/sky/local_fog_volume_data.hlsli"
#include "shared/surface/decal_data.hlsli"

namespace sw
{
    class FrameProfilerSubsystem;
    class FrameSkipSubsystem;
    class GPUPixelInspectorSubsystem;
    class MaterialCache;
    class RenderDebugRegistrySubsystem;
    class RenderExtensionRegistrySubsystem;
    class RenderTargetRegistrySubsystem;
    class TaskSubsystem;

    /**
     * @brief 이번 프레임의 하늘을 셰이더 상수 모양으로 둔 것입니다(`g_SkyZenith` · `g_SkyHorizon` · `g_SkyGround`, 배치는 `SkyGradient` 머리 주석).
     * @details 씬에 하늘이 없으면 `FrameRenderState::_bHasFrameSky` 가 0 이고 스카이 패스가 그리지 않는다 — 배경은 SceneColor 클리어 색이다(기본 하늘로 대신 칠하지 않는다).
     */
    struct FrameSkyState
    {
        float4 _zenithExponent{};  ///< rgb 천정 색, w 지평선 지수
        float4 _horizon{};         ///< rgb 지평선 색
        float4 _groundIntensity{}; ///< rgb 땅 색, w 세기
        // 대기 산란 모드(`SkyMode::Atmosphere`)와 구름 층의 상수다. 배치는 `SkyAtmosphere` · `SkyClouds` 머리 주석과 sky.hlsl 머리 주석.
        float4            _atmosphereRayleigh{}; ///< rgb 레일리 산란 계수(1/km), w 대기 모드면 1 · 그러데이션이면 0
        float4            _atmosphereMie{};      ///< x 미 산란 계수(1/km), y 미 규모 높이(km), z 미 이방성, w 해 복사휘도 배율(해 색에 곱한다)
        float4            _atmosphereGeometry{}; ///< x 행성 반지름(km), y 대기 두께(km), z 눈 고도(km), w 해 원반 각 반지름(라디안)
        float4            _cloudShape{};         ///< x 덮는 비율, y 층 고도(km), z 노이즈 배율(1/km), w 최대 불투명도
        float4            _cloudWind{};          ///< xy 바람 방향 단위 벡터(xz 평면), z 바람 속도(km/s), w 경계 부드러움
        float4            _cloudColor{};         ///< rgb 구름 색, w 구름의 종류(`SkyCloudMode` 값)
        float4            _cloudVolume{};        ///< x 볼륨 층 두께(km), y 소멸 계수(1/km), z 기록 비율(뷰의 기록이 있을 때), w 걸음 수
        float4            _cloudSun{};           ///< rgb 구름이 받는 해 복사휘도의 배율(대기 모드는 투과율 × 해 배율, 그 밖은 1), w 산란 옥타브 수
        float4            _cloudAmbient{};       ///< rgb 구름이 받는 하늘빛(위 반구 평균의 등방 산란 몫), w 층 바닥에서 가리는 비율
        float4            _cloudGround{};        ///< rgb 땅에서 반사해 올라오는 빛(등방 산란 몫), w 산란 옥타브마다 이어지는 몫
        SkyLightConstants _skyLight{};           ///< 스카이 라이트의 프로브 버퍼 자리와 확산 SH9(`LightProbeElementBuilder::getSkyLight`)
    };

    /**
     * @class RenderFrameClock
     * @brief 렌더러 시간의 유일한 원천입니다. LOD 전환 진행량과 시간으로 구동하는 컴퓨트(인스턴스 회전 · 모프)가 이 시계 하나를 본다.
     * @details 결정적 실행(`DeterministicRunPolicy::getFixedFrameDelta` > 0)은 그린 프레임마다 그 시간만큼, 아니면 벽시계 간격만큼 나아간다(언리얼 FApp::UseFixedTimeStep 이
     *          실시간도 묶는 자리). 렌더러가 벽시계를 따로 읽으면 고정 시간을 한쪽만 따라, 사진 프레임의 디더 단계 · 회전 각이 실행마다 달라진다.
     *          누적 시간에서 각을 매번 새로 계산한다(각을 프레임마다 누적하면 간격의 흔들림이 쌓인다).
     *          Core `FrameClock`(게임 루프)과 합치지 않는다. 그쪽은 델타를 최대값으로 자르고 고정 스텝으로 쪼개 게임 틱마다 한 번 돌지만, 이쪽은 그린 프레임마다 한 번 돌고 누적을 자르지 않는다.
     */
    class RenderFrameClock
    {
    public:
        /** @brief 그리는 프레임마다 한 번 부릅니다. @p fixedFrameSeconds 가 0 보다 크면 벽시계 대신 그 값이 이번 간격이다. 벽시계의 첫 간격은 0 이다. */
        void advance( float32 fixedFrameSeconds )
        {
            const MonotonicNanoseconds now          = MonotonicClock::now();
            const float64              wallSeconds  = _previousTime.has_value() ? ( now - *_previousTime ).toSeconds() : 0.0;
            const float64              frameSeconds = fixedFrameSeconds > 0.0f ? static_cast<float64>( fixedFrameSeconds ) : wallSeconds;
            _previousTime                           = now;
            _frameSeconds                           = static_cast<float32>( frameSeconds );
            _elapsedSeconds += frameSeconds;
        }
        /** @brief 이번 프레임의 간격(초)입니다. */
        float32 getFrameSeconds() const { return _frameSeconds; }
        /** @brief 첫 `advance` 부터 센 누적 시간(초)입니다. */
        float64 getElapsedSeconds() const { return _elapsedSeconds; }

    private:
        optional<MonotonicNanoseconds> _previousTime{}; ///< 지난 `advance` 의 벽시계(비었으면 아직 없다)
        float64                        _elapsedSeconds{ 0.0 };
        float32                        _frameSeconds{ 0.0f };
    };

    /**
     * @struct FrameRenderState
     * @brief 렌더러와 패스 실행이 함께 보는 프레임 데이터입니다. 렌더 스레드만 만집니다.
     * @details 행동(셋업 순서 · 기록)은 두 쪽이 가지고 이 형식은 데이터와 그 데이터에서 바로 나오는 조회만 둔다.
     */
    struct FrameRenderState
    {
        /**
         * @brief 이번 프레임의 주 광원 값입니다(`g_KeyLightDirIntensity` · `g_KeyLightColor`). 패킷이 값을 실어 오면 그 값을, 아니면 빛 없음을 씁니다.
         * @details 방향, 색, 세기, 앰비언트는 씬의 주 광원에서 온다. 기본값은 "주 광원 없음" 이다. 세기와 색과 앰비언트가 0 이라 그 씬은 어둡게 그려진다.
         *          방향은 단위 벡터로 둔다. 셰이더가 정규화하기 때문이다(water.hlsl 반사).
         */
        struct LightState
        {
            float4 _dirIntensity{ 0.0f, -1.0f, 0.0f, 0.0f };
            float4 _colorAmbient{ 0.0f, 0.0f, 0.0f, 0.0f };
        };

        /**
         * @struct Dependencies
         * @brief 주 렌더러만 하는 일의 상대입니다 — 호스트(`FrameRendererSubsystem`)가 엔진 서비스로 채워 `FrameRenderer::linkDependencies` 로 넘긴다.
         * @details 화면 밖 씬 렌더러(`OffscreenSceneRenderers`) · 도구 · 테스트의 렌더러는 비어 있다. 예전에는 렌더러가 스스로 전역에서 찾고 역할 표시 깃발로
         *          다섯 곳을 갈랐다 — 표시를 빠뜨린 자리(트랜지언트를 놓을 때 렌더 타깃 목록 비우기)는 화면 밖 렌더러가 내려갈 때 주 렌더러의 목록을 지웠다.
         */
        struct Dependencies
        {
            FrameProfilerSubsystem*           _pProfiler{ nullptr };        ///< 패스별 GPU 시간 보고(타임스탬프 슬롯은 디바이스에 하나 — 렌더러 하나만 계측한다)
            RenderExtensionRegistrySubsystem* _pExtensions{ nullptr };      ///< 모듈 렌더 확장(주 파이프라인에 붙는다)
            RenderTargetRegistrySubsystem*    _pRenderTargets{ nullptr };   ///< 렌더 타깃 패널의 목록(주 시점의 첨부)
            MaterialCache*                    _pPinnedMaterials{ nullptr }; ///< 고정 머티리얼의 PSO 미리 만들기 줄(줄은 하나 — 렌더러 하나만 꺼낸다)
            const GPUPixelInspectorSubsystem* _pPixelInspector{ nullptr };  ///< 개발 명령 `gpu.inspect` · `gpu.thread` · `gpu.vertex` · `gpu.primitive` · `gpu.show` 의 선택(주 화면의 픽셀 — 미리보기 · 캡처는 고르지 않는다)
            FrameSkipSubsystem*               _pSimulationOnly{ nullptr };  ///< 건너뛴 프레임의 따라잡기 보고(번호는 주 패킷이 싣는다)
            RenderDebugRegistrySubsystem*     _pRenderDebug{ nullptr };     ///< 렌더링 런타임 디버그 우편함(프레임 디버거 · 통계 · 그래프 사본 · 버퍼 보기 — 주 시점만)
        };

        /**
         * @brief 이번 프레임의 렌더 설정 사본입니다(게임 스레드가 뜬 `RenderFramePacket::_settings`). 렌더러 · 패스 실행 · 기록 워커는 전역 변수 대신 이것을 읽는다.
         * @details 패킷을 받을 때(`FrameRenderer::executePacket`) 바뀌고 기록 중에는 그대로라 한 프레임의 패스가 모두 같은 값을 본다. 기동 · 화면 밖 렌더러는 기동 때 받은 사본이다.
         */
        RenderFrameSettings _settings{};
        /// @brief 가림 판정 설정(엔진 설정 `_render._occlusionCulling`)입니다. 게임 스레드가 엔진 설정에서 꺼내 렌더러 초기화에 넘긴다 — 화면 밖 렌더러는 주 렌더러의 사본이다.
        OcclusionCullingSettings _occlusionConfig{};
        GPUScene                 _gpuScene{};
        /** @brief 파이프라인 XML 의 `_listPass` 로 만든 뷰 그래프입니다. 뷰마다 다시 돈다. 렌더러가 다시 만들고(`selectPipeline`) 패스 실행이 콜백을 묶고 돌립니다. */
        RenderGraph _graph{};
        /** @brief 파이프라인 XML 의 `_listFramePass` 로 만든 프레임 그래프입니다. 프레임에 한 번, 뷰 그래프보다 먼저 돈다(`FrameRecorder::recordFrameGraph`). */
        RenderGraph _frameGraph{};
        /// @brief 주 렌더러만 하는 일의 상대입니다(`FrameRenderer::linkDependencies`). 셋업과 기록이 이것 하나를 본다. 화면 밖 렌더러는 비어 있다.
        Dependencies _host{};
        /**
         * @brief 뷰 그래프의 트랜지언트 앨리어싱 계획입니다(레벨 수명이 겹치지 않고 서술이 같은 첨부가 텍스처 하나를 나눈다 — `RenderGraphAliasPlan::make`).
         * @details 콜백을 묶을 때(`FrameRecorder::registerPassCallbacks`) 세우고 세대를 올린다. 뷰 풀은 세대가 다르면 다시 만든다(`FrameViewResources::updateViewTransients`).
         *          파이프라인을 다시 읽으면 비우고 세대를 올린다 — 새 파이프라인의 첫 프레임은 앨리어싱 없이 만든다.
         */
        RenderGraphAliasPlan _transientAliasPlan{};
        uint32               _transientAliasGeneration{ 0 };
        /// @brief 뷰 목록에서 주 시점의 자리이자 첫 추가 뷰의 자리입니다.
        static constexpr size_t kMainViewIndex       = 0;
        static constexpr size_t kFirstExtraViewIndex = 1;
        /**
         * @brief 이번 프레임의 뷰들입니다. 0 번이 주 시점(늘 있고 주소가 바뀌지 않는다 — 협력 객체가 쥔다)이고 나머지는 추가 뷰(카메라 id 순서가 아니라 처음 본 순서)입니다.
         * @details 뷰마다 자기 풀 · 히스토리 · 컬링 입력(행렬, 절두체, 상수 버퍼) · 컬링 슬롯을 가진다(언리얼 `FSceneViewFamily::Views` 처럼 주 시점도 목록의 한 원소다).
         *          주의: 이 값들을 뷰 밖 멤버로 흩어 두면 "이 값은 어느 뷰 것인가" 를 사람이 기억해야 하고, 주 시점과 추가 뷰를 따로 도는 코드가 한쪽만 고쳐진다.
         */
        vector<unique_ptr<FrameViewTarget>> _listView = makeMainViewList();
        /**
         * @brief 주 시점 방향광 캐스케이드마다의 그림자 컬링 입력(절두체 · 자기 컬링 상수 버퍼)입니다. 앞 `_cascadeCullCount` 개만 씁니다.
         * @details 컬링 슬롯은 추가 뷰 슬롯 뒤에 붙는다(`_cascadeCullSlotBase` + 캐스케이드 번호). 추가 뷰(CCTV · PiP)는 작은 장면이라 합친 칸 하나를 그대로 쓴다.
         */
        RenderView _arrCascadeCullInput[shaderslot::kShadowCascadeMax]{};
        uint32     _cascadeCullSlotBase{ 0 }; ///< 캐스케이드 컬링 슬롯의 첫 번호
        uint32     _cascadeCullCount{ 0 };    ///< 이번 프레임 캐스케이드 컬링 슬롯 수. 0 이면 합친 칸(`_shadowCullSlot`) 하나로 모든 타일을 거른다
        /**
         * @brief 점광 · 스폿 그림자 타일(점광은 큐브 면)마다의 그림자 컬링 입력입니다(감사 RN-5 — 합친 칸은 방향광 볼륨까지 덮는다).
         * @details 슬롯은 캐스케이드 슬롯 뒤에 붙는다(`_localShadowCullSlotBase` + 타일 번호). 타일 번호는 `FrameShadowData::_listLocalTile` 의 번호(빛 우선순위 순서)이고
         *          앞 `_localShadowCullCount` 개 타일만 자기 슬롯을 가진다(상한 `RenderSettings::_shadowLocalCullSlotLimit`). 나머지는 합친 칸이다.
         *          목록은 줄이지 않는다 — 슬롯 수가 바뀌면 GPU 장면을 통째로 다시 올리므로 빛이 들고 나도 칸 수를 지킨다.
         */
        vector<RenderView>            _listLocalShadowCullInput{};
        uint32                        _localShadowCullSlotBase{ 0 }; ///< 점광 · 스폿 컬링 슬롯의 첫 번호
        uint32                        _localShadowCullCount{ 0 };    ///< 이번 프레임에 자기 컬링 슬롯을 가진 타일 수
        vector<GPUSortStep>           _listScratchSortStage{};       ///< 뷰마다의 다단 정렬 단계(`FramePassRecorder::dispatchMultiPassSort`, 프레임 그래프 패스 하나가 부른다). 용량이 남는다
        vector<GPUCullSlotVisibility> _listScratchCullSlot{};        ///< 슬롯마다의 패스 · 레이어를 모으는 칸(`FrameRenderer::assignCullSlotVisibility` → `GPUScene::setCullSlots`). 프레임마다 다시 채워 용량이 남는다
        /**
         * @brief 프레임 단위 패스 상태입니다. 직렬 경로에서 쓰며 병렬 패스의 시드가 됩니다.
         * @details 병렬 기록에서는 패스마다 이것을 복사해 각자의 커맨드 리스트와 상수 버퍼를 붙인다.
         */
        FramePassContext _frameContext{};
        /// @brief 주 시점의 패스 시드입니다. 추가 뷰는 이것에서 출발해 자기 값(뷰 행렬, 플래그, 컬링 슬롯)만 덮어씁니다. 프레임마다 대입하므로 용량이 남습니다.
        FramePassContext _mainSeedScratch{};
        /// @brief 패스와 드로우별 상수 버퍼 슬롯 링입니다. 병렬 기록에서 드로우마다 하나씩 가져갑니다.
        EngineConstantRing _engineCbRing{};
        /// @brief 정점 변형(인스턴스 애니메이션, 모프, 스킨, VAT) 컴퓨트의 상수 버퍼, 풀, 스크래치, 시계입니다.
        FrameMeshDeformState _deform{};
        /// @brief 씬 라이트 구조 버퍼입니다. RT 가 소유하며 포워드와 디퍼드가 같은 버퍼를 읽습니다.
        GPULightBuffer _lightBuffer{};
        /**
         * @brief 이번 프레임의 그림자 배치(아틀라스 칸 · 주 시점 캐스케이드 · 점광 · 스폿 타일)입니다.
         * @details 패킷 경로는 패킷과 맞바꾸기로 받고, 씬 직접 경로는 여기에 바로 채운다. 기록 중에는 읽기만 한다.
         */
        FrameShadowData _frameShadow{};
        /// @brief 서 있는 점광 · 스폿의 그림자 캐시(규칙 · 캐시 층)입니다. `FrameRenderer::applyFrameShadow` 가 프레임마다 정하고 그림자 패스가 그린다(`_settings._bShadowCache`).
        ShadowCache _shadowCache{};
        /// @brief 이번 프레임 실시간 프로브 갱신 요청입니다(패킷 경로도 여기에 받는다). 기록은 읽기만 합니다.
        vector<RealtimeProbeRequest> _listFrameRealtimeProbe{};
        RealtimeProbeUpdater         _probeUpdater{}; ///< 실시간 프로브 갱신의 버퍼와 컴퓨트 기록(`FrameRenderer::prepareRealtimeProbes` · `dispatchRealtimeProbes`(RealtimeProbePassExecutor.cpp))
        /// @brief 이번 프레임 렌즈 플레어를 단 빛들입니다(패킷 경로가 받는다). 기록은 읽기만 합니다.
        vector<LensFlareRequest> _listFrameLensFlare{};
        /** @brief 이번 프레임의 데칼입니다(패킷 `_listDecal` — 그리는 차례). 셋업(`FrameRenderer::prepareFrameDecals`)이 텍스처를 풀어 `_listFrameDecalDraw` 를 만든다. */
        vector<DecalDrawData> _listFrameDecal{};
        /**
         * @brief 데칼 구조 버퍼(decal.hlsl `g_SwDecals`)의 원소 하나입니다. 칸은 셰이더와 함께 컴파일하는 `DecalData`(decal_data.hlsli) 하나에 적고 여기서는 물려받는다.
         * @details 텍스처 번호는 네이티브 bindless 면 SRV 번호, 에뮬(DX11 · GL · WebGPU)이면 머티리얼 텍스처 칸 순번(0 · 1 — 그리기의 `_arrTextureSRV` 를 그 칸에 건다)이다(MaterialTexture::sampleIndex 와 같은 뜻).
         *          별칭이 아니라 물려받는 까닭은 C++ 만 쓰는 판정(`overlaps`)이 붙어서다.
         */
        struct GPUDecal : shadermath::DecalData
        {
            /** @brief 상자(-0.5..0.5 × `_world`)가 @p frustum 과 겹치면 true 입니다(상자를 감싼 월드 AABB 로 본다 — 보수적). 밖이면 그 뷰에서 덮는 픽셀이 없다. */
            bool overlaps( const Frustum& frustum ) const
            {
                const float3 center{ _world._41, _world._42, _world._43 };
                const float3 extent{ 0.5f * ( MathUtil::abs( _world._11 ) + MathUtil::abs( _world._21 ) + MathUtil::abs( _world._31 ) ),
                                     0.5f * ( MathUtil::abs( _world._12 ) + MathUtil::abs( _world._22 ) + MathUtil::abs( _world._32 ) ),
                                     0.5f * ( MathUtil::abs( _world._13 ) + MathUtil::abs( _world._23 ) + MathUtil::abs( _world._33 ) ) };
                return frustum.overlapsBox( center - extent, center + extent );
            }
            /** @brief @p listFrustum(이번 프레임에 그리는 뷰들) 가운데 하나라도 `overlaps` 면 true 입니다. 어느 뷰에도 닿지 않는 데칼은 올리지도 그리지도 않는다(`FrameRenderer::prepareFrameDecals`). */
            bool overlapsAny( const vector<Frustum>& listFrustum ) const
            {
                for ( const Frustum& frustum : listFrustum )
                {
                    if ( overlaps( frustum ) )
                        return true;
                }
                return false;
            }
        };
        static_assert( sizeof( GPUDecal ) == sizeof( shadermath::DecalData ), "GPUDecal 은 칸을 더하지 않는다 — 칸은 decal_data.hlsli 에 적는다" );
        /**
         * @brief 이번 프레임에 그릴 데칼 하나입니다. 값은 데칼 구조 버퍼(`_decalBuffer`)의 같은 번호 원소이고, Decal 패스가 텍스처가 같은 이웃끼리 인스턴스 그리기 하나로 그린다
         *        (`executeDecalPass`(DecalPassExecutor.cpp) — 네이티브 bindless 는 모두 하나).
         * @details `_arrTextureSRV` 는 에뮬 백엔드가 머티리얼 텍스처 칸에 거는 SRV 이고, 네이티브 bindless 는 검사에만 쓴다.
         *          렌더 레이어는 데칼 쪽에서 거른다(유니티 URP 데칼 프로젝터가 카메라 cullingMask 로 빠지는 자리). 받는 쪽 거르기(언리얼 bReceivesDecals)는 G버퍼에 칸이 없어 아직 없다.
         */
        struct FrameDecalDraw
        {
            GPUDecal           _element{};
            RHITextureSRVIndex _arrTextureSRV[shaderslot::kMaterialTextureCount]{}; ///< 기본값이 무효 번호다
            uint32             _renderLayerMask{ 1u };                              ///< 데칼의 렌더 레이어(`DecalDrawData::_renderLayerMask`). 뷰의 레이어와 겹쳐야 그 뷰에 그린다

            /** @brief 뷰 레이어 @p viewLayerMask(`RenderViewSettings::_renderLayerMask`)와 겹치면 true 입니다. */
            bool isInLayers( uint32 viewLayerMask ) const { return ( _renderLayerMask & viewLayerMask ) != 0; }

            /**
             * @brief @p listDecal 의 @p first 부터 인스턴스 그리기 하나로 묶을 끝(포함하지 않음)입니다. @p first 는 뷰에 드는 데칼이어야 한다.
             * @details 인스턴스는 `DecalFirst` 부터 이어진 원소라 뷰에 들지 않는 데칼에서 끊는다. @p bShareTextures 가 false 면(에뮬 백엔드) 텍스처가 같은 이웃끼리만 묶는다.
             */
            static uint32 findDrawRunEnd( const vector<FrameDecalDraw>& listDecal, uint32 first, uint32 viewLayerMask, bool bShareTextures )
            {
                const uint32 decalCount   = static_cast<uint32>( listDecal.size() );
                uint32       end          = first + 1u;
                const auto   continuesRun = [&]( uint32 index )
                { return listDecal[index].isInLayers( viewLayerMask ) && ( bShareTextures || hasSameTextures( listDecal[first], listDecal[index] ) ); };
                while ( end < decalCount && continuesRun( end ) )
                {
                    ++end;
                }
                return end;
            }

        private:
            /** @brief 두 데칼이 머티리얼 텍스처 칸에 거는 SRV 가 모두 같으면 true 입니다. */
            static bool hasSameTextures( const FrameDecalDraw& lhs, const FrameDecalDraw& rhs )
            {
                for ( uint32 slot = 0; slot < shaderslot::kMaterialTextureCount; ++slot )
                {
                    if ( lhs._arrTextureSRV[slot] != rhs._arrTextureSRV[slot] )
                        return false;
                }
                return true;
            }
        };
        vector<FrameDecalDraw> _listFrameDecalDraw{};
        vector<GPUDecal>       _listDecalUploadScratch{}; ///< 데칼 원소를 이어 올리는 자리(`FrameRenderer::prepareFrameDecals`) — 프레임마다 다시 잡지 않는다
        vector<Frustum>        _listDecalViewScratch{};   ///< 이번 프레임에 그리는 뷰의 절두체(`prepareFrameDecals` 가 데칼을 거른다) — 프레임마다 다시 잡지 않는다
        RHIStructuredBuffer    _decalBuffer{};            ///< 이번 프레임 데칼 원소(decal.hlsl `g_SwDecals`) — 셋업이 기록 전에 한 번 올리고 Decal 패스가 읽는다(객체 빈도 데이터를 패스 상수에서 뺐다)
        /** @brief 이번 프레임의 지역 안개 볼륨입니다(패킷 `_listLocalFogVolume`). 셋업(`FrameRenderer::uploadLocalFogVolumes`)이 상한 · 화면 사각형으로 걸러 `_localFogVolumeBuffer` 에 올린다. */
        vector<LocalFogVolumeDrawData> _listFrameLocalFogVolume{};
        /** @brief 이번 프레임의 연막 구멍입니다(패킷 `_listSmokeHole`). 올릴 때 볼륨 원소 뒤에 붙인다. */
        vector<SmokeHoleDrawData> _listFrameSmokeHole{};
        /** @brief 이번 프레임의 가닥 머리카락 그룸입니다(패킷 `_listStrandHair`). `_strandHairRenderer` 가 기록 전에 읽습니다. */
        vector<StrandHairDrawData> _listFrameStrandHair{};
        /// @brief 가닥 머리카락의 GPU 상태 · 시뮬레이션 · 그리기입니다(`gv_strandHair`).
        StrandHairRenderer _strandHairRenderer{};
        /** @brief 이번 프레임의 항적 원천입니다(패킷 `_listWaterWake`). `_waterRipple` 이 엔진 상수 시드 앞에서 읽습니다. */
        vector<WaterWakeDrawData> _listFrameWaterWake{};
        /// @brief 물 잔물결 층(항적 · 물거품)의 GPU 상태 · 시뮬레이션입니다(`gv_waterRipple`).
        WaterRippleRenderer _waterRipple{};
        /** @brief 지역 안개 볼륨 구조 버퍼(volumetric_fog.hlsl `g_SwLocalFogVolumes`)의 원소 하나입니다. 칸은 셰이더와 함께 컴파일하는 local_fog_volume_data.hlsli 에 있다. */
        using GPULocalFogVolume = shadermath::LocalFogVolumeData;
        vector<GPULocalFogVolume> _listLocalFogVolumeUploadScratch{}; ///< 이번 프레임 올릴 원소(화면에 걸린 것만, 상한까지)
        RHIStructuredBuffer       _localFogVolumeBuffer{};            ///< froxel 주입이 읽는 지역 안개 볼륨(`executeVolumetricFogPass`(FogPassExecutor.cpp))
        LensFlareSpriteBuffer     _lensFlare{};                       ///< 주 시점 렌즈 플레어 스프라이트의 버퍼(`FrameRenderer` 가 기록 전에 채우고 `executeLensFlarePass`(LensFlarePassExecutor.cpp) 가 그린다)
        vector<float4x4>          _listShadowTileView{};              ///< 이번 프레임 그림자 타일 표의 원소(`FrameShadowData::collectLocalTileViews`). 비었으면 표를 못 올렸고 그림자 패스는 타일마다 따로 그린다
        RHIStructuredBuffer       _shadowTileViewBuffer{};            ///< 그림자 패스가 타일을 한 묶음으로 그릴 때 정점 셰이더가 읽는 표(binding.hlsli g_SwShadowTiles, `FrameRecorder::drawShadowTiles`)
        SkyGradient               _frameSkySource{};                  ///< 이번 프레임 하늘의 원본 값입니다(실시간 프로브 갱신이 하늘 SH 를 투영한다). `_bHasFrameSky` 가 0 이면 기본값
        hashed_string             _skyHdriPath{};                     ///< 지금 쥔 HDRI 하늘 텍스처의 경로입니다(`FrameRenderer::applyFrameSky`). 비었으면 쥔 것이 없다
        TextureHandle             _skyHdriLoad{};                     ///< HDRI 하늘 텍스처의 로드 핸들입니다(참조를 쥔다). 스카이 패스가 준비된 것만 읽는다
        SurfaceDeformBinding      _surfaceDeform{};                   ///< 이번 프레임의 표면 변형 층(패킷에서 — 핸들이 참조를 쥔다). 준비된 텍스처는 모든 패스가 건다(`FrameRecorder::registerSurfaceDeformLayer`), 창은 프레임 시드(`FrameRenderer::updateEngineConstants`)
        FrameRainOcclusion        _rainOcclusion{};                   ///< 비 가림 맵(깊이 · 컬링 입력 · 강수 사본) — 씬이 켜지 않으면 비어 있다
        FrameVirtualShadow        _virtualShadow{};                   ///< 방향광의 가상 그림자 페이지(풀 · 컬링 입력) — `gv_virtualShadowMap` 이 꺼지면 비어 있다
        MaterialGlobals           _materialGlobals{};                 ///< 이번 프레임의 전역 머티리얼 값(패킷에서) — 프레임 시드가 PassCB `g_MaterialGlobal*` 에 쓴다(`FrameRenderer::updateEngineConstants`)
        float32                   _previousEnvironmentTime{ 0.0f };   ///< 지난번 그린 프레임의 환경 시간(`MaterialGlobals::selectPreviousEnvironmentTime`) — PassCB `g_PreviousEnvironmentTime`
        /** @brief 2D 빛 쿠키 아틀라스입니다(칸 나누기 · 쿠키 텍스처 수명 · 아틀라스 렌더 타깃). */
        LightCookieAtlas _cookieAtlas{};
        /// @brief 디퍼드 조명 타일 종류마다의 PSO 입니다(셋업이 짓는다 — `FrameRenderer::createFeaturePSOs`).
        DeferredTileLightingPSOTable _deferredTilePSOs{};
        /** @brief 셋업이 경로로 빌리는 텍스처(컬러 그레이딩 LUT · 블룸 먼지 마스크 · 데칼 · 렌즈 플레어 스프라이트)의 로드 핸들입니다. 셋업이 뷰마다 묻고 프레임 시작에 안 쓰인 것을 놓는다. */
        PathTextureSet _pathTextures{};
        /// @brief 캔버스(화면 2D) 렌더러입니다. 아틀라스 사본, 사각형 버퍼, 일괄 드로우, 렌더 텍스처 대상(월드 공간 UI)을 렌더 스레드에서 처리합니다.
        CanvasRenderer _canvasRenderer{};
        /// @brief 파티클 렌더러입니다. 입자 버퍼와 입자 텍스처를 렌더 스레드에서 처리하고, 투명 패스가 방출기마다 빌보드를 그립니다.
        VFXParticleRenderer _particleRenderer{};
        /// @brief 그릴 캔버스입니다. 패킷과 `FrameRenderer::setCanvasFrame` 에서 맞바꾸기로 받으며, 기록 중에는 읽기만 합니다.
        CanvasFrameData _canvasFrame{};
        /**
         * @brief 패스별 GPU 시간입니다. 지난 프레임의 타임스탬프를 읽어 프로파일러(`GPU.<패스>`)와 Tracy GPU 타임라인으로 냅니다.
         * @details 프로파일러는 `FrameRenderer::initialize` 가 주입한다. 타임스탬프를 쓸지(`isRecording`)도 여기에 묻는다.
         *          GPU 타임스탬프가 없으면 GPU 비용을 `RT.BeginFrame`(백프레셔) 같은 대리값으로 추측하거나 패스를 하나씩 지워 가며
         *          차이로 구해야 한다. 그런 추측(클리어, 포맷 비용 등)은 쉽게 틀린다.
         */
        GPUPassTimeline _gpuPassTimeline{};
        /**
         * @brief 프레임 하나의 GPU 시간(Shipping 포함)이고 타임스탬프 계측 스위치의 주인입니다. 자동 렌더 배율이 게임 스레드에서 읽습니다(`getLatest`).
         * @details 읽은 프레임 한 벌을 `_gpuPassTimeline` 도 받는다(쿼리는 한 벌). 타임스탬프 슬롯은 디바이스에 하나라 주 렌더러만 읽는다.
         */
        GPUFrameTimer _gpuFrameClock{};
        /** @brief 렌더러 시간입니다(`executePacket` 이 그리는 프레임마다 한 번 나아가게 한다). */
        RenderFrameClock _frameClock{};
        /**
         * @brief 모든 뷰가 함께 쓰는 TAA 지터 위상입니다. 시계와 같은 자리에서 프레임마다 한 칸 나아가고, 원점은 주 시점이 기록을 버린 프레임에 옮긴다(`FrameRecorder::applyViewProjection`).
         * @details 뷰마다 두면 늦게 생긴 추가 뷰의 위상이 주 시점과 어긋나 사진 앞 정착이 모든 뷰의 바퀴 처음을 함께 볼 수 없다(`TemporalJitterSequence` 머리말).
         */
        TemporalJitterSequence _temporalJitter{};
        /**
         * @brief 셰이더 메시지 링(`-gv_gpuMessages`)입니다. 모든 패스의 셰이더가 u7 로 쓴다(명령 컨텍스트가 PSO 마다 건다).
         * @details 업로드 단계가 선택을 올리고(`prepareGPUMessageControl`) `FramePassRecorder::beginFrame` 이 앞 프레임들의 기록을 로그로 내며(`poll`), 컴퓨트 뒤에 되읽기를 요청한다(`requestReadback`) — 그래픽스 패스의 기록은 다음 프레임의 사본에 실린다(누적 카운터라 잃지 않는다).
         *          꺼져 있으면 비어 있다.
         */
        GPUMessageChannel _gpuMessages{};
        /** @brief GPU 메시 입자의 살아 있는 수 · 주 시점이 그린 수의 되읽기입니다(자동화 감시 값 `VFX.GPUMesh*`). 프레임 끝에 요청하고 프레임 앞에서 도착한 사본을 낸다. */
        VFXGPUMeshReadback _vfxMeshReadback{};
        /// @brief 주 시점 컬링 결과의 되읽기 — 굴절 · 왜곡 배치가 보였는지(뷰 패스 고르기가 숨은 종류의 패스를 뺀다)와 컬링 통계(렌더 디버거)입니다.
        PassVisibilityReadback _passVisibility{};
        /// @brief 병렬 기록(`RenderGraph::executeParallel`)이 쓰는 태스크 매니저입니다. 없으면 직렬로 기록합니다.
        TaskSubsystem*   _pTaskManager{ nullptr };
        RHITextureHandle _outputRenderTarget{ 0 }; ///< 주 출력 RT(에디터 게임 뷰). 0 이면 백버퍼
        hashed_string    _extractedAttachment{};   ///< 이번 프레임 그래프 뒤에 읽을 첨부(패킷의 `_extractedAttachment`) — 마지막 쓰기를 버리지 않는다(`FrameRecorder::isAttachmentExtracted`)
        float4           _clearColor{ 0.12f, 0.15f, 0.18f, 1.0f };
        LightState       _frameLight{}; ///< float4 둘(32바이트)이다.
        FrameSkyState    _frameSky{};   ///< `_bHasFrameSky` 가 0 이면 쓰지 않는다.
        /// @brief 주 출력(백버퍼, 게임 뷰 RT)의 크기입니다. 주 시점의 풀은 이 크기 × 사각형 × 해상도 배율이고, 화면 사각형 뷰와 Present 캡처는 이 크기를 씁니다.
        uint32 _outputWidth{ 0 };
        uint32 _outputHeight{ 0 };
        uint8  _bHasFrameSky{ SW_FALSE }; ///< 이번 프레임의 씬에 하늘이 있다(`_frameSky`). 기록 전에 정하고 패스 콜백은 읽기만 한다

        /** @brief 주 시점(뷰 0 번)입니다. 파이프라인이 선언한 첨부(창 크기로 만들고 구성이 바뀔 때만 다시 만든다), TAA 히스토리, 직렬 리스트, 출력 사각형을 가집니다. */
        FrameViewTarget&       getMainView() { return *_listView[kMainViewIndex]; }
        const FrameViewTarget& getMainView() const { return *_listView[kMainViewIndex]; }
        /**
         * @brief 시간으로 구동하는 컴퓨트가 읽을 시간(초)입니다. 렌더러 시계(`_frameClock`)의 누적 시간을 스냅샷의 주기로 접은 값입니다.
         * @details 셰이더 칸이 float 라 접지 않으면 긴 실행에서 끊긴다(감사 C-12). 이 함수를 부르는 디스패치는 업로드된 스냅샷이 있을 때만 돈다.
         */
        float32 getAnimationTime() const { return Duration::fromSeconds( _frameClock.getElapsedSeconds() ).wrap( Duration::fromSeconds( _gpuScene.getShaderTimeRolloverSeconds() ) ).toSecondsFloat32(); }

    private:
        /** @brief 주 시점 하나만 든 뷰 목록입니다(처음 값). */
        static vector<unique_ptr<FrameViewTarget>> makeMainViewList();
    };
} // namespace sw
