/**
 * @file SmartObjectDevCommands.cpp
 * @brief 스마트 오브젝트의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 명령은 플레이어가 상호작용으로 슬롯을 차지하는 것과 같은 함수(`claimFreeSlot`)를 부른다.
 */
#include "pch.h"

#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"

namespace sw
{
    namespace
    {
        struct SmartObjectDevCommandsInternal
        {
            /** @brief 활성 씬의 이름 붙은 오브젝트에 붙은 스마트 오브젝트입니다. 없으면 nullptr 입니다. */
            [[nodiscard]] static SmartObjectComponent* findSmartObject( const string& objectName )
            {
                GameObject* pOwner = engine::findActiveObject( hashed_string( objectName ) );
                return pOwner != nullptr ? pOwner->getComponent<SmartObjectComponent>() : nullptr;
            }

            /** @brief 명령의 대상(`<claimant> <object>`)이 없다는 답입니다. */
            static string makeMissingReply( const vector<string>& listArgument )
            {
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "no object named '%#' or no smart object on '%#'", listArgument[0], listArgument[1] );
                return string( reply.view() );
            }

            /** @brief `smartobject.claim <claimant> <object> <tag>` — 태그에 맞는 빈 슬롯을 차지합니다. */
            static DevCommandResult runClaim( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 3 )
                    return DevCommandFailure::invalidArguments();
                const GameObject*     pClaimant = engine::findActiveObject( hashed_string( listArgument[0] ) );
                SmartObjectComponent* pSmart    = findSmartObject( listArgument[1] );
                if ( pClaimant == nullptr || pSmart == nullptr )
                    return DevCommandFailure::make( makeMissingReply( listArgument ) );
                const optional<TagID> tag = TagRegistry::find( listArgument[2] );
                if ( tag.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "tag '%#' is not declared in the tag table", listArgument[2] );
                    return DevCommandFailure::make( reply.view() );
                }
                TagContainer required;
                required.addTag( *tag );
                const optional<int32>                    slot = pSmart->claimFreeSlot( *pClaimant, required );
                StringBuilder<constant::buffer::kMax256> reply;
                if ( slot.has_value() )
                    reply.appendFormat( "%# claimed slot %# of %#", listArgument[0], *slot, listArgument[1] );
                else
                    reply.appendFormat( "no free slot of %# has the tag %#", listArgument[1], listArgument[2] ); // 거절도 명령의 답이다
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /** @brief `smartobject.release <claimant> <object>` — 차지한 슬롯을 비웁니다. */
            static DevCommandResult runRelease( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 2 )
                    return DevCommandFailure::invalidArguments();
                const GameObject*     pClaimant = engine::findActiveObject( hashed_string( listArgument[0] ) );
                SmartObjectComponent* pSmart    = findSmartObject( listArgument[1] );
                if ( pClaimant == nullptr || pSmart == nullptr )
                    return DevCommandFailure::make( makeMissingReply( listArgument ) );
                return DevCommandReply::ok( pSmart->releaseSlot( *pClaimant ) ? "released" : "held no slot" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SmartObjectClaim, "smartobject.claim", "smartobject.claim <claimant> <object> <tag>", "Claim the first free slot with a tag on a named smart object", &SmartObjectDevCommandsInternal::runClaim );
    SW_DEV_COMMAND( SmartObjectRelease, "smartobject.release", "smartobject.release <claimant> <object>", "Release the slot an object holds on a named smart object", &SmartObjectDevCommandsInternal::runRelease );
} // namespace sw
