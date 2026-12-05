#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCondition.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Behavior/ConditionRegistry.h"
#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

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
            static constexpr const utf8* kArrConditionAttribute[] = { "days", "daysOfSeason", "weeks", "from", "to", "seasons", "weathers",
                                                                      "phases", "flags", "tags", "minAffinity", "maxAffinity", "notTags", "chance" };
            /** @brief 날짜 범위 비교용 열쇠에서 계절 한 칸의 폭입니다(계절당 날 수는 이보다 작다). */
            static constexpr int32 kSeasonKeyStride = 1000;
            /** @brief 한 주의 날 수입니다. */
            static constexpr int32 kDaysPerWeek = 7;

            /** @brief 계절 순서에서 @p season 의 번호입니다. 모르면 비어 있습니다. */
            static optional<int32> findSeasonIndex( const vector<hashed_string>* pListSeason, const hashed_string& season )
            {
                if ( pListSeason == nullptr )
                    return nullopt;
                for ( size_t index = 0; index < pListSeason->size(); ++index )
                {
                    if ( ( *pListSeason )[index] == season )
                        return static_cast<int32>( index );
                }
                return nullopt;
            }

            /** @brief "5-9, 12" 를 계절의 날 목록으로 읽습니다. 범위(`a-b`)는 풀어 넣습니다. */
            static void parseDayList( string_view text, vector<int32>& outListDay, int32 maxDay, ValidationContext& context, string_view ownerName, const utf8* pWhat )
            {
                outListDay.clear();
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    const size_t dashPosition = token.find( '-' );
                    int32        first{ 0 };
                    int32        last{ 0 };
                    bool         bValid{ false };
                    if ( dashPosition != string_view::npos )
                    {
                        bValid = StringUtil::parseInt( token.substr( 0, dashPosition ), first ) && StringUtil::parseInt( token.substr( dashPosition + 1 ), last );
                    }
                    else
                    {
                        bValid = StringUtil::parseInt( token, first );
                        last   = first;
                    }
                    const bool bInvalidDayRange = bValid == false || first < 1 || last < first || maxDay < last;
                    if ( bInvalidDayRange )
                    {
                        context.addWarning( "Schedule.DayListInvalid", "'%#' has an invalid %# '%#'", ownerName, pWhat, token );
                        return;
                    }
                    for ( int32 day = first; day <= last; ++day )
                    {
                        outListDay.push_back( day );
                    }
                } );
            }

            /** @brief "Spring 20" 를 읽습니다. 비어 있으면 true 이고 날은 0 입니다(한계 없음). */
            [[nodiscard]] static bool parseDate( string_view text, const vector<hashed_string>& listKnownSeason, hashed_string& outSeason, int32& outDay, ValidationContext& context,
                                                 string_view ownerName, const utf8* pWhat )
            {
                outSeason = hashed_string{};
                outDay    = 0;
                if ( StringUtil::trim( text ).empty() )
                    return true;
                string_view seasonName;
                string_view dayText;
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    if ( seasonName.empty() )
                        seasonName = token;
                    else if ( dayText.empty() )
                        dayText = token;
                } );
                int32      day{ 0 };
                const bool bInvalidSeasonDate = seasonName.empty() || StringUtil::parseInt( dayText, day ) == false || day < 1;
                if ( bInvalidSeasonDate )
                {
                    context.addWarning( "Schedule.DateInvalid", "'%#' has an invalid %# date '%#' (expected \"Season day\")", ownerName, pWhat, text );
                    return false;
                }
                outSeason = hashed_string( seasonName );
                outDay    = day;
                warnUnknownNames( { outSeason }, listKnownSeason, "season", "Schedule.SeasonUnknown", context, ownerName );
                return true;
            }

            /** @brief 이름 표가 있으면 목록의 이름이 표에 있는지 봅니다. */
            static void warnUnknownNames( const vector<hashed_string>& listName, const vector<hashed_string>& listKnown, const utf8* pKind, const utf8* pID, ValidationContext& context,
                                          string_view ownerName )
            {
                if ( listKnown.empty() )
                    return;
                for ( const hashed_string& name : listName )
                {
                    if ( VectorUtil::contains( listKnown, name ) == false )
                        SW_LOG_WRITE( sw::LogLevel::Warning, pID, "%#: '%#' has an unknown %# '%#'", context.getSourceLabel(), ownerName, pKind, name.c_str() );
                }
            }

            /** @brief @p listText 의 조각들입니다. @p listText 를 더 바꾸지 않을 때만 씁니다. */
            static vector<string_view> getViews( const vector<string>& listText )
            {
                vector<string_view> listView;
                listView.reserve( listText.size() );
                for ( const string& text : listText )
                {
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

            static bool readWeekday( const GameplayContext& context, const ConditionNameListArgs& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listName, pSchedule->_weekday );
            }

            static bool readSeason( const GameplayContext& context, const ConditionNameListArgs& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listName, pSchedule->_season );
            }

            static bool readWeather( const GameplayContext& context, const ConditionNameListArgs& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listName, pSchedule->_weather );
            }

            static bool readPhase( const GameplayContext& context, const ScheduleDayPhaseArgs& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listPhase, pSchedule->_phase );
            }

            static bool readDayOfSeason( const GameplayContext& context, const ScheduleNumberListArgs& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listValue, pSchedule->_dayOfSeason );
            }

            static bool readWeek( const GameplayContext& context, const ScheduleNumberListArgs& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr && VectorUtil::contains( args._listValue, ( pSchedule->_dayOfSeason - 1 ) / kDaysPerWeek + 1 );
            }

            static float64 readAffinity( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                return pSchedule != nullptr ? static_cast<float64>( pSchedule->_affinity ) : 0.0;
            }

            static bool readDate( const GameplayContext& context, const ScheduleDateArgs& args )
            {
                const ScheduleConditionContext* pSchedule = context.find<ScheduleConditionSlot>();
                if ( pSchedule == nullptr )
                    return false;
                // 날짜를 (계절 번호, 날) 열쇠로 바꿔 비교한다. 계절 순서를 모르면(문맥에 없으면) 거짓이다.
                const optional<int32> currentSeason = findSeasonIndex( pSchedule->_pSeasonOrder, pSchedule->_season );
                const optional<int32> fromSeason    = args._fromDay > 0 ? findSeasonIndex( pSchedule->_pSeasonOrder, args._fromSeason ) : optional<int32>{ 0 }; // 날이 없으면 쓰지 않는 칸이다
                const optional<int32> toSeason      = args._toDay > 0 ? findSeasonIndex( pSchedule->_pSeasonOrder, args._toSeason ) : optional<int32>{ 0 };
                if ( currentSeason.has_value() == false || fromSeason.has_value() == false || toSeason.has_value() == false )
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
} // namespace sw

namespace sw
{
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
                return "from/to";
            case ScheduleConditionClause::Affinity:
                return "minAffinity/maxAffinity";
            case ScheduleConditionClause::Count:
                return "count";
        }
        return "unknown";
    }

    bool ScheduleCondition::isConditionAttribute( const utf8* pName )
    {
        return XMLNode::isKnownName( pName, ScheduleConditionInternal::kArrConditionAttribute );
    }

    uint8 ScheduleCondition::parsePhaseMask( string_view text, ValidationContext& context, string_view ownerName )
    {
        uint8 mask = 0;
        StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
        {
            const hashed_string name( token );
            bool                bFound = false;
            for ( uint32 phaseIndex = 0; phaseIndex <= static_cast<uint32>( DayPhase::Dusk ); ++phaseIndex )
            {
                const DayPhase phase = static_cast<DayPhase>( phaseIndex );
                if ( name == hashed_string( getEnumName( phase ) ) )
                {
                    mask   = static_cast<uint8>( mask | ( 1u << phaseIndex ) );
                    bFound = true;
                }
            }
            if ( bFound == false )
                context.addWarning( "ScheduleCondition.UnknownPhase", "'%#' has an unknown phase '%#'", ownerName, token );
        } );
        return mask;
    }

    bool ScheduleCondition::load( const XMLNode& node, const ScheduleConditionSchema& conditionSchema, ValidationContext& context, string_view ownerName )
    {
        using Internal = ScheduleConditionInternal;
        _listClause.clear();
        vector<hashed_string> listWeekday;
        vector<hashed_string> listSeason;
        vector<hashed_string> listWeather;
        // 이 함수의 판정은 문맥에 적고 끝에서 낸다.
        XMLReadUtil::parseNameList( node.getAttributeText( "days" ), context, listWeekday );
        XMLReadUtil::parseNameList( node.getAttributeText( "seasons" ), context, listSeason );
        XMLReadUtil::parseNameList( node.getAttributeText( "weathers" ), context, listWeather );
        Internal::warnUnknownNames( listWeekday, conditionSchema._listWeekday, "day", "Schedule.DayUnknown", context, ownerName );
        Internal::warnUnknownNames( listSeason, conditionSchema._listSeason, "season", "Schedule.SeasonUnknown", context, ownerName );
        Internal::warnUnknownNames( listWeather, conditionSchema._listWeather, "weather", "Schedule.WeatherUnknown", context, ownerName );

        // 계절의 날은 1 부터 366 까지(`a-b` 범위 가능). 주는 1 부터 53 까지.
        vector<int32> listDayOfSeason;
        vector<int32> listWeek;
        Internal::parseDayList( node.getAttributeText( "daysOfSeason" ), listDayOfSeason, 366, context, ownerName, "day of season" );
        Internal::parseDayList( node.getAttributeText( "weeks" ), listWeek, 53, context, ownerName, "week" );

        // 계절을 넘나드는 날짜 범위. 둘 다 적으면 `from` 이 `to` 보다 늦을 때 해를 넘는 범위다(Winter 20 ~ Spring 5).
        hashed_string fromSeason;
        hashed_string toSeason;
        int32         fromDay = 0;
        int32         toDay   = 0;
        if ( Internal::parseDate( node.getAttributeText( "from" ), conditionSchema._listSeason, fromSeason, fromDay, context, ownerName, "from" ) == false )
            fromDay = 0;
        if ( Internal::parseDate( node.getAttributeText( "to" ), conditionSchema._listSeason, toSeason, toDay, context, ownerName, "to" ) == false )
            toDay = 0;

        // 호감도(관계 단계) 범위 — 한쪽만 적어도 된다. 적지 않은 쪽은 제한이 없다.
        bool            bValid = true;
        optional<int32> minAffinity;
        optional<int32> maxAffinity;
        float32         chance = 1.0f; // 적지 않으면 늘 맞는다
        bValid                 = node.readAttribute( "minAffinity", Requirement::Optional, minAffinity, context ) && bValid;
        bValid                 = node.readAttribute( "maxAffinity", Requirement::Optional, maxAffinity, context ) && bValid;
        bValid                 = node.readAttributeInRange( "chance", Requirement::Optional, 0.0f, 1.0f, chance, context ) && bValid;
        if ( minAffinity.has_value() && maxAffinity.has_value() && *minAffinity > *maxAffinity )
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
            context.addError( "Schedule.ConditionInvalid", "'%#' has an invalid %# condition: %# (%#)", ownerName, toString( inoutEntry._clause ), appended.error().message(),
                              appended.error().detail() );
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
        addCall( ScheduleConditionClause::Weekday, "weekday", StringUtil::split( node.getAttributeText( "days" ), XMLReadUtil::kListSeparators, StringUtil::kSplitDropEmpty ) );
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
            string dayText( pDayField );
            dayText += '=';
            dayText += Internal::numbersToText( { day } ).front();
            listDateArgument.push_back( std::move( dayText ) );
        };
        addDateBound( "fromSeason", fromSeason, "fromDay", fromDay );
        addDateBound( "toSeason", toSeason, "toDay", toDay );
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
        addCall( ScheduleConditionClause::Season, "season", StringUtil::split( node.getAttributeText( "seasons" ), XMLReadUtil::kListSeparators, StringUtil::kSplitDropEmpty ) );
        addCall( ScheduleConditionClause::Weather, "weather", StringUtil::split( node.getAttributeText( "weathers" ), XMLReadUtil::kListSeparators, StringUtil::kSplitDropEmpty ) );
        const uint8         phaseMask = parsePhaseMask( node.getAttributeText( "phases" ), context, ownerName );
        vector<string_view> listPhaseName;
        for ( uint32 phaseIndex = 0; phaseIndex <= static_cast<uint32>( DayPhase::Dusk ); ++phaseIndex )
        {
            if ( ( phaseMask & ( 1u << phaseIndex ) ) != 0 )
                listPhaseName.push_back( getEnumName( static_cast<DayPhase>( phaseIndex ) ) );
        }
        addCall( ScheduleConditionClause::Phase, "phase", listPhaseName );

        // `flags` 만 데이터가 적은 식 그대로다. 그냥 이름은 이름 표(`<Calendar flags="…">`)에 선언한 플래그만 읽는다.
        const string_view flags = node.getAttributeText( "flags" );
        if ( StringUtil::trim( flags ).empty() == false )
        {
            ScheduleConditionClauseExpr entry;
            entry._clause = ScheduleConditionClause::Flags;
            if ( ConditionExpr::compile( flags, context.getSourceLabel(), entry._expr, GameFlags::makeNameResolver( conditionSchema._listFlag ) ) )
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
        for ( const string_view token : StringUtil::split( node.getAttributeText( "tags" ), XMLReadUtil::kListSeparators, StringUtil::kSplitDropEmpty ) )
        {
            appendCall( tags, "tag", { token }, false );
        }
        for ( const string_view token : StringUtil::split( node.getAttributeText( "notTags" ), XMLReadUtil::kListSeparators, StringUtil::kSplitDropEmpty ) )
        {
            appendCall( tags, "tag", { token }, true );
        }
        if ( tags._expr.isEmpty() == false )
            _listClause.push_back( std::move( tags ) );

        if ( chance < 1.0f )
            addCall( ScheduleConditionClause::Chance, "chance", { StringUtil::trim( node.getAttributeText( "chance" ) ) } );
        return bValid;
    }

    void ScheduleConditionContext::fillGameplayContext( GameplayContext& outContext ) const
    {
        outContext.set<GameFlagsSlot>( _pFlags );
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

    SW_CONDITION( weekday, ConditionNameListArgs, &ScheduleConditionInternal::readWeekday );
    SW_CONDITION( season, ConditionNameListArgs, &ScheduleConditionInternal::readSeason );
    SW_CONDITION( weather, ConditionNameListArgs, &ScheduleConditionInternal::readWeather );
    SW_CONDITION( phase, ScheduleDayPhaseArgs, &ScheduleConditionInternal::readPhase );
    SW_CONDITION( dayOfSeason, ScheduleNumberListArgs, &ScheduleConditionInternal::readDayOfSeason );
    SW_CONDITION( week, ScheduleNumberListArgs, &ScheduleConditionInternal::readWeek );
    SW_CONDITION( date, ScheduleDateArgs, &ScheduleConditionInternal::readDate );
    SW_CONDITION( affinity, EmptyParams, &ScheduleConditionInternal::readAffinity );
} // namespace sw
