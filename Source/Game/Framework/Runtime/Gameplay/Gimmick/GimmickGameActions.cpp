#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterController2DComponent.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Movement/IBoostable.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 장치 볼륨의 상태 없는 반응(부스트 패드 · 발사대 · 연출 신호)과 기믹 회로 명령(체크포인트 · 되돌리기)입니다. 볼륨의 진입 동작(`TriggerComponent::_onEnter`)이 대상 칸에 활성자를 넣어 부른다.
// 모두 월드마다 같이 도는 일(이동 · 회로 시뮬레이션 · 보이는 연출)이라 판정 자리를 거르지 않는다(`GameplayAuthority::Local`).

namespace sw
{
    /** @brief `movement.boost` 의 칸입니다. */
    REFLECT()
    struct MovementBoostParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Boost time handed to the receiver; its tuning sets the strength", Units = s )
        Duration _duration{ Duration::fromSeconds( 1 ) };
    };

    /** @brief `movement.launch` 의 칸입니다. 글 인자가 쉼표로 나뉘어 월드 속도는 세 칸이다(`movement.launch(0, 18, 6)`). */
    REFLECT()
    struct MovementLaunchParams
    {
        REFLECT_BODY();

        PROPERTY( Units = "m/s", Tooltip = "World launch velocity X" )
        float32 _x{ 0.0f };
        PROPERTY( Units = "m/s", Tooltip = "World launch velocity Y (up)" )
        float32 _y{ 12.0f };
        PROPERTY( Units = "m/s", Tooltip = "World launch velocity Z" )
        float32 _z{ 0.0f };
    };

    /** @brief `cue.send` 의 칸입니다. */
    REFLECT()
    struct CueSendParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Cue name for the sequencer / camera / audio listeners" )
        hashed_string _cue{};
        PROPERTY( Tooltip = "Sound played with the cue (empty: none)" )
        AssetRef<AudioPlayableAsset> _sound{};
    };

    /** @brief `gimmick.checkpoint` · `gimmick.restore` · `gimmick.reset` 의 칸입니다. */
    REFLECT()
    struct GimmickNameParams
    {
        REFLECT_BODY();

        // 대상 칸에는 볼륨을 밟은 활성자가 들어 기믹을 가리키지 못하므로 이름으로 고른다(`object.teleport` 의 `_to` 와 같은 꼴).
        PROPERTY( Required, Tooltip = "Object name that holds the gimmick circuit" )
        hashed_string _gimmick{};
    };

    namespace
    {
        struct GimmickGameActionsInternal
        {
            /** @brief 칸의 이름을 가진 오브젝트의 회로입니다. 없거나 회로를 만들지 못했으면 오류를 남기고 nullptr 입니다. */
            static GimmickComponent* findGimmick( const ActionContext& context, const GimmickNameParams& params )
            {
                GameObject* const        pTarget  = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Local );
                GameObjectManager* const pManager = pTarget != nullptr ? pTarget->getMutableManager() : nullptr;
                GameObject* const        pOwner   = pManager != nullptr ? pManager->findGameObjectByName( params._gimmick ) : nullptr;
                GimmickComponent* const  pGimmick = pOwner != nullptr ? pOwner->getComponent<GimmickComponent>() : nullptr;
                if ( pGimmick != nullptr && pGimmick->getCircuit().isBuilt() )
                    return pGimmick;
                SW_LOG_ERROR_ID( "GimmickActions.NoCircuit", "gimmick action: object '%#' has no built gimmick circuit", params._gimmick.c_str() );
                return nullptr;
            }

            static ActionResult runCheckpoint( ActionContext& context, const GimmickNameParams& params )
            {
                GimmickComponent* const pGimmick = findGimmick( context, params );
                if ( pGimmick == nullptr )
                    return ActionResult::Failed;
                pGimmick->captureCheckpoint();
                return ActionResult::Succeeded;
            }

            static ActionResult runRestore( ActionContext& context, const GimmickNameParams& params )
            {
                GimmickComponent* const pGimmick = findGimmick( context, params );
                if ( pGimmick == nullptr )
                    return ActionResult::Failed;
                pGimmick->restoreCheckpoint();
                // 잡은 체크포인트의 노드 종류가 회로와 어긋나면 회로가 비워진다(`applySavedState`).
                return pGimmick->getCircuit().isBuilt() ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runReset( ActionContext& context, const GimmickNameParams& params )
            {
                GimmickComponent* const pGimmick = findGimmick( context, params );
                if ( pGimmick == nullptr )
                    return ActionResult::Failed;
                pGimmick->resetCircuit();
                return ActionResult::Succeeded;
            }

            static ActionResult runBoost( ActionContext& context, const MovementBoostParams& params )
            {
                // 받는 쪽은 밟은 몸의 이동 컴포넌트 하나라 이벤트 없이 계약(`IBoostable`)으로 직접 부른다. 세기는 받는 쪽 튜닝이 정한다(마리오 카트 대시 판).
                GameObject* const pTarget   = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Local );
                IBoostable* const pReceiver = pTarget != nullptr ? pTarget->findInterface<IBoostable>() : nullptr;
                if ( pReceiver == nullptr )
                    return ActionResult::Failed; // 부스트를 받지 않는 몸(걷는 캐릭터 · 상자)은 지나간다. 태그로 거르지 않은 패드에서는 흔한 일이라 경고하지 않는다
                if ( pReceiver->receiveBoost( params._duration ) )
                    return ActionResult::Succeeded;
                SW_LOG_WARNING_ID( "MovementActions.BoostRefused", "movement.boost: '%#' refused a %.2f s boost (boost disabled in its tuning)", pTarget->getName().c_str(), params._duration.toSeconds() );
                return ActionResult::Failed;
            }

            static ActionResult runLaunch( ActionContext& context, const MovementLaunchParams& params )
            {
                // 받는 쪽은 쏜 대상 하나라 이벤트를 거치지 않고 그 몸을 직접 부른다(언리얼 LaunchCharacter · AddImpulse(bVelChange) 자리).
                // 캐릭터 컨트롤러는 쏜 속도를 그대로 받는다. 수직 속도는 덮어쓰고, 수평 속도는 다시 디딜 때까지 유지한다.
                GameObject* const pTarget = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Local );
                if ( pTarget == nullptr )
                    return ActionResult::Failed;
                const float3 velocity{ params._x, params._y, params._z };
                if ( CharacterControllerComponent* pController = pTarget->getComponent<CharacterControllerComponent>() )
                {
                    pController->launch( velocity );
                    return ActionResult::Succeeded;
                }
                if ( CharacterController2DComponent* pController2D = pTarget->getComponent<CharacterController2DComponent>() )
                {
                    pController2D->launch( float2{ velocity._x, velocity._y } );
                    return ActionResult::Succeeded;
                }
                // 동적 강체는 질량과 상관없이 같은 속도로 쏜다(속도 변경, 언리얼 AddImpulse 의 bVelChange). 정적 · 키네마틱은 움직이지 않는다.
                RigidBodyComponent* pBody = pTarget->getComponent<RigidBodyComponent>();
                if ( pBody != nullptr && pBody->getBodyType() == PhysicsBodyType::Dynamic )
                {
                    pBody->setLinearVelocity( velocity );
                    pBody->wake();
                    return ActionResult::Succeeded;
                }
                RigidBody2DComponent* pBody2D = pTarget->getComponent<RigidBody2DComponent>();
                if ( pBody2D != nullptr && pBody2D->getBodyType() == PhysicsBodyType::Dynamic )
                {
                    pBody2D->setLinearVelocity( float2{ velocity._x, velocity._y } );
                    pBody2D->wake();
                    return ActionResult::Succeeded;
                }
                return ActionResult::Failed;
            }

            static ActionResult runCueSend( ActionContext& context, const CueSendParams& params )
            {
                // 신호는 출처(볼륨) 자리에서 나고 받는 쪽은 대상(들어온 활성자)이다. 출처 칸이 없는 실행기는 대상 자리에서 낸다.
                const GameObject* const pTarget = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Local );
                if ( pTarget == nullptr || pTarget->getManager() == nullptr )
                    return ActionResult::Failed;
                const ActionSource* const pSource = context._world.find<ActionSourceContextKey>();
                const GameObject*         pOrigin = pSource != nullptr ? pTarget->getManager()->resolveGameObject( pSource->_object ) : nullptr;
                if ( pOrigin == nullptr )
                    pOrigin = pTarget;
                const SceneComponent* const pRoot = pOrigin->getPrimarySceneComponent();
                GimmickUtil::sendCue( *pOrigin, params._cue, pRoot != nullptr ? pRoot->getWorldPosition() : float3{}, 0.0f, pTarget->getHandle() );
                if ( params._sound.empty() == false )
                    (void)GameSound::play( params._sound.getAssetID() );
                return ActionResult::Succeeded;
            }
        };
    } // namespace

    SW_GAME_ACTION( MovementBoost, "movement.boost", MovementBoostParams, &GimmickGameActionsInternal::runBoost );
    SW_GAME_ACTION( MovementLaunch, "movement.launch", MovementLaunchParams, &GimmickGameActionsInternal::runLaunch );
    SW_GAME_ACTION( CueSend, "cue.send", CueSendParams, &GimmickGameActionsInternal::runCueSend );
    SW_GAME_ACTION( GimmickCheckpoint, "gimmick.checkpoint", GimmickNameParams, &GimmickGameActionsInternal::runCheckpoint );
    SW_GAME_ACTION( GimmickRestore, "gimmick.restore", GimmickNameParams, &GimmickGameActionsInternal::runRestore );
    SW_GAME_ACTION( GimmickReset, "gimmick.reset", GimmickNameParams, &GimmickGameActionsInternal::runReset );
} // namespace sw

#include "GimmickGameActions.cpp.gen.inl"
