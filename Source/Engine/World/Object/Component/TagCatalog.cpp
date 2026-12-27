#include "pch.h"

#include "Engine/World/Object/Component/TagCatalog.h"

#include "Core/Log/Logger.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/World/Object/Component/DeclarationCatalogSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    TagCatalog::TagCatalog()
        : _rows{}
    {
    }

    bool TagCatalog::loadFromAsset( const AssetID& assetID )
    {
        _rows.clear();
        return XMLReadUtil::loadAssetDocument( assetID, "Tags", *this, &TagCatalog::readRoot );
    }

    bool TagCatalog::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        _rows.clear();
        return XMLReadUtil::loadDetachedDocument( xmlText, sourceName, "Tags", *this, &TagCatalog::readRoot );
    }

    bool TagCatalog::readRoot( const XMLNode& root, ValidationContext& context )
    {
        readChildren( root, kNoParent, context );
        if ( context.hasError() )
            _rows.clear();
        return context.hasError() == false;
    }

    void TagCatalog::readChildren( const XMLNode& node, uint32 parentIndex, ValidationContext& context )
    {
        const size_t firstSibling = _rows.size();
        for ( const XMLNode child : node.children() )
        {
            if ( child.isNamed( "Tag" ) == false )
            {
                context.addError( "TagCatalog.UnknownElement", "unknown element <%#> (only <Tag name=\"...\">)", child.getName() );
                continue;
            }
            auto [params, bParamsRead] = XMLFields::readProperties<TagCatalogEntryParams>( child, context );
            if ( bParamsRead == false )
                continue;
            if ( params._name.empty() || string_view( params._name ).find( '.' ) != string_view::npos )
            {
                context.addError( "TagCatalog.NameInvalid", "<Tag name=\"%#\"> needs a name without '.' - nest <Tag> elements for the hierarchy", params._name.c_str() );
                continue;
            }
            bool bDuplicate = false;
            for ( size_t index = firstSibling; index < _rows.size(); ++index )
            {
                bDuplicate = bDuplicate || ( _rows[index]._parentIndex == parentIndex && StringUtil::equals( string_view( _rows[index]._name ), string_view( params._name ), TextCase::IgnoreCase ) );
            }
            if ( bDuplicate )
            {
                context.addError( "TagCatalog.NameDuplicate", "<Tag name=\"%#\"> is listed twice under the same parent", params._name.c_str() );
                continue;
            }
            const uint32 rowIndex = static_cast<uint32>( _rows.size() );
            _rows.push_back( Row{ parentIndex, std::move( params._name ) } );
            readChildren( child, rowIndex, context );
        }
    }

    bool TagCatalog::declareAll( string_view sourceName, vector<TagID>* pOutAddedList ) const
    {
        vector<TagID> declaredList;
        declaredList.reserve( _rows.size() );
        for ( const Row& row : _rows )
        {
            const TagID                               parent   = row._parentIndex == kNoParent ? TagID{} : declaredList[row._parentIndex];
            const expected<DeclaredNameResult<TagID>> declared = TagRegistry::declare( parent, row._name );
            if ( declared.has_value() == false )
            {
                SW_LOG_ERROR_ID( "TagCatalog.DeclareFailed", "%#: tag '%#' could not be declared: %#", sourceName, row._name, declared.error() );
                return false;
            }
            if ( pOutAddedList != nullptr && declared->_bAdded )
                pOutAddedList->push_back( declared->_name );
            declaredList.push_back( declared->_name );
        }
        return true;
    }

    /** @brief 태그 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( TagCatalog, AssetTypeDesc::makePackData( DeclarationCatalogSubsystem::kTagTableFile._pType, AssetTypeLoader::of<TagCatalog>() ) );
} // namespace sw
