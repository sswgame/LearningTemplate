#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkState.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    BarkState::BarkState()
        : _listRecord{}
        , _speakingLineID{}
        , _busy{}
        , _speakingPriority{ 0 }
        , _count{ 0 }
    {
    }

    const BarkLineDef* BarkState::request( const vector<BarkLineDef>& listLine, const hashed_string& eventName )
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

        LineRecord* pRecord = VectorUtil::findBy<&LineRecord::_lineID>( _listRecord, pPicked->_lineID );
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

    void BarkState::advance( GameSeconds deltaTime )
    {
        (void)_busy.update( deltaTime );
        for ( LineRecord& record : _listRecord )
        {
            (void)record._cooldown.update( deltaTime );
        }
    }

    const BarkState::LineRecord* BarkState::findRecord( const hashed_string& lineID ) const
    {
        return VectorUtil::findBy<&LineRecord::_lineID>( _listRecord, lineID );
    }
} // namespace sw
