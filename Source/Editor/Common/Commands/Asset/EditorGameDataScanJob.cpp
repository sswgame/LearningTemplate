#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorGameDataScanJob.h"

#include "Editor/Common/Commands/Asset/EditorDataTableCommands.h"

namespace sw::editor
{
    void EditorGameDataScanJob::request()
    {
        const uint32 generation = beginRequest( EditorDataTableCommands::getGameDataFolderPath() );
        submitJob( "EditorGameDataScan",
                   SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorGameDataScanJob::runJob ),
                   MakeTaskArgs( _pState, generation ) );
    }

    void EditorGameDataScanJob::runJob( const TaskArgs& args )
    {
        const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
        const uint32            generation = args.get<uint32>( 1 );

        DiskPath dataFolder;
        if ( readInput( pState, generation, dataFolder ) == false )
            return;

        const StopToken stopToken = readStopSignal( pState );
        if ( stopToken.isStopRequested() )
            return;
        vector<GameDataFileEntry> listEntry;
        // 표시용 목록이다 — data 폴더가 없으면 빈 목록이 맞고, 도중에 멈춘 목록은 경로와 함께 알린 뒤 모은 데까지 보인다.
        (void)EditorDataTableCommands::collectGameDataFiles( dataFolder, listEntry );

        if ( stopToken.isStopRequested() )
            return;
        publish( pState, generation, std::move( listEntry ) );
    }
} // namespace sw::editor
