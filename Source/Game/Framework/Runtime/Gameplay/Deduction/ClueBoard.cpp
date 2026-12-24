#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/ClueBoard.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    bool ClueBoard::addClue( const hashed_string& clueID, int32 revision )
    {
        if ( clueID.empty() || revision < 0 )
            return false;
        for ( ClueEntry& entry : _listClue )
        {
            if ( entry._id != clueID )
                continue;
            if ( revision <= entry._revision )
                return false;
            entry._revision = revision;
            return true;
        }
        _listClue.push_back( ClueEntry{ clueID, revision } );
        return true;
    }

    const ClueEntry* ClueBoard::findClue( const hashed_string& clueID ) const
    {
        for ( const ClueEntry& entry : _listClue )
        {
            if ( entry._id == clueID )
                return &entry;
        }
        return nullptr;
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
        _listLink.push_back( ClueLink{ first, second } );
        return true;
    }

    bool ClueBoard::unlink( const hashed_string& first, const hashed_string& second )
    {
        for ( size_t index = 0; index < _listLink.size(); ++index )
        {
            if ( _listLink[index].isSame( first, second ) )
            {
                VectorUtil::removeAt( _listLink, index );
                return true;
            }
        }
        return false;
    }

    bool ClueBoard::isLinked( const hashed_string& first, const hashed_string& second ) const
    {
        for ( const ClueLink& linked : _listLink )
        {
            if ( linked.isSame( first, second ) )
                return true;
        }
        return false;
    }

    void ClueBoard::clear()
    {
        _listClue.clear();
        _listLink.clear();
    }

    ClueAnswerResult ClueBoard::evaluate( const vector<ClueLink>& listRequired, const hashed_string& expected, const hashed_string& answer ) const
    {
        for ( const ClueLink& required : listRequired )
        {
            if ( hasClue( required._first ) == false || hasClue( required._second ) == false )
                return ClueAnswerResult::MissingClue;
        }
        if ( answer != expected )
            return ClueAnswerResult::Wrong;
        for ( const ClueLink& required : listRequired )
        {
            if ( isLinked( required._first, required._second ) == false )
                return ClueAnswerResult::Wrong;
        }
        return ClueAnswerResult::Correct;
    }

    bool ClueBoard::isConsistent() const
    {
        for ( size_t index = 0; index < _listClue.size(); ++index )
        {
            const ClueEntry& entry      = _listClue[index];
            const bool       bBadEntry  = entry._id.empty() || entry._revision < 0;
            const bool       bDuplicate = findClue( entry._id ) != &entry; // 뒤의 겹친 줄은 findClue 가 앞 줄을 준다
            if ( bBadEntry || bDuplicate )
                return false;
        }
        for ( size_t index = 0; index < _listLink.size(); ++index )
        {
            const ClueLink& linked   = _listLink[index];
            const bool      bHasBoth = hasClue( linked._first ) && hasClue( linked._second );
            if ( linked._first == linked._second || bHasBoth == false )
                return false;
            for ( size_t earlier = 0; earlier < index; ++earlier )
            {
                if ( _listLink[earlier].isSame( linked._first, linked._second ) )
                    return false;
            }
        }
        return true;
    }
} // namespace sw
