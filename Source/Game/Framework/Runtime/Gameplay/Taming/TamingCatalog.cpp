#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TamingCatalog.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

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

    void TamingCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        for ( const TamingSpeciesDef& species : _speciesCatalog.getAll() )
        {
            for ( const AssetRef<PrefabAsset>* const pPrefab : { &species._creaturePrefab, &species._controllerPrefab } )
            {
                if ( pPrefab->empty() == false )
                    inoutListPath.push_back( pPrefab->path() );
            }
        }
    }

    bool TamingCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<TamingCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&TamingCatalog::loadSpecies>( "Species" ).uncounted(),
        };
        // 진화 대상 종의 존재는 카탈로그 공용 참조 검사(XMLCatalog.UnknownReference)가 본다
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement ).isClean();
    }

    bool TamingCatalog::loadSpecies( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<TamingSpeciesDef> read   = XMLFields::readProperties<TamingSpeciesDef>( node, context );
        bool                                 bValid = read._bValid;
        // 길든 생물에는 시간대 · 장소 · 교환을 주는 곳이 없다.
        constexpr EvolutionCondition kSupported = EvolutionCondition::Item | EvolutionCondition::Level | EvolutionCondition::Friendship | EvolutionCondition::Material;
        for ( const EvolutionDef& evolution : read._value._listEvolution )
        {
            const utf8* const pUnsupported = evolution.findUnsupportedCondition( kSupported );
            if ( pUnsupported == nullptr )
                continue;
            context.addError( "TamingCatalog.EvolutionConditionUnsupported", "species '%#' <Evolve to='%#'> cannot use '%#' - tamed creatures have no such condition", read._value._id.c_str(),
                              evolution._targetID.c_str(), pUnsupported );
            bValid = false;
        }
        return GameDataXML::validateAdded( _speciesCatalog.tryAdd( read._value ), context ) && bValid;
    }
} // namespace sw
