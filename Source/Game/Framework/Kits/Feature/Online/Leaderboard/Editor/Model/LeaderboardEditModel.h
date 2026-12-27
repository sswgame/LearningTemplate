/**
 * @file LeaderboardEditModel.h
 * @brief 순위표 카탈로그(`*.leaderboards.xml`)의 편집 모델 — 보드 · 시즌 · 보상 구간 · 업적을 더하고 빼고 칸을 고칩니다. ImGui 를 모릅니다.
 * @details 값은 런타임 카탈로그(`LeaderboardCatalog`)가 읽은 것을 그대로 보이고, 이 모델은 그 값마다 문서의 원소 번호만 짝지어 든다. 규칙(id 형식 · 겹침 · 시즌 기간 · 보상 자격)은
 *          서버 등록과 같은 `LeaderboardDef::describeRuleErrors` · `OnlineAchievementDef::describeRuleErrors` 이고, 기반(`CatalogDomainEditModel`)이 로더가 거절하는 편집을 넣지 않는다.
 *          PlayFab Game Manager 의 Leaderboards · Prize Table 화면, EOS 개발자 포털의 Leaderboard · Achievement 정의 화면 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardCatalog.h"

namespace sw
{
    struct CalendarDate;
} // namespace sw

namespace sw::editor
{
    /** @brief 시즌 하나의 문서 원소입니다. 보상 구간은 `LeaderboardSeason::_listRewardTier` 와 같은 차례다. */
    struct LeaderboardSeasonRow
    {
        vector<int32> _listRewardElement{}; ///< `<Reward>` 원소 번호
        int32         _element{ 0 };        ///< `<Season>` 원소 번호
    };

    /** @brief 보드 하나의 문서 원소입니다. 시즌은 `LeaderboardDef::_listSeason` 과 같은 차례다. */
    struct LeaderboardBoardRow
    {
        vector<LeaderboardSeasonRow> _listSeason{};
        int32                        _element{ 0 }; ///< `<Board>` 원소 번호
    };

    /**
     * @class LeaderboardEditModel
     * @brief 파일 머리말 참고. 보드 · 업적 번호는 `getCatalog()` 의 목록 번호이자 문서 순서다(새 항목은 끝에 붙는다).
     */
    class LeaderboardEditModel final : public CatalogDomainEditModel
    {
    public:
        /** @brief 첫 시즌의 길이입니다. 뒤 시즌은 앞 시즌의 길이를 잇는다. */
        static constexpr Duration kDefaultSeasonLength = Duration::fromDays( 30 );

        explicit LeaderboardEditModel( CommandStack& stack );

        /** @brief 런타임 로더가 읽은 카탈로그입니다. 읽지 못한 문서면 비어 있다. */
        const LeaderboardCatalog&          getCatalog() const { return _catalog; }
        const vector<LeaderboardBoardRow>& getBoardRows() const { return _listBoard; }
        const vector<int32>&               getAchievementElements() const { return _listAchievementElement; }

        /** @brief 겹치지 않는 id 의 보드를 끝에 더합니다. */
        [[nodiscard]] bool addBoard();
        [[nodiscard]] bool removeBoard( uint32 board );
        /**
         * @brief 보드에 시즌을 더합니다. 앞 시즌이 끝나는 시각에 이어 시작하고 길이도 앞 시즌과 같다. 첫 시즌이면 @p now 부터 `kDefaultSeasonLength` 다.
         * @details 초기화가 Season 이 아닌 보드는 로더가 거절한다.
         */
        [[nodiscard]] bool addSeason( uint32 board, UnixMilliseconds now );
        [[nodiscard]] bool removeSeason( uint32 board, uint32 season );
        /** @brief 시즌에 보상 구간을 더합니다. 앞 구간 바로 다음 순위 하나이고 자산 · 수량 · 우편 제목은 앞 구간의 것이다. 클라이언트가 점수를 내는 보드는 로더가 거절한다. */
        [[nodiscard]] bool addReward( uint32 board, uint32 season );
        [[nodiscard]] bool removeReward( uint32 board, uint32 season, uint32 tier );
        /** @brief 겹치지 않는 id 의 업적을 끝에 더합니다. 통계는 마지막 업적의 것이고 보상은 없다. */
        [[nodiscard]] bool addAchievement();
        [[nodiscard]] bool removeAchievement( uint32 achievement );

        /** @brief 유닉스 시각의 UTC 날짜입니다(시즌 기간은 밀리초로 적혀 읽을 수 없다). */
        [[nodiscard]] static CalendarDate toDate( UnixMilliseconds time );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;
        /** @brief 보드의 초기화를 Season 이 아닌 값으로 바꾸면 시즌 목록도 함께 뺀다(남으면 로더가 거절한다). */
        bool setField( int32 element, string_view name, string_view text ) override;
        /** @brief 시즌 행입니다. 그런 보드 · 시즌이 없으면 nullptr 입니다. */
        const LeaderboardSeasonRow* findSeason( uint32 board, uint32 season ) const;

    private:
        LeaderboardCatalog          _catalog;                ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<LeaderboardBoardRow> _listBoard;              ///< 보드(문서 순서)
        vector<int32>               _listAchievementElement; ///< `<Achievement>` 원소 번호(문서 순서)
    };
} // namespace sw::editor
