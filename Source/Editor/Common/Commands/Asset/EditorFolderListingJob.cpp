#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorFolderListingJob.h"

#include "Editor/Common/Commands/Asset/EditorFolderListing.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Content/AssetPaths.h"

namespace sw::editor
{
    void EditorFolderListingJob::request( const AbsolutePath& folderAbs, bool bRecursive )
    {
        EditorFolderListingInput input;
        input._folder     = folderAbs;
        input._bRecursive = bRecursive;

        const uint32            generation  = beginRequest( std::move( input ) );
        const AssetPaths* const pAssetPaths = &editor::getSubsystem<AssetPaths>(); // 워커는 서비스를 찾지 않는다 — 여기서 넘긴다
        submitJob( "EditorFolderListing",
                   SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorFolderListingJob::runJob ),
                   MakeTaskArgs( _pState, generation, pAssetPaths ) );
    }

    void EditorFolderListingJob::runJob( const TaskArgs& args )
    {
        const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
        const uint32            generation = args.get<uint32>( 1 );

        EditorFolderListingInput input;
        if ( readInput( pState, generation, input ) == false )
            return;

        vector<EditorFolderListingEntry> listEntry;
        const StopToken                  stopToken = readStopSignal( pState );
        EditorFolderListing::collectFolderListing( *args.get<const AssetPaths*>( 2 ), input._folder, listEntry, input._bRecursive, stopToken );
        if ( stopToken.isStopRequested() )
            return;

        publish( pState, generation, std::move( listEntry ) );
    }
} // namespace sw::editor
