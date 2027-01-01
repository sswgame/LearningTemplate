/**
 * @file RenderViewCollector.h
 * @brief 씬의 카메라에서 이번 프레임의 뷰 요청을 만드는 게임 스레드 쪽 함수 모음입니다. 주 시점의 출력 설정과 추가 뷰(캡처, 화면 사각형) 목록을 다룹니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct LODView;
    struct OcclusionTileSnapshot;
    struct RenderViewBudget;
    class RenderViewScheduler;

    class CameraComponent;
    class GameObjectManager;

    /**
     * @struct RenderViewCollector
     * @brief 패킷 경로(Engine)와 씬 직접 경로(`FrameRenderer::execute( scene )`)가 같은 규칙으로 뷰를 고르게 하는 한 자리입니다.
     * @details 추가 뷰는 레지스트리의 켜진 카메라 중 출력이 화면 사각형이나 렌더 텍스처인 것입니다(주 시점 카메라와 에디터 카메라 제외).
     *          자리는 `RenderSettings::_maxExtraViewCount` 개이고, 넘치면 스케줄러가 보이는 뷰 · 늦은 뷰 먼저 자리를 준다(`RenderViewScheduler::schedule`) — 빠진 수는 `_overflowCount`.
     *          보이는가는 카메라 출력의 `_visibilityObject`(모니터)가 사람이 보는 화면(주 시점과 화면 사각형 뷰) 어디엔가 `_minScreenSize` 이상으로 보이는가입니다
     *          (화면 크기는 애니메이션 LOD 와 같은 `LODView::computeScreenSize`). 주 시점에서의 가려짐은 렌더러가 되읽은 가림 타일 사본(`OcclusionTileSnapshot`,
     *          `gv_occlusionCulling` 이 켜졌을 때만 있다)으로 봅니다 — 언리얼 `WasRecentlyRendered` 처럼 "지난 프레임에 그려졌나" 이다. 사본이 없으면 가려짐을 보지 않습니다.
     *          화면 사각형 뷰는 사본이 없어 가려짐을 보지 않습니다. 그릴지는 `RenderViewScheduler`(갱신 주기, `RenderViewBudget`)가 정합니다.
     *          쉬는 뷰도 목록에 실어 렌더러가 그 뷰의 자원을 유지하게 합니다.
     */
    REFLECT( DevReflect )
    struct SW_API RenderViewCollector
    {
        REFLECT_BODY( DevReflect );
        /** @brief `RenderViewCollector::collectExtraViews` 의 진단 값입니다(감시 값 `RenderView.HiddenCount` · `RenderView.OverflowCount` · `RenderView.DrawnCount`). */
        struct CollectResult
        {
            uint32 _hiddenCount{ 0 };   ///< 보임 판정으로 쉰(화면 밖 · 가려짐 · 너무 작음) 추가 뷰 수
            uint32 _overflowCount{ 0 }; ///< 자리(`RenderSettings::_maxExtraViewCount`)를 얻지 못해 이번 프레임 목록에서 빠진 추가 뷰 수
            uint32 _drawnCount{ 0 };    ///< 갱신 주기 · 예산까지 지나 이번 프레임에 그리는 추가 뷰 수
        };

        /// 자동 렌더 배율을 쓰지 않는 경로(캡처: 초상화 · 반사 프로브 굽기)가 넘기는 값입니다. 프레임 시계가 없고 출력이 결정적이어야 해 배율을 곱하지 않는다.
        static constexpr float32 kCaptureAutoScale = 1.0f;

        /** @brief 주 시점 카메라의 출력 설정입니다(사각형, 배율, 끌 기능). @p autoScale 은 자동 렌더 배율(`DynamicResolutionController`, 꺼졌거나 쓰지 않는 경로는 1)이다. 컷 표시는 여기서 읽고 지웁니다(`CameraComponent::consumeCut`). nullptr 이면 기본값입니다. */
        static RenderViewSettings makeMainSettings( CameraComponent* pMainCamera, float32 autoScale );
        /** @brief 출력 크기 안에서 @p camera 가 그리는 사각형의 화면 비율입니다(크기를 모르면 16:9). */
        static float32 computeAspect( const CameraComponent& camera, uint32 outputWidth, uint32 outputHeight );
        /**
         * @brief 게임 걸음이 시점을 정하는 화면 뷰를 지금 카메라로 지어 @p inoutListView 끝에 더합니다 — 주 시점 @p mainCamera 와 매 프레임 그리는 화면 사각형(갱신 주기 · 보임 오브젝트가 없는 분할 화면 · PiP)입니다.
         * @details 카메라 고르기 · 화면비 · 그려진 화면비 적기는 패킷(`collectExtraViews`)과 같다. 컷 표시는 읽지 않는다(이 호스트 프레임의 패킷이 읽는다). 추가 뷰 자리 수(`getMaxExtraViewCount`)는 보지 않는다.
         */
        static void appendSteppedLODViews( const GameObjectManager& manager, CameraComponent& mainCamera, uint32 outputWidth, uint32 outputHeight, vector<LODView>& inoutListView );
        /** @brief 렌더 텍스처 뷰의 한 프레임 예산입니다(`-gv_renderViewBudget` 뷰 수, `-gv_renderViewMegapixelBudget` 픽셀 합). */
        static RenderViewBudget getDefaultBudget();
        /** @brief 추가 뷰 자리 수입니다(`EngineConfig::_render._maxExtraViewCount`). 범위 밖이면 멈춘다(폴백 없음). 게임 스레드(수집)와 렌더 스레드(뷰 자원)가 같은 값을 쓴다. */
        static uint32 getMaxExtraViewCount();
        /**
         * @brief 추가 뷰 요청을 @p outListView 에 채웁니다(지우고 채운다).
         * @param mainViewProj 주 시점의 뷰-투영(보이는가 판정의 절두체와 화면 크기).
         * @param mainPosition 주 시점의 눈 위치(화면 크기 판정).
         * @param outputWidth  주 출력의 크기(화면 사각형 뷰의 픽셀 크기를 정한다). 0 이면 화면 사각형 뷰는 건너뛴다.
         * @param autoScale    자동 렌더 배율. 화면 사각형 뷰의 내부 해상도에 곱한다(주 시점과 같은 규칙). 렌더 텍스처 뷰는 자기 크기가 데이터라 곱하지 않는다.
         * @param now          스케줄러 시각(초).
         * @param maxExtraViewCount 자리 수(`getMaxExtraViewCount`). 넘는 후보는 스케줄러가 뺀다.
         * @param pMainOcclusion 주 시점의 가림 타일 사본(`HZBOcclusion::getSnapshot`). nullptr 이면 가려짐을 보지 않는다. 호출하는 동안 살려 둔다.
         * @return 쉰 뷰 수와 자리를 얻지 못한 뷰 수입니다 — 부른 쪽(`RenderPacketViewSetup`)이 진단 값으로 든다(감시 값 `RenderView.HiddenCount` · `RenderView.OverflowCount`).
         */
        static CollectResult collectExtraViews( const GameObjectManager& manager, const CameraComponent* pMainCamera, const float4x4& mainViewProj, const float3& mainPosition,
                                                uint32 outputWidth, uint32 outputHeight, float32 autoScale, float64 now, uint32 maxExtraViewCount, const RenderViewBudget& budget, RenderViewScheduler& scheduler,
                                                const OcclusionTileSnapshot* pMainOcclusion, vector<RenderViewRequest>& outListView );
        /**
         * @brief 호스트 타깃 뷰(에디터 씬 뷰) 요청을 @p inoutListView 끝에 더합니다. 예산과 갱신 주기와 무관하게 매 프레임 그립니다.
         * @details 목록이 가득 찼으면(@p maxExtraViewCount) 마지막 추가 뷰 위치를 씁니다. 호스트 뷰는 빠지면 패널이 멈춰 보입니다.
         *          호스트 타깃은 화면 출력 뷰가 아니다: 이미지가 타깃 크기 그대로 보이고(늘이지 않는다, `ViewportTarget`) Present 의 업샘플이 없으므로
         *          `gv_renderScale` · 자동 렌더 배율을 곱하지 않는다(`applyScreenRenderScale` 은 화면 출력 뷰 전용). 내부 해상도는 타깃 크기 그대로(배율 1)다.
         *          카메라 출력의 `_resolutionScale` 이 1 이 아니면 풀만 작아지고 이미지가 늘어나므로 오류를 남기고 이 뷰를 더하지 않는다(렌더 텍스처 뷰도 같다).
         * @param viewMode 이 뷰의 보기 모드(씬 뷰 툴바, `FrameRenderer::getSceneViewMode`).
         */
        static void appendViewportView( CameraComponent& camera, const ViewportTarget& target, RenderViewMode viewMode, uint32 maxExtraViewCount, vector<RenderViewRequest>& inoutListView );

    private:
        /** @brief @p count 가 추가 뷰 자리 수로 쓸 수 있는 값인지(1 ~ `kExtraRenderViewCapacity`) 봅니다. */
        FUNCTION( TestCallable )
        static bool isValidMaxExtraViewCount( uint32 count ) { return 1 <= count && count <= kExtraRenderViewCapacity; }
    };
} // namespace sw
