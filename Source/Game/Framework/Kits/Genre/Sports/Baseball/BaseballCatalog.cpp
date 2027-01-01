#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Baseball/BaseballCatalog.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        constexpr int32   kBaseLegCount = 4;           ///< 홈에서 홈까지의 구간 수
        constexpr float32 kDiagonal     = 0.70710678f; ///< 베이스 사이 거리 1 이 X · Z 로 가는 몫(파울선은 45 도다)
    } // namespace

    float3 BaseballFieldDef::computeBasePoint( float32 run ) const
    {
        const float32 side                       = _baseDistance * kDiagonal;
        const float3  arrBase[kBaseLegCount + 1] = {
            float3{},
            float3{ side, 0.0f, side },
            float3{ 0.0f, 0.0f, side + side },
            float3{ -side, 0.0f, side },
            float3{}
        };
        const int32 leg = MathUtil::clamp( static_cast<int32>( run ), 0, kBaseLegCount - 1 );
        return float3::lerp( arrBase[leg], arrBase[leg + 1], run - static_cast<float32>( leg ) );
    }

    BaseballCatalog::BaseballCatalog() = default;

    XMLElementReadResult BaseballCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );
        // 칸 하나의 범위는 `PROPERTY( Min · Max )` 가 보고, 여기는 칸 사이의 약속만 본다.
        if ( static_cast<int32>( _field._listSpot.size() ) != kTeamSize )
            context.addError( "BaseballCatalog.SpotCount", "<Field> 의 <Spot> 이 %# 개입니다 - 선수 수 %# 와 같아야 합니다", _field._listSpot.size(), kTeamSize );
        if ( _zone._maxHeight <= _zone._minHeight )
            context.addError( "BaseballCatalog.ZoneReversed", "<Zone> 의 maxHeight 가 minHeight 보다 크지 않습니다" );
        if ( _delivery._maxHoldTime < _delivery._windupTime )
            context.addError( "BaseballCatalog.HoldTooShort", "<Delivery> 의 maxHoldTime 이 windupTime 보다 짧아 제때 놓을 수 없습니다" );
        if ( _swing._contact.computeExpiryTime( 0.0f ) >= _swing._swingTime.toSecondsFloat32() )
            context.addError( "BaseballCatalog.ContactTooLate", "<Contact> 의 늦은 창이 swingTime 보다 짧아야 합니다 - 공이 지나간 뒤의 스윙을 맞은 것으로 볼 수 없습니다" );
        const bool bSwingReversed = _swing._maxSpeed < _swing._minSpeed;
        const bool bThrowReversed = _fielding._maxThrowSpeed < _fielding._minThrowSpeed;
        const bool bBodyReversed  = bThrowReversed || _running._maxSpeed < _running._minSpeed;
        if ( bSwingReversed || bBodyReversed )
            context.addError( "BaseballCatalog.SpeedReversed", "<Swing> · <Fielding> · <Running> 가운데 최고 속력이 최저 속력보다 작은 줄이 있습니다" );
        if ( _pitchCatalog.getAll().empty() )
            context.addError( "BaseballCatalog.NoPitch", "<Pitch> 가 하나는 있어야 합니다" );
        if ( _botCatalog.getAll().empty() )
            context.addError( "BaseballCatalog.NoBot", "<Bot> 이 하나는 있어야 합니다" );
        return result;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<BaseballCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( BaseballCatalog, BaseballCatalog, SW_KIT_API, BaseballCatalog::kAssetType.withLoader( AssetTypeLoader::of<BaseballCatalog>( MemoryTag::Game ) ) );
} // namespace sw
