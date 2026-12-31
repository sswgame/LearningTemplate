#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Basketball/BasketballCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    BasketballCatalog::BasketballCatalog() = default;

    XMLElementReadResult BasketballCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );
        // 칸 하나의 범위는 `PROPERTY( Min · Max )` 가 보고, 여기는 칸 사이의 약속만 본다.
        if ( static_cast<int32>( _field._listSpot.size() ) != kTeamSize )
            context.addError( "BasketballCatalog.SpotCount", "<Field> 의 <Spot> 이 %# 개입니다 - 선수 수 %# 와 같아야 합니다", _field._listSpot.size(), kTeamSize );
        if ( _handling._maxSpeed < _handling._minSpeed )
            context.addError( "BasketballCatalog.SpeedReversed", "<Handling> 의 maxSpeed 가 minSpeed 보다 작습니다" );
        if ( _shot._maxHoldTime < _shot._chargeTime )
            context.addError( "BasketballCatalog.HoldTooShort", "<Shot> 의 maxHoldTime 이 chargeTime 보다 짧아 제때 놓을 수 없습니다" );
        if ( _botCatalog.getAll().empty() )
            context.addError( "BasketballCatalog.NoBot", "<Bot> 이 하나는 있어야 합니다" );
        return result;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<BasketballCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( BasketballCatalog, BasketballCatalog, SW_KIT_API, BasketballCatalog::kAssetType.withLoader( AssetTypeLoader::of<BasketballCatalog>( MemoryTag::Game ) ) );
} // namespace sw
