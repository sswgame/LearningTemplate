/**
 * @file AIControllerGameActions.cpp
 * @brief AI 조종자의 공통 동작(`ai.*`)과 조건(`aiHasDestination`)의 칸입니다. 행동 트리 데이터(`*.bt.xml`)의 잎이 이 이름으로 목표를 정합니다.
 * @details 언리얼 BT 의 기본 작업(Move To · Rotate To Face · Set Blackboard Value)과 같은 자리다. 위치 · 대상은 블랙보드 키로 받는다 — 감각(`AIControllerComponent::updateBlackboard`)이 적은 값이다.
 *          모두 그 자리에서 끝나는 동작이다(`Succeeded` · `Failed`). 매 판단 루트부터 다시 고르는 트리(반응형 판단)가 상태 기계의 `switch` 와 같은 결과를 낸다.
 *          조종자 칸(`AIControllerSlot`)이 없는 실행기(지휘관 AI · 스케줄 · 대화)에서는 실패한다.
 *          | 이름 | 칸 | 하는 일 |
 *          | --- | --- | --- |
 *          | `ai.moveTo` | `key`, `repathDistance` | 블랙보드 위치로 간다. 걸린 목적지에서 `repathDistance` 미터 안이면 다시 걸지 않는다 |
 *          | `ai.moveAway` | `from`, `away`, `distance` | `from` 에서 `away` 의 반대쪽(수평)으로 `distance` 미터 떨어진 곳으로 간다 |
 *          | `ai.arrive` | `key`, `self`, `tolerance` | `self` 가 `key` 에서 수평 `tolerance` 안이면 멈추고 성공, 아니면 그리로 가며 실패 |
 *          | `ai.stop` | — | 멈춘다 |
 *          | `ai.focus` | `key`, `height` | 블랙보드 위치(위로 `height`)를 바라본다 |
 *          | `ai.clearFocus` | — | 초점을 지운다(움직이는 쪽을 본다) |
 *          | `ai.press` | `button` | 폰 버튼을 한 번 누른다 |
 *          | `ai.hold` | `button`, `held` | 폰 버튼을 누르고 있거나 뗀다 |
 *          | `ai.state` | `state` | 판단 상태 이름(감시 값 `AI.State`)을 정한다 |
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/ConditionRegistry.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTree.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `ai.moveTo` 의 칸입니다. */
    REFLECT()
    struct AIMoveToParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Blackboard key of the destination" )
        hashed_string _key{};
        PROPERTY( Min = 0.0, Units = m, Tooltip = "The destination is not asked again while the goal stays this close to it; 0 asks whenever it moves" )
        float32 _repathDistance{ 0.0f };
    };

    /** @brief `ai.moveAway` 의 칸입니다. */
    REFLECT()
    struct AIMoveAwayParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Blackboard key of the position to step away from (usually the controller's own)" )
        hashed_string _from{};
        PROPERTY( Required, Tooltip = "Blackboard key of the position to back away from" )
        hashed_string _away{};
        PROPERTY( Required, Min = 0.0, Units = m, Tooltip = "How far the destination lies from 'from'" )
        float32 _distance{ 0.0f };
    };

    /** @brief `ai.arrive` 의 칸입니다. */
    REFLECT()
    struct AIArriveParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Blackboard key of the spot to stand on" )
        hashed_string _key{};
        PROPERTY( Required, Tooltip = "Blackboard key of the walker's position" )
        hashed_string _self{};
        PROPERTY( Required, Min = 0.0, Units = m, Tooltip = "Counts as standing on the spot inside this horizontal distance" )
        float32 _tolerance{ 0.0f };
    };

    /** @brief `ai.focus` 의 칸입니다. */
    REFLECT()
    struct AIFocusParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Blackboard key of the position to look at" )
        hashed_string _key{};
        PROPERTY( Units = m, Tooltip = "Looks this far above the position" )
        float32 _height{ 0.0f };
    };

    /** @brief `ai.press` 의 칸입니다. */
    REFLECT()
    struct AIPressParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Pawn button name" )
        hashed_string _button{};
    };

    /** @brief `ai.hold` 의 칸입니다. */
    REFLECT()
    struct AIHoldParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Pawn button name" )
        hashed_string _button{};
        PROPERTY( Tooltip = "Hold (true) or release (false)" )
        bool _bHeld{ true };
    };

    /** @brief `ai.state` 의 칸입니다. */
    REFLECT()
    struct AIStateParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Decision state name (watch value AI.State)" )
        hashed_string _state{};
    };

    namespace
    {
        struct AIControllerGameActionsInternal
        {
            /** @brief 이보다 짧은 수평 방향은 방향이 없다고 봅니다(제자리에 겹친 두 위치). */
            static constexpr float32 kMinHorizontalLength = MathUtil::kLooseEpsilon;

            /** @brief 동작이 쓸 조종자 · 블랙보드입니다. 둘 중 하나라도 없으면(조종자가 아닌 실행기) false 입니다. 중단 호출도 false 입니다(뒷정리할 것이 없다). */
            [[nodiscard]] static bool tryResolve( ActionContext& context, AIControllerComponent*& pOutController, const Blackboard*& pOutBlackboard )
            {
                pOutController = context._world.find<AIControllerSlot>();
                pOutBlackboard = context._world.find<BlackboardContextKey>();
                return context._bAborted == SW_FALSE && pOutController != nullptr && pOutBlackboard != nullptr;
            }

            static ActionResult runMoveTo( ActionContext& context, const AIMoveToParams& params )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                const optional<float3> destination = pBlackboard->findPositionByName( params._key );
                if ( destination.has_value() == false )
                    return ActionResult::Failed;
                // 쫓는 목표가 조금 움직일 때마다 경로를 다시 잡지 않는다(언리얼 MoveTo 의 관찰 허용 거리).
                const bool bCloseToCurrent = pController->hasDestination() && params._repathDistance > 0.0f &&
                                             float3::getHorizontalDistanceSquared( pController->getDestination(), *destination ) <= params._repathDistance * params._repathDistance;
                if ( bCloseToCurrent == false )
                    pController->moveTo( *destination );
                return ActionResult::Succeeded;
            }

            static ActionResult runMoveAway( ActionContext& context, const AIMoveAwayParams& params )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                const optional<float3> from = pBlackboard->findPositionByName( params._from );
                const optional<float3> away = pBlackboard->findPositionByName( params._away );
                if ( from.has_value() == false || away.has_value() == false )
                    return ActionResult::Failed;
                // 수평 방향만 본다. 두 자리가 겹치면 +Z 를 앞으로 본다(물러날 쪽이 정해지지 않으면 뒤 -Z 로 간다).
                const float3  toAway  = float3{ away->_x - from->_x, 0.0f, away->_z - from->_z };
                const float32 length  = toAway.getLength();
                const float3  forward = length < kMinHorizontalLength ? float3{ 0.0f, 0.0f, 1.0f } : float3{ toAway._x / length, 0.0f, toAway._z / length };
                pController->moveTo( *from - forward * params._distance );
                return ActionResult::Succeeded;
            }

            static ActionResult runArrive( ActionContext& context, const AIArriveParams& params )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                const optional<float3> spot = pBlackboard->findPositionByName( params._key );
                const optional<float3> self = pBlackboard->findPositionByName( params._self );
                if ( spot.has_value() == false || self.has_value() == false )
                    return ActionResult::Failed;
                if ( float3::getHorizontalDistance( *self, *spot ) <= params._tolerance )
                {
                    pController->stopMoving();
                    return ActionResult::Succeeded;
                }
                pController->moveTo( *spot );
                return ActionResult::Failed; // 아직 서지 않았다 — 뒤따르는 잎(도구 쓰기)을 돌리지 않는다
            }

            static ActionResult runStop( ActionContext& context, const EmptyParams& /*params*/ )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                pController->stopMoving();
                return ActionResult::Succeeded;
            }

            static ActionResult runFocus( ActionContext& context, const AIFocusParams& params )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                const optional<float3> point = pBlackboard->findPositionByName( params._key );
                if ( point.has_value() == false )
                    return ActionResult::Failed;
                pController->setFocus( *point + float3{ 0.0f, params._height, 0.0f } );
                return ActionResult::Succeeded;
            }

            static ActionResult runClearFocus( ActionContext& context, const EmptyParams& /*params*/ )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                pController->clearFocus();
                return ActionResult::Succeeded;
            }

            static ActionResult runPress( ActionContext& context, const AIPressParams& params )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                pController->pressButton( params._button );
                return ActionResult::Succeeded;
            }

            static ActionResult runHold( ActionContext& context, const AIHoldParams& params )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                pController->holdButton( params._button, params._bHeld );
                return ActionResult::Succeeded;
            }

            static ActionResult runState( ActionContext& context, const AIStateParams& params )
            {
                AIControllerComponent* pController = nullptr;
                const Blackboard*      pBlackboard = nullptr;
                if ( tryResolve( context, pController, pBlackboard ) == false )
                    return ActionResult::Failed;
                pController->setStateName( params._state );
                return ActionResult::Succeeded;
            }

            /** @brief 조종자에 걸린 목적지가 있으면 참입니다. 조종자 칸이 없으면 거짓입니다. */
            static bool hasDestination( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const AIControllerComponent* pController = context.find<AIControllerSlot>();
                return pController != nullptr && pController->hasDestination();
            }
        };
    } // namespace

    // 행동 트리 데이터(`*.bt.xml`)의 `task` 이름이다. 표는 이 파일 머리말에 있다.
    SW_GAME_ACTION( AIMoveTo, "ai.moveTo", AIMoveToParams, &AIControllerGameActionsInternal::runMoveTo );
    SW_GAME_ACTION( AIMoveAway, "ai.moveAway", AIMoveAwayParams, &AIControllerGameActionsInternal::runMoveAway );
    SW_GAME_ACTION( AIArrive, "ai.arrive", AIArriveParams, &AIControllerGameActionsInternal::runArrive );
    SW_GAME_ACTION( AIStop, "ai.stop", EmptyParams, &AIControllerGameActionsInternal::runStop );
    SW_GAME_ACTION( AIFocus, "ai.focus", AIFocusParams, &AIControllerGameActionsInternal::runFocus );
    SW_GAME_ACTION( AIClearFocus, "ai.clearFocus", EmptyParams, &AIControllerGameActionsInternal::runClearFocus );
    SW_GAME_ACTION( AIPress, "ai.press", AIPressParams, &AIControllerGameActionsInternal::runPress );
    SW_GAME_ACTION( AIHold, "ai.hold", AIHoldParams, &AIControllerGameActionsInternal::runHold );
    SW_GAME_ACTION( AIState, "ai.state", AIStateParams, &AIControllerGameActionsInternal::runState );
    SW_CONDITION( aiHasDestination, EmptyParams, &AIControllerGameActionsInternal::hasDestination );
    SW_GAME_BLACKBOARD_ACTION_KEYS( AIMoveTo, "ai.moveTo", AIMoveToParams, BlackboardActionKeys::KeyParam::make<AIMoveToParams, &AIMoveToParams::_key>( BlackboardKeyRequirement::Vector ) );
    SW_GAME_BLACKBOARD_ACTION_KEYS( AIMoveAway, "ai.moveAway", AIMoveAwayParams, BlackboardActionKeys::KeyParam::make<AIMoveAwayParams, &AIMoveAwayParams::_from>( BlackboardKeyRequirement::Vector ),
                                    BlackboardActionKeys::KeyParam::make<AIMoveAwayParams, &AIMoveAwayParams::_away>( BlackboardKeyRequirement::Vector ) );
    SW_GAME_BLACKBOARD_ACTION_KEYS( AIArrive, "ai.arrive", AIArriveParams, BlackboardActionKeys::KeyParam::make<AIArriveParams, &AIArriveParams::_key>( BlackboardKeyRequirement::Vector ),
                                    BlackboardActionKeys::KeyParam::make<AIArriveParams, &AIArriveParams::_self>( BlackboardKeyRequirement::Vector ) );
    SW_GAME_BLACKBOARD_ACTION_KEYS( AIFocus, "ai.focus", AIFocusParams, BlackboardActionKeys::KeyParam::make<AIFocusParams, &AIFocusParams::_key>( BlackboardKeyRequirement::Vector ) );
} // namespace sw

#include "AIControllerGameActions.cpp.gen.inl"
