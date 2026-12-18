#include "pch.h"

#include "Engine/Sequencer/SequenceDiagnosticRegistry.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( SequenceDiagnosticRegistration::getEntries, const SequenceDiagnosticRegistration, "SequenceDiagnosticRegistry", RegistrationOrder::Insertion, true )

    SequencePlaybackHistory::SequencePlaybackHistory()
        : _listEntry{}
        , _recordedCount{ 0 }
    {
    }

    void SequencePlaybackHistory::record( SequenceHistoryKind kind, int32 frame, uint32 bindingID, string_view name, uint8 detail )
    {
        if constexpr ( build::kShipping == false )
        {
            SequenceHistoryEntry entry;
            entry._name.assignTruncated( name ); // 진단 표시 글이라 글자 경계에서 자르고 표지를 붙인다
            entry._binding = bindingID;
            entry._frame   = frame;
            entry._kind    = kind;
            entry._detail  = detail;
            _listEntry.push( entry );
            ++_recordedCount;
        }
        else
        {
            (void)kind;
            (void)frame;
            (void)bindingID;
            (void)name;
            (void)detail;
        }
    }

    void SequencePlaybackHistory::clear()
    {
        _listEntry.clear();
    }

    const SequenceHistoryEntry& SequencePlaybackHistory::getEntry( uint32 index ) const
    {
        // 링의 첨자 검사는 배포에서 빠진다. 감시 값 · 디버거가 범위 밖을 물으면 모든 빌드에서 멈춘다.
        if ( index >= _listEntry.size() )
            reportFatalError( "Sequence history entry %# is outside %# entries", index, _listEntry.size() );
        return _listEntry[index];
    }

    const SequenceHistoryEntry* SequencePlaybackHistory::findLatest() const
    {
        return _listEntry.empty() ? nullptr : &_listEntry.back();
    }

    uint32 SequencePlaybackHistory::countKind( SequenceHistoryKind kind ) const
    {
        uint32 kindCount = 0;
        for ( const SequenceHistoryEntry& entry : _listEntry )
        {
            kindCount += entry._kind == kind ? 1u : 0u;
        }
        return kindCount;
    }
} // namespace sw
