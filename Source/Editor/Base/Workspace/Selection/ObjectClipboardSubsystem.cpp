#include "pch.h"

#include "Editor/Base/Workspace/Selection/ObjectClipboardSubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

namespace sw::editor
{
    namespace
    {
        struct ObjectClipboardSubsystemInternal
        {
            /** @brief 맡김 칸의 키입니다. */
            static constexpr string_view kStoreKey = "editor.objectCopyBuffer";
            /** @brief 맡긴 형식의 판입니다. 항목 모양이 바뀌면 올린다(옛 판은 버린다). */
            static constexpr FormatDesc kFormat{ "EDCP", 2 };
        };
    } // namespace

    SubsystemInitResult ObjectClipboardSubsystem::initializeSubsystem()
    {
        // 선택 조회(②): 맡김 칸이 없는 호스트(테스트 · 도구)는 빈 버퍼로 시작한다.
        IModuleStateTable* const pStore = editor::findSubsystem<IModuleStateTable>();
        vector<uint8>            bytes;
        if ( pStore == nullptr || pStore->take( ObjectClipboardSubsystemInternal::kStoreKey, bytes ) == false )
            return SubsystemInitResult::Succeeded;
        Archive archive( bytes.data(), bytes.size() );
        uint32  count{ 0 };
        // 항목 하나는 적어도 글 넷의 길이 · id · 프리팹의 판 · 뿌리 표시다.
        constexpr uint32 kMinEntryBytes = sizeof( uint32 ) * 4 + sizeof( uint64 ) * 2 + sizeof( uint8 );
        if ( archive.validateFormatHeader( ObjectClipboardSubsystemInternal::kFormat ).has_value() == false )
            return SubsystemInitResult::Succeeded;
        count = archive.readCount( kMinEntryBytes );
        if ( archive.isError() )
            return SubsystemInitResult::Succeeded;
        vector<ObjectClipboardEntry> entries( count );
        for ( ObjectClipboardEntry& entry : entries )
        {
            string name;
            archive >> name >> entry._savedID >> entry._stateBytes >> entry._prefabPath >> entry._prefabSourceHash >> entry._prefabOverrideXML >> entry._bRoot;
            entry._name = hashed_string( name.c_str() );
        }
        if ( archive.isOk() )
            _entryList = std::move( entries );
        return SubsystemInitResult::Succeeded;
    }

    void ObjectClipboardSubsystem::shutdownSubsystem()
    {
        // 선택 조회(②): 종료 경로 - 맡김 칸이 먼저 풀렸으면 넘길 곳이 없다.
        IModuleStateTable* const pStore = editor::findSubsystem<IModuleStateTable>();
        if ( pStore == nullptr || _entryList.empty() )
            return;
        Archive archive;
        archive.writeFormatHeader( ObjectClipboardSubsystemInternal::kFormat );
        archive << static_cast<uint32>( _entryList.size() );
        for ( const ObjectClipboardEntry& entry : _entryList )
        {
            archive << string_view{ entry._name.c_str() } << entry._savedID << entry._stateBytes << string_view{ entry._prefabPath } << entry._prefabSourceHash << string_view{ entry._prefabOverrideXML }
                    << entry._bRoot;
        }
        pStore->store( ObjectClipboardSubsystemInternal::kStoreKey, vector<uint8>( archive.getData(), archive.getData() + archive.getSize() ) );
    }
} // namespace sw::editor
