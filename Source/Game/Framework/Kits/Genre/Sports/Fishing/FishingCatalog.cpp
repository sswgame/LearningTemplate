#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, FishFight, ItemFragmentRegistration::of<FishFightFragment>() );

    bool FishFightFragment::load( const XMLNode& node, ValidationContext& context )
    {
        auto [fragment, bFragmentRead] = XMLFields::readProperties<FishFightFragment>( node, context );
        if ( bFragmentRead == false )
            return false;
        *this = fragment;
        if ( _maxGram < _minGram )
        {
            context.addError( "Fishing.GramRangeReversed", "<FishFight> maxGram %# 이 minGram %# 보다 작다", _maxGram, _minGram );
            return false;
        }
        return true;
    }

    FishingCatalog::FishingCatalog() = default;

    XMLElementReadResult FishingCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );
        if ( getRivals().empty() )
            context.addError( "Fishing.NoRival", "<Rival> 이 하나도 없다" );
        // 던진 거리마다 띠가 꼭 하나이려면 첫 띠가 0 에서 시작하고 차례로 멀어져야 한다.
        const vector<FishingZoneDef>& listZone = getZones();
        if ( listZone.empty() || listZone.front()._fromDistance > 0.0f )
            context.addError( "Fishing.ZoneNotFromShore", "fromDistance 0 인 첫 <Zone> 이 없다" );
        for ( size_t index = 0; index < listZone.size(); ++index )
        {
            const FishingZoneDef& zone = listZone[index];
            if ( index > 0 && zone._fromDistance <= listZone[index - 1]._fromDistance )
                context.addError( "Fishing.ZoneOrder", "<Zone id=\"%#\"> 의 fromDistance 가 앞 띠보다 멀지 않다", zone._id.c_str() );
            if ( zone._maxBiteDelay < zone._minBiteDelay || zone._maxSize < zone._minSize )
                context.addError( "Fishing.ZoneRangeReversed", "<Zone id=\"%#\"> 의 biteDelay 나 size 범위가 뒤집혔다", zone._id.c_str() );
        }
        return result;
    }

    int32 FishingCatalog::findZoneIndex( float32 distance ) const
    {
        const optional<int32> index = VectorUtil::findLastIndexIf<int32>( getZones(), [distance]( const FishingZoneDef& zone )
        { return zone._fromDistance <= distance; } );
        return index.value( SW_FUNCTION_SIGNATURE ); // 첫 띠가 0 에서 시작한다(`loadRoot`)
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<FishingCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( FishingCatalog, FishingCatalog, SW_KIT_API, FishingCatalog::kAssetType.withLoader( AssetTypeLoader::of<FishingCatalog>( MemoryTag::Game ) ) );
} // namespace sw
