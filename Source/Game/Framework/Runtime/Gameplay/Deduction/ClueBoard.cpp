#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/ClueBoard.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    bool ClueBoard::addClue( const hashed_string& clueID, int32 revision )
    {
        if ( clueID.empty() || revision < 0 )
            return false;
        ClueEntry* const pEntry = VectorUtil::findBy<&ClueEntry::_id>( _clues, clueID );
        if ( pEntry == nullptr )
        {
            _clues.push_back( ClueEntry{ clueID, revision } );
            return true;
        }
        if ( revision <= pEntry->_revision )
            return false;
        pEntry->_revision = revision;
        return true;
    }

    const ClueEntry* ClueBoard::findClue( const hashed_string& clueID ) const
    {
        return VectorUtil::findBy<&ClueEntry::_id>( _clues, clueID );
    }

    optional<int32> ClueBoard::findRevision( const hashed_string& clueID ) const
    {
        const ClueEntry* pEntry = findClue( clueID );
        if ( pEntry == nullptr )
            return nullopt;
        return pEntry->_revision;
    }

    bool ClueBoard::link( const hashed_string& first, const hashed_string& second )
    {
        const bool bCannotLink = first == second || hasClue( first ) == false || hasClue( second ) == false || isLinked( first, second );
        if ( bCannotLink )
            return false;
        _linkList.push_back( ClueLink{ first, second } );
        return true;
    }

    bool ClueBoard::unlink( const hashed_string& first, const hashed_string& second )
    {
        for ( size_t index = 0; index < _linkList.size(); ++index )
        {
            if ( _linkList[index].isSame( first, second ) )
            {
                VectorUtil::removeAt( _linkList, index );
                return true;
            }
        }
        return false;
    }

    bool ClueBoard::isLinked( const hashed_string& first, const hashed_string& second ) const
    {
        return ContainerUtil::containsIf( _linkList, [&]( const ClueLink& linked )
        { return linked.isSame( first, second ); } );
    }

    void ClueBoard::clear()
    {
        _clues.clear();
        _linkList.clear();
    }

    ClueAnswerResult ClueBoard::evaluate( const vector<ClueLink>& requiredList, const hashed_string& expected, const hashed_string& answer ) const
    {
        for ( const ClueLink& required : requiredList )
        {
            if ( hasClue( required._first ) == false || hasClue( required._second ) == false )
                return ClueAnswerResult::MissingClue;
        }
        if ( answer != expected )
            return ClueAnswerResult::Wrong;
        for ( const ClueLink& required : requiredList )
        {
            if ( isLinked( required._first, required._second ) == false )
                return ClueAnswerResult::Wrong;
        }
        return ClueAnswerResult::Correct;
    }

    bool ClueBoard::isConsistent() const
    {
        for ( const ClueEntry& entry : _clues )
        {
            const bool bBadEntry  = entry._id.empty() || entry._revision < 0;
            const bool bDuplicate = findClue( entry._id ) != &entry; // 뒤의 겹친 줄은 findClue 가 앞 줄을 준다
            if ( bBadEntry || bDuplicate )
                return false;
        }
        for ( size_t index = 0; index < _linkList.size(); ++index )
        {
            const ClueLink& linked   = _linkList[index];
            const bool      bHasBoth = hasClue( linked._first ) && hasClue( linked._second );
            if ( linked._first == linked._second || bHasBoth == false )
                return false;
            for ( size_t earlier = 0; earlier < index; ++earlier )
            {
                if ( _linkList[earlier].isSame( linked._first, linked._second ) )
                    return false;
            }
        }
        return true;
    }
} // namespace sw
