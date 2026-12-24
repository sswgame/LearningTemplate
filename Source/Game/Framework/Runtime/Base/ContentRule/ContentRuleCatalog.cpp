#include "pch.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    XMLElementReadResult ContentRuleCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<ContentRuleCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ContentRuleCatalog::loadRule>( "Rule" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool ContentRuleCatalog::loadRule( const XMLNode& node, ValidationContext& context )
    {
        auto [rule, bRead] = XMLFields::readProperties<ContentRuleDef>( node, context );
        if ( bRead == false )
            return false;
        const bool bDefaultInRange = rule._minValue <= rule._defaultValue && rule._defaultValue <= rule._maxValue;
        if ( bDefaultInRange == false )
        {
            context.addError( "ContentRuleCatalog.RuleRangeInvalid", "rule '%#' needs minValue <= defaultValue <= maxValue", rule._id.view() );
            return false;
        }
        return GameDataXML::addUnique( rule, context, *this );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`AssetRef<ContentRuleCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( ContentRules, ContentRuleCatalog, SW_GAME_API, ContentRuleCatalog::kAssetType.withLoader( AssetTypeLoader::of<ContentRuleCatalog>( MemoryTag::Game ) ) );
} // namespace sw
