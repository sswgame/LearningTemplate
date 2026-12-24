#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/SpellbookComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `spell.compose` 의 칸입니다(`spell.compose(fire, magnitude=20)`). */
    REFLECT()
    struct SpellComposeActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Ingredient id in the target's spellbook" )
        hashed_string _ingredient{};
        PROPERTY( Required, Tooltip = "Strength of the effect" )
        float32 _magnitude{ 0.0f };
        PROPERTY( Units = s, Tooltip = "How long a lasting effect stays; instant effects ignore it" )
        Duration _duration{ Duration::zero() };
    };

    /** @brief `spell.learnWord` 의 칸입니다(`spell.learnWord(fire_breath)`). */
    REFLECT()
    struct SpellLearnWordActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Shout id in the target's spellbook" )
        hashed_string _shout{};
    };

    namespace
    {
        const StatefulComponentRegistrar<SpellbookComponent> s_spellbookComponentStateRegistration{ "SpellbookComponent" };

        struct SpellbookComponentInternal
        {
            static constexpr float32 kMagnitudeExponent = 1.28f;  ///< 오블리비언의 비용 식 지수
            static constexpr float32 kCostScale         = 0.015f; ///< 기준 비용 / 10 * 0.15

            static SpellbookComponent* findTargetSpellbook( const ActionContext& context )
            {
                GameObject* const pTarget = context._world.find<ActionTargetSlot>();
                return pTarget != nullptr ? pTarget->getComponent<SpellbookComponent>() : nullptr;
            }

            static ActionResult runCompose( ActionContext& context, const SpellComposeActionParams& params )
            {
                SpellbookComponent* const pBook = findTargetSpellbook( context );
                return pBook != nullptr && pBook->compose( params._ingredient, params._magnitude, params._duration ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runLearnWord( ActionContext& context, const SpellLearnWordActionParams& params )
            {
                SpellbookComponent* const pBook = findTargetSpellbook( context );
                return pBook != nullptr && pBook->learnWord( params._shout ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runCommit( ActionContext& context, const EmptyParams& )
            {
                SpellbookComponent* const pBook = findTargetSpellbook( context );
                return pBook != nullptr && pBook->commitDraft() ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runDiscard( ActionContext& context, const EmptyParams& )
            {
                SpellbookComponent* const pBook = findTargetSpellbook( context );
                if ( pBook == nullptr )
                    return ActionResult::Failed;
                pBook->discard();
                return ActionResult::Succeeded;
            }
        };

        SW_GAME_ACTION( SpellLearnWord, "spell.learnWord", SpellLearnWordActionParams, &SpellbookComponentInternal::runLearnWord );
        SW_GAME_ACTION( SpellCompose, "spell.compose", SpellComposeActionParams, &SpellbookComponentInternal::runCompose );
        SW_GAME_ACTION( SpellCommit, "spell.commit", EmptyParams, &SpellbookComponentInternal::runCommit );
        SW_GAME_ACTION( SpellDiscard, "spell.discard", EmptyParams, &SpellbookComponentInternal::runDiscard );
    } // namespace

    SpellbookComponent::SpellbookComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( true );
    }

    void SpellbookComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        advanceShoutCooldown( context.getDeltaTime() );
        context.deferPostTickOnComponent( *this, []( SpellbookComponent& book, GameObjectManager& )
        {
            const InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
            if ( pInput == nullptr )
                return;
            if ( book._castAction.empty() == false && pInput->getInputMap().wasActionTriggered( book._castAction ) )
                (void)book.cast();
            if ( book._shoutAction.empty() == false && pInput->getInputMap().wasActionTriggered( book._shoutAction ) )
                (void)book.shout();
        } );
    }

    float32 SpellbookComponent::computeCost( float32 baseCost, float32 magnitude, Duration duration )
    {
        const float32 power = MathUtil::pow( MathUtil::max( 1.0f, magnitude ), SpellbookComponentInternal::kMagnitudeExponent );
        return baseCost * power * MathUtil::max( 1.0f, duration.toSecondsFloat32() ) * SpellbookComponentInternal::kCostScale;
    }

    const SpellIngredient* SpellbookComponent::findIngredient( const hashed_string& ingredientID ) const
    {
        return VectorUtil::findBy<&SpellIngredient::_id>( _listIngredient, ingredientID );
    }

    bool SpellbookComponent::compose( const hashed_string& ingredientID, float32 magnitude, Duration duration )
    {
        const bool bRoom     = static_cast<int32>( _listDraft.size() ) < _maxParts;
        const bool bNew      = VectorUtil::findBy<&SpellPart::_ingredient>( _listDraft, ingredientID ) == nullptr;
        const bool bUsable   = findIngredient( ingredientID ) != nullptr && magnitude > 0.0f && duration >= Duration::zero();
        const bool bAccepted = bRoom && bNew && bUsable;
        if ( bAccepted == false )
            return false;
        SpellPart part;
        part._ingredient = ingredientID;
        part._magnitude  = magnitude;
        part._duration   = duration;
        _listDraft.push_back( part );
        return true;
    }

    bool SpellbookComponent::commitDraft()
    {
        if ( _listDraft.empty() )
            return false;
        _listSpell = std::move( _listDraft );
        _listDraft.clear();
        return true;
    }

    float32 SpellbookComponent::getSpellCost() const
    {
        float32 cost = 0.0f;
        for ( const SpellPart& part : _listSpell )
        {
            const SpellIngredient* const pIngredient = findIngredient( part._ingredient );
            if ( pIngredient != nullptr )
                cost += computeCost( pIngredient->_baseCost, part._magnitude, part._duration );
        }
        return cost;
    }

    AbilitySystemComponent* SpellbookComponent::findNearestOther() const
    {
        const GameObjectManager* const pManager = getOwner().getManager();
        const SceneComponent* const    pSelf    = getOwner().getPrimarySceneComponent();
        if ( pManager == nullptr || pSelf == nullptr )
            return nullptr;
        AbilitySystemComponent* pNearest = nullptr;
        float32                 distance = _range;
        for ( AbilitySystemComponent* pAbility : pManager->getComponentRegistry().getAll<AbilitySystemComponent>() )
        {
            const SceneComponent* const pScene = pAbility->getOwner().getPrimarySceneComponent();
            if ( &pAbility->getOwner() == &getOwner() || pScene == nullptr )
                continue;
            const float32 candidate = float3::getDistance( pSelf->getWorldPosition(), pScene->getWorldPosition() );
            if ( candidate > distance )
                continue;
            pNearest = pAbility;
            distance = candidate;
        }
        return pNearest;
    }

    bool SpellbookComponent::cast()
    {
        AbilitySystemComponent* const pCaster = getOwner().getComponent<AbilitySystemComponent>();
        if ( pCaster == nullptr || _listSpell.empty() )
            return false;
        const float32           cost = getSpellCost();
        const optional<float32> mana = pCaster->getAttributeValue( _manaAttribute );
        if ( mana.has_value() == false || *mana < cost )
            return false;

        // 마나를 내기 전에 모든 효과의 스펙과 상대를 먼저 정한다. 하나라도 안 되면 아무것도 쓰지 않는다.
        vector<AbilityEffectSpec>       listSpec;
        vector<AbilitySystemComponent*> listTarget;
        for ( const SpellPart& part : _listSpell )
        {
            const SpellIngredient* const pIngredient = findIngredient( part._ingredient );
            AbilitySystemComponent*      pTarget     = nullptr;
            if ( pIngredient != nullptr )
                pTarget = pIngredient->_bOnOther ? findNearestOther() : pCaster;
            if ( pTarget == nullptr )
                return false;
            AbilityEffectSpec spec = pCaster->makeOutgoingSpecByID( pIngredient->_effect );
            if ( spec.isValid() == false )
                return false;
            spec.setSetByCallerMagnitude( pIngredient->_setByCaller, pIngredient->_valueBase + part._magnitude * pIngredient->_valueScale );
            spec._durationOverride = part._duration;
            listSpec.push_back( std::move( spec ) );
            listTarget.push_back( pTarget );
        }

        AbilityEffectSpec costSpec = pCaster->makeOutgoingSpecByID( _manaCostEffect );
        if ( costSpec.isValid() == false )
            return false;
        costSpec.setSetByCallerMagnitude( hashed_string( "Data.Mana" ), -cost );
        (void)pCaster->applyGameplayEffectSpecToTarget( costSpec, pCaster );
        for ( size_t index = 0; index < listSpec.size(); ++index )
        {
            (void)pCaster->applyGameplayEffectSpecToTarget( listSpec[index], listTarget[index] );
        }
        return true;
    }

    int32 SpellbookComponent::countWords( const hashed_string& shoutID ) const
    {
        return ContainerUtil::countIf( _listLearnedWord, [&shoutID]( const hashed_string& learned )
        { return learned == shoutID; } );
    }

    bool SpellbookComponent::learnWord( const hashed_string& shoutID )
    {
        const SpellShout* const pShout = VectorUtil::findBy<&SpellShout::_id>( _listShout, shoutID );
        if ( pShout == nullptr || countWords( shoutID ) >= static_cast<int32>( pShout->_listWord.size() ) )
            return false;
        _listLearnedWord.push_back( shoutID );
        _chosenShout = shoutID;
        return true;
    }

    bool SpellbookComponent::shout()
    {
        AbilitySystemComponent* const pCaster = getOwner().getComponent<AbilitySystemComponent>();
        const SpellShout* const       pShout  = VectorUtil::findBy<&SpellShout::_id>( _listShout, _chosenShout );
        const int32                   count   = countWords( _chosenShout );
        const bool                    bKnown  = pCaster != nullptr && pShout != nullptr && count > 0;
        if ( bKnown == false || isShoutResting() )
            return false;
        // 저장된 단어 수가 데이터보다 많으면(패치로 줄었다) 마지막 단어다.
        const int32                   wordCount = static_cast<int32>( pShout->_listWord.size() );
        const SpellShoutWord&         word      = pShout->_listWord[static_cast<size_t>( MathUtil::min( count, wordCount ) - 1 )];
        AbilitySystemComponent* const pTarget   = pShout->_bOnOther ? findNearestOther() : pCaster;
        AbilityEffectSpec             spec      = pCaster->makeOutgoingSpecByID( word._effect );
        if ( pTarget == nullptr || spec.isValid() == false )
            return false;
        spec.setSetByCallerMagnitude( word._setByCaller, word._value );
        spec._durationOverride = word._duration;
        (void)pCaster->applyGameplayEffectSpecToTarget( spec, pTarget );
        _shoutCooldown.start( word._cooldown );
        return true;
    }

    void SpellbookComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }
} // namespace sw

#include "SpellbookComponent.cpp.gen.inl"
