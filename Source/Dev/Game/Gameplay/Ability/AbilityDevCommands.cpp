/**
 * @file AbilityDevCommands.cpp
 * @brief `Ability` 의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

namespace sw
{
    namespace
    {
        struct AbilityDevCommandsInternal
        {
            /** @brief 활성 씬의 어빌리티 시스템을 모읍니다. 씬이 없거나 하나도 없으면 그 까닭(문장이 명령 답이다)입니다. */
            [[nodiscard]] static expected<vector<AbilitySystemComponent*>> collectAbilitySystems()
            {
                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return unexpected( Error{ Error::Type::NotFound, "cheat: no active scene" } );
                vector<AbilitySystemComponent*> listComponent;
                for ( AbilitySystemComponent* pComponent : pManager->getComponentRegistry().getAll<AbilitySystemComponent>() )
                {
                    listComponent.push_back( pComponent );
                }
                if ( listComponent.empty() )
                    return unexpected( Error{ Error::Type::NotFound, "cheat: no AbilitySystemComponent in the active scene" } );
                return listComponent;
            }

            /** @brief `cheat.heal` — 체력 어트리뷰트가 있는 어빌리티 시스템마다 체력을 최대 체력으로 채웁니다. */
            static DevCommandResult runHeal( const vector<string>& /*listArgument*/ )
            {
                expected<vector<AbilitySystemComponent*>> collected = collectAbilitySystems();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<AbilitySystemComponent*> listComponent = std::move( *collected );
                int32                                 healedCount   = 0;
                for ( AbilitySystemComponent* pComponent : listComponent )
                {
                    const hashed_string&    health    = pComponent->getHealthAttribute();
                    const optional<float32> maxHealth = pComponent->getAttributeValue( pComponent->getMaxHealthAttribute() );
                    if ( pComponent->attributes().has( health ) == false || maxHealth.has_value() == false )
                        continue;
                    if ( pComponent->setAttributeBaseValue( health, *maxHealth ) )
                        ++healedCount;
                }
                return DevCommandReply::okFormat( "cheat.heal healed %# of %# ability system(s)", healedCount, listComponent.size() );
            }

            /** @brief `cheat.attribute <name> <value>` — 그 어트리뷰트가 있는 어빌리티 시스템마다 base 값을 정합니다(세트의 클램프를 거친다). */
            static DevCommandResult runAttribute( const vector<string>& listArgument )
            {
                float32 value = 0.0f;
                if ( StringUtil::parseFloat( listArgument[1], value ) == false )
                    return DevCommandFailure::invalidArguments();
                expected<vector<AbilitySystemComponent*>> collected = collectAbilitySystems();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<AbilitySystemComponent*> listComponent = std::move( *collected );
                const hashed_string                   name( listArgument[0] );
                int32                                 changedCount = 0;
                for ( AbilitySystemComponent* pComponent : listComponent )
                {
                    if ( pComponent->setAttributeBaseValue( name, value ) )
                        ++changedCount;
                }
                if ( changedCount == 0 )
                    return DevCommandFailure::makeFormat( "cheat.attribute: no ability system has the attribute '%#'", listArgument[0] );
                return DevCommandReply::okFormat( "cheat.attribute set %# on %# ability system(s)", listArgument[0], changedCount );
            }

            /** @brief `cheat.resetCooldowns` — 부여된 어빌리티마다 쿨다운 이펙트의 부여 태그와 일치하는 이펙트를 지웁니다. */
            static DevCommandResult runResetCooldowns( const vector<string>& /*listArgument*/ )
            {
                expected<vector<AbilitySystemComponent*>> collected = collectAbilitySystems();
                if ( collected.has_value() == false )
                    return DevCommandFailure::make( collected.error() );
                const vector<AbilitySystemComponent*> listComponent = std::move( *collected );
                int32                                 removedCount  = 0;
                vector<AbilitySpecHandle>             listHandle;
                for ( AbilitySystemComponent* pComponent : listComponent )
                {
                    TagContainer cooldownTags;
                    listHandle.clear();
                    pComponent->abilities().collectHandles( listHandle );
                    for ( const AbilitySpecHandle& handle : listHandle )
                    {
                        const Ability* pAbility = pComponent->abilities().findAbility( handle );
                        if ( pAbility == nullptr || pAbility->getDef()._pCooldownEffect == nullptr )
                            continue;
                        for ( const TagID tag : pAbility->getDef()._pCooldownEffect->_grantedTags.getTags() )
                        {
                            cooldownTags.addTag( tag );
                        }
                    }
                    if ( cooldownTags.getTagCount() > 0 )
                        removedCount += pComponent->removeActiveEffectsWithTags( cooldownTags );
                }
                return DevCommandReply::okFormat( "cheat.resetCooldowns removed %# cooldown effect(s)", removedCount );
            }
        };
    } // namespace

    SW_DEV_COMMAND( CheatHeal, "cheat.heal", "cheat.heal", "Fill health to max health on every ability system in the active scene", &AbilityDevCommandsInternal::runHeal );
    SW_DEV_COMMAND( CheatAttribute, "cheat.attribute", "cheat.attribute <name> <value>", "Set an attribute's base value on every ability system in the active scene that has it",
                    &AbilityDevCommandsInternal::runAttribute );
    SW_DEV_COMMAND( CheatResetCooldowns, "cheat.resetCooldowns", "cheat.resetCooldowns", "Remove the cooldown effects of every granted ability in the active scene",
                    &AbilityDevCommandsInternal::runResetCooldowns );
} // namespace sw
