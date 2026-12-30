#include "pch.h"

#include "Editor/Panels/Session/Autosave/Model/RecoveredSceneViewModel.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Base/Commands/Scene/EditorAutosaveSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    void RecoveredSceneViewModel::gather( State& outState )
    {
        const EditorAutosaveSubsystem& autosave = editor::EditorSubsystem::getSubsystem<EditorAutosaveSubsystem>();
        outState._listRow.clear();
        const int64 nowTicks = FileUtil::getCurrentFileWriteTime();
        for ( const EditorAutosaveSubsystem::Entry& entry : autosave.getRecoverable() )
        {
            Row row{};
            row._sceneID    = entry._sourceID.empty() ? string( "Untitled (never saved)" ) : entry._sourceID;
            row._savedAge   = formatSavedAge( entry._savedTicks, nowTicks );
            row._copyCount  = entry._generationCount;
            row._refusal    = entry._refusal;
            row._snapshotID = entry._snapshotID;
            outState._listRow.push_back( std::move( row ) );
        }
        outState._listDocumentRow.clear();
        for ( const EditorDocumentAutosaveEntry& entry : autosave.getRecoverableDocuments() )
        {
            DocumentRow row{};
            row._documentPath = entry._documentPath;
            row._savedAge     = formatSavedAge( entry._savedTicks, nowTicks );
            row._refusal      = entry._refusal;
            row._copyPath     = string( entry._textAbs.str() );
            outState._listDocumentRow.push_back( std::move( row ) );
        }
    }

    void RecoveredSceneViewModel::restoreDocument( const uint32 rowIndex )
    {
        (void)editor::EditorSubsystem::getSubsystem<EditorAutosaveSubsystem>().restoreDocument( rowIndex ); // 거절 이유는 restoreDocument 가 알린다
    }

    void RecoveredSceneViewModel::discardDocument( const DocumentRow& row )
    {
        (void)editor::EditorSubsystem::getSubsystem<EditorAutosaveSubsystem>().discardDocument( row._copyPath ); // 없으면 그 사이 지웠거나 복원한 줄이다
    }

    void RecoveredSceneViewModel::restore( const uint32 rowIndex )
    {
        (void)editor::EditorSubsystem::getSubsystem<EditorAutosaveSubsystem>().requestRestore( rowIndex ); // 여는 일은 게임 단계가 한다(거절 이유는 그때 알린다). 범위 밖이면 그린 줄이 아니다
    }

    void RecoveredSceneViewModel::discard( const Row& row )
    {
        (void)editor::EditorSubsystem::getSubsystem<EditorAutosaveSubsystem>().discard( row._snapshotID ); // 없으면 그 사이 지웠거나 복원한 줄이다
    }

    string RecoveredSceneViewModel::formatSavedAge( const int64 savedTicks, const int64 nowTicks )
    {
        if ( savedTicks <= 0 )
            return string( "-" );
        const int64                              seconds = ( nowTicks - savedTicks ) / FileUtil::kFileTimeTicksPerSecond;
        StringBuilder<constant::buffer::kMax256> text;
        if ( seconds < constant::time::kSecondsPerMinute )
            text.appendFormat( "%# s ago", seconds < 0 ? 0 : seconds );
        else if ( seconds < constant::time::kSecondsPerHour )
            text.appendFormat( "%# min ago", seconds / constant::time::kSecondsPerMinute );
        else
            text.appendFormat( "%# h ago", seconds / constant::time::kSecondsPerHour );
        return text.toString();
    }
} // namespace sw::editor
