#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Behavior/ConditionRegistry.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        SW_COMPONENT_STATE_CODEC( RaisingComponent )

        /** @brief 조건 `raisingStat` 이 읽는 육성 대상입니다. */
        struct RaisingSubjectContextKey
        {
            using Type                      = const RaisingComponent;
            static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "RAIS" );
        };

        float64 readRaisingStat( const GameplayContext& context, const ConditionNameParams& args )
        {
            const RaisingComponent* pSubject = context.find<RaisingSubjectContextKey>();
            return pSubject != nullptr ? static_cast<float64>( pSubject->findStat( args._name ) ) : 0.0;
        }

        SW_CONDITION( raisingStat, ConditionNameParams, &readRaisingStat );
    } // namespace

    bool RaisingNetState::operator==( const RaisingNetState& other ) const
    {
        const bool bSameShape    = _listStat == other._listStat && _formName == other._formName && _generation == other._generation;
        const bool bSameSchedule = _fatigue == other._fatigue && _mood == other._mood && _usedSlots == other._usedSlots && _restDays == other._restDays;
        const bool bSameBond     = _bHasBond == other._bHasBond && _bond == other._bond;
        return bSameShape && bSameSchedule && bSameBond;
    }

    RaisingComponent::RaisingComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void RaisingComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        compileRules();
    }

    void RaisingComponent::validateRead( ValidationContext& context ) const
    {
        vector<hashed_string> listStatID;
        for ( const RaisingActivityDef& activity : _listActivity )
        {
            for ( const RaisingGain& gain : activity._listGain )
            {
                VectorUtil::addUnique( listStatID, gain._statID );
            }
        }
        if ( listStatID.size() > RaisingNetState::kMaxStat )
            context.addError( "Raising.TooManyStats", "활동이 올리는 능력치가 %#가지라 상한 %#가지를 넘습니다", listStatID.size(), RaisingNetState::kMaxStat );
    }

    void RaisingComponent::compileRules()
    {
        const ConditionNameResolver names = GameFlags::makeNameResolver();
        _listActivityRule.clear();
        _listActivityValid.clear();
        for ( const RaisingActivityDef& activity : _listActivity )
        {
            ConditionExpr& rule   = _listActivityRule.emplace_back();
            const bool     bValid = ConditionExpr::compile( activity._requires, activity._id.view(), rule, names );
            _listActivityValid.push_back( bValid ? SW_TRUE : SW_FALSE );
        }
        _listFormRule.clear();
        _listFormValid.clear();
        for ( const RaisingFormDef& formDef : _listForm )
        {
            ConditionExpr& rule   = _listFormRule.emplace_back();
            const bool     bValid = ConditionExpr::compile( formDef._when, formDef._form.view(), rule, names );
            _listFormValid.push_back( bValid ? SW_TRUE : SW_FALSE );
        }
    }

    void RaisingComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameStateComponent* pWorld = hasAuthority() ? GameStateComponent::findOpen( findManager() ) : nullptr;
        if ( pWorld == nullptr )
            return;
        for ( const WorldClockEvent& clockEvent : pWorld->getClockEvents() )
        {
            if ( clockEvent._type == WorldClockEvent::Type::DayChanged )
                advanceDay(); // 제 상태만 쓴다
        }
    }

    RaisingResult RaisingComponent::findScheduleResult( const RaisingActivityDef& activity ) const
    {
        if ( _restDays > 0 && activity._fatigue > 0 )
            return RaisingResult::Resting;
        return _usedSlots < _slotsPerDay ? RaisingResult::Done : RaisingResult::NoSlot;
    }

    RaisingResult RaisingComponent::perform( const hashed_string& activityID )
    {
        const RaisingActivityDef* pActivity = VectorUtil::findBy<&RaisingActivityDef::_id>( _listActivity, activityID );
        if ( pActivity == nullptr )
        {
            SW_LOG_WARNING_ID( "Raising.UnknownActivity", "'%#' has no raising activity '%#'", getOwner().getName().c_str(), activityID.c_str() );
            return RaisingResult::UnknownActivity;
        }
        const RaisingResult schedule = findScheduleResult( *pActivity );
        if ( schedule != RaisingResult::Done )
            return schedule;
        const size_t index   = static_cast<size_t>( pActivity - _listActivity.data() );
        const bool   bUsable = index < _listActivityRule.size() && _listActivityValid[index] != SW_FALSE;
        if ( bUsable == false || evaluateRule( _listActivityRule[index] ) == false )
            return RaisingResult::ConditionFailed;
        if ( pActivity->_cost.empty() == false )
        {
            InventoryComponent* const pBag   = getOwner().getComponent<InventoryComponent>();
            const bool                bOpen  = pBag != nullptr && pBag->isOpen();
            const bool                bSpent = bOpen && pBag->requireInventory().consumeItem( pActivity->_cost.key(), 1 );
            if ( bSpent == false )
                return RaisingResult::NoMaterial;
        }

        ++_usedSlots;
        const int32 fatiguePenalty = MathUtil::max( 0, _fatigue - kSafeFatigue );
        const int32 moodPenalty    = MathUtil::max( 0, kLowMood - _mood );
        const bool  bExhausted     = _fatigue >= kMaxFatigue;
        const bool  bFailed        = pActivity->_fatigue > 0 && rollNext( constant::ratio::kPercent<int32> ) < fatiguePenalty + moodPenalty;
        _fatigue                   = MathUtil::clamp( _fatigue + pActivity->_fatigue, 0, kMaxFatigue );
        if ( bFailed )
        {
            _mood = MathUtil::max( 0, _mood - kFailureMood );
            if ( bExhausted == false )
                return RaisingResult::Failed;
            _restDays = kInjuryDays;
            SW_LOG_INFO_ID( "Raising.Injured", "'%#' was injured by '%#'", getOwner().getName().c_str(), activityID.c_str() );
            return RaisingResult::Injured;
        }

        _mood = MathUtil::clamp( _mood + pActivity->_mood, 0, kMaxMood );
        for ( const RaisingGain& gain : pActivity->_listGain )
        {
            addStat( gain._statID, gain._amount );
        }
        if ( pActivity->_experience > 0 )
        {
            CharacterGrowthComponent* pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
            if ( pGrowth != nullptr )
                (void)pGrowth->addExperience( pActivity->_experience ); // 오른 레벨 수는 쓰지 않는다
        }
        ReputationComponent* pReputation = getOwner().getComponent<ReputationComponent>();
        const bool           bBond       = pActivity->_bondActivity.empty() == false && _bondID.empty() == false;
        const bool           bOpen       = pReputation != nullptr && pReputation->isOpen();
        if ( bBond && bOpen )
        {
            // 같은 세력을 다른 곳(대화 · 선물)도 쓰므로 하루 상한은 게임 시계의 날로 센다
            const GameStateComponent* pWorld = GameStateComponent::findOpen( findManager() );
            const int32               day    = pWorld != nullptr ? pWorld->getClock().getDay() : _day;
            (void)pReputation->requireReputation().perform( _bondID, pActivity->_bondActivity, day ); // 상한에 걸리면 유대만 오르지 않는다
        }
        advanceForm();
        return RaisingResult::Done;
    }

    bool RaisingComponent::hasAuthority() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager );
    }

    bool RaisingComponent::submitActivity( const hashed_string& activityID )
    {
        if ( hasAuthority() )
            return perform( activityID ) == RaisingResult::Done;
        if ( _listOutgoing.size() >= kMaxOutgoingRequest )
            return false;
        _listOutgoing.push_back( RaisingNetRequest{ string( activityID.view() ), false } );
        return true;
    }

    bool RaisingComponent::submitInherit()
    {
        if ( hasAuthority() )
            return inheritByName( _inheritPartner );
        if ( _listOutgoing.size() >= kMaxOutgoingRequest )
            return false;
        _listOutgoing.push_back( RaisingNetRequest{ string{}, true } );
        return true;
    }

    bool RaisingComponent::executeRequest( const RaisingNetRequest& request )
    {
        if ( request._bInherit )
            return inheritByName( _inheritPartner ); // 상대는 서버의 씬 데이터가 정한다
        const RaisingActivityDef* const pActivity = VectorUtil::findIf( _listActivity, [&request]( const RaisingActivityDef& activity )
        { return activity._id.view() == request._activityName; } );
        return pActivity != nullptr && perform( pActivity->_id ) == RaisingResult::Done;
    }

    void RaisingComponent::takeOutgoing( vector<RaisingNetRequest>& outListRequest )
    {
        outListRequest.insert( outListRequest.end(), _listOutgoing.begin(), _listOutgoing.end() );
        _listOutgoing.clear();
    }

    RaisingNetState RaisingComponent::makeNetState() const
    {
        RaisingNetState state;
        for ( const RaisingStatValue& stat : _listStat )
        {
            state._listStat.push_back( RaisingNetStat{ string( stat._statID.view() ), stat._value } );
        }
        state._formName                              = string( _form.view() );
        state._fatigue                               = _fatigue;
        state._mood                                  = _mood;
        state._usedSlots                             = _usedSlots;
        state._restDays                              = _restDays;
        state._generation                            = _generation;
        const ReputationComponent* const pReputation = getOwner().getComponent<ReputationComponent>();
        state._bHasBond                              = pReputation != nullptr && pReputation->isOpen() && _bondID.empty() == false;
        state._bond                                  = state._bHasBond ? pReputation->requireReputation().getValue( _bondID ) : 0;
        return state;
    }

    void RaisingComponent::applyNetState( const RaisingNetState& state )
    {
        vector<RaisingStatValue> listStat;
        for ( const RaisingNetStat& stat : state._listStat )
        {
            const hashed_string statID{ stat._statName };
            applyToAttribute( statID, stat._value - findStat( statID ) );
            listStat.push_back( RaisingStatValue{ statID, stat._value } );
        }
        const RaisingFormDef* const pForm = VectorUtil::findIf( _listForm, [&state]( const RaisingFormDef& formDef )
        { return formDef._form.view() == state._formName; } );
        const hashed_string         form  = pForm != nullptr ? pForm->_form : hashed_string{};
        if ( pForm != nullptr && form != _form )
            markForm( *pForm );
        _listStat                              = std::move( listStat );
        _form                                  = form;
        _fatigue                               = state._fatigue;
        _mood                                  = state._mood;
        _usedSlots                             = state._usedSlots;
        _restDays                              = state._restDays;
        _generation                            = state._generation;
        ReputationComponent* const pReputation = getOwner().getComponent<ReputationComponent>();
        const bool                 bOpen       = pReputation != nullptr && pReputation->isOpen();
        if ( state._bHasBond && bOpen )
            pReputation->requireReputation().setValue( _bondID, state._bond );
    }

    void RaisingComponent::initializeLike( const RaisingComponent& leader )
    {
        _listActivity   = leader._listActivity;
        _listForm       = leader._listForm;
        _bondID         = leader._bondID;
        _slotsPerDay    = leader._slotsPerDay;
        _recoveryPerDay = leader._recoveryPerDay;
        _inheritPercent = leader._inheritPercent;
        _inheritSpread  = leader._inheritSpread;
        _seed           = leader._seed;
        _inheritPartner = leader._inheritPartner;
        compileRules();
    }

    void RaisingComponent::advanceDay()
    {
        ++_day;
        _usedSlots = 0;
        _fatigue   = MathUtil::max( 0, _fatigue - _recoveryPerDay );
        _restDays  = MathUtil::max( 0, _restDays - 1 );
    }

    bool RaisingComponent::inheritFrom( const RaisingComponent& partner )
    {
        vector<RaisingStatValue> listParent = _listStat;
        for ( const RaisingStatValue& other : partner._listStat )
        {
            if ( VectorUtil::findBy<&RaisingStatValue::_statID>( listParent, other._statID ) == nullptr )
                listParent.push_back( RaisingStatValue{ other._statID, 0 } );
        }
        if ( listParent.size() > RaisingNetState::kMaxStat )
        {
            SW_LOG_ERROR_ID( "Raising.TooManyStats", "'%#' 과 '%#' 의 능력치를 합치면 %#가지라 상한 %#가지를 넘어 계승하지 않습니다", getOwner().getName().c_str(),
                             partner.getOwner().getName().c_str(), listParent.size(), RaisingNetState::kMaxStat );
            return false;
        }
        vector<RaisingStatValue> listChild;
        for ( const RaisingStatValue& mine : listParent )
        {
            const int64 sum   = static_cast<int64>( mine._value ) + partner.findStat( mine._statID );
            const int32 value = static_cast<int32>( sum * _inheritPercent / ( constant::ratio::kPercent<int64> * kParentCount ) ) + rollNext( _inheritSpread + 1 );
            listChild.push_back( RaisingStatValue{ mine._statID, value } );
            applyToAttribute( mine._statID, value - findStat( mine._statID ) ); // 앞 세대가 얹은 몫을 새 세대의 몫으로 바꾼다
        }
        const int32 generation = MathUtil::max( _generation, partner._generation ) + 1;
        _listStat              = std::move( listChild );
        _generation            = generation;
        _form                  = hashed_string{};
        _fatigue               = 0;
        _mood                  = kStartMood;
        _usedSlots             = 0;
        _restDays              = 0;
        return true;
    }

    bool RaisingComponent::inheritByName( const hashed_string& partnerObjectName )
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pPartner = pManager != nullptr ? pManager->findGameObjectByName( partnerObjectName ) : nullptr;
        const RaisingComponent*  pOther   = pPartner != nullptr ? pPartner->getComponent<RaisingComponent>() : nullptr;
        if ( pOther == nullptr || pOther == this )
            return false;
        return inheritFrom( *pOther );
    }

    int32 RaisingComponent::findStat( const hashed_string& statID ) const
    {
        const RaisingStatValue* pStat = VectorUtil::findBy<&RaisingStatValue::_statID>( _listStat, statID );
        return pStat != nullptr ? pStat->_value : 0;
    }

    bool RaisingComponent::evaluateRule( const ConditionExpr& expr ) const
    {
        if ( expr.isEmpty() )
            return true;
        GameplayContext context;
        context.set<RaisingSubjectContextKey>( this );
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( findManager() );
        const PlayerStateComponent*     pState = getOwner().getComponent<PlayerStateComponent>();
        if ( pWorld != nullptr )
            context.set<GameFlagsContextKey>( &pWorld->getFlags() );
        else if ( pState != nullptr )
            context.set<GameFlagsContextKey>( &pState->getProgressFlags() );
        const ReputationComponent* pReputation = getOwner().getComponent<ReputationComponent>();
        if ( pReputation != nullptr && pReputation->isOpen() )
            context.set<ReputationContextKey>( const_cast<ReputationState*>( &pReputation->requireReputation() ) );
        return expr.evaluate( context );
    }

    void RaisingComponent::advanceForm()
    {
        for ( size_t index = 0; index < _listFormRule.size(); ++index )
        {
            const RaisingFormDef& formDef = _listForm[index];
            const bool            bBranch = formDef._fromForm == _form && _listFormValid[index] != SW_FALSE;
            if ( bBranch == false || evaluateRule( _listFormRule[index] ) == false )
                continue;
            _form = formDef._form;
            SW_LOG_INFO_ID( "Raising.FormReached", "'%#' became '%#'", getOwner().getName().c_str(), _form.c_str() );
            markForm( formDef );
            return;
        }
    }

    void RaisingComponent::markForm( const RaisingFormDef& formDef )
    {
        if ( formDef._flag.isValid() == false )
            return;
        GameStateComponent*   pWorld = GameStateComponent::findOpen( findManager() );
        PlayerStateComponent* pState = getOwner().getComponent<PlayerStateComponent>();
        if ( pWorld != nullptr )
            pWorld->getFlags().setFlag( formDef._flag );
        else if ( pState != nullptr )
            pState->getProgressFlags().setFlag( formDef._flag );
    }

    int32 RaisingComponent::rollNext( int32 bound )
    {
        const uint64 key = ( static_cast<uint64>( _seed ) << 32 ) | _rollCount++;
        return static_cast<int32>( RandomMix::mix64( key ) % static_cast<uint64>( bound ) );
    }

    void RaisingComponent::applyToAttribute( const hashed_string& statID, int32 delta )
    {
        AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr || delta == 0 )
            return;
        const optional<float32> base = pAbility->attributes().findBaseValue( statID );
        if ( base.has_value() )
            (void)pAbility->setAttributeBaseValue( statID, *base + static_cast<float32>( delta ) ); // 자르는 규칙은 어트리뷰트 세트의 것
    }

    void RaisingComponent::addStat( const hashed_string& statID, int32 amount )
    {
        RaisingStatValue* pStat = const_cast<RaisingStatValue*>( VectorUtil::findBy<&RaisingStatValue::_statID>( _listStat, statID ) );
        if ( pStat == nullptr && _listStat.size() >= RaisingNetState::kMaxStat )
        {
            // 데이터는 읽기에서 걸리지만, 계승으로 상대의 능력치까지 지닌 뒤에는 제 활동이 새 가짓수를 더할 수 있다
            SW_LOG_ERROR_ID( "Raising.TooManyStats", "'%#' 은 능력치가 %#가지라 '%#' 을 더 받지 못합니다", getOwner().getName().c_str(), _listStat.size(), statID.c_str() );
            return;
        }
        applyToAttribute( statID, amount );
        if ( pStat != nullptr )
        {
            pStat->_value += amount;
            return;
        }
        _listStat.push_back( RaisingStatValue{ statID, amount } );
    }

    void RaisingComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }
} // namespace sw
