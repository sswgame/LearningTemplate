#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorAssetKindCountJob.h"

#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Content/AssetPaths.h"

namespace sw::editor
{
    void EditorAssetKindCountJob::request()
    {
        const uint32            generation  = beginRequest( {} );
        const AssetPaths* const pAssetPaths = &editor::getSubsystem<AssetPaths>(); // 워커는 서비스를 찾지 않는다 — 여기서 넘긴다
        // 에셋 색인이 찼으면 그것으로 센다(첫 전체 스캔 전에만 디스크를 걷는다 — `EditorAssetClassifier::findReadyIndex`).
        if ( const EditorAssetIndex* const pIndex = EditorAssetClassifier::findReadyIndex(); pIndex != nullptr )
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
} // namespace sw::editor
