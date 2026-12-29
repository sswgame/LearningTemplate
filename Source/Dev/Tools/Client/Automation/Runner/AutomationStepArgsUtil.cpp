#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"

#include "Core/Container/pair.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"

namespace sw
{
    namespace
    {
        struct AutomationStepArgsUtilInternal
        {
            /** @brief 단계 속성 @p name 의 값 @p value 가 틀렸다는 오류입니다(대상이 `이름=값` 꼴이다). */
            static Error makeBadAttribute( const utf8* pReason, string_view name, string_view value ) { return Error{ Error::Type::InvalidArgument, pReason, name }.appendDetail( "=" ).appendDetail( value ); }
            /** @brief 적은 비교 값의 글입니다. 적지 않았으면 nullptr 입니다. */
            static const string* findOperand( const optional<string>& operand ) { return operand.has_value() ? &*operand : nullptr; }
            /** @brief 적은 경로 칸(`isAsset`)의 글입니다. 적지 않았으면 nullptr 입니다. */
            static const string* findOperand( const DataPath& operand ) { return operand.isSet() ? &operand.get() : nullptr; }

            /** @brief 적은 수를 float32 로 반올림한 값과 같은지입니다. float32 칸을 넓혀 낸 값은 적은 수와 끝자리가 다르다(1.2f = 1.2000000476…). */
            static bool isRoundedEqual( float64 value, float64 expected ) { return value == static_cast<float64>( static_cast<float32>( expected ) ); }
            static bool matchesEquals( const AutomationStepArgsUtil::NumberComparison& comparison, float64 value )
            {
                return value == comparison._expected || isRoundedEqual( value, comparison._expected );
            }
            static bool matchesNear( const AutomationStepArgsUtil::NumberComparison& comparison, float64 value )
            {
                return MathUtil::abs( value - comparison._expected ) <= static_cast<float64>( comparison._tolerance );
            }
            static bool matchesAtLeast( const AutomationStepArgsUtil::NumberComparison& comparison, float64 value )
            {
                return value >= comparison._expected || isRoundedEqual( value, comparison._expected );
            }
            static bool matchesAtMost( const AutomationStepArgsUtil::NumberComparison& comparison, float64 value )
            {
                return value <= comparison._expected || isRoundedEqual( value, comparison._expected );
            }

            // 아래 표들은 `WatchRule` 차례다 — 열거자와 같은 목록에서 나온다.
            /** @brief 값을 글 그대로 견주는 비교인지입니다. */
            static constexpr bool kArrTextComparison[] = {
#define SW_AUTOMATION_WATCH_RULE_TEXT( id, name, Type, bText, numberRule, numberMatch, validator, comparer, propertyArguments ) bText,
                SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_TEXT )
#undef SW_AUTOMATION_WATCH_RULE_TEXT
            };
            /** @brief 수 비교(`NumberComparison`)의 실패 글 머리입니다. 수 비교가 아닌 종류는 nullptr 이다. */
            static constexpr const utf8* kArrNumberRulePrefix[] = {
#define SW_AUTOMATION_WATCH_RULE_NUMBER( id, name, Type, bText, numberRule, numberMatch, validator, comparer, propertyArguments ) numberRule,
                SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_NUMBER )
#undef SW_AUTOMATION_WATCH_RULE_NUMBER
            };
            /** @brief 수 비교의 맞음 판정입니다. 수 비교가 아닌 종류는 nullptr 이다. */
            static constexpr bool ( *kNumberMatchers[] )( const AutomationStepArgsUtil::NumberComparison&, float64 ) = {
#define SW_AUTOMATION_WATCH_RULE_MATCH( id, name, Type, bText, numberRule, numberMatch, validator, comparer, propertyArguments ) numberMatch,
                SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_MATCH )
#undef SW_AUTOMATION_WATCH_RULE_MATCH
            };
        };
    } // namespace

    expected<bool> AutomationStepArgsUtil::matchesIncrease( const AutomationExpectParams& params, float64 value, const string* pStoredText )
    {
        float64 remembered = 0.0;
        if ( pStoredText == nullptr || StringUtil::parseDouble( string_view{ *pStoredText }, remembered ) == false )
            return unexpected( Error{ Error::Type::NotFound, "no number was stored under increaseFrom (add <Store as=\"<name>\"> on a number watch before this step)" } );
        float32 increase = 0.0f;
        if ( params._increaseBy.has_value() == false || StringUtil::parseFloat( string_view{ *params._increaseBy }, increase ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "increaseBy needs a number" } );
        return value - remembered >= static_cast<float64>( increase );
    }

    expected<AutomationStepArgsUtil::WatchComparison> AutomationStepArgsUtil::findWatchComparison( const AutomationExpectParams& params )
    {
        using Internal = AutomationStepArgsUtilInternal;
        // `WatchRule` 차례 — 열거자와 같은 목록에서 나온다
        const string* const arrOperand[] = {
#define SW_AUTOMATION_WATCH_RULE_OPERAND( id, name, Type, bText, numberRule, numberMatch, validator, comparer, propertyArguments ) Internal::findOperand( params._##name ),
            SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_OPERAND )
#undef SW_AUTOMATION_WATCH_RULE_OPERAND
        };
        WatchComparison comparison;
        uint32          count = 0;
        for ( size_t index = 0; index < SW_COUNT_OF( arrOperand ); ++index )
        {
            if ( arrOperand[index] == nullptr )
                continue;
            comparison._pOperand = arrOperand[index];
            comparison._rule     = static_cast<WatchRule>( index );
            ++count;
        }
        if ( count != 1 )
            return unexpected( Error{ Error::Type::InvalidArgument, "needs exactly one of", StringUtil::join( kArrWatchRuleAttribute, " · " ) } );
        return comparison;
    }

    bool AutomationStepArgsUtil::isTextComparison( const WatchRule rule )
    {
        return AutomationStepArgsUtilInternal::kArrTextComparison[static_cast<size_t>( rule )];
    }

    expected<AutomationStepArgsUtil::NumberComparison> AutomationStepArgsUtil::parseNumberComparison( const AutomationExpectParams& params, float32 nearTolerance )
    {
        const expected<WatchComparison> found = findWatchComparison( params );
        if ( found.has_value() == false )
            return unexpected( found.error() );
        if ( AutomationStepArgsUtilInternal::kArrNumberRulePrefix[static_cast<size_t>( found->_rule )] == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "is not a number comparison", kArrWatchRuleAttribute[static_cast<size_t>( found->_rule )] } );
        NumberComparison comparison;
        comparison._tolerance = params._tolerance.value_or( nearTolerance );
        comparison._rule      = found->_rule;
        comparison._text      = *found->_pOperand;
        if ( StringUtil::parseDouble( string_view{ comparison._text }, comparison._expected ) == false )
            return unexpected( AutomationStepArgsUtilInternal::makeBadAttribute( "must be a number", kArrWatchRuleAttribute[static_cast<size_t>( found->_rule )], comparison._text ) );
        return comparison;
    }

    void AutomationStepArgsUtil::writeNumberRule( const NumberComparison& comparison, string& outRule )
    {
        StringBuilder<constant::buffer::kMax256> rule;
        rule.appendFormat( "%# %#", AutomationStepArgsUtilInternal::kArrNumberRulePrefix[static_cast<size_t>( comparison._rule )], comparison._text );
        outRule = rule.toString();
    }

    bool AutomationStepArgsUtil::matchesNumber( const NumberComparison& comparison, float64 value )
    {
        const auto pMatch = AutomationStepArgsUtilInternal::kNumberMatchers[static_cast<size_t>( comparison._rule )];
        return pMatch != nullptr && pMatch( comparison, value ); // nullptr 은 수 비교가 아니다(parseNumberComparison 이 거른다)
    }

    AutomationStepArgsUtil::WaitTimeoutParams AutomationStepArgsUtil::resolveWaitTimeout( const AutomationWaitUntilParams& params )
    {
        WaitTimeoutParams args;
        args._timeoutFrames = params._timeoutFrames.value_or( args._timeoutFrames );
        args._bSeconds      = params._timeout.has_value();
        args._gameTimeout   = params._timeout.value_or( Duration{} );
        args._bWallSeconds  = params._timeoutWall.has_value();
        args._wallTimeout   = params._timeoutWall.value_or( Duration{} );
        args._declaredCount = ( params._timeoutFrames.has_value() ? 1u : 0u ) + ( args._bSeconds ? 1u : 0u ) + ( args._bWallSeconds ? 1u : 0u );
        return args;
    }

    expected<AutomationStepArgsUtil::ExpectImageParams> AutomationStepArgsUtil::parseExpectImage( const AutomationStep& step )
    {
        const expected<AutomationExpectImageParams> read = step.readProperties<AutomationExpectImageParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const AutomationExpectImageParams& params = *read;
        // 골든 이름은 파일 이름의 한 조각이다 — 경로 · 점을 받지 않는다(`<시나리오>.<이름>.<백엔드>.ppm` 이 하나로 읽혀야 한다).
        const bool bPlainName = params._golden.empty() == false && params._golden.find_first_of( "/\\.:" ) == string::npos;
        if ( bPlainName == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "golden must be a plain name (no path, no dot)", params._golden } );
        ExpectImageParams args;
        args._golden               = params._golden;
        args._maxDifferingFraction = params._tolerance;
        args._maxMeanDistance      = params._maxMeanDistance;
        args._maxDeepRegionPixels  = params._maxRegionPixels;
        if ( params._region.empty() == false && AutomationImage::tryParseRegion( params._region, args._region ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "region must be x0,y0,x1,y1 in 0..1 with x0<x1 and y0<y1", params._region } );
        return args;
    }

    bool AutomationStepArgsUtil::compareVariable( const GlobalVariableInfo& info, string_view expected, float32 tolerance, bool& outbMatched )
    {
        const optional<bool> matched = info.matchesText( expected, tolerance );
        if ( matched.has_value() == false )
            return false; // 읽지 못한 기대값으로 알린다
        outbMatched = *matched;
        return true;
    }

    string AutomationStepArgsUtil::makeValueText( const AutomationWatchValue& value )
    {
        return value._bText ? value.getText() : to_string( value._number ); // 가장 짧은 표기라 끝의 0 이 없고 지수의 0 도 남는다(1.5e-10)
    }
} // namespace sw
