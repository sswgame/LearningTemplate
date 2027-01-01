/**
 * @file MeshLODSubsystem.h
 * @brief 메시 LOD 고르기입니다. LOD 단계가 여럿인 메시(`Mesh::getLODs`)를 그리는 컴포넌트마다 화면 오차로 단계를 정합니다. 씬 서브시스템(`ISceneSubsystem`)라 매니저마다 하나 있고,
 *        `SceneFrameStep::FlushEnd` 단계(그리기 전, 트랜스폼을 펼친 뒤)에서 돕니다. 얻기는 `manager.getSubsystem<MeshLODSubsystem>()` 입니다.
 * @details 단계마다 임포트가 적은 단순화 오차(`MeshLOD::_error`, 메시 공간 단위)가 있고, 오차 × 투영 / 깊이가 허용 픽셀(`MeshLODSettings::_maxErrorPixels`) 이하인 가장 거친 단계를 그린다.
 *          언리얼 Nanite · HLOD 의 화면 오차 판정과 같은 자리이고, GPU 인스턴스 LOD(`gpu_cull.hlsl`)가 같은 식(`LODView::computeAllowedError`)을 쓴다.
 *          뷰는 렌더 패킷 빌더가 프레임마다 넣는다(주 시점과 이번 프레임에 그리는 추가 뷰. 애니메이션 LOD 와 같은 목록, `RenderPacketSceneCollector::updateLODViews`).
 *          대기 뷰(컷 프리롤의 카메라, `CameraManagerComponent`)가 있으면 그 시점의 오차도 본다. 컷 첫 프레임에 그 시점의 단계로 바로 그린다.
 *          스킨 칸으로 그리는 컴포넌트는 고른 단계의 정점 합이 변형 풀 예산을 넘으면 화면 오차가 작게 느는 쪽부터 거친 단계로 내린다(`fitSkinDeformBudget`).
 *          단계를 바꾸면 컴포넌트가 렌더 상태를 더티로 표시하고, 렌더 수집이 그 단계의 정점 범위로 배치를 나눈다(`MeshComponent::tryGetDrawSection`).
 *          GPU 가 고를 수 있는 메시(`isGPUSelectable`)는 컬링이 인스턴스마다 고르고 단계 사이를 디더 크로스페이드한다(`gpu_cull.hlsl` `advanceLODFade`). CPU 가 고르는 컴포넌트의
 *          크로스페이드는 남은 일이다.
 *
 *          워커 일은 살아 있는 객체를 읽지 않는다(`SnapshotFrameJob`). 일이 가진 메시 칸 사본(`MeshSlotCopy`, 바뀐 칸만 갱신)과 베낀 뷰만 읽고, 다음 프레임의 `FlushEnd` 앞에서 합류해 적용한다
 *          (언리얼 `FPrimitiveSceneProxy` 처럼 게임 객체와 따로 둔 사본). `GPUSceneBuilder` 의 후보는 렌더러 층이고 렌더가 없는 실행에는 없어 여기서 따로 든다.
 *          한 프레임 늦어도 새로 생긴 · 다시 쓴 칸 · 메시가 바뀐 · 순간이동한 컴포넌트는 늦추지 않고 `update` 가 그 자리에서 고른다(지난 자리의 거친 단계로 그리지 않게).
 *          GPU 가 고르던 것을 CPU 가 넘겨받는 프레임과 고정 단계가 바뀐 프레임은 모든 칸을 그 자리에서 고른다. 그 밖의 카메라 컷은 프리롤(대기 뷰)이 없으면 첫 프레임을 지난 단계로 그린다.
 *          사본은 컴포넌트 · 메시에서 온 값만 들어 렌더 상태가 바뀐 칸만 다시 베낀다. 월드 경계는 사본에 두지 않고 트랜스폼 저장소에서 구한다: 워커 일에는 CPU 가 단계를 고르는 칸의 것만
 *          싣고(`PickInput::_listBounds`), 텍스처 스트리밍은 이번 몫의 칸만 `getSlotCopies` 와 저장소로 구한다. 움직이기만 한 칸은 컴포넌트를 읽지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class Mesh;
    class MeshComponent;

    /** @class MeshLODSubsystem @brief 씬 하나의 메시 LOD 고르기입니다. 파일 머리말 참고. */
    REFLECT( DevReflect )
    class SW_API MeshLODSubsystem final : public ISceneSubsystem
    {
    public:
        /** @brief 고르기에 드는 메시 단계 표의 값 사본입니다. 워커가 메시 대신 읽습니다(핫 리로드가 메시를 제자리에서 바꾼다). */
        struct SW_API Table
        {
            vector<float32> _listError;       ///< LOD 1 이상의 단순화 오차(거칠수록 작아지지 않는다)
            vector<uint32>  _listVertexCount; ///< LOD 0 부터의 정점 수

            Table() = default;
            explicit Table( const Mesh& mesh ) { assign( mesh ); }
            /** @brief @p mesh 의 표를 베낍니다. */
            void assign( const Mesh& mesh );
            /** @brief 오차가 @p allowedError 이하인 단계의 수, 곧 그릴 단계입니다(오차는 `Mesh::setLODs` 가 단조로 둔다). */
            uint32 selectLOD( float32 allowedError ) const;
        };

        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 메시 LOD 는 그리기 전용이다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "MeshLODSubsystem", MemoryTag::RenderCPU );
        /** @brief 고정 단계가 없음(화면 오차로 고른다)을 뜻하는 `setForcedLOD` 값입니다. */
        static constexpr int32 kPickByScreenError = -1;

        /** @brief 화면 크기 · 허용 오차를 재는 월드 경계 구와 월드 최대 축 스케일입니다. */
        struct SW_API WorldBounds
        {
            float3  _center{};
            float32 _radius{ 0.0f };
            float32 _worldScale{ 1.0f };

            /** @brief 메시 공간 경계 구를 월드 행렬 @p world 로 옮깁니다. */
            static WorldBounds make( const float3& localCenter, float32 localRadius, const float4x4& world );
            /** @brief @p component 의 지금 자리의 경계입니다(게임 스레드 — 트랜스폼이 더티면 여기서 펼친다). */
            static WorldBounds compute( const MeshComponent& component );
        };

        /** @brief 메시 칸(`PrimitiveRegistry::getAll`) 하나의 사본입니다. 움직여도 바뀌지 않는 값만 둔다 — 월드 값은 트랜스폼 저장소에 있다(`PrimitiveRegistry::getTransformSlots`). */
        struct MeshSlotCopy
        {
            Table         _levels;
            IdentityToken _meshID;              ///< 베낀 메시의 내용 토큰(`Mesh::getContentID`). 빈 칸 · 메시 없음이면 빈 토큰
            float3        _localCenter{};       ///< 메시 공간 경계 구 중심
            float32       _localRadius{ 0.0f }; ///< 메시 공간 경계 구 반지름
            float32       _uvDensity{ 0.0f };   ///< 메시 UV 밀도 / 메시 반지름(텍스처 스트리밍)
            uint32        _serial{ 0 };         ///< 칸에 들어온 차례(`PrimitiveRegistry::getPrimitiveSerials`)
            uint32        _skinSlot{ constant::InvalidIndex::kUint32 };
            uint16        _teleportSerial{ 0 };
            uint8         _lodIndex{ 0 };
            uint8         _bSectionComponent : 1;
            uint8         _bHasSections      : 1;
            uint8         _bSkinned          : 1;

            MeshSlotCopy()
                : _bSectionComponent{ SW_FALSE }
                , _bHasSections{ SW_FALSE }
                , _bSkinned{ SW_FALSE }
            {
            }
        };

        explicit MeshLODSubsystem( GameObjectManager& manager );
        ~MeshLODSubsystem() override;
        MeshLODSubsystem( const MeshLODSubsystem& )            = delete;
        MeshLODSubsystem& operator=( const MeshLODSubsystem& ) = delete;

        /** @brief 프레임 단계 `FlushEnd` 에서 바뀐 칸의 사본을 맞추고, 새 칸은 바로 고르고, 나머지의 고르기를 워커에 넘깁니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 넘긴 고르기를 기다리고 단계가 바뀌는 칸(과 스킨 칸)만 적용합니다(다음 프레임의 `FlushEnd` 본문 앞). 그사이 사라졌거나 바뀐 칸은 버립니다. */
        void completeFrameJob() override;
        /** @brief 넘긴 고르기를 기다리고 결과와 사본을 버립니다. 뷰는 다음 씬에서도 씁니다. */
        void      onSceneCleared() override;
        FrameJob* findFrameJob() override { return _job.getFrameJob(); }

        /** @brief 메시 칸 사본입니다(게임 스레드, `update` 가 맞춘 것). 뷰도 고정 단계도 없으면 비어 있습니다. */
        const vector<MeshSlotCopy>& getSlotCopies() const { return _job.getInput()._listSlot; }

        /** @brief 이번 프레임에 그린 뷰들입니다(렌더 패킷 빌더, 게임 스레드). 뷰가 없으면(받기 전 · 카메라 없는 프레임) 고르지 않고 지난 단계를 둔다(`hasViews`). */
        void setViews( const vector<LODView>& listView );
        /** @brief 곧 볼 시점(대기 뷰)을 넣습니다. 풀 때까지 그 시점의 화면 크기도 본다. */
        void setPendingView( const LODView& view );
        void clearPendingView();
        /**
         * @brief 이번 프레임의 단계를 GPU 컬링이 아니라 CPU(`update`)가 골라야 하면 true 입니다 — 단계를 고정했거나(`setForcedLOD`), 대기 뷰(컷 준비)가 있거나, 뷰가 없다.
         * @details GPU 인스턴스 LOD(`GPUSceneBuilder` 의 LOD 그룹)는 렌더가 그린 뷰의 화면 오차로만 고른다. 고정 단계 · 대기 뷰 · 뷰 없음은 그 뷰들이 모르는 입력이라 CPU 선택이 맡는다.
         */
        bool needsCPUSelection() const;
        /**
         * @brief @p mesh 를 스킨 칸 @p skinSlot 으로 그리는 것의 단계를 GPU 컬링이 고를 수 있으면 true 입니다. GPU 그룹(`GPUSceneBuilder::applyGPULODGroup`)과 CPU 선택(`update`)이 같은 규칙을 쓴다.
         * @details 스킨 칸이 있으면(칸마다 그리는 단계 하나만 스키닝한다, `GPUDeformPool`) 구간 메시면(구간마다 단계 범위, `MeshComponent::tryGetDrawSection`) 컴포넌트가 고른 단계를 그려야 하므로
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
        /**
         * @brief 컷 · 순간 이동한 프레임에 `setViews` 뒤에 부릅니다. 모든 칸을 고운 쪽 여유 없이 지금 골라 적용합니다(게임 스레드, 틱 밖, 트랜스폼을 펼친 뒤).
         * @details 지난 시점의 단계는 새 시점의 이력이 아니다. 다음 `update` 를 기다리면 컷 프레임이 옛 단계로 그려지고 다음 프레임에 튄다.
         *          GPU 가 고르는 인스턴스 단계는 렌더가 뷰 컷(`RenderViewSettings::_bCut`)으로 따로 지운다.
         */
        void selectForViewCut();
        /** @brief `selectForViewCut` 을 부른 횟수입니다. 이 값이 바뀌면 화면 크기를 나눠 재는 쪽(텍스처 스트리밍)이 바퀴를 처음부터 다시 돕니다. */
        uint32 getViewCutSerial() const { return _viewCutSerial; }
        /** @brief 지금 쥔 뷰 묶음입니다(게임 스레드). */
        const LODViewSet& getViews() const { return _views; }
        /**
         * @brief 이 씬의 모든 메시를 화면 오차와 상관없이 단계 @p lodIndex 로 그립니다(`kPickByScreenError` 면 화면 오차로 고른다). 메시 미리보기 창 · 개발 도구(`-gv_meshLodForce`)가 단계를 고정해 비교한다.
         * @details 메시의 단계 수를 넘는 값은 가장 낮은 단계로 그려진다(`MeshComponent::setLODIndex`).
         */
        void setForcedLOD( int32 lodIndex ) { _forcedLOD = lodIndex; }

        /** @brief 스킨 변형 풀 예산 맞추기(`fitSkinDeformBudget`)의 후보 하나입니다. 스킨 칸으로 그리고 CPU 가 화면 오차로 단계를 고른 컴포넌트입니다. */
        struct SkinBudgetCandidate
        {
            const Table* _pLevels{ nullptr };
            float32      _allowedError{ 0.0f }; ///< 허용 오차(`computeAllowedError`, 메시 공간 단위)
            uint32       _currentLOD{ 0 };      ///< 지난 프레임 단계(고운 쪽 여유의 기준)
            uint32       _lodIndex{ 0 };        ///< 들어올 때는 화면 오차로 고른 단계(`selectNextLOD`), 나갈 때는 예산에 맞춘 단계
            /// 배율이 같은 후보끼리 먼저 내릴 차례(메시 칸 번호, `PrimitiveComponent::getPrimitiveIndex`). 메시가 도착한 차례는 실행마다 달라 그것으로 가르면 같은 장면이 다른 단계를 고른다
            uint32 _primitiveIndex{ 0 };
        };

    private:
        bool hasPendingView() const { return _views._pendingView.has_value(); }
        /** @brief 컴포넌트의 경계 구를 모든 뷰(대기 뷰 포함)에서 본 가장 큰 화면 크기입니다. 어느 뷰에도 없으면 0 입니다. */
        float32 computeScreenSize( const MeshComponent& component ) const;
        /**
         * @brief 컴포넌트 메시가 모든 뷰(대기 뷰 포함)에서 허용 픽셀 안에 드는 가장 큰 단계 오차(메시 공간 단위)입니다. 가장 엄한 뷰가 정한다.
         * @details 월드 허용(`LODView::computeAllowedError`)을 월드 최대 축 스케일로 나눈다. 뷰가 있는데 어느 뷰의 절두체에도 없으면 `MathUtil::kMaxFloat`(가장 거친 단계)입니다.
         *          뷰가 없으면(`hasViews` 거짓 — 빈 뷰 목록) 값이 없다. 그때 무한으로 답하면 부르는 쪽이 가장 거친 단계를 고른다(지난 단계를 둬야 한다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        optional<float32> computeAllowedError( const MeshComponent& component ) const;
        /**
         * @brief 허용 오차 @p allowedError(`computeAllowedError`)에서 지금 단계 @p currentLOD 다음에 그릴 단계입니다. 거친 쪽은 바로, 고운 쪽은 여유 @p refineHysteresis(`MeshLODSettings::_refineHysteresis`.
         *        문턱에서 카메라가 흔들려 단계가 프레임마다 오가지 않게)를 두고 바꾼다.
         * @details 메시 하나의 판정이라 테스트가 뷰 없이 직접 부른다.
         */
        FUNCTION( TestCallable )
        static uint32 selectNextLOD( const Table& levels, float32 allowedError, uint32 currentLOD, float32 refineHysteresis );
        /**
         * @brief 후보들의 스킨 결과 정점 합(`GPUDeformPool` 은 칸마다 그 단계 정점만큼 쓴다)이 @p budgetVertices 를 넘으면 모든 후보의 허용 오차에 같은 배율을 곱해 합을 예산 안에 넣습니다.
         * @return 맞춘 뒤의 정점 합입니다. 모두 가장 거친 단계여도 넘으면 예산보다 크다(그때는 풀이 넘친 캐릭터를 빼고 오류를 남긴다).
         * @details 배율은 "다음 단계로 내렸을 때의 오차 / 허용" 이 작은 캐릭터부터 한 단계씩 내려 합이 예산에 닿을 때까지 키운다. 먼 캐릭터일수록 허용이 커 먼저 내려간다
         *          (Nanite 의 예산에 따른 오차 문턱 조정 · 유니티 LOD bias 자리. 언리얼 스킨 캐시는 한도를 넘으면 그리는 길을 바꿀 뿐 단계를 고르지 않는다).
         *          단계는 배율을 곱한 허용으로 `selectNextLOD` 를 다시 돌려 정한다. 예산 때문에 내려간 캐릭터도 배율 × 허용이 여유(@p refineHysteresis)만큼 줄어야 고운 쪽으로 돌아온다.
         *          예산이 남으면 아무것도 바꾸지 않는다. 메시와 수만 보므로 테스트가 뷰 없이 부른다.
         */
        FUNCTION( TestCallable )
        static uint64 fitSkinDeformBudget( vector<SkinBudgetCandidate>& inoutListCandidate, uint64 budgetVertices, float32 refineHysteresis );

    private:
        /** @brief 임포스터 카드 · 머티리얼 한 벌입니다. (메시, 색)마다 하나를 나눠 써 같은 유닛이 한 배치로 묶인다. */
        struct ImpostorDraw;

        /** @brief `MeshImpostorComponent` 마다 화면 크기로 카드와 원래 메시를 고릅니다(게임 스레드). 원래 메시로 돌아가는 여유는 @p refineHysteresis 입니다. */
        void updateImpostorLOD( float32 refineHysteresis );
        /** @brief (메시, 색)의 카드 · 머티리얼을 찾거나 만듭니다. 머티리얼이나 카드를 못 만들면 nullptr 입니다. */
        const ImpostorDraw* getOrCreateImpostorDraw( const MeshComponent& component, const Mesh& mesh, const float4& tint );

        /** @brief `LODSelection` 의 "단계를 건드리지 않는다" 입니다(구간 컴포넌트 · GPU 가 고르는 것 · 뷰 없음). */
        static constexpr uint32 kKeepLOD = constant::InvalidIndex::kUint32;

        /** @brief 칸 하나의 판정입니다. */
        struct LODSelection
        {
            uint32  _lodIndex{ kKeepLOD }; ///< 줄 단계(`kKeepLOD` 면 그대로)
            float32 _allowedError{ 0.0f }; ///< 화면 오차로 골랐을 때의 허용 오차(스킨 예산 맞추기가 쓴다). 고정 단계 · 그대로면 0

            /** @brief 어느 뷰의 절두체에도 없다고 판정했으면 true 입니다(`LODViewSet::computeAllowedError` 의 `kMaxFloat`). 그런 스킨 칸은 변형 풀 예산을 차지하지 않는다. */
            bool isOutOfView() const;
        };

        /** @brief 넘기는 고르기의 입력입니다. 일이 도는 동안 바뀌지 않습니다. */
        struct PickInput
        {
            LODViewSet           _views;
            vector<MeshSlotCopy> _listSlot;                 ///< 메시 칸 순서의 사본
            vector<WorldBounds>  _listBounds;               ///< 메시 칸 순서의 월드 경계. `isPickedByCPU` 인 칸만 맞다
            uint64               _skinBudget{ 0 };          ///< 변형 풀 예산(정점)
            float32              _errorNDC{ 0.0f };         ///< 허용 화면 오차(`MeshLODSettings::computeErrorNDC`)
            float32              _refineHysteresis{ 0.0f }; ///< 고운 쪽 여유(`MeshLODSettings::_refineHysteresis`)
            int32                _forcedLOD{ kPickByScreenError };
            uint8                _bGPUPicks{ SW_FALSE }; ///< GPU 컬링이 고른다
            uint8                _bViewCut{ SW_FALSE };  ///< 뷰 컷 — 지금 단계를 이력으로 보지 않는다(`selectForViewCut`)

            /** @brief 고운 쪽 여유의 기준 단계입니다. 뷰 컷이면 0(여유 없이 화면 오차 그대로)입니다. */
            uint32 getHistoryLOD( const MeshSlotCopy& copy ) const { return _bViewCut == SW_TRUE ? 0u : copy._lodIndex; }
            /** @brief 이 칸의 단계를 여기서 고르면 true 입니다. 단계가 하나인 메시 · 빈 칸 · 구간 컴포넌트 · GPU 가 고르는 칸은 아닙니다. */
            bool isPickedByCPU( const MeshSlotCopy& copy ) const;
        };

        /** @brief 넘긴 고르기의 출력입니다. */
        struct PickOutput
        {
            vector<LODSelection>        _listPicked;            ///< 메시 칸 순서의 고른 단계(재사용)
            vector<SkinBudgetCandidate> _listSkinCandidate;     ///< 스킨 예산 후보(재사용)
            vector<uint32>              _listSkinCandidatePick; ///< 후보마다 `_listPicked` 의 칸 번호(재사용)
            vector<uint32>              _listApplySlot;         ///< 게임 스레드가 적용할 칸 — 단계가 바뀌는 칸과 스킨 칸(재사용)
        };

        /** @brief 칸 사본 하나에 줄 단계입니다. @p bounds 는 그 칸의 `PickInput::_listBounds` 입니다. */
        static LODSelection computeLOD( const PickInput& input, const MeshSlotCopy& copy, const WorldBounds& bounds );
        /** @brief 움직이거나 바뀐 칸 가운데 CPU 가 단계를 고르는 것(`PickInput::isPickedByCPU`)의 월드 경계를 트랜스폼 저장소에서 구합니다. 사본을 맞춘 뒤에 부릅니다. */
        void refreshSlotBounds( PickInput& inoutInput );
        /** @brief 렌더 상태가 바뀐 칸의 사본을 맞춥니다. 새 칸 · 다시 쓴 칸 · 메시가 바뀐 칸 · 순간이동한 칸은 `_listFreshSlot` 에 담습니다. */
        void refreshSlotCopies( vector<MeshSlotCopy>& inoutListSlot );
        /** @brief 사본을 비우고 다음에 전부 다시 베끼게 합니다. */
        void releaseSlotCopies();
        /** @brief 새 칸(`_listFreshSlot`)을 게임 스레드에서 바로 고르고 적용합니다. */
        void selectFreshSlots( PickInput& inoutInput, PickOutput& inoutOutput );
        /** @brief 칸 @p slot 에 판정을 적용하고 적용한 단계를 돌려줍니다. 칸이 사본을 뜬 때의 컴포넌트 · 메시 내용이 아니거나 그 뒤 순간이동했으면 버리고 값이 없습니다. */
        optional<uint8> applySelection( uint32 slot, const MeshSlotCopy& copy, const LODSelection& pick );
        /** @brief 스킨 칸으로 그리는 컴포넌트의 고른 단계를 변형 풀 예산(`RenderSettings::_meshDeformPoolMaxVertices`) 안으로 내립니다(`fitSkinDeformBudget`). */
        static void fitSelectedSkinLODs( const PickInput& input, PickOutput& inoutOutput );
        /** @brief 넘긴 일의 본문입니다(워커). */
        static void runSelectJob( const PickInput& input, PickOutput& outOutput );
        /** @brief 뷰 묶음과 월드 경계로 구한 허용 오차입니다. @p errorNDC 는 허용 화면 오차(`MeshLODSettings::computeErrorNDC`)입니다. */
        static optional<float32> computeViewAllowedError( const LODViewSet& views, const WorldBounds& bounds, float32 errorNDC );
        /** @brief GPU 선택 규칙입니다(`isGPUSelectable`). */
        static bool isGPUSelectable( uint32 skinSlot, bool bHasSections );

    private:
        GameObjectManager&                      _manager;
        LODViewSet                              _views;
        vector<uint32>                          _listChangedSlot;     ///< 이번에 맞출 칸(재사용)
        vector<uint8>                           _listChangedFlag;     ///< `_listChangedSlot` 순서의 "새 칸 · 스킨 칸이었음 · 스킨 칸임" 깃발(재사용)
        vector<uint32>                          _listFreshSlot;       ///< 이번에 바로 고를 칸(재사용)
        uint64                                  _copyGeneration;      ///< 사본을 맞춘 때의 메시 변경 세대(0 이면 전부 다시)
        uint64                                  _boundsGeneration;    ///< 월드 경계를 맞춘 때의 메시 변경 세대(0 이면 전부 다시)
        uint32                                  _copyReloadEpoch;     ///< 사본을 맞춘 때의 에셋 다시 읽기 판
        uint32                                  _skinnedSlotCount;    ///< 스킨 메시를 스킨 칸으로 그리는 사본 수
        uint32                                  _viewCutSerial;       ///< `getViewCutSerial`
        int32                                   _forcedLOD;           ///< 씬 단위로 고정한 단계(`kPickByScreenError` = 화면 오차로 고른다)
        uint8                                   _bGPUSelectionActive; ///< GPU 컬링이 단계를 고르는 중이다(`setGPUSelectionActive`)
        uint8                                   _bViewCutRequested;   ///< 다음 `update` 가 뷰 컷으로 고른다(`selectForViewCut`)
        SnapshotFrameJob<PickInput, PickOutput> _job;                 ///< 넘긴 고르기 일. 사본 · 고른 단계를 갖는다
        vector<unique_ptr<ImpostorDraw>>        _listImpostorDraw;    ///< `getOrCreateImpostorDraw`
    };
} // namespace sw
