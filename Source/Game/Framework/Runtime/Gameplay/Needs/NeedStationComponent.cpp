#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedStationComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCondition.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"

namespace sw
{
    void NeedStationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        compileConditions();
        _usedSubscription = InteractableComponent::registerCompleted<&NeedStationComponent::handleUsed>( *this );
    }

    void NeedStationComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        compileConditions();
    }

    void NeedStationComponent::compileConditions()
    {
        const ConditionNameResolver names = GameFlags::makeNameResolver();
        _listCondition.clear();
        for ( const NeedStationOffer& offer : _listOffer )
        {
            // 틀린 글은 `compile` 이 까닭을 남기고 빈 식을 둔다 — `isOfferOpen` 이 그 줄을 닫는다.
            (void)ConditionExpr::compile( offer._when, getOwnerName().c_str(), _listCondition.emplace_back(), names );
        }
    }

    bool NeedStationComponent::isOfferOpen( size_t index, const GameplayContext& context ) const
    {
        if ( _listOffer[index]._when.empty() )
            return true;
        return index < _listCondition.size() && _listCondition[index].isEmpty() == false && _listCondition[index].evaluate( context );
    }

    void NeedStationComponent::fillConditionContext( const GameObject& user, const GameObjectManager* pManager, ScheduleConditionContext& outCalendar, GameplayContext& outContext )
    {
        const GameStateComponent* const pState = GameStateComponent::findOpen( pManager );
        if ( pState == nullptr )
        {
            outContext.set<SubjectTagsSlot>( &user.getTags() ); // 시계가 없는 씬의 시각 조건은 "모름"(거짓)이다
            return;
        }
        outCalendar.fillFromWorld( pState->getClock(), pState->getWeather() );
        outCalendar._pFlags   = &pState->getFlags();
        outCalendar._pNPCTags = &user.getTags();
        outCalendar.fillGameplayContext( outContext );
    }

    bool NeedStationComponent::applyTo( GameObject& target )
    {
        NeedsComponent* pNeeds = target.getComponent<NeedsComponent>();
        if ( pNeeds == nullptr )
        {
            SW_LOG_WARNING_ID( "NeedStation.NoNeeds", "'%#' 는 욕구가 없어 '%#' 를 쓸 수 없다", target.getName().c_str(), getOwnerName().c_str() );
            return false;
        }
        ScheduleConditionContext calendar;
        GameplayContext          context;
        fillConditionContext( target, findManager(), calendar, context );
        for ( size_t index = 0; index < _listOffer.size(); ++index )
        {
            if ( isOfferOpen( index, context ) == false )
                continue;
            const NeedStationOffer& offer = _listOffer[index];
            if ( InventoryComponent::payFromUser( target, offer._material, offer._materialCount ) == false )
            {
                SW_LOG_WARNING_ID( "NeedStation.NoMaterial", "'%#' cannot use '%#': it needs %# x%# in its bag", target.getName().c_str(), getOwnerName().c_str(), offer._material.c_str(), offer._materialCount );
                return false;
            }
            return pNeeds->applyAction( offer._action );
        }
        SW_LOG_WARNING_ID( "NeedStation.NoOffer", "'%#' 가 지금 '%#' 에 내놓는 행동이 없다", getOwnerName().c_str(), target.getName().c_str() );
        return false;
    }

    void NeedStationComponent::handleUsed( const GameObject& user )
    {
        GameObjectManager* pManager = findMutableManager();
        GameObject*        pUser    = pManager != nullptr ? pManager->resolveGameObject( user.getHandle() ) : nullptr;
        if ( pUser != nullptr )
            (void)applyTo( *pUser );
    }
} // namespace sw
