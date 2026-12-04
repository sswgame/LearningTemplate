#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AdventureRegionCatalogInternal
        {
            /** @brief 자리 @p point 가 지역 경계 안인지 봅니다. 밖이면 @p context 에 오류를 적고 false 입니다. */
            [[nodiscard]] static bool validateInside( const AdventureRegionDef& region, const float2& point, const utf8* pWhat, ValidationContext& context )
            {
                if ( region.contains( point ) )
                    return true;
                context.addError( "Adventure.RegionPointOutside", "<Region id=\"%#\">: %# (%#, %#) is outside the region bounds", region._id.c_str(), pWhat, point._x, point._y );
                return false;
            }

            /** @brief `<Camp id at/>` · `<Beacon id at/>` 를 읽습니다. 한 지역에 하나씩입니다. */
            [[nodiscard]] static bool readSite( const XMLNode& node, ValidationContext& context, AdventureSiteDef& outSite )
            {
                if ( outSite.isSet() )
                {
                    context.addError( "Adventure.RegionSiteRepeated", "<%#> is written twice - a region has one", node.getName() );
                    return false;
                }
                auto [def, bDefRead] = XMLFields::readProperties<AdventureSiteAttributeDef>( node, context );
                if ( bDefRead == false )
                    return false;
                outSite._id       = def._id;
                outSite._position = def._at;
                return true;
            }

            /** @brief `<Hall monster at/>` · `<Boss monster at/>` 한 줄을 읽습니다. */
            [[nodiscard]] static bool readSpawn( const XMLNode& node, ValidationContext& context, vector<AdventureSpawnDef>& outListSpawn )
            {
                auto [def, bDefRead] = XMLFields::readProperties<AdventureSpawnAttributeDef>( node, context );
                if ( bDefRead == false )
                    return false;
                AdventureSpawnDef spawn;
                spawn._monsterID = def._monster;
                spawn._position  = def._at;
                outListSpawn.push_back( spawn );
                return true;
            }
        };
    } // namespace

    const AdventureRegionDef* AdventureRegionCatalog::findAt( const float2& position ) const
    {
        return findIf( [&position]( const AdventureRegionDef& region )
        { return region.contains( position ); } );
    }

    uint32 AdventureRegionCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<AdventureRegionCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&AdventureRegionCatalog::loadRegion>( "Region" ),
        };
        return XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement )._loadedCount;
    }

    bool AdventureRegionCatalog::loadRegion( const XMLNode& node, ValidationContext& context )
    {
        using Internal  = AdventureRegionCatalogInternal;
        const utf8* pID = XMLReadUtil::findRequiredID( node, context );
        if ( pID == nullptr )
            return false;
        // 속성은 리플렉션 칸이다 — 빠진 경계 · 일어설 자리는 XMLFields.RequiredFieldMissing, 깨진 `x,z` 는 XMLFields.ValueUnreadable 로 이름과 함께 알린다.
        // 이 지역의 결과는 글에 지역 id 를 단다(출처 이름은 파일이다).
        auto [attribute, bValid] = XMLFields::readProperties<AdventureRegionAttributeDef>( node, context );
        AdventureRegionDef region;
        region._id      = attribute._id.empty() ? hashed_string( pID ) : attribute._id;
        region._name    = attribute._name.empty() ? string( pID ) : attribute._name;
        region._min     = attribute._min;
        region._max     = attribute._max;
        region._respawn = attribute._respawn;
        if ( bValid && ( region._min._x >= region._max._x || region._min._y >= region._max._y ) )
        {
            context.addError( "Adventure.RegionEmptyBounds", "<Region id=\"%#\">: min must be below max on both axes", pID );
            bValid = false;
        }
        bValid = bValid && Internal::validateInside( region, region._respawn, "respawn", context );
        if ( attribute._startQuest.empty() == false )
            XMLReadUtil::parseNameList( attribute._startQuest.c_str(), context, region._listStartQuest );

        for ( XMLNode child = node.findChild(); bValid && child; child = child.findNextSibling() )
        {
            if ( child.isNamed( "Camp" ) )
            {
                bValid = Internal::readSite( child, context, region._camp ) && Internal::validateInside( region, region._camp._position, "camp", context );
            }
            else if ( child.isNamed( "Beacon" ) )
            {
                bValid = Internal::readSite( child, context, region._beacon ) && Internal::validateInside( region, region._beacon._position, "beacon", context );
            }
            else if ( child.isNamed( "Hall" ) )
            {
                bValid = Internal::readSpawn( child, context, region._listHallSpawn ) && Internal::validateInside( region, region._listHallSpawn.back()._position, "hall spawn", context );
            }
            else if ( child.isNamed( "Boss" ) )
            {
                bValid = Internal::readSpawn( child, context, region._listBossSpawn ) && Internal::validateInside( region, region._listBossSpawn.back()._position, "boss spawn", context );
            }
            else
            {
                context.addError( "Adventure.RegionUnknownChild", "<Region id=\"%#\">: unknown child <%#>", pID, child.getName() );
                bValid = false;
            }
        }
        // 한 자리는 한 지역이다 — 겹치면 어느 지역에 들어섰는지가 표 순서에 기댄다.
        const AdventureRegionDef* pOverlap = findIf( [&region]( const AdventureRegionDef& other )
        { return region._min._x < other._max._x && other._min._x < region._max._x && region._min._y < other._max._y && other._min._y < region._max._y; } );
        if ( bValid && pOverlap != nullptr )
        {
            context.addError( "Adventure.RegionOverlap", "overlaps region '%#' - regions do not overlap", pOverlap->_id.c_str() );
            bValid = false;
        }
        if ( bValid == false )
            context.addError( "Adventure.RegionSkipped", "invalid fields - the region is skipped" );
        return bValid && add( region ) >= 0;
    }
} // namespace sw

namespace sw
{
    /** @brief 지역 표의 데이터 종류입니다. 쓰는 쪽은 공유 캐시의 한 벌을 받는다(게임 기능이 게임 범위에 건다). */
    SW_MODULE_SHARED_ASSET_CACHE( AdventureRegions, AdventureRegionCatalog, SW_KIT_API, AdventureRegionCatalog::kAssetType.withLoader( AssetTypeLoader::of<AdventureRegionCatalog>( MemoryTag::Game ) ) );
} // namespace sw
