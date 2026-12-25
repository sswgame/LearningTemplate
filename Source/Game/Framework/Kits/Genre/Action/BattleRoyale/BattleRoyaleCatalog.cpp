#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include <algorithm>

namespace sw
{
    BattleRoyaleCatalog::BattleRoyaleCatalog()
        : _throwableCatalog{}
        , _consumableCatalog{}
        , _stance{}
        , _sense{}
        , _bombing{}
        , _vehicle{}
        , _season{}
        , _lootSpotCatalog{}
        , _zone{}
        , _flight{}
        , _fall{}
        , _player{}
        , _supplyDrop{}
        , _mapSize{ 1000.0f }
    {
    }

    XMLElementReadResult BattleRoyaleCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        // 맵 크기가 깨진 글을 앞의 크기로 읽어 나가지 않는다(자기장 · 비행 경로가 말없이 다른 맵에서 돈다).
        auto [rootDef, bRootDefRead] = root.readProperties<BattleRoyaleCatalogRootDef>( context );
        if ( bRootDefRead == false )
            return XMLElementReadResult::makeFailed();
        _mapSize = rootDef._mapSize;

        using Element                          = XMLCatalogElement<BattleRoyaleCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&BattleRoyaleCatalog::_lootSpotCatalog>( "LootSpot" ),
            Element::of<&BattleRoyaleCatalog::_player>( "Player" ),
            Element::of<&BattleRoyaleCatalog::_flight>( "Flight" ),
            Element::of<&BattleRoyaleCatalog::_fall>( "Fall" ),
            Element::of<&BattleRoyaleCatalog::loadZone>( "Zone" ),
            Element::of<&BattleRoyaleCatalog::loadSupplyDrop>( "SupplyDrop" ),
            Element::of<&BattleRoyaleCatalog::_throwableCatalog>( "Throwable" ),
            Element::of<&BattleRoyaleCatalog::_consumableCatalog>( "Consumable" ),
            Element::of<&BattleRoyaleCatalog::_stance>( "Stance" ),
            Element::of<&BattleRoyaleCatalog::_sense>( "Sense" ),
            Element::of<&BattleRoyaleCatalog::loadBombing>( "Bombing" ),
            Element::of<&BattleRoyaleCatalog::_vehicle>( "Vehicle" ),
            Element::of<&BattleRoyaleCatalog::loadSeason>( "Season" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        if ( _zone._listPhase.empty() )
            context.addWarning( "BattleRoyaleCatalog.NoZonePhasesZone", "no zone phases - the zone never shrinks" );
        return result;
    }

    bool BattleRoyaleCatalog::loadZone( const XMLNode& node, ValidationContext& context )
    {
        auto [zone, bValid] = XMLFields::readProperties<BattleRoyaleZoneDef>( node, context );
        bValid              = GameDataXML::readChildrenInto( node, "Phase", context, zone._listPhase ) && bValid;
        if ( bValid == false )
            return false;
        _zone = zone;
        return true;
    }

    bool BattleRoyaleCatalog::loadSupplyDrop( const XMLNode& node, ValidationContext& context )
    {
        auto [supplyDrop, bSupplyDropRead] = XMLFields::readProperties<BattleRoyaleSupplyDropDef>( node, context );
        if ( bSupplyDropRead == false )
            return false;
        VectorUtil::sort( supplyDrop._listTime );
        _supplyDrop = supplyDrop;
        return true;
    }

    bool BattleRoyaleCatalog::loadBombing( const XMLNode& node, ValidationContext& context )
    {
        auto [bombing, bBombingRead] = XMLFields::readProperties<BattleRoyaleBombingDef>( node, context );
        if ( bBombingRead == false )
            return false;
        VectorUtil::sort( bombing._listTime );
        _bombing = bombing;
        return true;
    }

    bool BattleRoyaleCatalog::loadSeason( const XMLNode& node, ValidationContext& context )
    {
        auto [season, bValid] = XMLFields::readProperties<BattleRoyaleSeasonDef>( node, context );
        bValid                = GameDataXML::readChildrenInto( node, "Reward", context, season._listReward ) && bValid;
        if ( bValid == false )
            return false;
        for ( const BattleRoyaleSeasonRewardDef& reward : season._listReward )
        {
            if ( reward._lastTier > season._maxTier )
                context.addWarning( "BattleRoyaleCatalog.SeasonRewardPastMaxTier", "보상 줄의 lastTier 가 maxTier 를 넘습니다. 넘은 단계의 보상은 나오지 않습니다" );
        }
        _season = season;
        return true;
    }

    SW_GAME_ITEM_FRAGMENT( BattleRoyaleArmor, BattleRoyaleArmorFragment );
    SW_GAME_ITEM_FRAGMENT( BattleRoyaleBackpack, BattleRoyaleBackpackFragment );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<BattleRoyaleCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( BattleRoyaleCatalog, BattleRoyaleCatalog, SW_KIT_API, BattleRoyaleCatalog::kAssetType.withLoader( AssetTypeLoader::of<BattleRoyaleCatalog>( MemoryTag::Game ) ) );
} // namespace sw
