#include "pch.h"

#include "Dev/Engine/World/Scene/StreamingCellPreview.h"

#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"

#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"

namespace sw
{
    bool StreamingCellPreview::rebuild( Scene& scene, StreamingCellPreview& outPreview )
    {
        outPreview = StreamingCellPreview{};
        if ( scene.getSceneSettings()._bStreaming == false )
        {
            SW_LOG_ERROR_ID( "SceneCellSplitter.StreamingCellPreviewDoes", "Streaming cell preview: '%#' does not stream", scene.getName().c_str() );
            return false;
        }
        SceneDocument doc{};
        if ( scene.serializeToDocument( doc ) == false )
        {
            SW_LOG_ERROR_ID( "SceneCellSplitter.StreamingCellPreviewCould", "Streaming cell preview: '%#' could not be written as a document", scene.getName().c_str() );
            return false;
        }
        // 문서의 파일 id 는 씬이 들고 있는 표(런타임 id → 파일 id)에서 왔다 — 뒤집어 열린 씬의 오브젝트로 되돌린다.
        ObjectSavedIDMap mapSavedID;
        scene.collectSavedIDMap( mapSavedID );
        unordered_map<uint64, uint64> mapObjectIDByFileID;
        mapObjectIDByFileID.reserve( mapSavedID.size() );
        for ( const auto& [objectID, fileID] : mapSavedID )
        {
            mapObjectIDByFileID.emplace( fileID, objectID );
        }
        const auto toObjectID = [&mapObjectIDByFileID]( uint64 fileID )
        {
            const auto objectIt = mapObjectIDByFileID.find( fileID );
            return objectIt != mapObjectIDByFileID.end() ? objectIt->second : uint64{ 0 };
        };

        vector<StreamingCellReference> listViolation;
        if ( SceneCellSplitter::split( scene.getSceneEngineSubsystems(), doc, scene.getName(), &listViolation ) == false )
        {
            if ( listViolation.empty() )
                return false; // 나누지 못한 이유는 쿠커가 로그에 남겼다
            for ( const StreamingCellReference& violation : listViolation )
            {
                outPreview._listViolation.push_back( StreamingCellReference{ toObjectID( violation._fromObjectID ), toObjectID( violation._toObjectID ) } );
            }
            return true;
        }
        for ( const SceneDocument::GameObjectNode& gameObjectNode : doc._listGameObjectNode )
        {
            // 쿠커가 만든 씬 오브젝트(HLOD 대리, 조각의 `_hlodFileID`)는 열린 씬에 없으므로 뺀다.
            const uint64 objectID = toObjectID( gameObjectNode._fileID );
            if ( objectID != 0 )
                outPreview._listAlwaysLoadedID.push_back( objectID );
        }
        for ( const SceneDocument::StreamingCell& cell : doc._listStreamingCell )
        {
            Cell& previewCell = outPreview._listCell.emplace_back();
            previewCell._cell = cell._cell;
            for ( const SceneDocument::GameObjectNode& gameObjectNode : cell._listGameObjectNode )
            {
                previewCell._listObjectID.push_back( toObjectID( gameObjectNode._fileID ) );
            }
        }
        return true;
    }
} // namespace sw
