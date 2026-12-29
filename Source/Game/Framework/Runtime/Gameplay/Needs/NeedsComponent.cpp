#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"

#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedStationComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 콘텐츠 규칙 `survival.needs` 가 0 이면 욕구 수치가 흐르지 않습니다. */
        bool isDecayOn( const GameObject& owner )
        {
            static const hashed_string s_needsRule( "survival.needs" );
            return ContentRulesComponent::isRuleOn( owner.getManager(), s_needsRule );
        }
    } // namespace

    NeedsComponent::NeedsComponent( GameObject& owner )
        : Component{ owner }
        , _pCatalog{}
    {
    }

    void NeedsComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _pCatalog == nullptr )
            _pCatalog = _catalog.load();
        const NeedCatalog* pCatalog = _pCatalog.get();
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "Needs.NoCatalog", "'%#' 의 NeedsComponent 에 욕구 표가 없다", getOwnerName().c_str() );
            return;
        }
        if ( _needs._listValue.empty() )
            _needs.reset( *pCatalog );
        else if ( _needs.isMatching( *pCatalog ) == false )
            SW_LOG_ERROR_ID( "Needs.StateMismatch", "'%#' 의 저장된 욕구 값이 표와 맞지 않는다", getOwnerName().c_str() );
    }

    void NeedsComponent::setCatalog( SharedAssetRef<NeedCatalog> pCatalog )
    {
        _pCatalog = std::move( pCatalog );
        if ( _pCatalog != nullptr )
            _needs.reset( *_pCatalog );
    }

    const NeedCatalog* NeedsComponent::findUsableCatalog() const
    {
        const NeedCatalog* pCatalog = _pCatalog.get();
        return pCatalog != nullptr && _needs.isMatching( *pCatalog ) ? pCatalog : nullptr; // 맞지 않는 까닭은 `onBeginPlay` 가 알렸다
    }

    void NeedsComponent::setEnvironment( const hashed_string& name, float32 value )
    {
        NeedInput input{};
        input._name  = name;
        input._value = value;
        VectorUtil::upsertBy<&NeedInput::_name>( _listEnvironment, input );
    }

    bool NeedsComponent::applyAction( const hashed_string& actionID, float32 age )
    {
        const NeedCatalog* pCatalog = findUsableCatalog();
        if ( pCatalog == nullptr || _needs.applyAction( *pCatalog, actionID, 1.0f, age ) == false )
        {
            SW_LOG_ERROR_ID( "Needs.ActionFailed", "'%#' 가 욕구 행동 '%#' 를 하지 못했다(표가 없거나 없는 행동)", getOwnerName().c_str(), actionID.c_str() );
            return false;
        }
        ++_actionCount;
        return true;
    }

    void NeedsComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const NeedCatalog* pCatalog = findUsableCatalog();
        const float32      seconds  = context.getDeltaTime().count();
        const bool         bIdle    = pCatalog == nullptr || seconds <= 0.0f;
        if ( bIdle || isDecayOn( getOwner() ) == false )
            return;
        NeedSet::Environment environment{};
        environment._listInput = _listEnvironment;
        const float32 units    = seconds / _secondsPerUnit;
        _needs.advance( *pCatalog, units, environment );
        updateAutonomy( *pCatalog, units, context );
        refreshStageEffects( *pCatalog );
        applyBodyChannels( *pCatalog, &context );
    }

    void NeedsComponent::updateAutonomy( const NeedCatalog& catalog, float32 units, TickContext& context )
    {
        if ( _bWalking == SW_TRUE )
        {
            updateWalk( context );
            return;
        }
        if ( _busyAction.empty() == false )
        {
            _busyUnits -= units;
            if ( _busyUnits > 0.0f )
                return;
            (void)applyAction( _busyAction );
            _busyAction = hashed_string{};
            return;
        }
        if ( _bAutonomy == SW_FALSE || _needs.getLowestRatio( catalog ) >= _autonomyThreshold )
            return;
        const NeedActionDef* pAction = _needs.findBestAction( catalog );
        if ( pAction == nullptr )
            return;
        const bool bWalks = getOwner().getComponent<NavMeshAgentComponent>() != nullptr;
        if ( bWalks == false && pAction->_timeUnits <= 0.0f )
        {
            (void)applyAction( pAction->_id );
            return;
        }
        _busyAction = pAction->_id;
        _busyUnits  = pAction->_timeUnits;
        _bWalking   = bWalks ? SW_TRUE : SW_FALSE;
    }

    void NeedsComponent::updateWalk( TickContext& context )
    {
        NavMeshAgentComponent* pAgent = getOwner().getComponent<NavMeshAgentComponent>();
        const SceneComponent*  pScene = findOwnerScene();
        if ( pAgent == nullptr || pScene == nullptr )
        {
            _bWalking = SW_FALSE; // 걸을 몸이 없어졌다 — 선 자리에서 한다
            return;
        }
        if ( pAgent->hasDestination() == false )
        {
            // 자리는 남의 오브젝트라 틱 뒤에 고른다.
            context.deferPostTickOnComponent( *this, []( NeedsComponent& self, GameObjectManager& manager )
            { self.walkToStation( manager ); } );
            return;
        }
        const bool bReached = float3::getHorizontalDistance( pScene->getWorldPosition(), pAgent->getDestination() ) <= _stationReach;
        if ( bReached == false && pAgent->getMoveStatus() == NavMoveStatus::Moving )
            return;
        pAgent->stop();
        _bWalking = SW_FALSE;
        if ( bReached == false )
        {
            SW_LOG_WARNING_ONCE_ID( "Needs.StationUnreachable", "'%#' cannot walk to a station for '%#' - it gives the action up", getOwnerName().c_str(), _busyAction.c_str() );
            _busyAction = hashed_string{};
        }
    }

    void NeedsComponent::walkToStation( const GameObjectManager& manager )
    {
        NavMeshAgentComponent* pAgent  = getOwner().getComponent<NavMeshAgentComponent>();
        const SceneComponent*  pScene  = findOwnerScene();
        const bool             bNoBody = pAgent == nullptr || pScene == nullptr;
        if ( _bWalking == SW_FALSE || bNoBody )
            return;
        const SceneComponent* pNearest = nullptr;
        float32               nearest  = 0.0f;
        for ( const NeedStationComponent* pStation : manager.getComponentRegistry().getAll<NeedStationComponent>() )
        {
            const SceneComponent* pStationScene = pStation->canServeAutonomy( _busyAction ) ? pStation->findOwnerScene() : nullptr;
            if ( pStationScene == nullptr )
                continue;
            const float32 distance = float3::getHorizontalDistance( pScene->getWorldPosition(), pStationScene->getWorldPosition() );
            if ( pNearest == nullptr || distance < nearest )
            {
                pNearest = pStationScene;
                nearest  = distance;
            }
        }
        if ( pNearest == nullptr )
            _bWalking = SW_FALSE; // 자리가 없는 행동(가방의 음식)은 선 자리에서 한다
        else
            pAgent->setDestination( pNearest->getWorldPosition() );
    }

    bool NeedsComponent::setNeedRatio( const hashed_string& needID, float32 ratio )
    {
        const NeedCatalog* pCatalog = findUsableCatalog();
        const NeedDef*     pDef     = pCatalog != nullptr ? pCatalog->findNeed( needID ) : nullptr;
        if ( pDef == nullptr )
            return false;
        _needs.setValue( *pCatalog, needID, pDef->_max * ratio );
        applyBodyChannels( *pCatalog, nullptr );
        return true;
    }

    void NeedsComponent::applyBodyChannels( const NeedCatalog& catalog, TickContext* pContext )
    {
        if ( catalog.getBodyChannels().empty() )
            return;
        CharacterAppearanceComponent* pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        if ( pAppearance == nullptr )
            return;
        for ( const NeedBodyChannelDef& channel : catalog.getBodyChannels() )
        {
            pAppearance->setRuntimeBodyChannel( channel._channel, channel.computeValue( _needs.getRatio( catalog, channel._need ) ), pContext );
        }
    }

    void NeedsComponent::catchUpTime( GameSeconds away )
    {
        if ( _bCatchUp == SW_FALSE || isDecayOn( getOwner() ) == false )
            return;
        if ( _pCatalog == nullptr )
            _pCatalog = _catalog.load(); // 다시 지은 셀은 `onBeginPlay` 앞이다
        const NeedCatalog* pCatalog = findUsableCatalog();
        if ( pCatalog == nullptr )
            return; // 까닭은 `onBeginPlay` 가 알린다
        NeedSet::Environment environment{};
        environment._listInput = _listEnvironment;
        _needs.advance( *pCatalog, away.count() / _secondsPerUnit, environment );
    }

    void NeedsComponent::refreshStageEffects( const NeedCatalog& catalog )
    {
        AbilitySystemComponent* pAbility = getOwner().getComponent<AbilitySystemComponent>();
        const AbilityCatalog*   pEffects = pAbility != nullptr ? pAbility->findCatalog() : nullptr;
        if ( pEffects == nullptr )
            return; // 어빌리티가 없는 캐릭터는 값 · 배율만 쓴다
        if ( _pCheckedEffects != pEffects )
        {
            _pCheckedEffects = pEffects; // 걸지 못하는 이펙트는 표를 처음 만났을 때 한 번 알린다
            for ( const NeedDef& need : catalog.getNeeds() )
            {
                for ( const NeedLevelDef& stage : need._listStage )
                {
                    const shared_ptr<const AbilityEffectDef> pDef      = stage._effect.empty() ? nullptr : pEffects->findEffect( stage._effect );
                    const bool                               bUnusable = stage._effect.empty() == false && ( pDef == nullptr || pDef->_durationPolicy != EffectDurationPolicy::Infinite );
                    if ( bUnusable )
                        SW_LOG_ERROR_ID( "Needs.BadStageEffect", "욕구 단계 '%#' 의 이펙트 '%#' 가 없거나 Infinite 가 아니다", stage._id.c_str(), stage._effect.c_str() );
                }
            }
        }
        vector<hashed_string> listWanted;
        for ( const NeedDef& need : catalog.getNeeds() )
        {
            const NeedLevelDef* pStage = _needs.findStage( catalog, need._id );
            if ( pStage != nullptr && pStage->_effect.empty() == false )
                listWanted.push_back( pStage->_effect );
        }
        for ( const NeedDef& need : catalog.getNeeds() )
        {
            for ( const NeedLevelDef& stage : need._listStage )
            {
                if ( stage._effect.empty() )
                    continue;
                const ActiveEffectHandle handle  = pAbility->findActiveEffectByID( stage._effect );
                const bool               bWanted = VectorUtil::contains( listWanted, stage._effect );
                if ( bWanted && handle.isValid() == false )
                {
                    const shared_ptr<const AbilityEffectDef> pDef = pEffects->findEffect( stage._effect );
                    if ( pDef != nullptr && pDef->_durationPolicy == EffectDurationPolicy::Infinite )
                        (void)pAbility->applyEffectSpecToSelf( pAbility->makeOutgoingSpec( pDef ) ); // 대상 태그에 막히면 걸지 않는다
                }
                else if ( bWanted == false && handle.isValid() )
                {
                    (void)pAbility->removeActiveEffect( handle );
                }
            }
        }
    }

    float32 NeedsComponent::computeModifier( const hashed_string& name ) const
    {
        const NeedCatalog* pCatalog = findUsableCatalog();
        return pCatalog != nullptr ? _needs.computeModifier( *pCatalog, name ) : 1.0f;
    }

    MovementConstraint NeedsComponent::getMovementConstraint() const
    {
        static const hashed_string s_moveSpeed( "moveSpeed" );
        MovementConstraint         constraint{};
        constraint._speedScale = computeModifier( s_moveSpeed );
        return constraint;
    }

    float32 NeedsComponent::getRatio( const hashed_string& needID ) const
    {
        const NeedCatalog* pCatalog = findUsableCatalog();
        return pCatalog != nullptr && _needs.find( needID ) != nullptr ? _needs.getRatio( *pCatalog, needID ) : 1.0f;
    }

    float32 NeedsComponent::getLowestRatio() const
    {
        const NeedCatalog* pCatalog = findUsableCatalog();
        return pCatalog != nullptr ? _needs.getLowestRatio( *pCatalog ) : 1.0f;
    }
} // namespace sw
