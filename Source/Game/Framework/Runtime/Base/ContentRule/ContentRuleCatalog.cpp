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
            Element::of<&ContentRuleCatalog::loadRating>( "Rating" ),
            Element::of<&ContentRuleCatalog::loadBand>( "Band" ),
            Element::of<&ContentRuleCatalog::loadPolicy>( "Policy" ),
            Element::of<&ContentRuleCatalog::loadProfanity>( "Profanity" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool ContentRuleCatalog::loadRating( const XMLNode& node, ValidationContext& context )
    {
        auto [rating, bRead] = XMLFields::readProperties<ContentRegionRating>( node, context );
        if ( bRead )
            _listRating.push_back( std::move( rating ) );
        return bRead;
    }

    bool ContentRuleCatalog::loadBand( const XMLNode& node, ValidationContext& context )
    {
        auto [band, bRead] = XMLFields::readProperties<ContentAgeBand>( node, context );
        if ( bRead )
            _listBand.push_back( band );
        return bRead;
    }

    bool ContentRuleCatalog::loadPolicy( const XMLNode& node, ValidationContext& context )
    {
        auto [policy, bRead] = XMLFields::readProperties<ContentRatingPolicy>( node, context );
        if ( bRead )
            _policy = std::move( policy );
        return bRead;
    }

    bool ContentRuleCatalog::loadProfanity( const XMLNode& node, ValidationContext& context )
    {
        auto [word, bRead] = XMLFields::readProperties<ContentProfanityWord>( node, context );
        if ( bRead )
            _listProfanity.push_back( std::move( word ) );
        return bRead;
    }

    bool ContentRuleCatalog::loadRule( const XMLNode& node, ValidationContext& context )
    {
        auto [rule, bRead] = XMLFields::readProperties<ContentRuleDef>( node, context );
        if ( bRead == false )
            return false;
        for ( const XMLNode child : node.children() )
        {
            if ( child.isElement() == false )
                continue;
            if ( string_view( child.getName() ) != "AgeLimit" )
            {
                context.addError( "Xml.UnknownElement", "<Rule> has unknown element <%#>", child.getName() );
                return false;
            }
            auto [limit, bLimitRead] = XMLFields::readProperties<ContentAgeLimit>( child, context );
            if ( bLimitRead == false )
                return false;
            rule._listAgeLimit.push_back( limit );
        }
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
