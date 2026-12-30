/**
 * @file LeaderboardPanel.cpp
 * @brief 순위표 편집 창입니다. 순위표 카탈로그(`*.leaderboards.xml`)의 보드 · 시즌 · 보상 구간 · 업적을 목록에서 골라 고칩니다.
 * @details PlayFab Game Manager 의 Leaderboards · Prize Table 화면, EOS 개발자 포털의 Leaderboard · Achievement 화면 자리다.
 *          문서 · 되돌리기 · 저장 · 검증과 칸 그리기는 틀(`CatalogDomainPanel`)이, 원소 짝짓기와 편집 명령은 `LeaderboardEditModel`(Model/, ImGui 없음)이 든다.
 *          서버가 거절할 값(겹친 id · 거꾸로 된 시즌 · 클라이언트 제출 보드의 보상)은 문서에 들어가지 않고 까닭이 상태 줄에 뜬다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/CalendarDate.h"
#include "Core/Time/WallClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Editor/Model/LeaderboardEditModel.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <imgui.h>

namespace sw
{
    // Leaderboard 키트의 에디터 확장 글(에디터 현지화 폴더의 `plugins/leaderboard/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다.
    SW_STATIC_REGISTRATION( LocalizationModuleProject, LeaderboardKitEditor, "editor/localization/plugins/leaderboard/leaderboard.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    /**
     * @class LeaderboardPanel
     * @brief 파일 머리말 참고.
     */
    class LeaderboardPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 130.0f, 42.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns = 32.0f;                                     ///< 보드 · 업적 목록의 처음 폭(글자 칸 수)

        /** @brief 목록에서 고른 항목의 갈래입니다. */
        ENUM()
        enum class ItemType : uint8
        {
            Board,
            Achievement,
        };

        /** @brief 편집 화면에서 누른 단추입니다. 다 그린 뒤 한 번 넘긴다 — 명령이 런타임 사본을 다시 지어 그리던 값의 주소가 낡는다. */
        ENUM()
        enum class DetailCommand : uint8
        {
            None,
            RemoveItem,
            AddSeason,
            RemoveSeason,
            AddReward,
            RemoveReward,
        };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "leaderboard_editor";

        LeaderboardPanel();

        const utf8* getPanelTitle() const override { return "Leaderboard Editor"; }

        /** @brief 연 카탈로그의 보드 수입니다(감시 값 `Editor.LeaderboardBoardCount`). */
        uint32 getBoardCount() const { return static_cast<uint32>( _model.getBoardRows().size() ); }
        /** @brief 연 카탈로그의 업적 수입니다(감시 값 `Editor.LeaderboardAchievementCount`). */
        uint32 getAchievementCount() const { return static_cast<uint32>( _model.getAchievementElements().size() ); }
        /** @brief 고른 보드의 시즌 수입니다(감시 값 `Editor.LeaderboardSeasonCount`). 보드를 고르지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetSeasonCount( float32& outValue ) const;
        /** @brief 고른 보드의 모든 시즌의 보상 구간 수입니다(감시 값 `Editor.LeaderboardRewardCount`). 보드를 고르지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetRewardCount( float32& outValue ) const;
        /** @brief 고른 보드의 첫 시즌 첫 보상의 수량입니다(감시 값 `Editor.LeaderboardFirstRewardAmount`). 그런 보상이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetFirstRewardAmount( float32& outValue ) const;
        /** @brief 상태 줄에 까닭이 떠 있으면 1 입니다(감시 값 `Editor.LeaderboardRefused` — 서버 규칙이 편집을 거절했다). */
        uint32 getRefusedCount() const { return getCatalogStatus().empty() ? 0 : 1; }

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override { select( ItemType::Board, 0 ); }
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdLeaderboard", "NoFileHint" ); }

    private:
        /** @brief 고른 보드의 문서 원소입니다. 보드를 고르지 않았거나 사라졌으면 nullptr 입니다. */
        const LeaderboardEditModel::BoardRow* findSelectedBoard() const;
        void                                  select( ItemType type, uint32 item );
        /** @brief 갈래 하나의 목록입니다. 누른 항목을 고른다. */
        void drawItems( ItemType type );
        void drawBoard( const LeaderboardEditModel::BoardRow& row );
        void drawSeason( const LeaderboardEditModel::BoardRow& row, uint32 season );
        void drawAchievement();
        /** @brief 단추를 그리고, 눌렸으면 이번 프레임에 넘길 명령으로 적습니다. */
        void drawCommandButton( DetailCommand command, const utf8* pLabel, uint32 season = 0, uint32 tier = 0 );
        /** @brief 이번 프레임에 누른 명령을 모델에 넘깁니다. */
        void applyCommand();

    private:
        LeaderboardEditModel _model;
        uint32               _selectedItem;  ///< 고른 보드 · 업적의 번호
        uint32               _commandSeason; ///< 누른 단추의 시즌
        uint32               _commandTier;   ///< 누른 단추의 보상 구간
        ItemType             _selectedType;
        DetailCommand        _command; ///< 이번 프레임에 누른 단추
    };

    SW_EDITOR_PANEL( LeaderboardPanel, LeaderboardPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLeaderboardBoardCount, "Editor.LeaderboardBoardCount", "Boards of the catalog open in the Leaderboard Editor window", LeaderboardPanel,
                                   &LeaderboardPanel::getBoardCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLeaderboardAchievementCount, "Editor.LeaderboardAchievementCount", "Achievements of the catalog open in the Leaderboard Editor window",
                                   LeaderboardPanel, &LeaderboardPanel::getAchievementCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLeaderboardSeasonCount, "Editor.LeaderboardSeasonCount", "Seasons of the board selected in the Leaderboard Editor window", LeaderboardPanel,
                                   &LeaderboardPanel::tryGetSeasonCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLeaderboardRewardCount, "Editor.LeaderboardRewardCount", "Reward tiers over all seasons of the board selected in the Leaderboard Editor window",
                                   LeaderboardPanel, &LeaderboardPanel::tryGetRewardCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLeaderboardFirstRewardAmount, "Editor.LeaderboardFirstRewardAmount", "Amount of the first reward tier of the board selected in the Leaderboard Editor window",
                                   LeaderboardPanel, &LeaderboardPanel::tryGetFirstRewardAmount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLeaderboardRefused, "Editor.LeaderboardRefused", "1 while the Leaderboard Editor window shows why the server rules refused the last edit",
                                   LeaderboardPanel, &LeaderboardPanel::getRefusedCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLeaderboardValidation, "Editor.LeaderboardValidation", "CatalogValidationState name of the last game-loader check of the Leaderboard Editor window",
                                   LeaderboardPanel, &LeaderboardPanel::getValidationState, Simulation );

    LeaderboardPanel::LeaderboardPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "leaderboard", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _selectedItem{ 0 }
        , _commandSeason{ 0 }
        , _commandTier{ 0 }
        , _selectedType{ ItemType::Board }
        , _command{ DetailCommand::None }
    {
    }

    const LeaderboardEditModel::BoardRow* LeaderboardPanel::findSelectedBoard() const
    {
        const bool bFound = _selectedType == ItemType::Board && _selectedItem < getBoardCount();
        return bFound ? &_model.getBoardRows()[_selectedItem] : nullptr;
    }

    bool LeaderboardPanel::tryGetSeasonCount( float32& outValue ) const
    {
        const LeaderboardEditModel::BoardRow* pBoard = findSelectedBoard();
        if ( pBoard == nullptr )
            return false;
        outValue = static_cast<float32>( pBoard->_listSeason.size() );
        return true;
    }

    bool LeaderboardPanel::tryGetRewardCount( float32& outValue ) const
    {
        const LeaderboardEditModel::BoardRow* pBoard = findSelectedBoard();
        if ( pBoard == nullptr )
            return false;
        size_t count = 0;
        for ( const LeaderboardSeasonRow& season : pBoard->_listSeason )
        {
            count += season._listRewardElement.size();
        }
        outValue = static_cast<float32>( count );
        return true;
    }

    bool LeaderboardPanel::tryGetFirstRewardAmount( float32& outValue ) const
    {
        const LeaderboardEditModel::BoardRow* pBoard  = findSelectedBoard();
        const bool                            bSeason = pBoard != nullptr && pBoard->_listSeason.empty() == false;
        if ( bSeason == false || pBoard->_listSeason.front()._listRewardElement.empty() )
            return false;
        outValue = static_cast<float32>( _model.getCatalog().getBoards()[_selectedItem]._listSeason.front()._listRewardTier.front()._amount );
        return true;
    }

    void LeaderboardPanel::select( ItemType type, uint32 item )
    {
        _selectedType = type;
        _selectedItem = item;
    }

    void LeaderboardPanel::drawItems( ItemType type )
    {
        const bool           bBoard = type == ItemType::Board;
        const ScopedEditorID typeID( static_cast<int32>( type ) );
        const uint32         count = bBoard ? getBoardCount() : getAchievementCount();
        for ( uint32 item = 0; item < count; ++item )
        {
            const ScopedEditorID itemID( static_cast<int32>( item ) );
            const string&        id = bBoard ? _model.getCatalog().getBoards()[item]._boardID : _model.getCatalog().getAchievements()[item]._achievementID;
            if ( EditorWidgets::drawSelectable( { id.c_str(), _selectedType == type && _selectedItem == item } ) )
                select( type, item );
            EditorAutomationTags::recordFormat( "leaderboard.item.%#", id ); // 시나리오가 항목을 고른다(editor/leaderboard_edit)
        }
    }

    void LeaderboardPanel::drawCatalogList()
    {
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##leaderboardList", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            ImGui::SeparatorText( SW_LOCKEY( "EdLeaderboard", "Boards" ) );
            drawItems( ItemType::Board );
            ImGui::SeparatorText( SW_LOCKEY( "EdLeaderboard", "Achievements" ) );
            drawItems( ItemType::Achievement );
        }
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( hasFile() == false || _model.isRuntimeLoaded() == false );
        const bool               bAddBoard     = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdLeaderboard", "AddBoard" ) } );
        EditorAutomationTags::record( "leaderboard.addBoard" );
        const bool bAddAchievement = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdLeaderboard", "AddAchievement" ) } );
        EditorAutomationTags::record( "leaderboard.addAchievement" );
        if ( bAddBoard )
        {
            const bool bAdded = _model.addBoard();
            reportEdit( bAdded );
            if ( bAdded )
                select( ItemType::Board, getBoardCount() - 1 );
        }
        else if ( bAddAchievement )
        {
            const bool bAdded = _model.addAchievement();
            reportEdit( bAdded );
            if ( bAdded )
                select( ItemType::Achievement, getAchievementCount() - 1 );
        }
    }

    void LeaderboardPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        const LeaderboardEditModel::BoardRow* pBoard       = findSelectedBoard();
        const bool                            bAchievement = _selectedType == ItemType::Achievement && _selectedItem < getAchievementCount();
        if ( pBoard != nullptr )
            drawBoard( *pBoard );
        else if ( bAchievement )
            drawAchievement();
        else
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLeaderboard", "PickItemHint" ) );
        applyCommand();
    }

    void LeaderboardPanel::drawCommandButton( DetailCommand command, const utf8* pLabel, uint32 season, uint32 tier )
    {
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, pLabel } ) == false )
            return;
        _command       = command;
        _commandSeason = season;
        _commandTier   = tier;
    }

    void LeaderboardPanel::drawBoard( const LeaderboardEditModel::BoardRow& row )
    {
        const LeaderboardDef& board = _model.getCatalog().getBoards()[_selectedItem];
        ImGui::TextUnformatted( board._boardID.c_str() );
        drawCommandButton( DetailCommand::RemoveItem, SW_LOCKEY( "EdPlugin", "Remove" ) );
        EditorAutomationTags::record( "leaderboard.removeItem" );
        drawFieldRows( "board", row._element, *LeaderboardDef::StaticType(), &board );

        ImGui::SeparatorText( SW_LOCKEY( "EdLeaderboard", "Seasons" ) );
        if ( board._reset != LeaderboardResetPeriod::Season )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLeaderboard", "NoSeasonHint" ) );
            return;
        }
        for ( uint32 season = 0; season < static_cast<uint32>( row._listSeason.size() ); ++season )
        {
            const ScopedEditorID seasonID( static_cast<int32>( season ) );
            drawSeason( row, season );
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdLeaderboard", "AddSeason" ) } ) )
            _command = DetailCommand::AddSeason;
        EditorAutomationTags::record( "leaderboard.addSeason" );
    }

    void LeaderboardPanel::drawSeason( const LeaderboardEditModel::BoardRow& row, uint32 season )
    {
        const LeaderboardSeasonRow& seasonRow = row._listSeason[season];
        const LeaderboardSeason&    def       = _model.getCatalog().getBoards()[_selectedItem]._listSeason[season];
        const CalendarDate          start     = LeaderboardEditModel::toDate( def._start );
        const CalendarDate          end       = LeaderboardEditModel::toDate( def._end );
        ImGui::Text( "%s %u   %04d-%02d-%02d ~ %04d-%02d-%02d UTC", SW_LOCKEY( "EdLeaderboard", "Season" ), def._seasonID, static_cast<int32>( start._year ), start._month, start._day,
                     static_cast<int32>( end._year ), end._month, end._day );
        drawCommandButton( DetailCommand::RemoveSeason, SW_LOCKEY( "EdPlugin", "Remove" ), season );
        EditorAutomationTags::recordFormat( "leaderboard.removeSeason.%#", season );
        StringBuilder<constant::buffer::kMax64> group; // 표식의 시즌 · 구간 번호 — 시나리오가 구간마다 다른 칸을 누른다
        group.appendFormat( "season.%#", season );
        drawFieldRows( group.c_str(), seasonRow._element, *LeaderboardSeason::StaticType(), &def );
        for ( uint32 tier = 0; tier < static_cast<uint32>( seasonRow._listRewardElement.size() ); ++tier )
        {
            const ScopedEditorID         tierID( static_cast<int32>( tier ) );
            const LeaderboardRewardTier& reward = def._listRewardTier[tier];
            ImGui::Text( "%s %d - %d", SW_LOCKEY( "EdLeaderboard", "RewardRank" ), reward._rankFrom, reward._rankTo );
            drawCommandButton( DetailCommand::RemoveReward, SW_LOCKEY( "EdPlugin", "Remove" ), season, tier );
            EditorAutomationTags::recordFormat( "leaderboard.removeReward.%#.%#", season, tier );
            group.clear();
            group.appendFormat( "reward.%#.%#", season, tier );
            drawFieldRows( group.c_str(), seasonRow._listRewardElement[tier], *LeaderboardRewardTier::StaticType(), &reward );
        }
        const bool bAddReward = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdLeaderboard", "AddReward" ) } );
        EditorAutomationTags::recordFormat( "leaderboard.addReward.%#", season );
        if ( bAddReward )
        {
            _command       = DetailCommand::AddReward;
            _commandSeason = season;
        }
    }

    void LeaderboardPanel::drawAchievement()
    {
        const OnlineAchievementDef& achievement = _model.getCatalog().getAchievements()[_selectedItem];
        ImGui::TextUnformatted( achievement._achievementID.c_str() );
        drawCommandButton( DetailCommand::RemoveItem, SW_LOCKEY( "EdPlugin", "Remove" ) );
        EditorAutomationTags::record( "leaderboard.removeItem" );
        drawFieldRows( "achievement", _model.getAchievementElements()[_selectedItem], *OnlineAchievementDef::StaticType(), &achievement );
    }

    void LeaderboardPanel::applyCommand()
    {
        const DetailCommand command = _command;
        _command                    = DetailCommand::None;
        switch ( command )
        {
            case DetailCommand::None:
            {
                return;
            }
            case DetailCommand::RemoveItem:
            {
                const bool bRemoved = _selectedType == ItemType::Board ? _model.removeBoard( _selectedItem ) : _model.removeAchievement( _selectedItem );
                reportEdit( bRemoved );
                if ( bRemoved )
                    select( _selectedType, 0 ); // 번호가 밀렸다 — 첫 항목을 고른다
                return;
            }
            case DetailCommand::AddSeason:
            {
                reportEdit( _model.addSeason( _selectedItem, WallClock::nowUnixMilliseconds() ) );
                return;
            }
            case DetailCommand::RemoveSeason:
            {
                reportEdit( _model.removeSeason( _selectedItem, _commandSeason ) );
                return;
            }
            case DetailCommand::AddReward:
            {
                reportEdit( _model.addReward( _selectedItem, _commandSeason ) );
                return;
            }
            case DetailCommand::RemoveReward:
            {
                reportEdit( _model.removeReward( _selectedItem, _commandSeason, _commandTier ) );
                return;
            }
        }
    }
} // namespace sw::editor

#include "LeaderboardPanel.cpp.gen.inl"
