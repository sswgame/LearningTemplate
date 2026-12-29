/**
 * @file FrameRenderer.h
 * @brief RenderPipeline XML 을 로드해 RenderGraph 를 만들고, 프레임을 셋업한 뒤 패스 실행(`FrameRecorder`)에 넘겨 Shadow, Forward, Deferred, Post 패스를 그립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Subsystem/ToolState.h"

#include "Engine/Rendering/Renderer/Canvas/CanvasRenderer.h"
#include "Engine/Rendering/Renderer/Capture/IFrameCapture.h"
#include "Engine/Rendering/Renderer/Extension/FrameExtensionPasses.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameAutoExposure.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameDisplayEncode.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameFog.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FramePostProcessMaterials.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameUpscale.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantRing.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantValues.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FrameResourceRegistry.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewResources.h"
#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Lighting/RealtimeProbeUpdater.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CanvasFrameData;
    struct FogSettings;
    struct FramePassContext;
    struct FrameViewTarget;
    struct RHIPipelineStateDesc;
    struct RenderConvergenceSample;
    struct RenderFramePacket;
    struct RenderFramePacketDeltas;
    struct RenderPassTypeInfo;
    struct SkyGradient;
    class TransientAttachmentPool;

    class CameraComponent;
    class IRHICommandList;
    class IRHIDevice;
    class RHIUploadPhase;
    class Material;
    class Mesh;
    class RenderExtensionRegistrySubsystem;
    class FrameProfilerSubsystem;
    class GPUPixelInspectorSubsystem;
    class MaterialCache;
    class MaterialInstance;
    class RenderDebugRegistrySubsystem;
    class RenderTargetRegistrySubsystem;
    class Scene;
    class ShaderBindingLayout;
    class FrameSkipSubsystem;
    class TaskArgs;
    class TaskSubsystem;
    class Texture2D;

    /** @brief FrameRenderer 의 초기화와 파이프라인 상태를 나타냅니다. */
    ENUM()
    enum class FrameRendererStatus : uint8
    {
        Uninitialized = 0, ///< initialize 를 아직 부르지 않았다.
        Ready,             ///< 파이프라인을 로드했고 그래프가 준비되었다.
        Failed,            ///< initialize 나 selectPipeline 이 실패했다(getStatusMessage 참고).
    };

    /**
     * @enum FrameFeaturePhase
     * @brief 렌더러 기능 표(`FrameRenderer::FeatureHooks`, FrameRenderer.cpp)가 도는 단계입니다. 렌더러는 단계마다 표를 차례대로 돈다.
     * @details 단계 이름은 언리얼 `FSceneViewExtension` 의 단계(BeginRenderViewFamily · PreRenderViewFamily_RenderThread)와 Godot RenderingServer 의 frame_pre_draw 자리를 따른다.
     *          모듈 확장(`IRenderExtension` · `FrameExtensionPasses`)은 모듈이 내려갈 수 있는 상자 안 계약(커맨드 리스트를 주지 않는다)이라 엔진 기능은 이 표를 쓴다.
     */
    ENUM()
    enum class FrameFeaturePhase : uint8
    {
        CreateDeviceResources,  ///< 셋업 — 패스 PSO 를 만든 뒤(첫 셋업 · 백버퍼 형식 변경 · 셰이더 리로드). 기능 PSO 를 짓는다
        CollectWarmPSODescs,    ///< 셋업 — 처음 그리는 프레임에 만들 PSO 의 서술을 내어 셰이더를 한 묶음으로 데운다
        BeginRenderFrame,       ///< 프레임 — GPU 씬을 올린 뒤, PSO 준비 앞(라이트 버퍼 · 볼륨 안개 · 실시간 프로브)
        PreRenderFrame,         ///< 프레임 — 이번 프레임의 PSO 가 정해진 뒤, 기록 앞(캔버스 · 입자)
        ReleaseDeviceResources, ///< 디바이스 자원 해제(백엔드 교체 · 종료)
        DiscardHistory,         ///< 뷰 기록 버리기(`FrameRenderer::resetViewTargets`). 뷰 밖에서 프레임을 넘어 쌓는 시간 누적(실시간 GI)을 처음으로 되돌린다
    };

    /**
     * @struct RenderPipelineRequest
     * @brief 다 읽은 파이프라인 하나입니다. 게임 스레드의 엔진 코드가 골라 읽어(`FrameRendererSubsystem` · `SceneCapture`) 렌더러에 넘깁니다.
     * @details 렌더러는 렌더 스레드에서도 파이프라인을 바꾸고(실행 중 변수 변경) 새로 선다(화면 밖 렌더러) — 경로가 아니라 읽은 것을 받으므로 렌더 스레드가 파일을 열 길이 없다
     *          (유니티가 `RenderPipelineAsset` 을 메인 스레드에서 올려 렌더러에 넘기는 것과 같다).
     */
    struct RenderPipelineRequest
    {
        /** @brief 파이프라인 @p path 를 읽습니다(파일을 연다 — 렌더 스레드에서 부르지 않는다). 읽지 못하면 `_asset` 이 비고 이유는 로그에 남는다. */
        [[nodiscard]] SW_API static RenderPipelineRequest load( string_view path );

        /** @brief 그릴 파이프라인을 고르는 입력입니다(게임 스레드가 변수 · 설정에서 뜬다). */
        struct Choice
        {
            string_view                       _commandLinePath{};     ///< `-gv_renderPipeline` — 이 파일 그대로 그린다(요구 기능을 보지 않는 측정 · 검증 스위치)
            string_view                       _deferredPath{};        ///< 엔진 기본 디퍼드 — `_bDeferred` 면 계열이 이 파일 하나다
            vector<string_view>               _listFamilyPath{};      ///< 엔진 렌더 설정의 계열(`RenderSettings::_listRenderPipeline`, 플랫폼 · 품질 단계)
            string_view                       _defaultPath{};         ///< 계열의 기본 파일(`RenderSettings::_defaultRenderPipeline`)이고 계열에서 먼저 본다
            span<const RenderPipelineFeature> _listRequiredFeature{}; ///< 팩이 요구한 기능(`PackEngineSettings::_listRequiredRenderFeature`)
            bool                              _bDeferred{ false };    ///< `-gv_deferredShading`
        };
        /**
         * @brief 계열에서 요구 기능을 모두 받는 파일을 기본 파일, 그다음 목록 차례로 찾아 읽습니다(파일을 연다 — 렌더 스레드에서 부르지 않는다). 명령줄 파일이 있으면 그것을 그대로 읽습니다.
         * @details 받는 파일이 없거나 계열이 비면 오류를 남기고 `_asset` 이 빈 판입니다(렌더러가 서지 않는다 — 기능을 빼고 그리지 않는다). 읽지 못한 계열 파일은 그 오류로 멈춘다.
         *          언리얼은 r.DBuffer 가 깊이 프리패스를 켜고 플랫폼 DeviceProfile 이 렌더러를 고르며, 유니티 URP 는 Quality 단계의 Pipeline Asset 이 Renderer 목록을 든다 — 이 둘을 계열 × 요구로 합친 꼴이다.
         */
        [[nodiscard]] SW_API static RenderPipelineRequest choose( const Choice& choice );

        string                                _path{};  ///< 파이프라인 XML(비면 "정하지 않음" — 화면 밖 렌더러는 주 렌더러의 것을 쓴다)
        shared_ptr<const RenderPipelineAsset> _asset{}; ///< 읽은 파이프라인(읽지 못했으면 비어 있다)

        /** @brief 같은 판인지 봅니다. 같은 경로를 다시 읽은 판(핫 리로드)은 다른 판이다. 렌더러가 다시 지을지 · 화면 밖 렌더러를 함께 쓸지는 이것 하나로 정한다. */
        [[nodiscard]] bool isSameAs( const RenderPipelineRequest& other ) const { return _path == other._path && _asset == other._asset; }
    };

    /**
     * @struct FrameRendererDependencies
     * @brief 주 렌더러만 하는 일의 상대입니다 — 호스트(`FrameRendererSubsystem`)가 엔진 서비스로 채워 `FrameRenderer::linkDependencies` 로 넘긴다.
     * @details 화면 밖 씬 렌더러(`OffscreenSceneRenderers`) · 도구 · 테스트의 렌더러는 비어 있다. 예전에는 렌더러가 스스로 전역에서 찾고 역할 표시 깃발로
     *          다섯 곳을 갈랐다 — 표시를 빠뜨린 자리(트랜지언트를 놓을 때 렌더 타깃 목록 비우기)는 화면 밖 렌더러가 내려갈 때 주 렌더러의 목록을 지웠다.
     */
    struct FrameRendererDependencies
    {
        FrameProfilerSubsystem*           _pProfiler{ nullptr };        ///< 패스별 GPU 시간 보고(타임스탬프 슬롯은 디바이스에 하나 — 렌더러 하나만 계측한다)
        RenderExtensionRegistrySubsystem* _pExtensions{ nullptr };      ///< 모듈 렌더 확장(주 파이프라인에 붙는다)
        RenderTargetRegistrySubsystem*    _pRenderTargets{ nullptr };   ///< 렌더 타깃 패널의 목록(주 시점의 첨부)
        MaterialCache*                    _pPinnedMaterials{ nullptr }; ///< 고정 머티리얼의 PSO 미리 만들기 줄(줄은 하나 — 렌더러 하나만 꺼낸다)
        GPUPixelInspectorSubsystem*       _pPixelInspector{ nullptr };  ///< 개발 명령 `gpu.inspect` · `gpu.thread` · `gpu.vertex` · `gpu.primitive` · `gpu.show` 의 선택(주 화면의 픽셀 — 미리보기 · 캡처는 고르지 않는다)
        FrameSkipSubsystem*               _pSimulationOnly{ nullptr };  ///< 건너뛴 프레임의 따라잡기 보고(번호는 주 패킷이 싣는다)
        RenderDebugRegistrySubsystem*     _pRenderDebug{ nullptr };     ///< 렌더링 런타임 디버그 우편함(프레임 디버거 · 통계 · 그래프 사본 · 버퍼 보기 — 주 시점만)
    };

    /**
     * @class FrameRenderer
     * @brief 프레임 경로를 담당합니다. RenderPipeline XML 에서 RenderGraph 를 만들고, GPUScene 과 MeshComponent 를 IRHIDevice 로 그립니다.
     * @details 뷰는 여럿일 수 있다. 주 시점 하나와 추가 뷰를 같은 그래프로 한 번씩 그린다.
     *          추가 뷰(`RenderViewRequest`)에는 CCTV, 백미러, 미니맵 같은 렌더 텍스처 뷰와 분할 화면, PiP 같은 화면 사각형 뷰가 있다.
     *          뷰마다 트랜지언트 풀, 컬링 슬롯, TAA 히스토리, 커맨드 리스트를 따로 가진다(`FrameViewTarget`).
     *          컬링 슬롯은 간접 인자, 가시 목록, 컬링 상수 버퍼로 이루어진다.
     *          실행 순서는 프레임 그래프(모든 뷰의 컬링), 렌더 텍스처 뷰, 주 시점, 화면 사각형 뷰다.
     *          주 시점이 렌더 텍스처를 읽으므로 렌더 텍스처 뷰가 먼저 돌고, 화면 사각형 뷰는 주 시점 위에 겹친다.
     *
     *          얇은 지휘자. 렌더러는 프레임 순서(스냅샷 받기 · 라이트 · 그림자 · 하늘 · 뷰 준비 · 업로드 · PSO 준비 · 제출)를 정하고 프레임 데이터(`FrameRenderState`)를 소유한다.
     *          혼자 서는 일은 소유한 협력 객체가 한다 — 기록과 제출(`FrameRecorder`), PSO 만들기 · 찾기(`FramePSOManager`), 후처리 효과 셋(`FrameAutoExposure` · `FrameUpscale` · `FrameFog`),
     *          모듈 확장 받아들이기(`FrameExtensionPasses`), 뷰 GPU 자원 수명(`FrameViewResources`), 캡처(`IFrameCapture`, 개발 도구가 건다).
     *          협력 객체는 지금 그리는 뷰를 인자로 받고 렌더러의 `_pDevice` 변수를 참조한다. 언리얼 `FSceneRenderer` 의 셋업(InitViews)과 패스 기록(RDG 패스 실행)을 나눈 것과 같다.
     */
    REFLECT( DevOnly )
    class SW_API FrameRenderer
    {
    public:
        REFLECT_BODY( DevOnly );

        // ------------------------------------------------------------------------------
        // 1) 수명: 디바이스, 파이프라인 XML, 핫패스 서비스
        // ------------------------------------------------------------------------------
        /** @brief 빈 렌더러로 만듭니다. initialize 를 부르기 전에는 쓸 수 없습니다. */
        FrameRenderer();
        /** @brief GPU 자원을 해제합니다. */
        ~FrameRenderer();

        /** @brief 복사를 금지합니다. */
        FrameRenderer( const FrameRenderer& ) = delete;
        /** @brief 대입을 금지합니다. */
        FrameRenderer& operator=( const FrameRenderer& ) = delete;

        /**
         * @brief 디바이스, TaskSubsystem, 설정 사본, 읽은 파이프라인, 가림 판정 설정으로 초기화합니다. 렌더 스레드에서도 부르므로 파일을 열지 않는다.
         * @details @p settings 는 게임 스레드가 뜬 사본이다(`RenderFrameSettings::capture`) — 렌더러는 전역 변수를 읽지 않는다. 첫 패킷부터는 패킷의 사본을 쓴다.
         */
        [[nodiscard]] bool initialize( IRHIDevice* pDevice, TaskSubsystem* pTaskManager, const RenderFrameSettings& settings, const RenderPipelineRequest& pipeline,
                                       const OcclusionCullingSettings& occlusionConfig );
        /** @brief 주 렌더러만 하는 일의 상대를 겁니다(`FrameRendererDependencies`). `initialize` 앞에 부릅니다(파이프라인 로드가 렌더 타깃을 공개한다). */
        void linkDependencies( const FrameRendererDependencies& host )
        {
            _host                   = host;
            _state._pRenderDebug    = host._pRenderDebug;
            _state._pPixelInspector = host._pPixelInspector;
        }
        /**
         * @brief 화면 밖 씬(미리보기 · 캡처) 하나를 그리는 렌더러로 초기화합니다(`OffscreenSceneRenderers` 가 만든다).
         * @details @p mainRenderer 의 TaskSubsystem 를 쓰고, @p pipeline 의 경로가 비면 그 파이프라인과 PSO 저장소를 함께 쓴다(같은 파이프라인이면 PSO 가 같다).
         *          호스트(`FrameRendererDependencies`)는 걸지 않는다 — 프로파일러 보고 · 렌더 타깃 목록 · 모듈 확장 · 고정 PSO 미리 만들기는 주 렌더러의 일이다.
         */
        [[nodiscard]] bool initializeOffscreen( IRHIDevice* pDevice, FrameRenderer& mainRenderer, const RenderPipelineRequest& pipeline );
        /** @brief 핫패스에서 쓰는 TaskSubsystem 를 연결합니다. */
        void linkSubsystemSlots( TaskSubsystem* pTaskManager );
        /** @brief GPU 자원을 해제하고 종료합니다. */
        void shutdown();

        // ------------------------------------------------------------------------------
        // 2) 파이프라인 · 실행: 파이프라인 바꾸기, execute / executePacket
        // ------------------------------------------------------------------------------
        /**
         * @brief 읽은 파이프라인 @p pipeline 으로 그래프를 다시 만듭니다(지금 그것이면 아무것도 하지 않는다). 패스 콜백은 한 번만 바인딩합니다. 다음 화면 밖 렌더러가 이어받는다.
         * @details 초기화가 부르고, 실행 중에는 파이프라인 변수가 바뀔 때 렌더 스레드가 프레임 기록 전에 부른다(`FrameRendererSubsystem`) — 언리얼 `r.*` 렌더 설정을 실행 중에 바꾸는 것과 같다.
         */
        [[nodiscard]] bool selectPipeline( const RenderPipelineRequest& pipeline );
        /**
         * @brief 렌더 스레드 경로입니다. 미리 만들어 둔 packet 의 GPUScene 을 쓰며 Scene 에는 접근하지 않습니다.
         * @details 주 시점이 없는 패킷(`RenderFramePacket::_bHasViewProj` 가 0 — 활성 씬이 없거나 씬에 카메라가 없다)은 그리지 않고 false 입니다.
         *          3D 내용을 실은 채 주 시점이 없으면 오류로 한 번 알립니다. 주 시점은 `RenderFramePacket::setMainView` 로 싣습니다.
         */
        [[nodiscard]] bool executePacket( IRHIDevice* pDevice, RenderFramePacket& packet );
        /**
         * @brief 그리지 않는 패킷(`FrameDrawMode::SimulationOnly`)을 받습니다 — GPU 장면 사본 · 고친 구간만 받고, 뷰마다 시간 누적 기록을 다음에 그릴 때 버리게 표시한다.
         * @details 기록 · 제출하지 않는다(렌더 스레드가 Present 도 하지 않는다). 그 밖의 패킷 값(라이트 · 캔버스 · 추가 뷰)은 다음 패킷이 통째로 다시 싣는다.
         */
        void executePacketWithoutDrawing( IRHIDevice* pDevice, RenderFramePacket& packet );
        /**
         * @brief 텍스처 구간 업로드 · 비동기 로드 마무리 · 밉 스트리밍입니다. 프레임을 연 쪽(`RenderThread` · `SceneCapture`)이 `beginFrame` 바로 뒤, 아무것도 기록하기 전에 한 번 부릅니다.
         * @param viewHeightPixels 밉 스트리밍이 화면 크기를 재는 출력 높이입니다. 이번 프레임 값(패킷의 `_viewportHeight`)을 넘긴다. 0 이면 밉을 올리고 내리지 않는다.
         */
        static void updateTextureUploads( IRHIDevice* pDevice, uint32 viewHeightPixels );
        // ------------------------------------------------------------------------------
        // 3) 조회
        // ------------------------------------------------------------------------------
        /** @brief Ready 상태면 true 입니다. 어느 스레드에서 불러도 됩니다. */
        bool isReady() const { return _status == FrameRendererStatus::Ready; }

        /** @brief 마지막 프레임에서 머티리얼 PSO 가 아직 만드는 중이라 그리지 못한 배치 묶음 수입니다. 캡처는 0 인 프레임만 읽는다(`SceneCapture`). */
        uint32 getLastPendingPSOBatchCount() const { return _lastPendingPSOBatchCount; }
        /** @brief 마지막 프레임에서 머티리얼 PSO 를 아직 만드는 중이던 배치 묶음 수입니다(`FrameRecorder::getBuildingPSOBatchCount` — 직전 변형으로 대신 그린 것도 센다). */
        uint32 getLastBuildingPSOBatchCount() const { return _lastBuildingPSOBatchCount; }
        /** @brief 마지막 프레임이 그리지 못하고 버린 배치 묶음 수입니다(`FrameRecorder::getFailedBatchCount`). 0 이 아니면 기다려도 대상이 빠진 그림이다. */
        uint32 getLastFailedBatchCount() const { return _lastFailedBatchCount; }
        /** @brief 마지막 프레임의 볼륨 안개 상태(켜졌거나 왜 꺼졌는지)입니다. 렌더 스레드가 주 렌더러의 값을 올린다(`FrameFog::publishMainVolumeState`). */
        FogVolumeState getFogVolumeState() const { return _fog.getVolumeState(); }
        /**
         * @brief 마지막 프레임의 정착 값(정지 프레임 · 노출 오차 상한 · TAA · 노출을 돌렸는지)입니다. 렌더 스레드가 올린다(`RenderConvergenceSample::publish` — 렌더 정착 조건).
         * @details 시간 누적(카메라 정지 프레임 · 지터 위상)은 그린 뷰 모두(주 시점 + 추가 뷰)에서 모은다. 노출 · 물체 정지 프레임은 주 시점의 것이다.
         */
        RenderConvergenceSample getConvergenceSample() const;
        /**
         * @brief 풀스크린 패스가 이 역할의 입력을 바인딩하지 않게 합니다. 언리얼의 r.AmbientOcclusion.Levels=0 같은 쇼 플래그입니다.
         * @details 셰이더는 그 인덱스를 kInvalidIndex 로 읽고 폴백한다(AO 는 1). 같은 프레임 안에서 "이 입력이 실제로 이미지를 바꾸는가" 를 비교할 수 있다.
         *          입력을 매 프레임 계산하기만 하고 화면에는 쓰지 않는 결함을 픽셀로 잡는다. 바인딩은 패스 실행(`FrameRecorder`)이 한다.
         */
        void setInputRoleEnabled( EngineTextureRole role, bool bEnabled ) { _passExecutor.setInputRoleEnabled( role, bEnabled ); }
        /** @brief 초기화와 파이프라인 상태를 반환합니다. */
        FrameRendererStatus getStatus() const { return _status; }
        /** @brief Failed 일 때의 원인 메시지입니다(그 밖에는 비어 있습니다). */
        const string& getStatusMessage() const { return _statusMessage; }
        /** @brief 지금 그리는 파이프라인 XML 입니다(불러오기 전이면 빈 글). */
        const string& getPipelinePath() const { return _pipeline._path; }
        /** @brief 지금 그리는(또는 짓다 실패한) 파이프라인 판입니다. */
        const RenderPipelineRequest& getPipeline() const { return _pipeline; }
        /** @brief 렌더 그래프를 반환합니다. */
        const RenderGraph& getGraph() const { return _state._graph; }
        /** @brief GPUScene 을 반환합니다. */
        const GPUScene& getGPUScene() const { return _state._gpuScene; }
        GPUScene&       getGPUScene() { return _state._gpuScene; }
        /** @brief 셰이더 핫 리로드를 알립니다(렌더 스레드, 프레임 기록 전 — `ShaderHotReloadSubsystem::onShaderRecompiled`). 그 셰이더를 쓰는 PSO 만 빼고 빠진 패스 PSO 를 한 번 다시 만듭니다(패스 자원은 그대로). 다시 만들지 못한 칸은 리로드 앞의 PSO 로 계속 그립니다. */
        void onShaderRecompiled( const vector<string>& listShaderPath );
        /**
         * @brief 셰이더 리로드 뒤 다시 만들지 못한 PSO 를 앞의 것으로 되돌렸다는 알림을 겁니다(`RenderPSOCache::subscribeKeptPrevious` — 어느 스레드에서나 걸고, 알림은 렌더 스레드에서 온다).
         * @details 미리보기 씬 렌더러도 이 저장소를 빌려 써 함께 알린다. 개발 도구의 셰이더 리로드 알림(`ShaderHotReloadSubsystem`)이 건다.
         */
        [[nodiscard]] Subscription subscribePSOKeptPrevious( RenderPSOCache::KeptPreviousDelegate observer );
        /**
         * @brief 이 렌더러의 캡처 · 되읽기입니다(Present 결과 캡처, 트랜지언트 첨부와 임의 텍스처 읽기). 개발 도구가 없는 구성(배포 · 전용 서버)은 nullptr 입니다.
         * @details 읽기는 GPU 를 기다리므로 프레임 경로에서 부르지 않는다.
         */
        [[nodiscard]] IFrameCapture* findCapture() const { return _pCapture.get(); }
        /**
         * @brief 화면에 쓰는 대상입니다. `kRHIBackBufferTexture` 이면 스왑체인(백버퍼) 그대로이고, HDR 출력이면 SDR UI RT(`FrameDisplayEncode`)입니다.
         * @details 렌더 스레드의 UI 패스도 여기에 쓰고, HDR 이면 끝에 `recordScreenOutput` 이 스왑체인 이미지로 옮긴다. 미리 돌린 화면(Android)도 백버퍼이고, 화면 쓰기가 돌려 쓴다.
         */
        RHITextureHandle getScreenTarget() const { return _displayEncode.isActive() ? _displayEncode.getUITarget() : kRHIBackBufferTexture; }
        /**
         * @brief HDR 출력이면 UI 를 합성하고 인코딩해 스왑체인 이미지로 옮깁니다(프레임의 마지막 화면 쓰기 뒤 · 표시 앞). SDR 은 아무것도 하지 않는다.
         * @details HDR 의 UI RT 비우기(다음 프레임의 화면 쓰기가 Load 로 연다)도 여기서 한다.
         */
        void recordScreenOutput( IRHICommandList& cmd ) { _displayEncode.recordToSwapchain( cmd ); }
        /**
         * @brief 화면 쓰기 앞(렌더 스레드 UI 패스를 열기 전, 프레임마다)에 패스 PSO(인코딩 · UI 출력)와 HDR 출력의 두 RT 를 지금 백버퍼에 맞추고, 새로 만든 RT 를 비웁니다.
         * @details 그린 프레임은 셋업(`ensurePassResources` · `ensureTransientResources`)이 이미 맞춰 할 일이 없다. 그리지 않은 프레임(기동 첫 프레임 포함)은 셋업을 건너뛰므로,
         *          여기서 맞추지 않으면 HDR 백버퍼에 인코딩 PSO 가 없거나 UI 포맷(SDR) PSO 가 HDR 백버퍼에 그린다.
         */
        void prepareScreenOutput( IRHICommandList& cmd );
        /**
         * @brief 다음 프레임부터 그릴 캔버스(화면 2D)를 받습니다. 렌더러가 가진 것과 맞바꾸므로 버퍼 용량은 서로 넘어갑니다.
         * @details 패킷 경로에서는 `executePacket` 이 패킷의 `_canvas` 로 같은 일을 한다. 씬 직접 경로(에디터, 테스트)는 이 함수로 넣으며, 바꾸기 전까지 매 프레임
         *          그 목록을 그린다. 아틀라스 업로드는 한 번만 반영하고 반영한 뒤에는 비운다.
         */
        void setCanvasFrame( CanvasFrameData& inoutFrame );
        /** @brief 받은 차분의 글리프 아틀라스 업로드를 캔버스 거울에 옮기고 비웁니다. 그리지 않을 패킷의 것도 받은 즉시 부릅니다(`CanvasRenderer::acceptAtlasUploads`). */
        void acceptCanvasAtlasUploads( RenderFramePacketDeltas& inoutDeltas );

        /**
         * @brief 화면에 나간 첨부의 이름입니다. Present 패스가 입력으로 받는 첨부이며, 없으면 빈 문자열입니다.
         * @details 저장하려는 것은 항상 "지금 보이는 이미지" 이므로 파이프라인에 물어본다.
         *          주의: `"SceneColor"` 같은 리터럴을 직접 쓰면, 그 이름이 없는 파이프라인(디퍼드)에서는 읽기 실패 로그만 남고 파일이 만들어지지 않는다.
         */
        string_view getPresentedAttachmentName() const;
        /**
         * @brief 지금 살아 있는 트랜지언트 목록을 엔진 레지스트리에 공개합니다. 에디터 패널이 이 목록을 읽습니다.
         * @details 트랜지언트는 구성이 바뀔 때만 다시 만들어지므로 그때 한 번만 부르면 된다(풀을 다시 만들 때, 꺼진 효과의 출력이 가리키는 곳이 바뀔 때).
         *          매 프레임 부를 필요는 없다.
         */
        void publishRenderTargets() const;
        /** @brief 개발 검사 셋입니다(렌더 스레드 프레임 끝 `IRenderDebugHook::serviceAfterFrameEnd`). 개발 도구가 없는 구성은 nullptr 입니다. */
        [[nodiscard]] IRenderDebugHook* findDebugChecks() const { return _passExecutor.findDebugChecks(); }
        /** @brief 주 시점 첨부마다의 크기(KB)를 Info 로그(`[RenderTargets]`)로 남깁니다. GPU 메모리가 늘었을 때 어느 첨부인지 나눈다. 풀을 다시 만들거나 첨부를 더 만들 때만 부릅니다. */
        void reportRenderTargetMemory() const;

        /**
         * @brief 주 출력(게임 창, 에디터 게임 뷰)의 보기 모드를 정합니다. `-gv_viewMode` 와 테스트가 씁니다.
         * @details 보기 모드는 뷰마다 갖는 설정(`RenderViewSettings::_viewMode`)이다. 이 값은 주 출력 뷰의 설정에 들어가고,
         *          에디터 씬 뷰는 `setSceneViewMode` 의 값을 쓴다. 다음 프레임의 `FramePSOManager::ensureMaterialPSOs` 가 그 프레임 뷰들의 모드로
         *          PSO 변형을 만들고, 드로우는 지금 그리는 뷰의 모드로 변형을 고른다. 모드를 바꾼 프레임에는 셰이더 컴파일이 한 번 끼어든다.
         */
        void setViewMode( RenderViewMode viewMode );
        /**
         * @brief 이 디바이스와 파이프라인이 그 보기 모드를 그릴 수 있는지 봅니다(와이어프레임 채우기 능력, `RenderPipelineAsset::supportsViewMode`). 로그를 남기지 않습니다.
         * @details 에디터 보기 모드 콤보가 프레임마다 항목을 끄는 데 쓴다. 디바이스가 없으면 디바이스 쪽은 통과다. 파이프라인을 고치기 전에는 모든 모드가 통과다.
         */
        [[nodiscard]] bool supportsViewMode( RenderViewMode viewMode ) const;
        /** @brief 주 출력의 보기 모드입니다. */
        RenderViewMode getViewMode() const;
        /**
         * @brief 에디터 씬 뷰의 보기 모드를 정합니다(씬 뷰 툴바). 게임 뷰에는 적용되지 않습니다.
         * @details 씬 뷰가 호스트 타깃을 쓰는 추가 뷰이든, 게임 뷰가 가려져 주 출력이 되었든 이 값은 씬 뷰의 설정에 들어간다(`Engine::update`).
         */
        void setSceneViewMode( RenderViewMode viewMode );
        /** @brief 에디터 씬 뷰의 보기 모드입니다. */
        RenderViewMode getSceneViewMode() const;
        /** @brief 씬 뷰 보기 모드(도구 상태)를 주인 서브시스템 @p owner 에 겁니다. 호스트가 렌더러를 먼저 만들어 넘기므로 받는 서브시스템이 부른다. */
        void registerToolStateOwner( Subsystem& owner ) { _sceneViewMode.registerOwner( owner ); }
        /** @brief 이 렌더러가 그리는 디바이스입니다. 초기화 전이면 nullptr 이며, 백엔드 이름 같은 정보를 읽을 때 씁니다. */
        IRHIDevice* getDevice() const { return _pDevice; }
        /**
         * @brief 주 시점의 가림 타일을 몇 프레임 늦게 되읽은 가장 최근 사본입니다. 어느 스레드에서 불러도 됩니다.
         * @details 가림 판정(`RenderFrameSettings::_bOcclusionCulling`)이 꺼졌거나 사본이 아직 없거나 기록을 버린 프레임(처음 · 컷) 뒤면 nullptr — 부르는 쪽은 가림을 보지 않는다.
         *          `RenderViewCollector` 가 모니터의 "지난 프레임에 그려졌나" 판정에 쓴다(`OcclusionTileSnapshot::isSphereOccluded`).
         */
        shared_ptr<const OcclusionTileSnapshot> getOcclusionSnapshot() const { return _passExecutor.getOcclusionSnapshot(); }
        /** @brief 찍는 뷰(`RenderViewRequest::_captureSerial`)의 그림을 받는 우편함입니다. 게임 스레드가 읽습니다. */
        const shared_ptr<FrameViewCaptureMailbox>& getViewCaptureMailbox() const { return _viewResources.getViewCapture().getMailbox(); }
        /** @brief 주 시점의 마지막 프레임 사각형 너비 · 높이와 풀 너비(px)입니다. 어느 스레드에서 불러도 됩니다(감시 값 `Render.ViewRect*`). */
        uint32 getPublishedViewRectWidth() const { return _publishedViewRectWidth.load(); }
        uint32 getPublishedViewRectHeight() const { return _publishedViewRectHeight.load(); }
        uint32 getPublishedViewPoolWidth() const { return _publishedViewPoolWidth.load(); }
        /** @brief 주 시점 풀을 다시 만든 누적 횟수입니다(자동 렌더 배율 단계는 늘리지 않아야 한다 — 감시 값 `Render.ViewTransientRebuildCount`). */
        const DevCounter& getPublishedViewTransientRebuildCount() const { return _publishedViewTransientRebuildCount; }
        /** @brief 마지막 프레임에 주 시점의 가림 타일을 지었으면 1 입니다(감시 값 `Render.OcclusionTilesBuilt`). */
        uint32 getPublishedOcclusionTilesBuilt() const { return _publishedOcclusionTilesBuilt.load(); }
        /** @brief 마지막 프레임에 2 단계 가림을 쓸 수 있었으면 1 입니다(가림 판정 켬 · 설정 · 파이프라인의 뒤 단계 패스 · 백엔드 능력 — 감시 값 `Render.OcclusionTwoPhase`). */
        uint32 getPublishedOcclusionTwoPhase() const { return _publishedOcclusionTwoPhase.load(); }
        /** @brief 마지막 프레임에 2 단계 가림의 뒤 단계 컬링을 기록했으면 1 입니다(감시 값 `Render.OcclusionLatePhase`). */
        uint32 getPublishedOcclusionLatePhase() const { return _publishedOcclusionLatePhase.load(); }
        /** @brief 마지막 프레임에 주 시점이 meshlet 인자로 낸 간접 드로우 수입니다(감시 값 `Render.MeshletDraws`, 패스마다 셉니다). */
        uint32 getPublishedMeshletDraws() const { return _publishedMeshletDraws.load(); }
        /** @brief 마지막 프레임에 그림자 캐스케이드가 meshlet 인자로 낸 간접 드로우 수입니다(감시 값 `Render.MeshletShadowDraws`). */
        uint32 getPublishedMeshletShadowDraws() const { return _publishedMeshletShadowDraws.load(); }
        /** @brief 마지막 프레임에 풀에 있던 가상 그림자 페이지 수입니다(감시 값 `Render.VirtualShadowPages`). 꺼져 있거나 지원하지 않으면 0 입니다. */
        uint32 getPublishedVirtualShadowPages() const { return _publishedVirtualShadowPages.load(); }
        /** @brief 마지막 프레임에 새로 그린 가상 그림자 페이지 수입니다(감시 값 `Render.VirtualShadowPagesDrawn`). 카메라와 씬이 서 있으면 0 으로 가라앉습니다. */
        uint32 getPublishedVirtualShadowPagesDrawn() const { return _publishedVirtualShadowPagesDrawn.load(); }
        /** @brief 마지막 프레임에 시뮬레이션해 그린 가닥 머리카락 수입니다(감시 값 `Render.StrandHairStrands`). 끄거나 컴퓨트가 없으면 0 입니다. */
        uint32 getPublishedStrandHairStrands() const { return _publishedStrandHairStrands.load(); }
        /** @brief 마지막 프레임에 가닥 머리카락을 그린 그림자 타일 수입니다(감시 값 `Render.StrandHairShadowDraws`). */
        uint32 getPublishedStrandHairShadowDraws() const { return _publishedStrandHairShadowDraws.load(); }
        /** @brief 마지막 프레임에 물을 누른 항적 원천 수입니다(감시 값 `Render.WaterRippleSources`). 끄거나 장치에 컴퓨트가 없으면 0 입니다. */
        uint32 getPublishedWaterRippleSources() const { return _publishedWaterRippleSources.load(); }
        /** @brief 이번 게임 인스턴스에서 디스패치한 물 잔물결 걸음 수입니다(감시 값 `Render.WaterRippleSteps`). */
        const DevCounter& getWaterRippleSteps() const { return _state._waterRipple.getStepCount(); }
        /** @brief 마지막 프레임에 머티리얼 변형 PSO 가 준비 전이라 기본 변형으로 대신 그린 배치 묶음 수와 그 누적입니다(감시 값 `Render.PSOBaseFallbackBatches*`). */
        uint32            getPublishedPSOBaseFallbackBatches() const { return _publishedPSOBaseFallbackBatches.load(); }
        const DevCounter& getPublishedPSOBaseFallbackBatchesTotal() const { return _publishedPSOBaseFallbackBatchesTotal; }
        /** @brief 마지막 프레임 주 시점의 패스 고르기가 뺀 패스 수입니다 — 화면에 없는 배치 종류 때문(`Render.VisibilitySkippedPasses`)과 출력을 읽는 쪽이 없어서(`Render.UnreadCulledPasses`). */
        uint32 getPublishedVisibilitySkippedPasses() const { return _publishedVisibilitySkippedPasses.load(); }
        uint32 getPublishedUnreadCulledPasses() const { return _publishedUnreadCulledPasses.load(); }
        /** @brief 마지막 프레임 주 시점에서 구운 대기 LUT 패스 수입니다(0..4, 감시 값 `Render.SkyLUTBakedPasses`). 대기 값 · 해 · 카메라가 그대로면 0 이다. */
        uint32 getPublishedSkyLUTBakedPasses() const { return _publishedSkyLUTBakedPasses.load(); }
        /** @brief 주 시점이 먼 구름 맵을 구운 횟수의 누적입니다(감시 값 `Render.CloudFarBakes`). 구름 · 빛 값이 그대로면 늘지 않는다. */
        uint32 getPublishedCloudFarBakes() const { return _publishedCloudFarBakes.load(); }
        /** @brief GPU 메시 입자의 되읽기입니다(감시 값 `VFX.GPUMesh*`). 게임 스레드는 원자값만 읽습니다(`hasValue` · `getEmitterCount` · `readCounts`). */
        const VFXGPUMeshReadback& getVFXGPUMeshReadback() const { return _state._vfxMeshReadback; }
        /** @brief 주 시점 GPU 컬링 통계(그린 · 후보 인스턴스 수, 몇 프레임 늦게 되읽은 값)입니다. 어느 스레드에서 불러도 됩니다(렌더 디버거). */
        RenderCullStats getCullStats() const { return _state._passVisibility.getCullStats(); }
        /** @brief 시점(주 시점 · 추가 뷰 · 그림자 · 비 가림)마다의 컬링 수를 복사합니다. `requestCullReasons` 를 부르는 동안만 채워진다. 어느 스레드에서 불러도 됩니다. */
        void copyViewCullStats( vector<RenderViewCullStats>& outListView ) const { _state._passVisibility.copyViewCullStats( outListView ); }
        /** @brief 컬링 통계의 빠진 수를 절두체 밖 · 가림으로 나눠 세 달라고 합니다(렌더 디버거 · 감시 값). 어느 스레드에서 불러도 됩니다. */
        void requestCullReasons() { _state._passVisibility.requestCullReasons(); }
        /** @brief 패스 빼기 판정의 누적 수를 읽는 자리입니다(감시 값 `Render.VisibilityFrustumOverrides` · `Render.VisibilityHiddenDrawnFrames`). 누적 칸은 원자라 어느 스레드에서 읽어도 됩니다. */
        const PassVisibilityReadback& getPassVisibility() const { return _state._passVisibility; }
        /** @brief GPU 프레임 시계입니다. 게임 스레드는 `getState` · `getLatest` 만 읽습니다(원자값, 락 없음). 원하는지는 패킷이 렌더 스레드로 나릅니다. */
        const GPUFrameTimer& getGPUFrameTimer() const { return _state._gpuFrameClock; }

        /** @brief 패스 타입에 해당하는 엔진 PSO 입니다. 없으면 0 입니다. */
        RHIPipelineStateHandle getEnginePSO( const hashed_string& passType ) const;
        /**
         * @brief 거르기 @p filter 의 패스가 이 배치를 그리는지 반환합니다. 패스가 머티리얼 define 으로 배치를 거르면(메시 외곽선) 퍼뮤테이션에 그 define 이 있어야 합니다.
         * @details 판정은 `MaterialPassFilter::shouldDraw` 하나로 한다. 머티리얼 PSO 변형과 셰이더 쿠커도 같은 판정을 쓴다. 드로우 루프(`FrameRecorder`)와 같은 함수다.
         */
        bool shouldDrawBatchInPass( const MaterialPassFilter& filter, const GPUMeshBatch& batch, const GPUMeshBatchBinding& binding ) const
        {
            return _passExecutor.shouldDrawBatchInPass( filter, batch, binding );
        }
        /**
         * @brief 뷰 대상(주 시점 · 추가 뷰)을 모두 버리고 주 시점을 새로 만듭니다 — 다음 프레임은 새 프로세스의 첫 프레임처럼 풀 · 시간 누적 기록(TAA · 노출 · 깊이 · 지터 순번)이 없다.
         * @details 시나리오 시작 프레임이 부른다(`IEngineRenderer::resetViewTargets`, 렌더 스레드). 프레임을 넘는 뷰 상태는 `FrameViewTarget` 멤버로만 두므로 새 멤버를 더해도 여기를 고치지 않는다
         *          (언리얼 `FSceneViewState` 를 버리는 자리). 디바이스 해제는 그 자원을 쓴 프레임의 GPU 완료 뒤로 미뤄진다(백엔드 해제 큐).
         */
        void resetViewTargets();
        /**
         * @brief 감시 값이 읽는 누적 카운터(대신 그린 묶음 · 풀 다시 만들기 · 패스 빼기 판정 · 물 잔물결 걸음)를 0 으로 돌립니다. 게임 인스턴스 경계의 렌더러 몫입니다(`EngineRenderer::resetGameInstanceState`).
         * @details 카운터는 원자라 게임 스레드에서 부릅니다. 부르는 쪽이 받은 패킷을 먼저 끝내 앞 인스턴스의 프레임이 뒤에 더하지 않게 합니다.
         *          시나리오 중간에도 불리는 `resetViewTargets` 와 나눈 까닭은, 그 자리에서 비우면 `atLeast` 로 기다리는 누적 감시 값이 처음부터 다시 세기 때문입니다.
         */
        void resetGameInstanceCounters();
        /** @brief 소유한 저장소의 머티리얼 변형 PSO 를 모두 놓고 그리기 캐시를 비웁니다(렌더 스레드). 다음 셋업이 쓰는 변형만 다시 만듭니다. 빌린 저장소는 소유자가 놓습니다. */
        void releaseMaterialPSOVariants();

    private:
        // ------------------------------------------------------------------------------
        // 4) 셋업: 패스 자원, 트랜지언트, 추가 뷰, 프레임 상수(기록 전)
        // ------------------------------------------------------------------------------
        /** @brief @p pipeline 으로 그래프 · 패스 자원 · 트랜지언트를 다시 짓습니다(`selectPipeline`). 읽지 못한 파이프라인이거나 패스가 없으면 false 입니다. */
        [[nodiscard]] bool rebuildPipeline( const RenderPipelineRequest& pipeline );
        /** @brief 패스용 상주 GPU 자원을 확보합니다. 패스 CB 링, 정점 변형 컴퓨트 CB(`FrameMeshDeformState::createConstantBuffers`), 엔진 PSO, Present 변형이 해당합니다. */
        void ensurePassResources();
        /** @brief 기능 표의 셋업 단계(기능 PSO 짓기 · 셰이더 데우기)를 돕니다. 패스 PSO 를 만든 뒤에 부른다. */
        void createFeaturePSOs();
        /** @brief 렌더러 기능 표(라이트 버퍼 · 안개 · 프로브 · 캔버스 · 입자 …)입니다. 기능은 단계마다 훅을 걸고, 기능끼리의 차례는 한 훅 안의 호출 순서로 적는다(FrameRenderer.cpp). */
        struct FeatureHooks;
        /** @brief 셋업 · 해제 단계 @p phase 의 훅을 기능 표의 줄 차례대로 부릅니다. 해제 단계 말고는 @p pDevice 가 없으면 아무것도 하지 않는다. */
        void runFeaturePhase( FrameFeaturePhase phase, IRHIDevice* pDevice );
        /** @brief 프레임 단계(`BeginRenderFrame` · `PreRenderFrame`) @p phase 의 훅을 줄 차례대로 부릅니다. 훅은 그래프 앞의 업로드 토큰 @p uploadPhase 를 받는다. */
        void runFrameFeaturePhase( FrameFeaturePhase phase, const RHIUploadPhase& uploadPhase );
        /**
         * @brief 패스용 상주 GPU 자원을 해제합니다. 디바이스가 없으면 각 자원이 핸들만 잊습니다.
         * @details 트랜지언트 크기를 따르는 자원(첨부, TAA 히스토리, Present 캡처)은 여기서 해제하지 않는다. 그것은 `releaseTransientResources` 의 몫이며,
         *          셰이더 핫 리로드처럼 패스 자원만 다시 만드는 경로에서는 이 자원이 다시 만들어지지 않기 때문이다.
         */
        void releasePassResources();
        /** @brief 프레임을 시작할 때마다 엔진 상수 링 커서를 되감고 시드를 0번 슬롯에 맞춥니다. */
        void resetEngineCbRing();
        /** @brief 이번 프레임의 출력 크기(`_state._outputWidth` · `_outputHeight`)를 정합니다 — 덮어쓴 크기가 있으면(0 이 아니면) 그 값, 없으면 백버퍼입니다. */
        void updateOutputSize( uint32 overrideWidth, uint32 overrideHeight );
        /** @brief 주 시점의 풀과 출력 크기를 따르는 자원을 맞춥니다. 풀 크기는 출력 크기(`updateOutputSize`) × 사각형 × 해상도 배율입니다. */
        void ensureTransientResources( const RHIUploadPhase& phase );
        /** @brief HDR 출력의 두 RT 를 지금 백버퍼 색 공간과 화면 크기에 맞추고, RT 가 바뀌면 렌더 타깃 목록을 다시 싣습니다. */
        void prepareDisplayEncode();
        /** @brief 추가 뷰 하나를 통째로 해제합니다. 트랜지언트, 컬링 상수 버퍼, 리스트, 빌린 렌더 텍스처가 해당합니다. */
        void releaseExtraView( FrameViewTarget& view );
        /** @brief 추가 뷰를 모두 놓고 목록에 주 시점만 남깁니다. */
        void releaseExtraViews();
        /** @brief 뷰 @p view 의 컬링 · 정렬 · 그림자 컬링 상수 버퍼를 갖춥니다(주 시점 · 추가 뷰 같음). 만들지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool ensureViewCullBuffers( FrameViewTarget& view );
        /** @brief 뷰 @p view 의 컬링 · 정렬 · 그림자 컬링 상수 버퍼를 놓습니다. */
        void releaseViewCullBuffers( FrameViewTarget& view );
        /**
         * @brief 이번 프레임의 추가 뷰 요청을 뷰 상태에 반영합니다. 새 뷰를 만들고, 사라진 뷰를 해제하고, 출력 텍스처, 풀 크기, 컬링 입력을 맞추고,
         *        GPUScene 의 컬링 슬롯 수를 정합니다. 업로드 전에(셋업 단계) 불러야 합니다. 버퍼와 텍스처 생성은 기록 중에 할 수 없습니다.
         */
        void prepareExtraViews( const RHIUploadPhase& phase, const vector<RenderViewRequest>& listRequest, const FrameViewResources::ViewPassSceneState& sceneState );
        /**
         * @brief 주 시점의 캐스케이드별 컬링 슬롯 수를 정하고 상수 버퍼를 맞춥니다(캐스케이드가 둘 이상이고, `RenderFrameSettings::_bShadowCascadeCulling` 이거나 점광 · 스폿 타일이 슬롯 상한을 넘을 때 켭니다).
         * @return 슬롯 수(0 이면 쓰지 않음)
         */
        uint32 prepareCascadeCullInputs();
        /** @brief 이번 프레임의 비 가림 맵을 준비합니다(`FrameRainOcclusion::beginFrame`) — 읽는 것(날씨 값 · 맵을 읽는 강수)이 있을 때만 그린다. 엔진 상수를 채우기 전에 부른다. */
        void prepareRainOcclusion( const RenderFramePacket& packet );
        /**
         * @brief 이번 프레임의 가상 그림자 페이지를 정합니다(`FrameVirtualShadow::beginFrame`) — 셰이더가 읽는 원소를 타일 원소 뒤에 붙인다. 그림자 배치 뒤, 라이트 버퍼를 채우기 전에 부른다.
         */
        void prepareVirtualShadow( const RenderFramePacket& packet );
        /**
         * @brief 점광 · 스폿 그림자 타일(점광은 큐브 면)마다의 컬링 슬롯을 맞춥니다(상수 버퍼 · 절두체 = 그 타일의 뷰-투영). 상한은 `RenderSettings::_shadowLocalCullSlotLimit`(감사 RN-5).
         * @return 이번 프레임에 자기 슬롯을 가진 타일 수(앞에서부터. 0 이면 모든 타일이 합친 칸)
         */
        uint32 prepareLocalShadowCullInputs();
        /**
         * @brief 컬링 슬롯 @p slotCount 개와 슬롯마다 그리는 패스 · 보는 레이어를 한 목록으로 GPUScene 에 넘깁니다(`GPUScene::setCullSlots`). 슬롯 번호를 정한 바로 뒤에 부른다.
         * @details 장면 슬롯은 뷰 카메라의 레이어(렌더 텍스처 뷰는 캡처 패스), 그림자 슬롯은 빛의 조명 채널(타일은 그 빛, 합친 칸은 그림자 빛 모두의 합), 비 가림 맵은 메인 패스 · 모든 레이어다.
         *          슬롯 밖 번호는 모든 구성에서 오류로 알린다(`SW_ENSURE`).
         */
        void assignCullSlotVisibility( uint32 slotCount );
        /** @brief 이 카메라 id 의 추가 뷰입니다. 없으면 새로 만들어 목록 끝에 붙입니다. */
        FrameViewTarget& getOrCreateExtraView( uint64 viewID );
        /** @brief 요청 하나로 추가 뷰 @p view(`getOrCreateExtraView` 가 준 것)를 준비합니다(설정 · 출력 · 렌더 텍스처 빌리기 · 컬링 상수버퍼 · 트랜지언트). 준비하지 못하면 이번 프레임에 그리지 않습니다. */
        void prepareExtraView( const RHIUploadPhase& phase, FrameViewTarget& view, const RenderViewRequest& request, const FrameViewResources::ViewPassSceneState& sceneState );
        /**
         * @brief 스냅샷에 든 이 뷰의 투명 순서를 뷰 자원(순번 테이블, 슬롯 스트림, 배치 순서)에 옮깁니다. 없으면 주 순서로 그립니다.
         * @details GPU 정렬 백엔드는 순번 테이블을 정렬 디스패치에 쓰고, 컬링이 없는 백엔드는 배치 안을 뷰 순서로 다시 배치한 슬롯 스트림을 드로우에 쓴다. 업로드 뒤, 기록 전에 부른다.
         */
        void applyViewTransparentOrder( const RHIUploadPhase& phase, FrameViewTarget& view );
        /** @brief 뷰 하나의 투명 순서 자원(순번 테이블, 슬롯 스트림)을 해제합니다. 디바이스가 없으면 핸들만 잊습니다. */
        void releaseViewTransparentOrder( FrameViewTarget& view );
        /** @brief 트랜지언트 텍스처를 해제합니다. */
        void releaseTransientResources();

        /**
         * @brief 엔진 상수 값(EngineConstantValues)을 채웁니다. 업로드와 바인딩은 ShaderParameterBinder 가 합니다.
         * @param mainViewProj 주 시점 카메라의 뷰-투영입니다. 카메라가 없는 프레임은 여기까지 오지 않습니다(기본 카메라로 대신 그리지 않는다).
         */
        void updateEngineConstants( const RHIUploadPhase& phase, FramePassContext& context, const float4x4& mainViewProj, const FrameViewResources::ViewPassSceneState& sceneState );
        /**
         * @brief 뷰 패스 고르기가 보는 이번 프레임의 씬 상태를 준비해 값으로 냅니다 — 주 시점과 추가 뷰가 같은 값을 쓴다. 프레임에 한 번, 스냅샷을 적용한 뒤 부른다.
         * @details 고르기는 이 값만 받는다 — 상태를 만드는 일(데칼 목록)이 이 안에 있어 고르기보다 늦게 준비한 상태(지난 프레임 값)를 읽을 수 없다.
         */
        [[nodiscard]] FrameViewResources::ViewPassSceneState prepareViewPassSceneState( const RHIUploadPhase& phase, const RenderFramePacket& packet );
        /**
         * @brief 프레임 공통 씬 상태(@p sceneState)를 뷰 하나의 절두체(@p frustum) · 렌더 레이어(@p viewLayerMask)로 좁힙니다 — CPU 가 그 프레임에 아는 것만 쓴다.
         * @details 데칼은 뷰 레이어에 들고 상자(`GPUDecal::overlaps`)가 닿는 것이 없으면, 접촉 그림자는 채널을 받은 빛이 닿는 구(`FrameShadowData::hasContactShadowsIn`)가 이 뷰의 절두체에 닿지 않으면 끈다.
         *          닿지 않으면 그 뷰의 화면에 덮거나 곱할 픽셀이 없어 그림이 바뀌지 않는다. 주 시점과 추가 뷰가 같은 함수를 쓴다.
         */
        [[nodiscard]] FrameViewResources::ViewPassSceneState narrowSceneStateToView( const FrameViewResources::ViewPassSceneState& sceneState, const Frustum& frustum, uint32 viewLayerMask ) const;

        /** @brief 이번 프레임의 하늘(`_state._frameSky` · `_state._bHasFrameSky`)을 정합니다. 씬 직접 경로와 패킷 경로가 같은 규칙으로 부릅니다. */
        void applyFrameSky( bool bHasSky, const SkyGradient& sky, const SkyLightConstants& skyLight );
        /**
         * @brief 실시간 라이트 프로브 갱신의 버퍼와 입력을 갖춥니다(`_state._listFrameRealtimeProbe`). 기록 전에 부릅니다 - 라이트 버퍼가 올라간 뒤(프로브 버퍼의 UAV가 정해진 뒤)다.
         * @details 못 켜는 이유(컴퓨트 PSO · 프로브 버퍼 UAV · 버퍼 할당)는 갱신기가 한 번만 오류로 남기고, 실시간 볼륨은 검게 남는다(베이크로 대신하지 않는다).
         */
        void prepareRealtimeProbes( const RHIUploadPhase& phase );
        /**
         * @brief 이번 프레임의 그림자 배치(`_state._frameShadow`)를 마무리합니다. 주 시점 그림자가 비어 있으면(게임 스레드가 배치를 만들지 않았다) 그림자 없는 뷰로 두고, 주 시점 뷰에 옮깁니다.
         * @details 라이트 버퍼 업로드보다 먼저 부른다 — 점광 · 스폿 타일 원소가 라이트 버퍼 꼬리에 붙는다.
         */
        void applyFrameShadow();

        // ------------------------------------------------------------------------------
        // 5) 업로드와 제출 — 기록은 패스 실행(`FrameRecorder`)이 한다
        // ------------------------------------------------------------------------------
        /**
         * @brief 그래프 앞 준비 단계의 끝입니다. 스냅샷을 GPU 로 올리고, 기록 전에 준비해야 하는 것(상수 버퍼 슬롯, 머티리얼 PSO, 기능 자원, 셰이더 메시지 선택)을 갖춥니다.
         * @details 업로드는 여기까지다. 토큰 @p phase 는 이 함수를 부른 구간과 함께 닫히고, 그 뒤에 `submitFrame` 이 그래프를 기록한다.
         */
        void prepareFrameUploads( const RHIUploadPhase& phase );
        /**
         * @brief 준비한 프레임의 그래프를 기록해 제출합니다(업로드 토큰은 이미 닫혔다 — 그래프 기록 구간이 그것을 본다).
         * @param pCallerName 오류 로그에 찍을 호출자 이름
         */
        [[nodiscard]] bool submitFrame( IRHIDevice* pDevice, const utf8* pCallerName );
        /** @brief `executePacket` 의 뒷부분(모듈 구간 안)입니다 — 그래프 묶기 · 풀 크기 · 씬 상태 · 패스 고르기 · 추가 뷰 · 프레임 준비를 하고 올려 제출합니다. */
        [[nodiscard]] bool drawPacket( IRHIDevice* pDevice, RenderFramePacket& packet );
        /**
         * @brief 라이트 버퍼를 올리고 뷰마다 라이트 그리드를 준비합니다. 업로드 전에, 추가 뷰가 정해진 뒤에 부릅니다(생산자는 `selectLightGridProducer`).
         * @details 라이트와 그림자 타일은 앞서 `GPULightBuffer::populate` 로 담겨 있어야 한다. 뷰의 그리드 번호는 `FrameViewTarget::_lightGridIndex` 에 남는다.
         *          GPU 생산자면 그리드 채우기는 커맨드 리스트가 열린 뒤 `dispatchLightGrid` 가 한다.
         */
        void updateLightBuffer( const RHIUploadPhase& phase );
        /**
         * @brief (셋업) 이번 프레임 데칼의 텍스처를 풀어(`_pathTextures` — 읽는 중이면 그 데칼은 빠진다) 그리기 목록(`_listFrameDecalDraw`)을 만들고, 원소를 데칼 구조 버퍼(`FrameRenderState::_decalBuffer`)에 한 번 올립니다.
         * @details 데칼이 있는데 파이프라인에 Decal 패스가 없으면(포워드) 한 번 경고한다 — 덮을 G버퍼가 없다. 버퍼를 못 만들거나 못 올리면 그리기 목록을 비운다.
         *          @p packet 의 주 시점과 그리는 추가 뷰 어디에도 닿지 않는 데칼(`GPUDecal::overlapsAny`)은 목록에 넣지 않는다 — 올리는 바이트와 그리는 인스턴스가 씬의 데칼 수가 아니라
         *          보이는 수를 따른다(언리얼이 뷰마다 보이는 데칼 목록을 만드는 자리). 텍스처는 거르기 전에 청해, 카메라가 돌 때 다시 읽느라 데칼이 늦게 뜨지 않는다.
         */
        void prepareFrameDecals( const RHIUploadPhase& phase, const RenderFramePacket& packet );
        /**
         * @brief (셋업) 이번 프레임 지역 안개 볼륨 가운데 주 시점 화면에 걸린 것을 상한(`VolumetricFogSettings::_maxLocalVolumeCount`)까지 구조 버퍼(`FrameRenderState::_localFogVolumeBuffer`)에 올립니다.
         * @details 볼륨 안개가 돌지 않는 프레임은 올리지 않는다. 올린 수는 froxel 주입 상수(`FrameFog::setLocalVolumeCount`)로 간다 — 0 이면 셰이더가 버퍼를 읽지 않는다.
         */
        void uploadLocalFogVolumes( const RHIUploadPhase& phase, const float4x4& mainViewProj, bool bVolumetricFog );
        /** @brief GPU 장면(인스턴스 · 배치 표)을 올립니다 — 간접 인자 방식 · 모프 풀 · 정점 풀을 먼저 맞춘다(그리는 패킷 · 그리지 않는 패킷 공통). */
        void uploadGPUScene( const RHIUploadPhase& phase );
        /**
         * @brief 이번 프레임의 라이트 그리드 생산자입니다. 진단 정책(`RenderDiagnosticsPolicy::_lightGridProducer`, 기본 GPU)이 고르고, Shipping 은 GPU 로 고정입니다.
         * @details GPU 를 골랐는데 컴퓨트 PSO 가 없으면 오류를 한 번 남기고 그리드 없이 그린다 — 채우지 않은 그리드 버퍼를 셰이더가 읽게 두지 않는다.
         */
        LightGridProducer selectLightGridProducer();

        // ------------------------------------------------------------------------------
        // 6) 어태치먼트 · PSO
        // ------------------------------------------------------------------------------
        /** @brief 이번 프레임에 그리는 뷰들의 보기 모드를 비트 집합으로 모읍니다(주 시점은 늘 들어갑니다). */
        uint32 collectFrameViewModeMask() const;
        /** @brief `setViewMode` · `setSceneViewMode` 가 받을 모드인지 봅니다. 보기 모드가 아니거나 그릴 수 없으면 @p pCaller 이름으로 오류를 남기고 false 입니다. */
        [[nodiscard]] bool acceptViewMode( RenderViewMode viewMode, const utf8* pCaller ) const;

    private:
        IRHIDevice* _pDevice;
        /** @brief 셋업이 채우고 패스 기록이 읽는 프레임 데이터(GPUScene · 그래프 · 뷰 · 라이트 · 그림자 · 하늘 · 엔진 상수 링 · 캔버스 · 입자)입니다. 협력 객체가 참조하므로 그들보다 앞에 선언한다. */
        FrameRenderState    _state;
        RenderPipelineAsset _pipelineResource;
        /**
         * @brief 이 렌더러의 PSO(엔진 패스 · 출력 · 머티리얼 변형 · 입자)를 만들고 찾는 관리자입니다. 미리보기 씬 렌더러는 주 렌더러의 저장소를 빌린다(`shareCache`).
         * @details `_pipelineResource` · `_gpuScene` 을 참조로 읽으므로 그 둘보다 뒤에 선언한다. 언리얼이 PSO 조립을 메시 패스 프로세서 · PSO 캐시로 렌더러 밖에 두는 것과 같다.
         */
        PROPERTY( Transient )
        FramePSOManager _psoManager;
        /**
         * @brief 후처리 효과 셋(자동 노출 · FSR 1 업스케일 · 안개와 볼륨 안개)의 셋업과 기록입니다. 지금 그리는 뷰는 인자로 넘긴다.
         * @details `_psoManager` 를 참조로 읽으므로 그 뒤에 선언한다. 언리얼의 효과별 `AddXxxPass` 처럼 장면 렌더러 밖에 둔다.
         */
        FrameAutoExposure         _autoExposure;
        FrameUpscale              _upscale;
        FrameFog                  _fog;
        FramePostProcessMaterials _postProcessMaterials; ///< 후처리 머티리얼의 원소 버퍼 · PSO(뷰마다 셋업에서 `prepareView`)
        /**
         * @brief 모듈 렌더 확장의 프레임 받아들이기(확장 훅 · 프록시 요소 · 패스 선언 검사 · 프로그램 PSO · 임시 텍스처 · 요소 메시)입니다. 그래프에 묶고 기록하는 일은 패스 실행(`_passExecutor`)이 한다.
         * @details `_psoManager` 를 참조로 쓰므로 그 뒤에 선언한다. 언리얼 `FSceneViewExtensions` 가 확장을 모으고 장면 렌더러가 훅 자리마다 부르는 나눔과 같다.
         */
        FrameExtensionPasses _extensionHost;
        /**
         * @brief 뷰(`FrameViewTarget`)의 GPU 자원 수명 — 트랜지언트 풀, TAA · 깊이 히스토리, 가림 타일, 프레임마다의 패스 고르기입니다.
         * @details `_autoExposure` · `_upscale` 을 참조로 쓰므로(뷰의 노출 기록 · 업스케일 중간 RT 를 함께 놓는다) 그 뒤에 선언한다.
         */
        FrameViewResources    _viewResources;
        RenderPipelineRequest _pipeline; ///< 마지막으로 받은 파이프라인 — 화면 밖 렌더러가 이어받는다

        uint32           _lastPendingPSOBatchCount;  ///< 마지막 프레임의 값입니다(getLastPendingPSOBatchCount).
        uint32           _lastBuildingPSOBatchCount; ///< 마지막 프레임의 값입니다(getLastBuildingPSOBatchCount).
        uint32           _lastFailedBatchCount;      ///< 마지막 프레임의 값입니다(getLastFailedBatchCount).
        uint8            _bOffscreenRenderer;        ///< 화면이 없는 미리보기 렌더러다(`initializeOffscreen`) — 화면 출력(HDR 의 두 RT)을 짓지 않는다
        vector<float4x4> _listScratchGridViewProj;   ///< 라이트 그리드를 만들 뷰의 뷰-투영(프레임마다 다시 쓴다)
        /// @brief GPU 방출기의 파티클 라이트 슬롯 범위입니다. 라이트 버퍼의 GPU 구간 크기를 정하는 데만 쓴다(범위는 시뮬레이션이 같은 함수로 다시 얻는다).
        vector<VFXGPULightRange> _listScratchGPULightRange;
        /// @brief 컬링이 없는 백엔드에서 추가 뷰의 꼬리 슬롯을 만드는 임시 배열입니다(`applyViewTransparentOrder`, 뷰마다 다시 쓴다).
        vector<uint32> _listScratchTailSlot;

        /// @brief 캡처 · 되읽기입니다(개발 도구가 없는 구성은 nullptr). `_pDevice` · 주 시점 풀 · 파이프라인을 빌려 쓰므로 그 셋보다 뒤에 선언한다.
        unique_ptr<IFrameCapture> _pCapture;
        /// @brief HDR 화면 출력입니다. HDR 이면 장면 출력 RT · SDR UI RT 를 갖고 끝에 합성 · 인코딩한다 — `_pDevice` · `_psoManager` 를 참조하므로 그 뒤에 선언한다.
        PROPERTY( Transient )
        FrameDisplayEncode _displayEncode;
        /**
         * @brief 패스 실행 — 프레임 그래프, 그래프 콜백과 패스별 기록, 드로우, 뷰별 커맨드 리스트 제출입니다. 셋업이 끝난 뒤 `submitGraph` 로 넘긴다.
         * @details 프레임 데이터(`_state`)와 협력 객체(`_psoManager` · `_autoExposure` · `_upscale` · `_fog` · `_extensionHost` · `_pCapture` · `_displayEncode`)를 참조로 쓰므로 그들보다 뒤에 선언한다.
         *          언리얼 `FSceneRenderer::Render` 가 뷰마다 RDG 패스를 더하고 실행하는 자리다.
         */
        FrameRecorder             _passExecutor;
        FrameRendererDependencies _host; ///< 주 렌더러만 하는 일의 상대(`linkDependencies`). 화면 밖 렌더러는 비어 있다
        string                    _statusMessage;
        RHITextureHandle          _publishedDisplaySceneTarget; ///< 렌더 타깃 목록에 마지막으로 실은 HDR 장면 출력 RT — 바뀌면 목록을 다시 공개한다(그 RT 는 풀과 따로 만든다)

        // 아래는 8바이트보다 작은 필드다. 사이에 끼면 패딩이 생기므로 큰 것부터 두고 작은 것을 끝에 모은다.
        atomic<FrameRendererStatus> _status;                                              ///< 렌더 스레드가 파이프라인을 고칠 때 쓰고, 게임 스레드의 화면 출력 적용(`EngineRenderer::applyDisplayOutput`)이 읽는다
        RHIFormat                   _passResourcesBackBufferFormat{ RHIFormat::Unknown }; ///< 출력 패스 PSO 를 만든 백버퍼 형식 — 바뀌면 `ensurePassResources` 가 빠진 변형을 더한다
        uint8                       _bCallbacksBound        : 1;
        uint8                       _bPassResourcesReady    : 1;
        uint8                       _bPassResourcesNanCheck : 1; ///< 패스 자원을 맞춘 NaN 감시 정책 — 바뀌면 `ensurePassResources` 가 카운터와 진단 PSO 를 다시 맞춘다
        /**
         * @brief 주 출력의 보기 모드입니다.
         * @details 게임 스레드(패킷)와 직접 경로가 프레임 시작에 읽어 뷰 설정에 싣고, 드로우는 뷰 설정만 본다. 쓰는 쪽이 다른 스레드이므로 atomic 이다.
         */
        atomic<RenderViewMode> _viewMode;
        /** @brief 에디터 씬 뷰의 보기 모드입니다. UI 스레드가 쓰고, 게임 스레드가 패킷을 만들 때 읽습니다. 씬 뷰 툴바가 바꾸는 도구 상태라 자동화 단계 사이에 Lit 으로 돌아간다. */
        ToolState<RenderViewMode> _sceneViewMode;
        /// @brief 이 파이프라인이 그릴 수 있는 보기 모드의 비트(`1 << RenderViewMode`, `RenderPipelineAsset::supportsViewMode`)입니다. 렌더 스레드가 파이프라인을 고칠 때 쓰고 에디터가 읽는다.
        atomic<uint32> _supportedViewModeMask;
        /// @brief 주 시점의 마지막 프레임 사각형 · 풀 너비(px), 풀을 다시 만든 누적 횟수, 가림 타일을 지었는지입니다 — 렌더 스레드가 올리고 감시 값(`RendererWatches.cpp`)이 읽는다.
        atomic<uint32> _publishedViewRectWidth;
        atomic<uint32> _publishedViewRectHeight;
        atomic<uint32> _publishedViewPoolWidth;
        atomic<uint32> _publishedPSOBaseFallbackBatches;  ///< 마지막 프레임에 기본 변형으로 대신 그린 배치 묶음 수(감시 값 `Render.PSOBaseFallbackBatches`)
        atomic<uint32> _publishedVisibilitySkippedPasses; ///< 마지막 프레임 주 시점에서 화면에 없는 배치 종류 때문에 뺀 패스 수(`Render.VisibilitySkippedPasses`)
        atomic<uint32> _publishedUnreadCulledPasses;      ///< 마지막 프레임 주 시점에서 출력을 읽는 쪽이 없어 뺀 패스 수(`Render.UnreadCulledPasses`)
        atomic<uint32> _publishedSkyLUTBakedPasses;       ///< 마지막 프레임 주 시점에서 구운 대기 LUT 패스 수(`Render.SkyLUTBakedPasses`)
        atomic<uint32> _publishedCloudFarBakes;           ///< 주 시점이 먼 구름 맵을 구운 횟수의 누적(`Render.CloudFarBakes`)
        atomic<uint32> _publishedMeshletDraws;            ///< 마지막 프레임 주 시점에서 meshlet 인자로 낸 간접 드로우 수(`Render.MeshletDraws`)
        atomic<uint32> _publishedMeshletShadowDraws;      ///< 그림자 캐스케이드 몫(`Render.MeshletShadowDraws`)
        atomic<uint32> _publishedVirtualShadowPages;      ///< 마지막 프레임에 풀에 있던 가상 그림자 페이지 수(`Render.VirtualShadowPages`)
        atomic<uint32> _publishedVirtualShadowPagesDrawn; ///< 마지막 프레임에 그린 가상 그림자 페이지 수(`Render.VirtualShadowPagesDrawn`)
        atomic<uint32> _publishedStrandHairStrands;       ///< 마지막 프레임에 시뮬레이션한 가닥 머리카락 수(`Render.StrandHairStrands`)
        DevCounter     _publishedViewTransientRebuildCount;
        DevCounter     _publishedPSOBaseFallbackBatchesTotal; ///< 기동 뒤 기본 변형으로 대신 그린 묶음의 누적 수(`Render.PSOBaseFallbackBatchesTotal`)
        atomic<uint8>  _publishedOcclusionTilesBuilt;
        atomic<uint8>  _publishedOcclusionTwoPhase;
        atomic<uint8>  _publishedOcclusionLatePhase;
        atomic<uint32> _publishedStrandHairShadowDraws; ///< 마지막 프레임에 가닥 머리카락을 그린 그림자 타일 수(`Render.StrandHairShadowDraws`)
        atomic<uint32> _publishedWaterRippleSources;    ///< 마지막 프레임의 잔물결 걸음이 받은 항적 원천 수(`Render.WaterRippleSources`)

        SW_SUBSYSTEM_SLOT( FrameRenderer, Optional, HostOnly );
    };
} // namespace sw
