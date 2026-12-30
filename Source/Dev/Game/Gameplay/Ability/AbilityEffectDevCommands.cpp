/**
 * @file AbilityEffectDevCommands.cpp
 * @brief 어빌리티 시험 조작 `ability.apply` · `ability.activate` 입니다(읽기 전용 디버거 `AbilityDebugSections` 와 나눈다). 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Engine/System/Console/GameplayDebugTarget.h"

#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 시험 조작(읽기 전용 디버거와 나눈다) — 이펙트를 대상에 건다. 건 길은 `devcommand` 로 적혀 디버거가 구별한다. */
        struct AbilityEffectDevCommandsInternal
        {
            /** @brief `ability.apply <이펙트 id>` — `debug.target` 의 AbilitySystemComponent(없으면 첫 것)에 건다. 거부되면 까닭이 디버거 기록에 남는다. */
            static DevCommandResult runApply( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                AbilitySystemComponent* const pAbility = GameplayDebugTarget::findInActiveScene<AbilitySystemComponent>( key );
                if ( pAbility == nullptr )
                    return DevCommandFailure::make( "ability.apply: no ability component in the active scene" );
                AbilityEffectSpec effect = pAbility->makeOutgoingSpecByID( hashed_string( listArgument[0] ) );
                if ( effect.isValid() == false )
                    return DevCommandFailure::makeFormat( "ability.apply: no effect '%#' in the catalog", listArgument[0] );
                effect._context._sourceName     = hashed_string( "devcommand" );
                const ActiveEffectHandle handle = pAbility->applyEffectSpecToSelf( effect );
                if ( handle.isValid() )
                    return DevCommandReply::okFormat( "ability.apply -> applied %#", listArgument[0] );
                return DevCommandReply::okFormat( "ability.apply -> rejected %# (see hud.print ability)", listArgument[0] );
            }

            /** @brief `ability.activate <어빌리티 id>` — 같은 대상에 부여된 어빌리티를 발동 조건대로 발동한다. 시나리오가 어빌리티 도중의 상태(리플레이 키)를 만들 때 쓴다. */
            static DevCommandResult runActivate( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                AbilitySystemComponent* const pAbility = GameplayDebugTarget::findInActiveScene<AbilitySystemComponent>( key );
                if ( pAbility == nullptr )
                    return DevCommandFailure::make( "ability.activate: no ability component in the active scene" );
                const AbilitySpecHandle handle = pAbility->abilities().findHandle( hashed_string( listArgument[0] ) );
                if ( handle.isValid() == false )
                    return DevCommandFailure::makeFormat( "ability.activate: '%#' is not granted to the target", listArgument[0] );
                const AbilityActivationResult result = pAbility->tryActivateAbility( handle );
                if ( result == AbilityActivationResult::Activated )
                    return DevCommandReply::okFormat( "ability.activate -> activated %#", listArgument[0] );
                return DevCommandReply::okFormat( "ability.activate -> rejected %# (result %#)", listArgument[0], EnumNameCache::getEnumName( result ) );
            }
        };
    } // namespace

    SW_DEV_SCENE_COMMAND( AbilityApply, "ability.apply", "ability.apply <effect id>",
                          "Apply an effect from the catalog to the debug target's ability component (test control; the ability debugger shows it as from devcommand)",
                          &AbilityEffectDevCommandsInternal::runApply );
    SW_DEV_SCENE_COMMAND( AbilityActivate, "ability.activate", "ability.activate <ability id>",
                          "Activate a granted ability on the debug target's ability component through its activation checks (test control)", &AbilityEffectDevCommandsInternal::runActivate );
} // namespace sw
