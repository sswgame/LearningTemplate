#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Soccer/SoccerCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    FieldBounds SoccerFieldDef::computeBounds() const
    {
        FieldBounds bounds;
        bounds._min = float2{ -_halfWidth, -_halfLength };
        bounds._max = float2{ _halfWidth, _halfLength };
        return bounds;
    }

    SoccerCatalog::SoccerCatalog() = default;

    XMLElementReadResult SoccerCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );
        // 칸 하나의 범위는 `PROPERTY( Min · Max )` 가 보고, 여기는 칸 사이의 약속만 본다.
        const bool bSpotsMatch = static_cast<int32>( _field._listKickOff.size() ) == kFieldCount && static_cast<int32>( _field._listSpot.size() ) == kFieldCount;
        if ( bSpotsMatch == false )
            context.addError( "SoccerCatalog.SpotCount", "<Field> 의 <KickOff> 가 %# 개, <Spot> 이 %# 개입니다 - 둘 다 필드 선수 수 %# 와 같아야 합니다", _field._listKickOff.size(), _field._listSpot.size(), kFieldCount );
        if ( _field._goalHalfWidth >= _field._halfWidth || _field._goalHeight >= _field._roofHeight )
            context.addError( "SoccerCatalog.GoalTooLarge", "<Field> 의 골대가 끝벽보다 큽니다" );
        if ( _shot._postInset >= _field._goalHalfWidth )
            context.addError( "SoccerCatalog.InsetTooLarge", "<Shot> 의 postInset 이 골대 반폭보다 커 겨눌 곳이 없습니다" );
        if ( _shot._maxHoldTime < _shot._chargeTime )
            context.addError( "SoccerCatalog.HoldTooShort", "<Shot> 의 maxHoldTime 이 chargeTime 보다 짧아 세기를 가득 채울 수 없습니다" );
        const bool bReversed = _shot._maxSpeed < _shot._minSpeed || _handling._maxSpeed < _handling._minSpeed || _keeper._maxReach < _keeper._minReach || _keeper._maxCatchSpeed < _keeper._minCatchSpeed;
        if ( bReversed )
            context.addError( "SoccerCatalog.RangeReversed", "<Shot> · <Handling> · <Keeper> 의 max 값이 짝이 되는 min 값보다 작습니다" );
        if ( _botCatalog.getAll().empty() )
            context.addError( "SoccerCatalog.NoBot", "<Bot> 이 하나는 있어야 합니다" );
        return result;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<SoccerCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( SoccerCatalog, SoccerCatalog, SW_KIT_API, SoccerCatalog::kAssetType.withLoader( AssetTypeLoader::of<SoccerCatalog>( MemoryTag::Game ) ) );
} // namespace sw
