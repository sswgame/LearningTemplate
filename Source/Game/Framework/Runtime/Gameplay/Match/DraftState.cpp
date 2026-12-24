#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/DraftState.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    bool DraftRules::parseTurns( string_view text )
    {
        _listTurn.clear();
        size_t index = 0;
        while ( index < text.size() )
        {
            if ( text[index] == ' ' )
            {
                ++index;
                continue;
            }
            const bool bHasTeam = index + 1 < text.size() && '0' <= text[index + 1] && text[index + 1] <= '9';
            const bool bKind    = text[index] == 'b' || text[index] == 'p';
            const bool bEnds    = index + 2 >= text.size() || text[index + 2] == ' ';
            const bool bTurn    = bHasTeam && bKind;
            if ( bTurn == false || bEnds == false )
            {
                _listTurn.clear();
                return false;
            }
            _listTurn.push_back( DraftTurn{ text[index + 1] - '0', text[index] == 'b' } );
            index += 2;
        }
        return true;
    }

    bool DraftState::start( const DraftRules& rules, const vector<hashed_string>& listPool, uint32 seed )
    {
        const bool bHasSeats = rules._teamCount > 0 && rules._seatsPerTeam > 0;
        if ( bHasSeats == false || rules._turnDuration <= Duration::zero() )
            return false;
        int32 banCount = 0;
        if ( rules._bBlind == false )
        {
            vector<int32> listPickCount( static_cast<size_t>( rules._teamCount ), 0 );
            for ( const DraftTurn& turn : rules._listTurn )
            {
                if ( turn._team < 0 || turn._team >= rules._teamCount )
                    return false;
                if ( turn._bBan )
                    ++banCount;
                else
                    ++listPickCount[static_cast<size_t>( turn._team )];
            }
            for ( const int32 count : listPickCount )
            {
                if ( count != rules._seatsPerTeam )
                    return false;
            }
        }
        const int32 needed = rules._bBlind ? rules._seatsPerTeam : rules._seatsPerTeam * rules._teamCount + banCount;
        if ( static_cast<int32>( listPool.size() ) < needed )
            return false;

        _rules    = rules;
        _listPool = listPool;
        _listBan.clear();
        _listTeamPick.assign( static_cast<size_t>( rules._teamCount ), vector<hashed_string>( static_cast<size_t>( rules._seatsPerTeam ) ) );
        _random        = DeterministicRandom32( seed );
        _remaining     = rules._turnDuration;
        _swapRemaining = rules._swapDuration;
        _turnIndex     = 0;
        return true;
    }

    bool DraftState::isPicked() const
    {
        if ( _listTeamPick.empty() )
            return false;
        if ( _rules._bBlind == false )
            return _turnIndex >= static_cast<int32>( _rules._listTurn.size() );
        for ( int32 team = 0; team < _rules._teamCount; ++team )
        {
            if ( countFilledSeats( team ) < _rules._seatsPerTeam )
                return false;
        }
        return true;
    }

    const DraftTurn* DraftState::findTurn() const
    {
        const bool bStarted = _rules._bBlind == false && _listTeamPick.empty() == false;
        if ( bStarted == false || isPicked() )
            return nullptr;
        return &_rules._listTurn[static_cast<size_t>( _turnIndex )];
    }

    int32 DraftState::findTurnSeat() const
    {
        const DraftTurn* const pTurn = findTurn();
        if ( pTurn == nullptr )
            return kNoSeat;
        int32 earlier = 0;
        for ( int32 index = 0; index < _turnIndex; ++index )
        {
            const DraftTurn& turn = _rules._listTurn[static_cast<size_t>( index )];
            earlier += turn._team == pTurn->_team && turn._bBan == pTurn->_bBan ? 1 : 0;
        }
        return earlier % _rules._seatsPerTeam;
    }

    DraftResult DraftState::submit( int32 team, const hashed_string& choice )
    {
        if ( isPicked() )
            return DraftResult::Finished;
        if ( team < 0 || team >= static_cast<int32>( _listTeamPick.size() ) )
            return DraftResult::NotYourTurn;
        const DraftTurn* pTurn = findTurn();
        if ( pTurn != nullptr && pTurn->_team != team )
            return DraftResult::NotYourTurn;
        if ( _rules._bBlind && countFilledSeats( team ) >= _rules._seatsPerTeam )
            return DraftResult::TeamFull;
        if ( isPoolMember( choice ) == false )
            return DraftResult::Unknown;
        if ( isAvailable( team, choice ) == false )
            return DraftResult::Taken;
        if ( pTurn != nullptr && pTurn->_bBan )
            _listBan.push_back( choice );
        else
            addPick( team, choice );
        advanceTurn();
        return DraftResult::Ok;
    }

    void DraftState::update( float32 deltaSeconds )
    {
        const bool bRunning = _listTeamPick.empty() == false && isFinished() == false;
        if ( bRunning == false || deltaSeconds <= 0.0f )
            return;
        if ( isPicked() )
        {
            _swapRemaining -= Duration::fromSeconds( deltaSeconds );
            return;
        }
        _remaining -= Duration::fromSeconds( deltaSeconds );
        if ( _remaining > Duration::zero() )
            return;
        if ( _rules._bBlind )
        {
            for ( int32 team = 0; team < _rules._teamCount; ++team )
            {
                while ( countFilledSeats( team ) < _rules._seatsPerTeam )
                {
                    addPick( team, chooseRandom( team ) );
                }
            }
            return;
        }
        const DraftTurn turn = _rules._listTurn[static_cast<size_t>( _turnIndex )];
        if ( turn._bBan == false ) // 시간이 다 된 금지는 건너뛴다
            addPick( turn._team, chooseRandom( turn._team ) );
        advanceTurn();
    }

    bool DraftState::swapSeats( int32 team, int32 seatA, int32 seatB )
    {
        if ( team < 0 || team >= static_cast<int32>( _listTeamPick.size() ) )
            return false;
        vector<hashed_string>& listPick = _listTeamPick[static_cast<size_t>( team )];
        const int32            count    = static_cast<int32>( listPick.size() );
        const bool             bSeatA   = 0 <= seatA && seatA < count;
        const bool             bSeatB   = 0 <= seatB && seatB < count;
        if ( bSeatA == false || bSeatB == false )
            return false;
        hashed_string& first  = listPick[static_cast<size_t>( seatA )];
        hashed_string& second = listPick[static_cast<size_t>( seatB )];
        if ( first.empty() || second.empty() )
            return false;
        const hashed_string held = first;
        first                    = second;
        second                   = held;
        return true;
    }

    hashed_string DraftState::findPick( int32 viewerTeam, int32 team, int32 seat ) const
    {
        const bool bTeam = 0 <= team && team < static_cast<int32>( _listTeamPick.size() );
        const bool bSeat = 0 <= seat && seat < _rules._seatsPerTeam;
        if ( bTeam == false || bSeat == false )
            return hashed_string{};
        const bool bHidden = _rules._bBlind && viewerTeam != team;
        if ( bHidden && isPicked() == false )
            return hashed_string{};
        return _listTeamPick[static_cast<size_t>( team )][static_cast<size_t>( seat )];
    }

    bool DraftState::isAvailable( int32 team, const hashed_string& choice ) const
    {
        if ( isPoolMember( choice ) == false || VectorUtil::contains( _listBan, choice ) )
            return false;
        for ( int32 other = 0; other < static_cast<int32>( _listTeamPick.size() ); ++other )
        {
            // 블라인드는 상대와 겹쳐도 된다.
            const bool bChecked = _rules._bBlind == false || other == team;
            if ( bChecked && VectorUtil::contains( _listTeamPick[static_cast<size_t>( other )], choice ) )
                return false;
        }
        return true;
    }

    bool DraftState::isPoolMember( const hashed_string& choice ) const
    {
        return choice.empty() == false && VectorUtil::contains( _listPool, choice );
    }

    int32 DraftState::countFilledSeats( int32 team ) const
    {
        int32 count = 0;
        for ( const hashed_string& pick : _listTeamPick[static_cast<size_t>( team )] )
        {
            count += pick.empty() ? 0 : 1;
        }
        return count;
    }

    void DraftState::addPick( int32 team, const hashed_string& choice )
    {
        for ( hashed_string& pick : _listTeamPick[static_cast<size_t>( team )] )
        {
            if ( pick.empty() )
            {
                pick = choice;
                return;
            }
        }
    }

    hashed_string DraftState::chooseRandom( int32 team )
    {
        vector<hashed_string> listOpen;
        for ( const hashed_string& choice : _listPool )
        {
            if ( isAvailable( team, choice ) )
                listOpen.push_back( choice );
        }
        if ( listOpen.empty() )
            return hashed_string{};
        return listOpen[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listOpen.size() ) - 1 ) )];
    }

    void DraftState::advanceTurn()
    {
        if ( _rules._bBlind )
            return;
        ++_turnIndex;
        _remaining = _rules._turnDuration;
    }
} // namespace sw
