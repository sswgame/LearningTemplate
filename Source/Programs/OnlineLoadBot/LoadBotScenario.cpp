#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <iterator>

// 단계의 칸은 동작 종류마다 리플렉션 구조체 하나다. 받는 키 · 필수 · 범위는 그 구조체의 `PROPERTY` 가 정본이고, 시나리오 키는 앞 밑줄을 그대로 쓴다(`ExternalKey`).
// 횟수 · 양 · 시간은 시나리오가 정한다(읽는 코드에 숨은 기본값이 없다). 시간 칸의 단위는 `PROPERTY( Units = ms )` 가 정한다.
namespace sw
{
    /** @brief `login` · `matchmaking_queue` 의 칸입니다. 로그인 방식의 허용 값은 동작 표가 본다. */
    REFLECT()
    struct LoadBotModeParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_mode" )
        string _mode{};

        void applyTo( LoadBotStep& outStep ) const { outStep._text = _mode; }
    };

    /** @brief `wait` 의 칸입니다. `_maxWait` 가 없으면 `_minWait` 만큼 기다린다(고정 대기). */
    REFLECT()
    struct LoadBotWaitParams
    {
        REFLECT_BODY();
        PROPERTY( Required, ExternalKey = "_minWait", Units = ms )
        Duration _minWait{};
        PROPERTY( ExternalKey = "_maxWait", Units = ms )
        optional<Duration> _maxWait{};

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._minDuration = _minWait;
            outStep._maxDuration = _maxWait.value_or( _minWait );
        }
    };

    /** @brief `repeat` 의 칸입니다(자식 `_listStep` 은 단계 읽기가 따로 읽는다). */
    REFLECT()
    struct LoadBotRepeatParams
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, ExternalKey = "_count" )
        int32 _count{ 1 };

        void applyTo( LoadBotStep& outStep ) const { outStep._count = _count; }
    };

    /** @brief `directory_assign` 의 칸입니다. */
    REFLECT()
    struct LoadBotKindParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_kind" )
        string _kind{};

        void applyTo( LoadBotStep& outStep ) const { outStep._text = _kind; }
    };

    /** @brief `chat_join` 의 칸입니다. */
    REFLECT()
    struct LoadBotChannelParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_channel" )
        string _channel{};

        void applyTo( LoadBotStep& outStep ) const { outStep._text = _channel; }
    };

    /** @brief `chat_send` 의 칸입니다. */
    REFLECT()
    struct LoadBotChatSendParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_channel" )
        string _channel{};
        PROPERTY( ExternalKey = "_text" )
        string _text{};

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._text       = _channel;
            outStep._secondText = _text;
        }
    };

    /** @brief `chat_history` 의 칸입니다. */
    REFLECT()
    struct LoadBotChatHistoryParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_channel" )
        string _channel{};
        PROPERTY( Required, Min = 1, ExternalKey = "_count" )
        int32 _count{ 1 };

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._text  = _channel;
            outStep._count = _count;
        }
    };

    /** @brief `social_presence` 의 칸입니다. 상태의 허용 값은 동작 표가 본다. */
    REFLECT()
    struct LoadBotPresenceParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_status" )
        string _status{};
        PROPERTY( ExternalKey = "_activity" )
        string _activity{};

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._text       = _status;
            outStep._secondText = _activity;
        }
    };

    /** @brief `leaderboard_top` · `leaderboard_around` 의 칸입니다. */
    REFLECT()
    struct LoadBotBoardRangeParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_board" )
        string _board{};
        PROPERTY( Required, Min = 1, ExternalKey = "_count" )
        int32 _count{ 1 };

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._text  = _board;
            outStep._count = _count;
        }
    };

    /** @brief `wait_match` 의 칸입니다. */
    REFLECT()
    struct LoadBotTimeoutParams
    {
        REFLECT_BODY();
        PROPERTY( Required, ExternalKey = "_timeout", Units = ms )
        Duration _timeout{};

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._minDuration = _timeout;
            outStep._maxDuration = _timeout;
        }
    };

    /** @brief `economy_purchase` 의 칸입니다. */
    REFLECT()
    struct LoadBotOfferParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_offer" )
        string _offer{};

        void applyTo( LoadBotStep& outStep ) const { outStep._text = _offer; }
    };

    /** @brief `economy_redeem` 의 칸입니다. */
    REFLECT()
    struct LoadBotProductParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_product" )
        string _product{};

        void applyTo( LoadBotStep& outStep ) const { outStep._text = _product; }
    };

    /** @brief `trade` 의 칸입니다. */
    REFLECT()
    struct LoadBotTradeParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_asset" )
        string _asset{};
        PROPERTY( Required, Min = 1, ExternalKey = "_amount" )
        int64 _amount{ 1 };
        PROPERTY( Required, ExternalKey = "_timeout", Units = ms )
        Duration _timeout{};

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._text        = _asset;
            outStep._amount      = _amount;
            outStep._minDuration = _timeout;
            outStep._maxDuration = _timeout;
        }
    };

    /** @brief `guild_deposit` · `guild_withdraw` 의 칸입니다. */
    REFLECT()
    struct LoadBotAssetParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_asset" )
        string _asset{};
        PROPERTY( Required, Min = 1, ExternalKey = "_amount" )
        int64 _amount{ 1 };

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._text   = _asset;
            outStep._amount = _amount;
        }
    };

    /** @brief `leaderboard_submit` 의 칸입니다. */
    REFLECT()
    struct LoadBotBoardSubmitParams
    {
        REFLECT_BODY();
        PROPERTY( ExternalKey = "_board" )
        string _board{};
        PROPERTY( Required, Min = 1, ExternalKey = "_amount" )
        int64 _amount{ 1 };

        void applyTo( LoadBotStep& outStep ) const
        {
            outStep._text   = _board;
            outStep._amount = _amount;
        }
    };

    /** @brief 부하 값 셋입니다(k6 `vus` · `rampUp` · `duration` 자리). 시나리오 파일 하나가 단계와 함께 든다. */
    REFLECT()
    struct LoadBotLoad
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, ExternalKey = "_clients" )
        int32 _clients{ 0 }; ///< 봇 수(도착률 실행기는 봇 풀)
        PROPERTY( Required, Min = 0, Units = s, ExternalKey = "_rampUp" )
        Duration _rampUp{}; ///< 봇을 고르게 띄우는 시간
        PROPERTY( Required, Min = 0, Units = s, ExternalKey = "_duration" )
        Duration _duration{}; ///< 늘린 뒤 이만큼 지나면 다 돌지 못한 봇이 있어도 끝낸다
    };

    /**
     * @brief 시나리오 뿌리의 칸입니다. 단계 목록 `_listStep` 은 단계 읽기가 따로 읽는다. 시나리오 이름은 파일 이름이다(`loadFromFile`).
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
        PROPERTY( HandRead, ExternalKey = "_listStep" )
        string _listStep{}; ///< 단계 목록은 `readStep` 이 단계마다 손으로 읽는다
    };

    /** @brief 단계 객체가 동작의 칸 구조체 밖에 늘 적을 수 있는 머리 키입니다. 단계 읽기(`readStep`)가 손으로 읽고, 칸 읽기는 이 형식의 칸 이름을 넘긴다. */
    REFLECT()
    struct LoadBotStepHead
    {
        REFLECT_BODY();
        PROPERTY( HandRead, ExternalKey = "_action" )
        string _action{};
        PROPERTY( HandRead, ExternalKey = "_weight" )
        int32 _weight{ 0 };
    };

    /** @brief 자식 단계를 가진 동작(반복 · 고르기)의 머리 키입니다. 자식 목록은 부모 동작만 받는다. */
    REFLECT()
    struct LoadBotParentStepHead : public LoadBotStepHead
    {
        REFLECT_BODY();
        PROPERTY( HandRead, ExternalKey = "_listStep" )
        string _listStep{};
    };
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 단계의 칸을 동작의 구조체 @p TParams 로 읽어 단계에 옮깁니다. `_action` · `_weight`(와 @p bParent 면 자식 `_listStep`)는 단계 읽기가 따로 읽는다. */
        template <typename TParams, bool bParent = false>
        [[nodiscard]] bool readStepParams( const JSONValue& value, string_view actionName, LoadBotStep& outStep )
        {
            const PropertyReadResult<TParams> read = bParent ? JSONFields::readProperties<TParams>( value, actionName, &XMLFields::isFieldName<LoadBotParentStepHead> )
                                                             : JSONFields::readProperties<TParams>( value, actionName, &XMLFields::isFieldName<LoadBotStepHead> );
            if ( read._bValid )
                read._value.applyTo( outStep );
            return read._bValid;
        }

        struct LoadBotScenarioInternal
        {
            using ReadParamsFn = bool ( * )( const JSONValue& value, string_view actionName, LoadBotStep& outStep );

            /** @brief 동작 표 한 줄 — 시나리오 `_action` 이름 · 보고의 동작 이름, 칸 읽기(nullptr 면 `_action` · `_weight` 밖의 칸이 없다), 첫 칸이 받는 값(비면 아무 값). */
            struct ActionRow
            {
                string_view        _name;
                ReadParamsFn       _pReadParams;
                const string_view* _pAllowedText;
                uint32             _allowedTextCount;
            };

            /** @brief 보내기 방식 · 실행기의 철자 — 칸 i 가 열거 값 i 다. 읽기(`loadFromDetachedText`)와 보고서 쓰기(`toString`)가 이 표를 쓴다. */
            static constexpr string_view kArrPacingName[]   = { "closed", "open" };
            static constexpr string_view kArrExecutorName[] = { "per_vu_iterations", "constant_arrival_rate" };

            /** @brief @p text 가 @p arrName 의 몇째 칸인지입니다. 없으면 빈 값입니다. */
            template <size_t N>
            static optional<uint8> findNameIndex( const string_view ( &arrName )[N], string_view text )
            {
                for ( size_t index = 0; index < N; ++index )
                {
                    if ( arrName[index] == text )
                        return static_cast<uint8>( index );
                }
                return nullopt;
            }

            /** @brief 동작 표 — 이름 찾기 · 칸 읽기 · 값 검사가 이 표 하나를 쓴다. 열거형 순서와 같다. */
            static constexpr auto kArrAction = makeKeyedEnumTable<LoadBotAction, ActionRow>( {
                {             LoadBotAction::Login,                         { "login", &readStepParams<LoadBotModeParams>, LoadBotStep::kArrLoginMode, SW_COUNT_OF( LoadBotStep::kArrLoginMode ) }},
                {            LoadBotAction::Logout,                                                                                                              { "logout", nullptr, nullptr, 0 }},
                {        LoadBotAction::Disconnect,                                                                                                          { "disconnect", nullptr, nullptr, 0 }},
                {         LoadBotAction::Reconnect,                                                                                                           { "reconnect", nullptr, nullptr, 0 }},
                {              LoadBotAction::Wait,                                                                                     { "wait", &readStepParams<LoadBotWaitParams>, nullptr, 0 }},
                {            LoadBotAction::Repeat,                                                                           { "repeat", &readStepParams<LoadBotRepeatParams, true>, nullptr, 0 }},
                {   LoadBotAction::DirectoryStatus,                                                                                                    { "directory_status", nullptr, nullptr, 0 }},
                {   LoadBotAction::DirectoryAssign,                                                                         { "directory_assign", &readStepParams<LoadBotKindParams>, nullptr, 0 }},
                {          LoadBotAction::ChatJoin,                                                                             { "chat_join", &readStepParams<LoadBotChannelParams>, nullptr, 0 }},
                {          LoadBotAction::ChatSend,                                                                            { "chat_send", &readStepParams<LoadBotChatSendParams>, nullptr, 0 }},
                {       LoadBotAction::ChatHistory,                                                                      { "chat_history", &readStepParams<LoadBotChatHistoryParams>, nullptr, 0 }},
                {    LoadBotAction::SocialPresence, { "social_presence", &readStepParams<LoadBotPresenceParams>, LoadBotStep::kArrPresenceStatus, SW_COUNT_OF( LoadBotStep::kArrPresenceStatus ) }},
                {LoadBotAction::SocialFriendRandom,                                                                                                { "social_friend_random", nullptr, nullptr, 0 }},
                {    LoadBotAction::LeaderboardTop,                                                                    { "leaderboard_top", &readStepParams<LoadBotBoardRangeParams>, nullptr, 0 }},
                { LoadBotAction::LeaderboardAround,                                                                 { "leaderboard_around", &readStepParams<LoadBotBoardRangeParams>, nullptr, 0 }},
                {  LoadBotAction::MatchmakingQueue,                                                                        { "matchmaking_queue", &readStepParams<LoadBotModeParams>, nullptr, 0 }},
                {         LoadBotAction::WaitMatch,                                                                            { "wait_match", &readStepParams<LoadBotTimeoutParams>, nullptr, 0 }},
                {       LoadBotAction::PartyCreate,                                                                                                        { "party_create", nullptr, nullptr, 0 }},
                {      LoadBotAction::LiveOpsState,                                                                                                       { "liveops_state", nullptr, nullptr, 0 }},
                {       LoadBotAction::GameConnect,                                                                                                        { "game_connect", nullptr, nullptr, 0 }},
                {    LoadBotAction::GameDisconnect,                                                                                                     { "game_disconnect", nullptr, nullptr, 0 }},
                {              LoadBotAction::Pick,                                                                                                                { "pick", nullptr, nullptr, 0 }},
                {     LoadBotAction::EconomyWallet,                                                                                                      { "economy_wallet", nullptr, nullptr, 0 }},
                {   LoadBotAction::EconomyPurchase,                                                                        { "economy_purchase", &readStepParams<LoadBotOfferParams>, nullptr, 0 }},
                {     LoadBotAction::EconomyRedeem,                                                                        { "economy_redeem", &readStepParams<LoadBotProductParams>, nullptr, 0 }},
                {   LoadBotAction::MailboxClaimAll,                                                                                                   { "mailbox_claim_all", nullptr, nullptr, 0 }},
                {             LoadBotAction::Trade,                                                                                   { "trade", &readStepParams<LoadBotTradeParams>, nullptr, 0 }},
                {       LoadBotAction::GuildCreate,                                                                                                        { "guild_create", nullptr, nullptr, 0 }},
                {      LoadBotAction::GuildDeposit,                                                                           { "guild_deposit", &readStepParams<LoadBotAssetParams>, nullptr, 0 }},
                {     LoadBotAction::GuildWithdraw,                                                                          { "guild_withdraw", &readStepParams<LoadBotAssetParams>, nullptr, 0 }},
                { LoadBotAction::LeaderboardSubmit,                                                                { "leaderboard_submit", &readStepParams<LoadBotBoardSubmitParams>, nullptr, 0 }},
            } ); // LoadBotAction 을 늘리고 줄을 잊거나 순서를 틀리면 makeKeyedEnumTable 이 컴파일을 멈춘다

            static const ActionRow& getRow( LoadBotAction action ) { return kArrAction[action]; }

            static constexpr ReadLimits kRepeatLimits = ReadLimits::depthOnly( 8 ); ///< `repeat` · `pick` 이 단계 목록을 품는 중첩 상한

            /** @brief 첫 칸 값이 그 동작이 받는 값인지 봅니다. 허용 목록이 없거나 값이 비면(기본) 참입니다. */
            static bool isAllowedText( const ActionRow& row, string_view value )
            {
                if ( row._pAllowedText == nullptr || value.empty() )
                    return true;
                for ( uint32 index = 0; index < row._allowedTextCount; ++index )
                {
                    if ( row._pAllowedText[index] == value )
                        return true;
                }
                return false;
            }

            /** @brief 단계 하나를 읽습니다. @p bWeighted 면(`pick` 의 자식) `_weight` 가 필수이고, 아니면 `_weight` 는 오류다. */
            [[nodiscard]] static expected<void> readStep( const JSONValue& value, LoadBotStep& outStep, uint32 depth, bool bWeighted );
            [[nodiscard]] static expected<void> readStepList( const JSONValue& listValue, vector<LoadBotStep>& outListStep, uint32 depth, bool bWeighted );
            /** @brief 실행기 칸(`_executor` · `_arrivalRatePerSecond` · `_gracefulStop`)을 읽습니다 — 숨은 기본값 없이 시나리오가 정한다. */
            [[nodiscard]] static expected<void> readExecutor( const LoadBotScenarioRoot& root, LoadBotScenario& inoutScenario );
        };

    } // namespace
} // namespace sw

namespace sw
{
    const utf8* toString( LoadBotAction action )
    {
        if ( action >= LoadBotAction::Count )
            return "unknown";
        return LoadBotScenarioInternal::getRow( action )._name.data();
    }

    const utf8* toString( LoadBotPacing pacing )
    {
        return LoadBotScenarioInternal::kArrPacingName[static_cast<size_t>( pacing )].data();
    }

    const utf8* toString( LoadBotExecutor executor )
    {
        return LoadBotScenarioInternal::kArrExecutorName[static_cast<size_t>( executor )].data();
    }

    expected<void> LoadBotScenarioInternal::readStepList( const JSONValue& listValue, vector<LoadBotStep>& outListStep, uint32 depth, bool bWeighted )
    {
        if ( listValue.isArray() == false || listValue.size() == 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_listStep must be a non-empty array" } );
        for ( size_t index = 0; index < listValue.size(); ++index )
        {
            const expected<void> step = readStep( listValue.at( index ), outListStep.emplace_back(), depth, bWeighted );
            if ( step.has_value() == false )
                return step;
        }
        return {};
    }

    expected<void> LoadBotScenarioInternal::readStep( const JSONValue& value, LoadBotStep& outStep, uint32 depth, bool bWeighted )
    {
        if ( kRepeatLimits.allowsDepth( depth ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "repeat and pick nest too deep" } );
        if ( value.isObject() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "step must be an object" } );
        const string actionName = value.get( "_action" ).asString();
        bool         bFound     = false;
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
        if ( value.has( "_weight" ) != bWeighted )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_weight is required on every child of pick and allowed nowhere else", actionName } );
        const bool bWeightValid = bWeighted == false || ( value.readMember( "_weight", Requirement::Optional, outStep._weight ) && outStep._weight > 0 );
        if ( bWeightValid == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_weight must be a positive integer", actionName } );

        // 칸은 동작의 구조체가 읽는다. 모르는 키 · 빠진 필수 키 · 읽지 못한 값 · 범위 밖 값은 JSONFields 가 키 이름과 함께 로그에 남긴다.
        const bool       bRepeat     = outStep._action == LoadBotAction::Repeat;
        const bool       bPick       = outStep._action == LoadBotAction::Pick;
        const ActionRow& row         = getRow( outStep._action );
        bool             bParamsRead = false;
        if ( row._pReadParams != nullptr )
            bParamsRead = row._pReadParams( value, actionName, outStep );
        else if ( bPick )
            bParamsRead = JSONFields::readProperties<LoadBotParentStepHead>( value, actionName )._bValid; // 칸 없는 동작은 머리 키만 받는다
        else
            bParamsRead = JSONFields::readProperties<LoadBotStepHead>( value, actionName )._bValid;
        if ( bParamsRead == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the action has an unknown, missing or unreadable key (the log names it)", actionName } );
        const bool bInvalidStepTiming = outStep._minDuration < Duration::zero() || outStep._maxDuration < outStep._minDuration;
        if ( bInvalidStepTiming )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the action has a negative time or _maxWait below _minWait", actionName } );
        const bool bBadText = isAllowedText( row, outStep._text ) == false;
        if ( bBadText )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the action has an unknown value", actionName }.appendDetail( " / " ).appendDetail( outStep._text ) );
        if ( bRepeat || bPick )
            return readStepList( value.get( "_listStep" ), outStep._listStep, depth + 1, bPick );
        return {};
    }

    expected<void> LoadBotScenarioInternal::readExecutor( const LoadBotScenarioRoot& root, LoadBotScenario& inoutScenario )
    {
        const optional<uint8> executor = findNameIndex( kArrExecutorName, root._executor );
        if ( executor.has_value() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_executor must be \"per_vu_iterations\" or \"constant_arrival_rate\"", root._executor } );
        inoutScenario._executor = static_cast<LoadBotExecutor>( *executor );
        const bool bArrival     = inoutScenario._executor == LoadBotExecutor::ConstantArrivalRate;
        const bool bRateGiven   = root._arrivalRatePerSecond.has_value() || root._gracefulStop.has_value();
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
        JSONDocument document;
        if ( document.parse( jsonText, "<scenario>" ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "scenario is not valid JSON", document.getLastError() } );
        const JSONValue root = document.getRoot();
        if ( root.isObject() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "scenario root must be an object" } );
        // 모르는 키 · 읽지 못한 값은 JSONFields 가 키 이름과 함께 로그에 남긴다. 적지 않은 칸은 구조체의 초기값이다.
        const PropertyReadResult<LoadBotScenarioRoot> rootRead = JSONFields::readProperties<LoadBotScenarioRoot>( root, "scenario" );
        if ( rootRead._bValid == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "scenario root has an unknown or unreadable key (the log names it)" } );
        const LoadBotScenarioRoot& head = rootRead._value;
        LoadBotScenario            scenario;
        scenario._botCount = head._load._clients;
        scenario._rampUp   = head._load._rampUp;
        scenario._duration = head._load._duration;
        scenario._seed     = head._seed;
        scenario._region   = head._region;
        // 보내기 방식은 시나리오가 정한다. 같은 수치도 닫힌 루프인지 열린 루프인지에 따라 부하 결과가 달라진다.
        const optional<uint8> pacing = LoadBotScenarioInternal::findNameIndex( LoadBotScenarioInternal::kArrPacingName, head._pacing );
        if ( pacing.has_value() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_pacing must be \"closed\" or \"open\"", head._pacing } );
        scenario._pacing              = static_cast<LoadBotPacing>( *pacing );
        const expected<void> executor = LoadBotScenarioInternal::readExecutor( head, scenario );
        if ( executor.has_value() == false )
            return unexpected( executor.error() );
        const expected<void> steps = LoadBotScenarioInternal::readStepList( root.get( "_listStep" ), scenario._listStep, 0, false );
        if ( steps.has_value() == false )
            return unexpected( steps.error() );
        return scenario;
    }
} // namespace sw

#include "LoadBotScenario.cpp.gen.inl"
