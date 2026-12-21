#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationEvaluator.h"

#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "Dev/Engine/Automation/AutomationCaptureUtil.h"
#include "Dev/Engine/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCode.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunTitleTracker.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationEnvironmentSteps.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationStepValidation.h"
#include "Dev/Tools/DevToolsAssetWriteAccess.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/RHIBackend.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Input/IInputDevice.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/RawInputEvent.h"
#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Renderer/Debug/RenderDebugRegistrySubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Window/GenericWindow.h"
#include "Engine/Window/MainWindowSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AutomationEvaluatorInternal
        {
            /** @brief 줄 차이 글에 싣는 줄의 상한입니다. 넘는 줄은 수로만 센다. */
            static constexpr uint32 kMaxShownLines = 8;

            static bool isMultiLine( string_view text ) { return text.find( '\n' ) != string_view::npos; }

            /**
             * @brief 여러 줄 글 둘(`Scene.StateHash` 의 `해시 이름` 줄)에서 한쪽에만 있는 줄을 적습니다. 글 전체를 실패 줄에 싣지 않고 달라진 오브젝트만 남긴다.
             * @details 실패 · 확인 글을 지을 때만 부르고 줄 수가 오브젝트 수라 줄마다 다른 쪽을 훑는다(정렬 · 해시 표를 들이지 않는다).
             */
            static string describeLineDifference( string_view stored, string_view value )
            {
                const vector<string_view>                 listStored = StringUtil::split( stored, "\r\n", StringUtil::kSplitDropEmpty );
                const vector<string_view>                 listValue  = StringUtil::split( value, "\r\n", StringUtil::kSplitDropEmpty );
                StringBuilder<constant::buffer::kMax1024> lines;
                uint32                                    differing    = 0;
                const auto                                appendOnlyIn = [&]( const vector<string_view>& listFrom, const vector<string_view>& listOther, const utf8* pSide )
                {
                    for ( const string_view line : listFrom )
                    {
                        if ( std::find( listOther.begin(), listOther.end(), line ) != listOther.end() )
                            continue;
                        if ( differing < kMaxShownLines )
                            lines.appendFormat( "%#%# '%#'", differing == 0 ? "" : ", ", pSide, line );
                        ++differing;
                    }
                };
                appendOnlyIn( listStored, listValue, "stored only" );
                appendOnlyIn( listValue, listStored, "now only" );
                StringBuilder<constant::buffer::kMax1024> text;
                text.appendFormat( "%# of %# stored line(s) differ", differing, static_cast<uint64>( listStored.size() ) );
                if ( differing > 0 )
                    text.appendFormat( ": %#", lines.view() );
                return text.toString();
            }
        };
    } // namespace

    AutomationEvaluator::AutomationEvaluator( shared_ptr<AutomationLogPolicy> pLogPolicy )
        : _logCapture{}
        , _pLogPolicy{ std::move( pLogPolicy ) }
        , _listFailure{}
        , _listUpdatedGolden{}
        , _listReferencedGolden{}
        , _listNearLimitGolden{}
        , _listGoldenSample{}
        , _goldenPolicy{ unexpected( Error{ ErrorKind::NotFound, "the golden policy is read when a scenario starts" } ) }
        , _goldenFolderID{}
        , _goldenPrefix{}
        , _goldenScenarioID{}
        , _listUnhandledLog{}
        , _listAllowedLogID{}
        , _listMetricLine{}
        , _listRecord{}
        , _listWatch{}
        , _stored{}
    {
        SW_ASSERT( _pLogPolicy != nullptr );
    }

    AutomationEvaluator::~AutomationEvaluator()
    {
        _pLogPolicy->clear();
    }

    void AutomationEvaluator::runExpect( IAutomationStepContext& context, const AutomationStep& step ) const
    {
        bool   bMatched = false;
        string message;
        if ( compareWatch<AutomationExpectParams>( context, step, AutomationWatchText::Build, bMatched, message ) == false )
        {
            context.recordFailure( step, message );
        }
        else if ( bMatched == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "Expect %#", message );
            context.recordFailure( step, text.view() );
        }
    }

    bool AutomationEvaluator::readWatchValue( const IAutomationStepContext& context, const AutomationStep& step, AutomationWatchText text, AutomationWatchValue& outValue,
                                              string& outMessage ) const
    {
        const string* pTarget = step.findAttribute( "target" );
        const string* pKey    = step.findAttribute( "key" );
        return readWatchValue( context, *step.findAttribute( "watch" ), pTarget != nullptr ? string_view{ *pTarget } : string_view{}, pKey != nullptr ? string_view{ *pKey } : string_view{},
                               text, outValue, outMessage );
    }

    bool AutomationEvaluator::readWatchValue( const IAutomationStepContext& context, string_view watchName, string_view target, string_view key, AutomationWatchText text,
                                              AutomationWatchValue& outValue, string& outMessage ) const
    {
        const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::find( watchName );
        // 모듈을 언로드했다 로드하면 감시 값이 빠질 수 있다. 시작 때 있었어도 다시 찾는다.
        if ( pRegistration == nullptr )
        {
            if ( text == AutomationWatchText::Build )
            {
                StringBuilder<constant::buffer::kMax256> notRegistered;
                notRegistered.appendFormat( "%# is no longer registered", watchName );
                outMessage = notRegistered.toString();
            }
            return false;
        }
        if ( text == AutomationWatchText::Skip )
            return readRegistered( context, *pRegistration, target, key, outValue );
        StringBuilder<constant::buffer::kMax256> subject;
        subject.append( watchName );
        if ( target.empty() == false && key.empty() == false )
            subject.appendFormat( "(%#, %#)", target, key );
        else if ( target.empty() == false )
            subject.appendFormat( "(%#)", target );
        else if ( key.empty() == false )
            subject.appendFormat( "(%#)", key );
        if ( readRegistered( context, *pRegistration, target, key, outValue ) == false )
        {
            const string reason = outValue._bText && outValue._text.empty() == false ? outValue._text : string( "no target in the scene" );
            subject.appendFormat( " has no value (%#)", reason );
            outMessage = subject.toString();
            return false;
        }
        outMessage = subject.toString();
        return true;
    }

    bool AutomationEvaluator::readRegistered( const IAutomationStepContext& context, const AutomationWatchRegistration& registration, string_view target, string_view key,
                                              AutomationWatchValue& outValue ) const
    {
        AutomationWatchQuery query = AutomationWatchQuery::make( context.findActiveObjectManager(), target, key );
        query._pLogCounter         = &_logCapture; // 로그 수 감시 값(`Log.Count`)이 이 실행의 줄을 센다
        return AutomationWatchRegistry::read( registration, query, outValue );
    }

    template <typename TParams>
    bool AutomationEvaluator::compareWatch( const IAutomationStepContext& context, const AutomationStep& step, AutomationWatchText text, bool& outMatched, string& outMessage ) const
    {
        using Internal = AutomationStepArgsUtil;
        AutomationWatchValue value{};
        outMatched = false;
        if ( readWatchValue( context, step, text, value, outMessage ) == false )
            return false;
        using Rule                                           = Internal::WatchRule;
        const bool                                bBuild     = text == AutomationWatchText::Build;
        const expected<Internal::WatchComparison> comparison = Internal::findWatchComparison( step );
        if ( comparison.has_value() == false )
        {
            if ( bBuild )
                outMessage = toString( comparison.error() ); // 검사 뒤 단계가 바뀌었다(핫 리로드)
            return false;
        }
        // 수 비교는 값 글이 글 짓기에만 든다. 글 비교는 값 글로 견준다.
        const bool                               bNeedsValueText = bBuild || Internal::isTextComparison( comparison->_rule );
        const string                             valueText       = bNeedsValueText ? Internal::makeValueText( value ) : string{};
        const string                             subject         = bBuild ? outMessage : string{};
        const string&                            operand         = *comparison->_pOperand;
        bool                                     bOk             = true;
        string                                   rule;
        StringBuilder<constant::buffer::kMax256> builder;
        // 서식 글을 outMessage 로 낸다. `Skip` 에서는 부르지 않는다(서식 인자 평가도 `bBuild` 안에 둔다).
        const auto report = [&]( const utf8* pFormat, const auto&... args )
        {
            builder.appendFormat( pFormat, args... );
            outMessage = builder.toString();
        };
        if ( Internal::isTextComparison( comparison->_rule ) == false && value._bText )
        {
            if ( bBuild )
                report( "%# is text ('%#') - compare it with is=\"…\"", subject, value._text );
            return false;
        }
        switch ( comparison->_rule )
        {
            case Rule::SameAs:
            case Rule::DiffersFrom:
            {
                // 기억한 값과는 글 그대로 비교한다 — 64 비트 해시 같은 값이 수 비교(float32)에서 뭉개지지 않는다.
                const bool    bSameAs = comparison->_rule == Rule::SameAs;
                const string& name    = operand;
                const string* pStored = _stored.find( name );
                if ( pStored == nullptr )
                {
                    if ( bBuild )
                        report( "%#: nothing was stored as '%#' (add <Store as=\"%#\"> before this step)", subject, name, name );
                    return false;
                }
                bool bSame = valueText == *pStored;
                // 허용 폭을 주면 수로 견준다 — 지난 프레임 포즈 같은 실수는 같은 상태여도 끝자리가 다르다(글 비교는 해시처럼 끝자리까지 같아야 하는 값에 쓴다).
                if ( step.findAttribute( "tolerance" ) != nullptr )
                {
                    float32 tolerance  = MathUtil::kLooseEpsilon;
                    float32 remembered = 0.0f;
                    if ( Internal::readFloat( step, "tolerance", tolerance ).has_value() == false )
                        return false; // 검사가 본다 — 단계가 바뀌었다(핫 리로드)
                    if ( value._bText || StringUtil::parseFloat( string_view{ *pStored }, remembered ) == false )
                    {
                        if ( bBuild )
                            report( "%#: tolerance compares numbers, but '%#' ('%#') or the value (%#) is not a number", subject, name, *pStored, valueText );
                        return false;
                    }
                    bSame = MathUtil::abs( value._number - static_cast<float64>( remembered ) ) <= static_cast<float64>( tolerance );
                }
                bOk        = bSameAs ? bSame : bSame == false;
                outMatched = bOk;
                if ( bBuild == false )
                    return true;
                const utf8* pRule = bSameAs ? " same as " : " differs from ";
                if ( AutomationEvaluatorInternal::isMultiLine( valueText ) || AutomationEvaluatorInternal::isMultiLine( *pStored ) )
                    report( "%#%#%#, %#", subject, pRule, name, bSame ? string( "the text is the same" ) : AutomationEvaluatorInternal::describeLineDifference( *pStored, valueText ) );
                else
                    report( "%#%#%# ('%#'), got %#", subject, pRule, name, *pStored, valueText );
                return true;
            }
            case Rule::OppositeOf:
            {
                // 기억한 수의 부호를 뒤집은 값과 허용 폭 안이다(미러가 좌우 본의 X 를 뒤집었는지). 수끼리 보므로 글 비교(sameAs)의 자릿수 차이에 지지 않는다.
                const string* const pOppositeOf = &operand;
                const string*       pStored     = _stored.find( *pOppositeOf );
                float32             remembered  = 0.0f;
                if ( pStored == nullptr || StringUtil::parseFloat( string_view{ *pStored }, remembered ) == false )
                {
                    if ( bBuild )
                        report( "%#: no number was remembered as '%#' (add <Remember as=\"%#\"> on a number watch before this step)", subject, *pOppositeOf, *pOppositeOf );
                    return false;
                }
                float32 tolerance = MathUtil::kLooseEpsilon;
                if ( Internal::readFloat( step, "tolerance", tolerance ).has_value() == false )
                    return false; // 검사가 본다 — 단계가 바뀌었다(핫 리로드)
                bOk        = MathUtil::abs( value._number + static_cast<float64>( remembered ) ) <= static_cast<float64>( tolerance );
                outMatched = bOk;
                if ( bBuild )
                    report( "%# opposite of %# ('%#'), got %#", subject, *pOppositeOf, *pStored, valueText );
                return true;
            }
            case Rule::IncreaseBy:
            {
                // 기억한 수에서 increaseBy 이상 늘었다(그린 프레임 수 같은 누적 값 — "앞으로 N 장 더" 를 고정 대기 대신 센다).
                const string* const pIncreaseFrom = step.findAttribute( "increaseFrom" );
                if ( pIncreaseFrom == nullptr )
                {
                    if ( bBuild )
                        outMessage = "increaseBy needs increaseFrom"; // 검사가 짝을 본다 — 단계가 바뀌었다(핫 리로드)
                    return false;
                }
                const string*        pStored       = _stored.find( *pIncreaseFrom );
                const expected<bool> increaseMatch = Internal::matchesIncrease( step, value._number, pStored );
                if ( increaseMatch.has_value() == false )
                {
                    if ( bBuild )
                        report( "%# (increaseFrom '%#'): %#", subject, *pIncreaseFrom, toString( increaseMatch.error() ) );
                    return false;
                }
                bOk        = *increaseMatch;
                outMatched = bOk;
                if ( bBuild )
                    report( "%# increase by %# from %# ('%#'), got %#", subject, operand, *pIncreaseFrom, *pStored, valueText );
                return true;
            }
            case Rule::Is:
            {
                bOk = valueText == operand;
                if ( bBuild )
                {
                    StringBuilder<constant::buffer::kMax256> ruleText;
                    ruleText.appendFormat( "is '%#'", operand );
                    rule = ruleText.toString();
                }
                break;
            }
            case Rule::IsAsset:
            {
                // 경로 칸(`DataPath`)으로 읽어 GUID 를 지금 경로로 푼다. `WaitUntil` 은 같은 칸을 물려받은 제 스키마로 읽는다(시한 칸이 모르는 속성이 되지 않게).
                const expected<string> asset = step.readProperties<TParams>().transform( []( const TParams& params )
                { return params._isAsset.get(); } );
                if ( asset.has_value() == false )
                {
                    if ( bBuild )
                        outMessage = toString( asset.error() ); // 검사 뒤 단계가 바뀌었다(핫 리로드)
                    return false;
                }
                bOk = valueText == *asset;
                if ( bBuild )
                {
                    StringBuilder<constant::buffer::kMax256> ruleText;
                    ruleText.appendFormat( "is asset '%#'", *asset );
                    rule = ruleText.toString();
                }
                break;
            }
            case Rule::IsOneOf:
            {
                // 쉼표로 가른 글 가운데 하나다(앞뒤 공백을 뗀다) — 열거 감시가 여러 상태 중 어디로든 끝날 수 있을 때(준비됨 또는 실패) 번호 크기 비교 대신 쓴다.
                bOk = false;
                for ( const string_view choice : StringUtil::split( operand, ",", StringUtil::kSplitTrimDropEmpty ) )
                {
                    bOk = bOk || string_view{ valueText } == choice;
                }
                if ( bBuild )
                {
                    StringBuilder<constant::buffer::kMax256> ruleText;
                    ruleText.appendFormat( "is one of '%#'", operand );
                    rule = ruleText.toString();
                }
                break;
            }
            case Rule::Equals:
            case Rule::Near:
            case Rule::AtLeast:
            case Rule::AtMost:
            {
                const expected<Internal::NumberComparison> number = Internal::parseNumberComparison( step, MathUtil::kLooseEpsilon );
                if ( number.has_value() == false )
                {
                    if ( bBuild )
                        outMessage = toString( number.error() ); // 검사 뒤 단계가 바뀌었다(핫 리로드)
                    return false;
                }
                bOk = Internal::matchesNumber( *number, value._number );
                if ( bBuild )
                    Internal::writeNumberRule( *number, rule );
                break;
            }
        }
        outMatched = bOk;
        if ( bBuild )
            report( "%# %#, got %#", subject, rule, valueText );
        return true;
    }

    void AutomationEvaluator::prepareWatches( const AutomationScenario& scenario )
    {
        for ( const AutomationStep& step : scenario.getSteps() )
        {
            // 앞 프레임의 값 이력을 읽는 단계(`_bReadsFrameHistory`)의 감시 값을 프레임마다 모은다.
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
            const string*                     pWatch        = step.findAttribute( "watch" );
            const bool                        bHistory      = pRegistration != nullptr && pRegistration->_bReadsFrameHistory;
            if ( bHistory == false || pWatch == nullptr )
                continue;
            const string* pTarget = step.findAttribute( "target" );
            const string* pKey    = step.findAttribute( "key" );
            WatchHistory  watch{};
            watch._watch  = *pWatch;
            watch._target = pTarget != nullptr ? *pTarget : string();
            watch._key    = pKey != nullptr ? *pKey : string();
            if ( findWatchHistory( watch._watch, watch._target, watch._key ) == nullptr )
                _listWatch.push_back( std::move( watch ) );
        }
    }

    const AutomationEvaluator::WatchHistory* AutomationEvaluator::findWatchHistory( string_view watch, string_view target, string_view key ) const
    {
        for ( const WatchHistory& history : _listWatch )
        {
            const bool bSame = history._watch == watch && history._target == target && history._key == key;
            if ( bSame )
                return &history;
        }
        return nullptr;
    }

    void AutomationEvaluator::sampleWatches( IAutomationStepContext& context )
    {
        for ( WatchHistory& watch : _listWatch )
        {
            // 프레임마다 도는 길이라 읽기 실패 · 주어 글(`readWatchValue` 의 outMessage)을 짓지 않는다 — 이력은 값이 바뀐 때만 적는다.
            const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::find( watch._watch );
            AutomationWatchValue               value{};
            if ( pRegistration == nullptr || readRegistered( context, *pRegistration, watch._target, watch._key, value ) == false )
                continue;
            string text = AutomationStepArgsUtil::makeValueText( value );
            if ( watch._listValue.empty() == false && watch._listValue.back() == text )
                continue;
            watch._listValue.push_back( std::move( text ) );
            watch._listFrame.push_back( context.getFrameIndex() );
        }
    }

    void AutomationEvaluator::runExpectVisited( IAutomationStepContext& context, const AutomationStep& step )
    {
        const AutomationExpectVisitedParams params = step.readValidatedProperties<AutomationExpectVisitedParams>();
        const WatchHistory* const           pWatch = findWatchHistory( params._watch, params._target, params._key );
        const uint32                        since  = params._since; // 적지 않으면 처음부터 본다
        vector<string>                      listWant;
        if ( step.findAttribute( "is" ) != nullptr )
        {
            listWant.push_back( params._is );
        }
        else
        {
            // `sequence` 는 쉼표로 가른 값 목록이다(앞뒤 공백을 떼고 빈 항목은 버린다).
            listWant = StringUtil::splitToStrings( params._sequence, ",", StringUtil::kSplitTrimDropEmpty );
        }
        // `since` 프레임에 이미 들어 있던 값(그 앞의 마지막 바뀜)도 거친 것으로 본다.
        size_t first = 0;
        for ( size_t index = 0; pWatch != nullptr && index < pWatch->_listFrame.size(); ++index )
        {
            if ( pWatch->_listFrame[index] <= since )
                first = index;
        }
        size_t                                   wantIndex = 0;
        StringBuilder<constant::buffer::kMax256> seen;
        for ( size_t index = first; pWatch != nullptr && index < pWatch->_listValue.size(); ++index )
        {
            seen.appendFormat( "%#%#@%#", seen.size() == 0 ? "" : " > ", pWatch->_listValue[index], pWatch->_listFrame[index] );
            if ( wantIndex < listWant.size() && pWatch->_listValue[index] == listWant[wantIndex] )
                ++wantIndex;
        }
        if ( wantIndex == listWant.size() )
            return;
        StringBuilder<constant::buffer::kMax256> text;
        text.append( string_view{ params._watch } );
        if ( params._target.empty() == false || params._key.empty() == false )
            text.appendFormat( "(%#%#%#)", params._target, params._target.empty() || params._key.empty() ? "" : ", ", params._key );
        text.append( " never went through '" );
        StringUtil::appendJoined( text, listWant, " > " );
        text.appendFormat( "' since frame %# (missing '%#'), saw: %#", since, listWant[wantIndex], seen.size() == 0 ? string_view{ "no value" } : seen.view() );
        context.recordFailure( step, text.view() );
    }

    void AutomationEvaluator::runRecord( IAutomationStepContext& context, const AutomationStep& step )
    {
        AutomationWatchValue value{};
        string               message;
        if ( readWatchValue( context, step, AutomationWatchText::Build, value, message ) == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "Record %#", message );
            context.recordFailure( step, text.view() );
            return;
        }
        // 읽기가 통과했으니 등록이 있다. 측정값 표지를 칸에 실어 부모(백엔드별 실행)가 등록을 찾지 않고 가른다
        const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::findRegistrationForStep( step );
        AutomationRecord                   record{ context.getFrameIndex(), std::move( message ), AutomationStepArgsUtil::makeValueText( value ),
                                 pRegistration != nullptr && pRegistration->_bMeasured };
        SW_LOG_INFO_ID( "Automation.Record", "[Scenario] record frame %# %#%# = %#", record._frame, record._watch, record._bMeasured ? " (measured)" : "", record._value );
        _listRecord.push_back( std::move( record ) );
    }

    void AutomationEvaluator::runStore( IAutomationStepContext& context, const AutomationStep& step )
    {
        AutomationWatchValue value{};
        string               message;
        if ( readWatchValue( context, step, AutomationWatchText::Build, value, message ) == false )
        {
            StringBuilder<constant::buffer::kMax256> failure;
            failure.appendFormat( "Store %#", message );
            context.recordFailure( step, failure.view() );
            return;
        }
        const string name = step.readValidatedProperties<AutomationStoreParams>()._as;
        string       text = AutomationStepArgsUtil::makeValueText( value );
        // 여러 줄 글(오브젝트별 해시)은 로그에 통째로 싣지 않고 바이트 수만 적는다.
        if ( AutomationEvaluatorInternal::isMultiLine( text ) )
            SW_LOG_INFO_ID( "Automation.FrameStore", "[Scenario] frame %# store %# = <%# bytes of lines> (%#)", context.getFrameIndex(), name.c_str(), static_cast<uint64>( text.size() ), message.c_str() );
        else
            SW_LOG_INFO_ID( "Automation.FrameStore", "[Scenario] frame %# store %# = %# (%#)", context.getFrameIndex(), name.c_str(), text.c_str(), message.c_str() );
        _stored.set( name, std::move( text ) );
    }

    void AutomationEvaluator::runExpectLog( IAutomationStepContext& context, const AutomationStep& step )
    {
        const AutomationExpectLogParams          params = step.readValidatedProperties<AutomationExpectLogParams>();
        StringBuilder<constant::buffer::kMax256> targetBuilder;
        targetBuilder.append( string_view{ params._id } );
        if ( params._contains.empty() == false )
            targetBuilder.appendFormat( "' containing '%#", params._contains );
        const string target     = targetBuilder.toString();
        const uint32 matchCount = _logCapture.countLinesWithID( params._id, params._contains, params._since );
        if ( params._count.has_value() )
        {
            if ( matchCount != *params._count )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "ExpectLog id '%#' count == %#, got %#", target, *params._count, matchCount );
                context.recordFailure( step, textBuilder.view() );
            }
            return;
        }
        if ( matchCount < *params._atLeast )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "ExpectLog id '%#' count >= %#, got %#", target, *params._atLeast, matchCount );
            context.recordFailure( step, textBuilder.view() );
        }
    }

    void AutomationEvaluator::deferExpectImage( IAutomationStepContext& context, const AutomationStep& step )
    {
        const expected<AutomationStepArgsUtil::ExpectImageArgs> args = AutomationStepArgsUtil::parseExpectImage( step );
        if ( args.has_value() == false )
        {
            context.recordFailure( step, toString( args.error() ) ); // 검사 뒤 단계가 바뀌었다(핫 리로드)
            return;
        }
        // 골든은 백엔드마다 따로다(래스터 · 정밀도 차가 백엔드마다 다르다). 시나리오 안에서 백엔드를 바꿀 수 있어 단언하는 때의 백엔드를 쓴다.
        // 백엔드는 감시 값 `RHI.Backend`(App 의 교체기가 올린다)로 읽는다 — 판정이 RHI 를 직접 알지 않는다. 없으면(RHI 없는 호스트) 이미지 단언을 할 수 없다.
        const AutomationWatchRegistration* pBackendWatch = AutomationWatchRegistry::find( "RHI.Backend" );
        AutomationWatchValue               backendValue{};
        const bool                         bBackendRead = pBackendWatch != nullptr && pBackendWatch->_pFunction != nullptr && pBackendWatch->_pFunction( nullptr, backendValue );
        if ( bBackendRead == false )
        {
            context.recordFailure( step, "the RHI backend is unknown (watch RHI.Backend) - an image assertion needs a rendering host" );
            return;
        }
        // 골든 꼬리는 쿠킹 표의 명령줄 이름이다(`AutomationGoldenUtil::findBackendTag`) — 손으로 적은 표가 WebGPU 를 빠뜨려 그 골든을 뜰 수 없었다.
        const optional<RHIBackend>  backend    = tryParseEnum<RHIBackend>( backendValue._text ); // 감시 값은 열거자 이름이다
        const optional<string_view> backendTag = backend.has_value() ? AutomationGoldenUtil::findBackendTag( static_cast<uint32>( *backend ) ) : nullopt;
        if ( backendTag.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "the RHI backend '%#' is not in the cook table - no golden name for it", backendValue._text );
            context.recordFailure( step, text.view() );
            return;
        }
        _listDeferredImage.push_back( DeferredImageCheck{ &step, string( *backendTag ) } );
    }

    void AutomationEvaluator::deferExpectImagesDiffer( const AutomationStep& step )
    {
        _listDeferredImagesDiffer.push_back( &step );
    }

    void AutomationEvaluator::evaluateImagesDiffer( IAutomationStepContext& context, const AutomationStep& step )
    {
        const AutomationExpectImagesDifferParams params = step.readValidatedProperties<AutomationExpectImagesDifferParams>();
        if ( _goldenPolicy.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "could not compare the images: %#", toString( _goldenPolicy.error() ) );
            context.recordFailure( step, text.view() );
            return;
        }
        AutomationImageRegion region{};
        if ( params._region.empty() == false && AutomationImage::tryParseRegion( params._region, region ) == false )
        {
            // 검사 뒤 단계가 바뀌었다(핫 리로드)
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "could not compare the images: the region is not x0,y0,x1,y1 - %#", params._region );
            context.recordFailure( step, text.view() );
            return;
        }
        const auto loadReduced = [&]( const string& file, RHISurfaceTransform rotation )
        { return AutomationImage::loadPpm( context.resolveOutputPath( file ) ).and_then( [&]( const AutomationImage& loaded )
          {
              const AutomationImage image = AutomationImage::unrotate( loaded, rotation );
              return AutomationImage::reduce( image, region, params._bFullResolution ? image._width : AutomationImage::kGoldenMaxWidth );
          } ); };
        const expected<AutomationImage>           reducedFirst  = loadReduced( params._first, RHISurfaceTransform::Identity );
        const expected<AutomationImage>           reducedSecond = reducedFirst.has_value() ? loadReduced( params._second, params._secondRotation ) : reducedFirst;
        const expected<AutomationImageDifference> compared =
            reducedSecond.and_then( [&]( const AutomationImage& second )
        { return AutomationImage::compare( *reducedFirst, second, _goldenPolicy->_measure ); } );
        if ( compared.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "could not compare the images: %#", toString( compared.error() ) );
            context.recordFailure( step, text.view() );
            return;
        }
        const AutomationImageDifference&         difference = *compared;
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "%# vs %#: %#%% differing (at least %#%%)", params._first, params._second, to_string( difference._differingFraction * constant::ratio::kPercent<float64> ),
                           to_string( static_cast<float64>( params._minDiffering ) * constant::ratio::kPercent<float64> ) );
        SW_LOG_INFO_ID( "Automation.ImagesDiffer", "[Scenario] image %#", line.c_str() );
        _listMetricLine.emplace_back( line.view() );
        if ( difference._differingFraction < static_cast<float64>( params._minDiffering ) )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "the field did not change the picture - %#", line.view() );
            context.recordFailure( step, text.view() );
        }
        if ( difference._differingFraction > static_cast<float64>( params._maxDiffering ) )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "the field changed the picture more than allowed (at most %#%%) - %#", to_string( static_cast<float64>( params._maxDiffering ) * constant::ratio::kPercent<float64> ),
                               line.view() );
            context.recordFailure( step, text.view() );
        }
    }

    void AutomationEvaluator::deferExpectAtMost( const AutomationStep& step, string description, float64 limit, shared_ptr<const AutomationDeferredValue> pValue )
    {
        SW_ASSERT( pValue != nullptr );
        _listDeferredAtMost.push_back( DeferredAtMostCheck{ &step, std::move( pValue ), std::move( description ), limit } );
    }

    void AutomationEvaluator::evaluateDeferred( IAutomationStepContext& context )
    {
        for ( const DeferredImageCheck& check : _listDeferredImage )
        {
            evaluateImage( context, *check._pStep, check._backendTag );
        }
        _listDeferredImage.clear();

        for ( const AutomationStep* const pStep : _listDeferredImagesDiffer )
        {
            evaluateImagesDiffer( context, *pStep );
        }
        _listDeferredImagesDiffer.clear();

        for ( const DeferredAtMostCheck& check : _listDeferredAtMost )
        {
            float64                                  value = 0.0;
            const AsyncLoadState                     state = check._pValue->findValue( value );
            StringBuilder<constant::buffer::kMax256> text;
            if ( state == AsyncLoadState::Pending )
                text.appendFormat( "%#: the value was never measured (background work did not finish)", check._description );
            else if ( state == AsyncLoadState::Failed )
                text.appendFormat( "%#: the value could not be measured", check._description );
            else if ( value > check._limit )
                text.appendFormat( "%#, got %#", check._description, to_string( value ) );
            if ( text.size() != 0 )
                context.recordFailure( *check._pStep, text.view() );
        }
        _listDeferredAtMost.clear();
    }

    void AutomationEvaluator::evaluateImage( IAutomationStepContext& context, const AutomationStep& step, string_view backendTag )
    {
        const expected<AutomationStepArgsUtil::ExpectImageArgs> parsedArgs = AutomationStepArgsUtil::parseExpectImage( step );
        if ( parsedArgs.has_value() == false )
        {
            context.recordFailure( step, toString( parsedArgs.error() ) ); // 미룰 때 읽혔다 — 그 뒤 단계가 바뀌었다(핫 리로드)
            return;
        }
        if ( _goldenPolicy.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "could not judge the image: %#", toString( _goldenPolicy.error() ) );
            context.recordFailure( step, text.view() );
            return;
        }
        if ( _goldenWriteMode.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "could not judge the image: %#", toString( _goldenWriteMode.error() ) );
            context.recordFailure( step, text.view() );
            return;
        }
        const AutomationGoldenPolicy&                  policy = *_goldenPolicy;
        const AutomationStepArgsUtil::ExpectImageArgs& args   = *parsedArgs;
        const AutomationGoldenLimits                   limits = args.resolveLimits( policy._limits );
        const string                                   file   = step.readValidatedProperties<AutomationExpectImageParams>()._file;
        const expected<AutomationImage>                loaded =
            AutomationImage::loadPpm( context.resolveOutputPath( file ) ).and_then( [&]( const AutomationImage& image )
        { return AutomationImage::reduce( image, args._region, AutomationImage::kGoldenMaxWidth ); } );
        if ( loaded.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "could not read the image: %#", toString( loaded.error() ) );
            context.recordFailure( step, text.view() );
            return;
        }
        const AutomationImage& reduced  = *loaded;
        const string           goldenID = AutomationGoldenUtil::makeGoldenID( _goldenFolderID, _goldenPrefix, args._golden, backendTag, AutomationGoldenUtil::getPlatformTag() );
        // 골든은 소스 트리의 픽스처 도메인에만 있다 — 붙지 않은 실행(패키지 · 붙이기 실패)에서 "골든 없음" 으로 지면 기록하라는 엉뚱한 안내가 된다.
        if ( engine::getSubsystem<AssetPaths>().isMountedDiskDomainID( goldenID ) == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "그림을 판정하지 못했다: 골든은 소스 트리의 '%#' 에 있는데 이 실행은 그 폴더를 붙이지 못했다", kAutomationFixtureFolder );
            context.recordFailure( step, text.view() );
            return;
        }
        // 골든은 처음 가리킨 단언의 것이다 — 같은 골든을 허용치를 바꿔 다시 대조하는 단언(업스케일한 장을 배율 1 골든에 견주기)은 대조만 하고 쓰지 않는다.
        // 기록 실행에서 뒤 단언이 잘린 그림으로 원본 골든을 덮었다(temporalupscale_native). 영역이 다르면 골든과 같은 화면이 아니라 견줄 수 없다.
        const auto owner       = std::find_if( _listReferencedGolden.begin(), _listReferencedGolden.end(), [&]( const ReferencedGolden& referenced )
              { return referenced._goldenID == goldenID; } );
        const bool bOwnsGolden = owner == _listReferencedGolden.end();
        const bool bRegionDiffers =
            bOwnsGolden == false && ( owner->_region._x0 != args._region._x0 || owner->_region._y0 != args._region._y0 || owner->_region._x1 != args._region._x1 || owner->_region._y1 != args._region._y1 );
        if ( bOwnsGolden )
        {
            _listReferencedGolden.push_back( ReferencedGolden{ goldenID, args._region } );
        }
        else if ( bRegionDiffers )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "golden %# is the region of an earlier assertion - a second assertion on it must use the same region", goldenID );
            context.recordFailure( step, text.view() );
            return;
        }
        const test::BaselineWriteMode   recording = bOwnsGolden ? *_goldenWriteMode : test::BaselineWriteMode::Off;
        vector<uint8>                   listBytes;
        const bool                      bGoldenExists = AssetIO::hasAsset( AssetID{ goldenID } );
        const expected<AutomationImage> golden =
            bGoldenExists == false                                                           ? expected<AutomationImage>( unexpected( Error{ ErrorKind::NotFound, "no golden yet", goldenID } ) )
            : AssetIO::readBinaryAsset( AssetID{ goldenID }, ByteRange::whole(), listBytes ) ? AutomationImage::parsePpm( listBytes.data(), listBytes.size() )
                                                                                             : expected<AutomationImage>( unexpected( Error{ ErrorKind::ExternalFailure, "could not read the golden", goldenID } ) );
        const expected<AutomationImageDifference> compared =
            golden.and_then( [&]( const AutomationImage& goldenImage )
        { return AutomationImage::compare( reduced, goldenImage, policy._measure ); } );
        const bool                               bCompared  = compared.has_value();
        const ReadResult                         goldenRead = bGoldenExists == false ? ReadResult::Missing : golden.has_value() ? ReadResult::Read
                                                                                                                                : ReadResult::Invalid;
        const AutomationImageDifference          difference = bCompared ? *compared : AutomationImageDifference{};
        const GoldenResult                       evaluation = bCompared ? AutomationGoldenUtil::evaluate( difference, limits, policy._nearLimitRatio ) : GoldenResult::SizeChanged;
        StringBuilder<constant::buffer::kMax512> lineBuilder;
        if ( bCompared )
        {
            // 판정 이름은 switch 로 — 판정을 더하고 이름을 빠뜨리면 컴파일이 멈춘다(`-Wswitch`).
            const auto getResultName = []( GoldenResult result ) -> const utf8*
            {
                switch ( result )
                {
                    case GoldenResult::Pass:
                        return "pass";
                    case GoldenResult::PassNearLimit:
                        return "pass near limit";
                    case GoldenResult::Fail:
                        return "fail";
                    case GoldenResult::SizeChanged:
                        return "size changed";
                }
                return "";
            };
            lineBuilder.appendFormat( "%# vs %#: %#%% differing (at most %#%%), mean distance %# (at most %#), largest deep region %# px (at most %#) - %#", file, goldenID,
                                      to_string( difference._differingFraction * constant::ratio::kPercent<float64> ),
                                      to_string( limits._maxDifferingFraction * constant::ratio::kPercent<float64> ),
                                      to_string( difference._meanDistance ), to_string( limits._maxMeanDistance ),
                                      difference._largestDeepRegionPixels, limits._maxDeepRegionPixels, getResultName( evaluation ) );
        }
        const string line = lineBuilder.toString();
        if ( bCompared )
        {
            SW_LOG_INFO_ID( "Automation.Image", "[Scenario] image %#", line.c_str() );
            _listMetricLine.push_back( line );
            // 모두 쓰는 기록 실행은 앞 골든과의 차이라 같은 골든의 실행 사이 흔들림이 아니다 — 있는 골든을 덮지 않는 실행만 모은다.
            if ( *_goldenWriteMode != test::BaselineWriteMode::All )
                _listGoldenSample.push_back( AutomationGoldenSample{ goldenID, difference, limits } );
        }
        switch ( AutomationGoldenUtil::decide( goldenRead, evaluation, recording ) )
        {
            case GoldenAction::Keep:
            {
                return;
            }
            case GoldenAction::KeepNearLimit:
            {
                // 실행기가 선언한 id 라 로그 게이트가 세지 않는다(`AutomationLogPolicy::kArrRunnerDeclaredID`). 판정 대상의 결함이 아니라 골든의 여유 문제라 시나리오를
                // 지게 하지 않는다. 경고 id 로 묶음 끝 로그 분류에, 보고의 `nearLimitGoldens[]` 에 남겨 기록 모드로 다시 뜨게 한다.
                SW_LOG_WARNING_ID( "Automation.GoldenNearLimit", "[Scenario] golden near its limit - record it again with -scenario-update-golden: %#", line.c_str() );
                _listNearLimitGolden.push_back( line );
                return;
            }
            case GoldenAction::Write:
            {
                writeGolden( context, step, reduced, goldenID, backendTag, AutomationGoldenUtil::describeWriteReason( goldenRead, evaluation ), bCompared ? &difference : nullptr, limits );
                return;
            }
            case GoldenAction::WriteMissing:
            {
                // 처음 쓴 골든은 아직 사람이 보지 않았다 — 지고 보고의 `updatedGoldens` 에 남아, 그림을 보고 커밋한 뒤 기록 없이 다시 돌려 통과해야 한다.
                writeGolden( context, step, reduced, goldenID, backendTag, AutomationGoldenUtil::describeWriteReason( goldenRead, evaluation ), nullptr, limits );
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "no golden %# yet - recorded it now; review the image, commit it and run again without recording", goldenID );
                addFailure( step, text.view(), AutomationFailureKind::MissingBaseline );
                return;
            }
            case GoldenAction::FailMissing:
            {
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "no golden %# yet - run with -scenario-record-missing-golden and review the image", goldenID );
                addFailure( step, text.view(), AutomationFailureKind::MissingBaseline );
                return;
            }
            case GoldenAction::FailUnreadable:
            {
                context.recordFailure( step, toString( compared.error() ) );
                return;
            }
            case GoldenAction::Fail:
            {
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "differs from its golden: %#", line );
                addFailure( step, text.view(), AutomationFailureKind::GoldenMismatch );
                // 그림이 어긋난 자리에서 GPU 정점을 CPU 정점과 견준다(결과는 로그) — 깨진 정점은 그 메시가 사라질 때까지만 남는다.
                if ( RenderDebugRegistrySubsystem* const pRenderDebug = engine::findSubsystem<RenderDebugRegistrySubsystem>() )
                    pRenderDebug->getMeshVertexCheckRequest().request();
                return;
            }
        }
    }

    void AutomationEvaluator::writeGolden( IAutomationStepContext& context, const AutomationStep& step, const AutomationImage& image, const string& goldenID, string_view backendTag, const utf8* pReason,
                                           const AutomationImageDifference* pPrevious, const AutomationGoldenLimits& limits )
    {
        // 골든 쓰기는 이 모드에서만 연다(`AutomationScratch` 의 쓰기 문 — 평소에는 추적 중인 `Test/` 에 쓰지 못한다). 쓴 파일은 보고에 남아 리뷰한다.
        if ( _recordingCommit.empty() )
        {
            const expected<string> commit = AutomationGoldenUtil::findRecordingCommit();
            if ( commit.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "could not write the golden %#: %#", goldenID, toString( commit.error() ) );
                context.recordFailure( step, text.view() );
                return;
            }
            _recordingCommit = *commit;
        }
        AutomationGoldenMeta meta;
        meta._scenarioID              = _goldenScenarioID;
        meta._backendTag              = string( backendTag );
        const string_view platformTag = AutomationGoldenUtil::getPlatformTag();
        meta._platform                = platformTag.empty() ? string( "windows" ) : string( platformTag.substr( 1 ) ); // 앞의 점을 뺀다
        meta._commit                  = _recordingCommit;
        meta._recordedUnixMs          = WallClock::nowUnixMilliseconds().count();
        meta._reason                  = pReason;
        meta._bMeasured               = pPrevious != nullptr;
        meta._difference              = pPrevious != nullptr ? *pPrevious : AutomationImageDifference{};
        meta._limits                  = limits;
        meta._width                   = image._width;
        meta._height                  = image._height;
        vector<uint8> listEncoded;
        AutomationImage::encodePpm( image, listEncoded );
        const optional<DiskPath> imagePath = engine::getSubsystem<AssetPaths>().toDiskPath( goldenID );
        const optional<DiskPath> metaPath  = engine::getSubsystem<AssetPaths>().toDiskPath( AutomationGoldenUtil::makeMetaID( goldenID ) );
        bool                     bWritten  = imagePath.has_value() && metaPath.has_value();
        if ( bWritten )
        {
            const AbsolutePath writableImage = DevToolsAssetWriteAccess::toWritablePath( *imagePath );
            bWritten                         = FileUtil::writeFile( writableImage, listEncoded.data(), listEncoded.size() ).has_value() &&
                       FileUtil::writeFile( DevToolsAssetWriteAccess::toWritablePath( *metaPath ), AutomationGoldenUtil::makeMetaText( meta ) ).has_value();
        }
        if ( bWritten == false )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "could not write the golden %#", goldenID );
            context.recordFailure( step, text.view() );
            return;
        }
        SW_LOG_INFO_ID( "Automation.Golden", "[Scenario] golden written (%#) %#", pReason, goldenID.c_str() );
        _listUpdatedGolden.push_back( goldenID );
    }

    optional<string> AutomationEvaluator::applyLogCheck( AutomationResult result )
    {
        AutomationLogCheckResult     evaluation    = _logCapture.evaluateLines( *_pLogPolicy );
        LocalizationSubsystem* const pLocalization = engine::findSubsystem<LocalizationSubsystem>(); // 묶이기 전이면 nullptr
        if ( pLocalization != nullptr )
        {
            for ( const string& key : pLocalization->getMissingKeys() )
            {
                StringBuilder<constant::buffer::kMax256> line;
                line.appendFormat( "Missing localized text for key '%#'", key );
                const bool bAlreadySeen = _logCapture.containsLine( line.view() ); // 시나리오 구간에 남은 경고 줄은 위에서 이미 셌다
                // 시나리오 앞에 남은 같은 사건(`LocalizationSubsystem` 의 `Localization.MissingKey` 줄)이다 — 같은 id 로 판정한다
                const LogCheckResult result   = _pLogPolicy->classify( LogLevel::Warning, "Localization.MissingKey" );
                const bool           bAllowed = result == LogCheckResult::Declared || result == LogCheckResult::Allowed;
                if ( bAlreadySeen || bAllowed )
                    continue;
                ++evaluation._notAllowedCount;
                StringBuilder<constant::buffer::kMax256> unhandled;
                unhandled.appendFormat( "[Warning] [LocalizationSubsystem] (id=Localization.MissingKey) %# (before the scenario started)", line.view() );
                evaluation._listUnhandled.emplace_back( unhandled.view() );
            }
        }
        _listAllowedLogID = std::move( evaluation._listAllowedID );
        if ( evaluation.hasUnhandled() == false )
            return nullopt;
        _listUnhandledLog = std::move( evaluation._listUnhandled );
        // 이미 진 실행은 결과를 바꾸지 않는다(원인은 단언 · 시한이다). 줄은 보고의 `unhandledLogs` 에만 남겨, 진 보고도 경고 · 오류 줄을 숨기지 않게 한다.
        if ( result != AutomationResult::Passed )
            return nullopt;
        for ( const string& line : _listUnhandledLog )
        {
            StringBuilder<constant::buffer::kMax256> failure;
            failure.appendFormat( "unhandled log: %#", line );
            _listFailure.emplace_back( failure.view() );
        }
        StringBuilder<constant::buffer::kMax512> summary;
        summary.appendFormat( "%# unhandled Warning/Error log line(s), %#"
                              " without a log id - fix the cause, declare the line with <ExpectLog>, or allow its log id in this scenario with <AllowLog id=\"...\" reason=\"...\"/>"
                              " (a line without a log id needs SW_LOG_WARNING_ID / SW_LOG_ERROR_ID first)",
                              static_cast<uint32>( _listUnhandledLog.size() ), evaluation._missingIDCount );
        return summary.toString();
    }

    void AutomationEvaluator::addFailure( const AutomationStep& step, string_view message, AutomationFailureKind kind )
    {
        if ( _listFailure.empty() )
            _firstFailureKind = kind;
        StringBuilder<constant::buffer::kMax256> lineBuilder;
        lineBuilder.appendFormat( "%#: %#", step.describe(), message );
        string line = lineBuilder.toString();
        SW_LOG_WARNING_ID( "Automation.EvaluationWarning", "[Scenario] %#", line.c_str() );
        _listFailure.push_back( std::move( line ) );
    }

    void AutomationEvaluator::prepare( const AutomationScenario& scenario )
    {
        _pLogPolicy->prepare( scenario );
        prepareWatches( scenario );                                                             // 판정기는 실행 하나에 한 번 준비한다(실행기를 단계마다 새로 짓는다) — 모은 목록을 비우지 않는다
        _goldenPolicy     = ConfigSubsystem::readConfig( AutomationGoldenPolicy::kConfigFile ); // 이미지 단언이 없는 시나리오는 오류를 쓰지 않는다 — 단언이 그 이유로 진다
        _goldenFolderID   = AutomationGoldenUtil::makeGoldenFolderID( scenario.getSourcePath() );
        _goldenPrefix     = scenario.getName();
        _goldenScenarioID = scenario.getSourcePath();
        _goldenWriteMode  = AutomationGoldenUtil::readWriteMode(); // 두 깃발을 함께 줬으면 이미지 단언마다 그 이유로 진다(정책 파일과 같은 길)
        _logCapture.start();
    }

    // 감시 값 단계 둘의 스키마다(`Expect` 는 이 파일, `WaitUntil` 은 실행기가 부른다).
    template bool AutomationEvaluator::compareWatch<AutomationExpectParams>( const IAutomationStepContext& context, const AutomationStep& step, AutomationWatchText text, bool& outMatched,
                                                                             string& outMessage ) const;
    template bool AutomationEvaluator::compareWatch<AutomationWaitUntilParams>( const IAutomationStepContext& context, const AutomationStep& step, AutomationWatchText text, bool& outMatched,
                                                                                string& outMessage ) const;
} // namespace sw
