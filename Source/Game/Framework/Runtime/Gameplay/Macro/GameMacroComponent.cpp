#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/QuickSlot/QuickSlotComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<GameMacroComponent> s_skillMacroStateRegistration{ "GameMacroComponent" };

        /** @brief 매크로 조건 · 행동을 같은 오브젝트의 어빌리티 시스템과 퀵슬롯에 잇습니다. */
        class GameMacroSink : public IGameMacroActionSink
        {
        public:
            GameMacroSink( GameObject& owner, const optional<float32>& targetDistance )
                : _owner{ owner }
                , _targetDistance{ targetDistance }
            {
            }

            optional<float32> getHealthRatio() const override
            {
                const AbilitySystemComponent* const pAbility = _owner.getComponent<AbilitySystemComponent>();
                if ( pAbility == nullptr )
                    return nullopt;
                const HealthReading reading = pAbility->getHealthReading();
                const bool          bRead   = reading._bHasHealth == SW_TRUE && reading._maxHealth > 0.0f;
                if ( bRead == false )
                    return nullopt;
                return reading._health / reading._maxHealth;
            }

            optional<float32> getAttribute( const hashed_string& attribute ) const override
            {
                const AbilitySystemComponent* const pAbility = _owner.getComponent<AbilitySystemComponent>();
                if ( pAbility == nullptr )
                    return nullopt;
                return pAbility->getAttributeValue( attribute );
            }

            optional<float32> getTargetDistance() const override { return _targetDistance; }

            bool canPerform( const QuickSlotEntry& action ) const override
            {
                const QuickSlotComponent* const pQuickSlot = _owner.getComponent<QuickSlotComponent>();
                return pQuickSlot != nullptr && pQuickSlot->canUseEntry( action );
            }

            bool perform( const QuickSlotEntry& action ) override
            {
                QuickSlotComponent* const pQuickSlot = _owner.getComponent<QuickSlotComponent>();
                return pQuickSlot != nullptr && pQuickSlot->useEntry( action ) == QuickSlotResult::Ok;
            }

        private:
            GameObject&       _owner;
            optional<float32> _targetDistance;
        };
    } // namespace

    GameMacroComponent::GameMacroComponent( GameObject& owner )
        : Component{ owner }
        , _bHasTarget{ SW_FALSE }
        , _pendingSeconds{ 0.0f }
        , _weakRefSource{}
    {
        setCanEverTick( true );
    }

    GameMacroComponent::~GameMacroComponent() = default;

    void GameMacroComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _listMacro.empty() == false )
            return;
        for ( const GameMacro& macro : _listDefault )
        {
            if ( store( macro ) == false )
                SW_LOG_ERROR_ID( "GameMacro.InvalidDefault", "GameMacroComponent on '%#': default macro '%#' breaks the policy", getOwner().getName().c_str(), macro._name.c_str() );
        }
    }

    void GameMacroComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _runner.isRunning() == false )
            return;
        _pendingSeconds = context.getDeltaTime().count();
        // 어빌리티 발동 · 인벤토리 명령은 게임 스레드에서 낸다.
        context.deferPostTickOnComponent( *this, []( GameMacroComponent& component )
        { component.runPendingStep(); } );
    }

    void GameMacroComponent::runPendingStep()
    {
        const GameMacro* const pMacro = findMacro( _runner._running );
        if ( pMacro == nullptr )
        {
            _runner.stop();
            return;
        }
        GameMacroSink sink{ getOwner(), _bHasTarget == SW_TRUE ? optional<float32>{ _targetDistance } : nullopt };
        _runner.advance( GameSeconds{ _pendingSeconds }, *pMacro, _policy, sink );
    }

    void GameMacroComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }

    const GameMacro* GameMacroComponent::findMacro( const hashed_string& name ) const
    {
        for ( const GameMacro& macro : _listMacro )
        {
            if ( macro._name == name )
                return &macro;
        }
        return nullptr;
    }

    bool GameMacroComponent::run( const hashed_string& name )
    {
        if ( _runner._running == name )
        {
            _runner.stop();
            return true;
        }
        const optional<int32> allowed    = ContentRulesComponent::readRule( getOwner().getManager(), hashed_string( kAllowedOption ) );
        const bool            bForbidden = _policy._bAllowed == false || ( allowed.has_value() && *allowed == 0 );
        if ( bForbidden || findMacro( name ) == nullptr )
            return false;
        _runner.start( name );
        return true;
    }

    bool GameMacroComponent::importText( const string& text )
    {
        const optional<GameMacro> macro = GameMacro::fromText( text );
        return macro.has_value() && store( *macro );
    }

    bool GameMacroComponent::store( const GameMacro& macro )
    {
        if ( macro.isValid( _policy ) == false )
            return false;
        GameMacro* const pExisting = editMacro( macro._name );
        if ( pExisting != nullptr )
        {
            *pExisting = macro;
            return true;
        }
        if ( static_cast<int32>( _listMacro.size() ) >= _policy._maxMacros )
            return false;
        _listMacro.push_back( macro );
        return true;
    }

    GameMacro* GameMacroComponent::editMacro( const hashed_string& name )
    {
        for ( GameMacro& macro : _listMacro )
        {
            if ( macro._name != name )
                continue;
            if ( _runner._running == name || _runner._paused == name )
                _runner.stop();
            return &macro;
        }
        return nullptr;
    }

    void GameMacroComponent::replaceAbility( const hashed_string& fromID, const hashed_string& toID )
    {
        for ( GameMacro& macro : _listMacro )
        {
            for ( GameMacroStep& step : macro._listStep )
            {
                if ( step._action._kind == QuickSlotKind::Ability && step._action._entryID == fromID )
                    step._action._entryID = toID;
            }
        }
    }

    bool GameMacroComponent::addStepFromSlot( const hashed_string& name, int32 slot )
    {
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        GameMacro* const                pMacro     = editMacro( name );
        const bool                      bFound     = pQuickSlot != nullptr && pMacro != nullptr;
        return bFound && pMacro->addStep( pQuickSlot->getBar().getEntry( slot ), _policy );
    }

    bool GameMacroComponent::removeStep( const hashed_string& name, int32 index )
    {
        GameMacro* const pMacro = editMacro( name );
        // 빈 매크로는 유효하지 않아 마지막 단계는 남긴다.
        return pMacro != nullptr && pMacro->_listStep.size() > 1 && pMacro->removeStep( index );
    }

    bool GameMacroComponent::moveStep( const hashed_string& name, int32 index, int32 direction )
    {
        GameMacro* const pMacro = editMacro( name );
        return pMacro != nullptr && pMacro->moveStep( index, direction );
    }

    bool GameMacroComponent::adjustDelay( const hashed_string& name, int32 index, float32 deltaSeconds )
    {
        GameMacro* const pMacro = editMacro( name );
        return pMacro != nullptr && pMacro->adjustDelay( index, deltaSeconds, _policy );
    }

    bool GameMacroComponent::toggleMode( const hashed_string& name )
    {
        GameMacro* const pMacro = editMacro( name );
        if ( pMacro == nullptr )
            return false;
        pMacro->_mode = pMacro->_mode == GameMacroRunMode::Sequence ? GameMacroRunMode::Priority : GameMacroRunMode::Sequence;
        return true;
    }

    bool GameMacroComponent::cycleRepeat( const hashed_string& name )
    {
        constexpr int32  kMaxFiniteRepeat = 3;
        GameMacro* const pMacro           = editMacro( name );
        if ( pMacro == nullptr )
            return false;
        pMacro->_repeat = ( pMacro->_repeat + 1 ) % ( kMaxFiniteRepeat + 1 );
        return true;
    }

    bool GameMacroComponent::cycleStepHealth( const hashed_string& name, int32 index )
    {
        constexpr float32 kHealthStep = 0.25f;
        GameMacro* const  pMacro      = editMacro( name );
        const bool        bHasStep    = pMacro != nullptr && 0 <= index && index < static_cast<int32>( pMacro->_listStep.size() );
        if ( bHasStep == false )
            return false;
        float32&      maxRatio = pMacro->_listStep[static_cast<size_t>( index )]._maxHealthRatio;
        const float32 lower    = maxRatio - kHealthStep;
        maxRatio               = lower < kHealthStep ? 1.0f : lower;
        return true;
    }

    bool GameMacroComponent::cycleStopHealth( const hashed_string& name )
    {
        constexpr float32 kHealthStep = 0.25f;
        constexpr float32 kMaxStop    = 0.5f;
        GameMacro* const  pMacro      = editMacro( name );
        if ( pMacro == nullptr )
            return false;
        const float32 higher     = pMacro->_stopHealthRatio + kHealthStep;
        pMacro->_stopHealthRatio = higher > kMaxStop ? 0.0f : higher;
        return true;
    }

    bool GameMacroComponent::cycleStepAttribute( const hashed_string& name, int32 index )
    {
        constexpr float32 kAttributeStep = 25.0f;
        constexpr float32 kMaxAttribute  = 75.0f;
        GameMacro* const  pMacro         = editMacro( name );
        const bool        bHasStep       = pMacro != nullptr && 0 <= index && index < static_cast<int32>( pMacro->_listStep.size() );
        const bool        bCanCycle      = bHasStep && _policy._stepAttribute.empty() == false;
        if ( bCanCycle == false )
            return false;
        GameMacroStep& step   = pMacro->_listStep[static_cast<size_t>( index )];
        const float32  higher = ( step._attribute.empty() ? 0.0f : step._minAttribute ) + kAttributeStep;
        const bool     bOff   = higher > kMaxAttribute;
        step._attribute       = bOff ? hashed_string{} : _policy._stepAttribute;
        step._minAttribute    = bOff ? 0.0f : higher;
        return true;
    }

    string GameMacroComponent::describeRunning() const
    {
        return _runner.isRunning() ? string( _runner._running.c_str() ) : string( "-" );
    }

    string GameMacroComponent::describeMacro( const hashed_string& name ) const
    {
        const GameMacro* const pMacro = findMacro( name );
        return pMacro != nullptr ? pMacro->toText() : string( "-" );
    }
} // namespace sw
