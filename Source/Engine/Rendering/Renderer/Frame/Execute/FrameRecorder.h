/**
 * @file FrameRecorder.h
 * @brief 한 프레임의 기록과 제출입니다 — 프레임 그래프(변형 · 컬링 · 라이트 그리드 · 깊이 히스토리 · HZB), 그래프 패스 콜백과 패스별 실행, 드로우, 뷰별 커맨드 리스트 제출.
 * @details 렌더러(`FrameRenderer`)가 셋업(스냅샷 받기 · 업로드 · 뷰 준비 · PSO 준비)을 끝낸 뒤 `submitGraph` 를 부르면 여기서 기록이 시작된다.
 *          프레임 데이터(`FrameRenderState`)는 렌더러가 소유하고 이 객체는 참조로 읽는다. 언리얼 `FSceneRenderer::Render` 가 뷰마다 RDG 패스(람다)를 더하고
 *          실행하는 자리와 같다 — 패스는 패스 컨텍스트(`FramePassContext`)와 지금 그리는 뷰(`FrameViewTarget`)만 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/LinearAllocator.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/RHI/RHIBufferTransitionBatch.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/FramePassContext.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Rendering/Renderer/Frame/Resource/TransientAttachmentPool.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshBatchBinding.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CanvasDrawList;
    class ExtensionConstant;
    class FrameExtensionPasses;
    struct ExtensionFramePass;
    struct FrameRenderState;
    class IFrameCapture;
    class FrameDisplayEncode;
    class FrameAutoExposure;
    class FrameFog;
    class FrameUpscale;
    class FramePSOManager;
    struct GPUMeshBatchPSO;
    class IRHICommandList;
    class IRHIDevice;
    class IRenderDebugHook;
    class RenderPipelineAsset;
    struct RHISurfaceRotation;
    class SharedConstantBufferTable;
    enum class EngineConstantBuffer : uint8;
    enum class RHISurfaceTransform : uint8;

    /**
     * @class FramePassContextSlots
     * @brief 그래프 패스 번호마다의 패스 컨텍스트 칸입니다. 칸 수는 기록 밖(`ensureCount`)에서만 늘리고, 병렬 기록의 워커는 제 칸(`getSlot`)만 고칩니다.
     * @details 칸마다 따로 잡아 두어 칸을 고쳐도 칸 목록은 읽기만 한다. `vector<FramePassContext>` 의 비-const 인덱싱은 컨테이너 레이스 탐지기가 목록 쓰기로 잡아,
     *          칸이 달라도 워커 둘이 들어오면 울렸다. 늘려도 있던 칸은 옮기지 않아 그 주소와 안의 용량(값 목록 · 레지스트리)이 남는다.
     */
    class FramePassContextSlots
    {
    public:
        /** @brief 칸을 @p count 개 이상으로 늘립니다. 기록 밖에서만 부릅니다(기록 중에 늘리면 워커가 읽는 목록을 바꾼다). */
        void ensureCount( size_t count )
        {
            while ( _listSlot.size() < count )
            {
                _listSlot.push_back( make_unique<FramePassContext>() );
            }
        }
        size_t size() const { return _listSlot.size(); }
        /** @brief 칸 @p index 입니다. 목록은 읽기만 하므로 여러 워커가 서로 다른 칸을 함께 받아도 된다. */
        FramePassContext& getSlot( size_t index ) const
        {
            SW_ASSERT( index < _listSlot.size() );
            return *_listSlot[index];
        }

    private:
        vector<unique_ptr<FramePassContext>> _listSlot;
    };

    /**
     * @class FrameRecorder
     * @brief 렌더러가 소유하는 패스 실행기입니다. 프레임 데이터와 협력 객체(PSO · 후처리 · 확장 · 캡처)를 참조로 받고, 기록에만 쓰는 상태(커맨드 리스트 · 패스 컨텍스트 슬롯 ·
     *        래치 · 컬링 자리표 · 가림 되읽기 · GPU assert · NaN 감시)를 가집니다.
     * @details 디바이스는 렌더러의 `_pDevice` 변수를 참조한다(다른 협력 객체와 같다). 그래프 콜백은 `RenderGraphPassContext` 만 받으므로 지금 그리는 뷰는
     *          이 객체가 기억한다(`_pActiveView` — 프레임 밖에서는 늘 주 시점). 뷰를 바꾸는 곳은 `renderExtraView` 하나다.
     *          셋업이 쓰는 뷰 상수(`applyViewEngineConstants` · `applyViewProjection`)는 뷰를 인자로 받는다.
     */
    REFLECT( DevOnly )
    class SW_API FrameRecorder
    {
    public:
        REFLECT_BODY( DevOnly );
        /** @brief 개발 검사 셋입니다(렌더 타깃 목록 공개 · 렌더 스레드 프레임 끝). 개발 도구가 없는 구성은 nullptr 입니다. */
        [[nodiscard]] IRenderDebugHook* findDebugChecks() const { return _pDebugChecks.get(); }

        FrameRecorder( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, FrameRenderState& state, FramePSOManager& psoManager,
                       FrameAutoExposure& autoExposure, FrameUpscale& upscale, FrameFog& fog, FrameExtensionPasses& extensionHost, IFrameCapture* pCapture,
                       FrameDisplayEncode& displayEncode );
        ~FrameRecorder(); ///< 밖에 둔다 — 내보내는 클래스의 소멸자는 쓰는 곳마다 만들어져 앞선 선언만 본 `unique_ptr<IRHICommandList>` 을 지우지 못한다
        FrameRecorder( const FrameRecorder& )            = delete;
        FrameRecorder& operator=( const FrameRecorder& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) 수명: 상주 자원과 디바이스
        // ------------------------------------------------------------------------------
        /** @brief 기록이 쓰는 상주 자원(GPU assert 링 · NaN 감시 · 정렬 · 컬링 자리표)을 만듭니다. assert 링을 만들지 못하면 멈춥니다(폴백 없음). 엔진 PSO 보다 먼저 부릅니다. */
        void ensureResources();
        /** @brief NaN 감시의 카운터를 진단 정책에 맞춥니다(켜졌으면 만들고 꺼졌으면 놓는다). 켜졌는데 만들지 못하면 멈춥니다. 개발 도구가 없으면 아무것도 하지 않습니다. */
        void ensureNanCheck();
        /** @brief 상주 자원과 가림 되읽기 · 우편함을 놓습니다. 디바이스가 없으면 핸들만 잊습니다. */
        void releaseResources();
        /** @brief 디바이스가 바뀌거나 내려갈 때 프레임 리스트와 그래프 실행 상태(이름별 리소스 상태)를 버립니다 — 새 디바이스의 텍스처는 다시 Undefined 다. */
        void clearDevice();

        // ------------------------------------------------------------------------------
        // 2) 셋업이 부르는 준비(기록 전)
        // ------------------------------------------------------------------------------
        /**
         * @brief 파이프라인 패스와 모듈 확장 패스를 뷰 그래프 노드로, 프레임 패스를 프레임 그래프 노드로 묶고 컴파일합니다. 둘 다 컴파일했으면 true 입니다(렌더러가 "묶였다" 를 적는다).
         * @details 뷰 그래프 콜백은 이 객체의 `onGraphPassExecute` · `onGraphLevelPrologue`, 프레임 그래프 콜백은 `onFrameGraphPassExecute` 다.
         */
        [[nodiscard]] bool registerPassCallbacks();
        /** @brief 프레임 패스의 실행(`_listFramePass` 의 종류마다)입니다. 렌더러가 업로드 전에 묻는 값(`usesGPUGeneratedCommands` · 모프 풀 · VFX 입력)도 여기에 있다. */
        FramePassRecorder&       getFramePassRecorder() { return _framePassRecorder; }
        const FramePassRecorder& getFramePassRecorder() const { return _framePassRecorder; }
        /** @brief 이번 프레임 한 뷰의 그림자 패스가 그리는 타일 수입니다(상수 버퍼 링 용량 산정). */
        uint32 computeShadowTileCountPerView() const;
        /**
         * @brief 풀스크린 패스가 이 역할의 입력을 바인딩하지 않게 합니다. 언리얼의 r.AmbientOcclusion.Levels=0 같은 쇼 플래그입니다.
         * @details 셰이더는 그 인덱스를 kInvalidIndex 로 읽고 폴백한다(AO 는 1). 같은 프레임 안에서 "이 입력이 실제로 이미지를 바꾸는가" 를 비교할 수 있다.
         *          입력을 매 프레임 계산하기만 하고 화면에는 쓰지 않는 결함을 픽셀로 잡는다.
         */
        void setInputRoleEnabled( EngineTextureRole role, bool bEnabled );
        /**
         * @brief 거르기 @p filter 의 패스가 이 배치를 그리는지 반환합니다. 패스가 머티리얼 define 으로 배치를 거르면(메시 외곽선) 퍼뮤테이션에 그 define 이 있어야 합니다.
         * @details 판정은 `MaterialPassFilter::shouldDraw` 하나로 한다. 머티리얼 PSO 변형과 셰이더 쿠커도 같은 판정을 쓴다. 거르기는 패스 서술의 것이다(`RenderGraphPassDesc::_resolvedMaterialFilter`).
         */
        bool shouldDrawBatchInPass( const MaterialPassFilter& filter, const GPUMeshBatch& batch, const GPUMeshBatchBinding& binding ) const;
        /**
         * @brief 파이프라인 패스 번호 @p passIndex(`RenderPipelineDesc::_listPass` 의 차례)가 이번 뷰에서 비활성이면 true 입니다(꺼진 효과 · 그릴 것 없는 덧그리기 · 읽는 쪽이 없는 패스)
         *        — 뷰 패스 고르기의 결과(`FrameViewTarget::_listPassDisabled`)를 그대로 읽는다.
         * @details 덧그리는 패스(SSR · 왜곡 누적 · 왜곡 적용)의 실행이 따로 판정하지 않는다 — 판정이 둘이면 고르기가 뺀 사본을 실행이 읽거나, 실행이 쉬는데 사본을 만든다.
         *          실행 계획(`selectGraphPlan`)이 이 판정으로 패스를 뺀다.
         */
        bool isPassDisabledInView( uint32 passIndex ) const;
        /**
         * @brief 파이프라인 패스 @p pPass(`RenderPipelineAsset::findUniquePass<종류>()` 의 답)가 이번 뷰에서 켜져 있으면 true 입니다. nullptr(그 종류를 선언하지 않음)이면 false 다.
         * @details 종류를 받지 않고 패스를 받는다 — 여러 번 둘 수 있는 종류는 `findUniquePass<종류>` 가 컴파일 오류로 거절해, 그 종류를 넣어 조용히 false 가 되는 길이 없다.
         */
        bool isPassEnabledInView( const RenderGraphPassDesc* pPass ) const;
        /** @brief 그림자 캐시의 거르기(@p filter)가 이 배치를 그리게 하면 true 입니다(`GPUMeshBatch::_bStaticShadowCaster`). */
        static bool shouldDrawCasterBatch( ShadowCasterFilter filter, const GPUMeshBatch& batch );
        /**
         * @brief 패스의 강조 방식 비트(@p passHighlightStyles, `RenderPassKindInfo::getHighlightStyleMask`)가 이 배치를 그리게 하면 true 입니다. 0 이면 강조 패스가 아니라 늘 그린다.
         * @details 그 방식의 인스턴스가 없는 배치는 간접 인자를 내지 않는다(`GPUMeshBatch::_highlightStyleMask`). GPU 컬링 길과 CPU 개수 길이 같은 드로우 루프라 둘 다 이 판정으로 거른다.
         */
        static bool shouldDrawHighlightBatch( uint8 passHighlightStyles, const GPUMeshBatch& batch );
        /**
         * @brief 뷰의 머티리얼 텍스처 밉 바이어스 log2( @p renderHeight / @p outputHeight ) 입니다 — 같으면 0(골든 그대로), 줄여 그리면 음수다. 어느 쪽이 0 이면 0 입니다(테스트가 불러 공개).
         * @details 렌더 해상도를 줄여 키우는(업스케일) 뷰가 텍스처를 출력 해상도만큼 선명하게 읽게 한다(감사 R-15). 언리얼 `r.ViewTextureMipBias.Min` · `MaterialTextureMipBias`
         *          (TSR · DLSS 가 log2(렌더 / 출력) 를 더한다), AMD FSR 1 의 권장(음수 밉 바이어스 log2(렌더 / 출력))과 같은 식이다. 셰이더는 픽셀 단계 머티리얼 샘플에만 더한다
         *          (`MaterialTexture::sampleIndexTexture`, PassCB `g_TextureMipBias.x`).
         */
        [[nodiscard]] static float32 computeTextureMipBias( uint32 renderHeight, uint32 outputHeight );
        /**
         * @brief 역할 칸 @p role 에 @p width × @p height 첨부를 걸 때 따라 채우는 텍셀 값(1/w, 1/h, w, h)입니다. PassCB 칸(`g_SourceTexel`)은 원본 역할에만 있다(테스트가 불러 공개).
         * @details 값은 첨부 이름이 아니라 걸린 역할을 따른다. 그래서 `_listInputRole` 로 원본에 건 입력(블룸 둘째 다운 단계의 BloomBright)도 칸을 더하지 않고 받는다.
         *          다른 역할의 크기는 셰이더가 `Bindless::getEngineTextureSize( SW_ENGINE_ROLE( 역할 ) )` 로 읽는다(네이티브 · 에뮬 둘 다). 크기를 모르면(0) 비어 있다.
         */
        [[nodiscard]] static optional<float4> computeRoleTexel( EngineTextureRole role, uint32 width, uint32 height );

        // ------------------------------------------------------------------------------
        // 3) 뷰 엔진 상수(셋업의 주 시점 시드와 추가 뷰 기록이 함께 쓴다)
        // ------------------------------------------------------------------------------
        /** @brief 뷰 하나의 방향광 그림자 상수(`g_LightViewProj` · `g_ShadowParams` · `g_ShadowCascadeLayout` · `g_ShadowCascade0..3`)를 엔진 상수에, 기준 볼륨을 그리기 루트 행렬에 씁니다. */
        void applyViewShadowConstants( FramePassContext& context, const ViewShadowData& shadow ) const;
        /** @brief 뷰 @p view 에 따라 달라지는 엔진 상수를 채웁니다. 외곽선 텍셀 크기, 카메라 후처리 · 렌즈 값, 패스 플래그(후처리 끄기)가 해당합니다. */
        void applyViewEngineConstants( FramePassContext& context, FrameViewTarget& view );
        /**
         * @brief 뷰 @p view 의 뷰-투영 행렬과 그 역행렬을 함께 적용합니다. 그 뷰의 컬링 입력과 지난 뷰-투영(`_previousViewProj`)도 함께 바꿉니다.
         * @details 둘을 따로 채우면 언젠가 한쪽만 갱신된다. 그러면 디퍼드가 복원한 월드 위치가
         *          지난 프레임의 카메라를 가리키고, 증상은 "빛이 한 프레임 늦게 따라온다" 로 나타난다.
         */
        void applyViewProjection( FramePassContext& context, FrameViewTarget& view, const float4x4& viewProj );
        /** @brief 주 시점의 이번 프레임 기록 상태(첨부 클리어 기록 · 깊이 프리패스 표시)를 비웁니다. 셋업이 프레임 시작에 부릅니다. */
        void resetViewRecordState();

        // ------------------------------------------------------------------------------
        // 4) 커맨드 리스트와 그래프 제출
        // ------------------------------------------------------------------------------
        /**
         * @brief execute() 와 executePacket() 이 공통으로 쓰는 함수입니다. commandList 를 준비하고 device 에 연결합니다.
         * @param pCallerName 오류 로그에 찍을 호출자 이름
         * @return 성공하면 true 입니다. false 면 호출자가 바로 반환해야 합니다.
         */
        [[nodiscard]] bool prepareCommandList( IRHIDevice* pDevice, const utf8* pCallerName );
        /**
         * @brief 프레임 그래프를 기록해 내고, 렌더 텍스처 뷰 · 주 시점 · 화면 사각형 뷰 · 호스트 타깃 뷰 순서로 그래프를 기록해 제출합니다.
         * @return 주 시점 그래프 실행의 결과
         */
        [[nodiscard]] bool submitGraph( IRHIDevice* pDevice );

        // ------------------------------------------------------------------------------
        // 5) 조회
        // ------------------------------------------------------------------------------
        /** @brief 주 시점 가림 타일을 몇 프레임 늦게 되읽은 가장 최근 사본입니다(`FrameRenderer::getOcclusionSnapshot`). 어느 스레드에서 불러도 됩니다. */
        shared_ptr<const OcclusionTileSnapshot> getOcclusionSnapshot() const { return _framePassRecorder.getOcclusionSnapshot(); }
        /**
         * @brief 지난 `submitGraph` 가 PSO 가 아직 만드는 중이라 건너뛰었거나 기본 변형으로 대신 그린 배치 묶음 수입니다. 0 이 아니면 그 프레임은 다 그린 그림이 아니다.
         * @details 직전 변형으로 그린 묶음(런타임 스위치)은 세지 않는다 — 그 그림은 바꾸기 전 그림이라 사진이 기다릴 까닭이 없다(material_switch 시나리오).
         */
        uint32 getPendingPSOBatchCount() const { return _pendingPSOBatchCount.load( std::memory_order_relaxed ) + _baseFallbackPSOBatchCount.load( std::memory_order_relaxed ); }
        /**
         * @brief 지난 `submitGraph` 가 그리지 못한 배치 묶음 수입니다 — PSO 를 만들지 못했거나 그릴 자원이 없어 버렸다. 기다려도 그려지지 않으니 `getPendingPSOBatchCount` 와 따로 센다.
         * @details 버리는 자리는 모두 오류를 남긴다. 패스 PSO 가 없는 패스는 세지 않는다 — 디바이스 능력에 따라 만들지 않는 패스가 있다.
         */
        uint32 getFailedBatchCount() const { return _failedBatchCount.load( std::memory_order_relaxed ); }
        /**
         * @brief 지난 `submitGraph` 에서 PSO 를 아직 만드는 중이던 배치 묶음 수입니다 — 건너뛴 것과 직전 · 기본 변형으로 대신 그린 것을 모두 셉니다.
         * @details 한 번 그려 오래 남기는 그림(그림자 캐시 층 · 에디터 썸네일)은 이것이 0 이어야 한다. 직전 변형으로 그린 그림을 굳히면 바뀐 머티리얼이 옛 모습으로 남는다.
         */
        uint32 getBuildingPSOBatchCount() const { return _pendingPSOBatchCount.load( std::memory_order_relaxed ) + _fallbackPSOBatchCount.load( std::memory_order_relaxed ); }
        /** @brief 지난 `submitGraph` 가 기본 변형으로 대신 그린 배치 묶음 수입니다(감시 값 `Render.PSOBaseFallbackBatches`). */
        uint32 getBaseFallbackPSOBatchCount() const { return _baseFallbackPSOBatchCount.load( std::memory_order_relaxed ); }
        /** @brief 지난 `submitGraph` 가 meshlet 인자로 낸 간접 드로우 수입니다(감시 값 `Render.MeshletDraws`). 컬링이 인자를 써도 그리는 쪽이 배치 인자를 쓰면 0 이다. */
        uint32 getMeshletDrawCount() const { return _meshletDrawCount.load( std::memory_order_relaxed ); }
        /** @brief 지난 `submitGraph` 가 그림자 캐스케이드 슬롯의 meshlet 인자로 낸 간접 드로우 수입니다(감시 값 `Render.MeshletShadowDraws`). */
        uint32 getMeshletShadowDrawCount() const { return _meshletShadowDrawCount.load( std::memory_order_relaxed ); }

    private:
        friend class ExtensionPassContext;

        /** @brief 주 출력에 그리는 패스(Present, Canvas)의 대상입니다. 지금 뷰가 정하며 `resolvePresentTarget` 이 구합니다. */
        struct PresentTarget
        {
            RHITextureHandle    _texture{ 0 }; ///< `kRHIBackBufferTexture` 면 스왑체인(백버퍼)
            uint32              _width{ 0 };   ///< 논리 크기(사용자가 보는 방향). 미리 돌린 백버퍼의 실제 이미지 크기는 `getRotation().getPhysicalExtent()`
            uint32              _height{ 0 };
            RHISurfaceTransform _transform{};                  ///< 대상이 미리 돌린 백버퍼면 그 회전, 텍스처면 Identity(`IRHIDevice::getTargetTransform`)
            RHIFormat           _format{ RHIFormat::Unknown }; ///< 대상의 실제 포맷(PSO 를 고를 때 쓴다)
            uint8               _bOwnOutput{ SW_FALSE };       ///< 추가 뷰의 자기 출력 전체(렌더 텍스처, 호스트 타깃)
            uint8               _bCapture{ SW_FALSE };         ///< 백버퍼 대신 스크린샷 캡처 텍스처에 그린다.
            /// @brief 캡처를 화면(백버퍼)에도 낸다(출력이 곧 백버퍼일 때). 돌리지 않은 화면은 Swapchain 을 쓰는 마지막 패스 뒤에 복사하고, 미리 돌린 화면은 복사로 돌릴 수 없어
            ///        Present · Canvas 가 같은 그리기를 화면에 한 번 더 한다(`shouldDrawCaptureOnScreen`).
            uint8 _bCaptureToBack{ SW_FALSE };
            uint8 _bCaptureFromOutput{ SW_FALSE }; ///< Swapchain 을 쓰는 마지막 패스 뒤에 출력 RT(에디터 게임 뷰)를 캡처로 복사한다.

            /** @brief 대상의 회전과 논리 크기입니다. 렌더 영역은 `getPhysicalExtent()`, 뷰포트 · 가위는 `mapLogicalRect` 를 거친다. */
            RHISurfaceRotation getRotation() const;
        };
        /** @brief 패스 하나를 실행할 때 패스별 실행 함수가 함께 쓰는 입력입니다. `executePass` 가 한 번 정합니다. */
        struct PassExecuteInput
        {
            FramePassContext&                                      _context;
            RenderPassKind                                         _passType;
            const RenderGraphPassDesc&                             _passDesc;            ///< 패스 서술
            const vector<RenderGraphPassDesc::ResolvedAttachment>& _declaredColor;       ///< 선언한 컬러 출력(선언 순서). kDrawsDeclaredColor 패스는 비어 있지 않다
            hashed_string                                          _passDepth;           ///< 바인딩할 뎁스. 선언이 없거나 이번 프레임에 없으면 빈 이름
            bool                                                   _bTransparentBatch{}; ///< 이 패스가 투명 배치를 그리는지(테이블 플래그)
        };
        /// @brief 드로우 루트 상수에서 그림자 타일 원소가 시작하는 칸입니다(binding.hlsli 의 g_SwMaterialCount 다음 g_SwShadowTileEntry · g_SwShadowTileFirstSlot).
        static constexpr uint32 kShadowTileRootConstantOffset = static_cast<uint32>( offsetof( DrawRootConstants, _shadowTileEntry ) / sizeof( uint32 ) );
        /** @brief 그림자 패스가 그리는 타일 하나 — 그 타일(칸 · 행렬), 그 타일이 그리는 컬링 슬롯, 그림자 타일 표(`FrameRenderState::_shadowTileViews`)의 원소입니다. */
        struct ShadowTileRef
        {
            const ShadowTileDraw* _pTile{ nullptr };
            uint32                _cullSlot{ 0 };
            uint32                _tileView{ 0 };
        };
        /** @brief 멀티 드로우 한 번에 묶는 배치 수와, 다음 배치가 묶이지 못한 까닭입니다(목록 끝이면 `None`). */
        struct DrawGroup
        {
            uint32         _count{ 1 };
            DrawGroupBreak _break{ DrawGroupBreak::None };
        };
        /** @brief `drawGPUBatches` 가 한 패스 동안 들고 가는 값입니다 — 그릴 배치 · 입자 자리, 지금 걸린 PSO · 정점 버퍼, 입자 커서, 그린 호출 수. */
        struct BatchDrawState
        {
            vector_reference<const ShadowTileRef>              _listShadowTile{}; ///< 비어 있지 않으면 묶음마다 이 타일들을 차례로 그린다(타일 칸 뷰포트 · 루트 상수의 타일 원소 · 그 타일 슬롯의 인자)
            vector_reference<const GPUMeshBatch>               _batches{};
            const GPUMeshBatchPSO*                             _pBatchPSO{ nullptr }; ///< 지금 바퀴(보기 모드)의 변형 조건별 PSO(`FramePSOManager::findBatchPSORow`)
            span<const uint32>                                 _listVariant{};        ///< 배치 번호 → 변형 조건 번호
            vector_reference<const GPUMeshBatchBinding>        _bindings{};           ///< `_batches` 와 같은 구간의 렌더 쪽 값(`GPUScene::getOpaqueBatchBindings`)
            vector_reference<const GPUTransparentParticleSlot> _listParticleSlot{};
            const vector<uint32>*                              _pOrder{ nullptr }; ///< 추가 뷰의 투명 패스가 도는 배치 순서(없으면 배치 번호 순서)
            RHIPipelineStateHandle                             _boundPSO{ 0 };     ///< 지금 커맨드 리스트에 걸린 PSO(배치마다 다를 수 있어 바뀔 때만 다시 건다)
            RHIBufferHandle                                    _boundVertexBuffer{ 0 };
            RHIBufferHandle                                    _slotStream{ 0 }; ///< 인스턴스 슬롯 스트림(슬롯 1)
            RHIBufferHandle                                    _argsBuffer{ 0 }; ///< 모든 컬링 슬롯의 간접 인자
            uint32                                             _argsBase{ 0 };   ///< 이 패스의 슬롯 구간이 시작하는 원소(`GPUCullLayout::getArgsBase`)
            RenderPassKind                                     _passType{};
            const MaterialPassFilter*                          _pMaterialFilter{ nullptr };              ///< 이 패스가 그리는 머티리얼(패스 서술의 거르기 · 서술이 없으면 표의 기본값)
            ShadowCasterFilter                                 _casterFilter{ ShadowCasterFilter::All }; ///< 그림자 캐시의 정적 · 움직임 거르기(패스 컨텍스트의 값)
            uint8                                              _highlightStyleFilter{ 0 };               ///< 강조 패스가 그리는 방식의 비트(`shouldDrawHighlightBatch`). 0 이면 거르지 않는다
            uint32                                             _batchOffset{ 0 };                        ///< 간접 인자 슬롯의 시작(불투명 다음 투명)
            uint32                                             _particleSlotCursor{ 0 };
            uint32                                             _drawCallCount{ 0 };
            bool                                               _bMerge{ false };        ///< 연속 배치를 멀티 드로우 한 번으로 묶는지
            bool                                               _bMeshletDraws{ false }; ///< 지금 바퀴가 meshlet 배치를 meshlet 인자로 그리는지(뒷면 컬링 패스 · Lit — 컬링 슬롯에 인자가 없으면 배치 인자)

            /** @brief @p batchIndex 배치를 그릴 PSO 입니다. */
            const GPUMeshBatchPSO& getBatchPSO( uint32 batchIndex ) const;
        };

        // ------------------------------------------------------------------------------
        // 그래프 콜백과 패스별 실행
        // ------------------------------------------------------------------------------
        /**
         * @brief 뷰 그래프가 패스를 실행할 때 부르는 콜백입니다. 패스 번호는 문맥의 `_payload` 다(파이프라인 패스는 차례, 모듈 확장 패스는 그 뒤 — 이름으로 다시 찾지 않는다).
         * @details 이번 뷰에서 꺼진 패스는 실행 계획에 없어 오지 않는다(`selectGraphPlan`). 패스 몸통은 뷰 자원 표(`_viewResourceTable`)를 실은 그래프 문맥을 받는다.
         */
        void onGraphPassExecute( const RenderGraphPassContext& context );
        /** @brief 프레임 그래프가 프레임 패스를 실행할 때 부르는 콜백입니다. 패스 번호(`_payload`)의 서술 종류로 `FramePassRecorder::executePass` 를 부릅니다. */
        void onFrameGraphPassExecute( const RenderGraphPassContext& context );
        /**
         * @brief 뷰 @p view 의 그래프 엔진 자원(`ViewGraphResource` — 자동 노출 기록 · FSR 중간 RT · 그림자 캐시 층 · 후처리 사본 · 깊이 사본 · HZB · 주 시점 컬링 버퍼)을
         *        뷰 자원 표 `_viewResourceTable` 의 칸 0 으로 다시 채웁니다. 뷰 그래프를 그 뷰로 돌리기 직전에 부른다.
         * @details 그 프레임 · 뷰에 일하는 자원만 등록한다 — 등록이 없으면 레벨 콜백이 전이를 내지 않고 패스 몸통은 그 일을 건너뛴다(등록 조건이 곧 실행 조건).
         */
        void registerViewResources( FrameViewTarget& view );
        /**
         * @brief 지금 뷰에서 빠진 패스(`FrameViewTarget::_listPassDisabled`)를 뺀 실행 계획을 뷰 그래프에서 고릅니다(없으면 만든다 — `RenderGraph::selectPlan` · `addPlan`).
         * @details 빠진 패스는 전이도 기록도 없다. 꺼진 효과의 출력을 읽는 패스는 가리키는 원본 이름을 읽는다(`TransientAttachmentPool::resolveName`).
         */
        void selectGraphPlan();
        /**
         * @brief 컴파일한 뷰 그래프의 수명(레벨)으로 트랜지언트 앨리어싱 계획을 세워 `FrameRenderState::_transientAliasPlan` 에 두고 세대를 올립니다.
         * @details 깊이 · `Load` 첨부 · 꺼지면 원본으로 우회하는 패스의 기록 출력(TAA)은 나누지 않고, 꺼지면 원본을 가리키는 효과(`kBypassesToSource`)는 원본과 출력을 한 구간으로 묶는다. NaN 감시를 켠 실행은 나누지 않는다.
         */
        void rebuildTransientAliasPlan();
        /**
         * @brief 파이프라인 패스 @p pass 의 종류가 스스로 쓰는 엔진 자원 접근(`ViewGraphResource` — 자동 노출 · FSR 중간 RT · 그림자 캐시 층 · 후처리 사본 · 깊이 사본 · HZB · 컬링 버퍼)을
         *        @p inoutListAccess 에 더합니다. XML 은 첨부만 적고 이 자원은 종류가 선언한다(언리얼 RDG 패스 파라미터가 패스 형식에 박힌 자원 자리).
         * @param bTonemapPass @p pass 가 톤맵하는 패스(`RenderPipelineAsset::findTonemapPass`)인지입니다 — 자동 노출 기록을 읽고 쓴다.
         */
        static void appendEngineResourceAccesses( const RenderGraphPassDesc& pass, bool bTonemapPass, vector<RenderGraphResourceAccess>& inoutListAccess );
        /** @brief 프레임 패스를 프레임 그래프 노드로 묶고 컴파일합니다(`registerPassCallbacks` 의 뒷부분). 프레임 패스가 없으면 빈 그래프이고 true 입니다. */
        [[nodiscard]] bool registerFramePassCallbacks();
        /** @brief 프레임 그래프를 프리패스 리스트(`_pCmd`)에 기록합니다. 뷰 그래프보다 먼저 큐에 내는 리스트다. */
        void recordFrameGraph( IRHIDevice* pDevice );
        /**
         * @brief 레벨을 기록하기 직전에 그 레벨이 만질 자원의 배리어를 미리 발행합니다. 직렬 경로에서는 패스마다 발행합니다.
         * @details 등록한 프레임 자원(`RenderGraphImportedResourceTable`, 이름의 모든 뷰 칸)의 버퍼 전이는 `transitionBuffers` 한 번, UAV → UAV 는 UAV 배리어로 낸다. 이것은 뷰 그래프 판이다(등록 자원 = 지금 뷰의 `_viewResourceTable`). 프레임 그래프는 `onFrameGraphLevelPrologue`.
         *          자원 이름으로 실제 텍스처를 찾아 읽기 · 렌더 타깃 전이를 한 묶음(`IRHICommandList::transitionTextures`)으로
         *          레벨 첫 패스 리스트의 앞머리에 기록한다(직렬 경로에서는
         *          그 패스의 리스트). 같은 레벨의 다른 리스트는 큐 순서상 그 뒤에 실행되므로 GPU 타임라인에서도 배리어가 앞선다.
         *
         *          이렇게 하면 패스 콜백이 이미 맞는 상태를 보므로 기록 중에 리소스 상태를 바꾸지
         *          않는다. 주의: 병렬 기록 스레드가 배리어를 정하게 하면 중복 배리어와 레이아웃 불일치가 생긴다.
         */
        void onGraphLevelPrologue( const RenderGraphLevelContext& context );
        /** @brief 프레임 그래프의 레벨 콜백입니다 — 등록 자원 표가 프레임 자원 표(`_importedResourceTable`)인 것만 뷰 그래프 판(`onGraphLevelPrologue`)과 다르다. */
        void onFrameGraphLevelPrologue( const RenderGraphLevelContext& context );
        /** @brief 레벨의 전이를 냅니다 — 등록 자원은 @p table 에서, 나머지 텍스처(첨부)는 지금 뷰의 풀에서 찾는다. 두 레벨 콜백이 함께 쓴다. */
        void issueLevelBarriers( const RenderGraphLevelContext& context, const RenderGraphImportedResourceTable& table );
        /**
         * @brief 패스 타입에 맞는 실행 함수를 부릅니다. 공통 입력(`PassExecuteInput`)을 한 번 정하고 패스별 `execute*Pass` 로 나눠 줍니다.
         * @details 패스 서술을 참조로 받는다 — 서술 없이 원본 이름(SceneColor · TAAColor 등)으로 타깃을 짐작하던 길을 형식으로 막았다.
         *          컬러 타깃은 서술의 `_listResolvedColorOutput` 이고 로드가 그 선언을 요구한다(`RenderPassTraitFlag::kDrawsDeclaredColor`).
         */
        void executePass( FramePassContext& context, const RenderGraphPassDesc& passDesc );

    public:
        /** @brief 패스 종류 하나의 실행 함수입니다(종류 → 실행 함수 표의 칸). 형식 이름만 공개다 — 테스트가 개발 메서드(`findPassExecutor`)의 반환 형식으로 쓴다. */
        using PassExecutor = void ( FrameRecorder::* )( const PassExecuteInput& );

    private:
        /** @brief 종류 @p type 의 실행 함수입니다(배열 칸 하나). 뷰 패스 종류가 아니면 nullptr 입니다. */
        FUNCTION( DevOnly )
        static PassExecutor findPassExecutor( RenderPassKind type );
        /** @brief 그림자 패스입니다. 깊이 첨부의 역할이 그릴 타일을 고른다(ShadowMap 이면 방향광 캐스케이드, LocalShadowMap 이면 점광 · 스폿 타일). */
        void executeShadowPass( const PassExecuteInput& input );
        /** @brief 깊이 프리패스입니다. 그린 프레임은 뒤 불투명 패스가 깊이 쓰기 없는 슬롯으로 그린다(`_bHasExecutedDepthPrepass`). */
        void executeDepthPrepass( const PassExecuteInput& input );
        /** @brief 2 단계 가림의 뒤 단계입니다(`FramePassRecorder::recordLateOcclusion`). */
        void executeLateOcclusionPass( const PassExecuteInput& input );
        /** @brief 첨부의 이번 프레임 첫 사용이면 Clear, 아니면 Load 입니다(`markAttachmentCleared`). */
        RHIRenderPassLoadOp getColorLoadFor( const hashed_string& name );
        /**
         * @brief @p targetName 하나에 풀스크린 삼각형을 그립니다. 열지 못하면 아무것도 하지 않습니다.
         * @param pNamedTextureSRV 이름 바인딩 패스가 머티리얼 칸 띠에 차례로 거는 SRV(`shaderslot::kMaterialTextureCount` 개, `bindForDraw` 의 머티리얼 칸 인자). 없으면 nullptr.
         */
        void executeFullscreenInto( FramePassContext& context, RHIPipelineStateHandle pso, const hashed_string& targetName, const RHITextureSRVIndex* pNamedTextureSRV = nullptr );
        /** @brief @p targetName 의 열 묶음 @p slice(폭을 @p sliceCount 로 나눈 것) 하나에만 풀스크린 삼각형을 그립니다. 첨부는 Load 라 나머지 열은 남습니다. */
        void executeFullscreenColumnSlice( FramePassContext& context, RHIPipelineStateHandle pso, const hashed_string& targetName, uint32 slice, uint32 sliceCount );
        /**
         * @brief 출력 위에 그리는 풀스크린 패스(안개 · 화면 공간 반사 · 왜곡 적용 · TAA)의 뼈대입니다. 선언 입력을 걸고 첫 컬러 출력을 열어 삼각형 하나를 그립니다.
         * @details PSO 가 없으면 입력도 걸지 않고 패스도 열지 않아 출력은 앞 패스의 그림 그대로다. `executeFullscreenInto` 는 PSO 가 없어도 첫 사용의 Clear 로 출력을 비우므로
         *          그 길로 그리면 그리지 않는 프레임에 장면이 지워진다. 언리얼 `AddDrawScreenPass`(`FScreenPassTexture` 출력에 Load 로 그리기) 자리다.
         * @param passBuffer 패스 전용 구조 버퍼 칸(`shaderslot::kPassBuffer`)에 걸 버퍼(반사의 HZB)입니다. 없으면 kInvalidDescriptorIndex.
         */
        void executeFullscreenOverOutput( const PassExecuteInput& input, RHIPipelineStateHandle pso, RHIBufferSRVIndex passBuffer = kInvalidDescriptorIndex );
        /** @brief 일반 풀스크린 패스(테이블의 kGenericFullscreen)입니다. 선언한 입력을 모두 바인딩하고 선언한 첫 컬러 출력에 그립니다. 이 뷰에서 빠진 패스(`FrameViewResources::applyViewPassSelection`)는 기록하지 않습니다. */
        void executeGenericFullscreenPass( const PassExecuteInput& input );
        /**
         * @brief 일반 풀스크린 원형의 그리기 앞 단계입니다 — 이 뷰에서 빠진 패스를 거르고, 컴퓨트 구현이면 그것으로 돌리고, 선언한 입력을 걸고, 톤맵 패스면 자동 노출을 기록합니다.
         * @return 부른 쪽이 첫 컬러 출력에 그리면 true 입니다. false 면 이 패스의 일은 끝났다(빠졌거나 컴퓨트 구현이 돌았다).
         */
        [[nodiscard]] bool prepareGenericFullscreenPass( const PassExecuteInput& input );
        /** @brief 톤맵 패스입니다. 일반 풀스크린과 같고, 톤맵이 화면에 바로 그릴 수 있는 뷰(`FrameViewTarget::_bTonemapToOutput`)는 주 출력에 그립니다(`drawTonemapToOutput`). */
        void executeTonemapPass( const PassExecuteInput& input );
        /** @brief 디퍼드 조명 패스입니다. 타일 분류를 쓸 수 있으면 타일로(`executeTiledLighting`), 아니면 일반 풀스크린 한 장으로 그립니다. */
        void executeLightingPass( const PassExecuteInput& input );
        /** @brief 먼 구름 맵 굽기입니다. 일반 풀스크린과 같고, 맵이 이미 있는 프레임은 이번 열 묶음만 가위로 칠합니다(`executeFullscreenColumnSlice`). */
        void executeCloudFarBakePass( const PassExecuteInput& input );
        /**
         * @brief 일반 풀스크린 패스의 컴퓨트 구현(`_implementation="Compute"` — 블룸 다운샘플 · 피사계 심도)입니다. 원본 · 깊이를 bindless SRV 로, 출력을 RW 로 묶고 8x8 그룹으로 디스패치합니다.
         * @details 효과의 값(블룸 문턱 · 렌즈 · 역뷰-투영 4 열)은 엔진 상수에서 루트 상수로 옮긴다 — 컴퓨트 PSO 에는 PassCB 가 묶이지 않는다. 네이티브 bindless 에서만 부른다.
         */
        void executeComputeImplementation( const PassExecuteInput& input );
        /**
         * @brief 디퍼드 조명을 타일 분류로 그립니다(언리얼 Substrate 타일 · 유니티 HDRP 디퍼드 타일). 분류 컴퓨트가 8² 타일마다 종류를 골라 목록 · 간접 인자를 쓰고,
         *        렌더 패스를 열어 종류마다 그 종류의 엽만 컴파일한 PSO 로 타일 사각형을 간접 그리기 한다. 그린 것이 없는 타일은 어느 목록에도 없다.
         * @return 타일로 그렸으면 true 입니다. 분류를 쓸 수 없으면(에뮬 백엔드 · 버퍼 · PSO 없음) false 이고 부르는 쪽이 풀스크린 한 장(모든 엽 — 같은 그림)으로 그린다.
         */
        [[nodiscard]] bool executeTiledLighting( const PassExecuteInput& input, const hashed_string& target );
        /** @brief @p view 의 디퍼드 조명을 타일 분류로 그릴 수 있으면 true 입니다(네이티브 bindless · 버퍼 · 분류와 종류마다의 PSO) — 뷰 자원 등록이 본다. */
        bool isTiledLightingReady( const FrameViewTarget& view ) const;
        /** @brief 파이프라인 컴퓨트 패스입니다. 첨부를 RW 텍스처로 묶고 출력 크기만큼 디스패치합니다(`compute_pass.hlsli` 의 루트 상수). */
        void executeComputePass( const PassExecuteInput& input );
        /** @brief ForwardOpaque · ForwardOnlyOpaque 입니다. 그림자 맵 입력을 바인딩하고 선언한 첫 컬러 출력에 그립니다. */
        void executeForwardOpaquePass( const PassExecuteInput& input );
        /** @brief G버퍼(알베도 · 노멀 MRT)입니다. 노멀 출력이 없거나 PSO 가 없으면 그리지 않습니다. */
        void executeGBufferPass( const PassExecuteInput& input );
        /** @brief 투명 큐(메시 투명 배치와 입자)입니다. */
        void executeTransparentPass( const PassExecuteInput& input );
        /** @brief 장면 색 사본입니다. 원본 색 입력을 선언한 컬러 출력으로 복사합니다(반투명 앞 — 물의 굴절이 읽는다). 셰이더 · PSO 가 없습니다. */
        void executeSceneColorCopyPass( const PassExecuteInput& input );
        /** @brief 모듈 확장 패스의 읽기를 역할 이름으로 걸고 컬러(와 깊이) 타깃을 엽니다(`drawModuleFullscreen` · `drawExtensionElements`). 열지 못하면 false 입니다. */
        bool beginExtensionPass( FramePassContext& context, const ExtensionFramePass& pass );
        /** @brief 패스 자원 표를 비우고 패스 종류와 상관없는 프레임 자원(라이트 · 표면 변형 층 · 비 가림)을 겁니다 — XML 패스와 모듈 패스가 함께 부른다. */
        void preparePassBindings( FramePassContext& context );
        /** @brief 첨부 @p source 를 @p destination 으로 통째로 복사하고 대상을 이번 프레임에 칠한 것으로 적습니다. 둘 중 하나가 이번 프레임에 없으면 false 입니다. */
        bool copyAttachment( FramePassContext& context, const hashed_string& source, const hashed_string& destination );
        /** @brief 인버티드 헐 외곽선입니다. 와이어프레임 · 표면 값 보기에서는 빠집니다. */
        void executeMeshOutlinePass( const PassExecuteInput& input );
        /** @brief 외곽선 껍질의 깊이만 단일 샘플 장면 깊이에 씁니다(외곽선을 멀티샘플에 그리는 파이프라인). 빠지는 보기 모드는 외곽선과 같습니다. */
        void executeMeshOutlineDepthPass( const PassExecuteInput& input );
        /** @brief 인스턴스 강조 패스(HighlightOutline · HighlightSense · 실루엣 HighlightOccludedMask · HighlightOccluded)를 실행합니다. 패스의 강조 방식이 있는 배치만 그리고, 그 안에서 그 방식의 인스턴스만 정점이 남습니다. */
        void executeHighlightPass( const PassExecuteInput& input );
        /** @brief 하늘입니다. 씬에 하늘이 없거나 뎁스 · 컬러 출력이 없으면 그리지 않습니다. */
        void executeSkyPass( const PassExecuteInput& input );
        /** @brief 볼륨 구름입니다 — 뷰의 기록을 걸고 저해상도 출력에 걸은 뒤 출력을 기록에 복사합니다. 종류의 줄이 이 원형을 고른다(`executor( "VolumetricClouds" )`). */
        void executeVolumetricCloudsPass( const PassExecuteInput& input );
        /** @brief 볼륨 안개의 froxel 주입입니다 — 기록 비율 · 그림자 표본 수를 상수로 걸고 지역 안개 볼륨 버퍼를 건다. 누적 단계는 일반 풀스크린 원형으로 돈다. */
        void executeVolumetricFogPass( const PassExecuteInput& input );
        /** @brief 안개 패스(`RenderPassKind::Fog`)를 실행합니다. 안개가 없거나 표면 값 보기에서는 그리지 않습니다. 안개 상수는 `FrameFog` 가, 볼륨은 선언한 FogVolume 입력이 준다. */
        void executeFogPass( const PassExecuteInput& input );
        /** @brief 화면 왜곡 누적 — 왜곡 머티리얼의 반투명 배치가 오프셋을 선언한 출력에 더한다. 왜곡이 없는 뷰는 기록하지 않는다. */
        void executeDistortionPass( const PassExecuteInput& input );
        /** @brief 순서 무관 반투명 누적 — `MATERIAL_ORDER_INDEPENDENT` 배치를 선언한 두 컬러 출력에 더한다. */
        void executeWeightedTransparentPass( const PassExecuteInput& input );
        /** @brief 패스가 선언한 컬러 출력을 모두 선언 차례의 타깃으로 묶어 깊이와 함께 렌더 패스를 엽니다. 이미 쓴 첨부는 불러옵니다. */
        [[nodiscard]] bool beginDeclaredColorPass( const PassExecuteInput& input );
        /**
         * @brief 출력 위에 그리는 패스(TAA · 화면 왜곡 적용)입니다. 이 뷰에서 빠진 패스(출력이 원본에 이어졌다 — 후처리를 끈 뷰의 TAA, 왜곡 없는 뷰)는 기록하지 않고,
         *        아니면 패스 PSO 로 `executeFullscreenOverOutput` 를 탄다.
         */
        void executeOverOutputPass( const PassExecuteInput& input );
        /** @brief 화면 공간 반사 패스입니다 — 세기가 있는 후처리 뷰에서만 장면 색 위에 반사를 블렌드합니다. */
        void executeScreenSpaceReflectionPass( const PassExecuteInput& input );
        /**
         * @brief 후처리 머티리얼 패스입니다 — 지금 뷰의 그 자리 블렌더블을 목록 차례로 원본 위에 무게만큼 그립니다(머티리얼마다 풀스크린 하나, 원소 버퍼를 g_SwMaterials 로).
         * @details 톤맵 앞 · 뒤 자리는 원본을 출력에 복사한 뒤 그리고(그릴 것이 없는 뷰는 셋업이 출력을 원본에 이어 기록하지 않는다), 톤맵 대신 자리는 톤맵 출력 위에 바로 그린다.
         *          같은 자리의 둘째 머티리얼부터는 앞 결과의 사본을 원본으로 읽는다(언리얼처럼 이어 읽는다 — `FramePostProcessMaterials::prepareChain`).
         */
        void executePostProcessMaterialPass( const PassExecuteInput& input );
        /**
         * @brief DBuffer 데칼 패스입니다 — DBufferA · B · C 를 지우고 이번 프레임 데칼(`FrameRenderState::_listFrameDecalDraw`, 그리는 차례)마다 상자 뒷면을 그려 프리멀티플라이로 쌓습니다.
         * @details 베이스 패스(G버퍼 · 포워드 불투명)가 셋을 읽어 셰이딩 전에 표면에 섞는다(언리얼 DBuffer). 데칼이 없는 뷰 · 표면 값 보기는 뷰 패스 고르기가 이 패스를 뺀다.
         */
        void executeDecalPass( const PassExecuteInput& input );
        /** @brief 렌즈 플레어 패스(`RenderPassKind::LensFlare`)를 실행합니다. 주 시점이 아니거나 스프라이트가 없으면 그리지 않습니다. 스프라이트는 `LensFlareSpriteBuffer` 가 기록 전에 올렸다. */
        void executeLensFlarePass( const PassExecuteInput& input );
        /** @brief 최종 출력(백버퍼 · 캡처 · 렌더 텍스처)으로의 블릿입니다. 화면 사각형 · 정수 업스케일 뷰포트를 적용합니다. */
        void executePresentPass( const PassExecuteInput& input );
        /** @brief 화면 2D 를 주 출력에 그립니다. 주 출력에 마지막으로 그리는 뷰만 그립니다. */
        void executeCanvasPass( const PassExecuteInput& input );
        /**
         * @brief 개발 겹치기 목록(`CanvasFrameData::getDevOverlay` — 디버그 HUD · 디버그 드로우)을 사진 캡처를 읽은 뒤 화면에 나가는 대상에 그립니다. 주 출력의 마지막 쓰기 패스 끝에서만 부른다.
         * @details 캡처 실행이면 캡처를 화면에 낸 뒤 화면 대상(`resolveScreenTarget`)에, 아니면 출력(백버퍼)에 그린다 — 캡처 텍스처에는 쓰지 않으므로 스크린샷 · `<ExpectImage>` 골든에 들지 않는다.
         *          출력이 호스트 렌더 타깃(에디터 게임 뷰)이면 그리지 않는다 — 그 타깃은 사진이 읽고 에디터 UI 캡처에 든다(수집기가 겹치기를 자기 렌더 텍스처로 실었다).
         *          화면에 나가지 않는 캡처(크기를 덮어쓴 출력)와 렌더 텍스처 · 호스트 타깃 뷰도 그리지 않는다. 언리얼이 디버그 캔버스를 하이레스 스크린샷 뒤 뷰포트에 그리는 순서와 같다.
         */
        void drawDevOverlay( FramePassContext& context, const RenderGraphPassDesc& passDesc, const PresentTarget& target );
        /** @brief 캔버스 목록 @p list 를 대상 @p to 에 기존 내용 위로(Load) 그립니다. PSO 는 대상 포맷의 캔버스 출력 PSO 이고, @p colorVisionMode 는 색각 보기(0 이면 끔)입니다. */
        void drawCanvasTo( FramePassContext& context, const PresentTarget& to, const CanvasDrawList& list, uint32 quadBase, uint32 colorVisionMode );
        /**
         * @brief 주 출력을 쓰는 패스(Present · Canvas)의 끝 단계입니다. 스왑체인의 마지막 쓰기 패스면 캡처를 화면에 복사하고(미리 돌린 화면은 그리기가 이미 했다)
         *        출력에서 사진을 뜬 뒤, 개발 겹치기를 화면에 그립니다(`drawDevOverlay`).
         */
        void copyCaptureAndDrawDevOverlay( FramePassContext& context, const RenderGraphPassDesc& passDesc, const PresentTarget& target );
        /**
         * @brief XML 이 선언한 입력을 역할 이름으로 모두 바인딩합니다. 역할로 거는 뷰 패스가 모두 이 함수를 쓴다.
         * @details 역할은 로드 시점에 해석해 둔다(`_listResolvedInput`). 여기서 바인딩하는 목록과 검증이 대조한 목록이 같으므로
         *          "선언은 했는데 바인딩되지 않는 입력" 이 생기지 않는다(패스마다 역할 목록을 따로 적으면 계약에 더한 역할이 빠진다 — 포워드 불투명의 AO 가 그랬다).
         *          쇼 플래그로 끈 역할과 이 패스가 여는 첨부(차례 선언)는 건너뛴다. 빠진 패스의 출력은 `registerPassTexture` 가 거르고 셰이더는 그 역할의 기본값을 쓴다.
         */
        void registerDeclaredInputs( FramePassContext& context, const RenderGraphPassDesc& passDesc );
        /** @brief 패스 @p passDesc 가 쓴 기록 첨부(`_history` 출력)를 기록 텍스처로 복사합니다 — 패스 종류와 상관없는 패스 끝 단계입니다(`executePass`). */
        void copyOutputHistories( FramePassContext& context, const RenderGraphPassDesc& passDesc );
        /**
         * @brief 첫 출력이 기록 첨부인 패스의 앞 단계입니다(패스 종류를 보지 않는다). 기록의 시간 표본(`g_TemporalSample`)을 싣고, 기록 칸(`_resolvedHistoryRole`)에 지난 기록을 겁니다.
         * @details 기록을 버리는 프레임은 기록 칸에 이번 원본(SourceColor 입력)을 건다. 원본 입력이 없으면 걸지 않고 셰이더가 무효 번호를 본다.
         */
        void bindOutputHistory( FramePassContext& context, const RenderGraphPassDesc& passDesc );
        /** @brief 이름 바인딩 컴퓨트 패스(`RenderPassInputBinding::Name`)를 돌립니다 — 루트 상수를 선언 차례로 채워 출력 크기만큼 디스패치한다(`executeComputePass` 가 부른다). */
        void executeNamedComputePass( const PassExecuteInput& input, const ComputePipeline& pipeline, const TransientAttachmentPool::Attachment& output );
        /** @brief 컴퓨트로 그리는 패스(파이프라인 컴퓨트 · 일반 풀스크린의 컴퓨트 구현)의 PSO 와 RW 출력(첫 컬러 출력)을 찾습니다. 둘 중 하나가 없으면 오류를 한 번 남기고 false 입니다. */
        [[nodiscard]] bool tryGetComputeOutput( const PassExecuteInput& input, ComputePipeline& outPipeline, const TransientAttachmentPool::Attachment*& outOutput );
        /**
         * @brief 첫 출력의 지난 기록을 이번 프레임에 읽을 수 있으면 셰이더 읽기로 옮기고 그 SRV 를 돌려줍니다(이름 바인딩 패스의 기록 칸).
         * @return 버리는 프레임 · 등록되지 않은 기록이면 무효 번호입니다 — 셰이더가 기록 없이 시작한다.
         */
        RHITextureSRVIndex transitionOutputHistoryForRead( const FramePassContext& context, const RenderGraphPassDesc& passDesc ) const;
        /** @brief 이름 바인딩 풀스크린 패스(`RenderPassKind::Fullscreen`)를 그립니다 — 입력 · 출력 기록 · 값을 PassCB 끝 칸에 이름으로 걸고 첫 컬러 출력에 풀스크린 삼각형 하나를 그린다. */
        void executeFullscreenPass( const PassExecuteInput& input );
        /** @brief 패스 @p passDesc 의 첫 컬러 출력의 기록입니다(시간 누적 패스가 자기 지난 출력을 읽는다). 기록이 없으면 nullptr 입니다. */
        const FrameViewHistory* findPassHistory( const FrameViewTarget& view, const RenderGraphPassDesc& passDesc ) const;
        /**
         * @brief 지금 뷰에서 패스 @p passDesc 가 이번 프레임에 읽을 수 있는 자기 기록입니다. 기록이 없거나 읽을 수 없거나(`FrameViewHistory::isReadable`)
         *        그래프가 기록 자원을 이 패스에 등록하지 않았으면 nullptr 입니다. 셰이더 읽기 전이는 부르는 쪽이 한다(공통 단계 `bindOutputHistory` 가 이미 옮긴 패스가 있다).
         */
        const FrameViewHistory* findReadablePassHistory( const FramePassContext& context, const RenderGraphPassDesc& passDesc ) const;
        /**
         * @brief 고정 기록 비율 @p historyWeight 로 자기 기록을 섞는 패스(볼륨 구름 · 볼륨 안개)가 그 비율을 지금 뷰의 기록에 적고, 이번 프레임에 기록을 읽을 수 있는지 돌려줍니다(`findReadablePassHistory`).
         * @details 사진 앞 정착 조건 `RenderHistoryConvergence` 가 적힌 비율로 첫 표본의 남은 몫을 잰다(`FrameAttachmentHistory::computeFirstSampleShare`). 기법마다 정착 조건을 따로 두지 않는다.
         */
        bool declarePassHistoryWeight( const FramePassContext& context, const RenderGraphPassDesc& passDesc, float32 historyWeight );
        /** @brief 입력 역할 @p role 이 걸리는 레지스트리 칸의 역할입니다. 역할이 없는 입력(Invalid)은 원본 색 칸으로 둡니다. */
        static EngineTextureRole resolveInputRole( EngineTextureRole role );
        /**
         * @brief 방향광 그림자 패스(깊이 첨부가 ShadowMap 역할)를 그립니다 — 지금 뷰의 캐스케이드 타일을 방향광 아틀라스의 자기 칸(뷰포트)에 그립니다.
         * @details 타일마다 그리기 루트 행렬(`DrawRootConstants::_matrix`)을 그 타일의 행렬로 바꿔 씬을 한 번씩 그린다. 주 시점 캐스케이드는 자기 컬링 슬롯, 추가 뷰는 합친 칸이다.
         */
        void drawCascadeShadowTiles( FramePassContext& context, bool bTransparentBatch );
        /**
         * @brief 점광 · 스폿 그림자 패스(깊이 첨부가 LocalShadowMap 역할)를 그립니다 — 프레임의 점광 · 스폿 타일을 점광 · 스폿 아틀라스의 자기 칸에 그립니다.
         * @details 타일마다 자기 컬링 슬롯(`findLocalShadowCullSlot`)이다. @p bCacheLayer 면 그림자 캐시가 캐시하는 타일(`ShadowCache::getAction` 이 DrawAll 이 아닌 것)은
         *          캐시 층을 옮기고 움직이는 배치만 그린다.
         */
        void drawLocalShadowTiles( FramePassContext& context, bool bTransparentBatch, bool bCacheLayer );
        /** @brief 그림자 타일 하나의 칸을 뷰포트로 잡고 그 타일의 행렬을 드로우 루트 상수에 싣습니다(PassCB 칸은 타일마다 잡지 않는다). */
        void beginShadowTile( FramePassContext& context, const ShadowTileDraw& tile );
        /**
         * @brief 그림자 타일 여럿을 그립니다. 묶을 수 있으면(`canMergeShadowTiles`) 타일 표를 걸고 배치 묶음마다 바인딩을 한 번만 한 뒤 타일마다 뷰포트 · 루트 상수 · 간접 인자만 바꿔 부른다.
         *        묶을 수 없으면 타일마다 그 타일의 행렬을 루트 상수에 실어 씬을 한 번씩 그린다(`beginShadowTile`). 두 길의 그림은 같다(정점 셰이더가 같은 행렬로 투영한다).
         * @details 언리얼 VSM · 인스턴스드 스테레오처럼 뷰 번호를 인스턴스에서 고르게 해 타일 수만큼의 바인딩 · 상수 버퍼 갱신을 없앤다. 거르기는 부르는 쪽의 `_shadowCasterFilter` 하나다.
         */
        void drawShadowTiles( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentBatch, vector_reference<const ShadowTileRef> listTile );
        /** @brief 타일 @p listTile 을 묶어 그릴 수 있으면 true 입니다 — 그리기 묶기가 켜졌고, GPU 컬링이 슬롯마다의 가시 구간을 만들었고, 표가 올라갔고, 그림자 패스 셰이더가 표를 읽는다(단계 저장 버퍼 한도 8 인 형식은 선언하지 않는다 — 리플렉션으로 본다). */
        bool canMergeShadowTiles( RHIPipelineStateHandle pso, vector_reference<const ShadowTileRef> listTile ) const;
        /** @brief 점광 · 스폿 타일 @p localTileIndex 를 그릴 컬링 슬롯입니다. 그 타일(점광은 면)이 자기 슬롯을 가지면 그것이고(감사 RN-5), 아니면 지금 뷰의 합친 그림자 칸입니다. */
        uint32 findLocalShadowCullSlot( uint32 localTileIndex ) const;
        /** @brief 그림자 캐시 층을 그래프 기록 전에 만듭니다(점광 · 스폿 아틀라스와 같은 형식 · 크기). 기록 중에는 자원을 만들 수 없다. */
        void prepareShadowCacheLayerResource();
        /**
         * @brief 그림자 캐시 층을 이번 프레임에 씁니다 — 층(기록 전에 `prepareShadowCacheLayerResource` 가 만든다)이 아틀라스(@p atlasName)와 맞으면, 다시 그릴 프레임이면 정적 배치만 그리고, 셰이더 읽기로 돌린다.
         * @details 아틀라스 렌더 패스를 열기 전에 부른다(다른 깊이 대상 · 상태 전환). 캐시를 쓰지 않는 프레임 · 복원 PSO 가 없을 때는 false 이고 그림자 패스는 지금처럼 다 그린다.
         */
        [[nodiscard]] bool prepareShadowCacheLayer( FramePassContext& context, const hashed_string& atlasName, bool bTransparentBatch );
        /** @brief 컬러(및 깊이) 패스를 시작합니다. 열지 못하면 false 를 반환하며, 그때는 그리지도 닫지도 않습니다(`beginColorPassMrt` 도 같습니다). 클리어 색은 타깃 첨부의 선언입니다. */
        bool beginColorPass( FramePassContext& context, const hashed_string& colorName, const hashed_string& depthName, RHIRenderPassLoadOp colorLoad, RHIRenderPassLoadOp depthLoad );
        /**
         * @brief MRT 컬러 패스를 시작합니다. 타깃마다 클리어 색은 그 첨부의 선언입니다(풀이 든 `_ops._clearColor`).
         * @return 열었으면 true 입니다. 컬러 타깃 이름 중 이번 프레임에 없는 것이 있으면 열지 않고 false 를 반환하며 오류를 한 번 남깁니다.
         *         없는 첨부의 핸들 0 은 무효라 RHI 가 패스를 열지 않고 알리지만, 어느 첨부가 없는지는 여기서 알린다.
         */
        bool beginColorPassMrt( FramePassContext& context, const hashed_string* pColorNames, const RHIRenderPassLoadOp* pColorLoad, uint32 colorCount, const hashed_string& depthName,
                                RHIRenderPassLoadOp depthLoad );
        /** @brief 깊이 전용 패스를 시작합니다. */
        void beginDepthOnlyPass( FramePassContext& context, const hashed_string& depthName, RHIRenderPassLoadOp depthLoad );
        /** @brief 막 연 렌더 패스의 뷰포트 · 가위를 지금 뷰의 사각형으로 줄입니다. 뷰 크기 첨부가 아니거나 사각형이 풀 전체면 그대로 둡니다. */
        void applyViewRectViewport( FramePassContext& context, uint32 targetWidth, uint32 targetHeight, bool bViewSized, RenderResolutionSpace space ) const;
        /** @brief 이 패스가 그리는 해상도 공간을 패스 플래그(`shaderslot::kPassFlagOutputSpace`)에 싣습니다 — 셰이더의 `PassTexture::getPassRectSize` 가 그 공간 크기를 고른다. */
        void applyPassResolutionSpace( FramePassContext& context, RenderResolutionSpace space ) const;
        /** @brief 이 패스의 `g_Flags` 비트 하나(`shaderslot::kPassFlag*`)를 켜거나 끕니다. 다른 비트는 그대로 둡니다. */
        static void setPassFlag( FramePassContext& context, uint32 flag, bool bEnabled );
        /** @brief 파이프라인에서 종류 @p type 인 첫 패스가 그리는 해상도 공간(첫 컬러 출력의 선언)입니다. 그 패스가 없으면 렌더 공간입니다. */
        RenderResolutionSpace findPassResolutionSpace( RenderPassKind type ) const;
        /**
         * @brief 트랜지언트 텍스처 @p attachmentName 을 리소스 레지스트리의 엔진 텍스처 역할 @p role 칸에 등록합니다(bindless SRV 자동 매칭). 그 역할에서 나온 패스 값(원본 텍셀)도 맞춘다.
         */
        void registerPassTexture( FramePassContext& context, EngineTextureRole role, const hashed_string& attachmentName );
        /** @brief 에뮬 백엔드(DX11 · GL · WebGPU)의 엔진 텍스처 칸(t32..)에 이 패스가 이름으로 건 텍스처를 겁니다. 네이티브 bindless 는 셰이더가 번호로 읽어 할 일이 없습니다. PSO 를 건 뒤 `bindForDraw` 가 부릅니다. */
        void bindEngineTextures( FramePassContext& context );
        /**
         * @brief 지금 뷰의 주 출력 대상을 고릅니다. 렌더 텍스처 뷰는 자기 텍스처를, 주 시점과 화면 사각형 뷰는 주 출력(백버퍼 또는 게임 뷰 RT)을 씁니다.
         *        스크린샷 실행이면 캡처 텍스처를 씁니다. Present 와 Canvas 가 같은 판단을 씁니다.
         * @param bSceneLayer Present(장면)면 true 다 — HDR 출력이면 화면 대신 장면 출력 RT 에 쓴다(`FrameDisplayEncode`). Canvas 는 false(화면 = HDR 이면 UI RT)다.
         */
        PresentTarget resolvePresentTarget( bool bSceneLayer ) const;
        /**
         * @brief 톤맵 뒤에 덧그릴 것이 없어 Tonemap 패스가 @p view 의 주 출력에 바로 그릴 수 있으면 true 입니다(톤맵 출력 → Present 복사의 왕복을 뺀다).
         * @details 후처리 머티리얼(톤맵 대신 · 뒤) · 업스케일 · 배율 · 화면 사각형 · GPU 메시지 · gpu.show · 첨부 캡처 · NaN 검사 · 컴퓨트 구현 · 그 첨부를 읽거나 쓰는 다른 패스가 있으면 왕복한다.
         *          뷰 자원 등록(`registerViewResources`)이 한 번 정해 `FrameViewTarget::_bTonemapToOutput` 에 둔다 — 병렬 기록하는 두 패스가 같은 답을 본다.
         */
        bool canDrawTonemapToOutput( const FrameViewTarget& view ) const;
        /** @brief Tonemap 패스의 그리기를 주 출력(캡처를 미리 돌린 화면에 내는 프레임은 화면에도 한 번 더)에 합니다. 입력은 부른 쪽이 걸었습니다. */
        void drawTonemapToOutput( const PassExecuteInput& input );
        /** @brief @p view 에 자리 @p location 의 그릴 후처리 머티리얼이 있으면 true 입니다(후처리를 끈 뷰는 false). */
        static bool hasPostProcessMaterialDraw( const FrameViewTarget& view, PostProcessBlendableLocation location );
        /**
         * @brief @p target 을 화면에 낼 때의 대상입니다 — 크기는 그대로이고 텍스처는 `getScreenTarget`, 포맷은 UI 대상 포맷, 회전은 `IRHIDevice::getTargetTransform` 이다.
         * @details 캡처를 화면에 다시 그리는 Present · Canvas(`shouldDrawCaptureOnScreen`)와 개발 겹치기가 쓴다.
         */
        PresentTarget resolveScreenTarget( const PresentTarget& target ) const;
        /**
         * @brief 캡처를 미리 돌린 화면에 내야 하면 true 입니다. 복사로는 돌릴 수 없어 Present · Canvas 가 같은 그리기를 화면에 한 번 더 한다(사진 찍는 프레임에만).
         * @details 캡처를 돌려 그려 옮기려면 패스 기록 면에서 캡처를 셰이더 읽기로 옮겨야 하는데 그 면에는 텍스처 전이가 없다. 다시 그리는 쪽도 그리기 하나다.
         *          이 길 덕에 회전 시나리오(screen_rotation)의 백버퍼 사진이 사진 찍지 않는 프레임과 같은 화면 쓰기를 본다.
         */
        bool shouldDrawCaptureOnScreen( const PresentTarget& target ) const;
        /** @brief 화면에 쓰는 대상입니다 — `kRHIBackBufferTexture` 이면 스왑체인(미리 돌린 화면도 같다), HDR 출력이면 UI RT 입니다(`FrameRenderer::getScreenTarget` 과 같은 판단). */
        RHITextureHandle getScreenTarget() const;
        /** @brief 이 패스가 Swapchain 을 쓰는 마지막 패스면 true 입니다. 스크린샷 캡처를 백버퍼로 복사하는 일을 이 패스 끝에서 합니다. */
        bool isLastSwapchainWriter( const RenderGraphPassDesc& passDesc ) const;

        // ------------------------------------------------------------------------------
        // 드로우
        // ------------------------------------------------------------------------------
        /**
         * @brief 이 드로우의 레이아웃이 읽는 뷰 · 프레임 상수 버퍼(@p buffer)의 슬롯입니다. 이 패스가 이미 찾았으면(@p memo) 표를 다시 묻지 않는다.
         * @return 셰이더가 그 버퍼를 읽지 않거나 링이 고갈되면 무효 번호입니다.
         */
        RHIBufferSRVIndex resolveSharedConstantBuffer( FramePassContext& context, const ShaderBindingLayout& layout, EngineConstantBuffer buffer,
                                                       SharedConstantBufferTable& table, FramePassContext::SharedCbMemo& memo );
        /**
         * @brief 드로우 직전에 리플렉션 기반으로 바인딩합니다. PassCB · ViewCB · FrameCB, MaterialCB, 텍스처, 인스턴스 버퍼가 대상입니다.
         * @details 이 패스의 앞 드로우가 이미 올린 상수 슬롯에 바뀐 값을 쓰게 되면 새 슬롯을 받는다(같은 슬롯을 덮으면 앞 드로우도 새 값으로 그려진다).
         * @param surfaceQuarterTurns 미리 돌린 백버퍼에 쓰는 풀스크린 그리기의 회전 수(루트 상수 g_SwSurfaceQuarterTurns, fullscreen.hlsli)입니다. 다른 그리기는 0 입니다.
         * @return 그려도 되면 true 입니다. 장치가 없거나 링이 고갈되면 false — 부르는 쪽은 그 드로우를 내지 않습니다.
         */
        [[nodiscard]] bool bindForDraw( FramePassContext& context, RHIPipelineStateHandle pso, RHIBufferSRVIndex materialCb,
                                        const RHITextureSRVIndex* pMaterialTextureSRV = nullptr, uint32 surfaceQuarterTurns = 0 );
        /**
         * @brief 패스의 PSO 캐시(`FramePassContext::_lastLayoutPSO` 와 그 레이아웃 · 루트 칸 수 · 원본 읽기)를 @p pso 로 한 번에 채웁니다.
         * @details 레이아웃만 채우고 칸 수를 남기면 다음 `bindForDraw` 가 앞 PSO 의 칸 수로 루트 상수를 쓴다. 그래서 캐시는 이 함수로만 채운다.
         */
        void rememberLayout( FramePassContext& context, RHIPipelineStateHandle pso, const ShaderBindingLayout* pLayout ) const;
        /** @brief GPUScene 인스턴스 구조 버퍼를 리소스 레지스트리에 "SwInstances" 이름으로 등록합니다. */
        void registerInstanceBuffer( FramePassContext& context );
        /**
         * @brief 씬 라이트 구조 버퍼를 "SwLights" 이름으로 등록합니다. 모든 패스에 등록합니다.
         * @details 인스턴스 버퍼와 달리 지오메트리 패스 전용이 아니다. 디퍼드 조명은 풀스크린
         *          패스라 `registerInstanceBuffer` 를 거치지 않는데, 라이트는 바로 거기서 필요하다.
         */
        void registerLightBuffer( FramePassContext& context );
        /**
         * @brief 표면 변형 층의 높이 텍스처를 "SurfaceDeform" 이름으로 겁니다. 모든 패스에 겁니다(창 `g_SurfaceDeformParams` 가 프레임 시드로 모든 패스에 가므로 칸도 같이 간다).
         * @details 인스턴스 버퍼 등록에 두었을 때 DX11 · GL 에서 칸이 비었다 — 그 등록은 인스턴스 그리기에서만 불리고 에뮬 칸을 거는 `bindEngineTextures`
         *          보다 뒤였다. 창만 켜지고 칸이 빈 채 지형 · 지면이 평평했다. 텍스처가 올라가기 전에는 걸지 않는다(창도 0 — `FrameRenderer::updateEngineConstants`).
         */
        void registerSurfaceDeformLayer( FramePassContext& context ) const;
        /** @brief 가상 그림자의 페이지 풀을 `VirtualShadowPool` 역할로 겁니다. 페이지를 그리는 동안(`drawVirtualShadowPages`)은 부르지 않습니다 — 풀이 그때의 깊이 타깃이다. */
        void registerVirtualShadowPool( FramePassContext& context ) const;
        /** @brief 물 잔물결 층의 상태 텍스처를 `WaterRipple` 역할로 겁니다. 층이 없으면 걸지 않습니다(창 `g_WaterRippleParams` 도 0 이라 읽지 않는다). */
        void registerWaterRippleLayer( FramePassContext& context ) const;
        /** @brief 지금 그리는 뷰가 이번 프레임에 읽는 후처리 텍스처(컬러 그레이딩 LUT · 블룸 먼지 마스크)를 역할 이름으로 겁니다. 셋업이 고른 것만 건다. */
        void registerPostProcessTextures( FramePassContext& context );
        /**
         * @brief 배치의 머티리얼 데이터 버퍼(GPUScene)를 패스 레지스트리에 "SwMaterials" 이름으로 등록합니다.
         *        @p pso 의 셰이더가 그 버퍼를 읽는데 배치에 버퍼가 없으면 false 이고, 그 배치는 그리지 않습니다(오류는 한 번 남깁니다).
         */
        [[nodiscard]] bool registerMaterialBuffer( FramePassContext& context, const GPUMeshBatchBinding& binding, RHIPipelineStateHandle pso );
        /** @brief 씬 메시를 그립니다. GPUScene 이 올라가 있으면 drawGPUBatches 로 넘기고, 아니면 아무것도 하지 않습니다. */
        void drawSceneMeshes( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentPass );
        /**
         * @brief GPUScene 배치를 간접 드로우로 그립니다.
         * @param pParticleSlot 투명 패스의 입자 자리(`findActiveParticleSlots`). 주면 배치 순서의 그 자리마다 입자를 끼우고 멀티 드로우 묶음을 그 자리에서 끊으며,
         *                      남은 입자는 모든 배치 뒤에 그린다. 투명 큐가 아닌 패스(외곽선 · 그림자 등)는 nullptr 이다.
         * @param listShadowTile 묶어 그리는 그림자 타일(`drawShadowTiles`). 비었으면 이 패스의 컬링 슬롯(`FramePassContext::_cullViewIndex`) 하나로 그린다.
         */
        void drawGPUBatches( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentPass, const vector<GPUTransparentParticleSlot>* pParticleSlot,
                             vector_reference<const ShadowTileRef> listShadowTile );
        /** @brief 보기 모드 한 바퀴를 그립니다. 첫 바퀴(@p bDrawsParticles)만 배치 순서의 자기 자리에 입자를 끼웁니다. */
        void drawBatchRound( FramePassContext& context, BatchDrawState& inoutState, bool bDrawsParticles );
        /** @brief @p orderIndex 의 배치와 한 멀티 드로우 묶음이 되는 연속 배치 수를 셉니다(묶지 않으면 1, 다음 입자 자리가 묶음 안에 들면 그 자리에서 끊는다). */
        DrawGroup countDrawGroup( const BatchDrawState& state, uint32 orderIndex, bool bDrawsParticles ) const;
        /** @brief @p otherIndex 배치가 @p headIndex 배치와 같은 멀티 드로우 묶음에 들지 못하는 까닭입니다(그릴 수 있고 PSO · 정점 버퍼 · 머티리얼 바인딩이 같으면 `None`). */
        DrawGroupBreak findDrawGroupBreak( const BatchDrawState& state, uint32 headIndex, uint32 otherIndex ) const;
        /** @brief 묶음 하나를 렌더 디버그 우편함에 적습니다(기록 중인 주 시점만). 프레임 디버거의 멈춤 지점 뒤면 false 입니다. */
        [[nodiscard]] bool recordDrawGroup( const FramePassContext& context, const BatchDrawState& state, uint32 headIndex, const DrawGroup& group ) const;
        /**
         * @brief 묶음 하나를 그립니다 — 바뀐 배치 PSO 를 걸고(그때 정점 슬롯이 비므로 인스턴스 슬롯 스트림 · 메시 스트림도 다시 건다), 바뀐 정점 버퍼만 다시 걸고,
         *        머티리얼 바인딩 뒤 배치 @p headIndex 의 간접 인자부터 @p groupCount 개를 부릅니다.
         * @return 그렸으면 true 입니다. 그 보기 모드의 머티리얼 변형이 없으면(만들 때 오류를 남겼다) 그리지 않고 false 입니다.
         */
        bool drawBatchGroup( FramePassContext& context, BatchDrawState& inoutState, uint32 headIndex, const DrawGroup& group );
        /** @brief 컬링 슬롯 @p cullSlot 의 meshlet 인자로 일 @p jobIndex 의 배치를 그립니다. 그 슬롯에 인자가 없으면 false 이고 부르는 쪽이 배치 인자로 그립니다. */
        [[nodiscard]] bool drawMeshletArgs( FramePassContext& context, RHIBufferHandle argsBuffer, uint32 cullSlot, uint32 jobIndex );
        /** @brief 슬롯 구간(@p argsBase 원소부터)의 배치 인자 [@p firstArgument, +@p groupCount) 를 그립니다. 압축 구간으로 나뉘면 개수 버퍼 간접 그리기(`GPUScene::collectCompactSegments`), 아니면 멀티 드로우 한 번입니다. */
        void drawGroupArgs( FramePassContext& context, RHIBufferHandle argsBuffer, uint32 argsBase, uint32 firstArgument, uint32 groupCount ) const;
        /** @brief 투명 큐(메시 투명 배치와 입자 그리기를 한 순서로)를 지금 열린 투명 패스에 그립니다. */
        void drawTransparentQueue( FramePassContext& context, RHIPipelineStateHandle pso );
        /** @brief 지금 그리는 뷰의 입자 자리입니다. 추가 뷰는 자기 순서가 있으면 그것, 없으면 주 시점의 것(그 뷰도 주 배치 순서로 그린다)입니다. */
        const vector<GPUTransparentParticleSlot>& findActiveParticleSlots() const;
        /**
         * @brief 풀스크린 삼각형을 그립니다. @p quarterTurns 는 미리 돌린 화면에 쓸 때의 회전 수다(`RHISurfaceRotation::getQuarterTurns`, 루트 상수 g_SwSurfaceQuarterTurns 로 싣는다 — fullscreen.hlsli).
         * @p pMaterialTextureSRV 는 `bindForDraw` 에 그대로 넘긴다. 회전을 앞에 둔 것은 포인터가 정수로 바뀌지 않아 인자를 잘못 넘기면 컴파일 오류가 나서다.
         * @p passBuffer 는 공통 바인딩 뒤 패스 전용 구조 버퍼 칸(`shaderslot::kPassBuffer`)에 건다. 없으면 kInvalidDescriptorIndex.
         */
        void drawFullscreen( FramePassContext& context, RHIPipelineStateHandle pso, uint32 quarterTurns = 0, const RHITextureSRVIndex* pMaterialTextureSRV = nullptr,
                             RHIBufferSRVIndex passBuffer = kInvalidDescriptorIndex );
        /**
         * @brief 입자 그리기 구간 @p listSlot 을 지금 열린 투명 패스에 그 순서로 그립니다.
         * @details 입자 PSO(`VFXParticleRenderer::ensurePSO`)를 걸고 PassCB 를 바인딩한 뒤 `VFXParticleRenderer::drawBatches` 로 넘긴다. PSO · 정점 버퍼 슬롯을 바꾸므로
         *          메시 드로우로 돌아가는 쪽(`drawGPUBatches`)이 그 상태를 다시 건다.
         * @return 입자 상태를 걸었으면 true 입니다(그릴 것이 없거나 PSO 가 없으면 false — 상태도 그대로다)
         */
        bool drawParticleSlots( FramePassContext& context, vector_reference<const GPUTransparentParticleSlot> listSlot );
        /** @brief 주 시점의 불투명 메시 뒤에 가닥 머리카락을 그립니다(`StrandHairRenderer`). PSO 나 그룸이 없으면 아무것도 하지 않습니다. */
        void drawStrandHair( FramePassContext& context );
        /** @brief 열린 그림자 패스의 타일마다 가닥을 그립니다(@p bLocalShadow 면 점광 · 스폿 타일, 아니면 캐스케이드). */
        void drawStrandHairShadows( FramePassContext& context, bool bLocalShadow );
        /** @brief 지금 패스의 가닥 깊이 PSO 로 그립니다. @p shadowTexelNdc 는 그림자 타일 텍셀의 NDC 폭이고 0 이면 카메라입니다. 그렸으면 true 입니다. */
        [[nodiscard]] bool drawStrandHairDepth( FramePassContext& context, float32 shadowTexelNdc );
        /**
         * @brief @p listSlot 의 @p inOutCursor 부터 자리가 @p position 이하인 입자를 그리고 커서를 그 뒤로 옮깁니다. 메시 드로우로 돌아갈 에뮬 텍스처 슬롯을 다시 겁니다.
         * @return 입자 상태를 걸었으면 true 입니다 — 부르는 쪽은 자기가 기억한 PSO · 정점 버퍼를 잊어야 한다(다음 묶음이 PSO 와 정점 스트림을 다시 건다)
         */
        bool drawParticleRun( FramePassContext& context, vector_reference<const GPUTransparentParticleSlot> listSlot, uint32& inOutCursor, uint32 position );
        /** @brief 새로 칸을 받은 쿠키를 아틀라스 칸에 그립니다(프레임 프리패스 리스트, `submitGraph`). 그릴 칸이 없으면 아무것도 하지 않습니다. */
        void drawLightCookieAtlas();
        /** @brief 비 가림 맵(위에서 내려다본 깊이)을 그림자 PSO 와 맵의 컬링 슬롯으로 그립니다(`FrameRainOcclusion` 이 켠 프레임만). 끝에 셰이더 읽기로 둡니다. */
        void drawRainOcclusion();
        /**
         * @brief 이번 프레임에 새로 둔 가상 그림자 페이지를 그립니다(프레임 프리패스 리스트). 칸마다 1 로 지우고 그 레벨의 컬링 슬롯으로 정적 메시만 그린 뒤 풀을 셰이더 읽기로 둡니다.
         */
        void drawVirtualShadowPages();
        /** @brief 이번 프레임의 비 가림 맵을 "RainOcclusion" 이름으로 겁니다. 그리지 않은 프레임은 걸지 않습니다(셰이더는 트인 하늘로 본다). */
        void registerRainOcclusion( FramePassContext& context ) const;
        /**
         * @brief 텍스처 캐시에 맡겨 둔 UV 공간 층 굽기(`TextureLayerBakeRequest`)를 그립니다(프레임 프리패스 리스트 — 장면 뷰가 구운 텍스처를 읽기 전에 끝난다).
         * @details 층마다 전체 화면 한 번 — 아래 결과를 읽어 섞고 결과 · 작업 타깃 두 벌을 번갈아 쓴다. 짚는 텍스처가 아직 준비되지 않았으면 그 굽기는 다음 프레임으로 미루고
         *          (`TextureCache::deferLayerBake`), 결과 타깃이 없으면(요청한 쪽이 놓았다) 버린다.
         */
        void drawTextureLayerBakes();
        /** @brief 씬 배치를 멀티 드로우로 묶을지 반환합니다. 프레임 사본(`RenderFrameSettings::_bDrawMerge`)입니다. */
        bool isDrawMergeEnabled() const;

        // ------------------------------------------------------------------------------
        // 모듈 확장 패스의 기록 — 받아들이기는 `FrameExtensionPasses`
        // ------------------------------------------------------------------------------
        /** @brief 모듈 확장 패스 하나를 실행합니다(그래프 노드 콜백이 부른다). 모듈의 실행 콜백에 `ExtensionPassContext` 를 넘깁니다. */
        void executeExtensionPass( FramePassContext& context, const ExtensionFramePass& pass );
        /** @brief `ExtensionPassContext::drawFullscreen` 의 몸체입니다. */
        bool drawModuleFullscreen( FramePassContext& context, const ExtensionFramePass& pass, vector_reference<const ExtensionConstant> listConstant );
        /** @brief `ExtensionPassContext::drawProxyElements` 의 몸체입니다. */
        bool drawExtensionElements( FramePassContext& context, const ExtensionFramePass& pass, vector_reference<const ExtensionConstant> listConstant );
        /** @brief 모듈 패스 그리기 둘의 앞머리입니다 — 프로그램 · 커맨드 리스트가 없거나 상수가 상한을 넘으면 키마다 한 번 알리고 false 입니다. */
        static bool canDrawExtensionPass( const FramePassContext& context, const ExtensionFramePass& pass, vector_reference<const ExtensionConstant> listConstant );

        /**
         * @brief 그래프가 끝난 뒤 주 시점의 부동소수 컬러 패스 출력을 NaN · Inf 감시 컴퓨트로 훑게 합니다(`IRenderDebugHook::recordNanCheck`). 꺼져 있으면(`-gv_nanCheck` 없음 · 에뮬 백엔드 · 개발 도구 없음) 아무것도 하지 않는다.
         * @details 패스 이름 + 첨부 이름이 로그의 이름이다. 같은 텍스처를 가리키는 출력은 한 번만 훑는다. 텍스처는 훑기 위해 셰이더 읽기 상태로 옮기고 렌더 타깃 상태로 되돌린다.
         */
        void scanPassOutputsForNan( IRHIDevice* pDevice );

        // ------------------------------------------------------------------------------
        // 뷰와 첨부(FrameRecorder.cpp)
        // ------------------------------------------------------------------------------
        /** @brief 이번 프레임에 그릴 추가 뷰가 하나라도 있으면 true 입니다(프레임 그래프 기록 뒤에 정해진다 — 컬링이 못 돌린 뷰는 `_bRenderThisFrame` 이 내려간다). */
        bool hasExtraViewToRender() const;
        /** @brief 이번 프레임에 그릴 추가 뷰 가운데 출력 종류가 @p outputKind 인 것을 그리고 그린 수를 돌려줍니다. */
        uint32 renderExtraViewsOfKind( IRHIDevice* pDevice, RenderViewOutputKind outputKind );
        /** @brief 모든 뷰를 낸 뒤의 마무리입니다 — 남은 비동기 묶음을 조인하고 버퍼 보기 · 프레임 끝 타임스탬프를 자기 리스트에 써서 제출합니다. */
        void recordFrameTail( IRHIDevice* pDevice );
        /** @brief 프레임 그래프의 큐 경계 함수입니다(`RenderGraph::setQueueBoundary`) — GPU 시계가 조각 사이의 빈 구간을 적는다. */
        void onFrameGraphQueueBoundary( IRHICommandList& cmd, RenderGraphQueueBoundary boundary );
        /** @brief 주 시점의 그래프를 실행합니다. 병렬 기록이 되면 레벨마다 여러 리스트로, 아니면 주 리스트 하나로 직렬 기록해 제출합니다. */
        [[nodiscard]] bool executeMainGraph( IRHIDevice* pDevice );
        /** @brief 추가 뷰 하나를 그래프로 그립니다(직렬, 자기 리스트). 지금 뷰를 그 뷰로 바꿨다가 주 시점으로 되돌립니다. */
        void renderExtraView( IRHIDevice* pDevice, FrameViewTarget& view );
        /**
         * @brief 이번 프레임의 패스 상수 버퍼 슬롯을 하나 골라 context 에 붙입니다.
         * @details 커맨드 기록은 지연되고 상수 버퍼 쓰기는 즉시 일어난다. 그래서 올릴 때마다 새 슬롯에 써야
         *          재생 시점에 각 그리기의 상수가 남는다(`bindForDraw` 만 부른다). 커서는 원자적이라
         *          병렬 기록에서도 안전하다. 늘 칸을 받는다(`EngineConstantRing::acquire` — 앞 슬롯을 공유하지 않고 그리기를 건너뛰지 않는다).
         */
        void acquirePassCb( FramePassContext& context );
        /**
         * @brief 이 첨부를 이번 프레임에 처음 건드리는 것이면 표시하고 true 를 반환합니다.
         * @details 반환값은 곧 "Clear 로 열어도 되는가" 다. 같은 레벨의 패스들이 동시에 부르므로
         *          조회와 표시가 한 임계 구역 안에 있어야 한다. 나누면 두 패스가 같은 첨부를 둘 다
         *          Clear 로 열어 앞 패스의 결과를 지운다.
         */
        bool markAttachmentCleared( const hashed_string& key );
        /** @brief 이번 프레임의 클리어 기록을 비웁니다. 프레임 시작에 부릅니다. */
        void resetClearedAttachments();
        /**
         * @brief 트랜지언트 텍스처와 그 SRV 를 한 번의 조회로 찾습니다. 없으면 빈 값입니다.
         * @details 이름 하나로 둘 다 필요한 곳(registerPassTexture)이 패스마다 여러 번 돈다. 조회를 한 번만 하므로 해시도 한 번이다.
         */
        const TransientAttachmentPool::Attachment& findTransientAttachment( const hashed_string& name ) const;
        /**
         * @brief 이번 프레임에 그래프 밖의 누가 @p name 의 내용을 읽으면 true 입니다(언리얼 RDG `QueueTextureExtraction` 자리). 상시 엔진 읽기는 로드가 이미 뺐다(`_listDiscardedAttachment`).
         * @details 장면 캡처가 패킷으로 알린 첨부, `gpu.show` 가 보는 첨부, NaN 감시(모든 패스 출력을 읽는다)다.
         */
        bool isAttachmentExtracted( const hashed_string& name ) const;
        /** @brief 패스 @p context 가 여는 첨부 @p name 의 저장 동작입니다. 그 패스가 마지막으로 열고 읽는 쪽도 추출도 없으면 DontCare, 아니면 선언 값 @p declared 다. */
        RHIRenderPassStoreOp resolveStoreOp( const FramePassContext& context, const hashed_string& name, RHIRenderPassStoreOp declared ) const;
        /** @brief 트랜지언트 텍스처 핸들을 찾습니다. 없으면 0 입니다. */
        RHITextureHandle findTransient( const hashed_string& name ) const;
        /**
         * @brief Present 소스 어태치먼트 이름(Present 의 SourceColor 입력)입니다. 없거나 이번 프레임에 텍스처가 없으면 빈 이름입니다.
         */
        hashed_string resolvePresentSource() const;
        /** @brief 개발 보기 `gpu.show <첨부>`(GPUPixelInspectorSubsystem)가 켜져 있으면 주 시점 Present 의 SourceColor 를 그 첨부로 다시 등록합니다. 선언한 입력 등록 뒤에 부릅니다. */
        void registerVisualizedAttachment( FramePassContext& context );
        /**
         * @brief 개발 보기 `gpu.show <첨부>` 가 켜져 있으면 그 첨부를 @p cmd(주 시점 Present 패스의 리스트)에서 셰이더 읽기로 옮깁니다 — Present 가 선언하지 않은 첨부를 읽는 유일한 길이다.
         * @details 패스 몸통은 텍스처를 옮길 수 없어(`IRHIPassCommandList`) 실행기가 몸통 앞에서 부른다(`onGraphPassExecute`). 개발 전용이다.
         */
        void prepareVisualizedAttachment( IRHICommandList& cmd ) const;
        /**
         * @brief 주 시점에서 `gpu.show` 가 고른 첨부를 찾습니다. 보기가 꺼졌거나 추가 뷰면 false 입니다.
         * @details @p outTarget 은 이 뷰 풀의 첨부(참조)이고, 이름이 intern 되지 않았거나 풀에 없으면 텍스처가 빈 값입니다(부르는 쪽이 알린다). true 일 때 늘 채운다.
         */
        [[nodiscard]] bool tryGetVisualizedTarget( string& outAttachment, hashed_string& outName, const TransientAttachmentPool::Attachment*& outTarget ) const;
        /** @brief 지금 그리는 뷰의 트랜지언트 풀입니다. */
        TransientAttachmentPool&       getActivePool() { return _pActiveView->_transientPool; }
        const TransientAttachmentPool& getActivePool() const { return _pActiveView->_transientPool; }
        /** @brief 지금 그리는 뷰가 추가 뷰면 true 입니다. */
        bool isRenderingExtraView() const { return _pActiveView != _pMainView; }
        /** @brief 지금 그리는 뷰의 보기 모드가 장면 효과(하늘 · 안개 · 외곽선 · 렌즈 플레어)를 그리면 true 입니다(`RenderViewModeInfo::usesSceneEffects`). */
        bool usesSceneEffects() const;

    private:
        IRHIDevice* const&         _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조합니다(생성자 참고)
        const RenderPipelineAsset& _pipelineResource;
        FrameRenderState&          _state;
        FramePSOManager&           _psoManager;
        FrameAutoExposure&         _autoExposure;
        FrameUpscale&              _upscale;
        FrameFog&                  _fog;
        FrameExtensionPasses&      _extensionHost;
        IFrameCapture* const       _pCapture;      ///< 렌더러가 든 캡처(개발 도구가 없는 구성은 nullptr)
        FrameDisplayEncode&        _displayEncode; ///< HDR 출력이면 Present 는 장면 출력 RT, 화면에 쓰는 나머지는 UI RT 에 쓴다
        /// @brief 프레임 패스 종류마다의 실행(깊이 히스토리 · 가림 타일 · 입자 · 변형 · 컬링 · 라이트 그리드 · 볼륨 안개 · 프로브 · 마커)입니다. 순서는 프레임 그래프가 정한다.
        FramePassRecorder _framePassRecorder;
        /// @brief 프레임 그래프 실행 상태입니다(뷰 그래프와 따로 — 자원 이름이 다르고 프레임에 한 번 돈다).
        RenderGraphExecutionContext _frameGraphContext;
        /// @brief 프레임 그래프 자원(이름 · 뷰 칸) → RHI 핸들입니다. `recordFrameGraph` 가 프레임마다 비우고 주인이 다시 등록한다(`FramePassRecorder::beginFrame`).
        RenderGraphImportedResourceTable _importedResourceTable;
        /**
         * @brief 뷰 그래프 엔진 자원(`ViewGraphResource`)의 지금 뷰 핸들입니다(칸 0). 뷰를 돌릴 때마다 `registerViewResources` 가 비우고 다시 채운다.
         * @details 병렬 기록 중에는 읽기만 한다(등록은 그 뷰 그래프 앞에 끝났다). 첨부는 넣지 않는다 — 첨부는 풀(`getActivePool`)이 이름으로 준다.
         */
        RenderGraphImportedResourceTable _viewResourceTable;
        /// @brief 지금 뷰의 패스 상태입니다(`selectGraphPlan` 의 실행 계획 열쇠). 용량을 뷰 · 프레임 사이에 다시 쓴다.
        vector<uint8> _listScratchPassState;
        /// @brief 개발 검사입니다(NaN 감시, 주 렌더러는 우편함 요청의 정점 대조 · RHI 계약 · 버퍼 보기 — `IRenderDebugHook`). 만들 때 하나 받는다. 개발 도구가 없는 구성은 비어 있다.
        unique_ptr<IRenderDebugHook> _pDebugChecks;
        /// @brief 레벨 콜백이 모은 버퍼 전이입니다(`transitionBuffers` 한 번). 레벨 콜백은 한 스레드에서만 돈다 — 용량을 프레임 사이에 다시 쓴다.
        RHIBufferTransitionBatch _levelBufferTransitions;
        /// @brief 이번 프레임에 레벨 콜백이 낸 전이 · UAV 배리어 수입니다(지표 `RT.Graph.transitions` — 그래프로 옮긴 단계가 이 수를 늘리지 않아야 한다).
        uint32 _graphTransitionCount{ 0 };
        /// @brief 지금 그리는 뷰입니다. 프레임 밖에서는 항상 주 시점(`FrameRenderState::getMainView`)입니다. 바꾸는 곳은 `renderExtraView` 하나다.
        FrameViewTarget* _pActiveView;
        /// @brief 주 시점(`FrameRenderState::getMainView`)입니다 — 인라인 판정(`isRenderingExtraView`)이 FrameRenderState.h 없이 견준다.
        FrameViewTarget* const _pMainView;
        /// @brief 프레임 그래프 리스트와 그것을 만든 디바이스입니다. `_pCmd` 는 프리패스를 기록하는 동안만 그 리스트를 가리킨다.
        IRHIDevice*                 _pCommandOwnerDevice;
        unique_ptr<IRHICommandList> _frameCommand;
        /// @brief 프레임 그래프의 비동기 컴퓨트 묶음을 기록하는 리스트입니다(능력이 있고 묶음이 있을 때 처음 만든다). 프레임 리스트와 같은 디바이스의 것이다.
        unique_ptr<IRHICommandList> _asyncComputeCommand;
        IRHICommandList*            _pCmd;
        /**
         * @brief 패스 슬롯별 컨텍스트입니다. 프레임마다 `_frameContext` 를 대입해 씁니다. 용량이 남아 있어 힙을 건드리지 않습니다.
         * @details 패스마다 지역 복사본을 만들면 상수 값 목록과 레지스트리 맵이 프레임마다 패스 수만큼 새로 늘어난다. 크기는 병렬 기록 전(`submitGraph`)에 맞춘다.
         *          칸 번호는 그래프 패스 번호(`RenderGraphPassContext::_payload`)다 — 파이프라인 패스 차례, 그 뒤가 모듈 확장 패스다.
         */
        FramePassContextSlots _passContextSlots;
        /// @brief 그래프 밖 그리기(비 가림 맵 · 빛 쿠키 아틀라스)가 프레임 시드를 대입해 쓰는 컨텍스트입니다. 지역 복사본은 값 목록 · 레지스트리 맵을 프레임마다 새로 늘린다.
        ///        두 그리기는 `submitGraph` 의 기록 스레드에서 차례로 돌아 하나를 같이 쓴다.
        FramePassContext _scratchPassContext;
        /// @brief 그래프 실행 상태(이름별 리소스 상태 추적)입니다. 디바이스가 바뀌면 버린다(`clearDevice`).
        RenderGraphExecutionContext _graphContext;
        /// @brief 프레임의 마무리(`recordFrameTail`)를 기록하는 리스트입니다. 모든 뷰를 낸 뒤에 제출한다.
        unique_ptr<IRHICommandList> _frameEndCommandList;
        /// @brief Swapchain 을 쓰는 마지막 패스입니다. 선언 순서 기준이며, 그래프가 같은 출력에 대한 쓰기를 선언 순서로 연결합니다. 콜백을 바인딩할 때 정합니다.
        const RenderGraphPassDesc* _pLastSwapchainWriter;
        /**
         * @brief 이번 프레임에 주 출력의 캔버스(화면 2D)를 그리는 뷰입니다. 주 출력에 마지막으로 그리는 뷰(마지막 화면 사각형 뷰, 없으면 주 시점)입니다.
         * @details 화면 사각형 뷰(PiP · 분할 화면)는 주 시점 뒤에 같은 출력에 겹쳐 그리므로, 주 시점의 Canvas 패스가 UI 를 그리면 그 뷰가 UI 를 덮는다.
         *          언리얼이 모든 장면 뷰 뒤에 Slate 를 한 번 그리는 것과 같은 순서로, 마지막 뷰의 Canvas 패스만 UI 를 그린다. `submitGraph` 가 기록 전에 정한다.
         */
        const FrameViewTarget* _pMainOutputCanvasView;
        /**
         * @brief 기록 중의 지역 목록(`vector<T, FrameAllocator<T>>`)이 잡는 프레임 아레나입니다. `submitGraph` 첫머리에 reset 한다 — 그때는 앞 프레임의 기록이 다 끝나 살아 있는 목록이 없다.
         * @details 병렬 기록 워커가 함께 잡는다(`LinearAllocator::allocate` 는 여러 스레드에서 안전하다). 언리얼 렌더 스레드의 `FMemStack` 자리다.
         */
        LinearAllocator _frameArena;
        /// @brief 이번 프레임에 PSO 가 만드는 중이라 건너뛴 묶음 수입니다(`getPendingPSOBatchCount`). 같은 이유로 atomic 입니다.
        atomic<uint32> _pendingPSOBatchCount;
        /// @brief 이번 프레임에 그리지 못하고 버린 묶음 수입니다(`getFailedBatchCount`).
        atomic<uint32> _failedBatchCount;
        /// @brief 이번 프레임에 PSO 를 만드는 중이라 직전 변형으로 그린 묶음 수입니다. 화면에는 늦은 전환일 뿐이지만 다시 그리지 않는 그림자 캐시 층에는 굳으면 안 된다(`prepareShadowCacheLayer`).
        atomic<uint32> _fallbackPSOBatchCount;
        /// @brief `_fallbackPSOBatchCount` 가운데 기본 변형으로 그린 묶음 수입니다(`getBaseFallbackPSOBatchCount`).
        atomic<uint32> _baseFallbackPSOBatchCount;
        /// @brief 이번 프레임에 meshlet 인자로 낸 간접 드로우 수입니다(`getMeshletDrawCount`). 병렬 기록이라 atomic 입니다.
        atomic<uint32> _meshletDrawCount;
        /// @brief 그림자 캐스케이드 몫(`getMeshletShadowDrawCount`).
        atomic<uint32> _meshletShadowDrawCount;
        /// @brief `setInputRoleEnabled( role, false )` 가 켠 비트입니다. 그 역할의 입력은 바인딩하지 않습니다.
        uint64 _disabledInputRoleMask;

        // 아래는 패스 콜백 안에서 갱신되고, 패스 콜백은 같은 레벨끼리 병렬로 돈다(RenderGraph::executeParallel).
        // 비트필드로 두면 인접 비트를 쓰는 다른 패스와 같은 바이트를 read-modify-write 해서
        // 서로의 값을 덮어쓴다. 그래서 독립된 atomic 변수로 둔다.
        /// @brief 이번 프레임에 DepthPrepass 가 실행되었는지 여부입니다. ForwardOpaque 의 PSO 를 고를 때 씁니다.
        atomic<uint8> _bHasExecutedDepthPrepass;
    };
} // namespace sw
