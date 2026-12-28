/**
 * @file AutomationRunnerParams.h
 * @brief 실행기가 맡는 시나리오 단계(입력 · 변수 · 감시 값 · 로그 · 이미지 · 종료)의 인자 스키마입니다(`AutomationStep::readProperties`).
 * @details 이 구조체들이 인자 이름의 정본입니다. 실행기 · 검사 · 시나리오 읽기는 속성 글을 직접 보지 않고 이 칸을 읽습니다.
 *          감시 값 참조(`watch` · `target` · `key`)의 뜻 검사도 등록표를 봐야 해서 단계의 검사 함수가 합니다.
 * @note 실행기 단계만 쓰는 스키마라 배포가 짓지 않는 EngineDev 에 둔다(리플렉션은 `Source/Dev/Engine/CMakeLists.txt` 의 단계가 만든다). 엔진 · 키트가 등록하는 단계의 스키마는 `Dev/Engine/Diagnostics/Automation/AutomationStepParams.h` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationTimeLimits.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Rendering/Graphics/RHI/RHISurfaceTransform.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 감시 값 비교(`Expect` · `WaitUntil`)의 목록이다. 비교 종류(`AutomationStepArgsUtil::WatchRule`)와 그 값을 든 `AutomationExpectParams` 의 칸이 여기서 나온다 — 비교를 더하면 여기 한 줄이고,
// 그 비교가 하는 일은 줄이 가리키는 함수다(이미 있는 함수를 다시 쓰면 줄만 더한다).
// 칸은 종류, 속성 이름(칸은 `_<속성 이름>` 이다), 칸의 형식, 값을 글 그대로 견주는지(`isTextComparison`), 수 비교(`NumberComparison`)의 실패 글 머리와 맞음 판정(`matchesNumber` — 수 비교가 아니면 둘 다
// nullptr), 검사 함수(`AutomationRunnerSteps.cpp` 의 `validate*`), 실행 함수(`AutomationEvaluator.cpp` 의 `compare*`), 칸의 `PROPERTY` 인자다.
// 수 비교 칸도 글이다 — 실패 글에 적힌 그대로 싣고 float64 로 읽는다(float32 로 읽으면 `equals="0.1"` 이 0.1 과 같지 않다).
// `isAsset` 은 경로 칸이라 참조 검사 · 에셋 옮기기가 따라간다(`is` 에 경로 글을 적으면 옮길 때 낡는다).
// clang-format off
#define SW_AUTOMATION_WATCH_RULE_LIST( X )                                                                                                                                                                                                                          \
    X( Equals,      equals,      optional<string>, false, "==",    matchesEquals,  validateNumber,     compareNumber,      () )                                                                                                                                     \
    X( Near,        near,        optional<string>, false, "near",  matchesNear,    validateNumber,     compareNumber,      () )                                                                                                                                     \
    X( AtLeast,     atLeast,     optional<string>, false, ">=",    matchesAtLeast, validateNumber,     compareNumber,      () )                                                                                                                                     \
    X( AtMost,      atMost,      optional<string>, false, "<=",    matchesAtMost,  validateNumber,     compareNumber,      () )                                                                                                                                     \
    X( Is,          is,          optional<string>, true,  nullptr, nullptr,        validateIs,         compareIs,          () )                                                                                                                                     \
    X( IsAsset,     isAsset,     DataPath,         true,  nullptr, nullptr,        validateText,       compareIsAsset,     ( Tooltip = "Asset (guid:...) the text value must name - the document of UI.ActiveScreen, the scene of Scene.ActivePath" ) )             \
    X( IsOneOf,     isOneOf,     optional<string>, true,  nullptr, nullptr,        validateText,       compareChoices,     ( Tooltip = "Comma-separated texts; the value must be one of them - an enum watch that may settle on any of several enumerators" ) )     \
    X( SameAs,      sameAs,      optional<string>, true,  nullptr, nullptr,        validateStored,     compareSameAs,      () )                                                                                                                                     \
    X( DiffersFrom, differsFrom, optional<string>, true,  nullptr, nullptr,        validateStored,     compareDiffersFrom, () )                                                                                                                                     \
    X( OppositeOf,  oppositeOf,  optional<string>, false, nullptr, nullptr,        validateStored,     compareNegated,     ( Tooltip = "Remembered number this value must be the negation of (within tolerance) - a mirrored bone's X against the other side's" ) ) \
    X( IncreaseBy,  increaseBy,  optional<string>, false, nullptr, nullptr,        validateIncreaseBy, compareIncreaseBy,  () )
// clang-format on

namespace sw
{
    /** @brief `Press` · `Release` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationSlotParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _slot{};
    };

    /** @brief `Tap` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationSlotStepParams : public AutomationSlotParams
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _hold{ 1 };
    };

    /** @brief `MouseDelta` · `Wheel` 의 인자입니다. 없는 축은 0 입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationAxisPairParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
    };

    /** @brief `MousePosition` 의 인자입니다(클라이언트 영역의 비율). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationMousePositionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _x{ 0.0f };
        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _y{ 0.0f };
    };

    /** @brief `Touch` 의 인자입니다(클라이언트 영역의 비율 · 닿아 있는 프레임 수). 손가락 0 이 닿았다 뗀다 — 휴대 기기의 탭을 데스크톱 시나리오에서 흉내 낸다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationTouchParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _x{ 0.0f };
        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _y{ 0.0f };
        PROPERTY( Name = "frames", Min = 1, Max = 600 )
        uint32 _holdFrameCount{ 1 };
    };

    /** @brief `GamepadAxis` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationGamepadAxisParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        uint32 _axis{ 0 };
        PROPERTY( Required )
        float32 _value{ 0.0f };
        PROPERTY()
        uint32 _pad{ 0 };
    };

    /** @brief `Text` 의 인자입니다. `composition="true"` 면 확정 글 대신 IME 조합 글(확정 전 — 한글 조합 중인 음절)로 넣습니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationTextStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _value{};
        PROPERTY( Name = "composition" )
        bool _bComposition{ false }; ///< 확정 글이 아니라 조합 글로 넣는다
    };

    /** @brief `Variable` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationVariableParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY( Required )
        string _value{};
    };

    /** @brief `Record` 의 인자이자 감시 값 하나를 고르는 칸(`watch` · `target` · `key`)입니다. 값을 읽는 단계(`Expect` · `ExpectVisited` · `Store`)가 물려받는다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationRecordParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _watch{};
        PROPERTY()
        string _target{};
        PROPERTY()
        string _key{};
    };

    /**
     * @brief `Expect` 의 칸입니다. 어느 비교를 적었는지가 곧 규칙이라 비교 칸은 모두 `optional` 이다(빈 글도 적은 것이다).
     * @details 값을 읽어 기대와 견주는 단언은 이 단계 하나다(언리얼 Automation Spec 의 `TestEqual( What, Actual, Expected )` — 무엇을 읽을지는 `watch`, 연산은 비교 속성).
     *          전역 변수는 `GlobalVariable.Value`, 활성 씬은 `Scene.ActivePath`, UI 는 `UI.*` 감시 값으로 읽는다.
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationExpectParams : public AutomationRecordParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        optional<float32> _tolerance{};
        PROPERTY( Tooltip = "Remembered number (Store as) that increaseBy counts from - the value must be at least that number plus increaseBy" )
        optional<string> _increaseFrom{};
        // 비교 칸(`_equals` · `_near` · … · `_increaseBy`)은 비교 목록에서 나온다. 리플렉션 파서는 펼친 선언의 annotate 를 읽고, 글로 읽는 도구는
        // `serialized_rename.py` 의 `_expand_member_macros` 가 편다.
        // 괄호가 인자(`propertyArguments`)에 든 `PROPERTY` 라 포맷터가 문장 매크로로 읽어 이름과 인자를 두 줄로 가른다 — 이 정의만 포맷을 끈다.
        // clang-format off
#define SW_AUTOMATION_WATCH_RULE_FIELD( id, name, Type, bText, numberRule, numberMatch, validator, comparer, propertyArguments ) \
    PROPERTY propertyArguments                                                                 \
        Type _##name{};
        // clang-format on
        SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_FIELD )
#undef SW_AUTOMATION_WATCH_RULE_FIELD
    };

    /** @brief `WaitUntil` 의 시한 칸(`Expect` 칸에 더해진다)입니다. 셋 중 하나만 적습니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationWaitUntilParams : public AutomationExpectParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 2147483647 )
        optional<uint32> _timeoutFrames{};
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _timeout{};
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _timeoutWall{};
        PROPERTY( Tooltip = "Value text that ends the wait as a failure at once - a final state the watch never leaves (Failed), so the wait does not sit until its time limit" )
        optional<string> _failIs{};
    };

    /** @brief `ExpectVisited` 의 인자입니다. `is` · `sequence` 중 하나를 적습니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationExpectVisitedParams : public AutomationRecordParams
    {
        REFLECT_BODY();

        PROPERTY()
        optional<string> _is{};
        PROPERTY()
        optional<string> _sequence{};
        PROPERTY()
        uint32 _since{ 0 };
    };

    /** @brief `Store` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationStoreParams : public AutomationRecordParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _as{};
    };

    /** @brief `ExpectLog` 의 인자입니다. `count` · `atLeast` 중 하나를 적습니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationExpectLogParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _id{};
        PROPERTY()
        string _contains{};
        PROPERTY()
        optional<uint32> _count{};
        PROPERTY()
        optional<uint32> _atLeast{};
        PROPERTY()
        uint32 _since{ 0 };
    };

    /**
     * @brief `<Screenshot stability>` 의 값입니다 — 찍기 전에 무엇을 기다리는가.
     * @details `None` 은 찍는 프레임이 정해져야 하는 시나리오(디더 등장의 중간 단계, 프레임마다 움직이는 카메라)가 쓴다 — 자리 잡기를 기다리면 등장이 끝나거나 카메라가 멈춘 뒤를 찍는다.
     *          그런 시나리오는 앞에서 `<WaitRenderStable/>` · `<WaitUntil watch="Assets.Pending" equals="0">` 로 자리를 잡아 둔다.
     *          화면 덮개(`AutomationBlocker::findWaiting( Capture )`: 로딩 화면 · 화면 페이드)는 어느 값이든 기다린다. 덮인 화면은 어느 프레임의 장면도 아니다.
     */
    ENUM()
    enum class AutomationScreenshotStability : uint8
    {
        Render, ///< 에셋 일 · 화면 덮개 + 렌더 정착 조건(`SW_AUTOMATION_STABILITY_CONDITION` — TAA 기록 · 노출 적응 · 추가 뷰 다시 그리기). 기다리는 동안 게임 시간이 멈춘다. 기본
        Assets, ///< 에셋 일 · 화면 덮개만 보고 게임 시간은 흐른다. TAA 기록 · 지터 위상을 앞 프레임에서 이어 받아 찍는 프레임에 따라 그림이 갈린다. 움직이는 장면도 `Render` 가 게임 시간을 멈추고 기록을 새로 쌓아 결정적이다. 뷰 기록 자체가 내용인 사진(노출 적응 · 배율 단계의 기록 유지)만 쓰고 자리마다 까닭을 적는다
        None,   ///< 화면 덮개만 걷히면 그 프레임 그대로(에셋 일 · 렌더 정착은 보지 않는다)
    };

    /** @brief `Screenshot` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationScreenshotParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
        PROPERTY()
        AutomationScreenshotStability _stability{ AutomationScreenshotStability::Render };
    };

    /** @brief `ExpectImage` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationExpectImageParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
        PROPERTY( Required )
        string _golden{};
        PROPERTY()
        string _region{};
        // 아래 세 상한은 적었을 때만 정책 데이터(`Config/Dev/DevConfig.json:_goldenImage`)의 기본을 덮는다(`AutomationStepArgsUtil::ExpectImageParams::resolveLimits`).
        PROPERTY( Min = 0, Max = 1 )
        optional<float32> _tolerance{}; ///< 다른 화소의 비율 상한
        PROPERTY( Min = 0, Max = 1 )
        optional<float32> _maxMeanDistance{}; ///< 평균 색 거리의 상한(0..1) — 넓고 얕은 차이
        PROPERTY( Min = 0 )
        optional<uint32> _maxRegionPixels{}; ///< 깊은 차이 덩어리의 상한(축소 그림의 화소 수) — 좁고 깊은 차이
    };

    /** @brief `ExpectImagesDiffer` 의 인자입니다 — 값을 바꾼 두 장이 정말 다른지 보는 음성 대조입니다(골든 없이 같은 실행의 두 스크린샷을 견준다). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationExpectImagesDifferParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _first{};
        PROPERTY( Required )
        string _second{};
        PROPERTY()
        string _region{};
        PROPERTY( Min = 0, Max = 1 )
        float32 _minDiffering{ 0.01f }; ///< 다른 화소의 비율 하한(영역을 줄인 뒤)
        PROPERTY( Min = 0, Max = 1 )
        float32 _maxDiffering{ 1.0f }; ///< 다른 화소의 비율 상한 — 골든 없이 "값을 바꿔도 그림이 깨지지 않는다"(본 LOD 켬 · 끔)를 같은 실행의 두 장으로 단언한다(`minDiffering="0"`)
        PROPERTY( Name = "fullResolution" )
        bool _bFullResolution{ false }; ///< 줄이지 않고 원본 화소로 견준다 — 고주파 무늬(빗방울 링 · 잔물결)는 골든 크기 상자 평균이 지운다. 같은 실행의 두 장이라 실행 간 잡음이 없다
        PROPERTY()
        RHISurfaceTransform _secondRotation{ RHISurfaceTransform::Identity }; ///< 둘째 장이 이만큼 미리 돌린 스왑체인 이미지(`-gv_screenshotBackBuffer`)면 견주기 전에 되돌린다(`AutomationImage::unrotate`)
    };

    /** @brief `CloseWindow` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationCloseWindowParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Units = s )
        Duration _within{ AutomationTimeLimits::kDefaultExitWithin };
    };

    /**
     * @brief `ExpectExitWithin` 의 인자입니다.
     * @details `exitCode` 는 엔진이 스스로 끝낼 때 요청한 종료 코드(`QuitRequestSubsystem`, `Config/Build/ProcessExitCodes.json` 의 수)다 — 장치 분실 정책이 `DeviceLost`(18)로
     *          끝내는지 같은, "정해진 코드로 끝난다" 를 시나리오가 판정한다. 맞으면 시나리오는 통과(0)로 끝난다. 창 닫기로 끝나는 보통의 경우는 0 이다.
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationExpectExitWithinParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Units = s )
        Duration _within{ AutomationTimeLimits::kDefaultExitWithin }; // `CloseWindow` 와 같은 속성 이름
        PROPERTY( Min = 0, Max = 255 )
        int32 _exitCode{ 0 };
    };

    /** @brief `Fail` · `Skip` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationEndStepParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _reason{};
    };

    /**
     * @brief `SkipUnless` 의 인자입니다. 감시 값(`watch`)이 0 이면 시나리오를 건너뛰고(Skipped), 0 이 아니면 다음 단계로 간다.
     * @details 장치 능력이 없어 그 그림을 그리지 않는다고 선언된 백엔드(예: `RHI.MaterialTessellation` — 변위 머티리얼)에서 시나리오가 그 능력을 요구할 때 쓴다.
     *          조용히 통과시키지 않고 보고에 건너뛴 까닭이 남는다. 감시 값을 못 읽으면 실패다.
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationSkipUnlessParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _watch{};
        PROPERTY( Required )
        string _reason{};
    };
} // namespace sw
