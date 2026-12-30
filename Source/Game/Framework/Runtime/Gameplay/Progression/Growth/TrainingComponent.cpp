#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/TrainingComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    /** @brief `training.start` 액션의 칸입니다. */
    REFLECT()
    struct TrainingStartParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Drill id" )
        hashed_string _drill{};
    };

    namespace
    {
        const StatefulComponentAutoRegister<TrainingComponent> s_trainingStateRegistration{ "TrainingComponent" };

        struct TrainingComponentInternal
        {
            static ActionResult runStart( ActionContext& context, const TrainingStartParams& params )
            {
                GameObject* const        pTarget   = context._world.find<ActionTargetContextKey>();
                TrainingComponent* const pTraining = pTarget != nullptr ? pTarget->getComponent<TrainingComponent>() : nullptr;
                return pTraining != nullptr && pTraining->start( params._drill ) == TrainingResult::Started ? ActionResult::Succeeded : ActionResult::Failed;
            }
        };
    } // namespace

    SW_GAME_ACTION( TrainingStart, "training.start", TrainingStartParams, &TrainingComponentInternal::runStart );

    TrainingDummyComponent::TrainingDummyComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TrainingDummyComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr )
        {
            SW_LOG_ERROR_ID( "TrainingDummyComponent.NoAbilitySystem", "Training dummy '%#': no AbilitySystemComponent, nothing is measured", getOwnerName().c_str() );
            return;
        }
        _healthSubscription = pAbility->events().registerAttributeChanged( pAbility->getHealthAttribute(),
                                                                           SW_DELEGATE_METHOD( AbilitySystemComponent::AttributeChangedDelegate, &TrainingDummyComponent::onHealthChanged, this ) );
    }

    void TrainingDummyComponent::onEndPlay()
    {
        _healthSubscription = Subscription{};
        Component::onEndPlay();
    }

    void TrainingDummyComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _sinceHit += context.getDeltaTime().count();
        if ( _sinceHit > _comboWindow.toSecondsFloat32() )
            _record._combo = 0;

        AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr )
            return;
        // 연습 표적은 죽지 않게 틱마다 되채운다. shortcut: 한 대가 최대 체력보다 크면 쓰러진다, 데이터의 최대 체력을 크게 둔다
        const optional<float32> health    = pAbility->attributes().findBaseValue( pAbility->getHealthAttribute() );
        const optional<float32> maxHealth = pAbility->getAttributeValue( pAbility->getMaxHealthAttribute() );
        const bool              bHurt     = health.has_value() && maxHealth.has_value() && *health < *maxHealth;
        if ( bHurt )
            (void)pAbility->setAttributeBaseValue( pAbility->getHealthAttribute(), *maxHealth );
    }

    bool TrainingDummyComponent::resetRecord()
    {
        _record   = Record{};
        _sinceHit = 0.0f;
        return true;
    }

    bool TrainingDummyComponent::strike( float32 amount )
    {
        AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr || amount <= 0.0f )
            return false;
        const optional<float32> health = pAbility->attributes().findBaseValue( pAbility->getHealthAttribute() );
        return health.has_value() && pAbility->setAttributeBaseValue( pAbility->getHealthAttribute(), *health - amount );
    }

    void TrainingDummyComponent::onHealthChanged( const AttributeChangeData& change )
    {
        const float32 damage = change._oldValue - change._newValue;
        if ( damage <= 0.0f )
            return; // 되채움
        const bool bFirst   = _record._hitCount == 0;
        const bool bChained = bFirst == false && _sinceHit <= _comboWindow.toSecondsFloat32();
        if ( bFirst == false )
            _record._span += _sinceHit;
        _record._combo     = bChained ? _record._combo + 1 : 1;
        _record._bestCombo = MathUtil::max( _record._bestCombo, _record._combo );
        _record._damage += damage;
        ++_record._hitCount;
        _sinceHit = 0.0f;
    }

    TrainingComponent::TrainingComponent( GameObject& owner )
        : Component{ owner }
        , _bRepeat{ SW_FALSE }
        , _bLastPassed{ SW_FALSE }
    {
    }

    void TrainingComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }

    void TrainingComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        EventDispatcherSubsystem* const pDispatcher = GameInstanceSubsystem::findSubsystem<EventDispatcherSubsystem>();
        if ( pDispatcher != nullptr )
            _saveLoadedSubscription = pDispatcher->subscribe<SaveGameLoadedEvent, &TrainingComponent::onSaveGameLoaded>( GameEventUtil::getChannel(), this );
    }

    void TrainingComponent::onEndPlay()
    {
        _saveLoadedSubscription = Subscription{};
        Component::onEndPlay();
    }

    void TrainingComponent::onSaveGameLoaded( const SaveGameLoadedEvent& event )
    {
        if ( event._bSuccess && event._awayTime > Duration::zero() )
            advanceOffline( event._awayTime );
    }

    void TrainingComponent::advanceOffline( Duration away )
    {
        const int32 completedBefore = _completedCount;
        float32     remaining       = MathUtil::max( 0.0f, MathUtil::min( away.toSecondsFloat32(), _offlineCap.toSecondsFloat32() ) );
        while ( remaining > 0.0f && isTraining() )
        {
            const TrainingDrillDef* const pDrill = findDrill( _drill );
            // 시험은 표적 기록이 필요하고, 길이 0 과정은 시간을 쓰지 않아 반복이 끝나지 않는다
            if ( pDrill == nullptr )
                break;
            const bool bTrial = pDrill->_trialDummy.empty() == false;
            if ( bTrial || pDrill->_duration <= Duration::zero() )
                break;
            const float32 left = MathUtil::max( 0.0f, pDrill->_duration.toSecondsFloat32() - _elapsed );
            if ( remaining < left )
            {
                _elapsed += remaining;
                remaining = 0.0f;
                break;
            }
            remaining -= left;
            _elapsed = pDrill->_duration.toSecondsFloat32();
            finishDrill();
        }
        if ( isTraining() == false )
            _fatigue = MathUtil::max( 0.0f, _fatigue - _recoveryPerSecond * remaining );
        _offlineCompletedCount = _completedCount - completedBefore;
    }

    bool TrainingComponent::simulateAway( float32 seconds )
    {
        if ( seconds <= 0.0f )
            return false;
        advanceOffline( Duration::fromSeconds( seconds ) );
        return true;
    }

    bool TrainingComponent::isSparringWith( const hashed_string& objectName ) const
    {
        const TrainingDrillDef* const pDrill = isTraining() ? findDrill( _drill ) : nullptr;
        return pDrill != nullptr && pDrill->_trialDummy == objectName;
    }

    bool TrainingComponent::receiveSparHit( float32 damage )
    {
        if ( isTraining() == false || damage <= 0.0f )
            return false;
        ++_sparHits;
        AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr )
            return true;
        const optional<float32> health = pAbility->attributes().findBaseValue( pAbility->getHealthAttribute() );
        if ( health.has_value() )
            (void)pAbility->setAttributeBaseValue( pAbility->getHealthAttribute(), MathUtil::max( 1.0f, *health - damage ) ); // 연습이라 쓰러지지 않는다
        return true;
    }

    float32 TrainingComponent::computeRemainingSeconds() const
    {
        const TrainingDrillDef* const pDrill = isTraining() ? findDrill( _drill ) : nullptr;
        return pDrill != nullptr ? MathUtil::max( 0.0f, pDrill->_duration.toSecondsFloat32() - _elapsed ) : 0.0f;
    }

    void TrainingComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const float32 deltaTime = context.getDeltaTime().count();
        if ( isTraining() == false )
        {
            _fatigue = MathUtil::max( 0.0f, _fatigue - _recoveryPerSecond * deltaTime );
            return;
        }
        const TrainingDrillDef* const pDrill = findDrill( _drill );
        if ( pDrill == nullptr )
        {
            _drill = hashed_string{}; // 씬 데이터에서 과정이 빠졌다
            return;
        }
        _elapsed += deltaTime;
        if ( _elapsed < pDrill->_duration.toSecondsFloat32() )
            return;
        // 시험 표적 · 지갑은 남의 오브젝트라 틱 뒤에 끝낸다(틱은 자기 오브젝트만 읽고 쓴다)
        findManager()->executeOrDeferPostTickOnComponent( *this, []( TrainingComponent& self )
        { self.finishDrill(); } );
    }

    void TrainingComponent::finishDrill()
    {
        const TrainingDrillDef* const pDrill = findDrill( _drill );
        if ( pDrill == nullptr || _elapsed < pDrill->_duration.toSecondsFloat32() )
            return; // 그 사이에 그만뒀다
        complete( *pDrill );
        if ( _bRepeat == SW_TRUE )
            (void)start( pDrill->_id ); // 비용 · 피로가 안 되면 그대로 쉰다
    }

    TrainingResult TrainingComponent::evaluateStart( const hashed_string& drillID )
    {
        const TrainingDrillDef* const pDrill = findDrill( drillID );
        if ( pDrill == nullptr )
            return TrainingResult::UnknownDrill;
        if ( isTraining() )
            return TrainingResult::Busy;
        if ( _fatigue + static_cast<float32>( pDrill->_fatigue ) > static_cast<float32>( kMaxFatigue ) )
            return TrainingResult::Tired;
        if ( _rank < pDrill->_requiresRank )
            return TrainingResult::RankTooLow;
        if ( isTrainerNear( *pDrill ) == false )
            return TrainingResult::NoTrainer;
        if ( pDrill->_trialDummy.empty() == false && findTrialDummy( *pDrill ) == nullptr )
            return TrainingResult::NoTrialDummy;
        if ( pDrill->_cost > 0 )
        {
            const WalletComponent* const pWallet = WalletComponent::findForObject( findManager(), getOwner() );
            const bool                   bAfford = pWallet != nullptr && pWallet->getWallet().canAfford( pWallet->getCurrency(), pDrill->_cost );
            if ( bAfford == false )
                return TrainingResult::NotEnoughMoney;
        }
        return TrainingResult::Started;
    }

    TrainingResult TrainingComponent::start( const hashed_string& drillID )
    {
        const TrainingResult result = evaluateStart( drillID );
        if ( result != TrainingResult::Started )
            return result;
        const TrainingDrillDef* const pDrill = findDrill( drillID ); // 판정이 있음을 확인했다
        if ( pDrill->_cost > 0 )
        {
            WalletComponent* const pWallet = WalletComponent::findForObject( findManager(), getOwner() );
            if ( pWallet->getWallet().trySpend( pWallet->getCurrency(), pDrill->_cost ) == false )
                return TrainingResult::NotEnoughMoney;
        }
        TrainingDummyComponent* const pDummy = findTrialDummy( *pDrill );
        if ( pDummy != nullptr )
            (void)pDummy->resetRecord(); // 시험은 이 과정 동안의 기록으로 판정한다
        _drill    = pDrill->_id;
        _elapsed  = 0.0f;
        _sparHits = 0;
        return TrainingResult::Started;
    }

    bool TrainingComponent::cancel()
    {
        if ( isTraining() == false )
            return false;
        _drill   = hashed_string{};
        _elapsed = 0.0f;
        return true;
    }

    const TrainingDrillDef* TrainingComponent::findDrill( const hashed_string& drillID ) const
    {
        return VectorUtil::findBy<&TrainingDrillDef::_id>( _listDrill, drillID );
    }

    TrainingDummyComponent* TrainingComponent::findTrialDummy( const TrainingDrillDef& drill ) const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pObject  = pManager != nullptr && drill._trialDummy.empty() == false ? pManager->findGameObjectByName( drill._trialDummy ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<TrainingDummyComponent>() : nullptr;
    }

    bool TrainingComponent::isTrainerNear( const TrainingDrillDef& drill ) const
    {
        if ( drill._trainer.empty() )
            return true;
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pTrainer = pManager != nullptr ? pManager->findGameObjectByName( drill._trainer ) : nullptr;
        const SceneComponent* const    pThere   = pTrainer != nullptr ? pTrainer->getPrimarySceneComponent() : nullptr;
        const SceneComponent* const    pHere    = getOwner().getPrimarySceneComponent();
        const bool                     bPlaced  = pThere != nullptr && pHere != nullptr;
        return bPlaced && float3::getDistance( pThere->getWorldPosition(), pHere->getWorldPosition() ) <= drill._trainerRange;
    }

    void TrainingComponent::complete( const TrainingDrillDef& drill )
    {
        const TrainingDummyComponent* const pDummy  = findTrialDummy( drill );
        bool                                bPassed = true;
        if ( drill._trialDummy.empty() == false )
        {
            const bool bCombo  = pDummy != nullptr && pDummy->getRecord()._bestCombo >= drill._trialCombo;
            const bool bDamage = pDummy != nullptr && pDummy->getRecord()._damage >= drill._trialDamage;
            const bool bGuard  = drill._trialHitLimit == 0 || _sparHits <= drill._trialHitLimit;
            bPassed            = bCombo && bDamage && bGuard;
        }
        _drill       = hashed_string{};
        _elapsed     = 0.0f;
        _bLastPassed = bPassed ? SW_TRUE : SW_FALSE;
        _fatigue     = MathUtil::min( static_cast<float32>( kMaxFatigue ), _fatigue + static_cast<float32>( drill._fatigue ) );
        ++_completedCount;
        if ( bPassed == false )
            return;
        if ( drill._bPromote )
            ++_rank;
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        const bool                      bGrows  = drill._experience > 0 || drill._ability.empty() == false || drill._skill.empty() == false;
        if ( bGrows == false )
            return;
        if ( pGrowth == nullptr )
        {
            SW_LOG_ERROR_ID( "TrainingComponent.NoGrowth", "Training of '%#': drill '%#' rewards growth but there is no CharacterGrowthComponent", getOwnerName().c_str(), drill._id.c_str() );
            return;
        }
        if ( drill._experience > 0 )
            (void)pGrowth->addExperience( drill._experience ); // 오른 레벨 수는 쓰지 않는다
        if ( drill._ability.empty() == false )
            (void)pGrowth->addAbilityExperience( drill._ability, drill._abilityExperience ); // 숙련 대상이 아니면 아무것도 늘지 않는다
        if ( drill._skill.empty() == false )
            (void)pGrowth->grantSkill( drill._skill ); // 이미 익혔으면 그대로다
    }
} // namespace sw

#include "TrainingComponent.cpp.gen.inl"
