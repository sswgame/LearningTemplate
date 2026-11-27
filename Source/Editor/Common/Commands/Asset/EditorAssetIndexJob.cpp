#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorAssetIndexJob.h"

#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Commands/Asset/EditorAssetClassifier.h"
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
        if ( const EditorAssetIndex* const pIndex = EditorAssetClassifier::findReadyIndex(); pIndex != nullptr )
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
} // namespace sw::editor
