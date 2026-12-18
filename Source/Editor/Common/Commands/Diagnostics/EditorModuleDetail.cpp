#include "pch.h"

#include "Editor/Common/Commands/Diagnostics/EditorModuleDetail.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Module/ModuleCatalog.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Serialization/Serializer/JSONSerializer.h"

#include <algorithm>

namespace sw::editor
{
    bool EditorModuleDetail::setOverride( string_view manifestJSON, string_view moduleName, bool bEnabled, bool bEnabledByDefault, string& outManifestJSON )
    {
        JSONDocument document;
        if ( document.parse( manifestJSON ) == false || document.getRoot().isObject() == false )
            return false;
        const JSONValue root = document.getRoot();
        // 원소는 매니페스트 읽기(`ModuleCatalog::parseManifest`)와 같은 리플렉션 형식으로 읽고 쓴다. 칸 이름을 손으로 적지 않는다.
        const TypeInfo&        overrideType = *ModuleOverride::StaticType();
        vector<ModuleOverride> listOverride;
        const JSONValue        listOld = root.get( "_listModuleOverride" );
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

        const JSONValue listNew = root.set( "_listModuleOverride" );
        listNew.setArray();
        for ( const ModuleOverride& entry : listOverride )
        {
            JSONSerializer::writeObject( listNew.pushBack(), &entry, overrideType );
        }
        const expected<string> manifestText = document.dump( 4 );
        if ( manifestText.has_value() == false )
            return false; // 잘못된 UTF-8 모듈 이름 — 매니페스트를 고쳐 쓰지 않는다
        outManifestJSON = *manifestText;
        return true;
    }

    expected<void> EditorModuleDetail::previewToggle( const ModuleCatalog& catalog, const ModuleResolveContext& context, string_view moduleName, bool bEnabled,
                                                      vector<ModuleInactiveEntry>& outListNewlyInactive, vector<string>& outListNewlyActive )
    {
        outListNewlyInactive.clear();
        outListNewlyActive.clear();
        ModuleResolution     before;
        const expected<void> resolved = catalog.resolve( context, before );
        if ( resolved.has_value() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the module graph does not resolve", resolved.error() } );
        ModuleCatalog changed = catalog;
        if ( changed.setProjectOverride( context._projectModule, moduleName, bEnabled ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "the project module has no manifest", context._projectModule } );
        ModuleResolution     after;
        const expected<void> resolveResult = changed.resolve( context, after );
        if ( resolveResult.has_value() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the toggle breaks the module graph", resolveResult.error() } );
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
        return {};
    }

    bool EditorModuleDetail::makeDetail( const ModuleCatalog& catalog, string_view projectModule, string_view moduleName, EditorModuleDetail& outDetail )
    {
        outDetail                       = EditorModuleDetail{};
        const ModuleManifest* pManifest = catalog.findManifest( moduleName );
        if ( pManifest == nullptr )
            return false;
        outDetail._name              = pManifest->_name;
        outDetail._description       = pManifest->_description;
        outDetail._version           = pManifest->_version.toString();
        outDetail._bEnabledByDefault = pManifest->_bEnabledByDefault;
        for ( const ModuleDependency& dependency : pManifest->_listDependency )
        {
            outDetail._listDependency.push_back( dependency._name );
        }
        for ( const ModuleManifest& other : catalog.getManifests() )
        {
            for ( const ModuleDependency& dependency : other._listDependency )
            {
                if ( dependency._name == pManifest->_name )
                {
                    outDetail._listDependent.push_back( other._name );
                    break;
                }
            }
        }
        VectorUtil::sort( outDetail._listDependent );
        const ModuleManifest* pProject = catalog.findManifest( projectModule );
        if ( pProject != nullptr )
        {
            for ( const ModuleOverride& entry : pProject->_listModuleOverride )
            {
                if ( entry._name == pManifest->_name )
                {
                    outDetail._bHasOverride     = true;
                    outDetail._bOverrideEnabled = entry._bEnabled;
                    break;
                }
            }
        }
        return true;
    }
} // namespace sw::editor
