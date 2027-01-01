/**
 * @file FrameViewResources.h
 * @brief 뷰 하나의 GPU 자원 수명입니다 — 트랜지언트 첨부 풀(파이프라인이 선언한 것을 뷰 크기로), TAA · 깊이 히스토리, 가림 타일, 후처리 기록, 컬링 상수, 투명 차례, 프레임마다의 패스 고르기.
 * @details 첨부는 구성이 바뀔 때만 다시 만들어진다(뷰 크기 · 파이프라인 · 그림자 품질). 소유는 뷰의 `TransientAttachmentPool` 이 하고 여기서는 "무엇을 얼마나 만들지" 를
 *          파이프라인 선언에서 읽어 채운다. 모두 셋업 단계(기록 전)의 일이다 — 기록 중에는 버퍼 · 텍스처 생성과 bindless 등록을 할 수 없다.
 *          언리얼 RDG 의 뷰별 외부 텍스처(`FSceneViewState` 의 히스토리)와 트랜지언트 풀을 한 자리에 둔 것과 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Renderer/Frame/Resource/SharedTransientTexturePool.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewCapture.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"

namespace sw
{
    struct ExtensionFramePass;
    struct RenderFrameSettings;
    struct RenderGraphAliasPlan;

    class FrameAutoExposure;
    class FrameUpscale;
    class FrameViewHistory;
    class GPUScene;
    class IRHIDevice;
    class RenderPipelineAsset;
    class RHIUploadPhase;
    class TransientAttachmentPool;

    /**
     * @class FrameViewResources
     * @brief 뷰(`FrameViewTarget`)의 GPU 자원을 만들고 놓는 협력 객체입니다. 렌더러가 소유하고 뷰를 인자로 받습니다.
     * @details 디바이스는 렌더러의 `_pDevice` 변수를 참조한다(`FrameGraphExecutor` 와 같다). 렌더 타깃 목록 공개(`FrameRenderer::publishRenderTargets`)는 렌더러의 몫이라
     *          패스 고르기는 "목록이 바뀌었나" 만 돌려준다.
     */
    class SW_API FrameViewResources
    {
    public:
        /** @brief 패스 고르기가 보는 이번 프레임의 씬 상태입니다(뷰마다 같다. 고르기 앞에서 `FrameRenderer::prepareViewPassSceneState` 가 한 번 정한다. 값 묶음이라 Context 가 아니라 State 다, 언리얼 FViewInfo · …State). */
        struct ViewPassSceneState
        {
            uint8 _bObjectMotion{ SW_FALSE };            ///< 기록이 있는 물체가 움직였다(`GPUScene::hasObjectMotion` — 스냅샷을 적용할 때 정한 이번 프레임 값)
            uint8 _bContactShadows{ SW_FALSE };          ///< 접촉 그림자를 받는 빛이 있고 그중 하나가 이 뷰에 닿는다(`FrameShadowData::hasContactShadowsIn`) — 없으면 접촉 그림자 패스가 빠진다
            uint8 _bLocalShadows{ SW_FALSE };            ///< 그림자 칸을 받은 점광 · 스폿이 있다(`FrameShadowData::_listLocalTile` 이 비지 않았다) — 없으면 점광 · 스폿 아틀라스 패스가 빠진다
            uint8 _bRefractionBatches{ SW_FALSE };       ///< 굴절 머티리얼(`MATERIAL_REFRACTION`: 물 · 유리) 배치가 있다(`GPUScene::hasRefractionBatches`). 없으면 반투명 패스가 장면 색 · 깊이 사본을 필요로 하지 않는다(언리얼 MaterialUsesSceneColorCopy)
            uint8 _bDistortionBatches{ SW_FALSE };       ///< 왜곡 배치가 있다(`GPUScene::hasDistortionBatches`) — 없으면 왜곡 누적 · 적용이 비활성이다
            uint8 _bOrderIndependentBatches{ SW_FALSE }; ///< 순서 무관 반투명 배치가 있다(`GPUScene::hasOrderIndependentBatches`) — 없으면 가중 누적이 비활성이고 그 출력이 없다
            uint8 _bVolumetricClouds{ SW_FALSE };        ///< 하늘에 볼륨 구름이 있다(품질이 켠 것, `SkyClouds::applyQuality`). 없으면 볼륨 구름 패스가 빠지고 출력 · 기록이 없다
            uint8 _bDecals{ SW_FALSE };                  ///< 이번 프레임에 그릴 데칼이 이 뷰 절두체에 걸친다(`FrameDecals::overlapsView`) — 없으면 데칼 패스가 빠지고 DBuffer 출력이 없다
            uint8 _bSkyAtmosphere{ SW_FALSE };           ///< 하늘이 대기 모드다(`SkyMode::Atmosphere`). 아니면 대기 LUT 패스 넷이 빠지고 출력이 없다
            uint8 _bVolumetricFog{ SW_FALSE };           ///< 이 뷰가 볼륨 안개를 계산한다(주 시점 · `FogVolumeState::Active`). 없으면 froxel 패스 둘이 빠지고 출력 · 기록이 없다
            // 아래 일곱은 그릴 것이 없는 덧그리기 패스를 뷰 계획에서 빼는 값이다(패스마다 표지 · 문맥 복사 · 바인딩 준비가 든다 — 렌더 텍스처 뷰 하나에 29 패스 542 us, 2026-12-28).
            uint8 _bSky{ SW_FALSE };              ///< 씬에 하늘이 있다(`FrameSky::hasSky`). 없으면 하늘 패스가 빠진다. 볼륨 구름 · 대기 모드 칸은 이 칸이 선 프레임에만 선다
            uint8 _bFog{ SW_FALSE };              ///< 씬에 안개가 있다(`FrameFog::hasFrameFog`). 없고 대기 모드(공중 원근)도 아니면 안개 패스가 빠진다
            uint8 _bLensFlares{ SW_FALSE };       ///< 펼친 플레어 스프라이트가 있다(`LensFlareSpriteBuffer::getSpriteCount` — 빛이 모두 화면 밖이면 0). 없으면 렌즈 플레어 패스가 빠진다
            uint8 _bTransparentQueue{ SW_FALSE }; ///< 투명 배치나 입자가 있다(`GPUScene::hasTransparentQueue`). 없으면 덧그리는 정렬 반투명 패스가 빠진다
            uint8 _bOutlineBatches{ SW_FALSE };   ///< 외곽선 머티리얼 배치가 있다(`GPUScene::hasOutlineBatches`). 없으면 덧그리는 메시 외곽선 패스(색 · 깊이)가 빠진다
            uint8 _bMainView{ SW_FALSE };         ///< 주 시점이다. 추가 뷰에서는 주 시점만 도는 패스(2 단계 가림의 뒤 단계 · 렌즈 플레어)가 빠진다
            uint8 _highlightStyleMask{ 0 };       ///< 불투명 배치에 있는 강조 방식 비트의 합(`GPUScene::getHighlightStyleMask`). 제 방식의 비트가 없는 강조 패스가 빠진다
            /// @brief 씬에 있지만 이 뷰 화면에 유지 프레임 동안 보이지 않은 배치 종류의 비트(`RenderPassVisibility`)입니다. 주 시점만 채운다(`PassVisibilityReadback::updateHiddenMask`).
            ///        종류가 표의 칸(`RenderPassTypeInfo::getRequiredVisibleBatches`)인 패스가 빠지고, 굴절이 숨으면 반투명 패스가 장면 사본을 읽지 않는다.
            uint8 _hiddenBatchMask{ 0 };
            /// @brief 대기 LUT 가 읽는 이번 프레임 값입니다(`_bSkyAtmosphere` 일 때만 뜻이 있다). 뷰가 지난번 구운 값과 같으면 그 LUT 패스를 기록하지 않고 남은 내용을 읽는다.
            SkyLUTInputs _skyLUTInputs{};
            /// @brief 먼 구름 맵이 읽는 이번 프레임 값입니다(`_bVolumetricClouds` 일 때만 뜻이 있다).
            CloudFarInputs _cloudFarInputs{};
        };

        /** @brief `applyViewPassSelection` 이 이번 프레임에 바꾼 것입니다. 렌더 타깃 목록을 다시 싣고 메모리를 다시 보고할지 정할 때 씁니다. */
        struct PassSelectionResult
        {
            uint8  _bTargetsRebound{ SW_FALSE }; ///< 꺼진 효과의 출력이 가리키는 곳이 바뀌었다(화면에 나가는 첨부 표시가 따라간다)
            uint8  _bTargetsChanged{ SW_FALSE }; ///< 처음 도는 패스의 타깃을 만들었거나 오래 빠진 패스의 타깃을 놓았다
            uint32 _visibilitySkippedCount{ 0 }; ///< 숨은 배치 종류(`_hiddenBatchMask`) 때문에 빠진 패스 수 — 종류가 다 보였다면 돌았을 패스다
            uint32 _unreadCulledCount{ 0 };      ///< 출력을 읽는 도는 패스가 없어 빠진 패스 수(숨은 종류가 없어도 빠졌을 패스)
            uint32 _skyLUTBakedCount{ 0 };       ///< 이번 프레임에 구운 대기 LUT 패스 수(0..4). 읽는 값이 지난번과 같아 건너뛴 LUT 는 세지 않는다(감시 값 `Render.SkyLUTBakedPasses`)
            uint32 _cloudFarBakedCount{ 0 };     ///< 이번 프레임에 먼 구름 맵을 구운 패스 수(0 · 1, 감시 값 `Render.CloudFarBakes` 가 누적한다)
        };

        FrameViewResources( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, const RenderFrameSettings& frameSettings, FrameAutoExposure& autoExposure, FrameUpscale& upscale );
        FrameViewResources( const FrameViewResources& )            = delete;
        FrameViewResources& operator=( const FrameViewResources& ) = delete;

        /**
         * @brief 뷰 하나의 트랜지언트를 이 크기(출력 공간 — 렌더 공간은 시간 업스케일 배율로 줄인다)로 맞춥니다. 크기 · 그림자 품질이 같으면 그대로 두고, 다시 만들었으면 true 입니다.
         * @param bMainView 주 시점이면 true 입니다 — 첨부를 다른 뷰와 나누지 않는다(스크린샷 · 렌더 타깃 목록이 그 텍스처를 본다). 추가 뷰는 서로 나눈다(`SharedTransientTexturePool`).
         *        찍는 뷰(`FrameViewState::_captureSerial`)는 추가 뷰여도 나누지 않는다 — 다음 프레임에 되읽는다.
         * @details 크기만 정한다 — 첨부와 그 크기를 따르는 자원(TAA · 깊이 히스토리, 가림 타일)은 도는 패스가 처음 쓰는 프레임에 `applyViewPassSelection` 이 만든다.
         *          새것이라 시간 누적 기록은 첫 프레임에 버린다(`_bHasHistory` 를 내린다).
         */
        [[nodiscard]] bool updateViewTransients( FrameViewTarget& view, uint32 width, uint32 height, uint32 aliasGeneration, bool bMainView );
        /**
         * @brief 볼륨 구름 첨부(역할 SkyClouds)의 해상도 나눗수를 정합니다(`SkyClouds::_resolutionDivisor` — 품질 값). 볼륨 구름이 있는 프레임에만 부른다.
         * @details 바뀌면 다음 `updateViewTransients` 가 뷰 풀을 다시 만든다(그림자 맵 크기가 바뀐 때와 같다). 낮은 해상도는 구름 기록 · 스카이 패스의 쌍선형이 되살린다.
         */
        void setSkyCloudResolutionDivisor( uint32 divisor ) { _skyCloudResolutionDivisor = divisor; }
        /** @brief 찍는 뷰의 되읽기입니다(`RenderViewRequest::_captureSerial`). */
        FrameViewCapture&       getViewCapture() { return _viewCapture; }
        const FrameViewCapture& getViewCapture() const { return _viewCapture; }
        /** @brief 뷰 하나의 트랜지언트 · 히스토리 · 가림 타일 · 후처리 기록을 놓습니다. 디바이스가 없으면 핸들만 잊습니다. */
        void releaseViewTransients( FrameViewTarget& view );
        /** @brief 뷰 @p view 의 컬링 · 정렬 · 그림자 컬링 상수 버퍼를 갖춥니다(주 시점 · 추가 뷰 같음). 만들지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool ensureViewCullBuffers( FrameViewTarget& view );
        /**
         * @brief 스냅샷(@p gpuScene)에 든 이 뷰의 투명 순서를 뷰 자원(순번 테이블, 슬롯 스트림, 배치 순서)에 옮깁니다. 없으면 주 순서로 그립니다.
         * @details GPU 정렬 백엔드는 순번 테이블을 정렬 디스패치에 쓰고, 컬링이 없는 백엔드는 배치 안을 뷰 순서로 다시 배치한 슬롯 스트림을 드로우에 쓴다. 업로드 뒤, 기록 전에 부른다.
         */
        void applyViewTransparentOrder( const RHIUploadPhase& phase, const GPUScene& gpuScene, FrameViewTarget& view );
        /** @brief 컬링 · 정렬 상수 버퍼와 투명 차례를 놓습니다 — 풀 크기와 무관한 뷰 자원이라 셰이더 핫 리로드처럼 패스 자원만 다시 만드는 때도 놓는다. 디바이스가 없으면 핸들만 잊습니다. */
        void releaseViewDrawInputs( FrameViewTarget& view );
        /** @brief 추가 뷰 하나를 통째로 놓습니다 — 트랜지언트 · 컬링 상수 · 투명 차례 · 직렬 커맨드 리스트 · 빌린 렌더 텍스처. */
        void releaseView( FrameViewTarget& view );
        /**
         * @brief 이 뷰가 이번 프레임에 기록할 풀스크린 패스를 고릅니다. 꺼진 효과는 출력이 원본을 가리키거나(`BypassesToSource`) 없고(`OmittedWhenOff`),
         *        읽는 패스가 모두 빠진 풀스크린 패스(품질이 낮아 합성이 빠진 뷰의 블룸 피라미드)도 빠집니다. 도는 패스가 쓰는 첨부는 처음이면 만들고, 오래 쓰지 않은 첨부는 놓습니다.
         * @details 셋업 단계에서(기록 전) 뷰마다 한 번 부른다. 읽는 쪽이 없어 빠지는 것은 출력을 혼자 쓰는 일반 풀스크린 패스와 `CullWhenUnconsumed` 종류뿐이고, 파이프라인에 읽는 패스가 하나도 없는 출력의 패스는 그대로 돈다.
         * @param viewProj 이번 프레임 이 뷰의 뷰-투영입니다(지난번 것 `_previousViewProj` 와 같고 물체도 서 있으면 모션 블러는 꺼진 것이다). `_bHistoryReset` 을 정한 뒤 부른다.
         *          패스마다 이번 뷰에 할 일이 있는지는 판정 하나(`isPassEnabledInView` — 꺼진 효과 · 그릴 것 없는 덧그리기)가 정하고, 할 일이 없는 패스와 읽는 쪽이 모두 빠진 패스는
         *          `FrameViewTarget::_listPassDisabled` 에 적는다. 실행 입구(`FrameGraphExecutor::executePass`)가 그 목록 하나만 보고 기록하지 않는다.
         *          비활성인 덧그리는 패스는 출력이 그대로라 입력을 필요로 하지 않으므로, 그것만 읽는 사본(장면 색 · 깊이)이 빠진다.
         * @param sceneState 이번 프레임의 씬 상태입니다(`ViewPassSceneState`).
         * @param aliasPlan 새로 만드는 첨부가 나눠 쓸 앨리어싱 계획입니다(풀의 세대와 같은 것).
         * @param listExtensionPass 이번 프레임의 모듈 확장 패스입니다 — 선언한 첨부를 읽고 쓰는 것으로 친다(모듈 구간 밖이면 비어 있다).
         * @param maxNewAttachmentCount 이번에 새로 만들 첨부 수의 상한입니다. 그리는 프레임은 무제한이다. 상한이 있으면 첨부를 만든 부름은 거기서 돌아온다(`prepareNextAttachment`).
         */
        [[nodiscard]] PassSelectionResult applyViewPassSelection( FrameViewTarget& view, const float4x4& viewProj, const ViewPassSceneState& sceneState, const RenderGraphAliasPlan& aliasPlan,
                                                                  vector_reference<const ExtensionFramePass> listExtensionPass, uint32 maxNewAttachmentCount = UINT32_MAX );
        /**
         * @brief 이 뷰가 그릴 때 쓸 첨부 가운데 없는 것 하나를 미리 만듭니다(그리지 않는다). 남은 것이 없으면 기록 텍스처까지 갖추고 true 입니다.
         * @details 새 뷰의 첫 프레임은 첨부 열 개쯤을 한꺼번에 만들어 렌더 스레드가 몇 ms 선다 — 아직 그리지 않는 뷰가 프레임마다 하나씩 나눠 만든다.
         *          무엇을 만들지는 그리는 프레임과 같은 고르기가 정한다. 힙에 겹쳐 놓는 묶음은 힙 하나라 한 번에 만든다. 시간 누적 기록이 아직 없는 뷰(`_bHasHistory` 가 0)만 부른다.
         */
        [[nodiscard]] bool prepareNextAttachment( FrameViewTarget& view, const float4x4& viewProj, const ViewPassSceneState& sceneState, const RenderGraphAliasPlan& aliasPlan );
        /**
         * @brief 추가 뷰의 첫 그리기를 한 걸음 나아가게 합니다. 이번 프레임에 그려도 되면 true, 첨부를 하나 만들었고 더 남았을 수 있으면 false 입니다(그리지 않고 다음 프레임에 다시 부른다).
         * @details 기다릴 수 있는 뷰(`FrameViewTarget::canWaitForAttachments`)만 나눈다. 결정적 실행은 나누지 않는다 — 첫 그림의 프레임이 첨부 수에 매이지 않게 한다.
         *          여러 뷰가 함께 새로 생기면 뷰마다 하나씩이다. 크기가 같은 뷰는 텍스처를 나눠 써(`SharedTransientTexturePool`) 나란히 나아가도 새로 만드는 것은 대개 하나다.
         */
        [[nodiscard]] bool advanceFirstDraw( FrameViewTarget& view, const float4x4& viewProj, const ViewPassSceneState& sceneState, const RenderGraphAliasPlan& aliasPlan );
        /**
         * @brief 고르기(셋업) 때는 모르고 기록 때 정해지는 두 패스를 뷰 계획에서 뺍니다. 실행기(`FrameGraphExecutor::registerViewResources`)가 계획을 고르기 앞에 부른다.
         * @details 두 패스 모두 컬러 첨부를 쓰지 않아 첨부 할당 · 원본 잇기는 고르기의 결과 그대로다.
         * @param bLateOcclusionRegistered 이 뷰에 뒤 단계 자원을 등록했다(`FramePassExecutor::registerViewGraphResources` — 앞 단계가 차례를 적었는지는 프레임 그래프가 정한다). 아니면 `LateOcclusion` 이 빠진다.
         * @param bDrawsMainOutputCanvas 주 출력에 마지막으로 그리는 뷰다(프레임 그래프가 컬링하지 못한 추가 뷰를 쉬게 한 뒤에 정해진다). 아니면 `Canvas` 가 빠진다 — 캡처 복사 · 개발 겹치기도 그 뷰의 몫이다.
         */
        static void applyRecordPassSelection( FrameViewTarget& view, const RenderPipelineAsset& pipeline, bool bLateOcclusionRegistered, bool bDrawsMainOutputCanvas );

    private:
        /**
         * @brief 이번 프레임에 도는 패스가 쓰는 첨부(`_listScratchWrittenAttachment`) 가운데 없는 것을 만듭니다 — 앨리어싱 계획의 별칭은 주인의 텍스처를 함께 쓴다. 하나라도 만들었으면 true 입니다.
         * @details 첨부를 따르는 자원(깊이 히스토리 · HZB · 디퍼드 타일)도 그때 만든다. 새 텍스처는 @p maxNewAttachmentCount 까지 만든다(별칭은 세지 않고, 힙에 겹쳐 놓은 묶음은 하나로 센다).
         */
        [[nodiscard]] bool makeAttachments( FrameViewTarget& view, const RenderGraphAliasPlan& aliasPlan, uint32 maxNewAttachmentCount );
        /** @brief 파이프라인 패스가 쓰는 첨부의 쉰 프레임 수를 나아가게 하고, 오래 쓰지 않은 것을 놓습니다. 하나라도 놓았으면 true 입니다. */
        [[nodiscard]] bool ageAttachments( TransientAttachmentPool& pool );
        /**
         * @brief 시간 누적 패스(TAA · 볼륨 구름)의 기록을 출력 첨부 @p outputName 과 같은 크기 · 형식으로 셋업 단계에서 맞춥니다. 도는 뷰(`FrameViewHistory::isWritten`)만 있고, 출력을 놓은 뷰는 기록도 놓습니다.
         * @details 패스 콜백은 병렬 기록에서 태스크 스레드가 실행하므로, 콜백 안에서 만들고 bindless 에 등록하면 다른 스레드가 같은 레지스트리를 읽는 도중에 레지스트리가 resize 된다.
         */
        void updateOutputHistory( const TransientAttachmentPool& pool, const hashed_string& outputName, const utf8* pDebugName, FrameViewHistory& history );
        /** @brief 뷰의 기록 목록(`FrameViewTarget::_listAttachmentHistory`)을 파이프라인의 기록 첨부(`_history` 출력) 차례에 맞춥니다. 어긋난 칸부터 놓고 다시 더한다. 섞는 방식은 칸마다 다시 옮긴다. */
        void syncAttachmentHistories( FrameViewTarget& view );
        /** @brief 뷰의 깊이 히스토리(R32 실수 RT · RW 텍스처)를 풀 크기로 만들어 둡니다. 장면 깊이 첨부가 없으면(2D 파이프라인) 만들지 않는다. */
        void ensureDepthHistory( FrameViewTarget& view );
        /**
         * @brief 능력 `_bPlacedTextures` 가 있으면 앨리어싱 계획의 놓을 수 있는 텍스처를 크기 · 정렬로 힙 하나에 겹쳐 놓습니다(`RenderGraphMemoryPlan`). 아래의 첨부 만들기는 이미 있는 이름을 건너뛴다.
         * @details 언리얼 RDG 트랜지언트 할당기와 같은 자리 — 서술이 다른 첨부도 수명이 겹치지 않으면 같은 바이트를 쓴다. 겹친 바이트가 없으면 힙을 만들지 않는다.
         */
        void placeTransients( TransientAttachmentPool& pool, const RenderGraphAliasPlan& aliasPlan );
        /** @brief 뷰의 HZB 피라미드 버퍼와 가림 타일 버퍼를 깊이 히스토리 크기에 맞춰 만들어 둡니다(`HZBLayout`). 깊이 히스토리가 없으면 만들지 않습니다. */
        void ensureHZB( FrameViewTarget& view );
        /** @brief 뷰의 디퍼드 조명 타일 수(`FrameViewTarget::_deferredTileCapacity`)를 G버퍼 알베도 크기로 정합니다. 타일 분류를 쓸 수 없는 백엔드 · 파이프라인이면 0 그대로입니다. */
        void updateDeferredTileCapacity( FrameViewTarget& view );
        /**
         * @brief 시간 업스케일의 렌더 해상도 배율입니다(EngineConfig `_render._temporalUpscaleRenderScale`). 출력 공간 첨부를 선언하지 않은 파이프라인은 늘 1 입니다.
         * @details 값이 없거나 범위 밖이면 멈춘다(폴백 없음). @p width · @p height(출력 공간)에 곱해 렌더 공간 크기가 된다(`TransientAttachmentPool::computeRenderExtent`).
         */
        [[nodiscard]] float32 getTemporalUpscaleRenderScale() const;

    private:
        IRHIDevice* const&         _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조합니다(생성자 참고)
        const RenderPipelineAsset& _pipeline;
        const RenderFrameSettings& _frameSettings; ///< 렌더러의 프레임 설정 사본(`FrameRenderState::_settings`) — 후처리 품질 · 모션 블러 · 그림자 맵 크기
        FrameAutoExposure&         _autoExposure;
        FrameUpscale&              _upscale;
        FrameViewCapture           _viewCapture;                  ///< 찍는 뷰의 첨부를 되읽는다 — 그 뷰의 첨부를 놓을 때 함께 버린다
        SharedTransientTexturePool _sharedTransientPool;          ///< 추가 뷰들이 나눠 쓰는 첨부 텍스처
        vector<uint8>              _listScratchNeededAttachment;  ///< 패스를 고를 때 선언한 첨부 자리마다 "이번 프레임에 읽힌다"(뷰마다 다시 쓴다)
        vector<uint8>              _listScratchNeededIfVisible;   ///< 같은 표를 숨은 배치 종류가 없다고 치고 센 것(빠진 패스의 까닭을 가른다)
        vector<uint8>              _listScratchWrittenAttachment; ///< 선언한 첨부 자리마다 "이번 프레임에 도는 패스가 쓴다"(뷰마다 다시 쓴다)
        /// @brief 컬링이 없는 백엔드에서 추가 뷰의 꼬리 슬롯을 만드는 임시 배열입니다(`applyViewTransparentOrder`, 뷰마다 다시 쓴다).
        vector<uint32> _listScratchTailSlot;
        uint32         _skyCloudResolutionDivisor{ 0 }; ///< 볼륨 구름 첨부의 나눗수(`setSkyCloudResolutionDivisor`). 볼륨 구름이 있는 프레임의 하늘 적용이 정한 뒤에만 첨부를 만든다
    };
} // namespace sw
