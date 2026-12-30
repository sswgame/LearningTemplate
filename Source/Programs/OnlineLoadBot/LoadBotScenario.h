/**
 * @file LoadBotScenario.h
 * @brief 부하 테스트 시나리오 — JSON 에서 읽은 씨앗 · 지역 · 단계 나무(반복은 자식 단계)와 부하 값(`_load` 의 봇 수 · 늘리는 시간 · 길이)입니다. 보낼 시각표(`LoadBotSchedule` · `LoadBotArrivalSchedule`)도 여기 있습니다.
 * @details 키는 저장소의 다른 데이터처럼 `_<camelCase>` 꼴이고 대소문자를 가린다. 모르는 동작 · 모르는 칸은 읽기 오류다(조용히 넘기지 않는다).
 *          글 칸의 `{bot}` 은 봇 번호, `{seq}` 는 그 봇이 이 동작을 낸 순번(0 부터)으로 바뀐다 — 같은 글을 되풀이하면 도배 막이에 걸린다.
 *          - 행동 비율은 `pick` 단계의 자식마다 적은 `_weight`(필수, 1 이상)로 정한다 — 코드에 숨은 비율이 없다(k6 · Gatling 의 `randomSwitch` 와 같은 모양).
 *          - 실행기(`_executor`, 필수)는 봇마다 한 바퀴씩 고르게 띄우는 `per_vu_iterations`(닫힌 모델)와, 정해진 속도로 봇을 띄우는 `constant_arrival_rate`(열린 모델 —
 *            k6 의 같은 이름 실행기 · Gatling `constantUsersPerSec`)를 고른다. 도착률이면 `_arrivalRatePerSecond` · `_gracefulStop` 가 필수다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <variant>

namespace sw
{
    /** @brief 시나리오의 보내기 방식입니다. 시나리오 `_pacing` 칸(필수)이고, 열거자 옆 글(`Text`)이 그 칸과 보고서의 철자입니다. */
    ENUM()
    enum class LoadBotPacing : uint8
    {
        Closed ENUMERATOR( Text = "closed" ) = 0, ///< 응답을 받은 뒤부터 기다림을 센다
        Open   ENUMERATOR( Text = "open" ),       ///< 보내려던 시각부터 기다림을 센다 — 지연은 보내려던 시각 기준
        Count,
    };

    /**
     * @class LoadBotSchedule
     * @brief 봇 하나의 보낼 시각표입니다. 단계의 지연을 어느 시각부터 잴지와, 기다림(`wait`)이 끝나는 시각을 정합니다(감사 O-12). 시각은 실행기 시계(`LoadBotRunner::getNow`)입니다.
     * @details - 닫힌 루프(`closed`): 기다림은 앞 응답을 받은 뒤부터 센다. 지연은 실제로 보낸 시각부터 잰다. 서버가 느려지면 봇도 덜 보내 지연이 숨는다(coordinated omission).
     *          - 열린 루프(`open`): 기다림은 앞 단계를 보내려던 시각부터 센다 — 보내는 간격이 서버 속도와 무관하다. 늦게 보낸 단계의 지연은 보내려던 시각부터 잰다.
     *            기다림 없이 이어지는 단계(로그인 뒤 채널 들기)는 앞 단계의 응답이 있어야 보낼 수 있으므로 실제로 보낸 시각부터 잰다.
     *          k6 의 `constant-arrival-rate` 실행기 · Gatling 의 열린 모델 · wrk2 의 보내려던 시각 기준 지연과 같다.
     *          - 봇 하나 안의 보내기 방식과 따로, 봇을 띄우는 시각표(도착률 실행기)는 `LoadBotArrivalSchedule` 이다.
     */
    class LoadBotSchedule
    {
    public:
        explicit LoadBotSchedule( LoadBotPacing pacing );

        /** @brief 봇이 시작하는 시각입니다. */
        void start( MonotonicNanoseconds now );

        /** @brief 기다림 @p wait 를 넣고 깨어날 시각을 돌려줍니다. 열린 루프는 보내려던 시각부터 세므로 이미 지난 시각일 수 있다(바로 보낸다). */
        MonotonicNanoseconds addWait( Duration wait, MonotonicNanoseconds now );

        /** @brief 요청 단계를 시작합니다. 지연을 잴 기준 시각을 돌려줍니다. */
        MonotonicNanoseconds beginStep( MonotonicNanoseconds now );

    private:
        MonotonicNanoseconds _target; ///< 마지막 단계를 보내려던 시각이다
        LoadBotPacing        _pacing;
        uint8                _bWaited; ///< 마지막 단계 뒤에 기다림이 있었다 — 다음 단계는 시각표의 시각에 보내려던 것이다
    };

    /**
     * @class LoadBotArrivalSchedule
     * @brief 도착률 실행기(`constant_arrival_rate`)의 도착 시각표입니다. 0 에 첫 도착, 그 뒤 `1 / 속도` 초마다 하나, 길이 안에서만 — 서버 속도와 무관하다(열린 모델).
     * @details k6 `constant-arrival-rate` 의 `rate` · `duration` 과 같다. 실행기가 틱마다 `computeDueCount` 만큼 봇을 띄우고, 풀(`_load._clients`)이 모자라면 그 도착을 버린 수로 센다.
     *          받는 값은 실행 시작부터 지난 길이다(가짜 시계 테스트가 같은 값을 준다).
     */
    class LoadBotArrivalSchedule
    {
    public:
        LoadBotArrivalSchedule( int32 ratePerSecond, Duration duration );

        /** @brief 길이 동안 도착할 수입니다. */
        int64 getTotalCount() const { return _totalCount; }

        /** @brief 시작부터 @p elapsed 까지 도착했어야 할 수입니다(길이 안의 수를 넘지 않는다). */
        int64 computeDueCount( Duration elapsed ) const;

    private:
        int32 _ratePerSecond;
        int64 _totalCount;
    };

    class JSONValue;

    /** @brief 단계 하나의 동작입니다. 열거자 옆 글(`Text`)이 시나리오 `_action` 칸 · 보고서의 이름이고, 칸 구조체는 `LoadBotActionOf`(`LoadBotScenario.cpp`)가 정한다. */
    ENUM()
    enum class LoadBotAction : uint8
    {
        Login              ENUMERATOR( Text = "login" ) = 0,
        Logout             ENUMERATOR( Text = "logout" ),
        Disconnect         ENUMERATOR( Text = "disconnect" ),
        Reconnect          ENUMERATOR( Text = "reconnect" ),
        Wait               ENUMERATOR( Text = "wait" ),
        Repeat             ENUMERATOR( Text = "repeat" ),
        DirectoryStatus    ENUMERATOR( Text = "directory_status" ),
        DirectoryAssign    ENUMERATOR( Text = "directory_assign" ),
        ChatJoin           ENUMERATOR( Text = "chat_join" ),
        ChatSend           ENUMERATOR( Text = "chat_send" ),
        ChatHistory        ENUMERATOR( Text = "chat_history" ),
        SocialPresence     ENUMERATOR( Text = "social_presence" ),
        SocialFriendRandom ENUMERATOR( Text = "social_friend_random" ),
        LeaderboardTop     ENUMERATOR( Text = "leaderboard_top" ),
        LeaderboardAround  ENUMERATOR( Text = "leaderboard_around" ),
        MatchmakingQueue   ENUMERATOR( Text = "matchmaking_queue" ),
        WaitMatch          ENUMERATOR( Text = "wait_match" ),
        PartyCreate        ENUMERATOR( Text = "party_create" ),
        LiveOpsState       ENUMERATOR( Text = "liveops_state" ),
        GameConnect        ENUMERATOR( Text = "game_connect" ),       ///< 게임 UDP 포트에 붙는다(전용 서버는 실행 인자 `--game` 과 접속 티켓, 로컬 서버는 평문) — Profiler 탭이 보는 `net.stats` 세션
        GameDisconnect     ENUMERATOR( Text = "game_disconnect" ),    ///< 게임 UDP 세션을 끊는다
        Pick               ENUMERATOR( Text = "pick" ),               ///< 자식 단계 하나를 `_weight` 비율로 골라 돈다(행동 비율)
        EconomyWallet      ENUMERATOR( Text = "economy_wallet" ),     ///< 지갑(원장 잔액) 읽기
        EconomyPurchase    ENUMERATOR( Text = "economy_purchase" ),   ///< 화폐로 상품 사기(`_offer`) — 원장 소각 · 발행
        EconomyRedeem      ENUMERATOR( Text = "economy_redeem" ),     ///< 가짜 스토어("fake") 영수증 지급(`_product`) — 개발 서버의 테스트 공급자만, 실제 상점을 부르지 않는다
        MailboxClaimAll    ENUMERATOR( Text = "mailbox_claim_all" ),  ///< 우편 모두 받기(전체 우편 첨부 — 원장 발행)
        Trade              ENUMERATOR( Text = "trade" ),              ///< 짝 봇(번호 ^ 1)과 거래 한 번 — 짝수 봇이 `_asset` `_amount` 를 내놓고 둘이 잠그고 확정한다(원장 이동)
        GuildCreate        ENUMERATOR( Text = "guild_create" ),       ///< 제 길드 만들기(이미 길드에 있으면 성공으로 본다 — 같은 씨앗으로 다시 돌린 계정)
        GuildDeposit       ENUMERATOR( Text = "guild_deposit" ),      ///< 길드 창고에 맡기기(`_asset` `_amount`)
        GuildWithdraw      ENUMERATOR( Text = "guild_withdraw" ),     ///< 길드 공용 창고에서 꺼내기(`_asset` `_amount`)
        LeaderboardSubmit  ENUMERATOR( Text = "leaderboard_submit" ), ///< 점수 제출(`_board` `_amount`) — 보드의 `clientSubmit` 이 켜져 있어야 한다
        Count,
    };

    // 단계의 칸은 동작 종류마다 리플렉션 구조체 하나이고, 단계는 그 구조체를 그대로 든다(`LoadBotStep::_params`).
    // 받는 키 · 필수 · 범위는 구조체의 `PROPERTY` 가 정본이고, 시나리오 키는 앞 밑줄을 그대로 쓴다(`Name`).
    // 횟수 · 양 · 시간은 시나리오가 정한다(읽는 코드에 숨은 기본값이 없다). 시간 칸의 단위는 `PROPERTY( Units = ms )` 가 정한다.
    /** @brief `login` · `matchmaking_queue` 의 칸입니다. 로그인 방식의 허용 값은 동작 표가 본다. */
    REFLECT()
    struct LoadBotModeParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_mode" )
        string _mode{};
    };

    /** @brief `wait` 의 칸입니다. `_maxWait` 가 없으면 `_minWait` 만큼 기다린다(고정 대기). */
    REFLECT()
    struct LoadBotWaitParams
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0, Name = "_minWait", Units = ms )
        Duration _minWait{};
        PROPERTY( Name = "_maxWait", Units = ms )
        optional<Duration> _maxWait{};

        /** @brief 기다릴 시간의 위입니다. `_maxWait` 가 없으면 `_minWait` 입니다. */
        Duration getEffectiveMaxWait() const { return _maxWait.value_or( _minWait ); }
    };

    /** @brief `repeat` 의 칸입니다(자식 `_listStep` 은 단계 읽기가 따로 읽는다). */
    REFLECT()
    struct LoadBotRepeatParams
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Name = "_count" )
        int32 _count{ 1 };
    };

    /** @brief `directory_assign` 의 칸입니다. */
    REFLECT()
    struct LoadBotTypeParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_type" )
        string _type{};
    };

    /** @brief `chat_join` 의 칸입니다. */
    REFLECT()
    struct LoadBotChannelParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_channel" )
        string _channel{};
    };

    /** @brief `chat_send` 의 칸입니다. */
    REFLECT()
    struct LoadBotChatSendParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_channel" )
        string _channel{};
        PROPERTY( Name = "_text" )
        string _text{};
    };

    /** @brief `chat_history` 의 칸입니다. */
    REFLECT()
    struct LoadBotChatHistoryParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_channel" )
        string _channel{};
        PROPERTY( Required, Min = 1, Name = "_count" )
        int32 _count{ 1 };
    };

    /** @brief `social_presence` 의 칸입니다. 상태의 허용 값은 동작 표가 본다. */
    REFLECT()
    struct LoadBotPresenceParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_status" )
        string _status{};
        PROPERTY( Name = "_activity" )
        string _activity{};
    };

    /** @brief `leaderboard_top` · `leaderboard_around` 의 칸입니다. */
    REFLECT()
    struct LoadBotBoardRangeParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_board" )
        string _board{};
        PROPERTY( Required, Min = 1, Name = "_count" )
        int32 _count{ 1 };
    };

    /** @brief `wait_match` 의 칸입니다. */
    REFLECT()
    struct LoadBotTimeoutParams
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0, Name = "_timeout", Units = ms )
        Duration _timeout{};
    };

    /** @brief `economy_purchase` 의 칸입니다. */
    REFLECT()
    struct LoadBotOfferParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_offer" )
        string _offer{};
    };

    /** @brief `economy_redeem` 의 칸입니다. */
    REFLECT()
    struct LoadBotProductParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_product" )
        string _product{};
    };

    /** @brief `trade` 의 칸입니다. */
    REFLECT()
    struct LoadBotTradeParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_asset" )
        string _asset{};
        PROPERTY( Required, Min = 1, Name = "_amount" )
        int64 _amount{ 1 };
        PROPERTY( Required, Min = 0, Name = "_timeout", Units = ms )
        Duration _timeout{};
    };

    /** @brief `guild_deposit` · `guild_withdraw` 의 칸입니다. */
    REFLECT()
    struct LoadBotAssetParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_asset" )
        string _asset{};
        PROPERTY( Required, Min = 1, Name = "_amount" )
        int64 _amount{ 1 };
    };

    /** @brief `leaderboard_submit` 의 칸입니다. */
    REFLECT()
    struct LoadBotBoardSubmitParams
    {
        REFLECT_BODY();
        PROPERTY( Name = "_board" )
        string _board{};
        PROPERTY( Required, Min = 1, Name = "_amount" )
        int64 _amount{ 1 };
    };

    /** @brief 단계의 칸입니다. 칸 없는 동작과 `pick` 은 monostate 이고, 동작 → 구조체는 `LoadBotActionOf`(`LoadBotScenario.cpp`)가 정한다. */
    using LoadBotStepParams = std::variant<std::monostate, LoadBotModeParams, LoadBotWaitParams, LoadBotRepeatParams, LoadBotTypeParams, LoadBotChannelParams,
                                           LoadBotChatSendParams, LoadBotChatHistoryParams, LoadBotPresenceParams, LoadBotBoardRangeParams, LoadBotTimeoutParams,
                                           LoadBotOfferParams, LoadBotProductParams, LoadBotTradeParams, LoadBotAssetParams, LoadBotBoardSubmitParams>;

    /** @brief 단계 하나입니다. */
    struct LoadBotStep
    {
        // 동작마다 받는 첫 글 칸의 낱말 — 시나리오 검사(`LoadBotScenario.cpp`)와 봇(`LoadBot.cpp`)이 함께 쓴다. `social_presence` 의 상태는 `SocialPresenceStatus` 의 글이다
        static constexpr string_view kLoginModeGuest    = "guest"; ///< `login` 의 기본
        static constexpr string_view kLoginModePassword = "password";
        vector<LoadBotStep>          _listStep{}; ///< `repeat` · `pick` 의 자식
        LoadBotStepParams            _params{};
        int32                        _weight{ 0 }; ///< `pick` 의 자식만 — 고를 비율(1 이상)
        LoadBotAction                _action{ LoadBotAction::Wait };

        /** @brief 시나리오 · 보고서에 적는 동작 이름입니다. 범위 밖이면 `unknown` 입니다. */
        static const utf8* toString( LoadBotAction action );

        /** @brief 동작의 칸 구조체입니다. 읽기 표가 그 동작에 정한 구조체만 부른다(다른 형식이면 단언). */
        template <typename TParams>
        const TParams& getParams() const
        {
            const TParams* pParams = std::get_if<TParams>( &_params );
            SW_ASSERT( pParams != nullptr && "단계의 칸 형식이 동작 표와 다르다" );
            return *pParams;
        }
    };

    /** @brief 봇을 띄우는 실행기입니다. 시나리오 `_executor` 칸(필수)이고, 열거자 옆 글(`Text`)이 그 칸과 보고서의 철자입니다. */
    ENUM()
    enum class LoadBotExecutor : uint8
    {
        PerUserIterations   ENUMERATOR( Text = "per_vu_iterations" ) = 0, ///< 봇 `_load._clients` 개를 늘리는 시간 동안 고르게 띄우고 봇마다 한 바퀴(동시 사용자 수가 정해진 닫힌 모델)
        ConstantArrivalRate ENUMERATOR( Text = "constant_arrival_rate" ), ///< 길이 동안 초당 `_arrivalRatePerSecond` 개씩 띄운다. `_load._clients` 는 봇 풀이고 모자라면 그 도착은 버린다(k6 `dropped_iterations`)
        Count,
    };

    /** @brief 시나리오 하나입니다. */
    REFLECT( DevReflect )
    struct LoadBotScenario
    {
        REFLECT_BODY( DevReflect );
        static constexpr int32 kMaxBotCount = 10000; ///< 한 프로세스가 띄울 봇 수의 상한(봇마다 연결 · 버퍼를 미리 잡는다) — 시나리오의 `_clients` 와 명령줄 `--clients` 가 함께 쓴다

        /** @brief 시나리오 · 보고서의 철자입니다(열거자 옆 글 `ENUMERATOR( Text )`). 읽기와 쓰기가 같은 글을 쓴다. */
        static const utf8* toString( LoadBotPacing pacing );
        static const utf8* toString( LoadBotExecutor executor );

        vector<LoadBotStep> _listStep{};
        string              _name{}; ///< 파일 이름(확장자 뺌, `loadFromFile`). 글에서 읽으면 비어 있다
        string              _region{ "kr" };
        // 부하 값 셋은 시나리오의 `_load{ _clients, _rampUp, _duration }` 한 곳에서 온다. 명령줄 `--clients` 는 그 값을 기준으로 규모만 바꾼다(`scaleToBotCount`).
        Duration        _rampUp{};
        Duration        _duration{}; ///< 늘린 뒤 이만큼 지나면 끝낸다. 다 돌지 못한 봇은 `run.timeout` 오류다
        int32           _botCount{ 0 };
        uint32          _seed{ 1 };
        LoadBotPacing   _pacing{ LoadBotPacing::Closed };                ///< `_pacing` 칸(필수) — 열린 루프면 지연을 보내려던 시각부터 잰다(`LoadBotSchedule`)
        LoadBotExecutor _executor{ LoadBotExecutor::PerUserIterations }; ///< `_executor` 칸(필수)
        int32           _arrivalRatePerSecond{ 0 };                      ///< 도착률 실행기 — 초당 띄울 봇 수(`_arrivalRatePerSecond`, 1 이상)
        Duration        _gracefulStop{};                                 ///< 도착률 실행기 — 도착이 끝난 뒤 돌던 봇을 기다리는 시간(`_gracefulStop`, k6 `gracefulStop`)

        /** @brief 파일을 읽습니다. 실패하면 그 이유(대상은 경로 · 칸 이름)입니다. */
        [[nodiscard]] static expected<LoadBotScenario> loadFromFile( const AbsolutePath& path );

        /**
         * @brief 읽은 시나리오의 규모를 봇 @p botCount 로 바꿉니다. 도착률 실행기는 초당 도착 수도 같은 비율로 바꿉니다(길이는 그대로라 규모마다 걸리는 시간이 같다).
         * @details 봇 수가 1..`kMaxBotCount` 밖이거나 바뀐 도착률이 정수가 아니면 오류이고 아무것도 바꾸지 않는다. 반올림하면 도착 수가 봇 풀과 어긋나 버린 도착이나 놀리는 봇이 조용히 생긴다.
         */
        [[nodiscard]] expected<void> scaleToBotCount( int32 botCount );
        /** @brief 단계 나무 어디에든 @p action 이 있으면 true 입니다. */
        [[nodiscard]] bool hasAction( LoadBotAction action ) const;

    private:
        [[nodiscard]] FUNCTION( TestCallable )
        static expected<LoadBotScenario> loadFromDetachedText( string_view jsonText );
    };
} // namespace sw
