#include "pch.h"

#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Character/Hit/CharacterRayHit.h"
#include "Engine/Character/Hit/RagdollComponent.h"
#include "Engine/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Physics/Asset/PhysicsAsset.h"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 캐릭터 개발 명령(맞힘 · 내비 이동)입니다. */
        struct CharacterCommandsInternal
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
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( objectName );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( toString( found.error() ) );
                GameObject* const   pObject  = *found;
                RagdollComponent*   pRagdoll = pObject->getComponent<RagdollComponent>();
                const PhysicsAsset* pAsset   = pRagdoll != nullptr ? pRagdoll->getPhysicsAsset() : nullptr;
                if ( pAsset == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> builder;
                    builder.appendFormat( "'%#' has no ragdoll physics asset", objectName );
                    return DevCommandFailure::make( builder.view() );
                }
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
                        CharacterRayHit::deliverFatalHit( *pObject, hit );
                        pRagdoll->applyHitReaction( *hit._bodyIndex, hit._direction * hit._impulse, hit._point );
                    }
                    else
                    {
                        CharacterRayHit::deliverHit( *pObject, hit );
                    }
                    StringBuilder<constant::buffer::kMax256> builder;
                    builder.appendFormat( "%#%#", bFatal ? "fatal hit on " : "hit on ", boneName );
                    return DevCommandReply::ok( string( builder.view() ) );
                }
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "the ragdoll has no body on bone '%#'", boneName );
                return DevCommandFailure::make( builder.view() );
            }

            /** @brief `combat.fatalhit <name> <bone>` — 그 뼈의 바디에 치명 사건(래그돌 · 절단)을 냅니다. */
            static DevCommandResult runFatalHit( const vector<string>& listArgument )
            {
                return deliverBoneHit( listArgument[0], listArgument[1], kFatalHitDamage, true );
            }

            /** @brief `combat.hit <name> <bone> <damage>` — 맞음입니다. 쓰러짐은 받는 쪽의 체력 원천이 정하고 치명 사건을 낸다(게임의 총알 길과 같다). */
            static DevCommandResult runHit( const vector<string>& listArgument )
            {
                float32 damage = 0.0f;
                if ( StringUtil::parseFloat( listArgument[2], damage ) == false )
                    return DevCommandFailure::invalidArguments();
                return deliverBoneHit( listArgument[0], listArgument[1], damage, false );
            }

            /** @brief 개발 명령 `nav.moveto <agent> <target>` · `nav.moveto <agent> <x> <y> <z>` — 이름 붙은 오브젝트의 내비메시 에이전트에 목적지를 겁니다(시나리오가 NPC 를 먼 셀로 보낸다). */
            static DevCommandResult runMoveTo( const vector<string>& listArgument )
            {
                string                      replyText;
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( toString( found.error() ) );
                NavMeshAgentComponent* pAgent = ( *found )->getComponent<NavMeshAgentComponent>();
                if ( pAgent == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "'%#' has no navmesh agent", listArgument[0] );
                    replyText.assign( reply.view() );
                    return DevCommandFailure::make( replyText );
                }
                float3 destination{};
                if ( listArgument.size() == 4 )
                {
                    const bool bParsed = StringUtil::parseFloat( listArgument[1], destination._x ) && StringUtil::parseFloat( listArgument[2], destination._y ) &&
                                         StringUtil::parseFloat( listArgument[3], destination._z );
                    if ( bParsed == false )
                        return DevCommandFailure::make( replyText );
                }
                else
                {
                    const expected<GameObject*> goal = AutomationTarget::findInActiveScene( listArgument[1] );
                    if ( goal.has_value() == false )
                        return DevCommandFailure::make( toString( goal.error() ) );
                    const SceneComponent* pScene = ( *goal )->getPrimarySceneComponent();
                    if ( pScene == nullptr )
                    {
                        StringBuilder<constant::buffer::kMax256> reply;
                        reply.appendFormat( "'%#' has no scene component", listArgument[1] );
                        replyText.assign( reply.view() );
                        return DevCommandFailure::make( replyText );
                    }
                    destination = pScene->getWorldPosition();
                }
                pAgent->setDestination( destination );
                StringBuilder<constant::buffer::kMax128> reply;
                reply.appendFormat( "moving %#", listArgument[0] );
                replyText.assign( reply.view() );
                return DevCommandReply::ok( replyText );
            }
        };
    } // namespace

    SW_DEV_COMMAND( CombatFatalHit, "combat.fatalhit", "combat.fatalhit <name> <bone>", "Deliver a fatal hit to the ragdoll body on a bone of a named object of the active scene", &CharacterCommandsInternal::runFatalHit );
    SW_DEV_COMMAND( CombatHit, "combat.hit", "combat.hit <name> <bone> <damage>", "Deliver an unmarked hit to the ragdoll body on a bone of a named object - the target's health decides whether it is fatal",
                    &CharacterCommandsInternal::runHit );
    SW_DEV_COMMAND( NavMoveTo, "nav.moveto", "nav.moveto <agent> <target object> | nav.moveto <agent> <x> <y> <z>",
                    "Send a named navmesh agent of the active scene to an object or a world position (long routes over streamed-out cells)", &CharacterCommandsInternal::runMoveTo );
} // namespace sw
