#include "pch.h"

#include "Engine/Object/Component/FlagTable.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    FlagTable::FlagTable()
        : _listName{}
    {
    }

    bool FlagTable::loadFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "FlagTable.NotFound", "flag table '%#' not found", assetID.view() );
            return false;
        }
        XMLDocument doc;
        if ( doc.parseAssetText( text, assetID ) == false )
        {
            SW_LOG_ERROR_ID( "FlagTable.ParseFailed", "%#", doc.getLastError() );
            return false;
        }
        return loadFromDocument( doc, assetID.view() );
    }

    bool FlagTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument doc;
        if ( doc.parseData( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "FlagTable.ParseFailed", "%#", doc.getLastError() );
            return false;
        }
        return loadFromDocument( doc, sourceName );
    }

    bool FlagTable::loadFromDocument( const XMLDocument& doc, string_view sourceName )
    {
        _listName.clear();
        ValidationContext context( sourceName );
        const XMLNode     root = doc.getRoot( "Flags" );
        if ( root.isValid() == false )
            context.addError( "FlagTable.RootElementMustFlags", "the root element must be <Flags>" );
        for ( XMLNode child = root.isValid() ? root.findChild() : XMLNode{}; child.isValid(); child = child.findNextSibling() )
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
        (void)context.report();
        if ( context.hasError() )
        {
            _listName.clear();
            return false;
        }
        return true;
    }

    bool FlagTable::declareAll( string_view sourceName, vector<FlagName>* pOutListAdded ) const
    {
        for ( const hashed_string& name : _listName )
        {
            const bool               bExisted = FlagRegistry::isDeclared( name.view() );
            const expected<FlagName> declared = FlagRegistry::declare( name );
            if ( declared.has_value() == false )
            {
                SW_LOG_ERROR_ID( "FlagTable.DeclareFailed", "%#: flag '%#' could not be declared: %# (%#)", sourceName, name.c_str(), declared.error().message(), declared.error().detail() );
                return false;
            }
            if ( pOutListAdded != nullptr && bExisted == false )
                pOutListAdded->push_back( *declared );
        }
        return true;
    }

    /** @brief 플래그 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( FlagTable, AssetTypeDef::makeDataFile( "flags", AssetPathRule{ {}, {}, "/data/flags.xml" }, AssetTypeLoader::of<FlagTable>() ) );
} // namespace sw
