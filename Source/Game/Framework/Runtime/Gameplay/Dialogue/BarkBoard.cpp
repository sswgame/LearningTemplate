#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkBoard.h"

namespace sw
{
    BarkBoard::BarkBoard()
        : _listRecord{}
        , _speakingLineID{}
        , _busy{}
        , _speakingPriority{ 0 }
        , _count{ 0 }
    {
    }

    const BarkLineDef* BarkBoard::request( const vector<BarkLineDef>& listLine, const hashed_string& eventName )
    {
        const BarkLineDef* pPicked     = nullptr;
        uint32             pickedOrder = 0;
        for ( const BarkLineDef& line : listLine )
        {
            const LineRecord* pFound = findRecord( line._lineID );
            const bool        bSkip  = line._event != eventName || ( pFound != nullptr && pFound->_cooldown.isActive() );
            if ( bSkip )
                continue;
            const uint32 order   = pFound != nullptr ? pFound->_order : 0;
            const bool   bHigher = pPicked == nullptr || line._priority > pPicked->_priority;
            const bool   bRested = pPicked != nullptr && line._priority == pPicked->_priority && order < pickedOrder;
            if ( bHigher || bRested )
            {
                pPicked     = &line;
                pickedOrder = order;
            }
        }
        if ( pPicked == nullptr )
            return nullptr;
        const bool bBlocked = _busy.isActive() && pPicked->_priority <= _speakingPriority;
        if ( bBlocked )
            return nullptr;

        LineRecord* pRecord = nullptr;
        for ( LineRecord& record : _listRecord )
        {
            if ( record._lineID == pPicked->_lineID )
                pRecord = &record;
        }
        if ( pRecord == nullptr )
        {
            _listRecord.push_back( LineRecord{ pPicked->_lineID, Countdown{}, 0 } );
            pRecord = &_listRecord.back();
        }
        pRecord->_cooldown.start( pPicked->_cooldown );
        pRecord->_order   = ++_count;
        _speakingLineID   = pPicked->_lineID;
        _speakingPriority = pPicked->_priority;
        _busy.start( pPicked->_length );
        return pPicked;
    }

    void BarkBoard::advance( GameSeconds deltaTime )
    {
        (void)_busy.update( deltaTime );
        for ( LineRecord& record : _listRecord )
        {
            (void)record._cooldown.update( deltaTime );
        }
    }

    const BarkBoard::LineRecord* BarkBoard::findRecord( const hashed_string& lineID ) const
    {
        for ( const LineRecord& record : _listRecord )
        {
            if ( record._lineID == lineID )
                return &record;
        }
        return nullptr;
    }
} // namespace sw
