/**
 * @file SceneDocumentTestAccess.h
 * @brief 테스트가 `SceneDocument` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#if defined( SW_SHIPPING )
    #error "SceneDocumentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SceneDocumentTestAccess @brief `SceneDocument` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneDocumentTestAccess
    {
        static bool writeStreamingCellContent( const vector<SceneDocument::GameObjectNode>& listNode, vector<uint8>& outBytes ) { return SceneDocument::writeStreamingCellContent( listNode, outBytes ); }
        static bool writeSavedNodes( const vector<SceneDocument::GameObjectNode>& listNode, vector<uint8>& outBytes ) { return SceneDocument::writeSavedNodes( listNode, outBytes ); }
        static bool readSavedNodes( const uint8* pData, uint64 size, vector<SceneDocument::GameObjectNode>& outListNode, string_view sourcePath, uint64 wideFileID = 0 ) { return SceneDocument::readSavedNodes( pData, size, outListNode, sourcePath, wideFileID ); }
    };
} // namespace sw
