#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerFacility.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct ScavengerFacilityInternal
        {
            /** @brief 방 번호의 id 입니다. 음수이면 바깥(`outside`), 0 이면 정문 방(`entrance`)입니다. */
            static hashed_string makeRoomID( int32 roomIndex )
            {
                if ( roomIndex < 0 )
                    return ScavengerFacility::getOutsideAreaID();
                if ( roomIndex == 0 )
                    return hashed_string( "entrance" );
                StringBuilder<constant::buffer::kMax32> text;
                text.appendFormat( "room%#", roomIndex );
                return hashed_string( text.view() );
            }

            static AreaDef makeArea( const hashed_string& id, const utf8* pRegion, int32 x, int32 y )
            {
                AreaDef area;
                area._id     = id;
                area._region = hashed_string( pRegion );
                area._x      = static_cast<float32>( x );
                area._y      = static_cast<float32>( y );
                return area;
            }

            /** @brief @p pUnlockFlag 가 있으면 그 플래그가 서야 지나는 잠긴 문입니다. 조건을 컴파일하지 못하면 false 입니다(잠긴 채 영영 열리지 않는 문을 남기지 않는다). */
            [[nodiscard]] static bool addLink( AreaGraph& graph, const hashed_string& from, const hashed_string& to, const utf8* pType, const FlagName* pUnlockFlag )
            {
                // 지역 그래프의 그냥 이름은 선언된 플래그다(`GameFlags::makeNameResolver`).
                const string_view condition = pUnlockFlag != nullptr ? string_view( pUnlockFlag->getString() ) : string_view{};
                return graph.addLink( from, to, hashed_string( pType ), condition, false ).has_value();
            }

            static const ScavengerScrapDef* pickScrap( const ScavengerCatalog& catalog, const ScavengerMoonDef& moon, DeterministicRandom32& random )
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

    ScavengerFacility::ScavengerFacility( const ScavengerCatalog& catalog, GameFlags& flags )
        : _graph{}
        , _pFlags{ &flags }
        , _pCatalog{ &catalog }
    {
    }

    const hashed_string& ScavengerFacility::getShipAreaID()
    {
        static const hashed_string s_ship{ "ship" };
        return s_ship;
    }

    const hashed_string& ScavengerFacility::getOutsideAreaID()
    {
        static const hashed_string s_outside{ "outside" };
        return s_outside;
    }

    bool ScavengerFacility::createLayout( const ScavengerMoonDef& moon, uint32 seed, float32 valueScale )
    {
        clear();
        _listLockedDoor.clear();
        const ScavengerCatalog& catalog = *_pCatalog;
        _layoutMoonID                   = moon._id;
        _layoutSeed                     = seed;
        DeterministicRandom32 random{ seed };
        using Internal                       = ScavengerFacilityInternal;
        const ScavengerFacilityDef& settings = catalog.getFacilitySettings();
        const hashed_string&        outside  = getOutsideAreaID();
        const hashed_string&        ship     = getShipAreaID();
        // 코드로 짓는 그래프다(`AreaGraph::addArea` · `addLink`, 절차 생성 용). 길은 지역을 가리키므로 지역을 먼저 넣는다.
        _graph.clear();
        (void)_graph.addArea( Internal::makeArea( outside, "Outside", 0, 0 ) ); // 빈 그래프라 겹치지 않는다
        (void)_graph.addArea( Internal::makeArea( ship, "Ship", constant::InvalidIndex::kInt32, 0 ) );
        bool bLinksValid = Internal::addLink( _graph, outside, ship, "Ship", nullptr );
        if ( moon._bCompany == false )
        {
            _roomCount = random.nextInt( settings._minRooms, settings._maxRooms );
            vector<int32> listDepth( static_cast<size_t>( _roomCount ), 0 );
            vector<int32> listParent( static_cast<size_t>( _roomCount ), constant::InvalidIndex::kInt32 );
            for ( int32 room = 1; room < _roomCount; ++room )
            {
                listParent[static_cast<size_t>( room )] = random.nextInt( 0, room - 1 );
                listDepth[static_cast<size_t>( room )]  = listDepth[static_cast<size_t>( listParent[static_cast<size_t>( room )] )] + 1;
            }
            for ( int32 room = 0; room < _roomCount; ++room )
            {
                (void)_graph.addArea( Internal::makeArea( Internal::makeRoomID( room ), "Facility", listDepth[static_cast<size_t>( room )] + 1, room ) ); // 번호마다 다른 id 다
            }

            bLinksValid = Internal::addLink( _graph, outside, Internal::makeRoomID( 0 ), "MainEntrance", nullptr ) && bLinksValid;
            for ( int32 room = 1; room < _roomCount; ++room )
            {
                const bool bRolled = random.nextChance( settings._lockedChance ); // 늘 굴린다(난수 순서를 지킨다)
                const bool bLast   = room + 1 == _roomCount && _listLockedDoor.empty();
                const bool bForced = bLast && settings._bLockOne && settings._lockedChance > 0.0f;
                const bool bLocked = bRolled || bForced;
                // 카탈로그가 읽을 때 잠길 수 있는 방마다 플래그가 있는지 봤다(`hasUnlockFlagForEveryRoom`).
                const FlagName* pUnlockFlag = bLocked ? &settings._listUnlockFlag[static_cast<size_t>( room - 1 )] : nullptr;
                if ( pUnlockFlag != nullptr )
                    _listLockedDoor.push_back( LockedDoor{ Internal::makeRoomID( room ), *pUnlockFlag } );
                _lockedDoorCount += bLocked ? 1 : 0;
                bLinksValid = Internal::addLink( _graph, Internal::makeRoomID( listParent[static_cast<size_t>( room )] ), Internal::makeRoomID( room ), "Door", pUnlockFlag ) && bLinksValid;
            }
            for ( int32 room = 2; room < _roomCount; ++room )
            {
                if ( random.nextChance( settings._loopChance ) == false )
                    continue;
                const int32 other = random.nextInt( 0, room - 1 );
                if ( other != listParent[static_cast<size_t>( room )] )
                    bLinksValid = Internal::addLink( _graph, Internal::makeRoomID( other ), Internal::makeRoomID( room ), "Door", nullptr ) && bLinksValid;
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
                bLinksValid = Internal::addLink( _graph, outside, Internal::makeRoomID( listExitCandidate[static_cast<size_t>( exitIndex )] ), "FireExit", nullptr ) && bLinksValid;
            }
        }
        if ( bLinksValid == false )
        {
            SW_LOG_ERROR_ID( "ScavengerFacility.LinkRefused", "Scavenger facility: a generated link was refused (unknown room or an undeclared unlock flag) - the layout is not used" );
            return false;
        }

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
        // 빌린 플래그는 나눠 쓴다. 판 수명으로 선언된 것(문 잠금 해제 — 카탈로그가 `Run` 인지 본다)만 지우고 영구 플래그는 남긴다.
        (void)_pFlags->clearLifetime( FlagLifetime::Run );
        if ( WorldSubsystem* const pWorlds = GameInstanceSubsystem::findSubsystem<WorldSubsystem>() )
            pWorlds->endRun(); // 판 수명인 월드의 상태도 같은 때에 버린다
        _listGroundScrap.clear();
        _roomCount       = 0;
        _lockedDoorCount = 0;
    }

    bool ScavengerFacility::unlockDoor( const hashed_string& roomID )
    {
        const LockedDoor* pDoor = VectorUtil::findBy<&LockedDoor::_roomID>( _listLockedDoor, roomID );
        if ( pDoor == nullptr || _pFlags->hasFlag( pDoor->_unlockFlag ) )
            return false;
        _pFlags->setFlag( pDoor->_unlockFlag );
        return true;
    }

    bool ScavengerFacility::toggleDoor( const hashed_string& roomID )
    {
        const LockedDoor* pDoor = VectorUtil::findBy<&LockedDoor::_roomID>( _listLockedDoor, roomID );
        if ( pDoor == nullptr )
            return false;
        if ( _pFlags->clearFlag( pDoor->_unlockFlag ) == false )
            _pFlags->setFlag( pDoor->_unlockFlag );
        return true;
    }

    int32 ScavengerFacility::getOpenDoorCount() const
    {
        int32 openCount = 0;
        for ( const LockedDoor& door : _listLockedDoor )
        {
            openCount += _pFlags->hasFlag( door._unlockFlag ) ? 1 : 0;
        }
        return openCount;
    }

    bool ScavengerFacility::isSecurityDoor( const hashed_string& roomID ) const
    {
        return VectorUtil::findBy<&LockedDoor::_roomID>( _listLockedDoor, roomID ) != nullptr;
    }

    hashed_string ScavengerFacility::getFirstSecurityDoor() const
    {
        return _listLockedDoor.empty() ? hashed_string{} : _listLockedDoor.front()._roomID;
    }

    bool ScavengerFacility::canTraverse( const hashed_string& fromID, const hashed_string& toID ) const
    {
        return _graph.canTraverse( fromID, toID, getFlags() );
    }

    optional<int32> ScavengerFacility::computeStepDistance( const hashed_string& fromID, const hashed_string& toID ) const
    {
        if ( fromID == toID )
            return 0;
        return computeRoutes( fromID ).findStepCount( toID );
    }

    float2 ScavengerFacility::computeDirection( const hashed_string& fromID, const hashed_string& toID ) const
    {
        const AreaDef* const pFrom = _graph.findArea( fromID );
        const AreaDef* const pTo   = _graph.findArea( toID );
        if ( pFrom == nullptr || pTo == nullptr )
            return float2{};
        const float2  delta{ pTo->_x - pFrom->_x, pTo->_y - pFrom->_y };
        const float32 length = delta.getLength();
        return length > MathUtil::kEpsilon ? float2{ delta._x / length, delta._y / length } : float2{};
    }

    float2 ScavengerFacility::computeTurnedFacing( const hashed_string& areaID, const float2& facing, int32 step ) const
    {
        const float32 current   = OrientationUtil::computeYaw( float3::fromHorizontal( facing ) );
        float32       bestDelta = MathUtil::kTwoPi;
        float2        best      = facing;
        for ( const AreaLink& link : _graph.getLinks() )
        {
            if ( link._from != areaID && link._to != areaID )
                continue;
            const float2 direction = computeDirection( areaID, link._from == areaID ? link._to : link._from );
            if ( direction._x == 0.0f && direction._y == 0.0f )
                continue;
            float32 delta = OrientationUtil::computeYaw( float3::fromHorizontal( direction ) ) - current;
            delta         = MathUtil::wrapAngle( step > 0 ? delta : -delta );
            if ( delta <= MathUtil::kLooseEpsilon )
                delta += MathUtil::kTwoPi; // 지금 보는 쪽은 한 바퀴 뒤다
            if ( delta >= bestDelta )
                continue;
            bestDelta = delta;
            best      = direction;
        }
        return best;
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
            VectorUtil::removeAt( _listGroundScrap, index );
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
        if ( bLayoutKnown == false )
            return;
        const ScavengerMoonDef* pMoon = facility._pCatalog->findMoon( facility._layoutMoonID );
        if ( pMoon == nullptr )
            return;
        // 지도만 다시 만든다. 빌린 플래그를 주면 `createLayout` 이 방금 읽은 문 잠금 해제(판 수명 플래그)를 지운다 — 주인은 플래그를 시설보다 먼저 읽는다.
        GameFlags         scratchFlags;
        ScavengerFacility built{ *facility._pCatalog, scratchFlags };
        if ( built.createLayout( *pMoon, facility._layoutSeed, 1.0f ) == false )
            return;
        facility._graph          = std::move( built._graph );
        facility._listLockedDoor = std::move( built._listLockedDoor );
    }

    SW_SERIALIZE_POST_READ( sw::ScavengerFacility, ScavengerFacility, &ScavengerFacility::rebuildLayoutAfterRead );

} // namespace sw
