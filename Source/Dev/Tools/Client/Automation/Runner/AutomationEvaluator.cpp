#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationEvaluator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "Dev/Tools/Asset/AssetReferenceFields.h"
#include "Dev/Tools/Automation/AutomationRunnerParams.h"
#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCodeUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunTitleTracker.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationEnvironmentSteps.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationStepValidation.h"
#include "Dev/Tools/Client/Render/RenderDebugRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DevToolsAssetWriteKey.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/RHIBackend.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        // 로그 판정이 읽는 빠진 현지화 키의 기록.
        template <typename TName>
        constexpr UnboundPrivateField kEvaluatorField{};
        template <>
        constexpr PrivateField<&LocalizationSubsystem::_missingKeys> kEvaluatorField<struct MissingLocalizationKeys>{};

        /** @brief 비교 하나를 판정하는 입력입니다. */
        struct AutomationWatchCheck
        {
            const AutomationExpectParams&         _params;
            const AutomationWatchValue&           _value;
            const AutomationEvaluator::TextStore& _stored;
            const string&                         _operand;   ///< 비교 칸에 적힌 글
            const string&                         _valueText; ///< 감시 값 글(수 비교는 글을 지을 때만 있다)
            const string&                         _subject;   ///< 실패 · 확인 글의 머리
            bool                                  _bBuild{ false };
        };

        /** @brief 실행 함수(`compare*`)가 낸 판정입니다. 글은 `_bBuild` 일 때만 짓는다. */
        struct AutomationWatchResult
        {
            string _message{}; ///< 채우면 그대로 낸다
            string _rule{};    ///< 채우면 부른 쪽이 `<대상> <_rule>, got <값>` 을 짓는다
            bool   _bEvaluated{ false };
            bool   _bMatched{ false };
        };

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
                        if ( VectorUtil::contains( listOther, line ) )
                            continue;
                        if ( differing < kMaxShownLines )
                            lines.appendFormat( "%#%# '%#'", differing == 0 ? "" : ", ", pSide, line );
                        ++differing;
                    }
                };
                appendOnlyIn( listStored, listValue, "stored only" );
                const uint32 storedOnly = differing; // 기억한 줄 수와 견줄 것은 기억한 쪽에서 사라진 줄뿐이다 — 새 줄까지 더하면 "2 of 1 stored line(s)" 이 나온다
                appendOnlyIn( listValue, listStored, "now only" );
                StringBuilder<constant::buffer::kMax1024> text;
                text.appendFormat( "%# of %# stored line(s) differ, %# line(s) are new", storedOnly, static_cast<uint64>( listStored.size() ), differing - storedOnly );
                if ( differing > 0 )
                    text.appendFormat( ": %#", lines.view() );
                return text.toString();
            }

            /** @brief 서식 글을 짓습니다. 서식 인자 평가도 `_bBuild` 안에 두고 부른다. */
            template <typename... Args>
            static string formatText( const utf8* pFormat, const Args&... args )
            {
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( pFormat, args... );
                return builder.toString();
            }

            /** @brief `sameAs` · `differsFrom` 의 공통 부분입니다. */
            static AutomationWatchResult compareStored( const AutomationWatchCheck& check, bool bSameAs )
            {
                AutomationWatchResult result{};
                // 기억한 값과는 글 그대로 비교한다 — 64 비트 해시 같은 값이 수 비교(float32)에서 뭉개지지 않는다.
                const string& name    = check._operand;
                const string* pStored = check._stored.find( name );
                if ( pStored == nullptr )
                {
                    if ( check._bBuild )
                        result._message = formatText( "%#: nothing was stored as '%#' (add <Store as=\"%#\"> before this step)", check._subject, name, name );
                    return result;
                }
                bool bSame = check._valueText == *pStored;
                // 허용 폭을 주면 수로 견준다 — 지난 프레임 포즈 같은 실수는 같은 상태여도 끝자리가 다르다(글 비교는 해시처럼 끝자리까지 같아야 하는 값에 쓴다).
                if ( check._params._tolerance.has_value() )
                {
                    const float32 tolerance  = *check._params._tolerance;
                    float32       remembered = 0.0f;
                    if ( check._value._bText || StringUtil::parseFloat( string_view{ *pStored }, remembered ) == false )
                    {
                        if ( check._bBuild )
                            result._message = formatText( "%#: tolerance compares numbers, but '%#' ('%#') or the value (%#) is not a number", check._subject, name, *pStored, check._valueText );
                        return result;
                    }
                    bSame = MathUtil::abs( check._value._number - static_cast<float64>( remembered ) ) <= static_cast<float64>( tolerance );
                }
                result._bMatched = bSameAs ? bSame : bSame == false;
                if ( check._bBuild == false )
                {
                    result._bEvaluated = true;
                    return result;
                }
                const utf8* pRule = bSameAs ? " same as " : " differs from ";
                if ( isMultiLine( check._valueText ) || isMultiLine( *pStored ) )
                    result._message = formatText( "%#%#%#, %#", check._subject, pRule, name, bSame ? string( "the text is the same" ) : describeLineDifference( *pStored, check._valueText ) );
                else
                    result._message = formatText( "%#%#%# ('%#'), got %#", check._subject, pRule, name, *pStored, check._valueText );
                result._bEvaluated = true;
                return result;
            }

            static AutomationWatchResult compareSameAs( const AutomationWatchCheck& check ) { return compareStored( check, true ); }
            static AutomationWatchResult compareDiffersFrom( const AutomationWatchCheck& check ) { return compareStored( check, false ); }

            static AutomationWatchResult compareNegated( const AutomationWatchCheck& check )
            {
                AutomationWatchResult result{};
                // 기억한 수의 부호를 뒤집은 값과 허용 폭 안이다(미러가 좌우 본의 X 를 뒤집었는지). 수끼리 보므로 글 비교(sameAs)의 자릿수 차이에 지지 않는다.
                const string& name       = check._operand;
                const string* pStored    = check._stored.find( name );
                float32       remembered = 0.0f;
                if ( pStored == nullptr || StringUtil::parseFloat( string_view{ *pStored }, remembered ) == false )
                {
                    if ( check._bBuild )
                        result._message = formatText( "%#: no number was remembered as '%#' (add <Remember as=\"%#\"> on a number watch before this step)", check._subject, name, name );
                    return result;
                }
                const float32 tolerance = check._params._tolerance.value_or( MathUtil::kLooseEpsilon );
                result._bMatched        = MathUtil::abs( check._value._number + static_cast<float64>( remembered ) ) <= static_cast<float64>( tolerance );
                if ( check._bBuild )
                    result._message = formatText( "%# opposite of %# ('%#'), got %#", check._subject, name, *pStored, check._valueText );
                result._bEvaluated = true;
                return result;
            }

            static AutomationWatchResult compareIncreaseBy( const AutomationWatchCheck& check )
            {
                AutomationWatchResult result{};
                // 기억한 수에서 increaseBy 이상 늘었다(그린 프레임 수 같은 누적 값 — "앞으로 N 장 더" 를 고정 대기 대신 센다).
                const string* const pIncreaseFrom = check._params._increaseFrom.has_value() ? &*check._params._increaseFrom : nullptr;
                if ( pIncreaseFrom == nullptr )
                {
                    if ( check._bBuild )
                        result._message = "increaseBy needs increaseFrom"; // 검사가 짝을 본다 — 단계가 바뀌었다(핫 리로드)
                    return result;
                }
                const string*        pStored       = check._stored.find( *pIncreaseFrom );
                const expected<bool> increaseMatch = AutomationStepArgsUtil::matchesIncrease( check._params, check._value._number, pStored );
                if ( increaseMatch.has_value() == false )
                {
                    if ( check._bBuild )
                        result._message = formatText( "%# (increaseFrom '%#'): %#", check._subject, *pIncreaseFrom, StringUtil::toString( increaseMatch.error() ) );
                    return result;
                }
                result._bMatched = *increaseMatch;
                if ( check._bBuild )
                    result._message = formatText( "%# increase by %# from %# ('%#'), got %#", check._subject, check._operand, *pIncreaseFrom, *pStored, check._valueText );
                result._bEvaluated = true;
                return result;
            }

            static AutomationWatchResult compareIs( const AutomationWatchCheck& check )
            {
                AutomationWatchResult result{};
                result._bMatched = check._valueText == check._operand;
                if ( check._bBuild )
                    result._rule = formatText( "is '%#'", check._operand );
                result._bEvaluated = true;
                return result;
            }

            static AutomationWatchResult compareIsAsset( const AutomationWatchCheck& check )
            {
                AutomationWatchResult result{};
                // 경로 칸(`DataPath`)이라 GUID 를 지금 경로로 푼 글이 `_operand` 다.
                result._bMatched = check._valueText == check._operand;
                if ( check._bBuild )
                    result._rule = formatText( "is asset '%#'", check._operand );
                result._bEvaluated = true;
                return result;
            }

            static AutomationWatchResult compareChoices( const AutomationWatchCheck& check )
            {
                AutomationWatchResult result{};
                // 쉼표로 가른 글 가운데 하나다(앞뒤 공백을 뗀다) — 열거 감시가 여러 상태 중 어디로든 끝날 수 있을 때(준비됨 또는 실패) 번호 크기 비교 대신 쓴다.
                for ( const string_view choice : StringUtil::split( check._operand, ",", StringUtil::kSplitTrimDropEmpty ) )
                {
                    result._bMatched = result._bMatched || string_view{ check._valueText } == choice;
                }
                if ( check._bBuild )
                    result._rule = formatText( "is one of '%#'", check._operand );
                result._bEvaluated = true;
                return result;
            }

            static AutomationWatchResult compareNumber( const AutomationWatchCheck& check )
            {
                AutomationWatchResult                                    result{};
                const expected<AutomationStepArgsUtil::NumberComparison> number = AutomationStepArgsUtil::parseNumberComparison( check._params, MathUtil::kLooseEpsilon );
                if ( number.has_value() == false )
                {
                    if ( check._bBuild )
                        result._message = StringUtil::toString( number.error() ); // 검사 뒤 단계가 바뀌었다(핫 리로드)
                    return result;
                }
                result._bMatched = AutomationStepArgsUtil::matchesNumber( *number, check._value._number );
                if ( check._bBuild )
                    AutomationStepArgsUtil::writeNumberRule( *number, result._rule );
                result._bEvaluated = true;
                return result;
            }

            /** @brief 비교별 실행 함수입니다(`WatchRule` 차례 — 열거자와 같은 목록에서 나온다). */
            static constexpr AutomationWatchResult ( *kWatchComparers[] )( const AutomationWatchCheck& ) = {
#define SW_AUTOMATION_WATCH_RULE_COMPARE( id, name, Type, bText, numberRule, numberMatch, validator, comparer, propertyArguments ) comparer,
                SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_COMPARE )
#undef SW_AUTOMATION_WATCH_RULE_COMPARE
            };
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
        , _goldenPolicy{ unexpected( Error{ Error::Type::NotFound, "the golden policy is read when a scenario starts" } ) }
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
        if ( compareWatch( context, step.readValidatedProperties<AutomationExpectParams>(), AutomationWatchText::Build, bMatched, message ) == false )
            context.recordFailure( step, message );
        else if ( bMatched == false )
            context.recordFailureFormat( step, "Expect %#", message );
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
            const string reason = outValue._bText && outValue.getText().empty() == false ? outValue.getText() : string( "no target in the scene" );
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

    bool AutomationEvaluator::compareWatch( const IAutomationStepContext& context, const AutomationExpectParams& params, AutomationWatchText text, bool& outbMatched, string& outMessage ) const
    {
        using Internal = AutomationStepArgsUtil;
        AutomationWatchValue value{};
        outbMatched = false;
        if ( readWatchValue( context, params._watch, params._target, params._key, text, value, outMessage ) == false )
            return false;
        const bool                                bBuild     = text == AutomationWatchText::Build;
        const expected<Internal::WatchComparison> comparison = Internal::findWatchComparison( params );
        if ( comparison.has_value() == false )
        {
            if ( bBuild )
                outMessage = StringUtil::toString( comparison.error() ); // 검사 뒤 단계가 바뀌었다(핫 리로드)
            return false;
        }
        // 수 비교는 값 글이 글 짓기에만 든다. 글 비교는 값 글로 견준다.
        const bool   bNeedsValueText = bBuild || Internal::isTextComparison( comparison->_rule );
        const string valueText       = bNeedsValueText ? Internal::makeValueText( value ) : string{};
        const string subject         = bBuild ? outMessage : string{};
        if ( Internal::isTextComparison( comparison->_rule ) == false && value._bText )
        {
            if ( bBuild )
                outMessage = AutomationEvaluatorInternal::formatText( "%# is text ('%#') - compare it with is=\"…\"", subject, value.getText() );
            return false;
        }
        const AutomationWatchCheck  check{ params, value, _stored, *comparison->_pOperand, valueText, subject, bBuild };
        const AutomationWatchResult result = AutomationEvaluatorInternal::kWatchComparers[static_cast<size_t>( comparison->_rule )]( check );
        if ( result._message.empty() == false )
            outMessage = result._message;
        if ( result._bEvaluated == false )
            return false;
        outbMatched = result._bMatched;
        if ( bBuild && result._rule.empty() == false )
            outMessage = AutomationEvaluatorInternal::formatText( "%# %#, got %#", subject, result._rule, valueText );
        return true;
    }

    void AutomationEvaluator::prepareWatches( const AutomationScenario& scenario )
    {
        for ( const AutomationStep& step : scenario.getSteps() )
        {
            // 앞 프레임의 값 이력을 읽는 단계(`_bReadsFrameHistory`)의 감시 값을 프레임마다 모은다.
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._type );
            const bool                        bHistory      = pRegistration != nullptr && pRegistration->_bReadsFrameHistory;
            if ( bHistory == false )
                continue;
            const expected<AutomationRecordParams> params = step.readPart<AutomationRecordParams>();
            if ( params.has_value() == false )
                continue; // 감시 값이 없는 단계(측정 구간)
            WatchHistory watch{};
            watch._watch  = params->_watch;
            watch._target = params->_target;
            watch._key    = params->_key;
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
        if ( params._is.has_value() )
        {
            listWant.push_back( *params._is );
        }
        else
        {
            // `sequence` 는 쉼표로 가른 값 목록이다(앞뒤 공백을 떼고 빈 항목은 버린다).
            listWant = StringUtil::splitToStrings( params._sequence.value_or( string{} ), ",", StringUtil::kSplitTrimDropEmpty );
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
        const AutomationRecordParams params = step.readValidatedProperties<AutomationRecordParams>();
        AutomationWatchValue         value{};
        string                       message;
        if ( readWatchValue( context, params._watch, params._target, params._key, AutomationWatchText::Build, value, message ) == false )
        {
            context.recordFailureFormat( step, "Record %#", message );
            return;
        }
        // 읽기가 통과했으니 등록이 있다. 측정값 표지를 칸에 실어 부모(백엔드별 실행)가 등록을 찾지 않고 가른다
        const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::findRegistrationForStep( step );
        AutomationRecord                   record{ std::move( message ), AutomationStepArgsUtil::makeValueText( value ), context.getFrameIndex(),
                                                   pRegistration != nullptr && pRegistration->_bMeasured };
        SW_LOG_INFO_ID( "Automation.Record", "[Scenario] record frame %# %#%# = %#", record._frame, record._watch, record._bMeasured ? " (measured)" : "", record._value );
        _listRecord.push_back( std::move( record ) );
    }

    void AutomationEvaluator::runStore( IAutomationStepContext& context, const AutomationStep& step )
    {
        const AutomationStoreParams params = step.readValidatedProperties<AutomationStoreParams>();
        AutomationWatchValue        value{};
        string                      message;
        if ( readWatchValue( context, params._watch, params._target, params._key, AutomationWatchText::Build, value, message ) == false )
        {
            context.recordFailureFormat( step, "Store %#", message );
            return;
        }
        const string name = params._as;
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
        const AutomationExpectLogParams params = step.readValidatedProperties<AutomationExpectLogParams>();
        // `contains` 안의 `guid:` 참조는 지금 경로로 바꿔 견준다 — 로그는 경로를 적고, 시나리오는 옮겨도 낡지 않게 정체성을 적는다.
        const expected<string> contains = AssetReferenceFields::expandReferenceTexts( params._contains );
        if ( contains.has_value() == false )
        {
            context.recordFailureFormat( step, "ExpectLog id '%#' contains: %#", params._id, StringUtil::toString( contains.error() ) );
            return;
        }
        StringBuilder<constant::buffer::kMax256> targetBuilder;
        targetBuilder.append( string_view{ params._id } );
        if ( contains->empty() == false )
            targetBuilder.appendFormat( "' containing '%#", *contains );
        const string target     = targetBuilder.toString();
        const uint32 matchCount = _logCapture.countLinesWithID( params._id, *contains, params._since );
        if ( params._count.has_value() )
        {
            if ( matchCount != *params._count )
                context.recordFailureFormat( step, "ExpectLog id '%#' count == %#, got %#", target, *params._count, matchCount );
            return;
        }
        if ( matchCount < *params._atLeast )
            context.recordFailureFormat( step, "ExpectLog id '%#' count >= %#, got %#", target, *params._atLeast, matchCount );
    }

    void AutomationEvaluator::deferExpectImage( IAutomationStepContext& context, const AutomationStep& step )
    {
        const expected<AutomationStepArgsUtil::ExpectImageParams> args = AutomationStepArgsUtil::parseExpectImage( step );
        if ( args.has_value() == false )
        {
            context.recordFailure( step, StringUtil::toString( args.error() ) ); // 검사 뒤 단계가 바뀌었다(핫 리로드)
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
        const optional<RHIBackend>  backend    = EnumNameCache::tryParseEnum<RHIBackend>( backendValue.getText() ); // 감시 값은 열거자 이름이다
        const optional<string_view> backendTag = backend.has_value() ? AutomationGoldenUtil::findBackendTag( static_cast<uint32>( *backend ) ) : nullopt;
        if ( backendTag.has_value() == false )
        {
            context.recordFailureFormat( step, "the RHI backend '%#' is not in the cook table - no golden name for it", backendValue.getText() );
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
            context.recordFailureFormat( step, "could not compare the images: %#", StringUtil::toString( _goldenPolicy.error() ) );
            return;
        }
        AutomationImageRegion region{};
        if ( params._region.empty() == false && AutomationImage::tryParseRegion( params._region, region ) == false )
        {
            // 검사 뒤 단계가 바뀌었다(핫 리로드)
            context.recordFailureFormat( step, "could not compare the images: the region is not x0,y0,x1,y1 - %#", params._region );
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
            context.recordFailureFormat( step, "could not compare the images: %#", StringUtil::toString( compared.error() ) );
            return;
        }
        const AutomationImageDifference&         difference = *compared;
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "%# vs %#: %#%% differing (at least %#%%)", params._first, params._second, to_string( difference._differingFraction * constant::ratio::kPercent<float64> ),
                           to_string( static_cast<float64>( params._minDiffering ) * constant::ratio::kPercent<float64> ) );
        SW_LOG_INFO_ID( "Automation.ImagesDiffer", "[Scenario] image %#", line.c_str() );
        _listMetricLine.emplace_back( line.view() );
        if ( difference._differingFraction < static_cast<float64>( params._minDiffering ) )
            context.recordFailureFormat( step, "the field did not change the picture - %#", line.view() );
        if ( difference._differingFraction > static_cast<float64>( params._maxDiffering ) )
        {
            context.recordFailureFormat( step, "the field changed the picture more than allowed (at most %#%%) - %#",
                                         to_string( static_cast<float64>( params._maxDiffering ) * constant::ratio::kPercent<float64> ), line.view() );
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
        const expected<AutomationStepArgsUtil::ExpectImageParams> parsedArgs = AutomationStepArgsUtil::parseExpectImage( step );
        if ( parsedArgs.has_value() == false )
        {
            context.recordFailure( step, StringUtil::toString( parsedArgs.error() ) ); // 미룰 때 읽혔다 — 그 뒤 단계가 바뀌었다(핫 리로드)
            return;
        }
        if ( _goldenPolicy.has_value() == false )
        {
            context.recordFailureFormat( step, "could not judge the image: %#", StringUtil::toString( _goldenPolicy.error() ) );
            return;
        }
        if ( _goldenWriteMode.has_value() == false )
        {
            context.recordFailureFormat( step, "could not judge the image: %#", StringUtil::toString( _goldenWriteMode.error() ) );
            return;
        }
        const AutomationGoldenPolicy&                    policy = *_goldenPolicy;
        const AutomationStepArgsUtil::ExpectImageParams& args   = *parsedArgs;
        const AutomationGoldenLimits                     limits = args.resolveLimits( policy._limits );
        const string                                     file   = step.readValidatedProperties<AutomationExpectImageParams>()._file;
        const expected<AutomationImage>                  loaded =
            AutomationImage::loadPpm( context.resolveOutputPath( file ) ).and_then( [&]( const AutomationImage& image )
        { return AutomationImage::reduce( image, args._region, AutomationImage::kGoldenMaxWidth ); } );
        if ( loaded.has_value() == false )
        {
            context.recordFailureFormat( step, "could not read the image: %#", StringUtil::toString( loaded.error() ) );
            return;
        }
        const AutomationImage& reduced  = *loaded;
        const string           goldenID = AutomationGoldenUtil::makeGoldenID( _goldenFolderID, _goldenPrefix, args._golden, backendTag, AutomationGoldenUtil::getPlatformTag() );
        // 골든은 소스 트리의 픽스처 도메인에만 있다 — 붙지 않은 실행(패키지 · 붙이기 실패)에서 "골든 없음" 으로 지면 기록하라는 엉뚱한 안내가 된다.
        if ( engine::EngineScopeUtil::getSubsystem<AssetPaths>().isMountedDiskDomainID( goldenID ) == false )
        {
            context.recordFailureFormat( step, "그림을 판정하지 못했다: 골든은 소스 트리의 '%#' 에 있는데 이 실행은 그 폴더를 붙이지 못했다", kAutomationFixtureFolder );
            return;
        }
        // 골든은 처음 가리킨 단언의 것이다 — 같은 골든을 허용치를 바꿔 다시 대조하는 단언(업스케일한 장을 배율 1 골든에 견주기)은 대조만 하고 쓰지 않는다.
        // 기록 실행에서 뒤 단언이 잘린 그림으로 원본 골든을 덮었다(temporalupscale_native). 영역이 다르면 골든과 같은 화면이 아니라 견줄 수 없다.
        const ReferencedGolden* const pOwner      = VectorUtil::findIf( _listReferencedGolden, [&]( const ReferencedGolden& referenced )
        { return referenced._goldenID == goldenID; } );
        const bool                    bOwnsGolden = pOwner == nullptr;
        const bool                    bRegionDiffers =
            bOwnsGolden == false && ( pOwner->_region._x0 != args._region._x0 || pOwner->_region._y0 != args._region._y0 || pOwner->_region._x1 != args._region._x1 || pOwner->_region._y1 != args._region._y1 );
        if ( bOwnsGolden )
        {
            _listReferencedGolden.push_back( ReferencedGolden{ goldenID, args._region } );
        }
        else if ( bRegionDiffers )
        {
            context.recordFailureFormat( step, "golden %# is the region of an earlier assertion - a second assertion on it must use the same region", goldenID );
            return;
        }
        const test::BaselineWriteMode   recording = bOwnsGolden ? *_goldenWriteMode : test::BaselineWriteMode::Off;
        vector<uint8>                   listBytes;
        const bool                      bGoldenExists = AssetIO::hasAsset( AssetID{ goldenID } );
        const expected<AutomationImage> golden =
            bGoldenExists == false                                                           ? expected<AutomationImage>( unexpected( Error{ Error::Type::NotFound, "no golden yet", goldenID } ) )
            : AssetIO::readBinaryAsset( AssetID{ goldenID }, ByteRange::whole(), listBytes ) ? AutomationImage::parsePpm( listBytes.data(), listBytes.size() )
                                                                                             : expected<AutomationImage>( unexpected( Error{ Error::Type::ExternalFailure, "could not read the golden", goldenID } ) );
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
        const auto addGoldenFailure = [&]( AutomationFailureType type, const utf8* pFormat, const auto&... args )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( pFormat, args... );
            addFailure( step, text.view(), type );
        };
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
                addGoldenFailure( AutomationFailureType::MissingBaseline, "no golden %# yet - recorded it now; review the image, commit it and run again without recording", goldenID );
                return;
            }
            case GoldenAction::FailMissing:
            {
                addGoldenFailure( AutomationFailureType::MissingBaseline, "no golden %# yet - run with -scenario-record-missing-golden and review the image", goldenID );
                return;
            }
            case GoldenAction::FailUnreadable:
            {
                context.recordFailure( step, StringUtil::toString( compared.error() ) );
                return;
            }
            case GoldenAction::Fail:
            {
                addGoldenFailure( AutomationFailureType::GoldenMismatch, "differs from its golden: %#", line );
                // 그림이 어긋난 자리에서 GPU 정점을 CPU 정점과 견준다(결과는 로그) — 깨진 정점은 그 메시가 사라질 때까지만 남는다.
                if ( RenderDebugRegistrySubsystem* const pRenderDebug = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>() )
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
                context.recordFailureFormat( step, "could not write the golden %#: %#", goldenID, StringUtil::toString( commit.error() ) );
                return;
            }
            _recordingCommit = *commit;
        }
        AutomationGoldenUtil::Meta meta;
        meta._scenarioID              = _goldenScenarioID;
        meta._backendTag              = string( backendTag );
        const string_view platformTag = AutomationGoldenUtil::getPlatformTag();
        meta._platform                = platformTag.empty() ? string( build::kArrPlatformID[static_cast<size_t>( build::Platform::Windows )] ) : string( platformTag.substr( 1 ) ); // 앞의 점을 뺀다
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
        const optional<DiskPath> imagePath = engine::EngineScopeUtil::getSubsystem<AssetPaths>().toDiskPath( goldenID );
        const optional<DiskPath> metaPath  = engine::EngineScopeUtil::getSubsystem<AssetPaths>().toDiskPath( AutomationGoldenUtil::makeMetaID( goldenID ) );
        bool                     bWritten  = imagePath.has_value() && metaPath.has_value();
        if ( bWritten )
        {
            const AbsolutePath writableImage = DevToolsAssetWriteKey::toWritablePath( *imagePath );
            bWritten                         = FileUtil::writeFile( writableImage, listEncoded ).has_value() &&
                                               FileUtil::writeFile( DevToolsAssetWriteKey::toWritablePath( *metaPath ), AutomationGoldenUtil::makeMetaText( meta ) ).has_value();
        }
        if ( bWritten == false )
        {
            context.recordFailureFormat( step, "could not write the golden %#", goldenID );
            return;
        }
        SW_LOG_INFO_ID( "Automation.Golden", "[Scenario] golden written (%#) %#", pReason, goldenID.c_str() );
        _listUpdatedGolden.push_back( goldenID );
    }

    optional<string> AutomationEvaluator::applyLogCheck( AutomationResult result )
    {
        AutomationLogCheckResult     evaluation    = _logCapture.evaluateLines( *_pLogPolicy );
        LocalizationSubsystem* const pLocalization = engine::EngineScopeUtil::findSubsystem<LocalizationSubsystem>(); // 묶이기 전이면 nullptr
        // 시나리오 앞에 남은 같은 사건(`LocalizationSubsystem` 의 `Localization.MissingKey` 줄)이다 — 같은 id 로 한 번 판정한다
        const LogCheckResult missingKeyResult = _pLogPolicy->classify( LogLevel::Warning, "Localization.MissingKey" );
        const bool           bMissingAllowed  = missingKeyResult == LogCheckResult::Declared || missingKeyResult == LogCheckResult::Allowed;
        if ( pLocalization != nullptr && bMissingAllowed == false )
        {
            for ( const string& key : kEvaluatorField<MissingLocalizationKeys>.read( *pLocalization ).collectKeys() )
            {
                StringBuilder<constant::buffer::kMax256> line;
                line.appendFormat( "Missing localized text for key '%#'", key );
                if ( _logCapture.containsLine( line.view() ) ) // 시나리오 구간에 남은 경고 줄은 위에서 이미 셌다
                    continue;
                ++evaluation._notAllowedCount;
                StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( evaluation._listUnhandled, "[Warning] [LocalizationSubsystem] (id=Localization.MissingKey) %# (before the scenario started)", line.view() );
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
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( _listFailure, "unhandled log: %#", line );
        }
        StringBuilder<constant::buffer::kMax512> summary;
        summary.appendFormat( "%# unhandled Warning/Error log line(s), %#"
                              " without a log id - fix the cause, declare the line with <ExpectLog>, or allow its log id in this scenario with <AllowLog id=\"...\" reason=\"...\"/>"
                              " (a line without a log id needs SW_LOG_WARNING_ID / SW_LOG_ERROR_ID first)",
                              static_cast<uint32>( _listUnhandledLog.size() ), evaluation._missingIDCount );
        return summary.toString();
    }

    void AutomationEvaluator::addFailure( const AutomationStep& step, string_view message, AutomationFailureType type )
    {
        if ( _listFailure.empty() )
            _firstFailureType = type;
        StringBuilder<constant::buffer::kMax256> lineBuilder;
        lineBuilder.appendFormat( "%#: %#", step.describe(), message );
        string line = lineBuilder.toString();
        SW_LOG_WARNING_ID( "Automation.EvaluationWarning", "[Scenario] %#", line.c_str() );
        _listFailure.push_back( std::move( line ) );
    }

    void AutomationEvaluator::prepare( const AutomationScenario& scenario )
    {
        _pLogPolicy->prepare( scenario );
        prepareWatches( scenario );                                                          // 판정기는 실행 하나에 한 번 준비한다(실행기를 단계마다 새로 짓는다) — 모은 목록을 비우지 않는다
        _goldenPolicy     = ConfigReader::readConfig( AutomationGoldenPolicy::kConfigFile ); // 이미지 단언이 없는 시나리오는 오류를 쓰지 않는다 — 단언이 그 이유로 진다
        _goldenFolderID   = AutomationGoldenUtil::makeGoldenFolderID( scenario.getSourcePath() );
        _goldenPrefix     = scenario.getName();
        _goldenScenarioID = scenario.getSourcePath();
        _goldenWriteMode  = AutomationGoldenUtil::readWriteMode(); // 두 깃발을 함께 줬으면 이미지 단언마다 그 이유로 진다(정책 파일과 같은 길)
        _logCapture.start();
    }
} // namespace sw
