#include "pch.h"

#include "Engine/World/Object/Component/FlagCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/World/Object/Component/DeclarationCatalogSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    FlagCatalog::FlagCatalog()
        : _listEntry{}
    {
    }

    bool FlagCatalog::loadFromAsset( const AssetID& assetID )
    {
        _listEntry.clear();
        return DataDocumentUtil::loadAssetDocument( assetID, "Flags", *this, &FlagCatalog::readRoot );
    }

    bool FlagCatalog::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        _listEntry.clear();
        return DataDocumentUtil::loadDetachedDocument( xmlText, sourceName, "Flags", *this, &FlagCatalog::readRoot );
    }

    bool FlagCatalog::readRoot( const XMLNode& root, ValidationContext& context )
    {
        for ( const XMLNode child : root.children() )
        {
            if ( child.isNamed( "Flag" ) == false )
            {
                context.addError( "FlagCatalog.UnknownElement", "unknown element <%#> (only <Flag name=\"...\">)", child.getName() );
                continue;
            }
            auto [params, bParamsRead] = XMLFields::readProperties<FlagCatalogEntryParams>( child, context );
            if ( bParamsRead == false )
                continue;
            const hashed_string name = params._name;
            if ( name.empty() || VectorUtil::addUniqueBy<&FlagCatalogEntryParams::_name>( _listEntry, FlagCatalogEntryParams{ params } ) == false )
            {
                context.addError( "FlagCatalog.NameInvalid", "<Flag name=\"%#\"> is empty or listed twice", name.c_str() );
                continue;
            }
        }
        if ( context.hasError() )
            _listEntry.clear();
        return context.hasError() == false;
    }

    bool FlagCatalog::declareAll( string_view sourceName, vector<FlagName>* pOutListAdded ) const
    {
        for ( const FlagCatalogEntryParams& entry : _listEntry )
        {
            const expected<FlagName::DeclareResult> declared = FlagRegistry::declare( entry._name, entry._lifetime, entry._scope );
            if ( declared.has_value() == false )
            {
                SW_LOG_ERROR_ID( "FlagCatalog.DeclareFailed", "%#: flag '%#' could not be declared: %#", sourceName, entry._name.c_str(), declared.error() );
                return false;
            }
            if ( pOutListAdded != nullptr && declared->_bAdded )
                pOutListAdded->push_back( declared->_name );
        }
        return true;
    }

    /** @brief 플래그 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( FlagCatalog, AssetTypeDesc::makePackData( DeclarationCatalogSubsystem::kFlagTableFile._pType, AssetTypeLoader::of<FlagCatalog>() ) );
} // namespace sw
