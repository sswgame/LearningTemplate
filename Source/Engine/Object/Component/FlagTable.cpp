#include "pch.h"

#include "Engine/Object/Component/FlagTable.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Object/Component/DeclarationTableSubsystem.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    FlagTable::FlagTable()
        : _listName{}
    {
    }

    bool FlagTable::loadFromAsset( const AssetID& assetID )
    {
        _listName.clear();
        return XMLReadUtil::readAssetDocument( assetID, "Flags", [this]( const XMLDocument&, const XMLNode& root, ValidationContext& context )
        { return readRoot( root, context ); } );
    }

    bool FlagTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        _listName.clear();
        return XMLReadUtil::readDetachedDocument( xmlText, sourceName, "Flags", [this]( const XMLDocument&, const XMLNode& root, ValidationContext& context )
        { return readRoot( root, context ); } );
    }

    bool FlagTable::readRoot( const XMLNode& root, ValidationContext& context )
    {
        for ( const XMLNode child : root.children() )
        {
            if ( child.isNamed( "Flag" ) == false )
            {
                context.addError( "FlagTable.UnknownElement", "unknown element <%#> (only <Flag name=\"...\">)", child.getName() );
                continue;
            }
            auto [params, bParamsRead] = XMLFields::readProperties<FlagTableEntryParams>( child, context );
            if ( bParamsRead == false )
                continue;
            if ( params._name.empty() || VectorUtil::contains( _listName, params._name ) )
            {
                context.addError( "FlagTable.NameInvalid", "<Flag name=\"%#\"> is empty or listed twice", params._name.c_str() );
                continue;
            }
            _listName.push_back( params._name );
        }
        if ( context.hasError() )
            _listName.clear();
        return context.hasError() == false;
    }

    bool FlagTable::declareAll( string_view sourceName, vector<FlagName>* pOutListAdded ) const
    {
        for ( const hashed_string& name : _listName )
        {
            const expected<DeclaredNameResult<FlagName>> declared = FlagRegistry::declare( name );
            if ( declared.has_value() == false )
            {
                SW_LOG_ERROR_ID( "FlagTable.DeclareFailed", "%#: flag '%#' could not be declared: %#", sourceName, name.c_str(), declared.error() );
                return false;
            }
            if ( pOutListAdded != nullptr && declared->_bAdded )
                pOutListAdded->push_back( declared->_name );
        }
        return true;
    }

    /** @brief 플래그 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( FlagTable, AssetTypeDef::makePackData( DeclarationTableSubsystem::kFlagTableFile._pKind, AssetTypeLoader::of<FlagTable>() ) );
} // namespace sw
