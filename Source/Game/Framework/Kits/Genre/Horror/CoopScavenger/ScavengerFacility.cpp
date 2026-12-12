#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerFacility.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLWriter.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct ScavengerFacilityInternal
        {
            static string makeRoomText( int32 roomIndex )
            {
                if ( roomIndex == 0 )
                    return string( "entrance" );
                StringBuilder<constant::buffer::kMax32> text;
                text.appendFormat( "room%#", roomIndex );
                return string( text.view() );
            }

            static hashed_string makeRoomID( int32 roomIndex )
            {
                const string text = makeRoomText( roomIndex );
                return hashed_string( string_view( text.data(), text.size() ) );
            }

            /** @brief @p pID 가 nullptr 이면 방 번호의 id 입니다. */
            static void writeArea( XMLWriter& writer, const utf8* pID, int32 roomIndex, const utf8* pRegion, int32 x, int32 y )
            {
                writer.beginElement( "Area" );
                writer.attribute( "id", pID != nullptr ? string( pID ) : makeRoomText( roomIndex ) );
                writer.attribute( "region", pRegion );
                writer.attributeInt( "x", x );
                writer.attributeInt( "y", y );
                writer.endElement();
            }

            /** @brief 바깥과 배를 잇는 `Ship` 길입니다. */
            static void writeShipLink( XMLWriter& writer )
            {
                writer.beginElement( "Link" );
                writer.attribute( "from", "outside" );
                writer.attribute( "to", "ship" );
                writer.attribute( "kind", "Ship" );
                writer.endElement();
            }

            /** @brief 방 번호가 음수이면 바깥(`outside`)입니다. @p pUnlockFlag 가 있으면 그 플래그가 서야 지나는 잠긴 문입니다. */
            static void writeLink( XMLWriter& writer, int32 fromRoom, int32 toRoom, const utf8* pKind, const FlagName* pUnlockFlag )
            {
                writer.beginElement( "Link" );
                writer.attribute( "from", fromRoom < 0 ? string( "outside" ) : makeRoomText( fromRoom ) );
                writer.attribute( "to", makeRoomText( toRoom ) );
                writer.attribute( "kind", pKind );
                if ( pUnlockFlag != nullptr )
                    writer.attribute( "requires", pUnlockFlag->getString() ); // 지역 그래프의 그냥 이름은 선언된 플래그다(`GameFlags::makeNameResolver`)
                writer.endElement();
            }

            static const ScavengerScrapDef* pickScrap( const ScavengerCatalog& catalog, const ScavengerMoonDef& moon, GameRandom& random )
            {
                // 위성이 목록을 주면 그 안에서, 아니면 카탈로그 전체에서 고른다. 가중치 뽑기 하나(`nextFloat` 한 번)를 같이 쓴다.
                if ( moon._listScrap.empty() )
                {
                    const vector<ScavengerScrapDef>& listScrap = catalog.getScraps();
                    const optional<int32>            index     = random.pickWeightedIndex( listScrap, []( const ScavengerScrapDef& def )
                                   { return def._spawnWeight; } );
                    return index.has_value() ? listScrap.data() + *index : nullptr;
                }
                // 목록의 모르는 이름은 카탈로그가 읽을 때 오류로 알렸다 — 뽑히지 않게 무게 0 으로 친다(내리는 순간 빈 포인터를 읽지 않는다).
                const optional<int32> index = random.pickWeightedIndex( moon._listScrap, [&catalog]( const hashed_string& scrapID )
                {
                    const ScavengerScrapDef* pDef = catalog.findScrap( scrapID );
                    return pDef != nullptr ? pDef->_spawnWeight : 0.0f;
                } );
                return index.has_value() ? catalog.findScrap( moon._listScrap[static_cast<size_t>( *index )] ) : nullptr;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ScavengerFacility::ScavengerFacility()
        : _graph{}
        , _pFlags{ nullptr }
        , _pCatalog{ nullptr }
    {
    }

    bool ScavengerFacility::createLayout( const ScavengerCatalog& catalog, const ScavengerMoonDef& moon, uint32 seed, float32 valueScale )
    {
        clear();
        _listLockedDoor.clear();
        _pCatalog     = &catalog;
        _layoutMoonID = moon._id;
        _layoutSeed   = seed;
        GameRandom                  random{ seed };
        const ScavengerFacilityDef& settings = catalog.getFacilitySettings();
        string                      xml;
        XMLWriter                   writer{ xml };
        writer.beginElement( "AreaGraph" );
        ScavengerFacilityInternal::writeArea( writer, "outside", 0, "Outside", 0, 0 );
        ScavengerFacilityInternal::writeArea( writer, "ship", 0, "Ship", constant::invalid_index::kInt32, 0 );
        if ( moon._bCompany == false )
        {
            _roomCount = random.nextInt( settings._minRooms, settings._maxRooms );
            vector<int32> listDepth( static_cast<size_t>( _roomCount ), 0 );
            vector<int32> listParent( static_cast<size_t>( _roomCount ), constant::invalid_index::kInt32 );
            for ( int32 room = 1; room < _roomCount; ++room )
            {
                listParent[static_cast<size_t>( room )] = random.nextInt( 0, room - 1 );
                listDepth[static_cast<size_t>( room )]  = listDepth[static_cast<size_t>( listParent[static_cast<size_t>( room )] )] + 1;
            }
            for ( int32 room = 0; room < _roomCount; ++room )
            {
                ScavengerFacilityInternal::writeArea( writer, nullptr, room, "Facility", listDepth[static_cast<size_t>( room )] + 1, room );
            }

            ScavengerFacilityInternal::writeShipLink( writer );
            ScavengerFacilityInternal::writeLink( writer, constant::invalid_index::kInt32, 0, "MainEntrance", nullptr );
            for ( int32 room = 1; room < _roomCount; ++room )
            {
                const bool bLocked = random.nextChance( settings._lockedChance );
                // 카탈로그가 읽을 때 잠길 수 있는 방마다 플래그가 있는지 봤다(`hasUnlockFlagForEveryRoom`).
                const FlagName* pUnlockFlag = bLocked ? &settings._listUnlockFlag[static_cast<size_t>( room - 1 )] : nullptr;
                if ( pUnlockFlag != nullptr )
                    _listLockedDoor.push_back( LockedDoor{ ScavengerFacilityInternal::makeRoomID( room ), *pUnlockFlag } );
                _lockedDoorCount += bLocked ? 1 : 0;
                ScavengerFacilityInternal::writeLink( writer, listParent[static_cast<size_t>( room )], room, "Door", pUnlockFlag );
            }
            for ( int32 room = 2; room < _roomCount; ++room )
            {
                if ( random.nextChance( settings._loopChance ) == false )
                    continue;
                const int32 other = random.nextInt( 0, room - 1 );
                if ( other != listParent[static_cast<size_t>( room )] )
                    ScavengerFacilityInternal::writeLink( writer, other, room, "Door", nullptr );
            }
            // 화재 출구는 정문에서 가장 깊은 방부터 만든다(같으면 번호 순).
            vector<int32> listExitCandidate;
            for ( int32 room = 1; room < _roomCount; ++room )
            {
                listExitCandidate.push_back( room );
            }
            VectorUtil::sort<SortStability::Stable>( listExitCandidate, [&]( int32 lhs, int32 rhs )
            { return listDepth[static_cast<size_t>( lhs )] > listDepth[static_cast<size_t>( rhs )]; } );
            const int32 exitCount = MathUtil::min( settings._fireExits, static_cast<int32>( listExitCandidate.size() ) );
            for ( int32 exitIndex = 0; exitIndex < exitCount; ++exitIndex )
            {
                ScavengerFacilityInternal::writeLink( writer, constant::invalid_index::kInt32, listExitCandidate[static_cast<size_t>( exitIndex )], "FireExit", nullptr );
            }
        }
        else
        {
            ScavengerFacilityInternal::writeShipLink( writer );
        }
        writer.endElement();
        SW_ASSERT( writer.isComplete() );
        if ( _graph.loadFromDetachedText( string_view( xml.data(), xml.size() ), "ScavengerFacility" ) == false )
            return false;

        if ( _roomCount <= 0 || catalog.getScraps().empty() )
            return true;
        const int32 scrapCount = random.nextInt( moon._minScrap, moon._maxScrap );
        for ( int32 scrapIndex = 0; scrapIndex < scrapCount; ++scrapIndex )
        {
            const int32              room = random.nextInt( 0, _roomCount - 1 );
            const ScavengerScrapDef* pDef = ScavengerFacilityInternal::pickScrap( catalog, moon, random );
            if ( pDef == nullptr )
                break;
            const float32  baseValue = static_cast<float32>( random.nextInt( pDef->_minValue, pDef->_maxValue ) );
            const float32  moonScale = moon._maxValueScale > moon._minValueScale ? random.nextRange( moon._minValueScale, moon._maxValueScale ) : moon._minValueScale;
            ScavengerScrap scrap;
            scrap._scrapID    = pDef->_id;
            scrap._weight     = pDef->_weight;
            scrap._value      = MathUtil::roundToInt<int32>( baseValue * moonScale * MathUtil::max( 0.0f, valueScale ) );
            scrap._bTwoHanded = pDef->_bTwoHanded;
            (void)placeScrap( scrap, ScavengerFacilityInternal::makeRoomID( room ) );
        }
        return true;
    }

    void ScavengerFacility::clear()
    {
        // 빌린 플래그는 나눠 쓴다. 이 시설이 둔 잠금 해제만 지운다.
        for ( const FlagName& flag : _listUnlockedFlag )
        {
            if ( _pFlags != nullptr )
                (void)_pFlags->clearFlag( flag );
        }
        _listUnlockedFlag.clear();
        _listGroundScrap.clear();
        _roomCount       = 0;
        _lockedDoorCount = 0;
    }

    bool ScavengerFacility::unlockDoor( const hashed_string& roomID )
    {
        const LockedDoor* pDoor      = VectorUtil::findBy<&LockedDoor::_roomID>( _listLockedDoor, roomID );
        const bool        bDoorKnown = _pFlags != nullptr && pDoor != nullptr;
        if ( bDoorKnown == false || _pFlags->hasFlag( pDoor->_unlockFlag ) )
            return false;
        _pFlags->setFlag( pDoor->_unlockFlag );
        _listUnlockedFlag.push_back( pDoor->_unlockFlag );
        return true;
    }

    bool ScavengerFacility::canTraverse( const hashed_string& fromID, const hashed_string& toID ) const
    {
        return _graph.canTraverse( fromID, toID, getFlags() );
    }

    const GameFlags& ScavengerFacility::getFlags() const
    {
        static const GameFlags kNoFlags; // 빌리지 않은 시설이므로 잠긴 문은 닫힌 채이다
        return _pFlags != nullptr ? *_pFlags : kNoFlags;
    }

    uint32 ScavengerFacility::placeScrap( const ScavengerScrap& scrap, const hashed_string& areaID )
    {
        ScavengerScrap placed = scrap;
        placed._areaID        = areaID;
        if ( placed._uid == 0u )
            placed._uid = _nextUid++;
        _listGroundScrap.push_back( placed );
        return placed._uid;
    }

    bool ScavengerFacility::tryTakeScrap( uint32 uid, const hashed_string& areaID, ScavengerScrap& outScrap )
    {
        for ( size_t index = 0; index < _listGroundScrap.size(); ++index )
        {
            if ( _listGroundScrap[index]._uid != uid || _listGroundScrap[index]._areaID != areaID )
                continue;
            outScrap         = _listGroundScrap[index];
            outScrap._areaID = hashed_string{};
            _listGroundScrap.erase( _listGroundScrap.begin() + static_cast<ptrdiff_t>( index ) );
            return true;
        }
        return false;
    }

    const ScavengerScrap* ScavengerFacility::findGroundScrap( uint32 uid ) const
    {
        return VectorUtil::findBy<&ScavengerScrap::_uid>( _listGroundScrap, uid );
    }

    int32 ScavengerFacility::computeGroundValue() const
    {
        int32 total = 0;
        for ( const ScavengerScrap& scrap : _listGroundScrap )
        {
            total += scrap.isBody() ? 0 : scrap._value;
        }
        return total;
    }

    void ScavengerFacility::validateRead( ValidationContext& context ) const
    {
        for ( const ScavengerScrap& scrap : _listGroundScrap )
        {
            // 번호는 `placeScrap` 이 나눠 준다. 다음 번호 이상이면 새로 놓는 고철과 겹쳐 찾기가 엉뚱한 것을 집는다.
            if ( scrap._uid == 0u || scrap._uid >= _nextUid )
                context.addError( "ScavengerFacility.ScrapUidOutOfRange", "ground scrap uid %# is not in 1..%#", scrap._uid, _nextUid - 1u );
        }
        if ( _layoutMoonID.empty() )
            return;
        // 시드 0 은 난수의 고정점이라 만든 지도에는 없다. 그래프가 비었으면 카탈로그가 없거나 그 위성이 없거나 다시 만들기가 실패했다(`rebuildLayoutAfterRead`).
        if ( _layoutSeed == 0u )
            context.addError( "ScavengerFacility.LayoutSeedZero", "the layout of moon '%#' has seed 0", _layoutMoonID );
        else if ( _graph.getAreas().empty() )
            context.addError( "ScavengerFacility.LayoutNotRebuilt", "the layout of moon '%#' cannot be rebuilt from the borrowed catalog", _layoutMoonID );
    }

    void ScavengerFacility::rebuildLayoutAfterRead( void* pFacility )
    {
        ScavengerFacility& facility = *static_cast<ScavengerFacility*>( pFacility );
        facility._graph.clear();
        facility._listLockedDoor.clear();
        const bool bLayoutKnown = facility._layoutMoonID.empty() == false && facility._layoutSeed != 0u;
        if ( bLayoutKnown == false || facility._pCatalog == nullptr )
            return;
        const ScavengerMoonDef* pMoon = facility._pCatalog->findMoon( facility._layoutMoonID );
        if ( pMoon == nullptr )
            return;
        ScavengerFacility built;
        if ( built.createLayout( *facility._pCatalog, *pMoon, facility._layoutSeed, 1.0f ) == false )
            return;
        facility._graph          = std::move( built._graph );
        facility._listLockedDoor = std::move( built._listLockedDoor );
    }

    SW_SERIALIZE_POST_READ( sw::ScavengerFacility, ScavengerFacility, &ScavengerFacility::rebuildLayoutAfterRead );

} // namespace sw
