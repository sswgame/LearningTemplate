#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<PartyComponent> s_partyStateRegistration{ "PartyComponent" };

        struct PartyComponentInternal
        {
            template <typename TComponent>
            static void store( const GameObject& body, vector<uint8>& outBytes )
            {
                const TComponent* const pPart = body.getComponent<TComponent>();
                if ( pPart != nullptr && StateIO::writeBytes( *pPart, outBytes ) == false )
                    SW_LOG_ERROR_ID( "Party.MemberStateNotStored", "'%#' 의 상태를 받아 두지 못했습니다", body.getName().c_str() );
            }

            template <typename TComponent>
            static void restore( GameObject& body, const vector<uint8>& bytes )
            {
                TComponent* const pPart = body.getComponent<TComponent>();
                if ( pPart == nullptr || bytes.empty() )
                    return;
                // 새 몸은 아직 시작 전일 수 있다. 세이브 복원과 같은 입구라야 늦은 적용(`DeferredStateRestore`)을 탄다
                ComponentStateCodec::restoreComponent( *pPart, vector<uint8>( bytes ) );
            }
        };
    } // namespace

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
            const bool    bCoop    = ConditionExpr::compile( def._coopWhen, def._id.view(), rule._coopCondition, names );
            rule._bValid           = bRecruit && bLeave && bCoop;
        }
    }

    bool PartyComponent::isCoopReady( const hashed_string& id ) const
    {
        const CompiledRule* const pRule = findRule( id );
        return pRule != nullptr && pRule->_bValid && evaluateRule( pRule->_coopCondition );
    }

    const PartyComponent::CompiledRule* PartyComponent::findRule( const hashed_string& id ) const
    {
        const PartyMemberDef* const pDef = findDefinition( id );
        return pDef != nullptr ? VectorUtil::findAt( _listRule, static_cast<int32>( pDef - _listDefinition.data() ) ) : nullptr;
    }

    void PartyComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( hasAuthority() == false )
            return; // 넷 클라이언트의 편성은 서버가 보낸 상태다
        const GameStateComponent* pWorld = GameStateComponent::findOpen( findManager() );
        if ( pWorld != nullptr )
        {
            for ( const WorldClockEvent& clockEvent : pWorld->getClockEvents() )
            {
                if ( clockEvent._type != WorldClockEvent::Type::DayChanged )
                    continue;
                // 평판은 남의 컴포넌트라 틱 뒤에 쓴다. 한 틱에 여러 날이 지나면 모두 마지막 날로 센다(활동의 `perDay` 가 있으면 한 번만 쌓인다)
                context.deferPostTickOnComponent( *this, []( PartyComponent& self )
                {
                    const GameStateComponent* pState = GameStateComponent::findOpen( self.findManager() );
                    if ( pState != nullptr )
                        self.recordSharedActivity( pState->getClock().getDay() );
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
        const CompiledRule* const pRule    = findRule( id );
        const bool                bAllowed = pRule != nullptr && pRule->_bValid && evaluateRule( pRule->_recruitCondition );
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
        const ConditionExpr& leave = pRule->_leaveCondition;
        if ( leave.isEmpty() == false && evaluateRule( leave ) )
            return PartyResult::ConditionFailed;
        PartyMember member;
        member._id      = id;
        member._bActive = countActiveType( pDef->_type ) < ( pDef->_type == PartyMemberType::Pet ? _maxActivePet : _maxActive );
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
        const bool  bBringOut   = bActive && pMember->_bActive == false;
        const bool  bPet        = pDef->_type == PartyMemberType::Pet;
        const int32 limit       = bPet ? _maxActivePet : _maxActive;
        const bool  bFull       = bBringOut && countActiveType( pDef->_type ) >= limit;
        const bool  bCanReplace = bPet && limit > 0;
        if ( bFull && bCanReplace == false )
            return false;
        if ( bFull )
        {
            // 펫 소환 칸이 차면 먼저 나온 펫을 돌려보내고 바꿔 세운다
            for ( PartyMember& other : _listMember )
            {
                if ( countActiveType( PartyMemberType::Pet ) < limit )
                    break;
                const PartyMemberDef* const pOtherDef = findDefinition( other._id );
                const bool                  bOtherPet = pOtherDef != nullptr && pOtherDef->_type == PartyMemberType::Pet;
                if ( bOtherPet )
                    other._bActive = false;
            }
        }
        pMember->_bActive = bActive;
        return true;
    }

    void PartyComponent::cycleOrder()
    {
        if ( _listMember.empty() )
            return;
        const PartyOrder order = EnumRange<PartyOrder>::getNextWrapped( _listMember.front()._order );
        for ( PartyMember& member : _listMember )
        {
            member._order        = order;
            member._bPosted      = false;
            member._attackTarget = GameObjectHandle{};
        }
    }

    void PartyComponent::orderAttack( const GameObjectHandle& target )
    {
        for ( PartyMember& member : _listMember )
        {
            member._order        = PartyOrder::Attack;
            member._bPosted      = false;
            member._attackTarget = target;
        }
    }

    void PartyComponent::orderFollow()
    {
        for ( PartyMember& member : _listMember )
        {
            member._order        = PartyOrder::Follow;
            member._bPosted      = false;
            member._attackTarget = GameObjectHandle{};
        }
    }

    bool PartyComponent::cycleMemberOrder( const hashed_string& id )
    {
        PartyMember* const pMember = findMutableMember( id );
        if ( pMember == nullptr )
            return false;
        pMember->_order        = EnumRange<PartyOrder>::getNextWrapped( pMember->_order );
        pMember->_bPosted      = false;
        pMember->_attackTarget = GameObjectHandle{};
        return true;
    }

    void PartyComponent::sendTo( const float3& point, const hashed_string& id )
    {
        for ( PartyMember& member : _listMember )
        {
            if ( id.empty() == false && member._id != id )
                continue;
            member._order        = PartyOrder::Wait;
            member._bPosted      = true;
            member._post         = point;
            member._attackTarget = GameObjectHandle{};
        }
    }

    bool PartyComponent::execute( const PartyCommand& command )
    {
        const bool bMemberTargeted = command._memberID.empty() == false;
        if ( bMemberTargeted && findDefinition( command._memberID ) == nullptr )
            return false;
        if ( command._type.has_value() == false )
            return false;
        switch ( *command._type )
        {
            case PartyCommandType::Recruit:
            {
                const PartyResult result = bMemberTargeted ? recruit( command._memberID ) : PartyResult::Unknown;
                return result == PartyResult::Joined || result == PartyResult::Reserved;
            }
            case PartyCommandType::RecruitNext:
            {
                return recruitNext();
            }
            case PartyCommandType::Dismiss:
            {
                return bMemberTargeted && dismiss( command._memberID );
            }
            case PartyCommandType::SetActive:
            {
                return bMemberTargeted && setMemberActive( command._memberID, command._bValue );
            }
            case PartyCommandType::CycleOrder:
            {
                if ( bMemberTargeted )
                    return cycleMemberOrder( command._memberID );
                cycleOrder();
                return _listMember.empty() == false;
            }
            case PartyCommandType::SendTo:
            {
                for ( const float32 coordinate : { command._point._x, command._point._y, command._point._z } )
                {
                    if ( MathUtil::isFinite( coordinate ) == false || MathUtil::abs( coordinate ) > kMaxPointCoordinate )
                        return false;
                }
                if ( bMemberTargeted && findMember( command._memberID ) == nullptr )
                    return false;
                sendTo( command._point, command._memberID );
                return true;
            }
            case PartyCommandType::Count:
            {
                return false;
            }
        }
        return false;
    }

    bool PartyComponent::submit( const PartyCommand& command )
    {
        if ( hasAuthority() )
            return execute( command );
        if ( _listOutgoing.size() >= kMaxOutgoingCommand )
            return false;
        _listOutgoing.push_back( command );
        return true;
    }

    void PartyComponent::takeOutgoingCommands( vector<PartyCommand>& outListCommand )
    {
        outListCommand.insert( outListCommand.end(), _listOutgoing.begin(), _listOutgoing.end() );
        _listOutgoing.clear();
    }

    void PartyComponent::applyReplicatedMembers( const vector<PartyMember>& listMember )
    {
        _listMember.clear();
        for ( const PartyMember& member : listMember )
        {
            if ( findDefinition( member._id ) != nullptr )
                _listMember.push_back( member );
        }
    }

    const PartyMemberDef* PartyComponent::findDefinitionByName( string_view name ) const
    {
        return VectorUtil::findIf( _listDefinition, [name]( const PartyMemberDef& def )
        { return def._id.view() == name; } );
    }

    bool PartyComponent::hasAuthority() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager );
    }

    bool PartyComponent::isMemberActive( const hashed_string& id ) const
    {
        const PartyMember* const pMember = findMember( id );
        return pMember != nullptr && pMember->_bActive;
    }

    void PartyComponent::storeBody( const hashed_string& id, const GameObject& body )
    {
        PartyMember* const pMember = findMutableMember( id );
        if ( pMember == nullptr )
            return;
        PartyComponentInternal::store<CharacterGrowthComponent>( body, pMember->_growthState );
        PartyComponentInternal::store<CharacterEquipmentComponent>( body, pMember->_equipmentState );
    }

    void PartyComponent::restoreBody( const hashed_string& id, GameObject& body ) const
    {
        const PartyMember* const pMember = findMember( id );
        if ( pMember == nullptr )
            return;
        PartyComponentInternal::restore<CharacterGrowthComponent>( body, pMember->_growthState );
        PartyComponentInternal::restore<CharacterEquipmentComponent>( body, pMember->_equipmentState );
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

    void PartyComponent::recordSharedActivity( int32 day )
    {
        ReputationComponent* pReputation = getOwner().getComponent<ReputationComponent>();
        if ( pReputation == nullptr || pReputation->isOpen() == false )
            return;
        static const hashed_string s_together{ BondRules::kTogetherActivity };
        for ( const PartyMember& member : _listMember )
        {
            if ( member._bActive )
                (void)pReputation->requireReputation().perform( member._id, s_together, day ); // 활동을 정하지 않은 일원은 쌓이는 것이 없다
        }
    }

    bool PartyComponent::isLeaving( const PartyMember& member ) const
    {
        const CompiledRule* const pRule = findRule( member._id );
        if ( pRule == nullptr )
            return false;
        const ConditionExpr& leave = pRule->_leaveCondition;
        return leave.isEmpty() == false && evaluateRule( leave );
    }

    bool PartyComponent::evaluateRule( const ConditionExpr& expr ) const
    {
        if ( expr.isEmpty() )
            return true;
        GameplayContext context;
        PlayerConditions::fill( getOwner(), findManager(), context );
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

    int32 PartyComponent::countActiveType( PartyMemberType type ) const
    {
        int32 count = 0;
        for ( const PartyMember& member : _listMember )
        {
            const PartyMemberDef* pDef = findDefinition( member._id );
            count += member._bActive && pDef != nullptr && pDef->_type == type ? 1 : 0;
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
        const GameObjectManager* const pManager = findManager();
        for ( PartyMember& member : _listMember )
        {
            uint64 targetID = member._attackTarget.objectID();
            io.objectID( targetID );
            if ( io.isWriting() )
                continue;
            const GameObject* const pTarget = pManager != nullptr ? pManager->findGameObjectByID( targetID ) : nullptr;
            member._attackTarget            = pTarget != nullptr ? pTarget->getHandle() : GameObjectHandle{}; // 사라진 대상은 지목 없는 공격이다
        }
        io.end();
    }
} // namespace sw
