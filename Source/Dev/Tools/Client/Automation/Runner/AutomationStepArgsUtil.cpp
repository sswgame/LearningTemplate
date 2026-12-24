#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"

#include "Core/Container/pair.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

namespace sw
{
    namespace
    {
        struct AutomationStepArgsUtilInternal
        {
            /** @brief 단계 속성 @p name 의 값 @p value 가 틀렸다는 오류입니다(대상이 `이름=값` 꼴이다). */
            static Error makeBadAttribute( const utf8* pReason, string_view name, string_view value ) { return Error{ ErrorKind::InvalidArgument, pReason, name }.appendDetail( "=" ).appendDetail( value ); }
        };
    } // namespace

    expected<bool> AutomationStepArgsUtil::matchesIncrease( const AutomationStep& step, float64 value, const string* pStoredText )
    {
        float64 remembered = 0.0;
        if ( pStoredText == nullptr || StringUtil::parseDouble( string_view{ *pStoredText }, remembered ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "no number was stored under increaseFrom (add <Store as=\"<name>\"> on a number watch before this step)" } );
        const string* pIncrease = step.findAttribute( "increaseBy" );
        float32       increase  = 0.0f;
        if ( pIncrease == nullptr || StringUtil::parseFloat( string_view{ *pIncrease }, increase ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "increaseBy needs a number" } );
        return value - remembered >= static_cast<float64>( increase );
    }

    expected<void> AutomationStepArgsUtil::readFloat( const AutomationStep& step, string_view name, float32& inoutValue )
    {
        const string* pValue = step.findAttribute( name );
        if ( pValue == nullptr )
            return {};
        float32 value = 0.0f;
        if ( StringUtil::parseFloat( string_view{ *pValue }, value ) )
        {
            inoutValue = value;
            return {};
        }
        return unexpected( AutomationStepArgsUtilInternal::makeBadAttribute( "must be a number", name, *pValue ) );
    }

    expected<void> AutomationStepArgsUtil::readDuration( const AutomationStep& step, string_view name, const int64 unitNanoseconds, Duration& inoutValue )
    {
        const string* pValue = step.findAttribute( name );
        if ( pValue == nullptr )
            return {};
        float64 value = 0.0;
        if ( StringUtil::parseDouble( string_view{ *pValue }, value ) && Duration::fromKeyUnit( value, unitNanoseconds, inoutValue ) )
            return {};
        return unexpected( AutomationStepArgsUtilInternal::makeBadAttribute( "must be a duration in range", name, *pValue ) );
    }

    expected<void> AutomationStepArgsUtil::readUint( const AutomationStep& step, string_view name, uint32& inoutValue )
    {
        const string* pValue = step.findAttribute( name );
        if ( pValue == nullptr )
            return {};
        int32 value = 0;
        if ( DevCommandRegistrySubsystem::readIntArgument( string_view{ *pValue }, 0, MathUtil::kMaxInt32, value ) )
        {
            inoutValue = static_cast<uint32>( value );
            return {};
        }
        return unexpected( AutomationStepArgsUtilInternal::makeBadAttribute( "must be a non-negative integer", name, *pValue ) );
    }

    expected<AutomationStepArgsUtil::WatchComparison> AutomationStepArgsUtil::findWatchComparison( const AutomationStep& step )
    {
        WatchComparison comparison;
        uint32          count = 0;
        for ( size_t index = 0; index < SW_COUNT_OF( kArrWatchRuleAttribute ); ++index )
        {
            const string* pText = step.findAttribute( kArrWatchRuleAttribute[index] );
            if ( pText == nullptr )
                continue;
            comparison._pOperand = pText;
            comparison._rule     = static_cast<WatchRule>( index );
            ++count;
        }
        if ( count != 1 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "needs exactly one of", StringUtil::join( kArrWatchRuleAttribute, " · " ) } );
        return comparison;
    }

    bool AutomationStepArgsUtil::isTextComparison( const WatchRule rule )
    {
        switch ( rule )
        {
            case WatchRule::Is:
            case WatchRule::IsAsset:
            case WatchRule::IsOneOf:
            case WatchRule::SameAs:
            case WatchRule::DiffersFrom:
                return true;
            case WatchRule::Equals:
            case WatchRule::Near:
            case WatchRule::AtLeast:
            case WatchRule::AtMost:
            case WatchRule::OppositeOf:
            case WatchRule::IncreaseBy:
                return false;
        }
        return false;
    }

    expected<AutomationStepArgsUtil::NumberComparison> AutomationStepArgsUtil::parseNumberComparison( const AutomationStep& step, float32 nearTolerance )
    {
        const expected<WatchComparison> found = findWatchComparison( step );
        if ( found.has_value() == false )
            return unexpected( found.error() );
        if ( found->_rule > WatchRule::AtMost )
            return unexpected( Error{ ErrorKind::InvalidArgument, "needs one of equals · near · atLeast · atMost" } );
        NumberComparison comparison;
        comparison._tolerance = nearTolerance;
        comparison._rule      = found->_rule;
        comparison._text      = *found->_pOperand;
        if ( StringUtil::parseDouble( string_view{ comparison._text }, comparison._expected ) == false )
            return unexpected( AutomationStepArgsUtilInternal::makeBadAttribute( "must be a number", kArrWatchRuleAttribute[static_cast<size_t>( found->_rule )], comparison._text ) );
        const expected<void> read = readFloat( step, "tolerance", comparison._tolerance );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        return comparison;
    }

    void AutomationStepArgsUtil::writeNumberRule( const NumberComparison& comparison, string& outRule )
    {
        static constexpr const utf8*             kArrRulePrefix[] = { "==", "near", ">=", "<=" }; // WatchRule 앞 넷의 차례
        StringBuilder<constant::buffer::kMax256> rule;
        rule.appendFormat( "%# %#", kArrRulePrefix[static_cast<uint32>( comparison._rule )], comparison._text );
        outRule = rule.toString();
    }

    bool AutomationStepArgsUtil::matchesNumber( const NumberComparison& comparison, float64 value )
    {
        const float64 expected = comparison._expected;
        // float32 칸을 넓혀 낸 값은 적은 수와 끝자리가 다르다(1.2f = 1.2000000476…). 적은 수를 float32 로 반올림한 값과 같으면 같다.
        const bool bSameAsFloat32 = value == static_cast<float64>( static_cast<float32>( expected ) );
        switch ( comparison._rule )
        {
            case WatchRule::Equals:
                return value == expected || bSameAsFloat32;
            case WatchRule::Near:
                return MathUtil::abs( value - expected ) <= static_cast<float64>( comparison._tolerance );
            case WatchRule::AtLeast:
                return value >= expected || bSameAsFloat32;
            case WatchRule::AtMost:
                return value <= expected || bSameAsFloat32;
            case WatchRule::Is:
            case WatchRule::IsAsset:
            case WatchRule::IsOneOf:
            case WatchRule::SameAs:
            case WatchRule::DiffersFrom:
            case WatchRule::OppositeOf:
            case WatchRule::IncreaseBy:
                return false; // 수 비교가 아니다(parseNumberComparison 이 걸러 여기 오지 않는다)
        }
        return false;
    }

    expected<AutomationStepArgsUtil::WaitTimeoutArgs> AutomationStepArgsUtil::parseWaitTimeout( const AutomationStep& step )
    {
        WaitTimeoutArgs args;
        args._bSeconds            = step.findAttribute( "timeout" ) != nullptr;
        args._bWallSeconds        = step.findAttribute( "timeoutWall" ) != nullptr;
        args._declaredCount       = ( step.findAttribute( "timeoutFrames" ) != nullptr ? 1u : 0u ) + ( args._bSeconds ? 1u : 0u ) + ( args._bWallSeconds ? 1u : 0u );
        const expected<void> read = readUint( step, "timeoutFrames", args._timeoutFrames )
                                        .and_then( [&]()
        { return readDuration( step, "timeout", constant::time::kNanosecondsPerSecond, args._gameTimeout ); } )
                                        .and_then( [&]()
        { return readDuration( step, "timeoutWall", constant::time::kNanosecondsPerSecond, args._wallTimeout ); } );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        return args;
    }

    expected<AutomationStepArgsUtil::ExpectImageArgs> AutomationStepArgsUtil::parseExpectImage( const AutomationStep& step )
    {
        const expected<AutomationExpectImageParams> read = step.readProperties<AutomationExpectImageParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const AutomationExpectImageParams& params = *read;
        // 골든 이름은 파일 이름의 한 조각이다 — 경로 · 점을 받지 않는다(`<시나리오>.<이름>.<백엔드>.ppm` 이 하나로 읽혀야 한다).
        const bool bPlainName = params._golden.empty() == false && params._golden.find_first_of( "/\\.:" ) == string::npos;
        if ( bPlainName == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "golden must be a plain name (no path, no dot)", params._golden } );
        ExpectImageArgs args;
        args._golden               = params._golden;
        args._maxDifferingFraction = params._tolerance;
        args._maxMeanDistance      = params._maxMeanDistance;
        args._maxDeepRegionPixels  = params._maxRegionPixels;
        if ( params._region.empty() == false && AutomationImage::tryParseRegion( params._region, args._region ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "region must be x0,y0,x1,y1 in 0..1 with x0<x1 and y0<y1", params._region } );
        return args;
    }

    bool AutomationStepArgsUtil::compareVariable( const GlobalVariableInfo& info, string_view expected, float32 tolerance, bool& outMatched )
    {
        switch ( info._type )
        {
            case GlobalVariableType::Boolean:
            {
                bool value = false;
                if ( StringUtil::tryParseBool( expected, value ) == false )
                    return false;
                outMatched = info.getValue<bool>() == value;
                return true;
            }
            case GlobalVariableType::Int32:
            {
                int32 value = 0;
                if ( StringUtil::parseInt( expected, value ) == false )
                    return false;
                outMatched = info.getValue<int32>() == value;
                return true;
            }
            case GlobalVariableType::Enum:
            {
                // 열거자 이름으로 견준다 — 명령줄(`-gv_x=`)은 이름만 받으므로 `<Launch>` 가 숫자를 받던 길은 기동이 거절하고, 이름은 여기서 읽지 못해 둘이 엇갈렸다.
                // 이름은 이 변수를 등록한 매니저의 파서가 바꾼다(`setValueFromString` 의 Enum 행과 같은 읽기).
                const optional<int64> value = info.tryParseEnumValue( expected );
                if ( value.has_value() == false )
                    return false;
                outMatched = info.getEnumValue() == *value;
                return true;
            }
            case GlobalVariableType::Float:
            {
                float32 value = 0.0f;
                if ( StringUtil::parseFloat( expected, value ) == false )
                    return false;
                outMatched = MathUtil::abs( info.getValue<float32>() - value ) <= tolerance;
                return true;
            }
            case GlobalVariableType::String:
            case GlobalVariableType::DiskPath:
            {
                outMatched = string_view{ info.getValueAsString() } == expected;
                return true;
            }
            case GlobalVariableType::Secret: // 값을 글로 견줄 수 없다(늘 가린 글이다) — 읽지 못한 기대값으로 알린다
            case GlobalVariableType::Count:
            {
                break;
            }
        }
        return false;
    }

    string AutomationStepArgsUtil::makeValueText( const AutomationWatchValue& value )
    {
        return value._bText ? value._text : to_string( value._number ); // 가장 짧은 표기라 끝의 0 이 없고 지수의 0 도 남는다(1.5e-10)
    }
} // namespace sw
