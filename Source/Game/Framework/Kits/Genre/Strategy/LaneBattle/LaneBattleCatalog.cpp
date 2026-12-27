#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include <utility>

namespace sw
{
    LaneBattleCatalog::LaneBattleCatalog()
        : _rules{}
        , _championCatalog{}
        , _abilityCatalog{}
        , _itemCatalog{}
        , _unitCatalog{}
        , _placeCatalog{}
        , _defense{}
    {
    }

    XMLElementReadResult LaneBattleCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rules, bRulesRead] = root.readProperties<LaneRulesDef>( context );
        if ( bRulesRead == false )
            return XMLElementReadResult::makeFailed();
        _rules = rules;

        using Element                          = XMLCatalogElement<LaneBattleCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&LaneBattleCatalog::_championCatalog>( "Champion" ),
            Element::of<&LaneBattleCatalog::_abilityCatalog>( "Ability" ),
            Element::of<&LaneBattleCatalog::_itemCatalog>( "Item" ),
            Element::of<&LaneBattleCatalog::_unitCatalog>( "Unit" ),
            Element::of<&LaneBattleCatalog::_placeCatalog>( "Place" ),
            Element::of<&LaneBattleCatalog::loadDefense>( "Defense" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        // 규칙이 이름으로 찾는 것이 빠지면 판이 열린 뒤에 조용히 비므로 여기서 실패시킨다.
        for ( const LaneChampionDef& champion : _championCatalog.getAll() )
        {
            for ( const hashed_string& ability : { champion._q, champion._w, champion._e, champion._r } )
            {
                if ( _abilityCatalog.find( ability ) == nullptr )
                    context.addError( "LaneBattleCatalog.UnknownAbility", "champion '%#' names an unknown ability '%#'", champion._id.c_str(), ability.c_str() );
            }
        }
        for ( const utf8* pUnit : { kMinionUnit, kTurretUnit, kNexusUnit, kWardUnit } )
        {
            if ( _unitCatalog.find( hashed_string( pUnit ) ) == nullptr )
                context.addError( "LaneBattleCatalog.MissingUnit", "<Unit id=\"%#\"> is required", pUnit );
        }
        if ( _abilityCatalog.find( _rules._spell ) == nullptr || _abilityCatalog.find( _rules._trinket ) == nullptr )
            context.addError( "LaneBattleCatalog.MissingSpell", "spell and trinket must name an <Ability>" );
        // 캠프는 `unit` 의 수치로 선다. 모르는 이름은 참조 표(`data_catalog_references.xml`)가 거르고, 표는 빈 값을 보지 않아 빠진 것은 여기서 거른다.
        for ( const LanePlacementDef& place : _placeCatalog.getAll() )
        {
            if ( place._kind == LanePlacementKind::Camp && place._unit.empty() )
                context.addError( "LaneBattleCatalog.CampWithoutUnit", "<Place id=\"%#\" kind=\"Camp\"> 에 unit 이 없다", place._id.c_str() );
        }
        return result;
    }

    bool LaneBattleCatalog::loadDefense( const XMLNode& node, ValidationContext& context )
    {
        DefenseRules defense;
        if ( defense.load( node, context ) == false )
            return false;
        _defense = std::move( defense );
        return true;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<LaneBattleCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( LaneBattleCatalog, LaneBattleCatalog, SW_KIT_API, LaneBattleCatalog::kAssetType.withLoader( AssetTypeLoader::of<LaneBattleCatalog>( MemoryTag::Game ) ) );
} // namespace sw
