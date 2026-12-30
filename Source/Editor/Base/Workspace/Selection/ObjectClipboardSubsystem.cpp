#include "pch.h"

#include "Editor/Base/Workspace/Selection/ObjectClipboardSubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 맡김 칸의 키입니다. */
        constexpr string_view kObjectClipboardSubsystemStoreKey = "editor.objectCopyBuffer";
        /** @brief 맡긴 형식의 판입니다. 항목 모양이 바뀌면 올린다(옛 판은 버린다). */
        constexpr FormatDesc kObjectClipboardSubsystemFormat{ "EDCP", 2 };
    } // namespace

    SubsystemInitResult ObjectClipboardSubsystem::initializeSubsystem()
    {
        // 선택 조회(②): 맡김 칸이 없는 호스트(테스트 · 도구)는 빈 버퍼로 시작한다.
        IModuleStateTable* const pStore = editor::EditorSubsystem::findSubsystem<IModuleStateTable>();
        vector<uint8>            bytes;
        if ( pStore == nullptr || pStore->take( kObjectClipboardSubsystemStoreKey, bytes ) == false )
            return SubsystemInitResult::Succeeded;
        Archive archive( bytes.data(), bytes.size() );
        // 항목 하나는 적어도 글 넷의 길이 · id · 프리팹의 판 · 뿌리 표시다.
        constexpr uint32 kMinEntryBytes = sizeof( uint32 ) * 4 + sizeof( uint64 ) * 2 + sizeof( uint8 );
        if ( archive.validateFormatHeader( kObjectClipboardSubsystemFormat ).has_value() == false )
            return SubsystemInitResult::Succeeded;
        const uint32 count = archive.readCount( kMinEntryBytes );
        if ( archive.isError() )
            return SubsystemInitResult::Succeeded;
        vector<Entry> listEntry( count );
        for ( Entry& entry : listEntry )
        {
            string name;
            archive >> name >> entry._savedID >> entry._stateBytes >> entry._prefabPath >> entry._prefabSourceHash >> entry._prefabOverrideXML >> entry._bRoot;
            entry._name = hashed_string( name.c_str() );
        }
        if ( archive.isOk() )
            _listEntry = std::move( listEntry );
        return SubsystemInitResult::Succeeded;
    }

    void ObjectClipboardSubsystem::shutdownSubsystem()
    {
        // 선택 조회(②): 종료 경로 - 맡김 칸이 먼저 풀렸으면 넘길 곳이 없다.
        IModuleStateTable* const pStore = editor::EditorSubsystem::findSubsystem<IModuleStateTable>();
        if ( pStore == nullptr || _listEntry.empty() )
            return;
        Archive archive;
        archive.writeFormatHeader( kObjectClipboardSubsystemFormat );
        archive << static_cast<uint32>( _listEntry.size() );
        for ( const Entry& entry : _listEntry )
        {
            archive << string_view{ entry._name.c_str() } << entry._savedID << entry._stateBytes << string_view{ entry._prefabPath } << entry._prefabSourceHash << string_view{ entry._prefabOverrideXML }
                    << entry._bRoot;
        }
        pStore->store( kObjectClipboardSubsystemStoreKey, archive.releaseBytes() );
    }

    void ObjectClipboardSubsystem::copyComponent( const Component* pComp )
    {
        if ( pComp == nullptr || pComp->getTypeInfo() == nullptr )
            return;

        _copiedComponentTypeName = pComp->getTypeName().c_str();
        _copiedComponentXML      = XMLSerializer::serialize( pComp, *pComp->getTypeInfo() );
    }

    void ObjectClipboardSubsystem::clear()
    {
        _listEntry.clear();
        _copiedComponentXML.clear();
        _copiedComponentTypeName.clear();
    }

    SW_EDITOR_SUBSYSTEM( ObjectClipboardSubsystem );
} // namespace sw::editor
