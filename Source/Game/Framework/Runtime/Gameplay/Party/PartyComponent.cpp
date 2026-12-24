#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Behavior/ConditionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<PartyComponent> s_partyStateRegistration{ "PartyComponent" };

        /** @brief 조건 `questDone` 이 읽는 그 플레이어의 일지입니다. */
        struct PartyQuestSlot
        {
            using Type                      = const QuestLog;
            static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "PQST" );
        };

        struct PartyComponentInternal
        {
            static float64 readReputation( const GameplayContext& context, const ConditionNameArgument& args )
            {
                const ReputationState* pReputation = context.find<ReputationSlot>();
                return pReputation != nullptr ? static_cast<float64>( pReputation->getValue( args._name ) ) : 0.0;
            }

            static bool isQuestDone( const GameplayContext& context, const ConditionNameArgument& args )
            {
                const QuestLog* pLog = context.find<PartyQuestSlot>();
                return pLog != nullptr && pLog->getStatus( args._name ) == QuestStatus::Completed;
            }
        };

        SW_CONDITION( reputation, ConditionNameArgument, &PartyComponentInternal::readReputation );
        SW_CONDITION( questDone, ConditionNameArgument, &PartyComponentInternal::isQuestDone );
    } // namespace
} // namespace sw

namespace sw
{
    PartyComponent::PartyComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void PartyComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const ConditionNameResolver names = GameFlags::makeNameResolver();
        _listRule.clear();
        for ( const PartyMemberDef& def : _listDefinition )
        {
            CompiledRule& rule     = _listRule.emplace_back();
            const bool    bRecruit = ConditionExpr::compile( def._recruitWhen, def._id.view(), rule._recruitCondition, names );
            const bool    bLeave   = ConditionExpr::compile( def._leaveWhen, def._id.view(), rule._leaveCondition, names );
            rule._bValid           = bRecruit && bLeave;
        }
    }

    void PartyComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameStateComponent* pWorld = GameStateComponent::findOpen( findManager() );
        if ( pWorld != nullptr )
        {
            for ( const WorldClockEvent& clockEvent : pWorld->getClockEvents() )
            {
                if ( clockEvent._kind != WorldClockEvent::Kind::DayChanged )
                    continue;
                // 평판은 남의 컴포넌트라 틱 뒤에 쓴다. 한 틱에 여러 날이 지나면 모두 마지막 날로 센다(활동의 `perDay` 가 있으면 한 번만 쌓인다)
                context.deferPostTickOnComponent( *this, []( PartyComponent& self )
                {
                    const GameStateComponent* pState = GameStateComponent::findOpen( self.findManager() );
                    if ( pState != nullptr )
                        self.shareDay( pState->getClock().getDay() );
                } );
            }
        }
        const PartyMember* pLeaving = VectorUtil::findIf( _listMember, [this]( const PartyMember& member )
        { return isLeaving( member ); } );
        if ( pLeaving != nullptr )
        {
            context.deferPostTickOnComponent( *this, []( PartyComponent& self )
            { (void)self.evaluateLeave(); } );
        }
    }

    PartyResult PartyComponent::recruit( const hashed_string& id )
    {
        const PartyMemberDef* pDef = findDefinition( id );
        if ( pDef == nullptr )
        {
            SW_LOG_WARNING_ID( "Party.UnknownMember", "'%#' has no party member definition '%#'", getOwner().getName().c_str(), id.c_str() );
            return PartyResult::Unknown;
        }
        if ( findMember( id ) != nullptr )
            return PartyResult::AlreadyMember;
        const size_t ruleIndex = static_cast<size_t>( pDef - _listDefinition.data() );
        const bool   bAllowed  = ruleIndex < _listRule.size() && _listRule[ruleIndex]._bValid && evaluateRule( _listRule[ruleIndex]._recruitCondition );
        if ( bAllowed == false )
            return PartyResult::ConditionFailed;
        if ( pDef->_recruitQuest.empty() == false )
        {
            const QuestLogComponent* pQuestLog = getOwner().getComponent<QuestLogComponent>();
            if ( pQuestLog == nullptr || pQuestLog->isOpen() == false )
                return PartyResult::QuestRequired;
            const QuestLog&     log     = pQuestLog->requireQuestLog();
            const hashed_string questID = pDef->_recruitQuest.key();
            if ( log.getStatus( questID ) != QuestStatus::Completed )
            {
                const bool bLost = log.evaluateStart( questID, 0 ) == QuestStartResult::RetryForbidden;
                return bLost ? PartyResult::QuestLost : PartyResult::QuestRequired;
            }
        }
        // 들자마자 나가는 일원은 받지 않는다(영입 · 이탈 조건이 겹치는 데이터)
        const ConditionExpr& leave = _listRule[ruleIndex]._leaveCondition;
        if ( leave.isEmpty() == false && evaluateRule( leave ) )
            return PartyResult::ConditionFailed;
        PartyMember member;
        member._id      = id;
        member._bActive = pDef->_kind == PartyMemberKind::Pet || countActiveCompanion() < _maxActive;
        _listMember.push_back( member );
        SW_LOG_INFO_ID( "Party.Joined", "'%#' joined the party (%#)", id.c_str(), member._bActive ? "active" : "reserve" );
        return member._bActive ? PartyResult::Joined : PartyResult::Reserved;
    }

    bool PartyComponent::recruitByName( const hashed_string& id )
    {
        const PartyResult result = recruit( id );
        return result == PartyResult::Joined || result == PartyResult::Reserved;
    }

    bool PartyComponent::recruitNext()
    {
        for ( const PartyMemberDef& def : _listDefinition )
        {
            if ( findMember( def._id ) == nullptr && recruitByName( def._id ) )
                return true;
        }
        return false;
    }

    bool PartyComponent::dismiss( const hashed_string& id )
    {
        const PartyMember* pMember = findMember( id );
        if ( pMember == nullptr )
            return false;
        _listMember.erase( _listMember.begin() + ( pMember - _listMember.data() ) );
        SW_LOG_INFO_ID( "Party.Left", "'%#' left the party", id.c_str() );
        return true;
    }

    bool PartyComponent::setMemberActive( const hashed_string& id, bool bActive )
    {
        PartyMember*          pMember = findMutableMember( id );
        const PartyMemberDef* pDef    = findDefinition( id );
        if ( pMember == nullptr || pDef == nullptr )
            return false;
        const bool bFull = bActive && pMember->_bActive == false && pDef->_kind == PartyMemberKind::Companion && countActiveCompanion() >= _maxActive;
        if ( bFull )
            return false;
        pMember->_bActive = bActive;
        return true;
    }

    void PartyComponent::cycleOrder()
    {
        if ( _listMember.empty() )
            return;
        const uint32     next  = ( static_cast<uint32>( _listMember.front()._order ) + 1u ) % static_cast<uint32>( PartyOrder::Count );
        const PartyOrder order = static_cast<PartyOrder>( next );
        for ( PartyMember& member : _listMember )
        {
            member._order   = order;
            member._bPosted = false;
        }
    }

    void PartyComponent::sendTo( const float3& point )
    {
        for ( PartyMember& member : _listMember )
        {
            member._order   = PartyOrder::Wait;
            member._bPosted = true;
            member._post    = point;
        }
    }

    int32 PartyComponent::evaluateLeave()
    {
        int32 leftCount = 0;
        for ( size_t index = _listMember.size(); index > 0; --index )
        {
            if ( isLeaving( _listMember[index - 1] ) == false )
                continue;
            const hashed_string id = _listMember[index - 1]._id;
            leftCount += dismiss( id ) ? 1 : 0;
        }
        return leftCount;
    }

    void PartyComponent::shareDay( int32 day )
    {
        ReputationComponent* pReputation = getOwner().getComponent<ReputationComponent>();
        if ( pReputation == nullptr || pReputation->isOpen() == false )
            return;
        static const hashed_string s_together{ "together" };
        for ( const PartyMember& member : _listMember )
        {
            if ( member._bActive )
                (void)pReputation->requireReputation().perform( member._id, s_together, day ); // 활동을 정하지 않은 일원은 쌓이는 것이 없다
        }
    }

    bool PartyComponent::isLeaving( const PartyMember& member ) const
    {
        const PartyMemberDef* pDef      = findDefinition( member._id );
        const size_t          ruleIndex = pDef != nullptr ? static_cast<size_t>( pDef - _listDefinition.data() ) : _listRule.size();
        if ( ruleIndex >= _listRule.size() )
            return false;
        const ConditionExpr& leave = _listRule[ruleIndex]._leaveCondition;
        return leave.isEmpty() == false && evaluateRule( leave );
    }

    bool PartyComponent::evaluateRule( const ConditionExpr& expr ) const
    {
        if ( expr.isEmpty() )
            return true;
        GameplayContext                 context;
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( findManager() );
        const PlayerStateComponent*     pState = getOwner().getComponent<PlayerStateComponent>();
        // 월드 플래그가 있으면 그것을, 판 상태가 없는 씬은 플레이어의 진행 플래그를 읽는다(칸이 하나다).
        if ( pWorld != nullptr )
            context.set<GameFlagsSlot>( &pWorld->getFlags() );
        else if ( pState != nullptr )
            context.set<GameFlagsSlot>( &pState->getProgressFlags() );
        const ReputationComponent* pReputation = getOwner().getComponent<ReputationComponent>();
        if ( pReputation != nullptr && pReputation->isOpen() )
            context.set<ReputationSlot>( const_cast<ReputationState*>( &pReputation->requireReputation() ) );
        const QuestLogComponent* pQuestLog = getOwner().getComponent<QuestLogComponent>();
        if ( pQuestLog != nullptr && pQuestLog->isOpen() )
            context.set<PartyQuestSlot>( &pQuestLog->requireQuestLog() );
        return expr.evaluate( context );
    }

    const PartyMemberDef* PartyComponent::findDefinition( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&PartyMemberDef::_id>( _listDefinition, id );
    }

    const PartyMember* PartyComponent::findMember( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&PartyMember::_id>( _listMember, id );
    }

    PartyMember* PartyComponent::findMutableMember( const hashed_string& id )
    {
        return const_cast<PartyMember*>( findMember( id ) );
    }

    int32 PartyComponent::countActiveCompanion() const
    {
        int32 count = 0;
        for ( const PartyMember& member : _listMember )
        {
            const PartyMemberDef* pDef = findDefinition( member._id );
            count += member._bActive && pDef != nullptr && pDef->_kind == PartyMemberKind::Companion ? 1 : 0;
        }
        return count;
    }

    int32 PartyComponent::getActiveCount() const
    {
        int32 count = 0;
        for ( const PartyMember& member : _listMember )
        {
            count += member._bActive ? 1 : 0;
        }
        return count;
    }

    optional<PartyOrder> PartyComponent::findOrder( const hashed_string& id ) const
    {
        const PartyMember* pMember = findMember( id );
        if ( pMember == nullptr )
            return nullopt;
        return pMember->_order;
    }

    void PartyComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }
} // namespace sw
