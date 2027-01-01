/**
 * @file LeaderboardTypes.h
 * @brief 순위표 키트의 타입입니다. 결과, 정렬, 갱신 방식, 초기화 주기, 시즌(보상 구간), 보드 정의, 항목, 통계, 업적, 상한, id 규칙을 정의합니다.
 * @details 통계(계정마다 이름에서 int64 로 가는 값)가 바뀌면 그 통계에 연결된 보드(`_sourceStat`)에 같은 값을 낸다. EOS Stats 와 Leaderboards, PlayFab Statistics 처럼 "통계에서 순위로" 이어지는 구조이다.
 *          점수는 서버 게임 로직이 낸다. 클라이언트 제출은 보드마다 `_bClientSubmit` 을 켠 보드만 받으며, 위조를 감수하는 캐주얼과 싱글 기록용이라는 것이 사용자가 정한 방침이다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 순위표 업무 결과입니다. 와이어 값이므로 새 값은 끝에만 추가합니다.
     * @details 공통 범주(로그인 없음 · 범위 밖 요청 · 일시 장애 · 경합 · 버전)는 여기 두지 않고 `OnlineError` 로 온다(`OnlineResult::_errorCode`).
     */
    ENUM()
    enum class LeaderboardResult : uint8
    {
        Ok = 0,
        UnknownBoard, ///< 등록하지 않은 보드이다
        NotAllowed,   ///< 클라이언트가 낼 수 없는 보드이다
        NotRanked,    ///< 이 기간에 점수가 없거나 시즌 밖이다
        Count,
    };

    /** @brief 정렬 방향입니다. 와이어 값입니다. 데이터에는 열거자 이름을 적습니다(대소문자 무시). */
    ENUM()
    enum class LeaderboardSortOrder : uint8
    {
        Descending = 0, ///< 큰 값이 1등이다
        Ascending,      ///< 작은 값이 1등이다. 달리기 시간이 예이다
        Count,
    };

    /** @brief 같은 보드에 다시 낼 때의 갱신 방식입니다. */
    ENUM()
    enum class LeaderboardScoreUpdateMode : uint8
    {
        Best = 0, ///< 더 좋을 때만 갱신한다. 정렬 방향을 기준으로 한다
        Latest,   ///< 항상 덮어쓴다
        Sum,      ///< 값을 더한다
        Count,
    };

    /** @brief 초기화 주기입니다. 기간 id 가 바뀌면 빈 보드로 시작하며 지난 기간의 점수는 그대로 남습니다. */
    ENUM()
    enum class LeaderboardResetPeriod : uint8
    {
        None = 0,
        Daily,
        Weekly,
        Season, ///< 보드의 시즌 목록을 쓴다. 기간 id 는 지금을 품은 시즌 id 이며 시즌 밖이면 0이고 제출은 NotRanked 이다
        Count,
    };

    /** @brief 시즌 보상 구간 하나입니다. 순위 from 부터 to 까지에게 자산과 수량을 우편으로 줍니다. `<Reward>` 의 스키마이기도 합니다. */
    REFLECT()
    struct SW_KIT_API LeaderboardRewardTier
    {
        REFLECT_BODY();

        PROPERTY( Name = "asset", Required )
        LedgerAssetID _assetID{}; ///< 원장 자산 id 이다(예: "cur.gem", "item.badge_gold"). 규칙 밖 글은 읽기 검사(`LedgerAssetID::validateRead`)가 거절한다
        PROPERTY( Name = "mailTitle", Required )
        string _mailTitleKey{}; ///< 우편 제목의 로컬라이제이션 키이다
        PROPERTY( Required, Min = 1 )
        int64 _amount{ 0 };
        PROPERTY( Name = "from", Required, Min = 1 )
        int32 _rankFrom{ 1 };
        PROPERTY( Name = "to", Required, Min = "_rankFrom" )
        int32 _rankTo{ 1 }; ///< 이 순위를 포함한다
    };

    /** @brief 시즌 하나입니다. 끝나면 정산 작업(`lb.settle.<보드>.<시즌>`, 창 [끝, 끝 + 7일))이 순위대로 결과와 보상 우편을 남깁니다. */
    REFLECT()
    struct SW_KIT_API LeaderboardSeason
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Reward" )
        vector<LeaderboardRewardTier> _listRewardTier{}; ///< `<Reward>` 자식에서 읽는다
        PROPERTY( Name = "startMs" )
        UnixMilliseconds _start{}; ///< 0 이상이고 끝보다 앞서야 하며 `LeaderboardDef::describeRuleErrors` 가 본다
        PROPERTY( Name = "endMs" )
        UnixMilliseconds _end{};
        PROPERTY( Name = "id", Required, InheritKey, Min = 1 )
        uint32 _seasonID{ 0 }; ///< 1부터 시작하며 보드 안에서 유일하다
    };

    /** @brief 보드 하나의 정의입니다. 게임 데이터이며 서버가 기동할 때 등록합니다. `<Board>` 의 스키마이기도 합니다. */
    REFLECT()
    struct SW_KIT_API LeaderboardDef
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Season" )
        vector<LeaderboardSeason> _listSeason{}; ///< Season 보드에서만 쓴다(`<Season>` 자식에서 읽는다)
        PROPERTY( Name = "id", Required )
        string _boardID{}; ///< `[0-9a-z_]` 형식이며 1~32자이다
        PROPERTY()
        string _sourceStat{}; ///< 비어 있지 않으면 이 통계가 바뀔 때 같은 값을 낸다
        PROPERTY( Name = "resetMinute", Min = 0, Max = 1439 )
        int32 _resetMinuteOfDay{ 0 }; ///< UTC 기준 0~1439분이다
        PROPERTY( Name = "resetDay", Min = 0, Max = 6 )
        int32 _resetDayOfWeek{ 0 }; ///< 0이 월요일이다
        PROPERTY()
        LeaderboardSortOrder _order{ LeaderboardSortOrder::Descending };
        PROPERTY()
        LeaderboardScoreUpdateMode _update{ LeaderboardScoreUpdateMode::Best };
        PROPERTY()
        LeaderboardResetPeriod _reset{ LeaderboardResetPeriod::None };
        PROPERTY()
        bool _bClientSubmit{ false }; ///< true 이면 클라이언트의 점수 제출을 받는다

        /** @brief 시즌 id @p seasonID 의 시즌입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const LeaderboardSeason* findSeason( uint64 seasonID ) const { return VectorUtil::findBy<&LeaderboardSeason::_seasonID>( _listSeason, seasonID ); }
        /**
         * @brief 보드 규칙(칸의 범위, id 형식, 통계 연결, 시즌 목록, 보상 자격)을 어긴 까닭을 "; " 로 이어 반환합니다. 모두 지키면 빈 문자열입니다.
         * @details 데이터 읽기(`LeaderboardCatalog`)와 서버 등록(`LeaderboardLogic::registerBoard`)이 함께 부른다. 에디터 창은 데이터 읽기를 거쳐 같은 까닭을 보인다.
         */
        [[nodiscard]] string describeRuleErrors() const;
    };

    /** @brief 순위 한 줄입니다. 응답(`LeaderboardEntriesReply` · `LeaderboardSeasonReply`)에 스키마 결합형으로 실립니다. 이름 상한은 `OnlineLimit::kMaxDisplayNameSize` 와 같은 값입니다. */
    REFLECT()
    struct LeaderboardEntry
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxDisplayNameSize )
        string _displayName{};
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY()
        int64 _score{ 0 };
        PROPERTY()
        int32 _rank{ 0 }; ///< 1부터 시작한다. 같은 점수도 다른 순위를 받으며 정렬 순서를 따른다
    };

    /** @brief 통계 하나입니다. 이름 상한은 `LeaderboardLimit::kMaxIDSize` 와 같은 값입니다. */
    REFLECT()
    struct LeaderboardStat
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LeaderboardLimit::kMaxIDSize )
        string _name{};
        PROPERTY()
        int64 _value{ 0 };
    };

    /** @brief 상한 값들입니다. */
    struct LeaderboardLimit
    {
        static constexpr int32 kMaxIDSize           = 32;
        static constexpr int32 kMaxPage             = 100;
        static constexpr int64 kMaxAbsScore         = 1ll << 53; ///< 캐시 점수(배정밀도)가 정확하게 표현되는 범위이다
        static constexpr int32 kMaxStatCount        = 256;       ///< 통계 조회 한 쪽의 수이다. 나머지는 커서로 잇는다
        static constexpr int32 kMaxAchievementCount = 1024;      ///< 달성한 업적 조회 한 쪽의 수이다. 나머지는 커서로 잇는다
        static constexpr int32 kMaxScoresOfCount    = 201;       ///< 계정 목록 조회의 상한이다. 친구 200 명과 나이다(`SocialLimit::kMaxFriend` + 1)
    };

    /** @brief 보드, 통계, 업적 id 규칙입니다. */
    struct SW_KIT_API LeaderboardNameRule
    {
        /** @brief `[0-9a-z_]` 형식이고 1~32바이트이면 true 입니다. 저장소 키, 캐시 키, 예약 작업 id 에 그대로 들어갑니다. */
        static bool isValidID( string_view id );
    };

    /** @brief 업적 하나의 정의입니다. 서버가 기동할 때 등록하며, 통계가 임계값을 넘으면 한 번 달성하고 보상은 우편으로 줍니다. `<Achievement>` 의 스키마이기도 합니다. */
    REFLECT()
    struct SW_KIT_API OnlineAchievementDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "id", Required )
        string _achievementID{}; ///< `[0-9a-z_]` 형식이다
        PROPERTY( Name = "stat", Required )
        string _statName{};
        PROPERTY( Name = "rewardAsset" )
        LedgerAssetID _rewardAssetID{}; ///< 비어 있으면 보상이 없다. 규칙 밖 글은 읽기 검사(`LedgerAssetID::validateRead`)가 거절한다
        PROPERTY( Name = "mailTitle" )
        string _mailTitleKey{};
        PROPERTY( Min = 1 )
        int64 _threshold{ 1 };
        PROPERTY( Min = 0 )
        int64 _rewardAmount{ 0 };
        PROPERTY( Name = "hidden" )
        bool _bHidden{ false }; ///< 달성하기 전에는 진행률 목록에 id 와 진행을 보이지 않는다

        /** @brief 업적 규칙(칸의 범위, id 와 통계 이름의 형식, 보상이 있으면 수량과 우편 제목)을 어긴 까닭을 "; " 로 이어 반환합니다. 모두 지키면 빈 문자열입니다. */
        [[nodiscard]] string describeRuleErrors() const;
    };

    /**
     * @brief 업적 하나의 진행률입니다. 진행률 응답 목록의 원소이며 등록한 업적마다 하나입니다.
     * @details 숨긴 업적(`OnlineAchievementDef::_bHidden`)은 달성하기 전에는 `_bHidden` 만 켜고 id, 진행, 임계값을 비워 보냅니다. UI 는 "숨겨진 업적" 칸으로 그립니다.
     */
    REFLECT()
    struct AchievementProgress
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LeaderboardLimit::kMaxIDSize )
        string _achievementID{};
        PROPERTY()
        int64 _progress{ 0 }; ///< 연결된 통계의 지금 값이다. 임계값을 넘을 수 있다
        PROPERTY()
        int64 _threshold{ 0 };
        PROPERTY()
        UnixMilliseconds _unlockedMs{}; ///< 기준점(틱 0)이면 아직 달성하지 않았다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bHidden{ SW_FALSE };
    };

    /** @brief 달성한 업적 하나입니다. 업적 알림(`LeaderboardAchievementPush`)의 본문이며 응답 목록의 원소입니다. id 상한은 `LeaderboardLimit::kMaxIDSize` 와 같은 값입니다. */
    REFLECT()
    struct SW_KIT_API UnlockedAchievement
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전
        PROPERTY( MaxCount = LeaderboardLimit::kMaxIDSize )
        string _achievementID{};
        PROPERTY()
        UnixMilliseconds _unlockedMs{};
    };
} // namespace sw
