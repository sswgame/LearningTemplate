#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionRegistry.h"
#include "Engine/Gameplay/Behavior/Interface/IGameplayContextSource.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Law/IWantedLevelSource.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <limits>

namespace sw
{
    /** @brief `reputation.add` 의 칸입니다(`reputation.add(sprout, -5)`). */
    REFLECT()
    struct ReputationAddActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Faction or NPC id" )
        CatalogKey<FactionDef> _faction{};
        PROPERTY( Required, Tooltip = "Amount to add; negative lowers" )
        int32 _amount{ 0 };
    };

    /** @brief `reputation.act` 의 칸입니다(`reputation.act(npc.elder, talk)`). */
    REFLECT()
    struct ReputationActActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Faction or NPC id" )
        CatalogKey<FactionDef> _faction{};
        PROPERTY( Required, Tooltip = "Activity of that faction in the friendship data" )
        hashed_string _activity{};
    };

    /** @brief `questActive(quest)` · `questActive(quest, step)` 의 칸입니다. */
    REFLECT()
    struct QuestActiveConditionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Quest id" )
        hashed_string _quest{};
        PROPERTY( Tooltip = "Stage id the quest must be in; empty means any stage" )
        hashed_string _step{};
    };

    /** @brief `hasItem(item)` · `hasItem(item, count)` 의 칸입니다. */
    REFLECT()
    struct HasItemConditionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Item id" )
        hashed_string _item{};
        PROPERTY( Min = 1, Tooltip = "Count the bag must hold at least" )
        int32 _count{ 1 };
    };

    namespace
    {
        /** @brief 조건 `questDone` · `questActive` 가 읽는 그 플레이어의 일지입니다. */
        struct PlayerQuestContextKey
        {
            using Type                      = const QuestLog;
            static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "PQST" );
        };

        /** @brief 조건 `money` 가 읽는 그 플레이어의 지갑입니다. */
        struct WalletContextKey
        {
            using Type                      = const WalletComponent;
            static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "WLLT" );
        };

        struct PlayerConditionsInternal
        {
            static constexpr int32   kNoTier  = -1;                                        ///< 평판이나 단계가 없을 때의 단계 번호
            static constexpr float64 kUnknown = std::numeric_limits<float64>::quiet_NaN(); ///< 읽을 것이 없을 때의 값. 어느 비교도 거짓이라 `money < 10` · `wanted == 0` 이 참이 되지 않는다

            static float64 readReputation( const GameplayContext& context, const ConditionNameParams& args )
            {
                const ReputationState* pReputation = context.find<ReputationContextKey>();
                return pReputation != nullptr ? static_cast<float64>( pReputation->getValue( args._name ) ) : 0.0;
            }

            /** @brief 단계 번호(0 이 가장 낮다)입니다. 평판이나 단계가 없으면 -1 이라 `>= 0` 도 거짓입니다. */
            static float64 readReputationTier( const GameplayContext& context, const ConditionNameParams& args )
            {
                const ReputationState* pReputation = context.find<ReputationContextKey>();
                if ( pReputation == nullptr )
                    return static_cast<float64>( kNoTier );
                return static_cast<float64>( pReputation->getTierIndex( args._name ).value_or( kNoTier ) );
            }

            static bool isQuestDone( const GameplayContext& context, const ConditionNameParams& args )
            {
                const QuestLog* pLog = context.find<PlayerQuestContextKey>();
                return pLog != nullptr && pLog->getStatus( args._name ) == QuestStatus::Completed;
            }

            static bool isQuestActive( const GameplayContext& context, const QuestActiveConditionParams& args )
            {
                const QuestLog* const      pLog      = context.find<PlayerQuestContextKey>();
                const QuestProgress* const pProgress = pLog != nullptr ? pLog->findProgress( args._quest ) : nullptr;
                if ( pProgress == nullptr || pProgress->_status != QuestStatus::Active )
                    return false;
                return args._step.empty() || pProgress->_stageID == args._step;
            }

            static bool hasItem( const GameplayContext& context, const HasItemConditionParams& args )
            {
                const IItemCollector* const pBag = context.find<PlayerBagContextKey>();
                return pBag != nullptr && pBag->countItem( args._item ) >= args._count;
            }

            /** @brief @p user 의 @p TComponent 이고, 없으면 그 폰을 쥔 조종자의 것입니다(동작의 주는 곳 — `IItemCollector::findForTarget` — 과 같은 길). */
            template <typename TComponent>
            static TComponent* findUserComponent( const GameObject& user, const GameObjectManager* pManager )
            {
                TComponent* const pOwn = user.getComponent<TComponent>();
                if ( pOwn != nullptr || pManager == nullptr )
                    return pOwn;
                const GameObject* const pController = PawnComponent::findControllerObject( *pManager, user );
                return pController != nullptr ? pController->getComponent<TComponent>() : nullptr;
            }

            /** @brief 지갑의 통화(`WalletComponent::getCurrency`) 잔액입니다. */
            static float64 computeMoney( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const WalletComponent* const pWallet = context.find<WalletContextKey>();
                return pWallet != nullptr ? static_cast<float64>( pWallet->getWallet().getBalance( pWallet->getCurrency() ) ) : kUnknown;
            }

            static float64 computeWanted( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const IWantedLevelSource* const pSource = context.find<WantedLevelContextKey>();
                const optional<int32>           level   = pSource != nullptr ? pSource->findWantedLevel() : optional<int32>{};
                return level.has_value() ? static_cast<float64>( *level ) : kUnknown;
            }

            /** @brief 동작이 바꿀 평판입니다(대상이나 그 조종자의 것). 평판도 플래그처럼 서버(와 혼자 하는 게임)가 정한다. */
            static ReputationState* findServerReputation( const GameObject* pTarget )
            {
                ReputationComponent* const pReputation = pTarget != nullptr ? findUserComponent<ReputationComponent>( *pTarget, pTarget->getManager() ) : nullptr;
                return pReputation != nullptr && pReputation->isOpen() ? &pReputation->requireReputation() : nullptr;
            }

            /** @brief 퀘스트 결과처럼 횟수 제한 없이 그대로 더하고 뺍니다. */
            static ActionResult runReputationAdd( ActionContext& context, const ReputationAddActionParams& params )
            {
                ReputationState* const pReputation = findServerReputation( GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server ) );
                if ( pReputation == nullptr )
                    return ActionResult::Failed;
                (void)pReputation->changeValue( params._faction.key(), params._amount );
                return ActionResult::Succeeded;
            }

            /** @brief 데이터의 활동 한 번입니다(하루 · 주 횟수와 하루 상한을 지난다). 대화 선택처럼 반복할 수 있는 행동이 씁니다. */
            static ActionResult runReputationAct( ActionContext& context, const ReputationActActionParams& params )
            {
                const GameObject* const pTarget     = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
                ReputationState* const  pReputation = findServerReputation( pTarget );
                if ( pReputation == nullptr )
                    return ActionResult::Failed;
                const GameStateComponent* const pWorld = GameStateComponent::findOpen( pTarget->getManager() );
                const int32                     day    = pWorld != nullptr ? pWorld->getClock().getDay() : 0; // 달력이 없는 씬은 날이 넘어가지 않는다
                return pReputation->perform( params._faction.key(), params._activity, day ) == BondResult::Ok ? ActionResult::Succeeded : ActionResult::Failed;
            }
        };

        SW_CONDITION( reputation, ConditionNameParams, &PlayerConditionsInternal::readReputation );
        SW_CONDITION( reputationTier, ConditionNameParams, &PlayerConditionsInternal::readReputationTier );
        SW_CONDITION( questDone, ConditionNameParams, &PlayerConditionsInternal::isQuestDone );
        SW_CONDITION( questActive, QuestActiveConditionParams, &PlayerConditionsInternal::isQuestActive );
        SW_CONDITION( hasItem, HasItemConditionParams, &PlayerConditionsInternal::hasItem );
        SW_CONDITION( money, EmptyParams, &PlayerConditionsInternal::computeMoney );
        SW_CONDITION( wanted, EmptyParams, &PlayerConditionsInternal::computeWanted );

        SW_GAME_ACTION( ReputationAdd, "reputation.add", ReputationAddActionParams, &PlayerConditionsInternal::runReputationAdd );
        SW_GAME_ACTION( ReputationAct, "reputation.act", ReputationActActionParams, &PlayerConditionsInternal::runReputationAct );
    } // namespace

    /**
     * @class PlayerGameplayContextSource
     * @brief 엔진이 평가하는 조건식(알림 표의 `when`)에 대상의 칸을 채웁니다(`IGameplayContextSource`). 상태가 없다.
     * @details 이름 해시가 함수 서명 글이라 익명 이름공간이 아닌 `sw` 에 둔다.
     */
    class PlayerGameplayContextSource final : public IGameplayContextSource
    {
    public:
        static constexpr const utf8* kModuleProviderName = "PlayerGameplayContextSource";

        void fillSubjectContext( const GameObject& subject, GameplayContext& outContext ) const override { PlayerConditions::fill( subject, subject.getManager(), outContext ); }
    };

    SW_MODULE_PROVIDER( Engine, PlayerGameplayContextSource, IGameplayContextSource );

    void PlayerConditions::fill( const GameObject& player, const GameObjectManager* pManager, GameplayContext& outContext )
    {
        GameConditions::fillFlags( pManager, &player, outContext );
        outContext.set<SubjectTagsSlot>( &player.getTags() );
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( pManager );
        if ( pWorld != nullptr )
            outContext.set<PlayerWorldContextKey>( pWorld );
        const ReputationComponent* pReputation = PlayerConditionsInternal::findUserComponent<ReputationComponent>( player, pManager );
        if ( pReputation != nullptr && pReputation->isOpen() )
            outContext.set<ReputationContextKey>( &pReputation->requireReputation() );
        const QuestLogComponent* pQuestLog = findQuestLog( player, pManager );
        if ( pQuestLog != nullptr && pQuestLog->isOpen() )
            outContext.set<PlayerQuestContextKey>( &pQuestLog->requireQuestLog() );
        const WalletComponent* pWallet = WalletComponent::findForObject( pManager, player );
        if ( pWallet != nullptr )
            outContext.set<WalletContextKey>( pWallet );
        const IItemCollector* const pBag = IItemCollector::findForTarget( player );
        if ( pBag != nullptr )
            outContext.set<PlayerBagContextKey>( pBag );
        const IWantedLevelSource* pWanted = IWantedLevelSource::findInScene( pManager );
        if ( pWanted != nullptr )
            outContext.set<WantedLevelContextKey>( pWanted );
    }

    void PlayerConditions::fillForActions( GameObject& player, const GameObjectManager* pManager, GameplayContext& outContext )
    {
        fill( player, pManager, outContext );
        GameConditions::fillWritableFlags( pManager, &player, outContext );
    }

    QuestLogComponent* PlayerConditions::findQuestLog( const GameObject& user, const GameObjectManager* pManager )
    {
        return PlayerConditionsInternal::findUserComponent<QuestLogComponent>( user, pManager );
    }

    bool PlayerConditions::compileCalls( string_view text, string_view sourceName, vector<GameActionCall>& outListCall )
    {
        bool bValid = true;
        for ( const string_view token : GameActionCall::splitCallList( text ) )
        {
            GameActionCall call;
            if ( GameActionCall::compileText( token, sourceName, call ) )
                outListCall.push_back( std::move( call ) );
            else
                bValid = false;
        }
        return bValid;
    }

    void PlayerConditions::invokeForPlayer( GameObject& player, const GameObjectManager* pManager, const vector<GameActionCall>& listCall )
    {
        const ActionSource source{ hashed_string( player.getName().c_str() ), player.getHandle() };
        ActionContext      actionContext;
        fillForActions( player, pManager, actionContext._world );
        GameplayAuthorityInfo::setActionTarget( actionContext._world, &player );
        actionContext._world.set<ActionSourceContextKey>( &source );
        actionContext._pOwner = &player;
        for ( const GameActionCall& call : listCall )
        {
            (void)call.invoke( actionContext ); // 실패는 상태 변경 이력(`state.changes on Action`)이 남긴다
        }
    }
} // namespace sw

#include "PlayerConditions.cpp.gen.inl"
