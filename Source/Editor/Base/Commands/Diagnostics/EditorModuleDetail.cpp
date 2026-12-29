#include "pch.h"

#include "Editor/Base/Commands/Diagnostics/EditorModuleDetail.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/System/Module/ModuleCatalog.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include <algorithm>

namespace sw::editor
{
    bool EditorModuleDetail::setOverride( string_view manifestJSON, string_view moduleName, bool bEnabled, bool bEnabledByDefault, string& outManifestJSON )
    {
        JSONDocument document;
        if ( document.parse( manifestJSON ) == false || document.getRoot().isObject() == false )
            return false;
        const JSONValue root = document.getRoot();
        // 원소는 리플렉션 형식 `ModuleOverride` 로 읽고 쓴다. 칸 이름을 손으로 적지 않는다.
        const TypeInfo&        overrideType = *ModuleOverride::StaticType();
        vector<ModuleOverride> listOverride;
        const JSONValue        listOld = root.get( ModuleManifestKey::kListModuleOverride );
        if ( listOld.isValid() && listOld.isArray() )
        {
            for ( size_t index = 0; index < listOld.size(); ++index )
            {
                // 읽지 못한 줄(모르는 키 · 불리언이 아닌 켬 · 끔)이 있으면 고쳐 쓰지 않고 실패한다.
                ModuleOverride entry;
                if ( JSONSerializer::readObject( listOld.at( index ), &entry, overrideType ) != FieldReadResult::Read )
                    return false;
                if ( entry._name != moduleName )
                    listOverride.push_back( std::move( entry ) );
            }
        }
        if ( bEnabled != bEnabledByDefault )
        {
            ModuleOverride added;
            added._name     = string( moduleName );
            added._bEnabled = bEnabled;
            listOverride.push_back( std::move( added ) );
        }

        const JSONValue listNew = root.set( ModuleManifestKey::kListModuleOverride );
        listNew.setArray();
        for ( const ModuleOverride& entry : listOverride )
        {
            JSONSerializer::writeObject( listNew.appendElement(), &entry, overrideType );
        }
        const expected<string> manifestText = document.dump( 4 );
        if ( manifestText.has_value() == false )
            return false; // 잘못된 UTF-8 모듈 이름 — 매니페스트를 고쳐 쓰지 않는다
        outManifestJSON = *manifestText;
        return true;
    }

    void EditorModuleDetail::diffResolution( const ModuleResolution& before, const ModuleResolution& after, vector<ModuleInactiveEntry>& outListNewlyInactive,
                                             vector<string>& outListNewlyActive )
    {
        outListNewlyInactive.clear();
        outListNewlyActive.clear();
        for ( const ModuleInactiveEntry& entry : after._listInactive )
        {
            if ( before.isActive( entry._name ) )
                outListNewlyInactive.push_back( entry );
        }
        for ( const string& name : after._listLoadOrder )
        {
            if ( before.isActive( name ) == false )
                outListNewlyActive.push_back( name );
        }
    }

    bool EditorModuleDetail::tryMakeDetail( const ModuleCatalog& catalog, string_view moduleName, EditorModuleDetail& outDetail )
    {
        outDetail                       = EditorModuleDetail{};
        const ModuleManifest* pManifest = catalog.findManifest( moduleName );
        if ( pManifest == nullptr )
            return false;
        outDetail._name              = pManifest->_name;
        outDetail._description       = pManifest->_description;
        outDetail._version           = pManifest->_version.toString();
        outDetail._listDependency    = pManifest->_listDependency;
        outDetail._bEnabledByDefault = pManifest->_bEnabledByDefault;
        outDetail._bHasOverride      = pManifest->_bHasOverride;
        outDetail._bOverrideEnabled  = pManifest->_bOverrideEnabled;
        for ( const ModuleManifest& other : catalog.getManifests() )
        {
            if ( VectorUtil::contains( other._listDependency, pManifest->_name ) )
                outDetail._listDependent.push_back( other._name );
        }
        VectorUtil::sort( outDetail._listDependent );
        return true;
    }
} // namespace sw::editor
