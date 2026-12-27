#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    XMLElementReadResult FarmLifeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 기반(`XMLCatalog`)이 새 값에 읽고 통과해야 옮기므로 여기서 비우지 않는다.
        using Element                          = XMLCatalogElement<FarmLifeCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&FarmLifeCatalog::loadMine>( "Mine" ),
            Element::of<&FarmLifeCatalog::loadFamily>( "Family" ),
            Element::of<&FarmLifeCatalog::_listForage>( "Forage" ),
            Element::of<&FarmLifeCatalog::_listFish>( "Fish" ),
            Element::of<&FarmLifeCatalog::_listOre>( "Ore" ),
            Element::of<&FarmLifeCatalog::_listStock>( "Stock" ),
            Element::of<&FarmLifeCatalog::_listFood>( "Food" ),
            Element::of<&FarmLifeCatalog::_animalCatalog>( "Animal" ),
            Element::of<&FarmLifeCatalog::loadProject>( "Project" ),
            Element::of<&FarmLifeCatalog::_orchardTreeCatalog>( "OrchardTree" ),
            Element::of<&FarmLifeCatalog::_letterCatalog>( "Letter" ),
            Element::of<&FarmLifeCatalog::_fairCatalog>( "Fair" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool FarmLifeCatalog::loadMine( const XMLNode& node, ValidationContext& context )
    {
        return XMLFields::overlayProperties( node, _mine, context );
    }

    bool FarmLifeCatalog::loadFamily( const XMLNode& node, ValidationContext& context )
    {
        auto [family, bValid] = XMLFields::readProperties<FarmFamilyDef>( node, context );
        _family               = family;
        return bValid;
    }

    bool FarmLifeCatalog::loadProject( const XMLNode& node, ValidationContext& context )
    {
        auto [project, bValid] = XMLFields::readProperties<FarmProjectDef>( node, context );
        const bool bNeeds      = project._needs.readLines( node, "Need", context );
        return bValid && bNeeds && GameDataXML::addUnique( project, context, _projectCatalog );
    }

    /** @brief `FarmLifeCatalog` 의 데이터 파일 종류입니다. */
    SW_MODULE_SHARED_ASSET_CACHE( FarmLife, FarmLifeCatalog, SW_KIT_API, FarmLifeCatalog::kAssetType.withLoader( AssetTypeLoader::of<FarmLifeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
