#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct RuinTrialCatalogInternal
        {
            static constexpr uint32 kBoss       = 1u << 0;
            static constexpr uint32 kTransform  = 1u << 1;
            static constexpr uint32 kClone      = 1u << 2;
            static constexpr uint32 kImmobilize = 1u << 3;
            static constexpr uint32 kSummon     = 1u << 4;
            static constexpr uint32 kDefense    = 1u << 5;
            static constexpr uint32 kStamina    = 1u << 6;
            static constexpr uint32 kAllSingle  = ( 1u << 7 ) - 1u;

            template <typename T>
            static bool readInto( const XMLNode& node, T& outValue, ValidationContext& context )
            {
                auto [value, bValid] = XMLFields::readProperties<T>( node, context );
                if ( bValid )
                    outValue = value;
                return bValid;
            }
        };
    } // namespace

    RuinTrialCatalog::RuinTrialCatalog()
        : _rules{}
        , _listLoad{}
        , _catalogGear{}
        , _catalogStance{}
        , _catalogFoe{}
        , _catalogPhrase{}
        , _catalogWord{}
        , _boss{}
        , _transform{}
        , _clone{}
        , _immobilize{}
        , _summon{}
        , _defense{}
        , _stamina{}
        , _singleMask{ 0 }
    {
    }

    const RuinTrialLoadDef& RuinTrialCatalog::findLoad( float32 ratio ) const
    {
        for ( const RuinTrialLoadDef& load : _listLoad )
        {
            if ( ratio <= load._maxRatio )
                return load;
        }
        return _listLoad.back();
    }

    XMLElementReadResult RuinTrialCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rules, bRulesRead] = root.readProperties<RuinTrialRules>( context );
        if ( bRulesRead == false )
            return XMLElementReadResult::makeFailed();
        _rules = rules;

        using Element                          = XMLCatalogElement<RuinTrialCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&RuinTrialCatalog::loadLoad>( "Load" ),
            Element::of<&RuinTrialCatalog::loadGear>( "Gear" ),
            Element::of<&RuinTrialCatalog::loadStance>( "Stance" ),
            Element::of<&RuinTrialCatalog::loadFoe>( "Foe" ),
            Element::of<&RuinTrialCatalog::loadPhrase>( "Phrase" ),
            Element::of<&RuinTrialCatalog::loadWord>( "Word" ),
            Element::of<&RuinTrialCatalog::loadBoss>( "Boss" ),
            Element::of<&RuinTrialCatalog::loadTransform>( "Transform" ),
            Element::of<&RuinTrialCatalog::loadClone>( "Clone" ),
            Element::of<&RuinTrialCatalog::loadImmobilize>( "Immobilize" ),
            Element::of<&RuinTrialCatalog::loadSummon>( "Summon" ),
            Element::of<&RuinTrialCatalog::loadDefense>( "Defense" ),
            Element::of<&RuinTrialCatalog::loadStamina>( "Stamina" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        const bool bLists    = _listLoad.empty() == false && _catalogGear.getAll().empty() == false && _catalogStance.getAll().empty() == false;
        const bool bPhrase   = _catalogPhrase.getAll().empty() == false && _catalogWord.getAll().empty() == false;
        const bool bSingle   = _singleMask == RuinTrialCatalogInternal::kAllSingle;
        const bool bComplete = bLists && bPhrase;
        if ( bComplete == false || bSingle == false )
        {
            context.addError( "RuinTrial.CatalogIncomplete", "needs <Load> <Gear> <Stance> <Phrase> <Word> and one each of <Boss> <Transform> <Clone> <Immobilize> <Summon> <Defense> <Stamina>" );
            return XMLElementReadResult::makeFailed();
        }
        return result;
    }

    bool RuinTrialCatalog::loadLoad( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid]     = XMLFields::readProperties<RuinTrialLoadDef>( node, context );
        const bool bOutOfOrder = _listLoad.empty() == false && def._maxRatio <= _listLoad.back()._maxRatio;
        if ( bValid && bOutOfOrder )
        {
            context.addError( "RuinTrial.LoadOrder", "<Load id=\"%#\"> must have a larger maxRatio than the one before it", def._id.c_str() );
            bValid = false;
        }
        if ( bValid )
            _listLoad.push_back( def );
        return bValid;
    }

    bool RuinTrialCatalog::loadGear( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RuinTrialGearDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogGear );
    }

    bool RuinTrialCatalog::loadStance( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RuinTrialStanceDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogStance );
    }

    bool RuinTrialCatalog::loadFoe( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RuinTrialFoeDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogFoe );
    }

    bool RuinTrialCatalog::loadPhrase( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RuinTrialPhraseDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogPhrase );
    }

    bool RuinTrialCatalog::loadWord( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RuinTrialPhraseDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogWord );
    }

    bool RuinTrialCatalog::loadBoss( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid]       = XMLFields::readProperties<RuinTrialBossDef>( node, context );
        const XMLNode healthNode = node.findChild( "Health" );
        if ( healthNode )
        {
            bValid = XMLFields::overlayProperties( healthNode, def._health, context ) && bValid;
        }
        else
        {
            context.addError( "RuinTrial.BossWithoutHealth", "<Boss> needs <Health>" );
            bValid = false;
        }
        if ( bValid )
        {
            _boss = def;
            _singleMask |= RuinTrialCatalogInternal::kBoss;
        }
        return bValid;
    }

    bool RuinTrialCatalog::loadTransform( const XMLNode& node, ValidationContext& context )
    {
        const bool bValid = RuinTrialCatalogInternal::readInto( node, _transform, context );
        _singleMask |= bValid ? RuinTrialCatalogInternal::kTransform : 0u;
        return bValid;
    }

    bool RuinTrialCatalog::loadClone( const XMLNode& node, ValidationContext& context )
    {
        const bool bValid = RuinTrialCatalogInternal::readInto( node, _clone, context );
        _singleMask |= bValid ? RuinTrialCatalogInternal::kClone : 0u;
        return bValid;
    }

    bool RuinTrialCatalog::loadImmobilize( const XMLNode& node, ValidationContext& context )
    {
        const bool bValid = RuinTrialCatalogInternal::readInto( node, _immobilize, context );
        _singleMask |= bValid ? RuinTrialCatalogInternal::kImmobilize : 0u;
        return bValid;
    }

    bool RuinTrialCatalog::loadSummon( const XMLNode& node, ValidationContext& context )
    {
        const bool bValid = RuinTrialCatalogInternal::readInto( node, _summon, context );
        _singleMask |= bValid ? RuinTrialCatalogInternal::kSummon : 0u;
        return bValid;
    }

    bool RuinTrialCatalog::loadDefense( const XMLNode& node, ValidationContext& context )
    {
        const bool bValid = _defense.load( node, context );
        _singleMask |= bValid ? RuinTrialCatalogInternal::kDefense : 0u;
        return bValid;
    }

    bool RuinTrialCatalog::loadStamina( const XMLNode& node, ValidationContext& context )
    {
        const bool bValid = XMLFields::overlayProperties( node, _stamina, context );
        _singleMask |= bValid ? RuinTrialCatalogInternal::kStamina : 0u;
        return bValid;
    }

    SW_MODULE_SHARED_ASSET_CACHE( RuinTrialCatalog, RuinTrialCatalog, SW_KIT_API, RuinTrialCatalog::kAssetType.withLoader( AssetTypeLoader::of<RuinTrialCatalog>( MemoryTag::Game ) ) );
} // namespace sw
