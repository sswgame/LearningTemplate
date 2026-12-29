#include "pch.h"

#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"

#include "Core/File/PathUtil.h"
#include "Core/Hash/Hash.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 종류마다 기억하는 이름 수의 한도입니다. 끌 수 있는 줄을 그릴 때마다 오르므로 세션 동안 본 에셋 이름이 끝없이 쌓이지 않게 한다. */
        constexpr size_t kMaxNameCount = 16384;
    } // namespace

    uint64 EditorDragPayload::registerName( EditorPayloadType type, string_view name )
    {
        // id 는 이름의 해시다. 같은 이름은 어느 패널에서 끌어도 같은 id 이고, 표는 받는 쪽이 이름을 되찾는 데만 쓴다.
        // 끌 수 있는 줄(타일 · 행)을 그릴 때마다 부르므로, 이미 같은 이름이 있으면 글을 새로 짓지 않는다.
        const uint64                   id      = Hash::compute( name, TextCase::Exact );
        unordered_map<uint64, string>& mapName = editor::EditorSubsystem::getSubsystem<EditorDragPayloadSubsystem>().getNames( type );
        const auto                     itFound = mapName.find( id );
        if ( itFound != mapName.end() && string_view{ itFound->second } == name )
            return id;
        // shortcut: 한도를 넘으면 표를 통째로 비운다(그 사이 끌던 줄은 그리는 프레임에 다시 오른다). 끄는 중인 이름만 남겨야 하면 끌기 시작에서 고정한다.
        if ( itFound == mapName.end() && mapName.size() >= kMaxNameCount )
            mapName.clear();
        mapName.insert_or_assign( id, string( name ) );
        return id;
    }

    bool EditorDragPayload::tryGetName( EditorPayloadType type, uint64 id, string& outName )
    {
        const unordered_map<uint64, string>& map   = editor::EditorSubsystem::getSubsystem<EditorDragPayloadSubsystem>().getNames( type );
        const auto                           found = map.find( id );
        if ( found == map.end() )
            return false;
        outName = found->second;
        return true;
    }

    uint64 EditorDragPayload::registerAssetID( string_view assetID )
    {
        // 디스크 경로를 올리면 같은 에셋이 다른 id 가 된다.
        SW_ASSERT( PathUtil::isAbsolutePath( assetID ) == false );
        return registerName( EditorPayloadType::Asset, assetID );
    }

    bool EditorDragPayload::tryGetAssetID( uint64 id, string& outAssetID )
    {
        return tryGetName( EditorPayloadType::Asset, id, outAssetID );
    }

    optional<string_view> EditorDragPayload::findAssetIDView( uint64 id )
    {
        const unordered_map<uint64, string>& map   = editor::EditorSubsystem::getSubsystem<EditorDragPayloadSubsystem>().getNames( EditorPayloadType::Asset );
        const auto                           found = map.find( id );
        if ( found == map.end() )
            return {};
        return string_view{ found->second };
    }

    SW_EDITOR_SUBSYSTEM( EditorDragPayloadSubsystem );
} // namespace sw::editor
