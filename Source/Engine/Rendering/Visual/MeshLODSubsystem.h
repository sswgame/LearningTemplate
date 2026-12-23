/**
 * @file MeshLODSubsystem.h
 * @brief 메시 LOD 고르기입니다. LOD 단계가 여럿인 메시(`Mesh::getLODs`)를 그리는 컴포넌트마다 화면 오차로 단계를 정합니다. 씬 서브시스템(`ISceneSubsystem`)라 매니저마다 하나 있고,
 *        `SceneFrameStep::FlushEnd` 단계(그리기 전, 트랜스폼을 펼친 뒤)에서 돕니다. 얻기는 `manager.getSubsystem<MeshLODSubsystem>()` 입니다.
 * @details 단계마다 임포트가 적은 단순화 오차(`MeshLOD::_error`, 메시 공간 단위)가 있고, 오차 × 투영 / 깊이가 허용 픽셀(`MeshLODSettings::_maxErrorPixels`) 이하인 가장 거친 단계를 그린다.
 *          언리얼 Nanite · HLOD 의 화면 오차 판정과 같은 자리이고, GPU 인스턴스 LOD(`gpu_cull.hlsl`)가 같은 식(`LODView::computeAllowedError`)을 쓴다.
 *          뷰는 렌더 패킷 빌더가 프레임마다 넣는다(주 시점과 이번 프레임에 그리는 추가 뷰. 애니메이션 LOD 와 같은 목록, `RenderPacketSceneCollector::updateLODViews`).
 *          대기 뷰(컷 프리롤의 카메라, `CameraManagerComponent`)가 있으면 그 시점의 오차도 본다. 컷 첫 프레임에 그 시점의 단계로 바로 그린다.
 *          스킨 칸으로 그리는 컴포넌트는 고른 단계의 정점 합이 변형 풀 예산을 넘으면 화면 오차가 작게 느는 쪽부터 거친 단계로 내린다(`fitSkinDeformBudget`).
 *          단계를 바꾸면 컴포넌트가 렌더 상태를 더티로 표시하고, 렌더 수집이 그 단계의 정점 범위로 배치를 나눈다(`MeshComponent::findDrawSection`).
 *          GPU 가 고를 수 있는 메시(`isGPUSelectable`)는 컬링이 인스턴스마다 고르고 단계 사이를 디더 크로스페이드한다(`gpu_cull.hlsl` `advanceLODFade`). CPU 가 고르는 컴포넌트의
 *          크로스페이드는 계획 PreloadAndLOD P9 의 남은 일이다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FrameJob.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

namespace sw
{
    class GameObjectManager;
    class Mesh;
    class MeshComponent;

    /** @class MeshLODSubsystem @brief 씬 하나의 메시 LOD 고르기입니다. 파일 머리말 참고. */
    class SW_API MeshLODSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 메시 LOD 는 그리기 전용이다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "MeshLODSubsystem" );
        /** @brief 고정 단계가 없음(화면 오차로 고른다)을 뜻하는 `setForcedLOD` 값입니다. */
        static constexpr int32 kPickByScreenError = -1;

        explicit MeshLODSubsystem( GameObjectManager& manager );
        ~MeshLODSubsystem() override                           = default;
        MeshLODSubsystem( const MeshLODSubsystem& )            = delete;
        MeshLODSubsystem& operator=( const MeshLODSubsystem& ) = delete;

        /** @brief 프레임 단계 `FlushEnd` 에서 LOD 목록(`PrimitiveRegistry::getLODPrimitives`)의 고르기를 워커에 넘깁니다. 단계는 `completeFrameJob` 이 적용합니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 넘긴 고르기를 기다리고 고른 단계를 목록 순서로 적용합니다(`DestroyPost` 본문 앞). 넘긴 것이 없으면 아무 일도 하지 않습니다. */
        void completeFrameJob() override;
        /** @brief 넘긴 고르기를 기다리고 결과를 버립니다. 목록은 컴포넌트가 떨어질 때 빠지고, 뷰는 다음 씬에서도 씁니다. */
        void      onSceneCleared() override { (void)_job.finish(); }
        FrameJob* findFrameJob() override { return &_job; }

        /** @brief 이번 프레임에 그린 뷰들입니다(렌더 패킷 빌더, 게임 스레드). 뷰가 없으면(받기 전 · 카메라 없는 프레임) 고르지 않고 지난 단계를 둔다(`hasViews`). */
        void setViews( const vector<LODView>& listView );
        /** @brief 곧 볼 시점(대기 뷰)을 넣습니다. 풀 때까지 그 시점의 화면 크기도 본다. */
        void setPendingView( const LODView& view );
        void clearPendingView();
        bool hasPendingView() const { return _views._pendingView.has_value(); }
        /**
         * @brief 이번 프레임의 단계를 GPU 컬링이 아니라 CPU(`update`)가 골라야 하면 true 입니다 — 단계를 고정했거나(`setForcedLOD`), 대기 뷰(컷 준비)가 있거나, 뷰가 없다.
         * @details GPU 인스턴스 LOD(`GPUSceneBuilder` 의 LOD 그룹)는 렌더가 그린 뷰의 화면 오차로만 고른다. 고정 단계 · 대기 뷰 · 뷰 없음은 그 뷰들이 모르는 입력이라 CPU 선택이 맡는다.
         */
        bool needsCPUSelection() const;
        /**
         * @brief @p mesh 를 스킨 칸 @p skinSlot 으로 그리는 것의 단계를 GPU 컬링이 고를 수 있으면 true 입니다. GPU 그룹(`GPUSceneBuilder::applyGPULODGroup`)과 CPU 선택(`update`)이 같은 규칙을 쓴다.
         * @details 스킨 칸이 있으면(칸마다 그리는 단계 하나만 스키닝한다, `GPUMeshMorphPool`) 구간 메시면(구간마다 단계 범위, `MeshComponent::findDrawSection`) 컴포넌트가 고른 단계를 그려야 하므로
         *          늘 CPU 가 고른다(언리얼도 스켈레탈 메시 LOD 는 컴포넌트가 CPU 에서 고르고 GPU 인스턴스 LOD 는 정적 메시만이다).
         */
        static bool isGPUSelectable( const Mesh& mesh, uint32 skinSlot );
        /**
         * @brief GPU 컬링이 단계를 고르는 중임을 알립니다(`GPUSceneBuilder` 가 빌드마다 정한다). 켜 있고 `needsCPUSelection` 이 아니면 `update` 는 고르지 않는다 — 단계를 고르는 쪽이 둘이면
         *        컴포넌트마다 프레임마다 `setLODIndex` 가 렌더 상태를 더럽혀 부분 수집이 헛돈다.
         */
        void setGPUSelectionActive( bool bActive ) { _bGPUSelectionActive = bActive ? SW_TRUE : SW_FALSE; }
        /**
         * @brief 화면 오차를 잴 뷰(이번 프레임 뷰 또는 대기 뷰)가 있으면 true 입니다(`LODViewSet::hasViewToMeasure`). LOD 고르기와 텍스처 스트리밍의 화면 크기 기록이 이것을 본다.
         * @details 빈 뷰 목록(카메라를 지운 프레임 · 씬을 바꾸는 사이)도 "뷰 없음" 이다 — 받았다고 치면 모든 허용 오차가 무한이라 메시가 가장 거친 단계로, 텍스처가 작은 밉으로 간다.
         */
        bool hasViews() const { return _views.hasViewToMeasure(); }
        /** @brief 컴포넌트의 경계 구를 모든 뷰(대기 뷰 포함)에서 본 가장 큰 화면 크기입니다. 어느 뷰에도 없으면 0 입니다(텍스처 밉 요청 우선순위도 이것을 쓴다). */
        float32 computeScreenSize( const MeshComponent& component ) const;
        /** @brief 뷰 묶음 @p views 에서 본 화면 크기입니다. 워커 일은 넘길 때 베낀 뷰로 잽니다. */
        static float32 computeScreenSize( const LODViewSet& views, const MeshComponent& component );
        /** @brief 지금 쥔 뷰 묶음입니다(게임 스레드). */
        const LODViewSet& getViews() const { return _views; }
        /**
         * @brief 컴포넌트 메시가 모든 뷰(대기 뷰 포함)에서 허용 픽셀 안에 드는 가장 큰 단계 오차(메시 공간 단위)입니다. 가장 엄한 뷰가 정한다.
         * @details 월드 허용(`LODView::computeAllowedError`)을 월드 최대 축 스케일로 나눈다. 뷰가 있는데 어느 뷰의 절두체에도 없으면 `MathUtil::kMaxFloat`(가장 거친 단계)입니다.
         *          뷰가 없으면(`hasViews` 거짓 — 빈 뷰 목록) 값이 없다. 그때 무한으로 답하면 부르는 쪽이 가장 거친 단계를 고른다(지난 단계를 둬야 한다).
         */
        [[nodiscard]] optional<float32> computeAllowedError( const MeshComponent& component ) const;
        /**
         * @brief 이 씬의 모든 메시를 화면 오차와 상관없이 단계 @p lodIndex 로 그립니다(`kPickByScreenError` 면 화면 오차로 고른다). 메시 미리보기 창 · 개발 도구(`-gv_meshLodForce`)가 단계를 고정해 비교한다.
         * @details 메시의 단계 수를 넘는 값은 가장 낮은 단계로 그려진다(`MeshComponent::setLODIndex`).
         */
        void  setForcedLOD( int32 lodIndex ) { _forcedLOD = lodIndex; }
        int32 getForcedLOD() const { return _forcedLOD; }

        /**
         * @brief 허용 오차 @p allowedError(`computeAllowedError`)에서 지금 단계 @p currentLOD 다음에 그릴 단계입니다. 거친 쪽은 바로, 고운 쪽은 여유(`MeshLODSettings::_refineHysteresis`.
         *        문턱에서 카메라가 흔들려 단계가 프레임마다 오가지 않게)를 두고 바꾼다.
         * @details 메시 하나의 판정이라 테스트가 뷰 없이 직접 부른다.
         */
        static uint32 selectNextLOD( const Mesh& mesh, float32 allowedError, uint32 currentLOD );

        /** @brief 스킨 변형 풀 예산 맞추기(`fitSkinDeformBudget`)의 후보 하나입니다. 스킨 칸으로 그리고 CPU 가 화면 오차로 단계를 고른 컴포넌트입니다. */
        struct SkinBudgetCandidate
        {
            const Mesh* _pMesh{ nullptr };
            float32     _allowedError{ 0.0f }; ///< 허용 오차(`computeAllowedError`, 메시 공간 단위)
            uint32      _currentLOD{ 0 };      ///< 지난 프레임 단계(고운 쪽 여유의 기준)
            uint32      _lodIndex{ 0 };        ///< 들어올 때는 화면 오차로 고른 단계(`selectNextLOD`), 나갈 때는 예산에 맞춘 단계
            /// 배율이 같은 후보끼리 먼저 내릴 차례(`PrimitiveComponent::getPrimitiveIndex`). 후보 목록 순서는 메시가 도착한 차례라 실행마다 달라 그것으로 가르면 같은 장면이 다른 단계를 고른다
            uint32 _primitiveIndex{ 0 };
        };
        /**
         * @brief 후보들의 스킨 결과 정점 합(`GPUMeshMorphPool` 은 칸마다 그 단계 정점만큼 쓴다)이 @p budgetVertices 를 넘으면 모든 후보의 허용 오차에 같은 배율을 곱해 합을 예산 안에 넣습니다.
         * @return 맞춘 뒤의 정점 합입니다. 모두 가장 거친 단계여도 넘으면 예산보다 크다(그때는 풀이 넘친 캐릭터를 빼고 오류를 남긴다).
         * @details 배율은 "다음 단계로 내렸을 때의 오차 / 허용" 이 작은 캐릭터부터 한 단계씩 내려 합이 예산에 닿을 때까지 키운다. 먼 캐릭터일수록 허용이 커 먼저 내려간다
         *          (Nanite 의 예산에 따른 오차 문턱 조정 · 유니티 LOD bias 자리. 언리얼 스킨 캐시는 한도를 넘으면 그리는 길을 바꿀 뿐 단계를 고르지 않는다).
         *          단계는 배율을 곱한 허용으로 `selectNextLOD` 를 다시 돌려 정한다. 예산 때문에 내려간 캐릭터도 배율 × 허용이 여유(`_refineHysteresis`)만큼 줄어야 고운 쪽으로 돌아온다.
         *          예산이 남으면 아무것도 바꾸지 않는다. 메시와 수만 보므로 테스트가 뷰 없이 부른다.
         */
        static uint64 fitSkinDeformBudget( vector<SkinBudgetCandidate>& inoutListCandidate, uint64 budgetVertices );
        /**
         * @brief 컴포넌트 하나의 LOD 판정을 한 줄로 설명합니다(LOD 판정 확인 — 개발 명령 `lod.explain`).
         * @details `LOD <지금>/<단계 수> screen <화면 크기> allowed error <허용 오차> errors [<단계별 오차>] by <고른 쪽>`. 고른 쪽은 forced(고정 단계) · no-views(뷰 없음, 지난 단계) ·
         *          gpu(GPU 컬링이 인스턴스마다 고른다. 컴포넌트 단계는 쓰지 않는다) · cpu(화면 오차 + 고운 쪽 여유) · section(주 메시를 따른다) · single(단계가 하나)다.
         *          보기 모드 LODLevel 이 색으로 보이는 것을 숫자로 확인한다.
         */
        string explainLOD( const MeshComponent& component ) const;

    private:
        /** @brief `_listPickedLOD` 칸의 "단계를 건드리지 않는다" 입니다(구간 컴포넌트 · GPU 가 고르는 것 · 뷰 없음). */
        static constexpr uint32 kKeepLOD = constant::invalid_index::kUint32;

        /** @brief 컴포넌트 하나의 이번 프레임 판정입니다. */
        struct LODPick
        {
            uint32  _lodIndex{ kKeepLOD }; ///< 줄 단계(`kKeepLOD` 면 그대로)
            float32 _allowedError{ 0.0f }; ///< 화면 오차로 골랐을 때의 허용 오차(스킨 예산 맞추기가 쓴다). 고정 단계 · 그대로면 0
        };

        /** @brief 컴포넌트 하나에 이번 프레임 줄 단계입니다. 읽기만 하므로 워커가 부른다(`runPickJob` 의 병렬 본문). */
        LODPick pickLOD( const MeshComponent& component, int32 forcedLOD, bool bGPUPicks ) const;
        /** @brief 스킨 칸으로 그리는 컴포넌트의 고른 단계를 변형 풀 예산(`RenderSettings::_meshDeformPoolMaxVertices`) 안으로 내립니다(`fitSkinDeformBudget`). 고르기 뒤 같은 워커 일이 부른다. */
        void fitPickedSkinLODs();
        /** @brief 넘긴 일입니다(워커). 씬은 읽기만 하고 `_listPickedLOD` · 스킨 후보 목록에만 씁니다. */
        void runPickJob();
        /** @brief `computeAllowedError( component )` 의 뷰 묶음을 받는 형태입니다(워커 일은 베낀 뷰). */
        static optional<float32> computeAllowedError( const LODViewSet& views, const MeshComponent& component );

    private:
        GameObjectManager&          _manager;
        LODViewSet                  _views;
        LODViewSet                  _jobViews;              ///< 넘긴 일이 보는 뷰(넘긴 뒤의 `setViews` · 대기 뷰 변경과 겹치지 않게 베낀다)
        vector<LODPick>             _listPickedLOD;         ///< LOD 목록과 같은 순서로 이번 프레임에 고른 단계(재사용). 워커는 자기 칸에만 쓰고 적용은 게임 스레드가 차례로 한다
        vector<SkinBudgetCandidate> _listSkinCandidate;     ///< 스킨 예산 후보(재사용)
        vector<uint32>              _listSkinCandidatePick; ///< 후보마다 `_listPickedLOD` 의 칸 번호(재사용)
        int32                       _forcedLOD;             ///< 씬 단위로 고정한 단계(`kPickByScreenError` = 화면 오차로 고른다)
        int32                       _jobForcedLOD;          ///< 넘긴 일이 보는 고정 단계(넘긴 뒤의 `setForcedLOD` 와 겹치지 않게 옮겨 둔다)
        uint8                       _bGPUSelectionActive;   ///< GPU 컬링이 단계를 고르는 중이다(`setGPUSelectionActive`)
        uint8                       _bJobGPUPicks;          ///< 넘긴 일의 "GPU 가 고른다"
        FrameJob                    _job;                   ///< 넘긴 고르기 일. 일이 읽는 위 멤버보다 먼저 소멸하게 마지막에 둔다
    };
} // namespace sw
