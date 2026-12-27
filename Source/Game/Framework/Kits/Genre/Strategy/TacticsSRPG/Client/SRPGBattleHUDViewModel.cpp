#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/SRPGBattleHUDViewModel.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 계통도에 적는 개발 분기 수의 상한입니다(HUD 문서의 줄 수). */
        constexpr int32 kMaxDevelopBranch = 2;
    } // namespace

    int32 SRPGBattleHUDViewModel::show( const SRPGGameModeComponent& director, const int2& cursor, SRPGBattleHUDScreen screen )
    {
        const SRPGBattlefield& field    = director.getField();
        const SRPGCampaign&    campaign = director.getCampaign();

        StringBuilder<constant::buffer::kMax256> status;
        status.appendFormat( "Mission %#  Turn %#  Funds %#  Speed x%#", *director.findMission(), field.getTurn(), campaign.getFunds(), director.getSpeed().getTimeScale() );
        (void)SW_SET_VIEW_MODEL_FIELD( _status, status.view() );

        const optional<int32>                    cursorUnit = field.findUnitAt( cursor );
        const SRPGUnit* const                    pCursor    = cursorUnit.has_value() ? field.findUnit( *cursorUnit ) : nullptr;
        StringBuilder<constant::buffer::kMax256> unitLine;
        if ( pCursor != nullptr )
        {
            unitLine.appendFormat( "%#  HP %#/%#  EN %#  Morale %# (tier %#)", pCursor->_pDef->_name.c_str(), pCursor->_hp, pCursor->_pDef->_hp, pCursor->_en, pCursor->_morale,
                                   field.getSettings().countMoraleTier( pCursor->_morale ) );
        }
        (void)SW_SET_VIEW_MODEL_FIELD( _unit, unitLine.view() );

        // 계통도: 고른 유닛, 없으면 커서 밑 유닛, 그도 없으면 첫 유닛(아군이 먼저 선다)의 기체와 개발 분기다.
        const SRPGUnit* pShown = field.findUnit( director.getSelectedUnit() );
        if ( pShown == nullptr )
            pShown = pCursor != nullptr ? pCursor : field.findUnit( 0 );
        const SRPGCatalog* const                 pCatalog    = director.findCatalog();
        int32                                    branchCount = 0;
        StringBuilder<constant::buffer::kMax128> arrLine[kMaxDevelopBranch + 1];
        if ( pShown != nullptr && pCatalog != nullptr )
        {
            const int32 unitLevel = pShown->_unitLevel.getLevel();
            arrLine[0].appendFormat( "%#  unit Lv %#", pShown->_pDef->_name.c_str(), unitLevel );
            for ( const SRPGUpgradePath& path : pShown->_pDef->_listDevelop )
            {
                const SRPGUnitDef* const pTarget = pCatalog->findUnit( path._unitID );
                if ( pTarget == nullptr || branchCount >= kMaxDevelopBranch )
                    continue;
                ++branchCount;
                arrLine[branchCount].appendFormat( "-> %#  (unit Lv %#, %#)", pTarget->_name.c_str(), path._requiredLevel, unitLevel >= path._requiredLevel ? "ready" : "locked" );
            }
        }
        (void)SW_SET_VIEW_MODEL_FIELD( _developTree1, arrLine[0].view() );
        (void)SW_SET_VIEW_MODEL_FIELD( _developTree2, arrLine[1].view() );
        (void)SW_SET_VIEW_MODEL_FIELD( _developTree3, arrLine[2].view() );

        StringBuilder<constant::buffer::kMax128> draw;
        draw.appendFormat( "Draw cost %#  Funds %#  Roster %#  Draws %#", field.getSettings()._drawCost, campaign.getFunds(), campaign.getRoster().size(), campaign.getDrawCount() );
        (void)SW_SET_VIEW_MODEL_FIELD( _drawText, draw.view() );

        (void)SW_SET_VIEW_MODEL_SHOWN( _autoVisibility, director.isAutoBattleOn() );
        (void)SW_SET_VIEW_MODEL_SHOWN( _developTreeVisibility, screen == SRPGBattleHUDScreen::DevelopTree );
        (void)SW_SET_VIEW_MODEL_SHOWN( _drawVisibility, screen == SRPGBattleHUDScreen::Draw );
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, director.getMatchResult() == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, director.getMatchResult() == MatchResult::Lose );
        return branchCount;
    }
} // namespace sw
