#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TamingCatalog.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    SW_MODULE_SHARED_ASSET_CACHE( Taming, TamingCatalog, SW_GAME_API, TamingCatalog::kAssetType.withLoader( AssetTypeLoader::of<TamingCatalog>( MemoryTag::Game ) ) );

    float32 TamingSpeciesDef::computeChance( int32 affinity ) const
    {
        return MathUtil::clamp( _baseChance + _chancePerAffinity * static_cast<float32>( affinity ), 0.0f, 1.0f );
    }

    optional<TamingResult> TamingSpeciesDef::findRejection( float32 healthRatio, bool bHasTool, bool bHasFood ) const
    {
        if ( healthRatio <= 0.0f )
            return TamingResult::Dead;
        if ( healthRatio > _maxHealthRatio )
            return TamingResult::TooHealthy;
        if ( _tool.empty() == false && bHasTool == false )
            return TamingResult::NoTool;
        if ( bHasFood == false )
            return TamingResult::NoFood;
        return nullopt;
    }

    bool TamingCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<TamingCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&TamingCatalog::loadSpecies>( "Species" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement ).isClean();
    }

    bool TamingCatalog::loadSpecies( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<TamingSpeciesDef>( node, context );

        using Element                          = XMLCatalogElement<TamingSpeciesDef>;
        static constexpr Element kArrElement[] = {
            Element::of<&TamingSpeciesDef::_listEvolution>( "Evolve" ),
        };
        bValid = XMLElementReadResult::readChildren( def, node, context, kArrElement, XMLSourceText{} ).isClean() && bValid;
        // 길든 생물에는 레벨 · 시간대 · 장소 · 교환을 주는 곳이 없다.
        constexpr uint32 kSupported = EvolutionDef::kItem | EvolutionDef::kFriendship | EvolutionDef::kMaterial;
        for ( const EvolutionDef& evolution : def._listEvolution )
        {
            const utf8* const pUnsupported = evolution.findUnsupportedCondition( kSupported );
            if ( pUnsupported == nullptr )
                continue;
            context.addError( "TamingCatalog.EvolutionConditionUnsupported", "species '%#' cannot evolve by '%#' - tamed creatures have no such condition", def._id.c_str(), pUnsupported );
            bValid = false;
        }
        return GameDataXML::isAdded( _speciesCatalog.tryAdd( def ), context ) && bValid;
    }
} // namespace sw
