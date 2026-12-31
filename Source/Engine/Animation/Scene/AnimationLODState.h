/**
 * @file AnimationLODState.h
 * @brief 애니메이션 LOD — 뷰(카메라 절두체) 가시성 · 화면 크기별 갱신 주기(URO) · 본 LOD · 중요도 예산(언리얼 Animation Budget Allocator)의 데이터와 식입니다.
 * @details 판정은 `AnimationSubsystem::LODBudget::update` 가 게임 스레드에서 프레임마다 한 번 합니다. 뷰는 엔진 루프가 주 시점 + 추가 뷰(화면 사각형 · 렌더 텍스처)로
 *          넣습니다(`AnimationSubsystem::setLODViews` — 배속 프레임은 게임 걸음마다). 표(단계 · 예산)는 데이터(`engine/animation/animation_lod.xml`)입니다.
 *          등급(`AnimationLODState::_lodGrade`)은 한 축이다 — 주기 단계와 예산이 정하고, 그래프 레이어 · 블렌드 스페이스 · 리그 노드(IK · 룩앳 · 스프링 본)가
 *          데이터의 `max_lod` 로 그 등급에서 꺼진다(`AnimationLODFade` 로 잇는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/EngineFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class EngineDefaultAssetsSubsystem;
    class SkeletonBoneLOD;
    class ValidationContext;

    /**
     * @brief 화면에 보이지 않는(뷰 밖 · 숨김) 유닛이 무엇을 계속 도는지입니다. 이름은 언리얼 `EVisibilityBasedAnimTickOption` 의 같은 값을 따른다.
     * @details 두 값 모두 시간 단계(상태 머신 · 알림 · 루트 모션 · 커브)는 매 프레임 돈다 — 화면 밖 적이 다가오는 거리 · 시간과 알림은 화면 안과 같다.
     *          다른 것은 본(포즈 · 모델 공간)뿐이다. 소켓 · 본을 읽어 판정하는 컴포넌트(래그돌 히트 존 · `HitWindow` 칼날 알림)는
     *          `AlwaysTickPoseAndRefreshBones` 를 요구하고, 아니면 로드 오류다(`SkeletalMeshComponent::validateBonesWhenNotRendered`).
     *          언리얼의 `OnlyTickMontagesWhenNotRendered` · `OnlyTickPoseWhenRendered`(시간도 멈춤)와 유니티 `CullCompletely` 는 두지 않는다 —
     *          멈춘 시간은 루트 모션 · 알림을 화면 밖에서 틀리게 하고, 시간 단계는 포즈보다 훨씬 싸다.
     *          유니티 `Animator.cullingMode` 로는 `AlwaysAnimate` · `CullUpdateTransforms` 와 같다.
     */
    ENUM()
    enum class VisibilityBasedAnimationTickOption : uint8
    {
        AlwaysTickPose = 0,            ///< 화면 밖에서는 시간만 돌고 본은 갱신하지 않는다(소켓 · 본은 마지막으로 보이던 포즈). 기본
        AlwaysTickPoseAndRefreshBones, ///< 화면 밖에서도 본을 갱신한다 — 주기는 `AnimationLODSettings::_offscreenUpdateRateDivisor`, 가장 가까운 등급 · 모든 본
    };

    struct AnimationLODSettings;
    struct AnimationBudgetItem;

    /**
     * @struct AnimationLODState
     * @brief LOD 판정의 결과 한 벌입니다. `AnimationSubsystem` 이 평가 앞에 정하고, 클라이언트(유닛 · 스프라이트 애니메이터)가 다음 평가에서 읽습니다.
     */
    struct SW_API AnimationLODState
    {
        float32  _screenSize{ 1.0f };           ///< 보이는 뷰들 중 가장 큰 화면 크기(경계 구 지름 / 화면 높이). 안 보이면 0
        float32  _significance{ 1.0f };         ///< 예산 배분의 우선순위(지금은 화면 크기)
        Duration _nodeFade{};                   ///< 등급으로 꺼지고 켜지는 노드 · 레이어가 가중치를 옮기는 시간(`AnimationLODSettings::_nodeFade`, 0 이면 즉시)
        uint32   _updateRateDivisor{ 1 };       ///< 포즈를 만드는 주기(프레임). 예산이 늘렸을 수 있다
        uint8    _rateLevel{ 0 };               ///< 고른 주기 단계(`AnimationLODSettings::_listRateLevel`)
        uint8    _lodGrade{ 0 };                ///< LOD 등급 — 주기 단계에 예산이 주기를 두 배로 늘린 횟수를 더한 것. 그래프 · 리그 노드의 `max_lod` 와 견준다(0 = 가장 가깝다)
        uint8    _boneLODLevel{ 0 };            ///< 본 LOD 단계(0 = 모든 본)
        uint8    _bInterpolate{ SW_FALSE };     ///< 건너뛴 프레임을 직전 두 포즈 사이 보간으로 채운다
        uint8    _bVisible{ SW_TRUE };          ///< 어느 뷰에라도 보인다
        uint8    _bVertexAnimation{ SW_FALSE }; ///< 정점 애니메이션(VAT)으로 그릴 만큼 멀다(군중 공유가 읽는다)

        // LOD 의 순수 식입니다(테스트가 그대로 부릅니다).
        /**
         * @brief 중요도 순으로 예산을 맞춥니다(언리얼 Animation Budget Allocator). 덜 중요한 것부터 주기를 두 배씩(상한까지) 늘려
         *        `Σ costPerEvaluation / 주기` 가 예산 이하가 될 때까지 갑니다. 예산이 0 이하이거나 이미 맞으면 손대지 않습니다.
         * @return 예상 비용(마이크로초, 배분 뒤)입니다.
         */
        static float32 allocateBudget( AnimationBudgetItem* pItem, uint32 itemCount, float32 costPerEvaluationMicroseconds, Duration budget,
                                       uint32 maxUpdateRateDivisor );
        /**
         * @brief 화면 크기와 표로 상태 하나를 만듭니다(가시성 · 주기 단계 · 보간 · 본 LOD · VAT). 예산은 따로입니다.
         * @details 안 보이면 주기는 `_offscreenUpdateRateDivisor`, 등급 · 본 LOD 는 0(가장 가깝다)이다 — 화면 밖에서 본을 갱신하는 판정 캐릭터
         *          (`AlwaysTickPoseAndRefreshBones`)의 소켓이 가까이 보이던 때와 같고, 등급이 접는 블렌드 스페이스 가지가 루트 모션 · 알림을 바꾸지 않는다.
         *          본을 갱신하지 않는 유닛(`AlwaysTickPose`)은 이 주기로 포즈를 만들지 않으므로 비용이 없다.
         */
        static AnimationLODState makeState( const AnimationLODSettings& settings, float32 screenSize, bool bVisible, const SkeletonBoneLOD* pBoneLOD );
        /**
         * @brief 예산이 고른 주기를 받습니다. 표의 주기보다 늘었으면 보간을 켜고, 두 배로 늘린 횟수만큼 등급을 올립니다(예산에 밀린 유닛도 먼 유닛처럼 노드를 끈다).
         * @details 언리얼 Animation Budget Allocator 는 주기만 늘리지만, 여기서는 같은 축(등급)으로 노드 LOD 까지 내린다 — 한 유닛의 비용을 주기와 노드 수 둘로 줄인다.
         */
        void applyBudgetDivisor( uint32 budgetedDivisor );
        /** @brief `max_lod` 가 @p maxLODGrade 인 노드가 이 등급에서 켜지는지입니다. 비면 모든 등급에서 켠다(언리얼 LOD Threshold 의 -1). */
        bool isNodeOn( const optional<int32> maxLODGrade ) const { return maxLODGrade.has_value() == false || static_cast<int32>( _lodGrade ) <= *maxLODGrade; }
    };

    /**
     * @struct AnimationLODFade
     * @brief 등급으로 꺼지고 켜지는 노드 하나의 LOD 가중치입니다(그래프 레이어 · 블렌드 스페이스 가지 · 리그 노드가 하나씩 든다).
     * @details 등급이 바뀌는 순간 노드를 끊지 않고 `_nodeFade` 동안 가중치를 옮긴다 — 꺼질 때는 끝까지 줄어든 뒤 비용이 사라지고, 켜질 때는 0 에서 다시 오른다.
     *          가는 중에 방향이 바뀌면 지금 값에서 이어 간다(튀지 않는다). 언리얼 애님 그래프의 LOD Threshold 는 끊어 끄고(블렌드 없음), 유니티 Animator 컬링은
     *          통째로 멈춘다 — 둘 다 경계에서 튀므로 여기서는 가중치로 잇는다.
     */
    struct SW_API AnimationLODFade
    {
        float32 _weight{ 1.0f }; ///< 지금 LOD 가중치(0..1). 노드의 다른 가중치에 곱한다

        /** @brief 등급 판정(@p bOn)으로 @p deltaSeconds 만큼 가중치를 옮깁니다. @p fadeSeconds 가 0 이하면 바로 목표값입니다. */
        void update( bool bOn, float32 deltaSeconds, Duration fadeSeconds );
        /** @brief 끝까지 꺼졌는지입니다(노드를 평가하지 않아도 된다). */
        bool isOff() const { return _weight <= 0.0f; }
    };

    /**
     * @struct AnimationLODRateLevel
     * @brief 화면 크기 한 구간의 갱신 주기입니다. 화면 크기가 `_minScreenSize` 이상인 첫 단계가 고릅니다.
     */
    REFLECT()
    struct SW_API AnimationLODRateLevel
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Smallest on-screen size (bounding sphere diameter / screen height) this level still covers" )
        float32 _minScreenSize{ 0.0f };
        PROPERTY( Min = 1, Tooltip = "Build the pose every N frames" )
        uint32 _updateRateDivisor{ 1 };
        PROPERTY( Tooltip = "Fill skipped frames by blending the last two poses" )
        bool _bInterpolate{ false };
    };

    /**
     * @struct AnimationLODSettings
     * @brief LOD 표(데이터)입니다(`engine/animation/animation_lod.xml`). 단계는 `_minScreenSize` 가 줄어드는 순이고 마지막 단계는 0 이어야 합니다(`validate`).
     * @details 화면 밖 유닛은 시간 · 알림 · 루트 모션만 흐르고 포즈를 만들지 않는다. 화면 밖에서도 본을 갱신하는 유닛(`VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones`,
     *          판정 캐릭터)만 `_offscreenUpdateRateDivisor` 주기로 만들고 예산에 들지 않는다(판정이 예산에 밀리지 않게). `_budget` 가 0 이면 예산을 보지 않습니다.
     *          예산 배분의 입력은 결정적 비용 모형(유닛 수 × `_meshCostMicroseconds`)이다 — 벽시계 측정값으로 배분하면 같은 입력이 기계 · 부하마다 다른 갱신 주기
     *          (그래서 다른 포즈 프레임)가 된다. 예산을 켜면 단가가 필수다(`validate`).
     *          `_vertexAnimationScreenSize` 보다 작은 군중 유닛은 정점 애니메이션(VAT)으로 그립니다(0 이면 쓰지 않음).
     *          파일은 리플렉션 구조체로 읽는다(`ConfigReader::readConfigXMLDocument` — 모르는 속성 · 자식 · 읽지 못한 값 · 범위 밖 숫자는 오류). 칸 표는 PROPERTY 가 기준이다.
     */
    REFLECT()
    struct SW_API AnimationLODSettings
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Update-rate levels from the largest on-screen size to 0 (at least one; the last must start at 0)" )
        vector<AnimationLODRateLevel> _listRateLevel;
        PROPERTY( Min = 1, Tooltip = "Update divisor for skeletalMeshes that are not visible but refresh bones (AlwaysTickPoseAndRefreshBones); the rest build no pose offscreen" )
        uint32 _offscreenUpdateRateDivisor{ 1 };
        PROPERTY( Min = 1, Tooltip = "Upper bound the budget allocator may raise a divisor to" )
        uint32 _maxUpdateRateDivisor{ 16 };
        PROPERTY( Min = 0.0, Tooltip = "Animation budget per frame (0: unlimited)", Units = ms )
        Duration _budget{};
        PROPERTY( Min = 0.0, Tooltip = "Modelled cost of one pose evaluation in microseconds - the budget divides by this, never by measured time (required when the budget is on)" )
        float32 _meshCostMicroseconds{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Crowd skeletalMeshes smaller than this on screen are drawn with vertex animation (0: never)" )
        float32 _vertexAnimationScreenSize{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Time a graph layer, blend branch or rig node takes to fade out or back in when the LOD grade crosses its max_lod (0: switch at once)", Units = s )
        Duration _nodeFade{};

        /** @brief 에셋 경로의 파일을 읽습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 기동이 읽어 둔 표(`EngineDefaultAssets::_animationLODSettings`)입니다. 못 읽으면 기동이 멈춘다. */
        [[nodiscard]] static const AnimationLODSettings& getLoaded( const EngineDefaultAssetsSubsystem& startup );
        /** @brief 단계가 비지 않았고, `_minScreenSize` 가 줄어드는 순이며, 마지막이 0 인지 봅니다. 어긋나면 @p context 에 오류를 적습니다. */
        void validate( ValidationContext& context ) const;
        /** @brief 화면 크기의 주기 단계입니다. 표가 비었으면 0 입니다. */
        uint32 selectRateLevel( float32 screenSize ) const;
    };

    /**
     * @struct AnimationBudgetItem
     * @brief 예산 배분에 넣는 클라이언트 하나입니다.
     */
    struct AnimationBudgetItem
    {
        float32 _significance{ 0.0f };
        uint32  _updateRateDivisor{ 1 }; ///< 표가 고른 주기(입력) — 배분이 늘린 값으로 덮습니다(출력)
    };

    /**
     * @class IAnimationLODClient
     * @brief LOD 판정을 받는 대상(스켈레탈 유닛, 스프라이트 애니메이터)입니다. `AnimationSubsystem::LODBudget::registerClient` 로 등록합니다.
     * @details 리플렉션 컴포넌트는 기반 클래스 하나만 두므로 컴포넌트가 이 인터페이스를 구현한 작은 객체를 하나 가진다(`SkeletalMeshComponent::LODClient`).
     *          판정은 평가 앞에 한 번 하고, 모든 함수를 워커가 클라이언트끼리 함께 부른다. 읽기 함수는 읽기만 하고(트랜스폼은 판정 앞에 풀어 둔다),
     *          결과를 받는 `applyAnimationLOD` 는 제 상태만 쓴다. 등록 · 해제나 다른 오브젝트를 건드리는 반응은 받은 상태를 읽는 게임 스레드 단계에 둔다.
     */
    class SW_API IAnimationLODClient
    {
    public:
        IAnimationLODClient()                                        = default;
        virtual ~IAnimationLODClient()                               = default;
        IAnimationLODClient( const IAnimationLODClient& )            = delete;
        IAnimationLODClient& operator=( const IAnimationLODClient& ) = delete;

        /** @brief 월드 경계 구를 반환합니다. 없으면 false 이며, 이 경우 항상 보이고 가장 중요한 것으로 취급합니다. */
        [[nodiscard]] virtual bool tryGetAnimationLODBounds( float3& outCenter, float32& outRadius ) const = 0;
        /**
         * @brief 그려지는지 반환합니다. false 면 뷰에 들어도 화면 밖과 같게 판정합니다(시간만 돌고 포즈를 만들지 않는다 — 언리얼 `AlwaysTickPose`).
         * @details 1인칭에서 숨긴 몸처럼 그리지 않는 유닛이 포즈 비용을 내지 않게 한다. 숨긴 채 본이 필요한 유닛은 `VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones` 를 고른다(화면 밖과 같은 규칙).
         *          모든 클라이언트가 정하도록 순수 가상이다 — 기본 "늘 그린다" 를 두면 새 클라이언트가 숨겨도 평가한다.
         */
        virtual bool isRendered() const = 0;
        /** @brief 본 LOD 테이블을 반환합니다(없으면 nullptr). */
        virtual const SkeletonBoneLOD* findBoneLOD() const { return nullptr; }
        /**
         * @brief 지금 그리는 메시 LOD 단계입니다(`MeshComponent::getLODIndex`). 메시가 LOD 를 가지지 않으면 없음입니다. 값이 있으면 본 LOD 단계는 화면 크기 임계값이 아니라 이 단계를 따릅니다 —
         *        임계값의 정본은 메시 단계 하나이고 본 LOD 표(`SkeletonBoneLOD`)는 단계마다 어느 본을 쓰는지만 정합니다(메시 단계 수가 더 많으면 마지막 본 단계).
         */
        virtual optional<uint32> findMeshLODIndex() const { return nullopt; }
        /** @brief 본 LOD 마스크 단계 수입니다(손 표 또는 메시 LOD 에서 지은 것 — `SkeletalMeshComponent::findBoneLODMask`). 메시 LOD n 은 마스크 단계 n 을 씁니다(마지막을 넘으면 마지막). */
        virtual uint32 getBoneLODMaskCount() const { return 0; }
        /** @brief 중요도 단계(`SignificanceComponent`)의 갱신 주기(프레임)입니다. 화면 크기가 고른 주기보다 길면 이 값을 씁니다. 씬에 그 컴포넌트가 있을 때 보이는 것에만 묻습니다. */
        virtual uint32 getSignificanceFramePeriod() const { return 1; }
        /** @brief 화면 밖에서도 그림자가 화면에 드리워질 수 있는 것(불투명 메시)이면 true 입니다. 그 유닛은 보이는 것으로 칩니다. */
        virtual bool isShadowCaster() const { return false; }
        /**
         * @brief 그려지지 않아도 본을 갱신하는 판정 유닛(히트박스 · 소켓 · 래그돌)이면 true 입니다. 판정은 호스트가 정하는 뷰(`LODView::_bHostDriven`)를 세지 않습니다.
         * @details 화면 밖에서도 프레임마다 포즈가 있어 그 뷰가 더 요구할 것이 없다. 세면 CCTV 가 그리는 프레임에만 주기가 달라져 포즈와 히트박스가 실제 시간을 따라 갈린다.
         */
        virtual bool shouldUpdateBonesWhenNotRendered() const { return false; }
        /** @brief 이번 프레임의 판정을 받습니다(워커). 제 상태에만 씁니다. */
        virtual void applyAnimationLOD( const AnimationLODState& state ) = 0;
    };
} // namespace sw
