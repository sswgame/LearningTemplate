#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRecord.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    void DialogueRecord::addLine( const string& speaker, const string& text, uint32 nodeID )
    {
        VectorUtil::pushKeepingLast( _backlogs, DialogueRunnerLine{ speaker, text, nodeID }, kMaxBacklogLines );
    }

    bool DialogueRecord::hasSeen( uint32 nodeID ) const
    {
        return VectorUtil::contains( _seenNodes, nodeID );
    }

    void DialogueRecord::markSeen( uint32 nodeID )
    {
        if ( hasSeen( nodeID ) == false )
            _seenNodes.push_back( nodeID );
    }

    optional<DialogueCheckRecord> DialogueRecord::findCheck( uint32 nodeID ) const
    {
        const DialogueCheckRecord* pCheck = VectorUtil::findBy<&DialogueCheckRecord::_nodeID>( _checks, nodeID );
        if ( pCheck == nullptr )
            return nullopt;
        return *pCheck;
    }

    void DialogueRecord::setCheck( const DialogueCheckRecord& check )
    {
        for ( DialogueCheckRecord& stored : _checks )
        {
            if ( stored._nodeID == check._nodeID )
            {
                stored = check;
                return;
            }
        }
        _checks.push_back( check );
    }

    void DialogueRecord::recordWrongPresent( int32 penalty )
    {
        ++_wrongPresentCount;
        _lostTrust += penalty;
    }

    DialogueChapterStats DialogueRecord::computeStats() const
    {
        DialogueChapterStats stats;
        for ( const DialogueChoiceRecord& choice : _choiceList )
        {
            ++stats._choiceCount;
            if ( choice._choiceIndex < 0 )
                ++stats._silentCount;
            if ( choice._bRemember )
                ++stats._rememberedCount;
        }
        for ( const DialogueCheckRecord& check : _checks )
        {
            if ( check._bSuccess )
                ++stats._passedCheckCount;
            else
                ++stats._failedCheckCount;
        }
        stats._pressCount        = _pressCount;
        stats._wrongPresentCount = _wrongPresentCount;
        return stats;
    }

    void DialogueRecord::clear()
    {
        _backlogs.clear();
        _seenNodes.clear();
        _choiceList.clear();
        _checks.clear();
        _evidence.clear();
        _lostTrust         = 0;
        _pressCount        = 0;
        _wrongPresentCount = 0;
        _markedStatement   = 0;
    }

    bool DialogueRecord::isConsistent() const
    {
        const bool bNegativeCount = _lostTrust < 0 || _pressCount < 0 || _wrongPresentCount < 0;
        if ( bNegativeCount || _backlogs.size() > kMaxBacklogLines )
            return false;
        return _evidence.isConsistent() && VectorUtil::findDuplicate( _seenNodes ) == nullptr;
    }
} // namespace sw
