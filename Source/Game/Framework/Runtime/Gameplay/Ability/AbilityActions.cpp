#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityActions.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `ability.applyEffect` 의 칸입니다. */
    REFLECT()
    struct AbilityEffectActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Effect id in the AbilityCatalog" )
        CatalogKey<AbilityEffectDef> _effect{};
        PROPERTY( Min = 1, Tooltip = "Effect level" )
        int32 _level{ 1 };
        PROPERTY( Tooltip = "SetByCaller name the value goes to (empty: none)" )
        hashed_string _setByCaller{};
        PROPERTY( Tooltip = "Name of the executor value put into the SetByCaller (a zone module's expression)" )
        hashed_string _value{};
    };

    /** @brief `ability.removeEffect` 의 칸입니다. 이펙트가 비면 이 길(출처)이 건 이펙트를 모두 지웁니다. */
    REFLECT()
    struct AbilityEffectRemoveParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Effect id to remove (empty: every effect applied through this source)" )
        CatalogKey<AbilityEffectDef> _effect{};
    };

    /** @brief `ability.removeStacks` 의 칸입니다(점프 탈출이 가라앉음 스택을 줄인다). */
    REFLECT()
    struct AbilityStackRemoveParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Stacking effect id" )
        CatalogKey<AbilityEffectDef> _effect{};
        PROPERTY( Min = 1, Tooltip = "Stacks to take away (the effect ends when none are left)" )
        int32 _stacks{ 1 };
    };

    /** @brief `ability.grant` · `ability.activate` 의 칸입니다. */
    REFLECT()
    struct AbilityGrantParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Ability id in the AbilityCatalog" )
        CatalogKey<AbilityDef> _ability{};
    };

    /** @brief `health.kill` 의 칸입니다. 기본은 무적을 존중합니다. */
    REFLECT()
    struct HealthKillParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Kill even an invulnerable target (pits, engulfing sand); off respects State.Invulnerable" )
        uint8                  _bIgnoreInvulnerable : 1;
        [[maybe_unused]] uint8 _reserved            : 7;

        HealthKillParams();
    };

    namespace
    {
        struct AbilityActionsInternal
        {
            /** @brief 대상의 어빌리티 컴포넌트입니다. 대상 칸이 없거나 컴포넌트가 없으면 nullptr 입니다(동작은 실패다). */
            static AbilitySystemComponent* findTargetAbility( const ActionContext& context )
            {
                GameObject* const pTarget = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
                return pTarget != nullptr ? pTarget->getComponent<AbilitySystemComponent>() : nullptr;
            }

            /** @brief 이 호출의 출처 이름입니다(없으면 비어 있다 — 어빌리티 · 코드가 건 것과 같다). */
            static hashed_string findSourceName( const ActionContext& context )
            {
                const ActionSource* const pSource = context._world.find<ActionSourceContextKey>();
                return pSource != nullptr ? pSource->_name : hashed_string{};
            }

            static ActionResult runApplyEffect( ActionContext& context, const AbilityEffectActionParams& params )
            {
                AbilitySystemComponent* const pAbility = findTargetAbility( context );
                if ( pAbility == nullptr )
                    return ActionResult::Failed;
                AbilityEffectSpec spec = pAbility->makeOutgoingSpecByID( params._effect.key(), params._level );
                if ( spec.isValid() == false )
                    return ActionResult::Failed;
                if ( const ActionSource* const pSource = context._world.find<ActionSourceContextKey>() )
                {
                    spec._context._sourceName = pSource->_name;
                    if ( pSource->_object.isValid() )
                        spec._context._effectCauser = pSource->_object;
                    // 같은 출처가 이미 걸어 둔 끝없는 이펙트는 다시 걸지 않는다 — 영역 안에서 저장하고 불러오면 이펙트는 세이브에서, 진입은 영역에서 다시 온다(둘이 걸리면 값이 두 배다).
                    const bool bHoldsOne    = spec._pDef->_durationPolicy == EffectDurationPolicy::Infinite && spec._pDef->_stackingPolicy == EffectStackingPolicy::None;
                    const bool bNamedSource = bHoldsOne && pSource->_name.empty() == false;
                    if ( bNamedSource && pAbility->effects().findFromSource( params._effect.key(), pSource->_name ).isValid() )
                        return ActionResult::Succeeded;
                }
                if ( params._setByCaller.empty() == false )
                {
                    // 값은 실행기가 그 순간 계산한 수다. 이름을 적었는데 값이 없으면 데이터가 틀렸다 — 0 을 지어내지 않는다.
                    const ActionValues* const pValues = context._world.find<ActionValuesContextKey>();
                    const optional<float32>   value   = pValues != nullptr ? pValues->find( params._value ) : nullopt;
                    if ( value.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "AbilityActions.ValueMissing", "ability.applyEffect '%#': value '%#' for SetByCaller '%#' was not given by the caller", params._effect.c_str(),
                                         params._value.c_str(), params._setByCaller.c_str() );
                        return ActionResult::Failed;
                    }
                    spec.setSetByCallerMagnitude( params._setByCaller, *value );
                }
                return pAbility->applyEffectSpecToTarget( spec, pAbility ).isValid() ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runRemoveEffect( ActionContext& context, const AbilityEffectRemoveParams& params )
            {
                AbilitySystemComponent* const pAbility = findTargetAbility( context );
                if ( pAbility == nullptr )
                    return ActionResult::Failed;
                if ( params._effect.empty() )
                {
                    (void)pAbility->removeActiveEffectsFromSource( findSourceName( context ) ); // 지운 수는 쓰지 않는다 — 없으면 할 일이 없었다
                    return ActionResult::Succeeded;
                }
                const ActiveEffectHandle handle = pAbility->effects().findByID( params._effect.key() );
                if ( handle.isValid() == false )
                    return ActionResult::Succeeded; // 이미 없다 — 지우기는 목표 상태가 같다
                return pAbility->removeActiveEffect( handle ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runRemoveStacks( ActionContext& context, const AbilityStackRemoveParams& params )
            {
                AbilitySystemComponent* const pAbility = findTargetAbility( context );
                if ( pAbility == nullptr )
                    return ActionResult::Failed;
                const ActiveEffectHandle handle = pAbility->effects().findByID( params._effect.key() );
                if ( handle.isValid() == false )
                    return ActionResult::Failed; // 줄일 스택이 없다 — 탈출할 것이 없었다
                return pAbility->removeActiveEffect( handle, params._stacks ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runGrant( ActionContext& context, const AbilityGrantParams& params )
            {
                AbilitySystemComponent* const pAbility = findTargetAbility( context );
                if ( pAbility == nullptr )
                    return ActionResult::Failed;
                if ( pAbility->abilities().findHandle( params._ability.key() ).isValid() )
                    return ActionResult::Succeeded; // 이미 가졌다
                return pAbility->learnAbility( params._ability.key() ).isValid() ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runActivate( ActionContext& context, const AbilityGrantParams& params )
            {
                AbilitySystemComponent* const pAbility = findTargetAbility( context );
                if ( pAbility == nullptr )
                    return ActionResult::Failed;
                AbilitySpecHandle handle = pAbility->abilities().findHandle( params._ability.key() );
                if ( handle.isValid() == false )
                    handle = pAbility->learnAbility( params._ability.key() ); // 스킬 영역은 가지지 않은 스킬도 발동한다(주고 발동)
                return handle.isValid() && pAbility->tryActivateAbility( handle ) == AbilityActivationResult::Activated ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runKill( ActionContext& context, const HealthKillParams& params )
            {
                AbilitySystemComponent* const pAbility = findTargetAbility( context );
                if ( pAbility == nullptr )
                    return ActionResult::Failed;
                return pAbility->applyFatalDamage( params._bIgnoreInvulnerable != SW_FALSE ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static bool validateEffect( const AbilityCatalog& catalog, const hashed_string& effectID, string_view sourceName )
            {
                if ( effectID.empty() || catalog.findEffect( effectID ) != nullptr )
                    return true;
                SW_LOG_ERROR_ID( "AbilityActions.UnknownEffect", "%#: effect '%#' is not in the ability catalog", sourceName, effectID.c_str() );
                return false;
            }

            static bool validateAbility( const AbilityCatalog& catalog, const hashed_string& abilityID, string_view sourceName )
            {
                if ( catalog.findAbility( abilityID ) != nullptr )
                    return true;
                SW_LOG_ERROR_ID( "AbilityActions.UnknownAbility", "%#: ability '%#' is not in the ability catalog", sourceName, abilityID.c_str() );
                return false;
            }
        };
    } // namespace

    SW_GAME_ACTION( AbilityApplyEffect, "ability.applyEffect", AbilityEffectActionParams, &AbilityActionsInternal::runApplyEffect );
    SW_GAME_ACTION( AbilityRemoveEffect, "ability.removeEffect", AbilityEffectRemoveParams, &AbilityActionsInternal::runRemoveEffect );
    SW_GAME_ACTION( AbilityRemoveStacks, "ability.removeStacks", AbilityStackRemoveParams, &AbilityActionsInternal::runRemoveStacks );
    SW_GAME_ACTION( AbilityGrant, "ability.grant", AbilityGrantParams, &AbilityActionsInternal::runGrant );
    SW_GAME_ACTION( AbilityActivate, "ability.activate", AbilityGrantParams, &AbilityActionsInternal::runActivate );
    SW_GAME_ACTION( HealthKill, "health.kill", HealthKillParams, &AbilityActionsInternal::runKill );

    HealthKillParams::HealthKillParams()
        : _bIgnoreInvulnerable{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool AbilityActions::validateReferences( const GameActionCall& call, const AbilityCatalog* pCatalog, string_view sourceName )
    {
        using Internal                        = AbilityActionsInternal;
        const ActionEntry* const pEntry       = call.getEntry();
        const void* const        pParams      = call.getParams();
        const bool               bEffect      = pEntry != nullptr && pEntry->_pParamsOps == &InstancedStructOps::of<AbilityEffectActionParams>();
        const bool               bRemove      = pEntry != nullptr && pEntry->_pParamsOps == &InstancedStructOps::of<AbilityEffectRemoveParams>();
        const bool               bStacks      = pEntry != nullptr && pEntry->_pParamsOps == &InstancedStructOps::of<AbilityStackRemoveParams>();
        const bool               bAbility     = pEntry != nullptr && pEntry->_pParamsOps == &InstancedStructOps::of<AbilityGrantParams>();
        const bool               bKnownAction = bEffect || bRemove || bStacks || bAbility;
        if ( bKnownAction == false || pParams == nullptr )
            return true;
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "AbilityActions.NoCatalog", "%#: '%#' needs the game's AbilityCatalog (bind it as a game service)", sourceName, pEntry->_pName );
            return false;
        }
        if ( bEffect )
        {
            // SetByCaller 이름과 값 이름은 함께 적는다 — 하나만 적으면 값이 조용히 버려지거나 실행할 때마다 실패한다.
            const AbilityEffectActionParams& effectParams = *static_cast<const AbilityEffectActionParams*>( pParams );
            if ( effectParams._setByCaller.empty() != effectParams._value.empty() )
            {
                SW_LOG_ERROR_ID( "AbilityActions.SetByCallerWithoutValue", "%#: ability.applyEffect '%#' 는 setByCaller('%#') 와 value('%#') 를 함께 적어야 한다", sourceName, effectParams._effect.c_str(),
                                 effectParams._setByCaller.c_str(), effectParams._value.c_str() );
                return false;
            }
            return Internal::validateEffect( *pCatalog, effectParams._effect.key(), sourceName );
        }
        if ( bRemove )
            return Internal::validateEffect( *pCatalog, static_cast<const AbilityEffectRemoveParams*>( pParams )->_effect.key(), sourceName );
        if ( bStacks )
            return Internal::validateEffect( *pCatalog, static_cast<const AbilityStackRemoveParams*>( pParams )->_effect.key(), sourceName );
        return Internal::validateAbility( *pCatalog, static_cast<const AbilityGrantParams*>( pParams )->_ability.key(), sourceName );
    }
} // namespace sw

#include "AbilityActions.cpp.gen.inl"
