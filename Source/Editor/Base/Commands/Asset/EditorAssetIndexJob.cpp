#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Base/Commands/Asset/EditorFolderListing.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw::editor
{
    EditorAssetScanInput EditorAssetScanInput::capture()
    {
        // 경로 상태 · 색인은 여기(에디터 스레드)서 읽어 넘긴다 — 워커는 에디터 서비스 범위를 읽지 않는다.
        EditorAssetScanInput input{};
        input._pAssetPaths = &editor::EditorSubsystem::getSubsystem<AssetPaths>();
        // 에디터의 에셋 색인이 찼으면 그것을 분류한다(피커와 같은 규칙 — 첫 전체 스캔 전에만 디스크를 걷는다).
        const EditorAssetIndex* const pIndex = EditorAssetClassifier::findReadyIndex();
        if ( pIndex != nullptr )
            pIndex->collectDisplayPaths( input._listIndexedPath.emplace() );
        return input;
    }

    void EditorAssetScanInput::collectEntries( vector<EditorAssetIndexEntry>& outListEntry, const StopToken& stopToken ) const
    {
        if ( _listIndexedPath.has_value() )
            EditorAssetClassifier::classifyAssets( *_listIndexedPath, outListEntry, stopToken );
        else
            EditorAssetClassifier::collectEntries( *_pAssetPaths, outListEntry, stopToken );
    }

    void EditorAssetIndexJob::request()
    {
        start<&EditorAssetIndexJob::collect>( "EditorAssetIndex", EditorAssetScanInput::capture() );
    }

    optional<vector<EditorAssetIndexEntry>> EditorAssetIndexJob::collect( const EditorAssetScanInput& input, const StopToken& stopToken )
    {
        vector<EditorAssetIndexEntry> listEntry;
        input.collectEntries( listEntry, stopToken );
        if ( stopToken.isStopRequested() )
            return nullopt;
        return listEntry;
    }

    void EditorAssetTypeCountJob::request()
    {
        start<&EditorAssetTypeCountJob::collect>( "EditorAssetTypeCount", EditorAssetScanInput::capture() );
    }

    optional<EditorAssetTypeCounts> EditorAssetTypeCountJob::collect( const EditorAssetScanInput& input, const StopToken& stopToken )
    {
        EditorAssetTypeCounts counts{};
        if ( input._listIndexedPath.has_value() )
            EditorAssetClassifier::collectTypeCounts( *input._listIndexedPath, counts );
        else
            EditorAssetClassifier::collectTypeCounts( *input._pAssetPaths, counts, stopToken );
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
