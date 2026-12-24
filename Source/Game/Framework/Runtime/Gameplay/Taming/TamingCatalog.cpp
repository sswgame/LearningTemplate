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

    optional<TamingResult> TamingSpeciesDef::findRejection( float32 healthRatio, float32 distance, bool bHasTool, bool bHasFood ) const
    {
        if ( healthRatio <= 0.0f )
            return TamingResult::Dead;
        if ( distance > _reach )
            return TamingResult::TooFar;
        if ( healthRatio > _maxHealthRatio )
            return TamingResult::TooHealthy;
        if ( _tool.empty() == false && bHasTool == false )
            return TamingResult::NoTool;
        if ( bHasFood == false )
            return TamingResult::NoFood;
        return nullopt;
    }

    const EvolutionDef* TamingSpeciesDef::findEvolution( int32 level, int32 loyalty ) const
    {
        EvolutionContext context;
        context._level      = level;
        context._friendship = loyalty;
        for ( const EvolutionDef& evolution : _listEvolution )
        {
            if ( evolution.isMet( context ) && evolution.hasMaterials( nullptr, false ) )
                return &evolution;
        }
        return nullptr;
    }

    bool TamingCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<TamingCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&TamingCatalog::loadSpecies>( "Species" ).uncounted(),
        };
        const bool bRead = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement ).isClean();
        // 진화 대상은 뒤에 적힌 종일 수 있어 다 읽은 뒤에 본다.
        bool bTargetsKnown = true;
        for ( const TamingSpeciesDef& species : _speciesCatalog.getAll() )
        {
            for ( const EvolutionDef& evolution : species._listEvolution )
            {
                if ( _speciesCatalog.find( evolution._targetID ) != nullptr )
                    continue;
                context.addError( "TamingCatalog.EvolutionTargetUnknown", "species '%#' evolves into unknown species '%#'", species._id.c_str(), evolution._targetID.c_str() );
                bTargetsKnown = false;
            }
        }
        return bRead && bTargetsKnown;
    }

    bool TamingCatalog::loadSpecies( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<TamingSpeciesDef> read = XMLFields::readProperties<TamingSpeciesDef>( node, context );
        using Element                             = XMLCatalogElement<TamingSpeciesDef>;
        static constexpr Element kArrElement[]    = {
            Element::of<&TamingSpeciesDef::_listEvolution>( "Evolve" ),
        };
        bool bValid = XMLElementReadResult::readChildren( read._value, node, context, kArrElement, XMLSourceText{} ).isClean() && read._bValid;
        // 길든 생물에는 시간대 · 장소 · 교환을 주는 곳이 없다.
        constexpr uint32 kSupported = EvolutionDef::kItem | EvolutionDef::kLevel | EvolutionDef::kFriendship | EvolutionDef::kMaterial;
        for ( const EvolutionDef& evolution : read._value._listEvolution )
        {
            const utf8* const pUnsupported = evolution.findUnsupportedCondition( kSupported );
            if ( pUnsupported == nullptr )
                continue;
            context.addError( "TamingCatalog.EvolutionConditionUnsupported", "species '%#' <Evolve to='%#'> cannot use '%#' - tamed creatures have no such condition", read._value._id.c_str(),
                              evolution._targetID.c_str(), pUnsupported );
            bValid = false;
        }
        return GameDataXML::isAdded( _speciesCatalog.tryAdd( read._value ), context ) && bValid;
    }
} // namespace sw
