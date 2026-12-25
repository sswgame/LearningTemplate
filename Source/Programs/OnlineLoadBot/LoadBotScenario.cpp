#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/span.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <iterator>
#include <limits>

// 동작의 칸 구조체는 단계가 그대로 들어 `LoadBotScenario.h` 에 있다. 여기는 시나리오 뿌리 · 단계 머리처럼 읽기만 쓰는 형식이다.
namespace sw
{
    /** @brief 부하 값 셋입니다(k6 `vus` · `rampUp` · `duration` 자리). 시나리오 파일 하나가 단계와 함께 든다. */
    REFLECT()
    struct LoadBotLoad
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Max = LoadBotScenario::kMaxBotCount, ExternalKey = "_clients" )
        int32 _clients{ 0 }; ///< 봇 수(도착률 실행기는 봇 풀)
        PROPERTY( Required, Min = 0, Units = s, ExternalKey = "_rampUp" )
        Duration _rampUp{}; ///< 봇을 고르게 띄우는 시간
        PROPERTY( Required, Min = 0, Units = s, ExternalKey = "_duration" )
        Duration _duration{}; ///< 늘린 뒤 이만큼 지나면 끝낸다. 다 돌지 못한 봇은 `run.timeout` 오류다
    };

    /** @brief 단계의 열린 키 하나입니다 — 동작이 고른 칸 구조체의 키와 품은 단계 목록(`_listStep`, 배열 글)을 이름 · 글로 받는다. */
    REFLECT()
    struct LoadBotStepArgument
    {
        REFLECT_BODY();
        PROPERTY()
        string _name{};
        PROPERTY()
        string _value{};
    };

    /**
     * @brief 단계 객체의 머리입니다. 동작(`_action`)이 칸 구조체를 고르므로 나머지 키는 열린 이름 목록으로 받아 그 구조체로 읽는다(`XMLFields::readNamedValues`).
     * @details 비율(`_weight`)은 `pick` 의 자식에만 있어 적었는지가 뜻이다. 품은 단계 목록도 열린 이름의 글로 와 같은 머리로 다시 읽힌다(`JSONFields::readListText`).
     */
    REFLECT()
    struct LoadBotStepHeader
    {
        REFLECT_BODY();
        PROPERTY( Required, ExternalKey = "_action" )
        string _action{};
        PROPERTY( ExternalKey = "_weight" )
        optional<int32> _weight{};
        PROPERTY( ExtraAttributes )
        vector<LoadBotStepArgument> _listArgument{};
    };

    /**
     * @brief 시나리오 뿌리의 칸입니다. 시나리오 이름은 파일 이름이다(`loadFromFile`).
     * @details 보내기 방식 · 실행기는 시나리오 철자(`closed` · `per_vu_iterations`)라 글로 받아 `loadFromDetachedText` · `readExecutor` 가 열거로 바꾼다. 빈 글도 그 자리에서 거절한다(숨은 기본값 없음).
     *          도착률 칸 둘은 `constant_arrival_rate` 만 받고 거기서는 둘 다 필수다. 칸끼리 걸린 규칙이라 `readExecutor` 가 본다.
     */
    REFLECT()
    struct LoadBotScenarioRoot
    {
        REFLECT_BODY();
        PROPERTY( Required, ExternalKey = "_load" )
        LoadBotLoad _load{};
        PROPERTY( ExternalKey = "_seed" )
        uint32 _seed{ 1 };
        PROPERTY( DefaultName, ExternalKey = "_region" )
        string _region{ "kr" };
        PROPERTY( ExternalKey = "_pacing" )
        string _pacing{};
        PROPERTY( ExternalKey = "_executor" )
        string _executor{};
        PROPERTY( ExternalKey = "_arrivalRatePerSecond" )
        optional<int32> _arrivalRatePerSecond{};
        PROPERTY( ExternalKey = "_gracefulStop", Units = ms )
        optional<Duration> _gracefulStop{};
        PROPERTY( ExternalKey = "_listStep" )
        vector<LoadBotStepHeader> _listStep{}; ///< 비면 읽기 오류다(`loadFromDetachedText`)
    };

    namespace
    {
        /** @brief 단계의 열린 키 @p listArgument 를 동작의 구조체 @p TParams 로 읽어 단계에 담습니다. 모르는 키 · 빠진 필수 키 · 읽지 못한 값 · 범위 밖 값은 키 이름과 함께 로그에 남는다. */
        template <typename TParams>
        [[nodiscard]] bool readStepParams( const vector<LoadBotStepArgument>& listArgument, string_view actionName, LoadBotStep& outStep )
        {
            ValidationContext                 context( actionName );
            const PropertyReadResult<TParams> read = XMLFields::readNamedValues<TParams>( actionName, listArgument, context );
            (void)context.report();
            if ( read._bValid )
                outStep._params = read._value;
            return read._bValid;
        }

        struct LoadBotScenarioInternal
        {
            using ReadParamsFunction = bool ( * )( const vector<LoadBotStepArgument>& listArgument, string_view actionName, LoadBotStep& outStep );
            /** @brief 품은 단계 목록의 키입니다(`repeat` · `pick`). */
            static constexpr string_view kChildListKey = "_listStep";

            /** @brief 동작 표 한 줄 — 시나리오 `_action` 이름 · 보고의 동작 이름, 칸 읽기(nullptr 면 `_action` · `_weight` 밖의 칸이 없다), 첫 칸이 받는 값(비면 아무 값). */
            struct ActionRow
            {
                string_view        _name;
                ReadParamsFunction _pReadParams;
                const string_view* _pAllowedText;
                uint32             _allowedTextCount;
            };

            /** @brief 보내기 방식 · 실행기의 철자입니다. 읽기(`loadFromDetachedText`)와 보고서 쓰기(`toString`)가 이 표를 씁니다. */
            static constexpr auto kArrPacingName   = makeKeyedEnumTable<LoadBotPacing, string_view>( {
                {LoadBotPacing::Closed, "closed"},
                {  LoadBotPacing::Open,   "open"},
            } );
            static constexpr auto kArrExecutorName = makeKeyedEnumTable<LoadBotExecutor, string_view>( {
                {  LoadBotExecutor::PerUserIterations,     "per_vu_iterations"},
                {LoadBotExecutor::ConstantArrivalRate, "constant_arrival_rate"},
            } );

            /** @brief 동작 표 — 이름 찾기 · 칸 읽기 · 값 검사가 이 표 하나를 쓴다. 열거형 순서와 같다. */
            static constexpr auto kArrAction = makeKeyedEnumTable<LoadBotAction, ActionRow>( {
                {             LoadBotAction::Login,                        { "login", &readStepParams<LoadBotModeParams>, LoadBotStep::kArrLoginMode, SW_COUNT_OF( LoadBotStep::kArrLoginMode ) }},
                {            LoadBotAction::Logout,                                                                                                             { "logout", nullptr, nullptr, 0 }},
                {        LoadBotAction::Disconnect,                                                                                                         { "disconnect", nullptr, nullptr, 0 }},
                {         LoadBotAction::Reconnect,                                                                                                          { "reconnect", nullptr, nullptr, 0 }},
                {              LoadBotAction::Wait,                                                                                    { "wait", &readStepParams<LoadBotWaitParams>, nullptr, 0 }},
                {            LoadBotAction::Repeat,                                                                                { "repeat", &readStepParams<LoadBotRepeatParams>, nullptr, 0 }},
                {   LoadBotAction::DirectoryStatus,                                                                                                   { "directory_status", nullptr, nullptr, 0 }},
                {   LoadBotAction::DirectoryAssign,                                                                        { "directory_assign", &readStepParams<LoadBotKindParams>, nullptr, 0 }},
                {          LoadBotAction::ChatJoin,                                                                            { "chat_join", &readStepParams<LoadBotChannelParams>, nullptr, 0 }},
                {          LoadBotAction::ChatSend,                                                                           { "chat_send", &readStepParams<LoadBotChatSendParams>, nullptr, 0 }},
                {       LoadBotAction::ChatHistory,                                                                     { "chat_history", &readStepParams<LoadBotChatHistoryParams>, nullptr, 0 }},
                {    LoadBotAction::SocialPresence, { "social_presence", &readStepParams<LoadBotPresenceParams>, LoadBotStep::kArrPresenceStatus.data(), LoadBotStep::kArrPresenceStatus.size() }},
                {LoadBotAction::SocialFriendRandom,                                                                                               { "social_friend_random", nullptr, nullptr, 0 }},
                {    LoadBotAction::LeaderboardTop,                                                                   { "leaderboard_top", &readStepParams<LoadBotBoardRangeParams>, nullptr, 0 }},
                { LoadBotAction::LeaderboardAround,                                                                { "leaderboard_around", &readStepParams<LoadBotBoardRangeParams>, nullptr, 0 }},
                {  LoadBotAction::MatchmakingQueue,                                                                       { "matchmaking_queue", &readStepParams<LoadBotModeParams>, nullptr, 0 }},
                {         LoadBotAction::WaitMatch,                                                                           { "wait_match", &readStepParams<LoadBotTimeoutParams>, nullptr, 0 }},
                {       LoadBotAction::PartyCreate,                                                                                                       { "party_create", nullptr, nullptr, 0 }},
                {      LoadBotAction::LiveOpsState,                                                                                                      { "liveops_state", nullptr, nullptr, 0 }},
                {       LoadBotAction::GameConnect,                                                                                                       { "game_connect", nullptr, nullptr, 0 }},
                {    LoadBotAction::GameDisconnect,                                                                                                    { "game_disconnect", nullptr, nullptr, 0 }},
                {              LoadBotAction::Pick,                                                                                                               { "pick", nullptr, nullptr, 0 }},
                {     LoadBotAction::EconomyWallet,                                                                                                     { "economy_wallet", nullptr, nullptr, 0 }},
                {   LoadBotAction::EconomyPurchase,                                                                       { "economy_purchase", &readStepParams<LoadBotOfferParams>, nullptr, 0 }},
                {     LoadBotAction::EconomyRedeem,                                                                       { "economy_redeem", &readStepParams<LoadBotProductParams>, nullptr, 0 }},
                {   LoadBotAction::MailboxClaimAll,                                                                                                  { "mailbox_claim_all", nullptr, nullptr, 0 }},
                {             LoadBotAction::Trade,                                                                                  { "trade", &readStepParams<LoadBotTradeParams>, nullptr, 0 }},
                {       LoadBotAction::GuildCreate,                                                                                                       { "guild_create", nullptr, nullptr, 0 }},
                {      LoadBotAction::GuildDeposit,                                                                          { "guild_deposit", &readStepParams<LoadBotAssetParams>, nullptr, 0 }},
                {     LoadBotAction::GuildWithdraw,                                                                         { "guild_withdraw", &readStepParams<LoadBotAssetParams>, nullptr, 0 }},
                { LoadBotAction::LeaderboardSubmit,                                                               { "leaderboard_submit", &readStepParams<LoadBotBoardSubmitParams>, nullptr, 0 }},
            } ); // LoadBotAction 을 늘리고 줄을 잊거나 순서를 틀리면 makeKeyedEnumTable 이 컴파일을 멈춘다

            static const ActionRow& getRow( LoadBotAction action ) { return kArrAction[action]; }

            static constexpr ReadLimits kRepeatLimits = ReadLimits::depthOnly( 8 ); ///< `repeat` · `pick` 이 단계 목록을 품는 중첩 상한

            /** @brief 동작 표의 허용 목록이 보는 글 칸입니다 — 로그인 방식(`_mode`) · 상태(`_status`). 그 밖의 칸 구조체는 빈 글입니다. */
            static string_view findCheckedText( const LoadBotStepParams& params )
            {
                const LoadBotModeParams* pMode = std::get_if<LoadBotModeParams>( &params );
                if ( pMode != nullptr )
                    return pMode->_mode;
                const LoadBotPresenceParams* pPresence = std::get_if<LoadBotPresenceParams>( &params );
                return pPresence != nullptr ? string_view( pPresence->_status ) : string_view{};
            }

            /** @brief 첫 칸 값이 그 동작이 받는 값인지 봅니다. 허용 목록이 없거나 값이 비면(기본) 참입니다. */
            static bool isAllowedText( const ActionRow& row, string_view value )
            {
                if ( row._pAllowedText == nullptr || value.empty() )
                    return true;
                return VectorUtil::contains( span<const string_view>( row._pAllowedText, row._allowedTextCount ), value );
            }

            static bool hasActionInSteps( const vector<LoadBotStep>& listStep, LoadBotAction action )
            {
                return ContainerUtil::containsIf( listStep, [action]( const LoadBotStep& step )
                { return step._action == action || hasActionInSteps( step._listStep, action ); } );
            }

            /** @brief 읽은 머리 @p header 의 단계 하나를 짓습니다. @p bWeighted 면(`pick` 의 자식) `_weight` 가 필수이고, 아니면 `_weight` 는 오류다. */
            [[nodiscard]] static expected<void> readStep( const LoadBotStepHeader& header, LoadBotStep& outStep, uint32 depth, bool bWeighted );
            [[nodiscard]] static expected<void> readStepList( const vector<LoadBotStepHeader>& listHeader, vector<LoadBotStep>& outListStep, uint32 depth, bool bWeighted );
            /** @brief 실행기 칸(`_executor` · `_arrivalRatePerSecond` · `_gracefulStop`)을 읽습니다 — 숨은 기본값 없이 시나리오가 정한다. */
            [[nodiscard]] static expected<void> readExecutor( const LoadBotScenarioRoot& root, LoadBotScenario& inoutScenario );
        };

    } // namespace

    const utf8* toString( LoadBotAction action )
    {
        if ( action >= LoadBotAction::Count )
            return "unknown";
        return LoadBotScenarioInternal::getRow( action )._name.data();
    }

    const utf8* toString( LoadBotPacing pacing )
    {
        return LoadBotScenarioInternal::kArrPacingName[pacing].data();
    }

    const utf8* toString( LoadBotExecutor executor )
    {
        return LoadBotScenarioInternal::kArrExecutorName[executor].data();
    }

    expected<void> LoadBotScenarioInternal::readStepList( const vector<LoadBotStepHeader>& listHeader, vector<LoadBotStep>& outListStep, uint32 depth, bool bWeighted )
    {
        if ( listHeader.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_listStep must be a non-empty array" } );
        for ( const LoadBotStepHeader& header : listHeader )
        {
            const expected<void> step = readStep( header, outListStep.emplace_back(), depth, bWeighted );
            if ( step.has_value() == false )
                return step;
        }
        return {};
    }

    expected<void> LoadBotScenarioInternal::readStep( const LoadBotStepHeader& header, LoadBotStep& outStep, uint32 depth, bool bWeighted )
    {
        if ( kRepeatLimits.allowsDepth( depth ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "repeat and pick nest too deep" } );
        const string& actionName = header._action;
        bool          bFound     = false;
        for ( const LoadBotAction action : EnumRange<LoadBotAction>{} )
        {
            if ( kArrAction[action]._name == actionName )
            {
                outStep._action = action;
                bFound          = true;
            }
        }
        if ( bFound == false )
            return unexpected( Error{ ErrorKind::NotFound, "unknown action", actionName } );

        // 비율은 `pick` 의 자식에만 있고 거기서는 필수다 — 비율을 코드 기본값으로 두지 않는다
        if ( header._weight.has_value() != bWeighted )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_weight is required on every child of pick and allowed nowhere else", actionName } );
        if ( bWeighted )
        {
            if ( *header._weight <= 0 )
                return unexpected( Error{ ErrorKind::InvalidArgument, "_weight must be a positive integer", actionName } );
            outStep._weight = *header._weight;
        }

        // 열린 키는 동작의 칸 구조체가 읽는다. 품은 단계 목록(`_listStep`)만 갈라 같은 머리로 다시 읽는다 — 반복 · 고르기만 받는다.
        const bool                  bRepeat = outStep._action == LoadBotAction::Repeat;
        const bool                  bPick   = outStep._action == LoadBotAction::Pick;
        const bool                  bParent = bRepeat || bPick;
        const ActionRow&            row     = getRow( outStep._action );
        vector<LoadBotStepArgument> listParam;
        const LoadBotStepArgument*  pChildList = nullptr;
        for ( const LoadBotStepArgument& argument : header._listArgument )
        {
            if ( bParent && hashed_string::matchesWrittenName( argument._name, kChildListKey ) )
                pChildList = &argument;
            else
                listParam.push_back( argument );
        }
        // 모르는 키 · 빠진 필수 키 · 읽지 못한 값 · 범위 밖 값은 칸 읽기가 키 이름과 함께 로그에 남긴다. 칸 없는 동작은 머리 키만 받는다.
        if ( row._pReadParams != nullptr && row._pReadParams( listParam, actionName, outStep ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the action has an unknown, missing or unreadable key (the log names it)", actionName } );
        if ( row._pReadParams == nullptr && listParam.empty() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the action takes no key but one is written", actionName }.appendDetail( " / " ).appendDetail( listParam.front()._name ) );
        // 음수 시간은 칸의 `Min = 0` 이 막는다. 두 칸에 걸린 규칙만 여기서 본다.
        const LoadBotWaitParams* pWait = std::get_if<LoadBotWaitParams>( &outStep._params );
        if ( pWait != nullptr && pWait->getEffectiveMaxWait() < pWait->_minWait )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_maxWait 가 _minWait 보다 작다", actionName } );
        const string_view checkedText = findCheckedText( outStep._params );
        if ( isAllowedText( row, checkedText ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the action has an unknown value", actionName }.appendDetail( " / " ).appendDetail( checkedText ) );
        if ( bParent == false )
            return {};
        // 품은 단계 목록은 배열 글이다 — 같은 머리 형식으로 다시 읽는다. 없거나 배열이 아니면 빈 목록이라 아래에서 멈춘다.
        vector<LoadBotStepHeader> listChild;
        if ( pChildList != nullptr && JSONFields::readListText( pChildList->_value, kChildListKey, listChild ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_listStep has an unknown, missing or unreadable key (the log names it)", actionName } );
        return readStepList( listChild, outStep._listStep, depth + 1, bPick );
    }

    expected<void> LoadBotScenarioInternal::readExecutor( const LoadBotScenarioRoot& root, LoadBotScenario& inoutScenario )
    {
        if ( tryGetEnumIf<LoadBotExecutor>( [&root]( LoadBotExecutor key )
        { return kArrExecutorName[key] == root._executor; }, inoutScenario._executor ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_executor must be \"per_vu_iterations\" or \"constant_arrival_rate\"", root._executor } );
        const bool bArrival   = inoutScenario._executor == LoadBotExecutor::ConstantArrivalRate;
        const bool bRateGiven = root._arrivalRatePerSecond.has_value() || root._gracefulStop.has_value();
        if ( bArrival == false )
        {
            if ( bRateGiven )
                return unexpected( Error{ ErrorKind::InvalidArgument, "_arrivalRatePerSecond and _gracefulStop belong to constant_arrival_rate", root._executor } );
            return {};
        }
        const bool bRead       = root._arrivalRatePerSecond.has_value() && root._gracefulStop.has_value();
        const bool bOutOfRange = bRead && ( *root._arrivalRatePerSecond <= 0 || *root._gracefulStop < Duration::zero() );
        if ( bRead == false || bOutOfRange )
            return unexpected( Error{ ErrorKind::InvalidArgument, "constant_arrival_rate needs _arrivalRatePerSecond > 0 and _gracefulStop >= 0", root._executor } );
        inoutScenario._arrivalRatePerSecond = *root._arrivalRatePerSecond;
        inoutScenario._gracefulStop         = *root._gracefulStop;
        return {};
    }

    expected<LoadBotScenario> LoadBotScenario::loadFromFile( const AbsolutePath& path )
    {
        string text;
        if ( FileUtil::readTextFile( path, text ).has_value() == false )
            return unexpected( Error{ ErrorKind::NotFound, "cannot read the scenario", path.str() } );
        expected<LoadBotScenario> scenario = loadFromDetachedText( text );
        if ( scenario.has_value() )
        {
            scenario->_name = string( PathText::removeExtension( PathText::getFileNamePart( path.str() ) ) ); // 보고서 · 로그의 시나리오 이름은 파일 이름이다
            return scenario;
        }
        Error error = scenario.error();
        error.prependDetail( ": " ).prependDetail( path.str() ); // 어느 파일인지 — 문장은 안쪽 리터럴 그대로다
        return unexpected( error );
    }

    expected<LoadBotScenario> LoadBotScenario::loadFromDetachedText( string_view jsonText )
    {
        // 구문 오류 · 객체가 아닌 뿌리 · 모르는 키 · 읽지 못한 값은 칸 읽기가 키 이름과 함께 로그에 남긴다. 적지 않은 칸은 구조체의 초기값이다.
        const PropertyReadResult<LoadBotScenarioRoot> rootRead = JSONFields::readText<LoadBotScenarioRoot>( jsonText, "scenario" );
        if ( rootRead._bValid == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "scenario is not valid JSON or has an unknown or unreadable key (the log names it)" } );
        const LoadBotScenarioRoot& head = rootRead._value;
        LoadBotScenario            scenario;
        scenario._botCount = head._load._clients;
        scenario._rampUp   = head._load._rampUp;
        scenario._duration = head._load._duration;
        scenario._seed     = head._seed;
        scenario._region   = head._region;
        // 보내기 방식은 시나리오가 정한다. 같은 수치도 닫힌 루프인지 열린 루프인지에 따라 부하 결과가 달라진다.
        if ( tryGetEnumIf<LoadBotPacing>( [&head]( LoadBotPacing key )
        { return LoadBotScenarioInternal::kArrPacingName[key] == head._pacing; }, scenario._pacing ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_pacing must be \"closed\" or \"open\"", head._pacing } );
        const expected<void> executor = LoadBotScenarioInternal::readExecutor( head, scenario );
        if ( executor.has_value() == false )
            return unexpected( executor.error() );
        const expected<void> steps = LoadBotScenarioInternal::readStepList( head._listStep, scenario._listStep, 0, false );
        if ( steps.has_value() == false )
            return unexpected( steps.error() );
        return scenario;
    }

    expected<void> LoadBotScenario::scaleToBotCount( const int32 botCount )
    {
        SW_ASSERT( _botCount > 0 && "읽은 시나리오만 규모를 바꾼다" );
        const bool bInRange = 1 <= botCount && botCount <= kMaxBotCount;
        if ( bInRange == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "봇 수가 범위(1..kMaxBotCount) 밖이다", to_string( botCount ) } );
        if ( _executor == LoadBotExecutor::ConstantArrivalRate )
        {
            const int64 scaledRate   = static_cast<int64>( _arrivalRatePerSecond ) * botCount; // int32 끼리 곱하면 넘친다
            const int64 rate         = scaledRate / _botCount;
            const bool  bWholeNumber = scaledRate % _botCount == 0;
            if ( bWholeNumber == false || rate > std::numeric_limits<int32>::max() )
                return unexpected( Error{ ErrorKind::InvalidArgument, "이 봇 수로 바꾸면 도착률(_arrivalRatePerSecond × 봇 수 / _clients)이 정수 범위에 들지 않는다", to_string( botCount ) } );
            _arrivalRatePerSecond = static_cast<int32>( rate );
        }
        _botCount = botCount;
        return {};
    }

    bool LoadBotScenario::hasAction( const LoadBotAction action ) const
    {
        return LoadBotScenarioInternal::hasActionInSteps( _listStep, action );
    }

    LoadBotSchedule::LoadBotSchedule( LoadBotPacing pacing )
        : _target{}
        , _pacing{ pacing }
        , _bWaited{ SW_FALSE }
    {
    }

    void LoadBotSchedule::start( MonotonicNanoseconds now )
    {
        _target  = now;
        _bWaited = SW_FALSE;
    }

    MonotonicNanoseconds LoadBotSchedule::addWait( Duration wait, MonotonicNanoseconds now )
    {
        if ( _pacing == LoadBotPacing::Closed )
            return now + wait;
        _target += wait;
        _bWaited = SW_TRUE;
        return _target;
    }

    MonotonicNanoseconds LoadBotSchedule::beginStep( MonotonicNanoseconds now )
    {
        if ( _pacing == LoadBotPacing::Closed )
            return now;
        const MonotonicNanoseconds anchor = _bWaited == SW_TRUE && _target < now ? _target : now;
        _target                           = anchor;
        _bWaited                          = SW_FALSE;
        return anchor;
    }

    LoadBotArrivalSchedule::LoadBotArrivalSchedule( int32 ratePerSecond, Duration duration )
        : _ratePerSecond{ ratePerSecond }
        , _totalCount{ static_cast<int64>( ratePerSecond ) * duration.toMilliseconds() / constant::time::kMillisecondsPerSecond }
    {
    }

    int64 LoadBotArrivalSchedule::computeDueCount( Duration elapsed ) const
    {
        if ( elapsed < Duration::zero() || _totalCount <= 0 )
            return 0;
        const int64 dueCount = elapsed.toMicroseconds() * _ratePerSecond / constant::time::kMicrosecondsPerSecond + 1; // 나노초로 곱하면 속도가 클 때 int64 를 일찍 넘는다
        return dueCount < _totalCount ? dueCount : _totalCount;
    }
} // namespace sw

#include "LoadBotScenario.cpp.gen.inl"
