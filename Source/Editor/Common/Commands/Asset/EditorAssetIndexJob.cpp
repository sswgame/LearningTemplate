#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorAssetIndexJob.h"

#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Common/Commands/Asset/EditorDataTableCommands.h"
#include "Editor/Common/Commands/Asset/EditorFolderListing.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Content/AssetPaths.h"

namespace sw::editor
{
    void EditorAssetIndexJob::request()
    {
        const uint32 generation = beginRequest( {} );
        // 경로 상태는 여기(에디터 스레드)서 찾아 넘긴다 — 워커는 에디터 서비스 범위를 읽지 않는다.
        const AssetPaths* const pAssetPaths = &editor::getSubsystem<AssetPaths>();
        // 에디터의 에셋 색인이 찼으면 그것에서 바로 낸다(피커와 같은 규칙 — 첫 전체 스캔 전에만 디스크를 걷는다). 결과는 다음 `take` 가 꺼낸다.
        const EditorAssetIndex* const pIndex = EditorAssetClassifier::findReadyIndex();
        if ( pIndex != nullptr )
        {
            vector<EditorAssetIndexEntry> listEntry;
            EditorAssetClassifier::collectEntries( *pAssetPaths, *pIndex, listEntry );
            publish( _pState, generation, std::move( listEntry ) );
            return;
        }
        submitJob( "EditorAssetIndex",
                   SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorAssetIndexJob::runJob ),
                   MakeTaskArgs( _pState, generation, pAssetPaths ) );
    }

    void EditorAssetIndexJob::runJob( const TaskArgs& args )
    {
        const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
        const uint32            generation = args.get<uint32>( 1 );

        EditorBackgroundNoInput input;
        if ( readInput( pState, generation, input ) == false )
            return;

        vector<EditorAssetIndexEntry> listEntry;
        const StopToken               stopToken = readStopSignal( pState );
        EditorAssetClassifier::collectEntries( *args.get<const AssetPaths*>( 2 ), listEntry, stopToken );
        if ( stopToken.isStopRequested() )
            return;

        publish( pState, generation, std::move( listEntry ) );
    }

    void EditorAssetKindCountJob::request()
    {
        const uint32            generation  = beginRequest( {} );
        const AssetPaths* const pAssetPaths = &editor::getSubsystem<AssetPaths>(); // 워커는 서비스를 찾지 않는다 — 여기서 넘긴다
        // 에셋 색인이 찼으면 그것으로 센다(첫 전체 스캔 전에만 디스크를 걷는다 — `EditorAssetClassifier::findReadyIndex`).
        const EditorAssetIndex* const pIndex = EditorAssetClassifier::findReadyIndex();
        if ( pIndex != nullptr )
        {
            EditorAssetKindCounts counts{};
            EditorAssetClassifier::collectKindCounts( *pAssetPaths, *pIndex, counts );
            publish( _pState, generation, std::move( counts ) );
            return;
        }
        submitJob( "EditorAssetKindCount",
                   SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorAssetKindCountJob::runJob ),
                   MakeTaskArgs( _pState, generation, pAssetPaths ) );
    }

    void EditorAssetKindCountJob::runJob( const TaskArgs& args )
    {
        const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
        const uint32            generation = args.get<uint32>( 1 );

        EditorBackgroundNoInput input;
        if ( readInput( pState, generation, input ) == false )
            return;

        EditorAssetKindCounts counts{};
        const StopToken       stopToken = readStopSignal( pState );
        EditorAssetClassifier::collectKindCounts( *args.get<const AssetPaths*>( 2 ), counts, stopToken );
        if ( stopToken.isStopRequested() )
            return;

        publish( pState, generation, std::move( counts ) );
    }

    void EditorFolderListingJob::request( const AbsolutePath& folderAbs, const ScanDepth depth )
    {
        EditorFolderListingInput input;
        input._folder = folderAbs;
        input._depth  = depth;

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
        EditorFolderListing::collectFolderListing( *args.get<const AssetPaths*>( 2 ), input._folder, listEntry, input._depth, stopToken );
        if ( stopToken.isStopRequested() )
            return;

        publish( pState, generation, std::move( listEntry ) );
    }

    void EditorGameDataScanJob::request()
    {
        const uint32 generation = beginRequest( EditorDataTableCommands::collectGameDataFolderPaths() );
        submitJob( "EditorGameDataScan",
                   SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorGameDataScanJob::runJob ),
                   MakeTaskArgs( _pState, generation ) );
    }

    void EditorGameDataScanJob::runJob( const TaskArgs& args )
    {
        const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
        const uint32            generation = args.get<uint32>( 1 );

        vector<DiskPath> listDataFolder;
        if ( readInput( pState, generation, listDataFolder ) == false )
            return;

        const StopToken stopToken = readStopSignal( pState );
        if ( stopToken.isStopRequested() )
            return;
        vector<GameDataFileEntry> listEntry;
        vector<GameDataFileEntry> listFolderEntry;
        for ( const DiskPath& dataFolder : listDataFolder )
        {
            // 표시용 목록이다 — data 폴더가 없으면 빈 목록이 맞고, 도중에 멈춘 목록은 경로와 함께 알린 뒤 모은 데까지 보인다.
            (void)EditorDataTableCommands::collectGameDataFiles( dataFolder, listFolderEntry );
            listEntry.insert( listEntry.end(), listFolderEntry.begin(), listFolderEntry.end() );
        }

        if ( stopToken.isStopRequested() )
            return;
        publish( pState, generation, std::move( listEntry ) );
    }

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
