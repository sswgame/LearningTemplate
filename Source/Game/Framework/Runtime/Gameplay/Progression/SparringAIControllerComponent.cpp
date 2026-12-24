#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/TrainingComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `training.sparStrike` 액션의 칸입니다. */
    REFLECT()
    struct TrainingSparStrikeParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Health taken from the trainee" )
        float32 _damage{ 5.0f };
        PROPERTY( Min = 0.0, Tooltip = "Reach of the strike", Units = m )
        float32 _range{ 1.8f };
    };

    /**
     * @class SparringAIControllerComponent
     * @brief 대련 상대의 조종자입니다. 지정한 수련자가 이 폰을 표적으로 하는 과정(`TrainingComponent`)을 할 때만 수련자를 블랙보드에 냅니다. 판단은 행동 트리 데이터입니다.
     * @details 블랙보드: `SelfPosition` · `HomePosition`(처음 판단한 자리) · `TargetPosition` · `TargetDistance`(대련 중에만).
     */
    REFLECT( Category = "AI", DisplayName = "Sparring AI Controller", Tooltip = "Fights the named trainee while its drill measures this pawn; its behavior tree decides" )
    class SparringAIControllerComponent : public AIControllerComponent
    {
    private:
        static constexpr BlackboardKey<float3>  kSelfPositionKey{ "SelfPosition" };
        static constexpr BlackboardKey<float3>  kHomePositionKey{ "HomePosition" };
        static constexpr BlackboardKey<float3>  kTargetPositionKey{ "TargetPosition" };
        static constexpr BlackboardKey<float32> kTargetDistanceKey{ "TargetDistance" };

    public:
        REFLECT_BODY();

        explicit SparringAIControllerComponent( GameObject& owner );
        ~SparringAIControllerComponent() override = default;

        /** @brief 사거리 안의 대련 중인 수련자를 한 대 때립니다. 대련 중이 아니거나 닿지 않으면 false 입니다. */
        bool strikeTrainee( float32 damage, float32 range );

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        /** @brief 지금 @p pawn 과 대련하는 수련자의 수련 컴포넌트입니다. 없으면 nullptr 입니다. */
        TrainingComponent* findSparringTrainee( const PawnComponent& pawn ) const;

    private:
        PROPERTY( Category = "Training", DisplayName = "Trainee", Tooltip = "Object that trains against this pawn" )
        hashed_string _trainee{};
    };

    namespace
    {
        struct SparringAIControllerInternal
        {
            static ActionResult runStrike( ActionContext& context, const TrainingSparStrikeParams& params )
            {
                AIControllerComponent* const         pController = context._world.find<AIControllerSlot>();
                SparringAIControllerComponent* const pSpar       = pController != nullptr ? pController->getOwner().getComponent<SparringAIControllerComponent>() : nullptr;
                const bool                           bStruck     = context._bAborted == SW_FALSE && pSpar != nullptr && pSpar->strikeTrainee( params._damage, params._range );
                return bStruck ? ActionResult::Succeeded : ActionResult::Failed;
            }
        };
    } // namespace

    SW_GAME_ACTION( TrainingSparStrike, "training.sparStrike", TrainingSparStrikeParams, &SparringAIControllerInternal::runStrike );

    SparringAIControllerComponent::SparringAIControllerComponent( GameObject& owner )
        : AIControllerComponent{ owner }
    {
        requireBehaviorTree();
        getBlackboard().declare( kSelfPositionKey, kHomePositionKey, kTargetPositionKey, kTargetDistanceKey );
    }

    TrainingComponent* SparringAIControllerComponent::findSparringTrainee( const PawnComponent& pawn ) const
    {
        const GameObjectManager* const pManager  = pawn.findManager();
        const GameObject* const        pTrainee  = pManager != nullptr ? pManager->findGameObjectByName( _trainee ) : nullptr;
        TrainingComponent* const       pTraining = pTrainee != nullptr ? pTrainee->getComponent<TrainingComponent>() : nullptr;
        return pTraining != nullptr && pTraining->isSparringWith( pawn.getOwnerName() ) ? pTraining : nullptr;
    }

    bool SparringAIControllerComponent::strikeTrainee( float32 damage, float32 range )
    {
        const PawnComponent* const  pPawn     = findPawn();
        TrainingComponent* const    pTraining = pPawn != nullptr ? findSparringTrainee( *pPawn ) : nullptr;
        const SceneComponent* const pHere     = pPawn != nullptr ? pPawn->findOwnerScene() : nullptr;
        const SceneComponent* const pThere    = pTraining != nullptr ? pTraining->findOwnerScene() : nullptr;
        const bool                  bInRange  = pHere != nullptr && pThere != nullptr && float3::getHorizontalDistance( pHere->getWorldPosition(), pThere->getWorldPosition() ) <= range;
        return bInRange && pTraining->receiveSparHit( damage );
    }

    void SparringAIControllerComponent::updateBlackboard( const ControlFrameContext& /*context*/, const PawnComponent& pawn )
    {
        const SceneComponent* const pRoot = pawn.findOwnerScene();
        if ( pRoot == nullptr )
            return;
        Blackboard&  blackboard = getBlackboard();
        const float3 feet       = pRoot->getWorldPosition();
        blackboard.set( kSelfPositionKey, feet );
        if ( blackboard.get( kHomePositionKey ).has_value() == false )
            blackboard.set( kHomePositionKey, feet );

        const TrainingComponent* const pTraining = findSparringTrainee( pawn );
        const SceneComponent* const    pTarget   = pTraining != nullptr ? pTraining->findOwnerScene() : nullptr;
        if ( pTarget != nullptr )
        {
            blackboard.set( kTargetPositionKey, pTarget->getWorldPosition() );
            blackboard.set( kTargetDistanceKey, float3::getHorizontalDistance( feet, pTarget->getWorldPosition() ) );
        }
        else
        {
            blackboard.clearValue( kTargetPositionKey );
            blackboard.clearValue( kTargetDistanceKey );
        }
    }
} // namespace sw

#include "SparringAIControllerComponent.cpp.gen.inl"
