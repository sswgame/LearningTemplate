/**
 * @file AnimationPhaseTask.h
 * @brief 유닛(`SkeletalMeshComponent`)의 평가 단계와, 컴포넌트가 단계에 끼우는 작업(함수 표 · 등록된 작업 · 컴포넌트가 쥐는 연결)입니다.
 * @details 작업을 거는 컴포넌트는 이 헤더만 봅니다. 단계를 돌리는 쪽은 `AnimationSubsystem` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimationDebugState;
    struct AnimationSharedPoseRequest;

    class AnimationClip;
    class AnimationPlayer;
    class SkeletalMeshComponent;

    /**
     * @enum AnimationPhase
     * @brief 한 프레임의 단계입니다. 시간 단계는 모든 유닛을 순서 없이 병렬로 돌리고(자기 유닛만 읽는다), 나머지 넷(포즈 단계)은 의존으로 이어진 유닛 묶음(성분)마다 한 번에 돕니다 —
     *        묶음 안은 위 유닛이 네 단계를 모두 마친 뒤 아래 유닛이 시작합니다(`AnimationSubsystem::DependencyEdge`). 단계 사이에 모든 유닛을 기다리는 장벽은 시간 단계 뒤와 포즈 단계 뒤, 둘뿐입니다.
     */
    ENUM()
    enum class AnimationPhase : uint8
    {
        Time = 0,      ///< 시간, 상태 기계, 알림, 루트 모션, 커브를 처리한다. 포즈는 만들지 않으며, LOD 로 건너뛴 유닛도 처리한다
        BasePose,      ///< 기본 포즈 단계다. 클립 샘플, 블렌드, 레이어, 리더 포즈 따르기를 처리하고, 끝나면 모델 공간을 구한다
        Attachment,    ///< 부착 단계다. 소켓을 붙이며, 위 유닛의 본을 읽는다
        PostProcess,   ///< 후처리 단계다. IK, 제약, 스프링 본(PoseModifierComponent)을 처리하고, 끝나면 모델 공간을 다시 구한다
        Interpolation, ///< LOD 로 평가를 건너뛴 프레임의 모델 공간을 두 평가 사이에서 섞는다
        Count,
    };

    /**
     * @struct AnimationFrameContext
     * @brief 단계 하나에 넘기는 프레임 값입니다.
     */
    struct AnimationFrameContext
    {
        uint64  _frameIndex{ 0 };
        float32 _deltaSeconds{ 0.0f };
        uint8   _bPoseNeeded{ SW_TRUE }; ///< 이번 프레임에 포즈를 만드는지 나타낸다. LOD 나 화면 밖이면 거짓이고, 시간만 흐른다
        /**
         * @brief 이번 프레임에 이 유닛의 포즈가 화면에 보이는지 나타낸다(뷰 안이거나 화면 밖에서도 움직이게 했다).
         * @details 포즈를 건너뛴 프레임(`_bPoseNeeded` 거짓)이라도 참이면 화면에는 지난 포즈(또는 그 보간)가 그대로 보인다. 거짓이면 아무도 보지 않았으므로
         *          지난 포즈는 다음 전이의 출발점이 될 수 없다(`SkeletalAnimatorComponent` 의 inertialization · 이어 섞기).
         */
        uint8 _bOnScreen{ SW_TRUE };
    };

    /**
     * @enum AnimationPoseAccess
     * @brief 단계 작업이 유닛 포즈에 하는 일입니다. 군중 공유가 "포즈를 만드는 작업이 하나뿐인가" 를 이 값으로 셉니다(`SkeletalMeshComponent::describeSharedPose`).
     */
    ENUM()
    enum class AnimationPoseAccess : uint8
    {
        Writes = 0, ///< 포즈 · 모프 가중치 · 본 회전을 쓴다(애니메이터, IK, 래그돌, 리타깃). 둘 이상이면 유닛마다 포즈가 달라 나눌 수 없다
        ReadsOnly,  ///< 포즈를 읽기만 한다(소켓 부착 · 외형 부품 위치). 묶음을 나눌 때는 묶음의 포즈를 읽는다
    };

    /** @brief 멤버 포인터 형식에서 그 클래스와 멤버 형식을 꺼냅니다(`AnimationPhaseTaskTable`). 멤버 포인터가 아니면 정의가 없어 컴파일이 멈춘다. */
    template <typename TMethod>
    struct AnimationPhaseMethodClass;

    template <typename TClass, typename TMember>
    struct AnimationPhaseMethodClass<TMember TClass::*>
    {
        using Type   = TClass;
        using Member = TMember;
    };

    /**
     * @struct AnimationPhaseSlot
     * @brief 단계 작업 표의 칸 하나입니다. 주인 형식을 지운 함수 포인터이며, 비면 부르지 않고 기본값(false · nullptr)을 돌려줍니다.
     * @details 멤버 포인터가 템플릿 인자라 칸마다 그 메서드를 직접 부르는 함수 하나가 생긴다. 서명이 틀리면 컴파일이 멈춘다. 부르는 비용은 가상 호출과 같은 간접 호출 하나다.
     * @tparam TOwner 주인 포인터의 형식입니다(`void`, 주인을 읽기만 하는 훅은 `const void`).
     */
    template <typename TOwner, typename TResult, typename... TArgs>
    struct AnimationPhaseSlot
    {
        using Function = TResult ( * )( TOwner* pOwner, TArgs... args );

        Function _pFunction{ nullptr };

        constexpr bool isBound() const { return _pFunction != nullptr; }
        /** @brief @p TMethod 를 이 칸에 잇습니다. */
        template <auto TMethod>
        constexpr void bind()
        {
            _pFunction = &invoke<TMethod>;
        }
        TResult call( TOwner* pOwner, TArgs... args ) const
        {
            if ( _pFunction == nullptr )
                return TResult();
            return _pFunction( pOwner, std::forward<TArgs>( args )... );
        }

    private:
        template <auto TMethod>
        static TResult invoke( TOwner* pOwner, TArgs... args )
        {
            using TClass  = typename AnimationPhaseMethodClass<decltype( TMethod )>::Type;
            using TTarget = std::conditional_t<std::is_const_v<TOwner>, const TClass, TClass>;
            return ( static_cast<TTarget*>( pOwner )->*TMethod )( std::forward<TArgs>( args )... );
        }
    };

    /**
     * @class AnimationPhaseTaskTable
     * @brief 유닛 하나의 단계에 끼어드는 작업(애니메이터, PoseModifier, 소켓 부착)의 함수 표입니다. 작업 형식마다 `static constexpr` 표 한 벌을 두고, 주인 객체와 함께
     *        유닛에 등록합니다(`SkeletalMeshComponent::registerAnimationPhaseTask( 표, 주인 )`).
     * @details 짓기는 `make<&T::isAnimationActive, &T::getPoseAccess, &T::runAnimationPhase>()`(단계에서 할 일이 없으면 `makeWithoutPhases<&T::isAnimationActive>()`)에
     *          고를 수 있는 훅을 `with<&AnimationPhaseTaskTable::_prepare, &T::…>()` 로 잇는다. 훅을 하나 더할 때는 칸 한 줄만 더한다. 표는 그 메서드에 닿는
     *          자리(주인의 멤버 함수 안)에서 지어 private 훅도 쓸 수 있다. 리플렉션 컴포넌트는 기반 클래스가 하나라, 가상 인터페이스로는 컴포넌트마다 그것을 구현하는 작은 객체를
     *          따로 들어야 했다. 언리얼 `FTickFunction` · 유니티 PlayerLoop 의 단계 등록 자리이고, 물리 고정 스텝 `registerFixedStep<&T::메서드>` 와 같은 모양이다.
     *          단계 함수는 워커에서 불린다. 자기 유닛과, 의존으로 선언한 위 유닛만 읽는다. 시간 단계에서는 위 유닛조차 읽지 않는다(시간 단계는 유닛 사이 순서가 없다).
     *          위 유닛은 포즈 단계에서 이미 모든 단계를 마친 뒤라 최종 포즈(부착 · 후처리까지 적용된 로컬 포즈와 모델 공간)를 읽는다. 선언하지 않은 다른 유닛은 포즈 단계 어느 때에도
     *          읽지 않는다(그 유닛이 어느 단계에 있는지 정해져 있지 않다. 단계 사이에 모든 유닛을 기다리는 장벽이 없다). 게임 스레드에서 해야 하는 일(트랜스폼 쓰기)은
     *          마무리 훅(`_finish`)에 둔다(모든 단계가 끝난 뒤 게임 스레드에서 차례로 불린다). 마무리가 유닛마다 결과를 복사한다면 그 복사는 `_capture` 로 워커에 둔다.
     */
    class AnimationPhaseTaskTable
    {
    public:
        using DescribeSharedPoseSlot = AnimationPhaseSlot<const void, bool, AnimationSharedPoseRequest&>;
        using FindSharedPoseClipSlot = AnimationPhaseSlot<const void, shared_ptr<const AnimationClip>, const AnimationClip*>;

        /** @brief 이번 프레임에 할 일이 있으면 true 입니다(필수). 모든 작업이 거짓이고 포즈가 깨끗한 유닛은 쉬며 비용이 없습니다. */
        AnimationPhaseSlot<const void, bool> _isActive{};
        /**
         * @brief 이 작업이 이번 프레임에 포즈를 쓰는지 읽기만 하는지 반환합니다(필수). 기본값을 두면 새 읽기 작업이 군중 공유를 조용히 막거나 새 쓰기 작업이 묶음 포즈를 덮어쓴다.
         * @details 군중 공유는 프레임마다 이 값을 다시 읽는다. 어떤 때만 쓰는 작업(래그돌: 평소에는 히트박스가 포즈를 읽기만 한다)은 쓰지 않는 동안 `ReadsOnly` 를 돌려줘야 한다.
         *          늘 `Writes` 로 두면 그 작업이 붙은 유닛은 쓰지도 않는 포즈 때문에 영영 묶음을 나누지 못한다(사격장 스켈레톤이 래그돌을 받고 군중 공유가 0 이 된 일).
         */
        AnimationPhaseSlot<const void, AnimationPoseAccess> _poseAccess{};
        /** @brief 단계 하나를 처리합니다(워커). 비면 유닛이 이 작업을 단계마다 건너뜁니다(`makeWithoutPhases`). */
        AnimationPhaseSlot<void, void, AnimationPhase, SkeletalMeshComponent&, const AnimationFrameContext&> _runPhase{};
        /**
         * @brief 이 작업이 쓰는 에셋(클립)이 다 읽혔는지 묻습니다(게임 스레드, 유닛이 나타나기를 미루는 동안 씬 프레임마다). 칸이 비면 늘 준비됨입니다.
         * @details 다 읽혔으면 그 자리에서 마무리해도 된다(애니메이터가 그래프를 짓고 미뤄 둔 재생을 한다). 유닛은 모든 작업이 준비될 때까지 그리지 않는다
         *          (`SkeletalMeshComponent::pollReadyToAppear`, 캐릭터는 애니메이션이 준비된 뒤 나타난다).
         */
        AnimationPhaseSlot<void, bool> _assetsReady{};
        /**
         * @brief 단계들 앞의 게임 스레드 준비 작업입니다(일하는 유닛만, LOD 로 포즈를 건너뛰는 프레임도 부릅니다).
         *        다른 오브젝트의 월드 변환이나 물리 질의처럼 워커에서 읽을 수 없는 것을 여기서 스냅샷으로 저장해 둡니다.
         */
        AnimationPhaseSlot<void, void, SkeletalMeshComponent&, const AnimationFrameContext&> _prepare{};
        /**
         * @brief 이번 프레임에 준비 훅(`_prepare`)이 할 일이 있는지 묻습니다(프레임을 시작하는 워커에서 — 주인 상태만 읽는다). 칸이 비면 늘 있음입니다.
         * @details 준비는 게임 스레드 직렬이다. 드물게만 할 일이 있는 준비(애니메이터의 클립 다시 읽기)는 이 칸으로 유닛 수만큼의 순회에서 빠진다.
         */
        AnimationPhaseSlot<const void, bool> _prepareNeeded{};
        /** @brief 동기 그룹에 속하면 그룹 이름과 가중치를 채우고 맞출 플레이어를 반환합니다. 아니면 nullptr 입니다(게임 스레드 · 성분 작업의 워커가 자기 유닛에 부른다). */
        AnimationPhaseSlot<void, AnimationPlayer*, hashed_string&, float32&> _syncPlayer{};
        /** @brief 모든 단계 뒤 게임 스레드에서 불립니다(루트 모션 적용 등). */
        AnimationPhaseSlot<void, void, SkeletalMeshComponent&> _finish{};
        /**
         * @brief 이번 프레임에 마무리 훅(`_finish`)이 할 일이 있는지 묻습니다(그 유닛의 캡처 뒤 워커에서). 칸이 비면 늘 있음입니다.
         * @details 마무리는 게임 스레드 직렬이라 일하는 유닛 수만큼의 순회가 꼬리가 된다. 마무리 훅이 없거나 모두 없음이라 답한 유닛은 그 순회가 건드리지 않는다
         *          (워커가 유닛 칸에 적어 둔 답만 본다). 주인 상태만 읽는다. 답한 뒤 같은 프레임의 다른 유닛 마무리가 이 주인의 조건을 바꿔도 그 프레임의 마무리는 불리지 않는다.
         */
        AnimationPhaseSlot<const void, bool, const SkeletalMeshComponent&> _finishNeeded{};
        /**
         * @brief 그 유닛의 네 포즈 단계가 끝난 직후 워커에서 불립니다. 마무리가 읽을 결과를 주인의 버퍼에 떠 두는 자리이며 주인 상태만 씁니다.
         * @details 마무리는 직렬이라 유닛 수만큼의 복사가 게임 스레드 꼬리가 된다. 마무리는 캡처 없이 불려도(평가 밖) 동작해야 한다.
         */
        AnimationPhaseSlot<void, void, const SkeletalMeshComponent&> _capture{};
        /**
         * @brief 이번 프레임 포즈를 군중 묶음과 나눌 수 있으면 요청을 채우고 true 를 반환합니다(시간 단계 뒤, 유닛끼리 워커에서 — 자기 유닛만 읽는다). `withSharedPose` 로만 잇습니다.
         * @details 나눌 수 있는 경우는 반복 클립 하나를 블렌드나 레이어, 시퀀서 덮어쓰기 없이 재생 중일 때다. 칸이 비면 나눌 수 없음이다(IK 같은 후처리 작업은 유닛마다 다르다).
         *          유닛은 포즈를 쓰는 작업(`AnimationPoseAccess::Writes`)이 하나뿐일 때 그 작업에만 묻는다. 읽기 작업에는 묻지 않는다.
         */
        DescribeSharedPoseSlot _describeSharedPose{};
        /** @brief 요청한 클립의 소유권입니다(묶음이 보관하게. `_describeSharedPose` 를 부른 워커가 이어서 부른다). 모르는 클립이면 nullptr 입니다. `withSharedPose` 로만 잇습니다. */
        FindSharedPoseClipSlot _findSharedPoseClip{};
        /** @brief 유닛이 사라지거나 작업이 해제됐을 때 부릅니다. 보관하던 유닛 포인터를 놓습니다. */
        AnimationPhaseSlot<void, void, SkeletalMeshComponent&> _meshDetached{};
        /** @brief 진단 상태(그래프 상태, 층별 클립 · 가중치 · 섞임, 알림, 커브, 루트 모션)를 채웁니다. 되감기 기록기 · 패널 · 디버그 HUD 가 읽습니다(게임 스레드, 평가 뒤). */
        AnimationPhaseSlot<const void, void, AnimationDebugState&> _debugState{};

        /**
         * @brief 단계에서 할 일이 없는 작업(마무리 · 캡처만 하는 작업)의 표입니다. 접근은 `ReadsOnly` 이고 유닛이 단계마다 건너뜁니다.
         * @details 빈 단계 함수를 두면 개발 빌드의 읽기 전용 검사가 단계마다 포즈를 두 번 해시한다.
         */
        template <auto TIsActive>
        static constexpr AnimationPhaseTaskTable makeWithoutPhases()
        {
            AnimationPhaseTaskTable table{};
            table._isActive.bind<TIsActive>();
            table._poseAccess._pFunction = []( const void* ) -> AnimationPoseAccess
            { return AnimationPoseAccess::ReadsOnly; };
            return table;
        }
        /** @brief 필수 칸 셋으로 표를 짓습니다. 고를 수 있는 훅은 `with` 로 잇습니다. */
        template <auto TIsActive, auto TPoseAccess, auto TRunPhase>
        static constexpr AnimationPhaseTaskTable make()
        {
            using TClass = typename AnimationPhaseMethodClass<decltype( TIsActive )>::Type;
            static_assert( std::is_same_v<TClass, typename AnimationPhaseMethodClass<decltype( TPoseAccess )>::Type> &&
                               std::is_same_v<TClass, typename AnimationPhaseMethodClass<decltype( TRunPhase )>::Type>,
                           "an animation phase task table belongs to one owner type" );
            AnimationPhaseTaskTable table{};
            table._isActive.bind<TIsActive>();
            table._poseAccess.bind<TPoseAccess>();
            table._runPhase.bind<TRunPhase>();
            return table;
        }
        /** @brief 칸 @p TSlot(`&AnimationPhaseTaskTable::_prepare` 등)에 주인의 메서드 @p TMethod 를 이은 표를 돌려줍니다. */
        template <auto TSlot, auto TMethod>
        constexpr AnimationPhaseTaskTable with() const
        {
            using TSlotType = typename AnimationPhaseMethodClass<decltype( TSlot )>::Member;
            static_assert( std::is_same_v<TSlotType, DescribeSharedPoseSlot> == false && std::is_same_v<TSlotType, FindSharedPoseClipSlot> == false,
                           "the two shared pose hooks are bound together with withSharedPose" );
            AnimationPhaseTaskTable table = *this;
            ( table.*TSlot ).template bind<TMethod>();
            return table;
        }
        /** @brief 군중 공유의 두 훅을 함께 잇습니다. 하나만 있으면 묶음이 클립을 쥘 수 없다. */
        template <auto TDescribe, auto TFindClip>
        constexpr AnimationPhaseTaskTable withSharedPose() const
        {
            AnimationPhaseTaskTable table = *this;
            table._describeSharedPose.bind<TDescribe>();
            table._findSharedPoseClip.bind<TFindClip>();
            return table;
        }
    };

    /**
     * @class AnimationPhaseTask
     * @brief 유닛에 등록된 단계 작업 하나입니다(주인 객체 + 그 형식의 표 + 등록 번호). 유닛(`SkeletalMeshComponent`)이 등록 순서로 들고, 단계마다 표의 칸을 부릅니다.
     * @details 칸은 `call<&AnimationPhaseTaskTable::_prepare>( … )` 로 부른다. 비운 칸은 기본값(할 일 없음 · 나눌 수 없음)으로 답하고, 빈 칸의 뜻이 그와 다른 훅만 이름 있는 함수를 둔다.
     *          주인 하나가 표 여럿을 올릴 수 있다(외형: 소켓 · 체형 비율).
     */
    class AnimationPhaseTask
    {
    public:
        AnimationPhaseTask( const AnimationPhaseTaskTable& table, void* pOwner, uint64 registrationID )
            : _pTable{ &table }
            , _pOwner{ pOwner }
            , _registrationID{ registrationID }
        {
        }

        /** @brief 표의 칸 @p TSlot 이 이어져 있으면 true 입니다. */
        template <auto TSlot>
        bool isBound() const
        {
            return ( _pTable->*TSlot ).isBound();
        }
        /** @brief 표의 칸 @p TSlot 을 주인에 부릅니다. 비운 칸은 아무것도 하지 않고 기본값을 돌려줍니다. */
        template <auto TSlot, typename... TArgs>
        decltype( auto ) call( TArgs&&... args ) const
        {
            return ( _pTable->*TSlot ).call( _pOwner, std::forward<TArgs>( args )... );
        }
        /** @brief 이 작업이 쓰는 에셋이 다 읽혔으면 true 입니다. 칸이 비면 기다릴 에셋이 없으므로 true 입니다. */
        bool pollAnimationAssetsReady() const { return _pTable->_assetsReady.isBound() == false || _pTable->_assetsReady.call( _pOwner ); }
        /** @brief 동기 그룹에 맞출 플레이어입니다. 훅이 없거나 플레이어가 없거나 그룹 이름이 비면 nullptr 입니다. */
        AnimationPlayer* findSyncPlayer( hashed_string& outGroupName, float32& outWeight ) const
        {
            AnimationPlayer* pPlayer = _pTable->_syncPlayer.call( _pOwner, outGroupName, outWeight );
            return outGroupName.empty() ? nullptr : pPlayer;
        }
        /** @brief 준비 훅이 있고 이번 프레임에 할 일이 있으면 true 입니다. 묻는 칸(`_prepareNeeded`)이 비면 준비 훅이 있는 한 늘 true 입니다. */
        bool isPrepareNeeded() const
        {
            if ( _pTable->_prepare.isBound() == false )
                return false;
            return _pTable->_prepareNeeded.isBound() == false || _pTable->_prepareNeeded.call( _pOwner );
        }
        /** @brief 마무리 훅이 있고 이번 프레임에 할 일이 있으면 true 입니다. 묻는 칸(`_finishNeeded`)이 비면 마무리 훅이 있는 한 늘 true 입니다. */
        bool isFinishNeeded( const SkeletalMeshComponent& skeletalMesh ) const
        {
            if ( _pTable->_finish.isBound() == false )
                return false;
            return _pTable->_finishNeeded.isBound() == false || _pTable->_finishNeeded.call( _pOwner, skeletalMesh );
        }
        /** @brief 등록 번호입니다(구독이 이 번호로 작업을 뺀다). */
        uint64 getRegistrationID() const { return _registrationID; }

    private:
        const AnimationPhaseTaskTable* _pTable;
        void*                          _pOwner;
        uint64                         _registrationID;
    };

    /**
     * @class AnimationPhaseTaskLink
     * @brief 컴포넌트가 같은 오브젝트의 유닛(`SkeletalMeshComponent`)에 건 단계 작업 하나입니다. 애니메이터 · 표정 · 리타깃 · 걸음 워핑 · 포즈 수정자 · 래그돌이 같은 모양으로 쥔다.
     * @details 유닛이 먼저 사라지면 유닛이 표의 해제 훅을 부르고, 주인은 그 훅에서 `onMeshDetached` 로 넘긴다(표의 훅은 주인의 멤버 함수라야 한다).
     *          주인의 소멸자 · `onEndPlay` 는 `unlink` 를 직접 부른다. 다른 멤버가 죽기 전에 유닛에서 빠지게 하려는 것이다.
     *          유닛 헤더를 끌어오지 않으려고 `link` 의 유닛 형식을 템플릿 인자로 둔다. 부르는 `.cpp` 가 유닛 헤더를 본다.
     */
    class AnimationPhaseTaskLink
    {
    public:
        /** @brief @p pSkeletalMesh 에 @p owner 의 표 @p table 을 겁니다. 같은 유닛이면 아무것도 하지 않고 false, 바꿨으면(nullptr 로 바꾼 것 포함) 앞 등록을 놓고 true 입니다. */
        template <typename TOwner, typename TSkeletalMesh>
        bool link( TSkeletalMesh* pSkeletalMesh, const AnimationPhaseTaskTable& table, TOwner& owner )
        {
            static_assert( std::is_same_v<TSkeletalMesh, SkeletalMeshComponent>, "a phase task links to a SkeletalMeshComponent" );
            if ( pSkeletalMesh == _pSkeletalMesh )
                return false;
            unlink();
            _pSkeletalMesh = pSkeletalMesh;
            if ( pSkeletalMesh != nullptr )
                _registration = pSkeletalMesh->registerAnimationPhaseTask( table, owner );
            return true;
        }
        /** @brief 유닛에서 빠집니다. 유닛이 이미 사라졌으면 구독은 무효라 놓아도 아무것도 하지 않는다. */
        void unlink()
        {
            _registration.reset();
            _pSkeletalMesh = nullptr;
        }
        /** @brief 표의 해제 훅이 넘긴 유닛이 건 유닛이면 포인터를 놓습니다. */
        void onMeshDetached( const SkeletalMeshComponent& skeletalMesh )
        {
            if ( _pSkeletalMesh == &skeletalMesh )
                _pSkeletalMesh = nullptr;
        }
        /** @brief 건 유닛입니다. 걸지 않았거나 유닛이 사라졌으면 nullptr 입니다. */
        SkeletalMeshComponent* findSkeletalMesh() const { return _pSkeletalMesh; }

    private:
        SkeletalMeshComponent* _pSkeletalMesh{ nullptr };
        Subscription           _registration{};
    };
} // namespace sw
