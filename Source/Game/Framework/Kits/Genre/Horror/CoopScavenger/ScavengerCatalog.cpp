#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    ScavengerCatalog::ScavengerCatalog()
        : _moonCatalog{}
        , _scrapCatalog{}
        , _threatCatalog{}
        , _listBuyRate{}
        , _quota{}
        , _day{}
        , _carry{}
        , _penalty{}
        , _facility{}
        , _senses{}
        , _terminalShopID{ ScavengerRootDef{}._terminalShopID }
        , _currency{ ScavengerRootDef{}._currency }
        , _crewHealth{ ScavengerRootDef{}._crewHealth }
    {
    }

    float32 ScavengerCatalog::computeBuyRate( int32 daysLeft ) const
    {
        if ( _listBuyRate.empty() )
            return 1.0f;
        if ( daysLeft <= _listBuyRate.front()._daysLeft )
            return _listBuyRate.front()._rate;
        for ( size_t index = 1; index < _listBuyRate.size(); ++index )
        {
            const ScavengerBuyRatePoint& upper = _listBuyRate[index];
            if ( daysLeft > upper._daysLeft )
                continue;
            const ScavengerBuyRatePoint& lower = _listBuyRate[index - 1];
            const float32                ratio = static_cast<float32>( daysLeft - lower._daysLeft ) / static_cast<float32>( upper._daysLeft - lower._daysLeft );
            return MathUtil::lerp( lower._rate, upper._rate, ratio );
        }
        return _listBuyRate.back()._rate;
    }

    XMLElementReadResult ScavengerCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<ScavengerRootDef>( context );
        if ( bRootDefRead )
        {
            _terminalShopID = rootDef._terminalShopID;
            _currency       = rootDef._currency;
            _crewHealth     = rootDef._crewHealth;
        }
        _listBuyRate.clear();
        using Element                          = XMLCatalogElement<ScavengerCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ScavengerCatalog::_quota>( "Quota" ),
            Element::of<&ScavengerCatalog::_listBuyRate>( "BuyRate" ),
            Element::of<&ScavengerCatalog::_day>( "Day" ),
            Element::of<&ScavengerCatalog::_carry>( "Carry" ),
            Element::of<&ScavengerCatalog::_penalty>( "Penalty" ),
            Element::of<&ScavengerCatalog::_facility>( "Facility" ),
            Element::of<&ScavengerCatalog::_scrapCatalog>( "Scrap" ),
            Element::of<&ScavengerCatalog::_moonCatalog>( "Moon" ),
            Element::of<&ScavengerCatalog::_threatCatalog>( "Threat" ),
            Element::of<&ScavengerCatalog::_senses>( "Senses" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        // 매입률 점은 남은 날 순서로 둔다. 같은 날이 두 번이면 어느 값인지 모르므로 오류다.
        VectorUtil::sort<SortStability::Stable>( _listBuyRate, []( const ScavengerBuyRatePoint& lhs, const ScavengerBuyRatePoint& rhs )
        { return lhs._daysLeft < rhs._daysLeft; } );
        for ( size_t index = 1; index < _listBuyRate.size(); ++index )
        {
            if ( _listBuyRate[index]._daysLeft == _listBuyRate[index - 1]._daysLeft )
                context.addError( "ScavengerCatalog.BuyRateDaysLeft", "buy rate for %# days left is given twice", _listBuyRate[index]._daysLeft );
        }

        if ( _moonCatalog.isEmpty() )
            context.addError( "ScavengerCatalog.NoMoonsNowhereLand", "no moons - nowhere to land" );
        // 잠긴 문은 방마다 선언된 플래그로 연다. 모자라면 지도를 만들 때 잠글 문의 플래그가 없다.
        if ( _facility.hasUnlockFlagForEveryRoom() == false )
        {
            context.addError( "ScavengerCatalog.FacilityUnlockFlagsMissing", "<Facility lockedChance> is above 0 but unlockFlags lists %# flags for %# lockable rooms (rooms 1..roomsMax-1)",
                              static_cast<uint64>( _facility._listUnlockFlag.size() ), _facility._maxRooms - 1 );
        }
        // 하루가 끝나면 시설이 판 수명 플래그를 지운다(`ScavengerFacility::clear`). 다른 수명의 플래그로 연 문은 다음 날의 새 시설에서도 열린 채 남는다.
        for ( const FlagName& flag : _facility._listUnlockFlag )
        {
            const optional<FlagLifetime> lifetime = FlagRegistry::findLifetime( flag );
            if ( lifetime.has_value() == false || *lifetime != FlagLifetime::Run )
                context.addError( "ScavengerCatalog.UnlockFlagNotRun", "<Facility unlockFlags> 의 플래그 '%#' 는 플래그 표에 lifetime 을 Run 으로 선언해야 합니다(아니면 하루가 끝나도 문이 열린 채 남는다)", flag.getString() );
        }
        return result;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<ScavengerCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( ScavengerCatalog, ScavengerCatalog, SW_KIT_API, ScavengerCatalog::kAssetType.withLoader( AssetTypeLoader::of<ScavengerCatalog>( MemoryTag::Game ) ) );
} // namespace sw
