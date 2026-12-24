#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Macro/SkillMacroComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/QuickSlot/QuickSlotComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<SkillMacroComponent> s_skillMacroStateRegistration{ "SkillMacroComponent" };

        /** @brief 매크로 조건 · 행동을 같은 오브젝트의 어빌리티 시스템과 퀵슬롯에 잇습니다. */
        class SkillMacroSink : public IMacroActionSink
        {
        public:
            SkillMacroSink( GameObject& owner, bool bHasTarget )
                : _owner{ owner }
                , _bHasTarget{ bHasTarget ? SW_TRUE : SW_FALSE }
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

            bool hasTarget() const override { return _bHasTarget == SW_TRUE; }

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
            GameObject& _owner;
            uint8       _bHasTarget : 1;
        };
    } // namespace

    SkillMacroComponent::SkillMacroComponent( GameObject& owner )
        : Component{ owner }
        , _bHasTarget{ SW_FALSE }
        , _pendingSeconds{ 0.0f }
        , _weakRefSource{}
    {
        setCanEverTick( true );
    }

    SkillMacroComponent::~SkillMacroComponent() = default;

    void SkillMacroComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _listMacro.empty() == false )
            return;
        for ( const SkillMacro& macro : _listDefault )
        {
            if ( store( macro ) == false )
                SW_LOG_ERROR_ID( "SkillMacro.InvalidDefault", "SkillMacroComponent on '%#': default macro '%#' breaks the policy", getOwner().getName().c_str(), macro._name.c_str() );
        }
    }

    void SkillMacroComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _runner.isRunning() == false )
            return;
        _pendingSeconds = context.getDeltaTime().count();
        // 어빌리티 발동 · 인벤토리 명령은 게임 스레드에서 낸다.
        context.deferPostTickOnComponent( *this, []( SkillMacroComponent& component )
        { component.runPendingStep(); } );
    }

    void SkillMacroComponent::runPendingStep()
    {
        const SkillMacro* const pMacro = findMacro( _runner._running );
        if ( pMacro == nullptr )
        {
            _runner.stop();
            return;
        }
        SkillMacroSink sink{ getOwner(), _bHasTarget == SW_TRUE };
        _runner.advance( GameSeconds{ _pendingSeconds }, *pMacro, _policy, sink );
    }

    void SkillMacroComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }

    const SkillMacro* SkillMacroComponent::findMacro( const hashed_string& name ) const
    {
        for ( const SkillMacro& macro : _listMacro )
        {
            if ( macro._name == name )
                return &macro;
        }
        return nullptr;
    }

    bool SkillMacroComponent::run( const hashed_string& name )
    {
        if ( _runner._running == name )
        {
            _runner.stop();
            return true;
        }
        if ( _policy._bAllowed == false || findMacro( name ) == nullptr )
            return false;
        _runner.start( name );
        return true;
    }

    bool SkillMacroComponent::importText( const string& text )
    {
        const optional<SkillMacro> macro = SkillMacro::fromText( text );
        return macro.has_value() && store( *macro );
    }

    bool SkillMacroComponent::store( const SkillMacro& macro )
    {
        if ( macro.isValid( _policy ) == false )
            return false;
        SkillMacro* const pExisting = editMacro( macro._name );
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

    SkillMacro* SkillMacroComponent::editMacro( const hashed_string& name )
    {
        for ( SkillMacro& macro : _listMacro )
        {
            if ( macro._name != name )
                continue;
            if ( _runner._running == name || _runner._paused == name )
                _runner.stop();
            return &macro;
        }
        return nullptr;
    }

    bool SkillMacroComponent::addStepFromSlot( const hashed_string& name, int32 slot )
    {
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        SkillMacro* const               pMacro     = editMacro( name );
        const bool                      bFound     = pQuickSlot != nullptr && pMacro != nullptr;
        return bFound && pMacro->addStep( pQuickSlot->getBar().getEntry( slot ), _policy );
    }

    bool SkillMacroComponent::removeStep( const hashed_string& name, int32 index )
    {
        SkillMacro* const pMacro = editMacro( name );
        // 빈 매크로는 유효하지 않아 마지막 단계는 남긴다.
        return pMacro != nullptr && pMacro->_listStep.size() > 1 && pMacro->removeStep( index );
    }

    bool SkillMacroComponent::moveStep( const hashed_string& name, int32 index, int32 direction )
    {
        SkillMacro* const pMacro = editMacro( name );
        return pMacro != nullptr && pMacro->moveStep( index, direction );
    }

    bool SkillMacroComponent::adjustDelay( const hashed_string& name, int32 index, float32 deltaSeconds )
    {
        SkillMacro* const pMacro = editMacro( name );
        return pMacro != nullptr && pMacro->adjustDelay( index, deltaSeconds, _policy );
    }

    bool SkillMacroComponent::toggleMode( const hashed_string& name )
    {
        SkillMacro* const pMacro = editMacro( name );
        if ( pMacro == nullptr )
            return false;
        pMacro->_mode = pMacro->_mode == MacroRunMode::Sequence ? MacroRunMode::Priority : MacroRunMode::Sequence;
        return true;
    }

    bool SkillMacroComponent::cycleRepeat( const hashed_string& name )
    {
        constexpr int32   kMaxFiniteRepeat = 3;
        SkillMacro* const pMacro           = editMacro( name );
        if ( pMacro == nullptr )
            return false;
        pMacro->_repeat = ( pMacro->_repeat + 1 ) % ( kMaxFiniteRepeat + 1 );
        return true;
    }

    string SkillMacroComponent::describeRunning() const
    {
        return _runner.isRunning() ? string( _runner._running.c_str() ) : string( "-" );
    }

    string SkillMacroComponent::describeMacro( const hashed_string& name ) const
    {
        const SkillMacro* const pMacro = findMacro( name );
        return pMacro != nullptr ? pMacro->toText() : string( "-" );
    }
} // namespace sw
