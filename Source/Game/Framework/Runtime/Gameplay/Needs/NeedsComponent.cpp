#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCondition.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"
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

        /** @brief 자율 행동이 지금까지 본 것 가운데 가장 나은 후보 (행동, 자리) 입니다. */
        struct AutonomyChoice
        {
            const NeedActionDef*  _pAction{ nullptr };
            NeedStationComponent* _pStation{ nullptr }; ///< 없으면 선 자리
            hashed_string         _montage{};
            float32               _score{ 0.0f };
            float32               _distance{ 0.0f };

            /** @brief 점수가 더 높거나, 같고 더 가까우면 이 후보로 바꿉니다. 점수 0 이하는 후보가 아니다. */
            void consider( const NeedActionDef& action, NeedStationComponent* pStation, const hashed_string& montage, float32 score, float32 distance )
            {
                const bool bBetter = score > _score || ( score >= _score && distance < _distance );
                if ( score <= 0.0f || bBetter == false )
                    return;
                _pAction  = &action;
                _pStation = pStation;
                _montage  = montage;
                _score    = score;
                _distance = distance;
            }
        };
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
            _listUnreachableStation.clear();
            if ( _busyStation.isValid() )
            {
                context.deferPostTickOnComponent( *this, []( NeedsComponent& self, GameObjectManager& manager )
                { self.leaveStation( manager ); } );
            }
            return;
        }
        if ( _bAutonomy == SW_FALSE || _needs.getLowestRatio( catalog ) >= _autonomyThreshold )
            return;
        // 자리는 남의 오브젝트라 틱 뒤에 고르고 차지한다 — 게임 스레드에서 차례로 돌아 한 슬롯을 둘이 고르지 않는다.
        context.deferPostTickOnComponent( *this, []( NeedsComponent& self, GameObjectManager& manager )
        { self.chooseAction( manager ); } );
    }

    void NeedsComponent::chooseAction( GameObjectManager& manager )
    {
        const NeedCatalog* pCatalog = findUsableCatalog();
        if ( pCatalog == nullptr )
            return;
        const SceneComponent*  pScene = findOwnerScene();
        NavMeshAgentComponent* pAgent = getOwner().getComponent<NavMeshAgentComponent>();

        ScheduleConditionContext calendar;
        GameplayContext          context;
        NeedStationComponent::fillConditionContext( getOwner(), &manager, calendar, context );

        const vector<NeedActionDef>& listAction = pCatalog->getActions();
        vector<uint8>                listServed( listAction.size(), SW_FALSE ); // 닿을 수 있는 자리가 내놓는 행동
        AutonomyChoice               choice{};
        // shortcut: 고를 때마다 자리를 모두 훑는다(고르는 캐릭터 × 자리 × 줄). 그 곱이 프레임에 만 단위를 넘으면 `SceneSpatialGridSubsystem` 층으로 좁힌다.
        for ( NeedStationComponent* pStation : manager.getComponentRegistry().getAll<NeedStationComponent>() )
        {
            const SceneComponent* pStationScene = pStation->isActiveInHierarchy() ? pStation->findOwnerScene() : nullptr;
            if ( pScene == nullptr || pStationScene == nullptr )
                continue;
            if ( VectorUtil::contains( _listUnreachableStation, pStation->getOwner().getHandle() ) )
                continue; // 다시 고르면 점수가 가장 높은 동안 그 자리만 되풀이해 고른다
            const float32 distance = float3::getHorizontalDistance( pScene->getWorldPosition(), pStationScene->getWorldPosition() );
            if ( pAgent == nullptr && distance > _stationReach )
                continue;
            const SmartObjectComponent*     pSmartObject = pStation->getOwner().getComponent<SmartObjectComponent>();
            const bool                      bFull        = pSmartObject != nullptr && pSmartObject->isClaimableBy( getOwner() ) == false;
            const vector<NeedStationOffer>& listOffer    = pStation->getOffers();
            for ( size_t index = 0; index < listOffer.size(); ++index )
            {
                const NeedStationOffer& offer = listOffer[index];
                if ( offer._materialCount > 0 || pStation->isOfferOpen( index, context ) == false )
                    continue; // 재료를 받는 줄은 자율 행동의 몫이 아니다
                const NeedActionDef* pAction = pCatalog->findAction( offer._action );
                if ( pAction == nullptr )
                    continue; // 다른 욕구 표를 쓰는 캐릭터를 위한 줄
                listServed[static_cast<size_t>( pAction - listAction.data() )] = SW_TRUE;
                if ( bFull )
                    continue;
                const float32 score = _needs.computeActionScore( *pCatalog, *pAction ) / ( 1.0f + pAction->_distanceFalloff * distance );
                choice.consider( *pAction, pStation, offer._montage, score, distance );
            }
        }
        for ( size_t index = 0; index < listAction.size(); ++index )
        {
            const NeedActionDef& action = listAction[index];
            if ( action._bStationRequired == false && listServed[index] == SW_FALSE )
                choice.consider( action, nullptr, hashed_string{}, _needs.computeActionScore( *pCatalog, action ), 0.0f );
        }
        const bool bWalks   = choice._pStation != nullptr && pAgent != nullptr;
        const bool bInstant = choice._pAction != nullptr && bWalks == false && choice._pAction->_timeUnits <= 0.0f;
        if ( bInstant )
            (void)applyAction( choice._pAction->_id );
        if ( bInstant || choice._pAction == nullptr )
        {
            _listUnreachableStation.clear();
            return;
        }
        if ( choice._pStation != nullptr )
        {
            SmartObjectComponent* pSmartObject = choice._pStation->getOwner().getComponent<SmartObjectComponent>();
            if ( pSmartObject != nullptr )
                (void)pSmartObject->claimFreeSlot( getOwner(), TagContainer{} ); // 빈 슬롯은 위에서 봤다(같은 게임 스레드 작업)
            _busyStation = choice._pStation->getOwner().getHandle();
            _busyMontage = choice._montage;
        }
        _busyAction = choice._pAction->_id;
        _busyUnits  = choice._pAction->_timeUnits;
        _bWalking   = bWalks ? SW_TRUE : SW_FALSE;
        if ( bWalks )
            walkToStation( manager );
        else
            InteractorComponent::playMontage( getOwner(), _busyMontage, LoopMode::Loop, _resumeState );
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
            // 상태를 복원해 목적지가 없어졌다. 자리는 남의 오브젝트라 틱 뒤에 본다.
            context.deferPostTickOnComponent( *this, []( NeedsComponent& self, GameObjectManager& manager )
            { self.walkToStation( manager ); } );
            return;
        }
        const bool bReached = float3::getHorizontalDistance( pScene->getWorldPosition(), pAgent->getDestination() ) <= _stationReach;
        if ( bReached == false && pAgent->getMoveStatus() == NavMoveStatus::Moving )
            return;
        pAgent->stop();
        _bWalking = SW_FALSE;
        if ( bReached )
        {
            InteractorComponent::playMontage( getOwner(), _busyMontage, LoopMode::Loop, _resumeState ); // 자기 애니메이터라 틱에서 바로 튼다
            return;
        }
        SW_LOG_WARNING_ONCE_ID( "Needs.StationUnreachable", "'%#' cannot walk to a station for '%#' - it gives the action up", getOwnerName().c_str(), _busyAction.c_str() );
        _busyAction = hashed_string{};
        _listUnreachableStation.push_back( _busyStation );
        context.deferPostTickOnComponent( *this, []( NeedsComponent& self, GameObjectManager& manager )
        { self.leaveStation( manager ); } );
    }

    void NeedsComponent::walkToStation( GameObjectManager& manager )
    {
        NavMeshAgentComponent* pAgent = getOwner().getComponent<NavMeshAgentComponent>();
        if ( _bWalking == SW_FALSE || pAgent == nullptr )
            return;
        GameObject*                 pTarget  = manager.resolveGameObject( _busyStation );
        const NeedStationComponent* pStation = pTarget != nullptr ? pTarget->getComponent<NeedStationComponent>() : nullptr;
        const SceneComponent*       pScene   = pStation != nullptr ? pStation->findOwnerScene() : nullptr;
        if ( pScene == nullptr )
        {
            _bWalking   = SW_FALSE; // 자리가 사라졌다 — 다음 틱에 다시 고른다
            _busyAction = hashed_string{};
            leaveStation( manager );
            return;
        }
        float3                      destination  = pScene->getWorldPosition();
        const SmartObjectComponent* pSmartObject = pTarget->getComponent<SmartObjectComponent>();
        const optional<int32>       slot         = pSmartObject != nullptr ? pSmartObject->findSlotOf( getOwner() ) : optional<int32>{};
        float32                     yaw{ 0.0f };
        if ( slot.has_value() )
            (void)pSmartObject->tryComputeSlotTransform( *slot, destination, yaw );
        pAgent->setDestination( destination );
    }

    void NeedsComponent::leaveStation( GameObjectManager& manager )
    {
        GameObject*           pStation     = manager.resolveGameObject( _busyStation );
        SmartObjectComponent* pSmartObject = pStation != nullptr ? pStation->getComponent<SmartObjectComponent>() : nullptr;
        if ( pSmartObject != nullptr )
            (void)pSmartObject->releaseSlot( getOwner() );
        InteractorComponent::restoreMontage( getOwner(), _resumeState );
        _busyStation = GameObjectHandle{};
        _busyMontage = hashed_string{};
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
                const ActiveEffectHandle handle  = pAbility->effects().findByID( stage._effect );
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
