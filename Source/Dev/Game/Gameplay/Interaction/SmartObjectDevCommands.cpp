/**
 * @file SmartObjectDevCommands.cpp
 * @brief 스마트 오브젝트의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 명령은 플레이어가 상호작용으로 슬롯을 차지하는 것과 같은 함수(`claimFreeSlot`)를 부른다.
 */
#include "pch.h"

#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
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
            /** @brief 명령의 두 대상(`<claimant> <object>`)입니다. */
            struct ClaimTarget
            {
                const GameObject*     _pClaimant{ nullptr };
                SmartObjectComponent* _pSmart{ nullptr };
            };

            /** @brief 활성 씬에서 두 대상을 고릅니다(`AutomationTarget` 규칙). 못 고르거나 `<object>` 에 스마트 오브젝트가 없으면 그 까닭입니다. */
            [[nodiscard]] static expected<ClaimTarget, DevCommandFailure> findClaimTarget( const vector<string>& listArgument )
            {
                const expected<GameObject*> claimant = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( claimant.has_value() == false )
                    return DevCommandFailure::make( toString( claimant.error() ) );
                const expected<GameObject*> owner = AutomationTarget::findInActiveScene( listArgument[1] );
                if ( owner.has_value() == false )
                    return DevCommandFailure::make( toString( owner.error() ) );
                SmartObjectComponent* pSmart = ( *owner )->getComponent<SmartObjectComponent>();
                if ( pSmart == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "'%#' has no SmartObjectComponent", listArgument[1] );
                    return DevCommandFailure::make( reply.view() );
                }
                return ClaimTarget{ *claimant, pSmart };
            }

            /** @brief `smartobject.claim <claimant> <object> <tag>` — 태그에 맞는 빈 슬롯을 차지합니다. */
            static DevCommandResult runClaim( const vector<string>& listArgument )
            {
                const expected<ClaimTarget, DevCommandFailure> target = findClaimTarget( listArgument );
                if ( target.has_value() == false )
                    return unexpected<DevCommandFailure>( target.error() );
                const optional<TagID> tag = TagRegistry::find( listArgument[2] );
                if ( tag.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "tag '%#' is not declared in the tag table", listArgument[2] );
                    return DevCommandFailure::make( reply.view() );
                }
                TagContainer required;
                required.addTag( *tag );
                const optional<int32>                    slot = target->_pSmart->claimFreeSlot( *target->_pClaimant, required );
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
                const expected<ClaimTarget, DevCommandFailure> target = findClaimTarget( listArgument );
                if ( target.has_value() == false )
                    return unexpected<DevCommandFailure>( target.error() );
                return DevCommandReply::ok( target->_pSmart->releaseSlot( *target->_pClaimant ) ? "released" : "held no slot" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SmartObjectClaim, "smartobject.claim", "smartobject.claim <claimant> <object> <tag>", "Claim the first free slot with a tag on a named smart object", &SmartObjectDevCommandsInternal::runClaim );
    SW_DEV_COMMAND( SmartObjectRelease, "smartobject.release", "smartobject.release <claimant> <object>", "Release the slot an object holds on a named smart object", &SmartObjectDevCommandsInternal::runRelease );
} // namespace sw
