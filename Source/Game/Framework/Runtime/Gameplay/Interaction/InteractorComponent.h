/**
 * @file InteractorComponent.h
 * @brief 상호작용하는 쪽(플레이어, AI)입니다. 대상 고르기(거리, 시야각, 시야), UI 안내 데이터, 입력 방식에 따른 진행, 강조 요청, 권한 훅을 처리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/DeferredStateRestore.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionSession.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief UI 가 그리는 안내 데이터 한 벌입니다. 문구 키, 입력 방식, 진행량, 단계가 들어 있습니다. */
    struct InteractionPrompt
    {
        hashed_string        _prompt{};
        GameObjectHandle     _target{};
        float32              _progress{ 0.0f };
        int32                _stepIndex{ 0 };
        int32                _stepCount{ 0 };
        InteractionInputMode _mode{ InteractionInputMode::Press };
        uint8                _bVisible{ SW_FALSE };      ///< 고른 대상이 있다
        uint8                _bInteracting{ SW_FALSE };  ///< 진행 중이다
        uint8                _bReactionOpen{ SW_FALSE }; ///< 반응 단계가 열렸다 — 지금 누른다(느낌표 · 입질 표시)
    };
} // namespace sw

namespace sw
{
    class InteractableComponent;

    /**
     * @class InteractorComponent
     * @brief 틱마다 씬의 `InteractableComponent` 중 쓸 수 있는 것(켜짐, 쿨다운, 태그 조건)을 후보로 모아 `InteractionView` 로 고르고, 입력(`setInput`)으로
     *        `InteractionSession` 을 진행합니다. 2D 는 `_space = Space2D` 와 `setFacing2D`(좌우 보기)를 쓰며 같은 코드가 동작합니다.
     * @details 입력은 같은 오브젝트의 폰 의도 버튼(`_interactButton`)이다 — 플레이어 · AI · 네트워크 · 재생이 같은 길로 누른다(이동 컴포넌트와 같다). 폰 없는 쪽은 게임이 `setInput` 으로 넣는다.
     *          눈의 위치는 소유자의 월드 위치에 `_eyeOffset` 을 더한 값이고, 시선은 3D 이면 소유자의 앞(+Z), 2D 이면 `_facing2D` 이다. 진행 중에는 대상을 바꾸지 않고, 대상이 쓸 수 없게
     *          되거나 거리의 1.25 배 밖으로 나가면 취소한다. 완료하면 틱 뒤에 대상의 `completeInteraction` 을 부른다. 대상 상태를 게임 스레드에서 바꾸기 위해서다.
     *          권한이 `Server` 인 상호작용은 권한 훅(`IInteractionAuthority`)이 등록되어 있으면 시작 전에 허락을 묻는다.
     *          단계에 페어드 애니메이션 세트가 있으면 단계가 시작될 때 틱 뒤에 하는 쪽과 대상의 애니메이터로 세션을 시작하고(`PairedAnimationSystem`), 거절되면 상호작용을
     *          취소한다. 상호작용을 취소하면 그 세션도 중단하고, 완료하면 세션은 자기 타임라인 끝까지 간다.
     */
    REFLECT( Category = "Interaction", DisplayName = "Interactor", Tooltip = "Picks the best interactable in reach and view, drives press / hold / mash input" )
    class SW_GAME_API InteractorComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( InteractorComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics;
        /** @brief `_keepDistanceScale` 의 기본값입니다. 하는 쪽 없이 코드로 들어간 숨는 자리(`HidingSpotComponent`)도 이 배율로 걸어 나감을 판정한다. */
        static constexpr float32 kDefaultKeepDistanceScale = 1.25f;

        InteractorComponent();
        ~InteractorComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 이번 프레임의 상호작용 버튼 상태입니다. 버튼 이름(`_interactButton`)이 비었을 때 틱 전에 게임 입력이 넣습니다. 새로 눌렀는지는 지난 값과 비교해서 정합니다. */
        void setInput( bool bHeld );
        /** @brief 2D 의 시선(좌우)입니다. */
        void setFacing2D( const float3& facing ) { _facing2D = facing; }
        /** @brief 공간을 바꿉니다. 플레이 중이면 공간 색인 층(`InteractableComponent::getSpatialLayer`)의 사용자도 옮깁니다(게임 스레드, 틱 밖). */
        void setSpace( InteractionSpace space );
        void setEyeOffset( const float3& eyeOffset ) { _eyeOffset = eyeOffset; }
        /** @brief 누를 의도 버튼 이름을 정합니다. 코드로 만든 오브젝트 · 테스트가 시작 전에 부릅니다. 씬에 놓은 것은 PROPERTY 가 채웁니다. */
        void setInteractButton( const hashed_string& button ) { _interactButton = button; }
        /** @brief 진행 중인 상호작용을 취소합니다. 맞았을 때나 컷신에서 씁니다. */
        void cancelInteraction();

        const InteractionPrompt& getPrompt() const { return _prompt; }
        GameObjectHandle         getFocus() const { return _focus; }
        float32                  getKeepDistanceScale() const { return _keepDistanceScale; }
        bool                     isInteracting() const { return _session.isActive(); }
        /** @brief 진행 중인 반응 단계가 지금 누를 때인지입니다(`InteractionSession::isReactionOpen`). */
        FUNCTION( Watch = "Interaction.ReactionOpen", Tooltip = "1 while the interactor's reaction step window is open" )
        bool                      isReactionOpen() const { return _session.isReactionOpen(); }
        const InteractionSession& getSession() const { return _session; }
        /** @brief 고른 대상 오브젝트의 이름입니다. 없으면 `none` 입니다. */
        FUNCTION( Watch = "Interaction.Focus", Tooltip = "Name of the object the interactor on target focuses, none without one" )
        string describeFocus() const;
        /** @brief 진행 중인 단계의 입력 방식 이름(`InteractionInputMode`)입니다. 진행 중이 아니면 `none` 입니다. */
        FUNCTION( Watch = "Interaction.StepMode", Tooltip = "Input mode of the interaction step the interactor on target is in, none when idle" )
        string describeStepMode() const;

        /**
         * @brief 상호작용 진행(`InteractionSession` · 몽타주 단계 · 누름 가장자리)과 이 하는 쪽이 연 페어드 애니메이션 세션의 진행을 씁니다(상태 코덱).
         * @details 대상은 `_focus`(상태 칸)라 복원이 안정 정체로 다시 잇고, 정의는 대상의 것을 id 로 대조해 쥔다. 페어드 세션은 세션 주인인 시스템의 길
         *          (`PairedAnimationSystem::collectRoleObjects` · `captureResumeBytes` · `resumeSession`)로 싣고 다시 세운다. `PairedAnimationComponent` 와 같은 길이다.
         *          읽기는 지금 쥔 페어드 세션을 종료 크로스페이드 없이 빼고 시작한다(게임 스레드, 틱 밖). 읽지 못하면 상호작용 없이 잇는다.
         */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 시작 전에 받은 상태는 대상 정의가 읽힌 뒤(`onBeginPlay`) 연다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 복원했으면 읽기 전에 들어온 누름을 비우고, 받은 페어드 진행으로 세션을 다시 세웁니다. */
        void onStateApplied( bool bRestored ) override;

    private:
        /** @brief 상태 바이트 본문입니다. 쓰기 · 읽기가 같은 차례를 쓴다. 읽을 때 진행은 @p inoutSession 에 받고, 정의는 `_focus` 의 대상에서 id 로 찾는다. */
        void serializeBody( StateIO& io, InteractionSession& inoutSession, vector<uint8>& inoutPairedBytes );
        /** @brief 받은 페어드 진행(`_pendingPairedBytes`)으로 세션을 다시 세웁니다. 참가자의 클립을 읽는 중이면 바이트를 둔 채 다음 틱 뒤에 다시 시도한다. */
        void resumePairedAnimation( GameObjectManager& manager );

        void makeView( InteractionView& outViewer ) const;
        void gatherCandidates( const GameObjectManager& manager, const GameObject& owner, const InteractionView& viewer );
        /** @brief 대상 하나가 쓸 수 있고 닿으면 후보 목록에 넣습니다. 목록을 도는 길과 격자 질의 길이 같은 판정을 쓰는 자리입니다. */
        void considerCandidate( const InteractableComponent& interactable, const GameObject& owner, const InteractionView& viewer );
        /** @brief 초점만 바꿉니다(자기 상태). 대상의 강조는 `syncHighlight` 가 틱 뒤에 맞춘다 — 남의 컴포넌트를 틱에서 쓰지 않는다. */
        void setFocus( GameObjectHandle focus, TComponentHandle<InteractableComponent> focusComponent );
        /** @brief 강조를 켠 대상(`_highlightComponent`)을 초점에 맞춥니다 — 옛 대상은 끄고 새 대상은 켠다(틱 밖 · 틱 뒤). */
        void syncHighlight( GameObjectManager& manager );
        /** @brief 진행 중인 상호작용을 이어 갑니다. 진행 중에는 대상을 바꾸지 않고, 대상을 쓸 수 없게 됐거나 멀어지면 취소합니다. */
        void updateActiveSession( const GameObjectManager& manager, const InteractionView& viewer, GameSeconds frameTime, bool bHeld, bool bPressed );
        /** @brief 가장 알맞은 후보로 초점을 옮기고, 눌렀으면 권한을 확인한 뒤 상호작용을 시작합니다. */
        void updateFocusAndBegin( const GameObjectManager& manager, GameObject& owner, const InteractionView& viewer, bool bPressed );
        /**
         * @brief 세션 이벤트마다 몽타주와 페어드 애니메이션을 처리합니다.
         * @details 몽타주는 단계가 시작될 때 튼다. 시작은 첫 단계이고, 마지막이 아닌 단계를 끝내면 다음 단계다. 취소하면 끊고 그 전 상태로 돌아간다.
         */
        void handleSessionEvents( TickContext& context, GameObject& owner );
        /** @brief 화면 안내(`_prompt`)를 초점과 진행 단계로 다시 채웁니다. 진행 중이 아니면 첫 단계의 안내를 보입니다. */
        void updatePrompt( const GameObjectManager& manager );
        /** @brief 완료된 상호작용을 틱 뒤에 대상의 `completeInteraction` 으로 넘깁니다. */
        void finishSession( TickContext& context, const GameObject& owner );
        /** @brief 단계의 페어드 애니메이션 세트를 틱 뒤(게임 스레드)에 시작하도록 미룹니다. */
        void deferPairedAnimationStart( TickContext& context, const InteractionStepDef& step );
        /**
         * @brief 하는 쪽(`interactorRole`)과 대상(`interactableRole`)의 애니메이터로 배치에 맞는 첫 세트를 시작합니다(게임 스레드, 틱 밖).
         * @details 애니메이터나 에셋이 없거나 시작이 거절되면 상호작용을 취소한다. 애니메이션 없이 진행하지 않는다.
         */
        void startPairedAnimation( GameObjectManager& manager, TComponentHandle<InteractableComponent> target, const InteractionStepDef& step );
        /** @brief 이 상호작용이 시작한 페어드 애니메이션이 있으면 틱 뒤에 중단합니다. */
        void deferPairedAnimationAbort( TickContext& context );

    private:
        PROPERTY( Category = "Interaction", DisplayName = "Space", Tooltip = "3D distance and view, or the 2D XY plane" )
        InteractionSpace _space{ InteractionSpace::Space3D };
        PROPERTY( Category = "Interaction", DisplayName = "Eye Offset", Tooltip = "Eye point above the owner origin", Units = m )
        float3 _eyeOffset{ 0.0f, 1.6f, 0.0f };
        PROPERTY( Category = "Interaction", DisplayName = "Facing 2D", Tooltip = "View direction in 2D (left or right)" )
        float3 _facing2D{ 1.0f, 0.0f, 0.0f };
        PROPERTY( Category = "Interaction", DisplayName = "Interact Button", Tooltip = "Intent button of this object's pawn that interacts (empty: the game feeds the input)" )
        hashed_string _interactButton{};
        PROPERTY( Category = "Interaction", DisplayName = "Line Of Sight", Tooltip = "Ask the physics world whether the target is visible" )
        uint8 _bUseLineOfSight : 1;
        PROPERTY( Category = "Interaction", DisplayName = "Keep Distance Scale", Tooltip = "A focused target stays focused until it is this many times its reach away (hysteresis)", Min = 1.0 )
        float32 _keepDistanceScale{ kDefaultKeepDistanceScale };
        PROPERTY( RuntimeState, HideInInspector )
        vector<GameObjectHandle> _listPairedRoleObject{}; ///< 쥔 페어드 세션의 역할(에셋 순서)마다 참가 오브젝트. 상태 코덱의 페어드 진행과 짝이다

        PROPERTY( Transient )
        InteractionSession _session;
        PROPERTY( Transient )
        optional<int32> _interactIndex; ///< 폰 스키마의 `_interactButton` 번호(시작할 때 한 번 찾는다)
        PROPERTY( Transient )
        hashed_string _resumeState; ///< 몽타주를 틀기 전 애니메이터 상태입니다. 취소하면 이 상태로 돌아갑니다(몽타주가 없었으면 비어 있다).
        PROPERTY( Transient )
        int32 _montageStep; ///< 이번 상호작용에서 몽타주를 튼 단계 번호입니다(상호작용이 아니면 -1).
        PROPERTY( Transient )
        uint32 _pairedSessionID; ///< 이 하는 쪽이 마지막으로 연 페어드 애니메이션 세션 id 입니다(없으면 0). 끝날 때까지 상태 코덱이 진행을 싣는다
        PROPERTY( Transient )
        InteractionPrompt _prompt;
        PROPERTY( Transient )
        vector<InteractionCandidate> _listCandidate;
        PROPERTY( Transient )
        vector<TComponentHandle<InteractableComponent>> _listCandidateComponent;
        PROPERTY( Transient )
        vector<InteractionSessionEvent> _listSessionEvent;
        PROPERTY( RuntimeState, HideInInspector )
        GameObjectHandle _focus{}; ///< 고른 대상(진행 중이면 상호작용 대상). 상태 칸이라 복원이 다시 잇고 `_focusComponent` 를 여기서 다시 찾는다
        PROPERTY( Transient )
        TComponentHandle<InteractableComponent> _focusComponent;
        PROPERTY( Transient )
        TComponentHandle<InteractableComponent> _highlightComponent; ///< 강조를 켜 둔 대상입니다(틱 뒤 `syncHighlight` 가 `_focusComponent` 로 맞춘다)
        PROPERTY( Transient )
        uint8 _bHeld;
        PROPERTY( Transient )
        uint8 _bWasHeld;
        PROPERTY( Transient )
        uint8 _bPressed;
        PROPERTY( Transient )
        uint8 _bPairedStartPending; ///< 페어드 애니메이션 시작을 틱 뒤로 미뤘다. 그 사이 취소되면 내려 시작하지 않는다
        PROPERTY( Transient )
        uint8 _bSpatialIndexUser; ///< 씬 공간 색인의 `_space` 층 사용자로 세어졌다(BeginPlay ~ EndPlay)
        PROPERTY( Transient )
        vector<Component*> _listGridTarget; ///< 공간 색인 질의 결과(틱마다 다시 채운다)
        PROPERTY( Transient )
        string _pairedAnimationPath; ///< 쥔 페어드 세션의 에셋 경로(고른 세트). 복원이 이 에셋으로 다시 세운다
        PROPERTY( CustomState )
        DeferredStateRestore _restore; ///< 시작 전에 받은 상태
        PROPERTY( Transient )
        vector<uint8> _pendingPairedBytes; ///< 참가자가 준비되기를 기다리는 페어드 진행
        PROPERTY( Transient )
        uint16 _pairedResumeFrames; ///< 페어드 진행을 다시 세우려고 기다린 틱 수. 상한을 넘으면 경고하고 버린다
        PROPERTY( Transient )
        uint8 _bPairedAbortOnCancel; ///< 쥔 페어드 세션이 진행 중인 상호작용의 것이다. 취소하면 중단하고, 완료한 뒤에는 자기 끝까지 간다
    };
} // namespace sw
