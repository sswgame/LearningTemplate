#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 캐릭터 개발 명령(맞힘 · 내비 이동)입니다. */
        struct CharacterDevCommandsInternal
        {
            /** @brief 명령이 보내는 맞음의 충격량(N·s)입니다. */
            static constexpr float32 kHitImpulse = 40.0f;
            /** @brief `combat.fatalhit` 의 피해입니다. */
            static constexpr float32 kFatalHitDamage = 100.0f;

            /**
             * @brief 이름 붙은 오브젝트의 래그돌에서 뼈 @p boneName 의 바디를 맞힙니다 — 때린 쪽 없이 맞음 길(래그돌 반응 · 체력 · 절단)을 그대로 지나게 한다(시나리오).
             * @param bFatal 참이면 치명 사건과 래그돌 충격만 낸다(때린 쪽이 정한 치명, 체력은 깎지 않는다). 거짓이면 맞음으로 보내 받는 쪽의 체력이 쓰러짐을 정한다.
             */
            static DevCommandResult deliverBoneHit( const string& objectName, const string& boneName, float32 damage, bool bFatal )
            {
                const expected<RagdollComponent*> ragdoll = AutomationTarget::findComponentInActiveScene<RagdollComponent>( objectName );
                if ( ragdoll.has_value() == false )
                    return DevCommandFailure::make( ragdoll.error() );
                RagdollComponent* const pRagdoll = *ragdoll;
                GameObject&             owner    = pRagdoll->getOwner();
                const PhysicsAsset*     pAsset   = pRagdoll->findPhysicsAsset();
                if ( pAsset == nullptr )
                    return DevCommandFailure::makeFormat( "'%#' has no ragdoll physics asset", objectName );
                const hashed_string bone( boneName );
                for ( size_t bodyIndex = 0; bodyIndex < pAsset->_listBody.size(); ++bodyIndex )
                {
                    if ( pAsset->_listBody[bodyIndex]._bone != bone )
                        continue;
                    HitInfo hit;
                    hit._bodyIndex = static_cast<uint32>( bodyIndex );
                    hit._direction = float3{ 0.0f, 0.0f, 1.0f };
                    hit._damage    = damage;
                    hit._impulse   = kHitImpulse;
                    if ( bFatal )
                    {
                        // 맞음 사건이 없으니 충격은 래그돌에 직접 준다(치명 사건은 충격을 주지 않는다).
                        CharacterHitResult::deliverFatalHit( owner, hit );
                        pRagdoll->applyHitReaction( *hit._bodyIndex, hit._direction * hit._impulse, hit._point );
                    }
                    else
                    {
                        CharacterHitResult::deliverHit( owner, hit );
                    }
                    return DevCommandReply::okFormat( "%#%#", bFatal ? "fatal hit on " : "hit on ", boneName );
                }
                return DevCommandFailure::makeFormat( "the ragdoll has no body on bone '%#'", boneName );
            }

            /** @brief `combat.fatalhit <object> <bone>` — 그 뼈의 바디에 치명 사건(래그돌 · 절단)을 냅니다. */
            static DevCommandResult runFatalHit( const vector<string>& listArgument )
            {
                return deliverBoneHit( listArgument[0], listArgument[1], kFatalHitDamage, true );
            }

            /** @brief `combat.hit <object> <bone> <damage>` — 맞음입니다. 쓰러짐은 받는 쪽의 체력 원천이 정하고 치명 사건을 낸다(게임의 총알 길과 같다). */
            static DevCommandResult runHit( const vector<string>& listArgument )
            {
                float32 damage = 0.0f;
                if ( DevCommandRegistrySubsystem::readFloatArgument( listArgument[2], 0.0f, MathUtil::kMaxFloat, damage ) == false )
                    return DevCommandFailure::invalidArguments();
                return deliverBoneHit( listArgument[0], listArgument[1], damage, false );
            }

            /** @brief 개발 명령 `nav.moveto <agent> <target>` · `nav.moveto <agent> <x> <y> <z>` — 이름 붙은 오브젝트의 내비메시 에이전트에 목적지를 겁니다(시나리오가 NPC 를 먼 셀로 보낸다). */
            static DevCommandResult runMoveTo( const vector<string>& listArgument )
            {
                const expected<NavMeshAgentComponent*> agent = AutomationTarget::findComponentInActiveScene<NavMeshAgentComponent>( listArgument[0] );
                if ( agent.has_value() == false )
                    return DevCommandFailure::make( agent.error() );
                NavMeshAgentComponent* const pAgent = *agent;
                float3                       destination{};
                if ( listArgument.size() == 4 )
                {
                    if ( DevCommandRegistrySubsystem::readFloat3Argument( listArgument, 1, destination ) == false )
                        return DevCommandFailure::invalidArguments();
                }
                else
                {
                    const expected<SceneComponent*> goal = AutomationTarget::findComponentInActiveScene<SceneComponent>( listArgument[1] );
                    if ( goal.has_value() == false )
                        return DevCommandFailure::make( goal.error() );
                    destination = ( *goal )->getWorldPosition();
                }
                pAgent->setDestination( destination );
                return DevCommandReply::okFormat( "moving %#", listArgument[0] );
            }
        };
    } // namespace

    SW_DEV_COMMAND( CombatFatalHit, "combat.fatalhit", "combat.fatalhit <object> <bone>", "Deliver a fatal hit to the ragdoll body on a bone of a named object of the active scene", &CharacterDevCommandsInternal::runFatalHit );
    SW_DEV_COMMAND( CombatHit, "combat.hit", "combat.hit <object> <bone> <damage>", "Deliver an unmarked hit to the ragdoll body on a bone of a named object - the target's health decides whether it is fatal",
                    &CharacterDevCommandsInternal::runHit );
    SW_DEV_COMMAND( NavMoveTo, "nav.moveto", "nav.moveto <agent> <target object> | nav.moveto <agent> <x> <y> <z>",
                    "Send a named navmesh agent of the active scene to an object or a world position (long routes over streamed-out cells)", &CharacterDevCommandsInternal::runMoveTo );
} // namespace sw
