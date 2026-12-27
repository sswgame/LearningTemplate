/**
 * @file QuestLogComponent.h
 * @brief 플레이어 한 명의 퀘스트 일지(`QuestLog`)를 조종자 오브젝트에 두는 컴포넌트입니다. 언리얼 `APlayerState` 에 붙는 기능 컴포넌트 자리입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class QuestCatalog;
    class ReputationComponent;
    struct AbilityOwnerDiedEvent;
    struct GimmickCueEvent;
    struct InteractionCompletedEvent;

    /**
     * @class QuestLogComponent
     * @brief 플레이어 한 명의 퀘스트 일지입니다. 조종자 오브젝트에 다른 플레이어 상태 컴포넌트와 함께 둡니다.
     * @details - 열기: 퀘스트 카탈로그를 받아 연다(디렉터의 `startGame` — `PlayerComponentUtil::openOn`). 카탈로그는 소유하지 않고 참조만 한다. 카탈로그 없이 여는 판(허브)은 빈 카탈로그를 쓰므로 퀘스트를 시작하지 못한다.
     *          - 찾기 · 세이브: `PlayerComponentUtil` · `DeferredStateRestore`. 정의한 .cpp 가 `StatefulComponentAutoRegister` 로 모든 게임의 스냅샷에 올린다.
     *          - 자동 세기: "game" 채널의 쓰러짐(`AbilityOwnerDiedEvent`)과 상호작용 완료(`InteractionCompletedEvent`)를 구독해, 이 일지 주인이 조종하는 폰이 한 것만
     *            `QuestTrackedObjectiveType` 종류로 `notifyTag( "Defeat", <쓰러진 대상의 태그> )` · `notify( "Interact", <상호작용 이름> )` · `notify( "Cue", <연출 신호 이름> )`(`GimmickCueEvent` — 자기 폰이 트리거에 들어가 부른 것) 로 센다(Lyra 처럼 대상은 게임플레이 태그로 맞춘다). 게임 고유의 일(보스 종 ·
     *            지역 클리어)은 디렉터가 직접 `notify` 한다.
     */
    REFLECT( Category = "Framework", DisplayName = "Quest Log", Tooltip = "One player's quest log, on the controller object (or the director object in a scene without a controller)" )
    class SW_GAME_API QuestLogComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( QuestLogComponent );

        /** @brief 월드 상태(플래그, `PrePhysics`) 뒤에 돌아 실패 동작의 문맥을 읽습니다(`ReputationComponent` 와 같은 까닭). */
        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics;

        /** @brief 일지를 코덱 상태 바이트로만 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit QuestLogComponent( GameObject& owner );
        ~QuestLogComponent() override;

        /**
         * @brief 일지를 엽니다. 첫 호출만 카탈로그를 쓰고, 들고 있던 복원 바이트가 있으면 그것으로 복원합니다(카탈로그에 없는 퀘스트는 버린다 — 그래서 열고 나서 읽는다).
         * @return 새 판, 복원, 이미 열림 중 하나입니다.
         */
        [[nodiscard]] GameStateInitResult initialize( const QuestCatalog& catalog );

        /** @brief 열린 일지 @p leader 와 같은 카탈로그의 빈 일지를 엽니다(협동 파티 자리의 새 일지). @p leader 가 열려 있어야 합니다. 함께 하는 퀘스트는 `CoopGroupComponent` 가 받게 한다. */
        [[nodiscard]] GameStateInitResult initializeLike( const QuestLogComponent& leader ) { return initialize( leader.requireQuestLog().getCatalog() ); }

        /** @brief 퀘스트 @p questID 의 상태 이름(`QuestStatus`)입니다. 열리기 전이면 빈 글입니다. 플레이어가 둘이면 `Quest.Status` 는 이 기계의 일지만 읽으므로 오브젝트를 고르는 이 값을 쓴다. */
        FUNCTION( Watch = "QuestLog.Status", Tooltip = "Status of the quest (key) in the quest log on target" )
        string describeStatus( const hashed_string& questID ) const;

        /** @brief `_bOpenAtBeginPlay` 면 카탈로그 없이 엽니다. */
        void onBeginPlay() override;
        /** @brief 열렸으면 시간 제한 · 재도전 대기를 세고(제한을 넘긴 실패는 틱 뒤), 다시 읽힌 카탈로그가 있으면 틱 뒤에 다시 묶습니다. */
        void onTick( TickContext& context ) override;

        /** @brief 일지를 씁니다. 열리기 전이면 들고 있던 바이트를 그대로 씁니다. 읽기가 거절되면 읽기 전으로 되돌린다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        SW_DECLARE_STATE_IO_OR_REVERT();
        /** @brief 열리기 전에 받은 상태는 `_restore` 가 들고 있다가 열 때 적용합니다(`ComponentStateCodec` 계약). */
        SW_DEFERRED_STATE_RESTORE( _restore );

        bool isOpen() const { return _restore.isOpen(); }
        bool isFreshGame() const { return _restore.isFreshGame(); }
        /** @brief 열린 일지입니다. 열리기 전에는 계약 위반으로 멈춥니다(`isOpen` 으로 먼저 거른다). */
        QuestLog& requireQuestLog()
        {
            if ( _questLog.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_questLog;
        }
        const QuestLog& requireQuestLog() const
        {
            if ( _questLog.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_questLog;
        }

        /** @brief 보상 · 실패 동작이 쓸 세계(씬의 플래그, @p pReputation)를 @p log 에 잇습니다. 컴포넌트 밖에서 일지를 든 키트도 이것으로 잇는다. */
        static void bindActionContext( QuestLog& log, const GameObjectManager* pManager, ReputationComponent* pReputation );

        /** @brief 쓰러짐을 받습니다. 이 일지 주인이 조종하는 폰이 마지막으로 친 것이면 쓰러진 대상의 태그마다 `Defeat` 를 셉니다. */
        void handleOwnerDied( const AbilityOwnerDiedEvent& event );
        /** @brief 상호작용 완료를 받습니다. 이 일지 주인이 조종하는 폰이 한 것이면 상호작용 이름으로 `Interact` 를 셉니다. */
        void handleInteractionCompleted( const InteractionCompletedEvent& event );
        /** @brief 연출 신호를 받습니다. 이 일지 주인이 조종하는 폰이 부른 것(`GimmickCueEvent::_target`)이면 신호 이름으로 `Cue` 를 셉니다. */
        void handleCue( const GimmickCueEvent& event );

    protected:
        /** @brief 씬의 컴포넌트 레지스트리에 오르고 "game" 채널의 쓰러짐 · 상호작용 완료 · 연출 신호를 구독합니다(버스가 없는 프로세스는 구독하지 않는다). */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 구독을 풀고 레지스트리에서 내립니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 일지를 지금 판의 카탈로그에 다시 묶습니다. */
        void relinkCatalog();
        /** @brief 열린 카탈로그(없이 열었으면 빈 카탈로그)로 새 일지를 만듭니다. 상태를 읽을 때 쓴다. */
        [[nodiscard]] optional<QuestLog> makeQuestLog() const;
        /** @brief @p pawn 가 이 일지 주인(조종자 오브젝트)이 조종하는 폰이거나, 협동 파티가 진행을 나누는 다른 자리의 폰이면 true 입니다(`CoopGroupComponent::isSharedCredit`). */
        bool isOwnedPawn( GameObjectHandle pawn ) const;

    private:
        SharedAssetBinding<QuestCatalog> _catalog; ///< 연 카탈로그와 일지가 가리키는 판. 카탈로그 없이 열었으면 비었다
        PROPERTY( CustomState )
        optional<QuestLog> _questLog; ///< 열린 뒤에만 있다(`initialize` · `onBeginPlay`). 상태는 `serializeState` 가 `DeferredStateRestore::serializeSlot` 으로 싣는다
        PROPERTY( CustomState )
        DeferredStateRestore _restore;
        Subscription         _ownerDiedSubscription;            ///< "game" 채널 쓰러짐 구독(`onRegister` 가 걸고 `onUnregister` 가 푼다)
        Subscription         _interactionCompletedSubscription; ///< "game" 채널 상호작용 완료 구독
        Subscription         _cueSubscription;                  ///< "game" 채널 연출 신호 구독
        PROPERTY( Tooltip = "Open without a quest catalog at begin play - only for scenes without a kit director (the hub); a director opens it with its own catalog" )
        uint8                  _bOpenAtBeginPlay : 1;
        [[maybe_unused]] uint8 _reserved         : 7;
    };
} // namespace sw
