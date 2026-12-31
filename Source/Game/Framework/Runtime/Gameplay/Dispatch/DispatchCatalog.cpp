#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchCatalog.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    hashed_string DispatchCatalog::makeRadioEvent( const hashed_string& serviceID, DispatchRadioEvent radioEvent )
    {
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "%#.%#", serviceID.c_str(), EnumNameCache::getEnumText( radioEvent ) );
        return hashed_string{ name.view() };
    }

    vector<const DispatchUnitDef*> DispatchCatalog::collectUnits( const hashed_string& serviceID, int32 severity, int32 crew, bool bBlock ) const
    {
        vector<const DispatchUnitDef*> listUnit;
        for ( int32 level = 1; level <= severity; ++level )
        {
            for ( const DispatchUnitDef& unit : _listUnit )
            {
                const bool bSameType = unit._service == serviceID && unit._bBlock == bBlock;
                if ( bSameType && unit._minSeverity == level )
                    listUnit.insert( listUnit.end(), static_cast<size_t>( unit._count ), &unit );
            }
        }
        const bool bUseCrew = bBlock == false && crew > 0;
        if ( bUseCrew == false || listUnit.empty() )
            return listUnit;
        const size_t rosterSize = listUnit.size();
        const size_t crewSize   = static_cast<size_t>( crew );
        while ( listUnit.size() < crewSize )
        {
            const DispatchUnitDef* const pRepeated = listUnit[listUnit.size() % rosterSize];
            listUnit.push_back( pRepeated );
        }
        listUnit.resize( crewSize );
        return listUnit;
    }

    void DispatchCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        for ( const DispatchUnitDef& unit : _listUnit )
        {
            if ( unit._prefab.empty() == false )
                inoutListPath.push_back( unit._prefab.path() );
        }
    }

    XMLElementReadResult DispatchCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootParams, bRootParamsRead] = root.readProperties<DispatchCatalogRootParams>( context, &XMLFields::isChildReadByCaller );
        if ( bRootParamsRead == false )
            return XMLElementReadResult::makeFailed();
        _params                                = rootParams;
        using Element                          = XMLCatalogElement<DispatchCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&DispatchCatalog::loadService>( "Service" ),
            Element::of<&DispatchCatalog::loadUnit>( "Unit" ),
            Element::of<&DispatchCatalog::loadLine>( "Line" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        return validate( context ) ? result : XMLElementReadResult::makeFailed();
    }

    bool DispatchCatalog::loadService( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, *this );
    }

    bool DispatchCatalog::loadUnit( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _listUnit );
    }

    bool DispatchCatalog::loadLine( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _listLine );
    }

    bool DispatchCatalog::validate( ValidationContext& context ) const
    {
        bool bValid = true;
        for ( const DispatchServiceDef& service : getAll() )
        {
            if ( collectUnits( service._id, 1, 0, false ).empty() == false )
                continue;
            context.addError( "DispatchCatalog.UnitMissing", "<Service id='%#'> has no <Unit> on foot for severity 1", service._id.c_str() );
            bValid = false;
        }
        if ( _params._lawService.empty() == false && find( _params._lawService ) == nullptr )
        {
            context.addError( "DispatchCatalog.UnknownLawService", "lawService '%#' is not a <Service>", _params._lawService.c_str() );
            bValid = false;
        }
        for ( const BarkLineDef& line : _listLine )
        {
            if ( isRadioEvent( line._event ) )
                continue;
            StringBuilder<constant::buffer::kMax128> eventNames;
            for ( const DispatchRadioEvent radioEvent : EnumRange<DispatchRadioEvent>{} )
            {
                eventNames.appendFormat( "%#%#", radioEvent == DispatchRadioEvent{} ? "" : "|", EnumNameCache::getEnumText( radioEvent ) );
            }
            context.addError( "DispatchCatalog.UnknownRadioEvent", "<Line lineID='%#'> waits for '%#', which no service sends (service.%#)", line._lineID.c_str(), line._event.c_str(),
                              eventNames.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool DispatchCatalog::isRadioEvent( const hashed_string& eventName ) const
    {
        for ( const DispatchServiceDef& service : getAll() )
        {
            for ( const DispatchRadioEvent radioEvent : EnumRange<DispatchRadioEvent>{} )
            {
                if ( makeRadioEvent( service._id, radioEvent ) == eventName )
                    return true;
            }
        }
        return false;
    }

    /** @brief `DispatchCatalog` 의 데이터 파일 종류입니다. */
    SW_MODULE_SHARED_ASSET_CACHE( Dispatch, DispatchCatalog, SW_GAME_API,
                                  DispatchCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<DispatchCatalog>( MemoryTag::Game ) ) );
} // namespace sw
