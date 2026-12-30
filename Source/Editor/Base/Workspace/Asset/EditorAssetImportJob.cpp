#include "pch.h"

#include "Editor/Base/Workspace/Asset/EditorAssetImportJob.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"

namespace sw::editor
{
    // ======================================================================
    // EditorAssetImportJob
    // ======================================================================

    EditorAssetImportJob::EditorAssetImportJob()
        : EditorBackgroundJob{}
        , _cancel{}
        , _pInputIndex{ make_shared<AssetImportInputIndex>() }
    {
    }

    vector<vector<uint32>> EditorAssetImportJob::planBatches( const vector<EditorAssetImportItem>& listItem )
    {
        vector<vector<uint32>>                   listBatch;
        vector<AssetSourceBatchImporterFunction> listImporter;
        for ( uint32 itemIndex = 0; itemIndex < static_cast<uint32>( listItem.size() ); ++itemIndex )
        {
            if ( listItem[itemIndex]._pfnImport == nullptr )
                continue;
            const optional<size_t> found = VectorUtil::findIndex( listImporter, listItem[itemIndex]._pfnImport );
            if ( found.has_value() == false )
            {
                listImporter.push_back( listItem[itemIndex]._pfnImport );
                listBatch.emplace_back();
            }
            listBatch[found.value_or( listBatch.size() - 1 )].push_back( itemIndex );
        }
        return listBatch;
    }

    bool EditorAssetImportJob::request( vector<EditorAssetImportItem> listItem, const AssetPaths& assetPaths, TaskSubsystem* pTaskManager )
    {
        if ( isPending() )
            return false;

        EditorAssetImportInput input;
        input._listItem     = std::move( listItem );
        input._pAssetPaths  = &assetPaths;
        input._pTaskManager = pTaskManager;
        input._pInputIndex  = _pInputIndex;
        _cancel             = StopSource{};
        input._cancel       = _cancel.getToken();

        start<&EditorAssetImportJob::run>( "EditorAssetImport", std::move( input ) );
        return true;
    }

    void EditorAssetImportJob::cancel()
    {
        _cancel.requestStop();
    }

    optional<EditorAssetImportResult> EditorAssetImportJob::run( const EditorAssetImportInput& input, const StopToken& stopToken )
    {
        // 종료 신호는 사용자 취소와 같이 다룬다 — 도는 임포트는 끝내고 남은 원본은 건너뛴다(원본마다 임포트는 중간에 끊을 수 없다).
        optional<EditorAssetImportResult> result{ std::in_place };
        result->_listItem.resize( input._listItem.size() );
        for ( size_t index = 0; index < input._listItem.size(); ++index )
        {
            result->_listItem[index]._relativePath = input._listItem[index]._relativePath;
        }

        // 바뀐 파일을 입력으로 적은 원본(곁 파일 · 팩 입력 · 외부 버퍼를 읽는 원본)은 가져간 쪽이 그 원본의 임포터로 올린다. 역참조는 첫 잡에서 한 번 짓는다(트리의 스탬프를 읽는다).
        AssetImportInputIndex& inputIndex = *input._pInputIndex;
        if ( inputIndex.isBuilt() == false && inputIndex.rebuild( *input._pAssetPaths, stopToken ) == false )
            SW_LOG_INFO_ID( "EditorAssetImportJob.InputIndexPartial", "Import input index stopped before reading every import stamp - sources that read a changed input may wait for a full import" );
        for ( size_t index = 0; index < input._listItem.size(); ++index )
        {
            inputIndex.findDependents( input._listItem[index]._relativePath, result->_listDependent );
            if ( input._listItem[index]._pfnImport != nullptr )
                continue;
            // 바뀐 입력은 역참조를 찾으면 끝이다(묶음에 들지 않는다). 캐시는 올린 쪽이 이미 다시 읽었다.
            result->_listItem[index]._bRan     = true;
            result->_listItem[index]._bHandled = true;
        }

        for ( const vector<uint32>& listBatchItem : planBatches( input._listItem ) )
        {
            AssetSourceBatch batch{ *input._pAssetPaths, input._pTaskManager };
            batch._control._cancel   = input._cancel;
            batch._control._shutdown = stopToken;
            for ( const uint32 itemIndex : listBatchItem )
            {
                batch._listItem.push_back( AssetSourceBatchItem{ input._listItem[itemIndex]._relativePath } );
            }
            if ( batch._control.isCanceled() == false )
                input._listItem[listBatchItem[0]]._pfnImport( batch );
            for ( const AbsolutePath& digestPath : batch._listDigestPath )
            {
                inputIndex.refreshRecord( digestPath ); // 이 묶음이 고쳐 쓴 기록만 다시 읽는다
            }
            for ( size_t index = 0; index < listBatchItem.size(); ++index )
            {
                result->_listItem[listBatchItem[index]] = std::move( batch._listItem[index] ); // 건너뛴 원본은 호출한 쪽이 다시 요청한다(`_bRan == false`)
            }
        }
        for ( const AssetSourceBatchItem& itemResult : result->_listItem )
        {
            result->_bCanceled = result->_bCanceled || itemResult._bRan == false;
        }
        return result;
    }
} // namespace sw::editor
