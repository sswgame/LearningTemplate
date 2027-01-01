#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Population/PopulationCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/World/Environment/HourKeyBlend.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        int32 getDensityCount( const PopulationDensityKey& key, PopulationType type )
        {
            return type == PopulationType::Crowd ? key._crowd : key._traffic;
        }
    } // namespace

    bool PopulationCatalog::hasZone( const hashed_string& zone ) const
    {
        return VectorUtil::findBy<&PopulationDensityKey::_zone>( _listDensity, zone ) != nullptr;
    }

    int32 PopulationCatalog::computeTargetCount( PopulationType type, const hashed_string& zone, float32 hour ) const
    {
        const hashed_string                keyOwner = hasZone( zone ) ? zone : hashed_string{};
        HourKeyBlend<PopulationDensityKey> blend{ hour };
        for ( const PopulationDensityKey& key : _listDensity )
        {
            if ( key._zone == keyOwner )
                blend.add( key );
        }
        if ( blend.isEmpty() )
            return 0; // 공통 줄이 없는 표의 구역 밖이다 — 아무도 세우지 않는다
        const float32 before = static_cast<float32>( getDensityCount( *blend.getBefore(), type ) );
        const float32 after  = static_cast<float32>( getDensityCount( *blend.getAfter(), type ) );
        return MathUtil::roundToInt<int32>( MathUtil::lerp( before, after, blend.getBlend() ) );
    }

    bool PopulationCatalog::hasMember( PopulationType type, const hashed_string& zone ) const
    {
        for ( const PopulationMember& member : _listMember )
        {
            if ( member._type == type && member._zone == zone )
                return true;
        }
        return false;
    }

    const PopulationMember* PopulationCatalog::pickMember( PopulationType type, const hashed_string& zone, DeterministicRandom32& random ) const
    {
        const hashed_string   memberOwner = hasMember( type, zone ) ? zone : hashed_string{};
        const optional<int32> index       = random.pickWeightedIndex( _listMember, [type, &memberOwner]( const PopulationMember& member )
        { return member._type == type && member._zone == memberOwner ? member._weight : 0.0f; } );
        return index.has_value() ? &_listMember[static_cast<size_t>( *index )] : nullptr;
    }

    void PopulationCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        for ( const PopulationMember& member : _listMember )
        {
            if ( member._prefab.empty() == false )
                inoutListPath.push_back( member._prefab.path() );
        }
    }

    XMLElementReadResult PopulationCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootParams, bRootParamsRead] = root.readProperties<PopulationCatalogRootParams>( context, &XMLFields::isChildReadByCaller );
        if ( bRootParamsRead == false )
            return XMLElementReadResult::makeFailed();
        _params                                = rootParams;
        using Element                          = XMLCatalogElement<PopulationCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&PopulationCatalog::loadDensity>( "Density" ),
            Element::of<&PopulationCatalog::loadMember>( "Member" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        return validate( context ) ? result : XMLElementReadResult::makeFailed();
    }

    bool PopulationCatalog::loadDensity( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _listDensity );
    }

    bool PopulationCatalog::loadMember( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _listMember );
    }

    bool PopulationCatalog::validate( ValidationContext& context ) const
    {
        const bool bRing    = _params._spawnInner < _params._spawnOuter;
        const bool bRecycle = _params._spawnOuter < _params._recycleDistance && _params._recycleDistance <= _params._maxDistance;
        bool       bValid   = bRing && bRecycle;
        if ( bValid == false )
        {
            context.addError( "PopulationCatalog.DistanceOrder", "distances need spawnInner < spawnOuter < recycleDistance <= maxDistance (%#, %#, %#, %#)", _params._spawnInner,
                              _params._spawnOuter, _params._recycleDistance, _params._maxDistance );
        }
        for ( size_t index = 0; index < _listDensity.size(); ++index )
        {
            const PopulationDensityKey& key = _listDensity[index];
            for ( size_t later = index + 1; later < _listDensity.size(); ++later )
            {
                if ( _listDensity[later]._zone != key._zone || _listDensity[later]._hour != key._hour )
                    continue;
                context.addError( "PopulationCatalog.DensityDuplicate", "<Density hour='%#' zone='%#'> is written twice", key._hour, key._zone.c_str() );
                bValid = false;
            }
            for ( const PopulationType type : { PopulationType::Crowd, PopulationType::Traffic } )
            {
                const bool bCovered = hasMember( type, key._zone ) || hasMember( type, hashed_string{} );
                if ( getDensityCount( key, type ) == 0 || bCovered )
                    continue;
                context.addError( "PopulationCatalog.MemberMissing", "<Density hour='%#' zone='%#'> wants %# but no <Member> can fill it", key._hour, key._zone.c_str(),
                                  type == PopulationType::Crowd ? "crowd" : "traffic" );
                bValid = false;
            }
        }
        return bValid;
    }

    /** @brief `PopulationCatalog` 의 데이터 파일 종류입니다. */
    SW_MODULE_SHARED_ASSET_CACHE( Population, PopulationCatalog, SW_GAME_API,
                                  PopulationCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<PopulationCatalog>( MemoryTag::Game ) ) );
} // namespace sw
