#include "pch.h"

#include "Engine/Object/Component/TagTable.h"

#include "Core/Log/Logger.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    TagTable::TagTable()
        : _listRow{}
    {
    }

    bool TagTable::loadFromAsset( const AssetID& assetID )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context;
        const bool        bRootFound = XMLReadUtil::loadRootOrWarn( doc, assetID, "Tags", root, context );
        return readRoot( bRootFound, root, context );
    }

    bool TagTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context( sourceName );
        const bool        bRootFound = XMLReadUtil::parseRootOrWarn( doc, xmlText, context, "Tags", root );
        return readRoot( bRootFound, root, context );
    }

    bool TagTable::readRoot( const bool bRootFound, const XMLNode& root, ValidationContext& context )
    {
        _listRow.clear();
        if ( bRootFound )
            readChildren( root, kNoParent, context );
        const bool bRead = context.report() && bRootFound;
        if ( bRead == false )
            _listRow.clear();
        return bRead;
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
            const TagID                               parent   = row._parentIndex == kNoParent ? TagID{} : listDeclared[row._parentIndex];
            const expected<DeclaredNameResult<TagID>> declared = TagRegistry::declare( parent, row._name );
            if ( declared.has_value() == false )
            {
                SW_LOG_ERROR_ID( "TagTable.DeclareFailed", "%#: tag '%#' could not be declared: %# (%#)", sourceName, row._name, declared.error().message(), declared.error().detail() );
                return false;
            }
            if ( pOutListAdded != nullptr && declared->_bAdded )
                pOutListAdded->push_back( declared->_name );
            listDeclared.push_back( declared->_name );
        }
        return true;
    }

    /** @brief 태그 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( TagTable, AssetTypeDef::makePackData( "tags", AssetTypeLoader::of<TagTable>() ) );
} // namespace sw
