#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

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

            /** @brief `<Camp id at/>` · `<Beacon id at/>` 를 읽습니다. 한 지역에 하나씩이고, 두 번 적으면 원소 표(`once`)가 알린다. */
            [[nodiscard]] static bool readSite( const XMLNode& node, ValidationContext& context, AdventureSiteDef& outSite )
            {
                auto [def, bDefRead] = XMLFields::readProperties<AdventureSiteDef>( node, context );
                if ( bDefRead )
                    outSite = def;
                return bDefRead;
            }

            /** @brief `<Hall monster at/>` · `<Boss monster at/>` 한 줄을 읽습니다. */
            [[nodiscard]] static bool readSpawn( const XMLNode& node, ValidationContext& context, vector<AdventureSpawnDef>& outListSpawn )
            {
                auto [def, bDefRead] = XMLFields::readProperties<AdventureSpawnDef>( node, context );
                if ( bDefRead )
                    outListSpawn.push_back( def );
                return bDefRead;
            }

            /** @brief `<Prop>` · `<Plate>` 한 줄을 읽습니다. 자리는 부른 쪽이 검사합니다. */
            template <typename TDef>
            [[nodiscard]] static bool readEntry( const XMLNode& node, ValidationContext& context, vector<TDef>& outList )
            {
                auto [def, bDefRead] = XMLFields::readProperties<TDef>( node, context );
                if ( bDefRead )
                    outList.push_back( def );
                return bDefRead;
            }

            /** @brief 지역 하나의 자식(`<Camp>` · `<Beacon>` · `<Hall>` · `<Boss>` · `<Prop>` · `<Plate>` · `<Barrier>`)을 읽는 쪽입니다. 자리는 지역 경계 안이어야 한다. */
            struct RegionReader
            {
                AdventureRegionDef& _region;

                bool readBarrier( const XMLNode& node, ValidationContext& context )
                {
                    if ( readEntry( node, context, _region._listBarrier ) == false )
                        return false;
                    const AdventureBarrierDef& barrier = _region._listBarrier.back();
                    return validateInside( _region, barrier._min, "barrier min", context ) && validateInside( _region, barrier._max, "barrier max", context );
                }
                bool readCamp( const XMLNode& node, ValidationContext& context )
                {
                    return readSite( node, context, _region._camp ) && validateInside( _region, _region._camp._position, "camp", context );
                }
                bool readBeacon( const XMLNode& node, ValidationContext& context )
                {
                    return readSite( node, context, _region._beacon ) && validateInside( _region, _region._beacon._position, "beacon", context );
                }
                bool readHall( const XMLNode& node, ValidationContext& context )
                {
                    return readSpawn( node, context, _region._listHallSpawn ) && validateInside( _region, _region._listHallSpawn.back()._position, "hall spawn", context );
                }
                bool readBoss( const XMLNode& node, ValidationContext& context )
                {
                    return readSpawn( node, context, _region._listBossSpawn ) && validateInside( _region, _region._listBossSpawn.back()._position, "boss spawn", context );
                }
                bool readProp( const XMLNode& node, ValidationContext& context )
                {
                    return readEntry( node, context, _region._listProp ) && validateInside( _region, _region._listProp.back()._position, "prop", context );
                }
                bool readPlate( const XMLNode& node, ValidationContext& context )
                {
                    if ( readEntry( node, context, _region._listPlate ) == false || validateInside( _region, _region._listPlate.back()._position, "plate", context ) == false )
                        return false;
                    const AdventurePlateDef& plate = _region._listPlate.back();
                    if ( plate._kind != AdventurePlateKind::Race )
                        return true;
                    if ( plate._timeLimit <= Duration::zero() )
                    {
                        context.addError( "Adventure.RaceWithoutTime", "<Plate id=\"%#\"> is a Race but has no time", plate._id.c_str() );
                        return false;
                    }
                    return validateInside( _region, plate._end, "race end", context );
                }
                bool readCell( const XMLNode& node, ValidationContext& context )
                {
                    return readEntry( node, context, _region._listCell ) && validateInside( _region, _region._listCell.back()._position, "cell", context );
                }
            };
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
        using Internal  = AdventureRegionCatalogInternal;
        const utf8* pID = XMLReadUtil::findRequiredID( node, context );
        if ( pID == nullptr )
            return false;
        // 속성은 리플렉션 칸이다 — 빠진 경계 · 일어설 자리는 XMLFields.RequiredFieldMissing, 깨진 `x,z` 는 XMLFields.ValueUnreadable 로 이름과 함께 알린다.
        // 이 지역의 결과는 글에 지역 id 를 단다(출처 이름은 파일이다).
        PropertyReadResult<AdventureRegionDef> read   = XMLFields::readProperties<AdventureRegionDef>( node, context ); // 아래 람다가 잡으므로 구조적 바인딩으로 받지 않는다
        AdventureRegionDef&                    region = read._value;
        bool                                   bValid = read._bValid;
        if ( region._name.empty() )
            region._name = pID;
        const bool bEmptyBounds = region._min._x >= region._max._x || region._min._y >= region._max._y;
        if ( bValid && bEmptyBounds )
        {
            context.addError( "Adventure.RegionEmptyBounds", "<Region id=\"%#\">: min must be below max on both axes", pID );
            bValid = false;
        }
        bValid                  = bValid && Internal::validateInside( region, region._respawn, "respawn", context );
        const utf8* pStartQuest = node.findAttribute( "startQuest" );
        if ( pStartQuest != nullptr )
            XMLReadUtil::parseNameList( pStartQuest, context, region._listStartQuest );

        using Element                          = XMLCatalogElement<Internal::RegionReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&Internal::RegionReader::readCamp>( "Camp" ).once(),
            Element::of<&Internal::RegionReader::readBeacon>( "Beacon" ).once(),
            Element::of<&Internal::RegionReader::readHall>( "Hall" ),
            Element::of<&Internal::RegionReader::readBoss>( "Boss" ),
            Element::of<&Internal::RegionReader::readProp>( "Prop" ),
            Element::of<&Internal::RegionReader::readPlate>( "Plate" ),
            Element::of<&Internal::RegionReader::readCell>( "Cell" ),
            Element::of<&Internal::RegionReader::readBarrier>( "Barrier" ),
        };
        Internal::RegionReader reader{ region };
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
        if ( bValid == false )
            context.addError( "Adventure.RegionSkipped", "invalid fields - the region is skipped" );
        return bValid && GameDataXML::addUnique( region, context, *this );
    }
} // namespace sw

namespace sw
{
    /** @brief 지역 표의 데이터 종류입니다. 쓰는 쪽은 공유 캐시의 한 벌을 받는다(게임 기능이 게임 범위에 건다). */
    SW_MODULE_SHARED_ASSET_CACHE( AdventureRegions, AdventureRegionCatalog, SW_KIT_API, AdventureRegionCatalog::kAssetType.withLoader( AssetTypeLoader::of<AdventureRegionCatalog>( MemoryTag::Game ) ) );
} // namespace sw
