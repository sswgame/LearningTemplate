#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntInvestigation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    MonsterHuntInvestigation::MonsterHuntInvestigation( const MonsterHuntCatalog& catalog, const MonsterHuntContractDef& contract, QuestLog& questLog )
        : _eventBuffer{}
        , _pCatalog{ &catalog }
        , _pContract{ &contract }
        , _pQuestLog{ &questLog }
    {
        advanceFinishedSteps(); // 첫 단계에 단서가 없으면 찾을 것이 없어 조사가 영영 끝나지 않는다
    }

    optional<MonsterHuntInvestigation> MonsterHuntInvestigation::make( const MonsterHuntCatalog& catalog, const hashed_string& contractID, QuestLog& questLog )
    {
        const MonsterHuntContractDef* pContract = catalog.findContract( contractID );
        if ( pContract == nullptr )
            return nullopt;
        return MonsterHuntInvestigation{ catalog, *pContract, questLog };
    }

    void MonsterHuntInvestigation::senseClues( const float3& position, float32 senseRadius, vector<const MonsterHuntClueDef*>& outListClue ) const
    {
        outListClue.clear();
        if ( isSolved() || senseRadius < 0.0f ) // 음수 반지름은 제곱하면 양수가 되어 그 거리까지 보인다
            return;
        const optional<int32> openOrder = computeOpenOrder();
        if ( openOrder.has_value() == false )
            return;
        for ( const MonsterHuntClueDef& clue : _pContract->_listStep[static_cast<size_t>( _stepIndex )]._listClue )
        {
            if ( clue._order > *openOrder || _clueBoard.hasClue( clue._id ) )
                continue;
            if ( float3::getDistanceSquared( position, clue._position ) <= senseRadius * senseRadius )
                outListClue.push_back( &clue );
        }
    }

    MonsterHuntClueResult MonsterHuntInvestigation::investigate( const hashed_string& clueID, const float3& position )
    {
        if ( isSolved() )
            return MonsterHuntClueResult::Solved;
        const MonsterHuntContractStepDef& step  = _pContract->_listStep[static_cast<size_t>( _stepIndex )];
        const MonsterHuntClueDef*         pClue = VectorUtil::findBy<&MonsterHuntClueDef::_id>( step._listClue, clueID );
        if ( pClue == nullptr )
            return MonsterHuntClueResult::UnknownClue;
        if ( _clueBoard.hasClue( clueID ) )
            return MonsterHuntClueResult::AlreadyFound;
        const optional<int32> openOrder = computeOpenOrder(); // 못 찾은 단서가 있으니 늘 있다
        if ( openOrder.has_value() && pClue->_order > *openOrder )
            return MonsterHuntClueResult::OutOfOrder;
        if ( float3::getDistanceSquared( position, pClue->_position ) > pClue->_radius * pClue->_radius )
            return MonsterHuntClueResult::TooFar;

        (void)_clueBoard.addClue( clueID ); // 위에서 없는 단서임을 확인했다
        MonsterHuntInvestigationEvent found;
        found._type   = MonsterHuntInvestigationEvent::Type::ClueFound;
        found._stepID = step._id;
        found._clueID = clueID;
        _eventBuffer.push( found );
        (void)_pQuestLog->notify( hashed_string( kClueNotifyType ), clueID ); // 세는 퀘스트가 없으면 0 이다
        advanceFinishedSteps();
        return MonsterHuntClueResult::Found;
    }

    void MonsterHuntInvestigation::advanceFinishedSteps()
    {
        // 단계의 단서를 모두 찾았다. 일지에 알리고 다음 단계로 넘어간다. 단서가 없는 단계는 바로 넘긴다.
        while ( _stepIndex < static_cast<int32>( _pContract->_listStep.size() ) && computeOpenOrder().has_value() == false )
        {
            const hashed_string           stepID = _pContract->_listStep[static_cast<size_t>( _stepIndex )]._id;
            MonsterHuntInvestigationEvent completed;
            completed._type   = MonsterHuntInvestigationEvent::Type::StepCompleted;
            completed._stepID = stepID;
            _eventBuffer.push( completed );
            (void)_pQuestLog->notify( hashed_string( kStepNotifyType ), stepID );
            ++_stepIndex;
            _clueBoard.clear();
        }
        if ( isSolved() )
        {
            MonsterHuntInvestigationEvent solved;
            solved._type = MonsterHuntInvestigationEvent::Type::Solved;
            _eventBuffer.push( solved );
        }
    }

    bool MonsterHuntInvestigation::isClueFound( const hashed_string& clueID ) const
    {
        if ( _clueBoard.hasClue( clueID ) )
            return true;
        // 지난 단계의 단서는 모두 찾았다.
        for ( int32 stepIndex = 0; stepIndex < _stepIndex && stepIndex < static_cast<int32>( _pContract->_listStep.size() ); ++stepIndex )
        {
            if ( VectorUtil::containsBy<&MonsterHuntClueDef::_id>( _pContract->_listStep[static_cast<size_t>( stepIndex )]._listClue, clueID ) )
                return true;
        }
        return false;
    }

    bool MonsterHuntInvestigation::isSolved() const
    {
        return _stepIndex >= static_cast<int32>( _pContract->_listStep.size() );
    }

    hashed_string MonsterHuntInvestigation::getStepID() const
    {
        return isSolved() ? hashed_string{} : _pContract->_listStep[static_cast<size_t>( _stepIndex )]._id;
    }

    void MonsterHuntInvestigation::pollEvents( vector<MonsterHuntInvestigationEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    optional<int32> MonsterHuntInvestigation::computeOpenOrder() const
    {
        if ( isSolved() )
            return nullopt;
        return _clueBoard.findOpenOrder( _pContract->_listStep[static_cast<size_t>( _stepIndex )]._listClue );
    }

    MonsterHuntHaggle::MonsterHuntHaggle( const MonsterHuntCatalog& catalog, const MonsterHuntContractDef& contract )
        : _pCatalog{ &catalog }
        , _pContract{ &contract }
        , _offer{ contract._reward }
    {
    }

    optional<MonsterHuntHaggle> MonsterHuntHaggle::make( const MonsterHuntCatalog& catalog, const hashed_string& contractID )
    {
        const MonsterHuntContractDef* pContract = catalog.findContract( contractID );
        if ( pContract == nullptr )
            return nullopt;
        return MonsterHuntHaggle{ catalog, *pContract };
    }

    MonsterHuntHaggleResult MonsterHuntHaggle::propose( int32 askReward )
    {
        if ( _bClosed != SW_FALSE )
            return MonsterHuntHaggleResult::Closed;
        const int32 limit = MathUtil::roundToIntClamped<int32>( MathUtil::floor( static_cast<float32>( _pContract->_reward ) * _pContract->_limitRatio ) );
        if ( askReward <= _offer || askReward <= limit )
        {
            _finalReward = MathUtil::max( 0, askReward );
            _bClosed     = SW_TRUE;
            return MonsterHuntHaggleResult::Accepted;
        }
        const float32 baseReward = static_cast<float32>( MathUtil::max( 1, _pContract->_reward ) );
        _anger += _pContract->_angerPerRound + static_cast<float32>( askReward - limit ) / baseReward * _pContract->_angerScale;
        if ( _anger >= _pContract->_angerMax )
        {
            _finalReward = _pContract->_reward;
            _bClosed     = SW_TRUE;
            return MonsterHuntHaggleResult::BrokenOff;
        }
        // 요구는 한도를 넘어 제안보다 크다. `( 제안 + 요구 ) / 2` 는 큰 요구에서 넘친다.
        _offer = MathUtil::min( limit, _offer + ( askReward - _offer ) / 2 );
        return MonsterHuntHaggleResult::Countered;
    }

    int32 MonsterHuntHaggle::acceptOffer()
    {
        if ( _bClosed == SW_FALSE )
        {
            _finalReward = _offer;
            _bClosed     = SW_TRUE;
        }
        return _finalReward;
    }

    void MonsterHuntInvestigation::serializeState( StateIO& io )
    {
        io.reflected( *this );
        hashed_string contractID = _pContract->_id;
        io.value( contractID ); // 리플렉션 밖 값 — 계약 포인터는 id 로 싣는다
        if ( io.isWriting() || io.isOk() == false )
            return;
        const MonsterHuntContractDef* pRead = _pCatalog->findContract( contractID );
        if ( io.validate( pRead != nullptr && _stepIndex <= static_cast<int32>( pRead->_listStep.size() ) ) == false )
            return;
        _pContract                              = pRead;
        const MonsterHuntContractStepDef* pStep = _stepIndex < static_cast<int32>( _pContract->_listStep.size() ) ? &_pContract->_listStep[static_cast<size_t>( _stepIndex )] : nullptr;
        // 찾은 단서는 지금 단계의 것이고 겹치지 않으며 하나는 남아 있어야 한다. 다 찾은 단계에 멈춘 상태는 넘어갈 길이 없어 조사가 영영 끝나지 않는다.
        for ( const ClueEntry& found : _clueBoard.getClues() )
        {
            io.validate( pStep != nullptr && VectorUtil::containsBy<&MonsterHuntClueDef::_id>( pStep->_listClue, found._id ) );
        }
        const size_t foundCount = _clueBoard.getClues().size();
        io.validate( _clueBoard.isConsistent() && _clueBoard.getLinks().empty() && ( pStep != nullptr ? foundCount < pStep->_listClue.size() : foundCount == 0 ) );
        _eventBuffer.clear();
    }

    void MonsterHuntHaggle::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 수의 범위는 `PROPERTY( Min · Max )` 가 지킨다
        hashed_string contractID = _pContract->_id;
        io.value( contractID ); // 리플렉션 밖 값 — 계약 포인터는 id 로 싣는다
        if ( io.isReading() )
        {
            const MonsterHuntContractDef* pRead = _pCatalog->findContract( contractID );
            if ( io.validate( pRead != nullptr ) )
                _pContract = pRead;
        }
    }

} // namespace sw
