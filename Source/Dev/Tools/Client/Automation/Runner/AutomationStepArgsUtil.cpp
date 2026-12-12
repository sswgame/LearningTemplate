#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"

#include "Core/Container/pair.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Automation/Watch/AutomationWatchValue.h"

namespace sw
{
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
        return unexpected( Error{ ErrorKind::InvalidArgument, "must be a number", name }.appendDetail( "=" ).appendDetail( *pValue ) );
    }

    expected<void> AutomationStepArgsUtil::readDuration( const AutomationStep& step, string_view name, const int64 unitNanoseconds, Duration& inoutValue )
    {
        const string* pValue = step.findAttribute( name );
        if ( pValue == nullptr )
            return {};
        float64 value = 0.0;
        if ( StringUtil::parseDouble( string_view{ *pValue }, value ) && Duration::fromKeyUnit( value, unitNanoseconds, inoutValue ) )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "must be a duration in range", name }.appendDetail( "=" ).appendDetail( *pValue ) );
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
        return unexpected( Error{ ErrorKind::InvalidArgument, "must be a non-negative integer", name }.appendDetail( "=" ).appendDetail( *pValue ) );
    }

    expected<AutomationStepArgsUtil::NumberComparison> AutomationStepArgsUtil::parseNumberComparison( const AutomationStep& step, float32 nearTolerance )
    {
        static constexpr pair<const utf8*, NumberRule> kArrRule[] = {
            { "equals",  NumberRule::Equals},
            {   "near",    NumberRule::Near},
            {"atLeast", NumberRule::AtLeast},
            { "atMost",  NumberRule::AtMost},
        };
        NumberComparison comparison;
        comparison._tolerance = nearTolerance;
        for ( const pair<const utf8*, NumberRule>& entry : kArrRule )
        {
            const string* pText = step.findAttribute( entry.first );
            if ( pText == nullptr )
                continue;
            comparison._rule          = entry.second;
            comparison._text          = *pText;
            const expected<void> read = readFloat( step, entry.first, comparison._expected ).and_then( [&]()
            { return readFloat( step, "tolerance", comparison._tolerance ); } );
            if ( read.has_value() == false )
                return unexpected( read.error() );
            return comparison;
        }
        return unexpected( Error{ ErrorKind::InvalidArgument, "needs one of equals · near · atLeast · atMost" } );
    }

    bool AutomationStepArgsUtil::matchesNumber( const NumberComparison& comparison, float64 value, string& outRule )
    {
        const float64                            expected = static_cast<float64>( comparison._expected );
        StringBuilder<constant::buffer::kMax256> rule;
        switch ( comparison._rule )
        {
            case NumberRule::Equals:
            {
                rule.appendFormat( "== %#", comparison._text );
                outRule = string( rule.view() );
                return value == expected;
            }
            case NumberRule::Near:
            {
                rule.appendFormat( "near %#", comparison._text );
                outRule = string( rule.view() );
                return MathUtil::abs( value - expected ) <= static_cast<float64>( comparison._tolerance );
            }
            case NumberRule::AtLeast:
            {
                rule.appendFormat( ">= %#", comparison._text );
                outRule = string( rule.view() );
                return value >= expected;
            }
            case NumberRule::AtMost:
            {
                rule.appendFormat( "<= %#", comparison._text );
                outRule = string( rule.view() );
                return value <= expected;
            }
        }
        return false;
    }

    expected<AutomationStepArgsUtil::WaitTimeoutArgs> AutomationStepArgsUtil::parseWaitTimeout( const AutomationStep& step )
    {
        WaitTimeoutArgs args;
        args._bSeconds            = step.findAttribute( "timeoutSeconds" ) != nullptr;
        args._bWallSeconds        = step.findAttribute( "timeoutWallSeconds" ) != nullptr;
        const expected<void> read = readUint( step, "timeoutFrames", args._timeoutFrames )
                                        .and_then( [&]()
        { return readDuration( step, "timeoutSeconds", constant::time::kNanosecondsPerSecond, args._gameTimeout ); } )
                                        .and_then( [&]()
        { return readDuration( step, "timeoutWallSeconds", constant::time::kNanosecondsPerSecond, args._wallTimeout ); } );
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
        args._golden = params._golden;
        if ( step.findAttribute( "tolerance" ) != nullptr )
            args._maxDifferingFraction = static_cast<float64>( params._tolerance );
        if ( step.findAttribute( "maxMeanDistance" ) != nullptr )
            args._maxMeanDistance = static_cast<float64>( params._maxMeanDistance );
        if ( step.findAttribute( "maxRegionPixels" ) != nullptr )
            args._maxDeepRegionPixels = params._maxRegionPixels;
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
                // 이름은 이 변수를 등록한 매니저의 파서가 바꾼다(`setValueFromString` 의 Enum 행과 같은 파서).
                int32                               value   = 0;
                const GlobalVariableEnumTextParser* pParser = info._pEnumTextParser;
                const bool                          bParsed = StringUtil::parseInt( expected, value ) || ( pParser != nullptr && pParser->isBound() && ( *pParser )( info._enumType, expected, value ) );
                if ( bParsed == false )
                    return false;
                outMatched = info.getValue<int32>() == value;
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
        return value._bText ? value._text : formatNumber( value._number );
    }

    string AutomationStepArgsUtil::formatNumber( float64 value )
    {
        return to_string( value ); // 가장 짧은 표기라 끝의 0 이 없다 — 0 을 지우던 것이 지수의 0 을 먹었다(1.5e-10 → 1.5e-1)
    }
} // namespace sw
