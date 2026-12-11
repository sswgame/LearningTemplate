#include "pch.h"

#include "Editor/Panels/SourceControl/Model/SourceControlChangesViewModel.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Common/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    EditorSourceControlSubsystem& SourceControlChangesViewModel::getSourceControl()
    {
        return editor::getSubsystem<EditorSourceControlSubsystem>();
    }

    EditorSourceControlSubsystem* SourceControlChangesViewModel::findSourceControl()
    {
        const bool bEditorActive = editor::isEditorShellActive();
        return bEditorActive ? &editor::getSubsystem<EditorSourceControlSubsystem>() : nullptr;
    }

    namespace
    {
        struct SourceControlDevCommandsInternal
        {
            /** @brief `sourcecontrol.history <저장소 기준 경로>`: 파일 하나의 최근 커밋을 읽는다(History 단추와 같다. 바뀌지 않은 파일도 된다). */
            static DevCommandResult runHistory( const vector<string>& listArgument )
            {
                string                              reply;
                EditorSourceControlSubsystem* const pSourceControl = SourceControlChangesViewModel::findSourceControl();
                if ( listArgument.size() != 1 || pSourceControl == nullptr )
                    return DevCommandFailure::invalidArguments();
                if ( pSourceControl->requestHistory( listArgument[0] ) )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "reading history of %#", listArgument[0] );
                    reply = string( replyBuilder.view() );
                }
                else
                {
                    return DevCommandFailure::make( "source control does not track changes (no git)" );
                }
                return DevCommandReply::ok( reply );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SourceControlHistory, "sourcecontrol.history", "sourcecontrol.history <repository path>", "Read the last commits of one file into the Changes window",
                    &SourceControlDevCommandsInternal::runHistory );
} // namespace sw::editor
