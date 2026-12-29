#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Base/Commands/Asset/EditorFolderListing.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw::editor
{
    void EditorAssetIndexJob::request()
    {
        // 경로 상태는 여기(에디터 스레드)서 찾아 넘긴다 — 워커는 에디터 서비스 범위를 읽지 않는다.
        const AssetPaths* const pAssetPaths = &editor::EditorSubsystem::getSubsystem<AssetPaths>();
        // 에디터의 에셋 색인이 찼으면 그것에서 바로 낸다(피커와 같은 규칙 — 첫 전체 스캔 전에만 디스크를 걷는다). 결과는 다음 `take` 가 꺼낸다.
        const EditorAssetIndex* const pIndex = EditorAssetClassifier::findReadyIndex();
        if ( pIndex == nullptr )
        {
            start<&EditorAssetIndexJob::collect>( "EditorAssetIndex", pAssetPaths );
            return;
        }
        const uint32                  generation = beginRequest( pAssetPaths );
        vector<EditorAssetIndexEntry> listEntry;
        EditorAssetClassifier::collectEntries( *pAssetPaths, *pIndex, listEntry );
        publish( _pState, generation, std::move( listEntry ) );
    }

    optional<vector<EditorAssetIndexEntry>> EditorAssetIndexJob::collect( const AssetPaths* const& pAssetPaths, const StopToken& stopToken )
    {
        vector<EditorAssetIndexEntry> listEntry;
        EditorAssetClassifier::collectEntries( *pAssetPaths, listEntry, stopToken );
        if ( stopToken.isStopRequested() )
            return nullopt;
        return listEntry;
    }

    void EditorAssetTypeCountJob::request()
    {
        const AssetPaths* const pAssetPaths = &editor::EditorSubsystem::getSubsystem<AssetPaths>(); // 워커는 서비스를 찾지 않는다 — 여기서 넘긴다
        // 에셋 색인이 찼으면 그것으로 센다(첫 전체 스캔 전에만 디스크를 걷는다 — `EditorAssetClassifier::findReadyIndex`).
        const EditorAssetIndex* const pIndex = EditorAssetClassifier::findReadyIndex();
        if ( pIndex == nullptr )
        {
            start<&EditorAssetTypeCountJob::collect>( "EditorAssetTypeCount", pAssetPaths );
            return;
        }
        const uint32          generation = beginRequest( pAssetPaths );
        EditorAssetTypeCounts counts{};
        EditorAssetClassifier::collectTypeCounts( *pIndex, counts );
        publish( _pState, generation, std::move( counts ) );
    }

    optional<EditorAssetTypeCounts> EditorAssetTypeCountJob::collect( const AssetPaths* const& pAssetPaths, const StopToken& stopToken )
    {
        EditorAssetTypeCounts counts{};
        EditorAssetClassifier::collectTypeCounts( *pAssetPaths, counts, stopToken );
        if ( stopToken.isStopRequested() )
            return nullopt;
        return counts;
    }

    optional<vector<EditorFolderListingEntry>> EditorFolderListingInput::collect( const EditorFolderListingInput& input, const StopToken& stopToken )
    {
        vector<EditorFolderListingEntry> listEntry;
        EditorFolderListing::collectFolderListing( *input._pAssetPaths, input._folder, listEntry, input._depth, stopToken );
        if ( stopToken.isStopRequested() )
            return nullopt;
        return listEntry;
    }
} // namespace sw::editor
