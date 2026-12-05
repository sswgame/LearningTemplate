/**
 * @file AbilityEffectDevCommands.cpp
 * @brief 어빌리티 시험 조작 `ability.apply` · `ability.activate` 입니다(읽기 전용 디버거 `AbilityDebugSections` 와 나눈다). 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"

#include "Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"

#include "Game/Framework/Runtime/Base/Debug/GameplayDebugTarget.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 시험 조작(읽기 전용 디버거와 나눈다) — 이펙트를 대상에 건다. 건 길은 `devcommand` 로 적혀 디버거가 구별한다. */
        struct AbilityTestCommandsInternal
        {
            /** @brief `ability.apply <이펙트 id>` — `debug.target` 의 AbilitySystemComponent(없으면 첫 것)에 건다. 거부되면 까닭이 디버거 기록에 남는다. */
            static DevCommandResult runApply( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const GameObjectManager* const pManager = GameplayDebugTarget::findActiveObjectManager();
                AbilitySystemComponent* const  pAbility = pManager != nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<AbilitySystemComponent>( key, *pManager ) : nullptr;
                if ( pAbility == nullptr )
                    return DevCommandFailure::make( "ability.apply: no ability component in the active scene" );
                AbilityEffectSpec effect = pAbility->makeOutgoingSpecByID( hashed_string( listArgument[0] ) );
                if ( effect.isValid() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "ability.apply: no effect '%#' in the catalog", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                effect._context._sourceName                     = hashed_string( "devcommand" );
                const ActiveEffectHandle                 handle = pAbility->applyGameplayEffectSpecToSelf( effect );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                if ( handle.isValid() )
                    replyBuilder.appendFormat( "ability.apply -> applied %#", listArgument[0] );
                else
                    replyBuilder.appendFormat( "ability.apply -> rejected %# (see hud.print ability)", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `ability.activate <어빌리티 id>` — 같은 대상에 부여된 어빌리티를 발동 조건대로 발동한다. 시나리오가 어빌리티 도중의 상태(리플레이 키)를 만들 때 쓴다. */
            static DevCommandResult runActivate( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const GameObjectManager* const pManager = GameplayDebugTarget::findActiveObjectManager();
                AbilitySystemComponent* const  pAbility = pManager != nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<AbilitySystemComponent>( key, *pManager ) : nullptr;
                if ( pAbility == nullptr )
                    return DevCommandFailure::make( "ability.activate: no ability component in the active scene" );
                const AbilitySpecHandle                  handle = pAbility->findAbilitySpecHandle( hashed_string( listArgument[0] ) );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                if ( handle.isValid() == false )
                {
                    replyBuilder.appendFormat( "ability.activate: '%#' is not granted to the target", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const AbilityActivationResult result = pAbility->tryActivateAbility( handle );
                if ( result == AbilityActivationResult::Activated )
                    replyBuilder.appendFormat( "ability.activate -> activated %#", listArgument[0] );
                else
                    replyBuilder.appendFormat( "ability.activate -> rejected %# (result %#)", listArgument[0], static_cast<int32>( result ) );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_SCENE_COMMAND( AbilityApply, "ability.apply", "ability.apply <effect id>",
                          "Apply an effect from the catalog to the debug target's ability component (test control; the ability debugger shows it as from devcommand)",
                          &AbilityTestCommandsInternal::runApply );
    SW_DEV_SCENE_COMMAND( AbilityActivate, "ability.activate", "ability.activate <ability id>",
                          "Activate a granted ability on the debug target's ability component through its activation checks (test control)", &AbilityTestCommandsInternal::runActivate );
} // namespace sw
