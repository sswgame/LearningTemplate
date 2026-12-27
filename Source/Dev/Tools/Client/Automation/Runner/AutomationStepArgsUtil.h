/**
 * @file AutomationStepArgsUtil.h
 * @brief 판정 단계(`Expect` · `WaitUntil` · `ExpectLog` · `ExpectImage` …)의 인자 읽기와 값 비교입니다.
 * @details 엔진 단계의 검사 함수(`AutomationRunnerSteps.cpp`)와 실행기의 판정(`AutomationEvaluator.cpp`)이 같은 읽기 하나를 씁니다 —
 *          검사가 읽어 본 뒤 실행이 결과를 버리며 다시 읽던 것을 없앱니다. 기본값은 구조체의 초기값 하나입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationTimeLimits.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

// 감시 값 비교의 목록이다. 칸은 종류(`WatchRule`), 속성 이름, 값을 든 `AutomationExpectParams` 의 칸, 값을 글 그대로 견주는지(`isTextComparison`),
// 수 비교(`NumberComparison`)의 실패 글 머리(수 비교가 아니면 nullptr)다. 비교를 더하면 여기 한 줄과 값을 든 칸(`PROPERTY` — 반사 칸 선언은 목록에서 내지 못한다. C++ 를 글로 읽는 `serialized_rename.py` 가 `PROPERTY(...)` 다음의 멤버 선언만 알아본다)이고,
// 그 비교가 하는 일은 검사(`validateWatchComparison`) · 실행(`AutomationEvaluator::compareWatch`, 수 비교면 `matchesNumber`)의 갈래에 적는다.
#define SW_AUTOMATION_WATCH_RULE_LIST( X )                       \
    X( Equals, "equals", _equals, false, "==" )                  \
    X( Near, "near", _near, false, "near" )                      \
    X( AtLeast, "atLeast", _atLeast, false, ">=" )               \
    X( AtMost, "atMost", _atMost, false, "<=" )                  \
    X( Is, "is", _is, true, nullptr )                            \
    X( IsAsset, "isAsset", _isAsset, true, nullptr )             \
    X( IsOneOf, "isOneOf", _isOneOf, true, nullptr )             \
    X( SameAs, "sameAs", _sameAs, true, nullptr )                \
    X( DiffersFrom, "differsFrom", _differsFrom, true, nullptr ) \
    X( OppositeOf, "oppositeOf", _oppositeOf, false, nullptr )   \
    X( IncreaseBy, "increaseBy", _increaseBy, false, nullptr )

namespace sw
{
    struct AutomationExpectParams;
    struct AutomationWaitUntilParams;
    struct AutomationWatchValue;
    struct GlobalVariableInfo;

    /**
     * @struct AutomationStepArgsUtil
     * @brief 읽은 인자 구조체의 뜻 풀이(`find*` · `parse*`)와 비교(`matchesNumber` · `compareVariable`)입니다. 형식이 틀리면 그 이유(위치는 부르는 쪽이 붙인다)이고 값은 그대로입니다.
     */
    struct AutomationStepArgsUtil
    {
        /**
         * @brief 감시 값 단계(`Expect` · `WaitUntil`)의 비교 종류입니다. 속성 이름은 `kArrWatchRuleAttribute` 의 같은 순번이다.
         * @details 수 비교(목록의 실패 글 머리가 있는 줄)는 `NumberComparison` 이 그대로 쓴다. 검사(`validateWatchComparison`)와 실행(`AutomationEvaluator::compareWatch`)이 이 종류로 갈라
         *          비교를 더하면 `SW_AUTOMATION_WATCH_RULE_LIST` 한 줄(과 값을 든 `AutomationExpectParams` 의 칸), 두 `switch` 의 갈래다(빠뜨리면 `-Werror=switch` 가 멈춘다).
         */
        ENUM()
        enum class WatchRule : uint8
        {
#define SW_AUTOMATION_WATCH_RULE_ENUMERATOR( id, attribute, field, bText, numberRule ) id,
            SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_ENUMERATOR )
#undef SW_AUTOMATION_WATCH_RULE_ENUMERATOR
        };
        /** @brief 비교 속성 이름입니다(`WatchRule` 차례). 오류 글이 쓴다 — 값은 `AutomationExpectParams` 의 칸에서 읽는다. */
        static constexpr const utf8* kArrWatchRuleAttribute[] = {
#define SW_AUTOMATION_WATCH_RULE_ATTRIBUTE( id, attribute, field, bText, numberRule ) attribute,
            SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_ATTRIBUTE )
#undef SW_AUTOMATION_WATCH_RULE_ATTRIBUTE
        };

        /** @brief 단계에 적힌 비교 하나입니다. @p _pOperand 는 그 칸의 글이고 읽은 인자 구조체가 사는 동안 산다. */
        struct WatchComparison
        {
            const string* _pOperand{ nullptr };
            WatchRule     _rule{ WatchRule::Equals };
        };

        /** @brief 수 비교 하나입니다. `_rule` 은 수 비교 종류(`equals` · `near` · `atLeast` · `atMost`)만 갖는다(`parseNumberComparison` 이 거른다). */
        struct NumberComparison
        {
            string    _text{};            ///< 데이터에 적힌 기대값 글(실패 메시지)
            float64   _expected{ 0.0 };   ///< 감시 값(float64)과 같은 정밀도로 읽는다 — float32 로 읽으면 `equals="0.1"` 이 0.1 과 같지 않다
            float32   _tolerance{ 0.0f }; ///< `near` 의 허용 폭
            WatchRule _rule{ WatchRule::Equals };
        };

        /**
         * @brief `WaitUntil` 의 시한입니다. 셋 중 하나다: `timeoutFrames`(시나리오 프레임), `timeout`(게임 초 — 고정 델타로 프레임이 된다),
         *        `timeoutWall`(벽시계 초 — 게임 시간과 무관한 바깥 일: 자식 프로세스 종료 · 파일 · GPU).
         */
        struct WaitTimeoutParams
        {
            uint32   _timeoutFrames{ AutomationTimeLimits::kDefaultWaitTimeoutFrames };
            Duration _gameTimeout{}; ///< `timeout`
            bool     _bSeconds{ false };
            Duration _wallTimeout{}; ///< `timeoutWall`
            bool     _bWallSeconds{ false };
            uint32   _declaredCount{ 0 }; ///< 적은 시한 칸 수(0 이면 대기를 선언하지 않았다, 둘 이상이면 검사가 거절한다)
        };

        /** @brief `ExpectImage` 의 인자입니다(`file` · `golden` · `region` · 상한 덮기 `tolerance` · `maxMeanDistance` · `maxRegionPixels`). */
        struct ExpectImageParams
        {
            AutomationImageRegion _region{};
            string                _golden{};               ///< 골든 이름(`fixture/golden/<시나리오 폴더>/<시나리오>.<이름>.<백엔드>.ppm`)
            optional<float32>     _maxDifferingFraction{}; ///< `tolerance` — 적지 않으면 정책의 기본
            optional<float32>     _maxMeanDistance{};      ///< `maxMeanDistance`
            optional<uint32>      _maxDeepRegionPixels{};  ///< `maxRegionPixels`

            /** @brief 정책의 기본 @p defaults 에 이 단계가 적은 상한을 덮은 값입니다. */
            AutomationGoldenLimits resolveLimits( const AutomationGoldenLimits& defaults ) const
            {
                AutomationGoldenLimits limits = defaults;
                if ( _maxDifferingFraction.has_value() )
                    limits._maxDifferingFraction = static_cast<float64>( *_maxDifferingFraction );
                if ( _maxMeanDistance.has_value() )
                    limits._maxMeanDistance = static_cast<float64>( *_maxMeanDistance );
                if ( _maxDeepRegionPixels.has_value() )
                    limits._maxDeepRegionPixels = *_maxDeepRegionPixels;
                return limits;
            }
        };

        /** @brief 적은 비교 칸(`kArrWatchRuleAttribute`)이 정확히 하나면 그것입니다. 없거나 둘 이상이면 이름 목록을 적은 오류입니다. */
        [[nodiscard]] static expected<WatchComparison> findWatchComparison( const AutomationExpectParams& params );
        /** @brief 값을 글 그대로 견주는 비교(`is` · `isAsset` · `isOneOf` · `sameAs` · `differsFrom`)인지입니다. 나머지는 수 감시 값에만 맞다. */
        static bool isTextComparison( WatchRule rule );
        /** @brief 수 비교 하나를 읽습니다. 단계의 비교(`findWatchComparison`)가 수 비교(`equals` · `near` · `atLeast` · `atMost`)가 아니면 오류입니다. */
        [[nodiscard]] static expected<NumberComparison> parseNumberComparison( const AutomationExpectParams& params, float32 nearTolerance );
        /** @brief @p comparison 대로 @p value 를 비교합니다. */
        static bool matchesNumber( const NumberComparison& comparison, float64 value );
        /** @brief 실패 메시지의 규칙 글(`>= 5`)을 @p outRule 에 씁니다. 글이 필요할 때만 부른다(비교는 `matchesNumber`). */
        static void writeNumberRule( const NumberComparison& comparison, string& outRule );
        /**
         * @brief `increaseFrom` · `increaseBy` 비교입니다 — @p value 가 기억한 수(@p pStoredText, `<Store>` 의 글)에서 `increaseBy` 이상 늘었으면 true 입니다.
         * @details 기억한 값이 없거나(nullptr) 수가 아니면, 또는 `increaseBy` 를 수로 읽지 못하면 오류입니다(`compareWatch` 가 그 이유를 실패로 적는다).
         */
        [[nodiscard]] static expected<bool> matchesIncrease( const AutomationExpectParams& params, float64 value, const string* pStoredText );
        /** @brief `WaitUntil` 의 시한 칸을 모읍니다(몇 개를 적었는지는 검사가 본다). */
        static WaitTimeoutParams                         resolveWaitTimeout( const AutomationWaitUntilParams& params );
        [[nodiscard]] static expected<ExpectImageParams> parseExpectImage( const AutomationStep& step );

        /**
         * @brief 변수의 지금 값이 @p expected 와 같은지 @p outbMatched 에 적습니다. 실수는 @p tolerance 안이면 같습니다.
         * @return @p expected 를 변수의 타입으로 읽지 못하면 false 입니다(enum 은 명령줄과 같이 열거자 이름으로 읽는다 — `GlobalVariableInfo::tryParseEnumValue`).
         */
        [[nodiscard]] static bool compareVariable( const GlobalVariableInfo& info, string_view expected, float32 tolerance, bool& outbMatched );

        /** @brief 감시 값 값의 글입니다(수는 `to_string` 의 가장 짧은 표기 — 1.000000 은 1). */
        static string makeValueText( const AutomationWatchValue& value );
    };
} // namespace sw
