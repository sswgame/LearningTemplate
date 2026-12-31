#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    BossRaidCatalog::BossRaidCatalog()
        : _rules{}
        , _catalogGate{}
        , _catalogClass{}
        , _catalogEngraving{}
    {
    }

    XMLElementReadResult BossRaidCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rules, bRulesRead] = root.readProperties<BossRaidRules>( context, &XMLFields::isChildReadByCaller );
        if ( bRulesRead == false )
            return XMLElementReadResult::makeFailed();
        _rules = rules;

        using Element                          = XMLCatalogElement<BossRaidCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&BossRaidCatalog::loadGate>( "Gate" ),
            Element::of<&BossRaidCatalog::loadClass>( "Class" ),
            Element::of<&BossRaidCatalog::loadEngraving>( "Engraving" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool BossRaidCatalog::loadGate( const XMLNode& node, ValidationContext& context )
    {
        auto [gate, bValid] = XMLFields::readProperties<BossRaidGateDef>( node, context );
        if ( gate._listPattern.empty() )
        {
            context.addError( "BossRaid.GateWithoutPattern", "<Gate id=\"%#\"> needs at least one <Pattern>", gate._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( gate, context, _catalogGate );
    }

    bool BossRaidCatalog::loadClass( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BossRaidClassDef>( node, context );
        if ( def._listSkill.empty() )
        {
            context.addError( "BossRaid.ClassWithoutSkill", "<Class id=\"%#\"> needs at least one <Skill>", def._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( def, context, _catalogClass );
    }

    bool BossRaidCatalog::loadEngraving( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BossRaidEngravingDef>( node, context );
        bValid             = def._statsPerLevel.validateNames( BossRaidCatalog::kArrEngravingStatName, def._id.c_str(), context ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _catalogEngraving );
    }

    SW_MODULE_SHARED_ASSET_CACHE( BossRaidCatalog, BossRaidCatalog, SW_KIT_API, BossRaidCatalog::kAssetType.withLoader( AssetTypeLoader::of<BossRaidCatalog>( MemoryTag::Game ) ) );
} // namespace sw
