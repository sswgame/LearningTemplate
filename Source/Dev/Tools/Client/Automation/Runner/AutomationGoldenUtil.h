/**
 * @file AutomationGoldenUtil.h
 * @brief 골든 이미지의 판정(`GoldenResult`)과 기록 결정, 판정 정책 데이터(`Config/Dev/DevConfig.json:_goldenImage`), 골든 이름 · 메타(`*.golden.json`)입니다.
 * @details 판정은 한 식(`evaluate`)이고 기록 모드도 같은 식을 본다. 허용치의 일정 비율(`_nearLimitRatio`)을 넘은 골든은 `PassNearLimit` 이고 기록 모드가 다시 쓴다
 *          (허용치 바로 안에 남은 골든이 다음 실행에 넘어 지지 않게).
 *          상용 엔진 비교: 언리얼 Screenshot Comparison 은 골든 옆에 메타(.json — 플랫폼 · RHI · 허용치)를 두고 비교 결과를 보고에 모은다. 유니티 Graphics Test Framework 는
 *          `ImageComparisonSettings`(화소 문턱 · 평균 오차 상한 · 틀린 화소 비율)를 테스트마다 덮는다. 여기는 둘을 합쳐 기본은 데이터, 덮기는 `<ExpectImage>` 속성이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"

#include "Engine/System/Config/ConfigFileID.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestRunner.h"

namespace sw
{
    enum class ReadResult : uint8; // Core/Base/ReadResult.h — 골든 읽기의 없음 · 읽기 실패 · 읽음
    class JSONWriter;

    /**
     * @brief 읽은 골든과 견준 판정입니다. 세 값은 한 식(`AutomationGoldenUtil::evaluate`)이 내고, `SizeChanged` 는 견주기 전에 정해진다.
     * @details 골든을 읽었는지는 이 열거가 아니라 `ReadResult` 가 가른다. 없음과 읽기 실패를 한 값으로 합치면 기록 모드가 깨진 골든을 새 그림으로 덮는다.
     */
    ENUM()
    enum class GoldenResult : uint8
    {
        Pass,          ///< 모든 축이 허용치의 `_nearLimitRatio` 안이다
        PassNearLimit, ///< 통과지만 한 축이라도 허용치에 가깝다 — 다음 실행의 흔들림에 질 수 있다(기록 모드가 다시 쓴다)
        Fail,          ///< 한 축이라도 허용치를 넘었다
        SizeChanged,   ///< 읽었지만 크기가 달라 견주지 못했다
    };

    /** @brief 판정이 낸 뒤 판정기가 할 일입니다(`AutomationGoldenUtil::decide`). */
    ENUM()
    enum class GoldenAction : uint8
    {
        Keep,           ///< 통과 — 골든을 그대로 둔다
        KeepNearLimit,  ///< 통과지만 근접 — 보고의 `nearLimitGoldens[]` 와 경고 줄로 알린다
        Write,          ///< 기록 모드(`All`) — 없거나 · 크기가 다르거나 · 근접 · 실패한 골든을 지금 그림으로 쓴다
        WriteMissing,   ///< 없는 것만 쓰는 모드(`Missing`) — 없는 골든을 쓰고 `MissingBaseline` 으로 진다
        FailMissing,    ///< 골든이 없다
        FailUnreadable, ///< 골든과 견주지 못했다(읽기 실패 · 크기가 다르다)
        Fail,           ///< 허용치를 넘었다
    };

    /** @struct AutomationGoldenLimits @brief 판정의 세 축의 상한입니다. 기본은 정책 데이터, 시나리오 `<ExpectImage>` 가 덮는다. */
    REFLECT()
    struct SW_DEV_TOOLS_API AutomationGoldenLimits
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float64 _maxDifferingFraction{ 0.0 }; ///< 다른 화소 비율의 상한(0..1) — `tolerance`
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float64 _maxMeanDistance{ 0.0 }; ///< 평균 색 거리의 상한(0..1) — `maxMeanDistance`, 넓고 얕은 차이
        PROPERTY( Required )
        uint32 _maxDeepRegionPixels{ 0 }; ///< 깊은 화소 덩어리의 상한(축소 그림의 화소 수) — `maxRegionPixels`, 좁고 깊은 차이
    };

    /** @struct AutomationGoldenPolicy @brief `Config/Dev/DevConfig.json:_goldenImage` 의 내용입니다. 칸이 하나라도 없거나 범위 밖이면 읽기가 오류다(기본값이 없다). */
    REFLECT()
    struct SW_DEV_TOOLS_API AutomationGoldenPolicy
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<AutomationGoldenPolicy> kConfigFile{ kDevConfigFile, "_goldenImage" };

        PROPERTY( Required )
        AutomationImageThreshold _measure{};
        PROPERTY( Required )
        AutomationGoldenLimits _limits{};
        PROPERTY( Required )
        float64 _nearLimitRatio{ 0.0 }; ///< 한 축이 상한의 이 비율을 넘으면 근접(0..1 사이, 끝 제외)
        /// `<AdvanceSimulation>`(그리지 않는 진행)의 마지막 이 수만큼은 그린다 — TAA 기록 · 노출 적응 · GPU 입자가 사진 전에 자리 잡게.
        /// 재지 않는 부하 실행의 `render="true"` 진행은 앞 이 수만큼의 호스트 프레임만 그린다(`AutomationStepTimeline::openRenderedAdvanceSpan`).
        PROPERTY( Required )
        uint32 _advanceDrawnFrames{ 0 };

        /** @brief 칸 사이의 규칙을 봅니다(`ConfigReader::readConfig` 가 부른다). */
        void validate( ValidationContext& context ) const
        {
            if ( _measure._deepMinDistance < _measure._differingMinDistance )
            {
                context.addError( "AutomationGoldenPolicy.Invalid", "_deepMinDistance must not be under _differingMinDistance" );
                return;
            }
            if ( _nearLimitRatio <= 0.0 || _nearLimitRatio >= 1.0 )
            {
                context.addError( "AutomationGoldenPolicy.Invalid", "_nearLimitRatio must be between 0 and 1" );
                return;
            }
        }
    };

    /**
     * @struct AutomationGoldenSample
     * @brief 골든 비교 한 번의 측정값과 그때의 상한입니다. 기록 모드가 아닌 실행이 보고 `goldenSamples[]` 에 남기고,
     *        `Scripts/verify/scenario_bisect.py --golden-margins` 가 여러 보고를 모아 골든마다 실행 사이 흔들림(최대값)과 여유(상한 / 최대값)를 낸다.
     */
    struct AutomationGoldenSample
    {
        string                    _goldenID{};
        AutomationImageDifference _difference{};
        AutomationGoldenLimits    _limits{};
    };

    /** @struct AutomationGoldenUtil @brief 골든 판정 · 기록 결정 · 정책 읽기 · 이름 짓기입니다. */
    REFLECT( DevReflect )
    struct SW_DEV_TOOLS_API AutomationGoldenUtil
    {
        REFLECT_BODY( DevReflect );
        /** @struct Meta @brief 골든 옆 `*.golden.json` 한 편의 내용입니다 — 언제(커밋) · 어디서(백엔드) · 왜 · 그때 무엇을 쟀는지. */
        struct Meta
        {
            string                    _scenarioID{}; ///< 골든을 쓴 시나리오의 에셋 id(`dev/game/automation/outdoor/fog.scenario.xml`). 스크립트는 파일 이름 대신 이 칸으로 시나리오를 고른다
            string                    _backendTag{}; ///< `dx12` …(쿠킹 표의 명령줄 이름)
            string                    _platform{};   ///< `windows` · `linux`
            string                    _commit{};     ///< 기록한 작업 트리의 커밋(`git describe --always --dirty`, 고친 채면 `-dirty`)
            int64                     _recordedUnixMs{ 0 };
            string                    _reason{};           ///< `missing` · `size-changed` · `near-limit` · `failed`
            bool                      _bMeasured{ false }; ///< 앞 골든과 견줬다(`_difference` 가 뜻이 있다)
            AutomationImageDifference _difference{};       ///< 쓰기 전 골든과 지금 그림의 차이
            AutomationGoldenLimits    _limits{};           ///< 그때의 상한(덮은 값 포함)
            uint32                    _width{ 0 };
            uint32                    _height{ 0 };
        };

        /** @brief 판정입니다 — 한 축이라도 상한을 넘으면 `Fail`, 한 축이라도 상한 × @p nearLimitRatio 를 넘으면 `PassNearLimit`, 아니면 `Pass`. */
        [[nodiscard]] static GoldenResult evaluate( const AutomationImageDifference& difference, const AutomationGoldenLimits& limits, float64 nearLimitRatio );
        /** @brief 판정 뒤 할 일입니다. `All` 은 읽은 골든 가운데 `Pass` 가 아닌 것과 없는 골든을 쓴다(근접도 쓴다). `Missing` 은 없는 골든만 쓴다. 읽지 못한 골든은 쓰지 않는다. */
        [[nodiscard]] static GoldenAction decide( ReadResult read, GoldenResult result, test::BaselineWriteMode recording );
        /** @brief 명령줄 깃발 둘을 읽습니다. 둘 다 주면 오류입니다(없는 것만 쓸지 모두 쓸지 하나를 고른다). */
        [[nodiscard]] static expected<test::BaselineWriteMode> readWriteMode();
        /** @brief 메타의 `_reason` 글입니다(`decide` 가 `Write` 인 까닭). */
        [[nodiscard]] static const utf8* describeWriteReason( ReadResult read, GoldenResult result );

        /** @brief 백엔드 열거값(`RHI.Backend` 감시 값)의 골든 꼬리 — 쿠킹 표의 명령줄 이름(`dx12` · `wgpu` …)입니다. 표 밖이면 없음. */
        [[nodiscard]] static optional<string_view> findBackendTag( uint32 backendIndex );
        /** @brief 이 플랫폼의 골든 꼬리(Windows 는 빈 글, 나머지는 `.linux` · `.android` · `.web`)입니다. */
        [[nodiscard]] static string_view getPlatformTag();
        /**
         * @brief 시나리오 @p scenarioSourceID(`dev/game/automation/outdoor/fog.scenario.xml`)의 골든 폴더 id(`fixture/golden/dev/automation/testbed`)입니다.
         * @details 콘텐츠 폴더 구조를 픽스처 도메인 아래에 그대로 비춘다 — 시나리오를 옮기면 골든 폴더도 같은 상대 자리로 따라간다(`move-asset`).
         */
        [[nodiscard]] static string makeGoldenFolderID( string_view scenarioSourceID );
        /**
         * @brief 소스 트리의 `kAutomationFixtureFolder` 를 `AssetDomainRole::ScenarioFixture` 도메인으로 붙입니다(이미 붙었으면 그대로 true).
         * @details 소스 트리가 없는 실행(패키지)은 붙이지 않고 false 다 — 골든 · 테스트 입력이 없으니 그 id 를 읽는 단계가 그 까닭으로 진다. 못 붙인 까닭은 로그로 남는다.
         */
        static bool mountFixtureDomain();
        /** @brief `<폴더>/<시나리오>.<이름>.<백엔드><플랫폼>.ppm` 입니다. */
        [[nodiscard]] static string makeGoldenID( string_view folderID, string_view scenarioName, string_view goldenName, string_view backendTag, string_view platformTag );
        /** @brief 골든 id 의 메타 id(`.ppm` → `.golden.json`)입니다. */
        [[nodiscard]] static string makeMetaID( string_view goldenID );
        /** @brief 메타 JSON 글입니다. */
        [[nodiscard]] static string makeMetaText( const Meta& meta );
        /** @brief 측정값 세 칸을 열린 객체에 씁니다(키는 `AutomationReportKey` — 메타 파일과 시나리오 보고가 같은 이름을 쓴다). */
        static void writeDifference( JSONWriter& writer, const AutomationImageDifference& difference );
        /** @brief 상한 세 칸을 열린 객체에 씁니다(키는 `AutomationReportKey`). */
        static void writeLimits( JSONWriter& writer, const AutomationGoldenLimits& limits );
        /** @brief 지금 작업 트리의 커밋(`git describe --always --dirty --abbrev=40`)입니다. git 이 없거나 저장소가 아니면 오류입니다. */
        [[nodiscard]] static expected<string> findRecordingCommit();

    private:
        /**
         * @brief `git describe` 의 결과(`Process::execute` 의 결과 · 첫 줄)를 커밋으로 읽습니다. git 을 띄우지 못함(오류) · 저장소 아님(0 아닌 종료) · 빈 출력은
         *        저마다 까닭을 말하는 오류입니다(폴백 없음).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static expected<string> readRecordingCommit( const expected<int32>& exitCode, string_view firstLine );
    };
} // namespace sw
