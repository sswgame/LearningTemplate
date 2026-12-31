#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 자리 @p point 가 지역 경계 안인지 봅니다. 밖이면 @p context 에 오류를 적고 false 입니다. */
        [[nodiscard]] bool validateInside( const AdventureRegionDef& region, const float2& point, const utf8* pWhat, ValidationContext& context )
        {
            if ( region.contains( point ) )
                return true;
            context.addError( "Adventure.RegionPointOutside", "<Region id=\"%#\">: %# (%#, %#) is outside the region bounds", region._id.c_str(), pWhat, point._x, point._y );
            return false;
        }

        /** @brief 지역 하나의 자식(`<Camp>` · `<Beacon>` · `<Hall>` · `<Boss>` · `<Prop>` · `<Plate>` · `<Barrier>`)을 읽는 쪽입니다. 자리는 지역 경계 안이어야 한다. */
        struct RegionReader
        {
            AdventureRegionDef& _region;

            /** @brief id 를 가진 줄을 읽어 @p outList 에 더하고 더한 줄을 돌려줍니다. 지역 안에서 id 가 겹치거나 읽지 못하면 nullptr 입니다. */
            template <typename TDef>
            const TDef* readKeyed( const XMLNode& node, ValidationContext& context, vector<TDef>& outList ) const
            {
                const auto [def, bRead] = GameDataXML::readDef<TDef>( node, context );
                const bool bAdded       = bRead && GameDataXML::addUnique<&TDef::_id>( def, node, XMLSourceText{}, context, outList, _region._id.view() );
                return bAdded ? &outList.back() : nullptr;
            }
            bool readBarrier( const XMLNode& node, ValidationContext& context )
            {
                const AdventureBarrierDef* const pBarrier = readKeyed( node, context, _region._listBarrier );
                return pBarrier != nullptr && validateInside( _region, pBarrier->_min, "barrier min", context ) && validateInside( _region, pBarrier->_max, "barrier max", context );
            }
            bool readCamp( const XMLNode& node, ValidationContext& context )
            {
                return XMLElementValueRead::read( _region._camp, node, context ) && validateInside( _region, _region._camp._position, "camp", context );
            }
            bool readBeacon( const XMLNode& node, ValidationContext& context )
            {
                return XMLElementValueRead::read( _region._beacon, node, context ) && validateInside( _region, _region._beacon._position, "beacon", context );
            }
            bool readHall( const XMLNode& node, ValidationContext& context )
            {
                return GameDataXML::readInto( node, context, _region._listHallSpawn ) && validateInside( _region, _region._listHallSpawn.back()._position, "hall spawn", context );
            }
            bool readBoss( const XMLNode& node, ValidationContext& context )
            {
                return GameDataXML::readInto( node, context, _region._listBossSpawn ) && validateInside( _region, _region._listBossSpawn.back()._position, "boss spawn", context );
            }
            bool readProp( const XMLNode& node, ValidationContext& context )
            {
                const AdventurePropDef* const pProp = readKeyed( node, context, _region._listProp );
                return pProp != nullptr && validateInside( _region, pProp->_position, "prop", context );
            }
            bool readPlate( const XMLNode& node, ValidationContext& context )
            {
                const AdventurePuzzleDef* const pPlate = readKeyed( node, context, _region._listPlate );
                if ( pPlate == nullptr || validateInside( _region, pPlate->_position, "plate", context ) == false )
                    return false;
                if ( pPlate->_type != AdventurePuzzleType::Race )
                    return true;
                if ( pPlate->_timeLimit <= Duration::zero() )
                {
                    context.addError( "Adventure.RaceWithoutTime", "<Plate id=\"%#\"> is a Race but has no time", pPlate->_id.c_str() );
                    return false;
                }
                return validateInside( _region, pPlate->_end, "race end", context );
            }
            bool readCell( const XMLNode& node, ValidationContext& context )
            {
                return GameDataXML::readInto( node, context, _region._listCell ) && validateInside( _region, _region._listCell.back()._position, "cell", context );
            }
        };
    } // namespace

    bool AdventureRegionDef::isVisited( const GameFlags& flags ) const
    {
        return flags.hasFlag( _visitedFlag );
    }

    bool AdventureRegionDef::isBeaconLit( const GameFlags& flags ) const
    {
        return flags.hasFlag( _beaconFlag );
    }

    bool AdventureRegionDef::isEncounterCleared( const GameFlags& flags ) const
    {
        return flags.hasFlag( _clearedFlag );
    }

    const AdventureRegionDef* AdventureRegionCatalog::findAt( const float2& position ) const
    {
        return findIf( [&position]( const AdventureRegionDef& region )
        { return region.contains( position ); } );
    }

    const AdventureBarrierDef* AdventureRegionCatalog::findClosedBarrier( const float2& from, const float2& to, const GameFlags& flags ) const
    {
        for ( const AdventureRegionDef& region : getAll() )
        {
            for ( const AdventureBarrierDef& barrier : region._listBarrier )
            {
                // 들어서는 걸음만 막는다 — 안에 서 있으면 빠져나갈 수 있다.
                const bool bEntering = barrier.contains( to ) && barrier.contains( from ) == false;
                if ( bEntering && flags.hasFlag( barrier._flag ) == false )
                    return &barrier;
            }
        }
        return nullptr;
    }

    XMLElementReadResult AdventureRegionCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<AdventureRegionCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&AdventureRegionCatalog::loadRegion>( "Region" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool AdventureRegionCatalog::loadRegion( const XMLNode& node, ValidationContext& context )
    {
        // 속성은 리플렉션 칸이다 — 빠진 경계 · 일어설 자리는 XMLFields.RequiredFieldMissing, 깨진 `x,z` 는 XMLFields.ValueUnreadable 로 이름과 함께 알린다.
        // 이 지역의 결과는 글에 지역 id 를 단다(출처 이름은 파일이다).
        PropertyReadResult<AdventureRegionDef> read   = XMLFields::readProperties<AdventureRegionDef>( node, context, nullptr, &XMLFields::isChildReadByCaller ); // 아래 람다가 잡으므로 구조적 바인딩으로 받지 않는다
        AdventureRegionDef&                    region = read._value;
        bool                                   bValid = read._bValid;
        const utf8* const                      pID    = region._id.c_str();
        if ( region._name.empty() )
            region._name = pID;
        const bool bEmptyBounds = region._min._x >= region._max._x || region._min._y >= region._max._y;
        if ( bValid && bEmptyBounds )
        {
            context.addError( "Adventure.RegionEmptyBounds", "<Region id=\"%#\">: min must be below max on both axes", pID );
            bValid = false;
        }
        bValid = bValid && validateInside( region, region._respawn, "respawn", context );

        using Element                          = XMLCatalogElement<RegionReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&RegionReader::readCamp>( "Camp" ).once(),
            Element::of<&RegionReader::readBeacon>( "Beacon" ).once(),
            Element::of<&RegionReader::readHall>( "Hall" ),
            Element::of<&RegionReader::readBoss>( "Boss" ),
            Element::of<&RegionReader::readProp>( "Prop" ),
            Element::of<&RegionReader::readPlate>( "Plate" ),
            Element::of<&RegionReader::readCell>( "Cell" ),
            Element::of<&RegionReader::readBarrier>( "Barrier" ),
        };
        RegionReader reader{ region };
        // 경계가 틀리면 자리 검사가 모두 틀리므로 자식은 읽지 않는다.
        bValid = bValid && XMLElementReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{} ).isClean();
        // 봉화 · 전투의 진행은 판 상태의 깃발로만 남는다 — 깃발이 없으면 켠 봉화 · 깬 전투를 다음에 알아보지 못한다.
        const bool bBeaconWithoutFlag = region._beacon.isSet() && region._beaconFlag.isValid() == false;
        if ( bValid && bBeaconWithoutFlag )
        {
            context.addError( "Adventure.RegionBeaconFlagMissing", "<Region id=\"%#\"> has a <Beacon> but no beaconFlag", pID );
            bValid = false;
        }
        const bool bEncounterWithoutFlag = region.hasEncounter() && region._clearedFlag.isValid() == false;
        if ( bValid && bEncounterWithoutFlag )
        {
            context.addError( "Adventure.RegionClearedFlagMissing", "<Region id=\"%#\"> has a fight (<Hall> / <Boss>) but no clearedFlag", pID );
            bValid = false;
        }
        // 한 자리는 한 지역이다 — 겹치면 어느 지역에 들어섰는지가 표 순서에 기댄다.
        const AdventureRegionDef* pOverlap = findIf( [&region]( const AdventureRegionDef& other )
        { return region._min._x < other._max._x && other._min._x < region._max._x && region._min._y < other._max._y && other._min._y < region._max._y; } );
        if ( bValid && pOverlap != nullptr )
        {
            context.addError( "Adventure.RegionOverlap", "overlaps region '%#' - regions do not overlap", pOverlap->_id.c_str() );
            bValid = false;
        }
        // 물체 상태(`AdventureRelicState`)는 지역을 가리지 않고 id 로 찾는다.
        for ( const AdventurePropDef& prop : region._listProp )
        {
            const AdventureRegionDef* pOwner = findIf( [&prop]( const AdventureRegionDef& other )
            { return VectorUtil::findBy<&AdventurePropDef::_id>( other._listProp, prop._id ) != nullptr; } );
            if ( bValid && pOwner != nullptr )
            {
                context.addError( "Adventure.PropDefinedTwice", "<Prop id=\"%#\"> is already in region '%#'", prop._id.c_str(), pOwner->_id.c_str() );
                bValid = false;
            }
        }
        if ( bValid == false )
            context.addError( "Adventure.RegionSkipped", "invalid fields - the region is skipped" );
        return bValid && GameDataXML::addUnique( region, context, *this );
    }

    /** @brief 지역 표의 데이터 종류입니다. 쓰는 쪽은 공유 캐시의 한 벌을 받는다(게임 기능이 게임 범위에 건다). */
    SW_MODULE_SHARED_ASSET_CACHE( AdventureRegions, AdventureRegionCatalog, SW_KIT_API, AdventureRegionCatalog::kAssetType.withLoader( AssetTypeLoader::of<AdventureRegionCatalog>( MemoryTag::Game ) ) );
} // namespace sw
