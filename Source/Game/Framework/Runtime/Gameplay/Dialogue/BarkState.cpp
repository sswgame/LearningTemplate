#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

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

    bool BarkState::validateEvents( const vector<BarkLineDef>& listLine, vector_reference<const utf8* const> listEvent, const utf8* pOwnerName )
    {
        bool                  bValid = true;
        vector<hashed_string> listKnown;
        for ( const utf8* pEvent : listEvent )
        {
            listKnown.push_back( hashed_string( pEvent ) );
            if ( VectorUtil::findBy<&BarkLineDef::_event>( listLine, listKnown.back() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "Bark.LineMissing", "'%#' 의 대사 표에 사건 '%#' 의 줄이 없습니다", pOwnerName, pEvent );
            bValid = false;
        }
        for ( const BarkLineDef& line : listLine )
        {
            if ( VectorUtil::contains( listKnown, line._event ) )
                continue;
            SW_LOG_ERROR_ID( "Bark.EventUnknown", "'%#' 의 대사 '%#' 가 아무도 내지 않는 사건 '%#' 를 기다립니다", pOwnerName, line._lineID.c_str(), line._event.c_str() );
            bValid = false;
        }
        return bValid;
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
