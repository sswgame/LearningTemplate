#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/ArenaDashAbility.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/MonsterCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

namespace sw
{
    namespace
    {
        /** @brief 어빌리티 클래스 @p TAbility 를 @p classes 에 올리고 끌 때 내립니다. 같은 이름이 이미 있으면 레지스트리가 알리고 false 입니다. */
        template <typename TAbility>
        [[nodiscard]] bool addAbilityClass( ScopedGameFeature& scope, AbilityClassRegistry& classes, const hashed_string& className )
        {
            Subscription registration = classes.registerAbilityClass<TAbility>( className );
            if ( registration.isActive() == false )
                return false;
            scope.holdSubscription( std::move( registration ) );
            return true;
        }

        /**
         * @brief 키트의 어빌리티 클래스를 게임 범위의 레지스트리(게임 기능 하나가 건 서비스, 이 범위보다 오래 산다)에 올립니다.
         *        어빌리티 데이터(`*.abilities.xml`)와 탄(`*.projectiles.xml`)은 게임이 게임 범위에 이미 건 팩의 카탈로그다 — 탄은 다른 미니게임도 쓴다.
         *        적의 체력 · 공격력 · 이동 속도는 몬스터 표(`MonsterCatalog`, 팩의 `*.monsters.xml`)를 이 게임 기능 범위에 건다 — 미니게임 정의의 catalogs 에 `MonsterCatalog` 가 있어야 한다.
         */
        [[nodiscard]] bool activateAbilityArena( ScopedGameFeature& scope )
        {
            AbilityClassRegistry* const pClasses = GameInstanceSubsystem::findSubsystem<AbilityClassRegistry>();
            if ( pClasses == nullptr || GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>() == nullptr )
            {
                SW_LOG_ERROR_ID( "AbilityArena.NoGameScopeService", "Ability arena: no %# is bound to the game scope - the game must bind one before this feature",
                                 pClasses == nullptr ? "AbilityClassRegistry" : "ProjectileCatalog" );
                return false;
            }
            return scope.registerCatalog<MonsterCatalog>() && addAbilityClass<ArenaMeleeStrikeAbility>( scope, *pClasses, "ArenaMeleeStrike" ) && addAbilityClass<ArenaProjectileAbility>( scope, *pClasses, "ArenaProjectile" ) &&
                   addAbilityClass<ArenaDashAbility>( scope, *pClasses, "ArenaDash" );
        }
    } // namespace

    SW_GAME_FEATURE( AbilityArena, &activateAbilityArena );
} // namespace sw
