#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/TurnOrder.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>

namespace sw
{
    void TurnOrder::initialize( TurnOrderMode mode, uint32 seed )
    {
        _mode = mode;
        _random.setSeed( seed );
        _listCombatant.clear();
        _listRoundQueue.clear();
        _round = 0;
    }

    TurnOrder::Combatant* TurnOrder::findCombatant( int32 combatantID )
    {
        return VectorUtil::findBy<&Combatant::_combatantID>( _listCombatant, combatantID );
    }

    bool TurnOrder::hasCombatant( int32 combatantID ) const
    {
        return VectorUtil::containsBy<&Combatant::_combatantID>( _listCombatant, combatantID );
    }

    void TurnOrder::addCombatant( int32 combatantID, float32 speed )
    {
        if ( findCombatant( combatantID ) != nullptr )
            return;
        Combatant combatant;
        combatant._combatantID = combatantID;
        combatant._speed       = MathUtil::max( kMinSpeed, speed );
        combatant._gauge       = kTimelineThreshold;
        _listCombatant.push_back( combatant );
    }

    void TurnOrder::removeCombatant( int32 combatantID )
    {
        VectorUtil::removeIf( _listCombatant, [combatantID]( const Combatant& combatant )
        { return combatant._combatantID == combatantID; } );
        VectorUtil::removeIf( _listRoundQueue, [combatantID]( int32 queuedID )
        { return queuedID == combatantID; } );
    }

    void TurnOrder::setSpeed( int32 combatantID, float32 speed )
    {
        Combatant* pCombatant = findCombatant( combatantID );
        if ( pCombatant != nullptr )
            pCombatant->_speed = MathUtil::max( kMinSpeed, speed ); // 게이지는 "남은 양" 이라 속도가 바뀌면 남은 시간이 저절로 바뀐다
    }

    void TurnOrder::setPriority( int32 combatantID, int32 priority )
    {
        Combatant* pCombatant = findCombatant( combatantID );
        if ( pCombatant != nullptr )
            pCombatant->_priority = priority;
    }

    void TurnOrder::delayCombatant( int32 combatantID, float32 amount )
    {
        Combatant* pCombatant = findCombatant( combatantID );
        if ( pCombatant != nullptr )
            pCombatant->_gauge = MathUtil::max( 0.0f, pCombatant->_gauge + amount * kTimelineThreshold );
    }

    void TurnOrder::restartRound()
    {
        _listRoundQueue.clear();
    }

    void TurnOrder::makeRoundQueue( vector<int32>& outListQueue, const vector<Combatant>& listCombatant, GameRandom& random ) const
    {
        vector<Combatant> listSorted = listCombatant;
        for ( Combatant& combatant : listSorted )
        {
            combatant._tieBreak = random.nextUint();
        }
        VectorUtil::sort( listSorted, Lexicographic<Descending<&Combatant::_priority, &Combatant::_speed>, Ascending<&Combatant::_tieBreak>>{} );
        outListQueue.clear();
        for ( const Combatant& combatant : listSorted )
        {
            outListQueue.push_back( combatant._combatantID );
        }
    }

    int32 TurnOrder::popTimeline( vector<Combatant>& listCombatant )
    {
        // 남은 시간 = 게이지 / 속도. 가장 이른 쪽이 차례, 그만큼 모두 흐른다. 같으면 먼저 넣은 쪽.
        size_t  bestIndex = 0;
        float32 bestTime  = MathUtil::kMaxFloat;
        for ( size_t index = 0; index < listCombatant.size(); ++index )
        {
            const float32 time = listCombatant[index]._gauge / listCombatant[index]._speed;
            if ( time < bestTime - 1.0e-5f )
            {
                bestTime  = time;
                bestIndex = index;
            }
        }
        for ( Combatant& combatant : listCombatant )
        {
            combatant._gauge = MathUtil::max( 0.0f, combatant._gauge - bestTime * combatant._speed );
        }
        listCombatant[bestIndex]._gauge = kTimelineThreshold;
        return listCombatant[bestIndex]._combatantID;
    }

    optional<int32> TurnOrder::next()
    {
        if ( _listCombatant.empty() )
            return nullopt;
        if ( _mode == TurnOrderMode::Timeline )
            return popTimeline( _listCombatant );
        if ( _listRoundQueue.empty() )
        {
            makeRoundQueue( _listRoundQueue, _listCombatant, _random );
            ++_round;
        }
        const int32 combatantID = _listRoundQueue.front();
        _listRoundQueue.erase( _listRoundQueue.begin() );
        return combatantID;
    }

    void TurnOrder::previewOrder( int32 count, vector<int32>& outListCombatant ) const
    {
        outListCombatant.clear();
        if ( _listCombatant.empty() )
            return;
        if ( _mode == TurnOrderMode::Timeline )
        {
            vector<Combatant> listCopy = _listCombatant;
            for ( int32 index = 0; index < count; ++index )
            {
                outListCombatant.push_back( popTimeline( listCopy ) );
            }
            return;
        }
        vector<int32> listQueue = _listRoundQueue;
        GameRandom    random    = _random;
        while ( static_cast<int32>( outListCombatant.size() ) < count )
        {
            if ( listQueue.empty() )
                makeRoundQueue( listQueue, _listCombatant, random );
            outListCombatant.push_back( listQueue.front() );
            listQueue.erase( listQueue.begin() );
        }
    }

    void TurnOrder::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 속도 · 게이지 · 라운드의 범위와 모드 열거자는 칸이 지킨다
    }

    void TurnOrder::validateRead( ValidationContext& context ) const
    {
        // 칸 사이 검사 — 번호는 겹치지 않고 대기열은 있는 행위자만 가리킨다
        if ( VectorUtil::findDuplicateBy<&Combatant::_combatantID>( _listCombatant ) != nullptr )
            context.addError( "turn order holds the same combatant twice" );
        for ( const int32 combatantID : _listRoundQueue )
        {
            if ( hasCombatant( combatantID ) == false )
                context.addError( "turn order round queue names a combatant it does not hold" );
        }
    }

} // namespace sw
