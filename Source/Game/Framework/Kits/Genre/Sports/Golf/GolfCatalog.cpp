#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCourse.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    GolfCatalog::GolfCatalog() = default;

    XMLElementReadResult GolfCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );
        // 칸 하나의 범위는 `PROPERTY( Min · Max )` 가 보고, 여기는 칸 사이의 약속만 본다.
        const vector<GolfClubDef>& listClub = getClubs();
        if ( listClub.size() < 2 || listClub.back().isPutter() == false )
            context.addError( "GolfCatalog.NoPutter", "<Club> 은 치는 클럽부터 적고 마지막이 퍼터(launchAngle 0)여야 합니다" );
        for ( size_t index = 1; index < listClub.size(); ++index )
        {
            if ( listClub[index - 1].isPutter() || listClub[index]._range >= listClub[index - 1]._range )
                context.addError( "GolfCatalog.ClubOrder", "<Club id=\"%#\"> 의 range 가 앞 클럽보다 짧지 않거나 퍼터 뒤에 있습니다", listClub[index]._id.c_str() );
        }
        if ( getHoles().empty() || _botCatalog.getAll().empty() )
            context.addError( "GolfCatalog.NoHoleOrBot", "<Hole> 과 <Bot> 이 하나씩은 있어야 합니다" );
        for ( const GolfHoleDef& hole : getHoles() )
        {
            validateHole( hole, context );
        }
        return result;
    }

    void GolfCatalog::validateHole( const GolfHoleDef& hole, ValidationContext& context ) const
    {
        bool bGroundsKnown = _groundCatalog.find( hole._ground ) != nullptr;
        for ( const GolfZoneDef& zone : hole._listZone )
        {
            const bool bKnown   = _groundCatalog.find( zone._ground ) != nullptr;
            const bool bHasArea = zone._radius._x > 0.0f && zone._radius._y > 0.0f;
            if ( bKnown == false || bHasArea == false )
                context.addError( "GolfCatalog.BadZone", "<Hole id=\"%#\"> 의 <Zone ground=\"%#\"> 이 <Ground> 줄에 없거나 반지름이 0 이하입니다", hole._id.c_str(), zone._ground.c_str() );
            bGroundsKnown = bGroundsKnown && bKnown;
        }
        if ( bGroundsKnown == false )
        {
            context.addError( "GolfCatalog.UnknownGround", "<Hole id=\"%#\"> 의 지면을 모두 찾지 못했습니다", hole._id.c_str() );
            return;
        }
        GolfCourse course;
        course.initialize( *this, hole, float3{} );
        const float3 tee       = float3::fromHorizontal( hole._tee );
        const bool   bPlayable = course.computePenalty( tee ) == 0 && course.computePenalty( course.getPin() ) == 0;
        if ( bPlayable == false || course.getGround( course.getPin() )._bGreen == false )
            context.addError( "GolfCatalog.BadHolePlacement", "<Hole id=\"%#\"> 의 티나 핀이 경계 밖 · 벌타 지면이거나 핀이 그린(green) 위가 아닙니다", hole._id.c_str() );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<GolfCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( GolfCatalog, GolfCatalog, SW_KIT_API, GolfCatalog::kAssetType.withLoader( AssetTypeLoader::of<GolfCatalog>( MemoryTag::Game ) ) );
} // namespace sw
