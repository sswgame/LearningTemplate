#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/SRPGBattleHUDViewModel.h"

#include "Core/Container/string.h"

#include "Engine/Text/Localization/LocalizedText.h"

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

        // 글은 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다(기체 이름의 원문이 키다).
        const string status = SW_LOCALIZED_MESSAGE( "SRPG", "Status" )
                                  .addInteger( "mission", *director.findMission() )
                                  .addInteger( "turn", field.getTurn() )
                                  .addInteger( "funds", campaign.getFunds() )
                                  .addDecimal( "speed", director.getSpeed().getTimeScale() )
                                  .str();
        (void)SW_SET_VIEW_MODEL_FIELD( _status, string_view{ status } );

        const optional<int32> cursorUnit = field.findUnitAt( cursor );
        const SRPGUnit* const pCursor    = cursorUnit.has_value() ? field.findUnit( *cursorUnit ) : nullptr;
        string                unitLine;
        if ( pCursor != nullptr )
        {
            unitLine = SW_LOCALIZED_MESSAGE( "SRPG", "Unit" )
                           .addKey( "name", pCursor->_pDef->_name )
                           .addInteger( "hp", pCursor->_hp )
                           .addInteger( "maxHp", pCursor->_pDef->_hp )
                           .addInteger( "en", pCursor->_en )
                           .addInteger( "morale", pCursor->_morale )
                           .addInteger( "tier", field.getSettings().countMoraleTier( pCursor->_morale ) )
                           .str();
        }
        (void)SW_SET_VIEW_MODEL_FIELD( _unit, string_view{ unitLine } );

        // 계통도: 고른 유닛, 없으면 커서 밑 유닛, 그도 없으면 첫 유닛(아군이 먼저 선다)의 기체와 개발 분기다.
        const SRPGUnit* pShown = field.findUnit( director.getSelectedUnit() );
        if ( pShown == nullptr )
            pShown = pCursor != nullptr ? pCursor : field.findUnit( 0 );
        const SRPGCatalog* const pCatalog    = director.findCatalog();
        int32                    branchCount = 0;
        string                   arrLine[kMaxDevelopBranch + 1];
        if ( pShown != nullptr && pCatalog != nullptr )
        {
            const int32 unitLevel = pShown->_unitLevel.getLevel();
            arrLine[0]            = SW_LOCALIZED_MESSAGE( "SRPG", "DevelopUnit" ).addKey( "name", pShown->_pDef->_name ).addInteger( "level", unitLevel ).str();
            for ( const SRPGUpgradePath& path : pShown->_pDef->_listDevelop )
            {
                const SRPGUnitDef* const pTarget = pCatalog->findUnit( path._unitID );
                if ( pTarget == nullptr || branchCount >= kMaxDevelopBranch )
                    continue;
                ++branchCount;
                LocalizedMessage branch = unitLevel >= path._requiredLevel ? SW_LOCALIZED_MESSAGE( "SRPG", "DevelopReady" ) : SW_LOCALIZED_MESSAGE( "SRPG", "DevelopLocked" );
                arrLine[branchCount]    = branch.addKey( "name", pTarget->_name ).addInteger( "level", path._requiredLevel ).str();
            }
        }
        (void)SW_SET_VIEW_MODEL_FIELD( _developTree1, string_view{ arrLine[0] } );
        (void)SW_SET_VIEW_MODEL_FIELD( _developTree2, string_view{ arrLine[1] } );
        (void)SW_SET_VIEW_MODEL_FIELD( _developTree3, string_view{ arrLine[2] } );

        const string draw = SW_LOCALIZED_MESSAGE( "SRPG", "Draw" )
                                .addInteger( "cost", field.getSettings()._drawCost )
                                .addInteger( "funds", campaign.getFunds() )
                                .addInteger( "roster", static_cast<int64>( campaign.getRoster().size() ) )
                                .addInteger( "draws", campaign.getDrawCount() )
                                .str();
        (void)SW_SET_VIEW_MODEL_FIELD( _drawText, string_view{ draw } );

        (void)SW_SET_VIEW_MODEL_SHOWN( _autoVisibility, director.isAutoBattleOn() );
        (void)SW_SET_VIEW_MODEL_SHOWN( _developTreeVisibility, screen == SRPGBattleHUDScreen::DevelopTree );
        (void)SW_SET_VIEW_MODEL_SHOWN( _drawVisibility, screen == SRPGBattleHUDScreen::Draw );
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, director.getMatchResult() == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, director.getMatchResult() == MatchResult::Lose );
        return branchCount;
    }
} // namespace sw
