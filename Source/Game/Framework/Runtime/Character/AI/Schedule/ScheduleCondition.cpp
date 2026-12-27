#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCondition.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Gameplay/Behavior/ConditionRegistry.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct ScheduleConditionInternal
        {
            static constexpr int32 kMaxDayOfSeason = 366;
            static constexpr int32 kMaxWeek        = 53;

            /** @brief 조건 칸 읽기가 넘기는 이름입니다. 모르는 속성은 원소의 칸 구조체를 읽는 쪽이 알린다. */
            static bool acceptAnyName( const utf8* ) { return true; }

            /** @brief 날짜 범위 비교용 열쇠에서 계절 한 칸의 폭입니다(계절당 날 수는 이보다 작다). */
            static constexpr int32 kSeasonKeyStride = 1000;
            /** @brief 한 주의 날 수입니다. */
            static constexpr int32 kDaysPerWeek = 7;

            /** @brief 계절 순서에서 @p season 의 번호입니다. 모르면 비어 있습니다. */
            static optional<int32> findSeasonIndex( const vector<hashed_string>* pListSeason, const hashed_string& season )
            {
                return pListSeason != nullptr ? VectorUtil::findIndex<int32>( *pListSeason, season ) : nullopt;
            }

            /**
             * @brief 구간 목록(`5:9, 12`)을 날 목록으로 풉니다.
             * @return 뒤집혔거나 @p maxDay 를 넘는 구간이 있으면 오류를 남기고 false 입니다. 그 구간을 버리고 남은 값만 쓰면 절이 넓어지거나 사라져 조건이 늘 맞을 수 있다.
             */
            [[nodiscard]] static bool expandDayRanges( const vector<ScheduleDayRange>& listRange, int32 maxDay, ValidationContext& context, string_view ownerName, const utf8* pWhat,
                                                       vector<int32>& outListDay )
            {
                outListDay.clear();
                bool bValidList = true;
                for ( const ScheduleDayRange& range : listRange )
                {
                    const int32 last             = range._last != 0 ? range._last : range._first;
                    const bool  bInvalidDayRange = range._first < 1 || last < range._first || maxDay < last;
                    if ( bInvalidDayRange )
                    {
                        context.addError( "Schedule.DayListInvalid", "'%#' has an invalid %# range %#:%# (1 to %#)", ownerName, pWhat, range._first, last, maxDay );
                        bValidList = false;
                        continue;
                    }
                    for ( int32 day = range._first; day <= last; ++day )
                    {
                        outListDay.push_back( day );
                    }
                }
                return bValidList;
            }

            /** @brief 날짜 한계의 계절과 날이 함께 적혔는지 봅니다. 하나만 적었으면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool validateDate( const hashed_string& season, int32 day, const vector<hashed_string>& listKnownSeason, ValidationContext& context, string_view ownerName,
                                                    const utf8* pWhat )
            {
                if ( season.empty() != ( day == 0 ) )
                {
                    context.addError( "Schedule.DateInvalid", "'%#' needs both %#Season and %#Day", ownerName, pWhat, pWhat );
                    return false;
                }
                if ( season.empty() == false )
                    warnUnknownNames( { season }, listKnownSeason, "season", "Schedule.SeasonUnknown", context, ownerName );
                return true;
            }

            /** @brief 이름 표가 있으면 목록의 이름이 표에 있는지 봅니다. */
            static void warnUnknownNames( const vector<hashed_string>& listName, const vector<hashed_string>& listKnown, const utf8* pType, const utf8* pID, ValidationContext& context,
                                          string_view ownerName )
            {
                if ( listKnown.empty() )
                    return;
                for ( const hashed_string& name : listName )
                {
                    if ( VectorUtil::contains( listKnown, name ) == false )
                        SW_LOG_WRITE( sw::LogLevel::Warning, pID, "%#: '%#' has an unknown %# '%#'", context.getSourceLabel(), ownerName, pType, name.c_str() );
                }
            }

            /** @brief @p listText 의 조각들입니다(글 · 이름). @p listText 를 더 바꾸지 않을 때만 씁니다. */
            template <typename TText>
            static vector<string_view> getViews( const vector<TText>& listText )
            {
                vector<string_view> listView;
                listView.reserve( listText.size() );
                for ( const TText& text : listText )
                {
                    if constexpr ( std::is_same_v<TText, hashed_string> )
                        listView.push_back( text.view() );
                    else
                        listView.push_back( text );
                }
                return listView;
            }

            static vector<string> numbersToText( const vector<int32>& listValue )
            {
                vector<string> listText;
                listText.reserve( listValue.size() );
                for ( const int32 value : listValue )
                {
                    StringBuilder<constant::buffer::kMax16> number;
                    number.appendFormat( "%#", value );
                    listText.emplace_back( number.view() );
                }
                return listText;
            }

            /** @brief 문맥의 달력 이름 칸 @p Field 가 목록에 있으면 참입니다(`weekday` · `season` · `weather`). */
            template <hashed_string ScheduleConditionContext::* Field>
            static bool readCalendarName( const GameplayContext& context, const ConditionNameListParams& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listName, pSchedule->*Field );
            }

            static bool readPhase( const GameplayContext& context, const ScheduleDayPhaseParams& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listPhase, pSchedule->_phase );
            }

            static bool readDayOfSeason( const GameplayContext& context, const ScheduleNumberListParams& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listValue, pSchedule->_dayOfSeason );
            }

            static bool readWeek( const GameplayContext& context, const ScheduleNumberListParams& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listValue, ( pSchedule->_dayOfSeason - 1 ) / kDaysPerWeek + 1 );
            }

            static float64 readAffinity( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr ? static_cast<float64>( pSchedule->_affinity ) : 0.0;
            }

            static bool readDate( const GameplayContext& context, const ScheduleDateParams& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                if ( pSchedule == nullptr )
                    return false;
                // 날짜를 (계절 번호, 날) 열쇠로 바꿔 비교한다. 계절 순서를 모르면(문맥에 없으면) 거짓이다.
                const optional<int32> currentSeason = findSeasonIndex( pSchedule->_pSeasonOrder, pSchedule->_season );
                const optional<int32> fromSeason    = args._fromDay > 0 ? findSeasonIndex( pSchedule->_pSeasonOrder, args._fromSeason ) : optional<int32>{ 0 }; // 날이 없으면 쓰지 않는 칸이다
                const optional<int32> toSeason      = args._toDay > 0 ? findSeasonIndex( pSchedule->_pSeasonOrder, args._toSeason ) : optional<int32>{ 0 };
                const bool            bSeasonsKnown = currentSeason.has_value() && fromSeason.has_value() && toSeason.has_value();
                if ( bSeasonsKnown == false )
                    return false;
                const int32 current = *currentSeason * kSeasonKeyStride + pSchedule->_dayOfSeason;
                const int32 from    = *fromSeason * kSeasonKeyStride + args._fromDay;
                const int32 to      = *toSeason * kSeasonKeyStride + args._toDay;
                if ( args._fromDay > 0 && args._toDay > 0 )
                    return from <= to ? ( from <= current && current <= to ) : ( from <= current || current <= to );
                return args._fromDay > 0 ? from <= current : current <= to;
            }

            static void mark( ScheduleConditionResult& inoutResult, ScheduleConditionClause clause, bool bPassed )
            {
                const uint16 bit         = EnumUtil::bit<uint16>( clause );
                inoutResult._checkedMask = static_cast<uint16>( inoutResult._checkedMask | bit );
                if ( bPassed == false )
                    inoutResult._failedMask = static_cast<uint16>( inoutResult._failedMask | bit );
            }
        };
    } // namespace

    const utf8* toString( ScheduleConditionClause clause )
    {
        switch ( clause )
        {
            case ScheduleConditionClause::Weekday:
                return "days";
            case ScheduleConditionClause::DayOfSeason:
                return "daysOfSeason";
            case ScheduleConditionClause::Season:
                return "seasons";
            case ScheduleConditionClause::Weather:
                return "weathers";
            case ScheduleConditionClause::Phase:
                return "phases";
            case ScheduleConditionClause::Flags:
                return "flags";
            case ScheduleConditionClause::Tags:
                return "tags";
            case ScheduleConditionClause::Chance:
                return "chance";
            case ScheduleConditionClause::Week:
                return "weeks";
            case ScheduleConditionClause::DateRange:
                return "fromSeason/toSeason";
            case ScheduleConditionClause::Affinity:
                return "minAffinity/maxAffinity";
            case ScheduleConditionClause::Count:
                return "count";
        }
        return "unknown";
    }

    bool ScheduleCondition::load( const XMLNode& node, const ScheduleConditionSchema& conditionSchema, ValidationContext& context, string_view ownerName )
    {
        using Internal = ScheduleConditionInternal;
        _listClause.clear();
        // 이 함수의 판정은 문맥에 적고 끝에서 낸다.
        const auto [params, bParamsRead] = XMLFields::readProperties<ScheduleConditionParams>( node, context, &Internal::acceptAnyName );
        bool bValid                      = bParamsRead;
        Internal::warnUnknownNames( params._listDay, conditionSchema._listWeekday, "day", "Schedule.DayUnknown", context, ownerName );
        Internal::warnUnknownNames( params._listSeason, conditionSchema._listSeason, "season", "Schedule.SeasonUnknown", context, ownerName );
        Internal::warnUnknownNames( params._listWeather, conditionSchema._listWeather, "weather", "Schedule.WeatherUnknown", context, ownerName );

        // 계절의 날은 1 부터 366 까지, 주는 1 부터 53 까지다.
        vector<int32> listDayOfSeason;
        vector<int32> listWeek;
        bValid = Internal::expandDayRanges( params._listDayOfSeason, ScheduleConditionInternal::kMaxDayOfSeason, context, ownerName, "daysOfSeason", listDayOfSeason ) && bValid;
        bValid = Internal::expandDayRanges( params._listWeek, ScheduleConditionInternal::kMaxWeek, context, ownerName, "weeks", listWeek ) && bValid;

        // 계절을 넘나드는 날짜 범위. 둘 다 적으면 시작이 끝보다 늦을 때 해를 넘는 범위다(Winter 20 ~ Spring 5).
        bValid = Internal::validateDate( params._fromSeason, params._fromDay, conditionSchema._listSeason, context, ownerName, "from" ) && bValid;
        bValid = Internal::validateDate( params._toSeason, params._toDay, conditionSchema._listSeason, context, ownerName, "to" ) && bValid;

        // 호감도(관계 단계) 범위 — 한쪽만 적어도 된다. 적지 않은 쪽은 제한이 없다.
        const optional<int32>& minAffinity = params._minAffinity;
        const optional<int32>& maxAffinity = params._maxAffinity;
        const bool             bBothSet    = minAffinity.has_value() && maxAffinity.has_value();
        if ( bBothSet && *minAffinity > *maxAffinity )
        {
            context.addError( "Schedule.AffinityRangeEmpty", "'%#' has minAffinity %# above maxAffinity %# - it can never match", ownerName, *minAffinity, *maxAffinity );
            bValid = false;
        }

        // 속성은 공통 조건 · 동작의 줄임말이다. 값을 칸에 토큰 그대로 읽고 식 글로 잇지 않는다(이으면 잘리고 값의 `)` · `&&` 가 식을 바꾼다).
        const auto appendCall = [&]( ScheduleConditionClauseExpr& inoutEntry, const utf8* pName, const vector<string_view>& listArgument, bool bNegate )
        {
            const expected<void> appended = inoutEntry._expr.appendCall( pName, listArgument, bNegate );
            if ( appended.has_value() )
                return;
            context.addError( "Schedule.ConditionInvalid", "'%#' has an invalid %# condition: %#", ownerName, toString( inoutEntry._clause ), appended.error() );
            bValid = false;
        };
        const auto addCall = [&]( ScheduleConditionClause clause, const utf8* pName, const vector<string_view>& listArgument )
        {
            if ( listArgument.empty() )
                return;
            ScheduleConditionClauseExpr entry;
            entry._clause = clause;
            appendCall( entry, pName, listArgument, false );
            if ( entry._expr.isEmpty() == false )
                _listClause.push_back( std::move( entry ) );
        };
        addCall( ScheduleConditionClause::Weekday, "weekday", Internal::getViews( params._listDay ) );
        const vector<string> listDayOfSeasonText = Internal::numbersToText( listDayOfSeason );
        addCall( ScheduleConditionClause::DayOfSeason, "dayOfSeason", Internal::getViews( listDayOfSeasonText ) );
        const vector<string> listWeekText = Internal::numbersToText( listWeek );
        addCall( ScheduleConditionClause::Week, "week", Internal::getViews( listWeekText ) );
        vector<string> listDateArgument;
        const auto     addDateBound = [&]( const utf8* pSeasonField, const hashed_string& season, const utf8* pDayField, int32 day )
        {
            if ( day <= 0 )
                return;
            string seasonText( pSeasonField );
            seasonText += '=';
            seasonText += season.c_str();
            listDateArgument.push_back( std::move( seasonText ) );
            StringBuilder<constant::buffer::kMax32> dayText;
            dayText.appendFormat( "%#=%#", pDayField, day );
            listDateArgument.emplace_back( dayText.view() );
        };
        addDateBound( "fromSeason", params._fromSeason, "fromDay", params._fromDay );
        addDateBound( "toSeason", params._toSeason, "toDay", params._toDay );
        addCall( ScheduleConditionClause::DateRange, "date", Internal::getViews( listDateArgument ) );
        // 두 한계는 절 하나의 두 식이다. 같은 절의 식은 모두 참이어야 그 절이 통과한다(`mark` 가 실패 비트를 모은다).
        const auto addAffinityBound = [&]( const optional<int32>& bound, CompareOp op )
        {
            if ( bound.has_value() == false )
                return;
            ScheduleConditionClauseExpr entry;
            entry._clause = ScheduleConditionClause::Affinity;
            appendCall( entry, "affinity", {}, false );
            if ( entry._expr.isEmpty() )
                return;
            entry._expr.appendCompare( op, static_cast<float64>( *bound ) );
            _listClause.push_back( std::move( entry ) );
        };
        addAffinityBound( minAffinity, CompareOp::GreaterEqual );
        addAffinityBound( maxAffinity, CompareOp::LessEqual );
        addCall( ScheduleConditionClause::Season, "season", Internal::getViews( params._listSeason ) );
        addCall( ScheduleConditionClause::Weather, "weather", Internal::getViews( params._listWeather ) );
        vector<string_view> listPhaseName;
        listPhaseName.reserve( params._listPhase.size() );
        for ( const DayPhase phase : params._listPhase )
        {
            listPhaseName.push_back( getEnumName( phase ) );
        }
        addCall( ScheduleConditionClause::Phase, "phase", listPhaseName );

        // `flags` 만 데이터가 적은 식 그대로다. 팩의 플래그 표에 선언한 플래그만 읽는다.
        const string_view flags = params._flags;
        if ( StringUtil::trim( flags ).empty() == false )
        {
            ScheduleConditionClauseExpr entry;
            entry._clause = ScheduleConditionClause::Flags;
            if ( ConditionExpr::compile( flags, context.getSourceLabel(), entry._expr, GameFlags::makeNameResolver() ) )
            {
                _listClause.push_back( std::move( entry ) );
            }
            else
            {
                context.addError( "Schedule.FlagsInvalid", "'%#' has an invalid flags expression '%#'", ownerName, flags );
                bValid = false;
            }
        }

        ScheduleConditionClauseExpr tags;
        tags._clause = ScheduleConditionClause::Tags;
        for ( const string& token : params._listTag )
        {
            appendCall( tags, "tag", { token }, false );
        }
        for ( const string& token : params._listNotTag )
        {
            appendCall( tags, "tag", { token }, true );
        }
        if ( tags._expr.isEmpty() == false )
            _listClause.push_back( std::move( tags ) );

        if ( params._chance < 1.0f )
        {
            StringBuilder<constant::buffer::kMax32> chanceText;
            chanceText.appendFormat( "%#", params._chance );
            addCall( ScheduleConditionClause::Chance, "chance", { chanceText.view() } );
        }
        return bValid;
    }

    void ScheduleConditionContext::fillFromClock( const WorldClock& clock )
    {
        fillFromDay( clock.getSettings(), clock.getDay() );
        _phase = clock.getDayPhase();
    }

    void ScheduleConditionContext::fillFromDay( const WorldClockRules& rules, int32 day )
    {
        const int32 seasonCount = static_cast<int32>( rules._listSeason.size() );
        _day                    = day;
        _dayOfSeason            = day % rules._daysPerSeason + 1;
        _season                 = seasonCount != 0 ? rules._listSeason[static_cast<size_t>( ( day / rules._daysPerSeason ) % seasonCount )] : hashed_string{};
        _pSeasonOrder           = &rules._listSeason;
    }

    void ScheduleConditionContext::fillGameplayContext( GameplayContext& outContext ) const
    {
        outContext.set<GameFlagsContextKey>( _pFlags );
        outContext.set<SubjectTagsSlot>( _pNPCTags );
        outContext.set<WorldTagsSlot>( _pWorldTags );
        outContext.set<ScheduleConditionSlot>( this );
        outContext.setSeed( GameConditions::makeSeed( _day, static_cast<int32>( _chanceKey ) ) );
    }

    ScheduleConditionResult ScheduleCondition::evaluate( const ScheduleConditionContext& context ) const
    {
        using Internal = ScheduleConditionInternal;
        ScheduleConditionResult result;
        if ( _listClause.empty() )
            return result;
        GameplayContext world;
        context.fillGameplayContext( world );
        for ( const ScheduleConditionClauseExpr& entry : _listClause )
        {
            // 플래그를 받지 못한 문맥에서 플래그 절은 "모름" 이라 거짓이다(`!x` 도 참으로 보지 않는다).
            const bool bKnown = entry._clause != ScheduleConditionClause::Flags || context._pFlags != nullptr;
            Internal::mark( result, entry._clause, bKnown && entry._expr.evaluate( world ) );
        }
        return result;
    }

    SW_CONDITION( weekday, ConditionNameListParams, &ScheduleConditionInternal::readCalendarName<&ScheduleConditionContext::_weekday> );
    SW_CONDITION( season, ConditionNameListParams, &ScheduleConditionInternal::readCalendarName<&ScheduleConditionContext::_season> );
    SW_CONDITION( weather, ConditionNameListParams, &ScheduleConditionInternal::readCalendarName<&ScheduleConditionContext::_weather> );
    SW_CONDITION( phase, ScheduleDayPhaseParams, &ScheduleConditionInternal::readPhase );
    SW_CONDITION( dayOfSeason, ScheduleNumberListParams, &ScheduleConditionInternal::readDayOfSeason );
    SW_CONDITION( week, ScheduleNumberListParams, &ScheduleConditionInternal::readWeek );
    SW_CONDITION( date, ScheduleDateParams, &ScheduleConditionInternal::readDate );
    SW_CONDITION( affinity, EmptyParams, &ScheduleConditionInternal::readAffinity );
} // namespace sw
