#include "pch.h"

#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/MonsterCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 지금 걸린 몬스터 표의 `<Combatant>` 입니다. 표가 없거나 적지 않았으면 오류를 남기고 nullptr 입니다(다시 읽힌 표를 따라가도록 쓸 때마다 찾는다). */
        const MonsterCombatantDef* findCombatantDef()
        {
            const MonsterCatalog* const      pMonsters  = GameInstanceSubsystem::findSubsystem<const MonsterCatalog>();
            const MonsterCombatantDef* const pCombatant = pMonsters != nullptr ? pMonsters->findCombatant() : nullptr;
            if ( pCombatant == nullptr )
                SW_LOG_ERROR_ID( "ActionCombat.NoCombatantSet", "몬스터 표(*.monsters.xml)에 <Combatant abilitySet=\"...\"/> 가 없다 - 게임 기능 ActionCombat 가 허수아비에 줄 어빌리티 세트를 모른다" );
            return pCombatant;
        }

        /** @brief 받는 쪽에 붙인 어빌리티 시스템에 허수아비의 전투 세트를 줍니다(카탈로그에 없으면 시스템이 알린다). */
        void grantCombatantSet( AbilitySystemComponent& abilities )
        {
            const MonsterCombatantDef* const pCombatant = findCombatantDef();
            if ( pCombatant != nullptr )
                (void)abilities.giveAbilitySet( pCombatant->_abilitySet.key(), AbilitySetAttributeSetEntry{} );
        }

        /**
         * @brief 액션 룸이 적 수치를 찾는 몬스터 정의(`MonsterCatalog`, 팩의 `*.monsters.xml`)를 게임 기능 범위에 겁니다 — 미니게임 정의의 catalogs 에 `MonsterCatalog` 가 있어야 한다.
         *        받는 이름 `Combatant` 의 오브젝트(허수아비 · 부서지는 소품)는 어빌리티 시스템과 표의 `<Combatant abilitySet>`(게임의 어빌리티 카탈로그)를 받는다. 적지 않은 표로는 켜지지 않는다 —
         *        피해를 받는 것은 모두 어빌리티 시스템이 체력을 쥔다(언리얼 Lyra 의 AddComponents + AddAbilities).
         */
        [[nodiscard]] bool activateActionCombat( ScopedGameFeature& scope )
        {
            return scope.registerCatalog<MonsterCatalog>() && findCombatantDef() != nullptr && scope.addComponent<AbilitySystemComponent, &grantCombatantSet>( "Combatant" );
        }
    } // namespace

    SW_GAME_FEATURE( ActionCombat, &activateActionCombat );
} // namespace sw
