/**
 * @file SceneDocumentTestAccess.h
 * @brief 테스트가 `SceneDocument` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SceneDocumentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SceneDocumentTestAccess @brief `SceneDocument` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneDocumentTestAccess
    {
        static constexpr const utf8* kWriteStreamingCellContent = "writeStreamingCellContent";
        static constexpr const utf8* kWriteSavedNodes = "writeSavedNodes";
        static constexpr const utf8* kReadSavedNodes = "readSavedNodes";

        static bool writeStreamingCellContent( const vector<SceneDocument::GameObjectNode>& listNode, vector<uint8>& outBytes ) { return test::ReflectedMethod<bool( const vector<SceneDocument::GameObjectNode>&, vector<uint8>& )>::callStatic<SceneDocument>( kWriteStreamingCellContent, listNode, outBytes ); }
        static bool writeSavedNodes( const vector<SceneDocument::GameObjectNode>& listNode, vector<uint8>& outBytes ) { return test::ReflectedMethod<bool( const vector<SceneDocument::GameObjectNode>&, vector<uint8>& )>::callStatic<SceneDocument>( kWriteSavedNodes, listNode, outBytes ); }
        static bool readSavedNodes( const uint8* pData, uint64 size, vector<SceneDocument::GameObjectNode>& outListNode, string_view sourcePath, uint64 wideFileID = 0 ) { return test::ReflectedMethod<bool( const uint8*, uint64, vector<SceneDocument::GameObjectNode>&, string_view, uint64 )>::callStatic<SceneDocument>( kReadSavedNodes, pData, size, outListNode, sourcePath, wideFileID ); }
    };
} // namespace sw
