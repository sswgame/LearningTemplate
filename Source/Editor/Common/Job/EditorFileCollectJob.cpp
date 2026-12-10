#include "pch.h"

#include "Editor/Common/Job/EditorFileCollectJob.h"

#include "Core/File/FileUtil.h"

namespace sw::editor
{
    void EditorFileCollectJob::request( const vector<DiskPath>& listFolder, string_view extension, const ScanDepth depth )
    {
        EditorFileCollectInput input;
        input._listFolder = listFolder;
        input._extension  = string{ extension };
        input._depth      = depth;

        const uint32 generation = beginRequest( std::move( input ) );
        submitJob( "EditorFileCollect",
                   SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorFileCollectJob::runJob ),
                   MakeTaskArgs( _pState, generation ) );
    }

    void EditorFileCollectJob::runJob( const TaskArgs& args )
    {
        const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
        const uint32            generation = args.get<uint32>( 1 );

        EditorFileCollectInput input;
        if ( readInput( pState, generation, input ) == false )
            return;

        vector<DiskPath> listFile;
        vector<DiskPath> listFolderFile;
        // 표시용 목록이다 — 폴더가 없으면 빈 목록이 맞고, 도중에 멈춘 목록은 collectFiles 가 경로와 함께 알린 뒤 모은 데까지 보인다.
        const StopToken stopToken = readStopSignal( pState );
        for ( const DiskPath& folder : input._listFolder )
        {
            listFolderFile.clear();
            (void)FileUtil::collectFiles( folder, input._extension, listFolderFile, input._depth, stopToken );
            if ( stopToken.isStopRequested() )
                return; // 종료가 시작돼 훑기가 멈췄다 — 짧은 목록을 싣지 않는다
            listFile.insert( listFile.end(), listFolderFile.begin(), listFolderFile.end() );
        }

        publish( pState, generation, std::move( listFile ) );
    }
} // namespace sw::editor
