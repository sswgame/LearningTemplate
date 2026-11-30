#include "pch.h"

#include "Editor/Common/Workspace/EditorDragPayload.h"

#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/PathText.h"
#include "Core/Hash/StableHash.h"

#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorDragPayloadInternal
        {
            /** @brief 페이로드 이름 표입니다(종류마다 id → 이름). 에디터 범위 상태 저장소가 소유한다. */
            struct NameState
            {
                EnumArray<EditorPayloadKind, unordered_map<uint64, string>> _arrMapName;
            };
        };
    } // namespace

    uint64 EditorDragPayload::registerName( EditorPayloadKind kind, string_view name )
    {
        // id 는 이름의 해시다. 같은 이름은 어느 패널에서 끌어도 같은 id 이고, 표는 받는 쪽이 이름을 되찾는 데만 쓴다.
        const uint64                          id    = HashUtil::computeStringHash64( name, false );
        EditorDragPayloadInternal::NameState& state = getEditorState<EditorDragPayloadInternal::NameState>();
        state._arrMapName[kind].insert_or_assign( id, string( name ) );
        return id;
    }

    bool EditorDragPayload::findName( EditorPayloadKind kind, uint64 id, string& outName )
    {
        const EditorDragPayloadInternal::NameState& state = getEditorState<EditorDragPayloadInternal::NameState>();
        const unordered_map<uint64, string>&        map   = state._arrMapName[kind];
        const auto                                  found = map.find( id );
        if ( found == map.end() )
            return false;
        outName = found->second;
        return true;
    }

    uint64 EditorDragPayload::registerAssetID( string_view assetID )
    {
        // 디스크 경로를 올리면 같은 에셋이 다른 id 가 된다.
        SW_ASSERT( PathText::isAbsolutePath( assetID ) == false );
        return registerName( EditorPayloadKind::Asset, assetID );
    }

    bool EditorDragPayload::findAssetID( uint64 id, string& outAssetID )
    {
        return findName( EditorPayloadKind::Asset, id, outAssetID );
    }
} // namespace sw::editor
