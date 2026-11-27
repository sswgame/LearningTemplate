#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorLocalizationLoadJob.h"

#include "Editor/Common/Commands/Asset/EditorDataTableCommands.h"

namespace sw::editor
{
    void EditorLocalizationLoadJob::request( string_view projectPath )
    {
        const uint32 generation = beginRequest( string( projectPath ) );
        submitJob( "EditorLocalizationLoad",
                   SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorLocalizationLoadJob::runJob ),
                   MakeTaskArgs( _pState, generation ) );
    }

    void EditorLocalizationLoadJob::runJob( const TaskArgs& args )
    {
        const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
        const uint32            generation = args.get<uint32>( 1 );

        string projectPath;
        if ( readInput( pState, generation, projectPath ) == false )
            return;

        const StopToken stopToken = readStopSignal( pState );
        if ( stopToken.isStopRequested() )
            return; // 종료가 시작됐다 — 읽기를 시작하지 않는다
        // 읽지 못한 테이블은 경고가 남고 그 칸만 빈다 — 나머지는 그대로 보인다(저장은 그 파일을 덮지 않는다).
        LocalizationSheet sheet;
        (void)EditorDataTableCommands::loadLocalizationProject( projectPath, sheet ); // 읽지 못한 테이블은 경고로 남고 그 칸만 빈다

        if ( stopToken.isStopRequested() )
            return;
        publish( pState, generation, std::move( sheet ) );
    }
} // namespace sw::editor
