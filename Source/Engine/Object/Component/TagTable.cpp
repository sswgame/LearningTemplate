#include "pch.h"

#include "Engine/Object/Component/TagTable.h"

#include "Core/Log/Logger.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    TagTable::TagTable()
        : _listRow{}
    {
    }

    bool TagTable::loadFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "TagTable.NotFound", "tag table '%#' not found", assetID.view() );
            return false;
        }
        XMLDocument doc;
        if ( doc.parseAssetText( text, assetID ) == false )
        {
            SW_LOG_ERROR_ID( "TagTable.ParseFailed", "%#", doc.getLastError() );
            return false;
        }
        return loadFromDocument( doc, assetID.view() );
    }

    bool TagTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument doc;
        if ( doc.parseData( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "TagTable.ParseFailed", "%#", doc.getLastError() );
            return false;
        }
        return loadFromDocument( doc, sourceName );
    }

    bool TagTable::loadFromDocument( const XMLDocument& doc, string_view sourceName )
    {
        _listRow.clear();
        ValidationContext context( sourceName );
        const XMLNode     root = doc.getRoot( "Tags" );
        if ( root.isValid() == false )
            context.addError( "TagTable.RootElementMustTags", "the root element must be <Tags>" );
        else
            readChildren( root, kNoParent, context );
        (void)context.report();
        if ( context.hasError() )
        {
            _listRow.clear();
            return false;
        }
        return true;
    }

    void TagTable::readChildren( const XMLNode& node, uint32 parentIndex, ValidationContext& context )
    {
        const size_t firstSibling = _listRow.size();
        for ( XMLNode child = node.findChild(); child.isValid(); child = child.findNextSibling() )
        {
            if ( child.isNamed( "Tag" ) == false )
            {
                context.addError( "TagTable.UnknownElement", "unknown element <%#> (only <Tag name=\"...\">)", child.getName() );
                continue;
            }
            auto [params, bParamsRead] = XMLFields::readProperties<TagTableEntryParams>( child, context );
            if ( bParamsRead == false )
                continue;
            if ( params._name.empty() || string_view( params._name ).find( '.' ) != string_view::npos )
            {
                context.addError( "TagTable.NameInvalid", "<Tag name=\"%#\"> needs a name without '.' - nest <Tag> elements for the hierarchy", params._name.c_str() );
                continue;
            }
            bool bDuplicate = false;
            for ( size_t index = firstSibling; index < _listRow.size(); ++index )
            {
                bDuplicate = bDuplicate || ( _listRow[index]._parentIndex == parentIndex && StringUtil::equals( string_view( _listRow[index]._name ), string_view( params._name ), TextCase::IgnoreCase ) );
            }
            if ( bDuplicate )
            {
                context.addError( "TagTable.NameDuplicate", "<Tag name=\"%#\"> is listed twice under the same parent", params._name.c_str() );
                continue;
            }
            const uint32 rowIndex = static_cast<uint32>( _listRow.size() );
            _listRow.push_back( Row{ parentIndex, std::move( params._name ) } );
            readChildren( child, rowIndex, context );
        }
    }

    bool TagTable::declareAll( string_view sourceName, vector<TagID>* pOutListAdded ) const
    {
        vector<TagID> listDeclared;
        listDeclared.reserve( _listRow.size() );
        for ( const Row& row : _listRow )
        {
            const TagID           parent      = row._parentIndex == kNoParent ? TagID{} : listDeclared[row._parentIndex];
            const size_t          countBefore = TagRegistry::getCount(); // 표는 게임 스레드 기동 · 모드 세션만 고친다 — 수가 늘었으면 이 줄이 더한 태그다
            const expected<TagID> declared    = TagRegistry::declare( parent, row._name );
            if ( declared.has_value() == false )
            {
                SW_LOG_ERROR_ID( "TagTable.DeclareFailed", "%#: tag '%#' could not be declared: %# (%#)", sourceName, row._name, declared.error().message(), declared.error().detail() );
                return false;
            }
            if ( pOutListAdded != nullptr && TagRegistry::getCount() > countBefore )
                pOutListAdded->push_back( *declared );
            listDeclared.push_back( *declared );
        }
        return true;
    }

    /** @brief 태그 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( TagTable, AssetTypeDef::makeDataFile( "tags", AssetPathRule{ {}, {}, "/data/tags.xml" }, AssetTypeLoader::of<TagTable>() ) );
} // namespace sw
