#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCampaign.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGBattlefield.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        bool isCommanderLost( const SRPGBattlefield& field, int32 team, bool& outbHasCommander )
        {
            outbHasCommander = false;
            bool bLost       = false;
            for ( const SRPGBattlefield::Unit& unit : field.getUnits() )
            {
                if ( unit._team != team || unit._bCommander == SW_FALSE )
                    continue;
                outbHasCommander = true;
                bLost            = bLost || unit._bAlive == SW_FALSE;
            }
            return bLost;
        }
    } // namespace

    MatchResult SRPGMissionRule::evaluate( const SRPGBattlefield& field, const SRPGMissionRule& rule )
    {
        if ( field.getTurn() <= 0 )
            return MatchResult::Ongoing;
        if ( field.countAlive( kPlayerTeam ) == 0 )
            return MatchResult::Lose;
        bool bPlayerHasCommander = false;
        if ( rule._bLoseOnCommander == SW_TRUE && isCommanderLost( field, kPlayerTeam, bPlayerHasCommander ) )
            return MatchResult::Lose;
        const bool bOverTurnLimit = rule._turnLimit > 0 && field.getTurn() > rule._turnLimit;
        if ( bOverTurnLimit && rule._objective != SRPGObjective::SurviveTurns )
            return MatchResult::Lose;

        switch ( rule._objective )
        {
            case SRPGObjective::DefeatAll:
            {
                return field.countAlive( kEnemyTeam ) == 0 ? MatchResult::Win : MatchResult::Ongoing;
            }
            case SRPGObjective::DefeatCommander:
            {
                bool       bEnemyHasCommander = false;
                const bool bLost              = isCommanderLost( field, kEnemyTeam, bEnemyHasCommander );
                if ( bEnemyHasCommander == false )
                    return field.countAlive( kEnemyTeam ) == 0 ? MatchResult::Win : MatchResult::Ongoing; // 지휘관이 없으면 전멸로 판정한다
                return bLost ? MatchResult::Win : MatchResult::Ongoing;
            }
            case SRPGObjective::ReachCell:
            {
                for ( const SRPGBattlefield::Unit& unit : field.getUnits() )
                {
                    if ( unit._team != kPlayerTeam || unit._bAlive == SW_FALSE )
                        continue;
                    if ( VectorUtil::contains( rule._listGoalCell, unit._cell ) )
                        return MatchResult::Win;
                }
                return MatchResult::Ongoing;
            }
            case SRPGObjective::SurviveTurns:
            {
                return bOverTurnLimit ? MatchResult::Win : MatchResult::Ongoing;
            }
        }
        return MatchResult::Ongoing;
    }

    bool SRPGChallenge::isMet( const SRPGBattlefield& field ) const
    {
        switch ( _type )
        {
            case SRPGChallengeType::WithinTurns:
                return field.getTurn() <= _value;
            case SRPGChallengeType::NoUnitLost:
                return ContainerUtil::containsIf( field.getUnits(), []( const SRPGBattlefield::Unit& unit )
                { return unit._team == kPlayerTeam && unit._bAlive == SW_FALSE; } ) == false;
            case SRPGChallengeType::DefeatAll:
                return field.countAlive( kEnemyTeam ) == 0;
        }
        return false;
    }

    SRPGCampaign::SRPGCampaign() = default;

    bool SRPGCampaign::initialize( const RunMapRules& settings, uint32 seed )
    {
        if ( _runMap.generate( settings, seed ) == false )
            return false;
        _seed = seed;
        _listRoster.clear();
        _funds          = 0;
        _challengeCount = 0;
        _captureCount   = 0;
        _drawCount      = 0;
        _bInMission     = SW_FALSE;
        _result         = MatchResult::Ongoing;
        return true;
    }

    expected<int32> SRPGCampaign::addRosterEntry( const SRPGCatalog& catalog, const hashed_string& unitID, const hashed_string& pilotID, int32 pilotLevel, bool bCommander )
    {
        if ( catalog.findUnit( unitID ) == nullptr || catalog.findPilot( pilotID ) == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "unknown unit or pilot id", unitID.c_str() } );
        SRPGRosterEntry entry;
        entry._unitID     = unitID;
        entry._pilotID    = pilotID;
        entry._bCommander = bCommander ? SW_TRUE : SW_FALSE;
        entry._pilotLevel.setLevel( catalog.getPilotCurve(), pilotLevel );
        entry._unitLevel.setLevel( catalog.getUnitCurve(), 1 );
        _listRoster.push_back( entry );
        return static_cast<int32>( _listRoster.size() ) - 1;
    }

    bool SRPGCampaign::startMission( int32 nodeIndex )
    {
        const bool bCannotStartMission = _result != MatchResult::Ongoing || _bInMission == SW_TRUE || _runMap.moveTo( nodeIndex ) == false;
        if ( bCannotStartMission )
            return false;
        _bInMission = SW_TRUE;
        return true;
    }

    int32 SRPGCampaign::deployRoster( SRPGBattlefield& field, const vector<int2>& listCell ) const
    {
        int32  placedCount = 0;
        size_t cellIndex   = 0;
        for ( size_t rosterIndex = 0; rosterIndex < _listRoster.size() && cellIndex < listCell.size(); ++rosterIndex )
        {
            const SRPGRosterEntry& entry = _listRoster[rosterIndex];
            if ( entry._bLost == SW_TRUE )
                continue;
            const expected<int32> unitIndex = field.addUnit( entry._unitID, entry._pilotID, kPlayerTeam, listCell[cellIndex], entry._pilotLevel.getLevel() );
            ++cellIndex;
            if ( unitIndex.has_value() == false )
                continue;
            SRPGBattlefield::Unit* pUnit = field.getMutableUnit( *unitIndex );
            if ( pUnit == nullptr )
                continue;
            field.setCommander( *unitIndex, entry._bCommander == SW_TRUE );
            pUnit->_pilotLevel  = entry._pilotLevel;
            pUnit->_unitLevel   = entry._unitLevel;
            pUnit->_rosterIndex = static_cast<int32>( rosterIndex );
            ++placedCount;
        }
        return placedCount;
    }

    void SRPGCampaign::collectWinRewards( const SRPGBattlefield& field, const SRPGMissionRule& rule )
    {
        for ( const SRPGChallenge& challenge : rule._listChallenge )
        {
            if ( challenge.isMet( field ) == false )
                continue;
            _funds += challenge._reward;
            ++_challengeCount;
        }
        if ( rule._bCaptureOnWin == SW_FALSE )
            return;
        // 노획한 유닛은 전장의 레벨 그대로 명단 끝에 든다. 지휘관 표시는 옮기지 않는다(아군 지휘관 상실 규칙이 노획한 유닛을 보지 않게).
        for ( const SRPGBattlefield::Unit& unit : field.getUnits() )
        {
            if ( unit._team != kEnemyTeam || unit._bAlive == SW_FALSE )
                continue;
            SRPGRosterEntry entry;
            entry._unitID     = unit._pDef->_id;
            entry._pilotID    = unit._pPilot->_id;
            entry._pilotLevel = unit._pilotLevel;
            entry._unitLevel  = unit._unitLevel;
            _listRoster.push_back( entry );
            ++_captureCount;
        }
    }

    expected<hashed_string> SRPGCampaign::drawUnit( const SRPGCatalog& catalog, const hashed_string& pilotID )
    {
        const int32 cost = catalog.getRules()._drawCost;
        if ( cost <= 0 || _result != MatchResult::Ongoing )
            return unexpected( Error{ Error::Type::InvalidArgument, "the catalog has no draw or the campaign is over" } );
        if ( _funds < cost )
            return unexpected( Error{ Error::Type::InvalidArgument, "not enough funds for a draw" } );
        // 판 시드와 뽑은 횟수로만 굴린다. 전장의 난수 수열을 쓰면 뽑기 한 번이 그 뒤 전투의 명중을 바꾼다.
        DeterministicRandom32 random;
        random.setSeed( DeterministicRandom32::deriveSeed( _seed, RandomMix::mix32( ( static_cast<uint32>( _drawCount ) + 1 ) * RandomMix::kCoordMultiplierY ) ) );
        const vector<SRPGUnitDef>& listUnit = catalog.getUnits();
        const optional<int32>      pick     = random.pickWeightedIndex( listUnit, []( const SRPGUnitDef& def )
        { return def._drawWeight; } );
        if ( pick.has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "no unit of the catalog has a draw weight" } );
        const hashed_string   unitID = listUnit[static_cast<size_t>( *pick )]._id;
        const expected<int32> entry  = addRosterEntry( catalog, unitID, pilotID );
        if ( entry.has_value() == false )
            return unexpected( entry.error() );
        _funds -= cost;
        ++_drawCount;
        return unitID;
    }

    void SRPGCampaign::finishMission( const SRPGBattlefield& field, MatchResult result, const SRPGMissionRule& rule )
    {
        if ( _bInMission == SW_FALSE || result == MatchResult::Ongoing )
            return;
        for ( const SRPGBattlefield::Unit& unit : field.getUnits() )
        {
            if ( unit._rosterIndex < 0 || unit._rosterIndex >= static_cast<int32>( _listRoster.size() ) )
                continue;
            SRPGRosterEntry& entry = _listRoster[static_cast<size_t>( unit._rosterIndex )];
            entry._pilotLevel      = unit._pilotLevel;
            entry._unitLevel       = unit._unitLevel;
            entry._unitID          = unit._pDef->_id; // 작전 중에 개발했으면 새 기체로 갱신한다
            if ( unit._bAlive == SW_FALSE )
                entry._bLost = SW_TRUE;
        }
        if ( result == MatchResult::Win )
            collectWinRewards( field, rule );
        const bool bAnyLeft = VectorUtil::containsBy<&SRPGRosterEntry::_bLost>( _listRoster, SW_FALSE );
        _bInMission         = SW_FALSE;
        if ( result == MatchResult::Lose || bAnyLeft == false )
            _result = MatchResult::Lose;
        else if ( _runMap.isFinished() )
            _result = MatchResult::Win; // 마지막 노드(보스)의 작전을 이겼다
    }

    hashed_string SRPGCampaign::getMissionType() const
    {
        const RunNode* pNode = _runMap.findNode( _runMap.getCurrent() );
        return pNode != nullptr ? pNode->_type : hashed_string{};
    }

    uint32 SRPGCampaign::getMissionSeed() const
    {
        return DeterministicRandom32::deriveSeed( _seed, RandomMix::mix32( static_cast<uint32>( _runMap.getCurrent() + 1 ) * RandomMix::kCoordMultiplierX ) );
    }

    void SRPGCampaign::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 지도도 리플렉션 칸이다(칸 사이 검사는 `RunMap::validateRead`)
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 끝난 판은 임무 중일 수 없고, 이긴 판은 지도 끝에 있다
        const bool bResultValid = _result == MatchResult::Ongoing || ( _bInMission == SW_FALSE && ( _result == MatchResult::Lose || ( _result == MatchResult::Win && _runMap.isFinished() ) ) );
        if ( io.validate( bResultValid ) == false )
            return;
        // 레벨은 안쪽 구조체 칸이라 그 형식의 칸 사이 검사(xp ≤ 총 xp)를 여기서 한다
        for ( const SRPGRosterEntry& entry : _listRoster )
        {
            io.validate( entry._pilotLevel.getXP() <= entry._pilotLevel.getTotalXP() && entry._unitLevel.getXP() <= entry._unitLevel.getTotalXP() );
        }
    }

} // namespace sw
