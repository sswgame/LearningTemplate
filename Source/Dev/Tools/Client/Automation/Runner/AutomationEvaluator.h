/**
 * @file AutomationEvaluator.h
 * @brief 자동화 시나리오의 판정을 소유합니다 — 감시 값 비교 · 방문 이력 · 기억 값 · 로그 · 이미지 지표와 실패 · 미확정 · 처리하지 않은 로그 목록.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationDeferredValue.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationLogCapture.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationReportParams.h"

namespace sw
{
    /**
     * @enum AutomationWatchText
     * @brief 감시 값 읽기 · 비교가 결과 글(주어 · 규칙 · 값 · 실패 이유)을 짓는지입니다.
     * @details 대기 프레임마다 도는 `WaitUntil` 은 맞았는지만 보고(`Skip`), 놓일 때 · 글이 필요한 때만 `Build` 로 다시 부른다.
     */
    enum class AutomationWatchText : uint8
    {
        Skip,  ///< 글을 짓지 않는다(출력 글은 그대로 둔다). 거짓이어도 이유 글이 없다
        Build, ///< 맞았는지와 상관없이 글을 짓는다
    };

    /**
     * @class AutomationTextStore
     * @brief 이름 붙여 기억한 글의 표입니다. `<Store as="이름">` 이 남긴 감시 값 글을 판정이 든다.
     * @details 한 시나리오에 몇 개뿐이라 선형으로 찾는다. 이름은 하나뿐이다(`set` 이 있으면 바꾼다).
     */
    class AutomationTextStore
    {
    public:
        /** @brief @p name 의 글을 놓습니다. 이미 있으면 바꿉니다. */
        void set( string_view name, string text )
        {
            for ( Entry& entry : _listEntry )
            {
                if ( string_view{ entry._name } == name )
                {
                    entry._text = std::move( text );
                    return;
                }
            }
            _listEntry.push_back( Entry{ string( name ), std::move( text ) } );
        }
        /** @brief @p name 으로 기억한 글입니다. 없으면 nullptr 입니다. 포인터는 다음 `set` · `clear` 까지 산다. */
        [[nodiscard]] const string* find( string_view name ) const
        {
            for ( const Entry& entry : _listEntry )
            {
                if ( string_view{ entry._name } == name )
                    return &entry._text;
            }
            return nullptr;
        }
        void clear() { _listEntry.clear(); }

    private:
        struct Entry
        {
            string _name{};
            string _text{};
        };
        vector<Entry> _listEntry{};
    };
} // namespace sw

namespace sw
{
    struct AutomationWatchRegistration;

    /**
     * @class AutomationEvaluator
     * @brief 단언 단계의 비교와 결과 판정에 필요한 상태를 모두 쥡니다. 시간 · 입력 · 대기는 모릅니다(그것은 `AutomationStepTimeline` 과 실행기의 일).
     * @details 판정이 읽는 바깥 값(시나리오 프레임 · 산출물 경로 · 오브젝트 매니저)은 단계 문맥(`IAutomationStepContext`)에서 호출마다 받는다 — 판정이 실행기를 알지 못한다.
     *          실패는 `addFailure` 로만 쌓이고, 결과를 정하는 것(`Passed` → `Failed` · `UnhandledLog`)은 실행기의 끝맺음이다.
     *          상용 엔진 비교: 언리얼 Automation Test 의 `FAutomationTestBase`(테스트 기록 · 오류 목록)가 실행기와 갈라진 모양과 같다. 게임 스레드에서만 쓴다.
     */
    class SW_DEV_TOOLS_API AutomationEvaluator
    {
    public:
        /** @param pLogPolicy 세션 수명의 로그 판정(`AutomationSessionSubsystem` 이 든다 — 콘솔도 같은 것을 읽는다). 비면 부른 쪽의 잘못이다. */
        explicit AutomationEvaluator( shared_ptr<AutomationLogPolicy> pLogPolicy );
        /** @brief 이 단계의 선언 · 허용을 지운다 — 단계 사이의 줄은 어느 시나리오의 선언도 아니다. */
        ~AutomationEvaluator();

        AutomationEvaluator( const AutomationEvaluator& )            = delete;
        AutomationEvaluator& operator=( const AutomationEvaluator& ) = delete;

        /**
         * @brief 시나리오가 시작하는 프레임에 판정을 준비합니다 — 로그 허용 정책을 올리고, 감시 값 이력을 만들고, 로그 수집을 시작합니다.
         * @details 실패하지 않는다 — 허용 목록(`<AllowLog>`)은 시나리오 파일을 읽을 때 검사가 끝났다.
         */
        void prepare( const AutomationScenario& scenario );
        /** @brief 로그 수집이 줄에 적을 프레임을 정합니다. */
        void setFrameIndex( uint32 frameIndex ) { _logCapture.setFrameIndex( frameIndex ); }
        /** @brief 로그 수집을 멈춥니다. */
        void stopLogCapture() { _logCapture.stop(); }
        /**
         * @brief 로그 줄 잡기를 시작합니다(이미 시작했으면 그대로). 실행기가 시나리오를 읽은 직후에 부른다 — 시작 조건을 기다리는 동안(시작 씬 로드 · 텍스처 업로드)의
         *        오류도 이 시나리오의 줄이다. 시작할 때(`prepare`)부터 잡으면 그 구간의 줄이 어느 창에도 들지 않아 사라졌다(허브 농장 꽃 텍스처의 D3D11 생성 실패).
         */
        void startLogCapture() { _logCapture.start(); }

        /**
         * @brief 실패 한 줄을 적습니다(시나리오는 계속 진행하고 끝에서 Failed 가 됩니다).
         * @param kind 이 줄의 실패 종류 — 첫 줄의 종류가 통과로 끝맺은 판정의 종류가 된다(`getFirstFailureKind`). 단계 문맥의 `recordFailure` 는 단언이다
         */
        void addFailure( const AutomationStep& step, string_view message, AutomationFailureKind kind = AutomationFailureKind::Assertion );

        /** @brief `<ExpectVisited>` 가 보는 감시 값마다 이번 프레임 값을 읽어 바뀌었으면 적습니다(씬 틱 뒤, 단계 전). */
        void sampleWatches( IAutomationStepContext& context );

        /**
         * @brief 감시 값 단계(`Expect`, `WaitUntil`)의 비교를 봅니다. 감시 값에 값이 없으면 false 이고 @p outMessage 에 이유를 씁니다(값이 있으면 `<감시 값> <규칙>, got <값>`).
         *        @p text 가 `Skip` 이면 @p outMessage 를 쓰지 않는다(맞았는지만 @p outMatched 로 낸다).
         * @tparam TParams 그 단계의 스키마(`AutomationExpectParams` · `AutomationWaitUntilParams`)입니다. 경로 칸 `isAsset` 을 이것으로 읽는다 — 부르는 단계가 제 스키마를 안다.
         */
        template <typename TParams>
        [[nodiscard]] bool compareWatch( const IAutomationStepContext& context, const AutomationStep& step, AutomationWatchText text, bool& outMatched, string& outMessage ) const;

        void runExpect( IAutomationStepContext& context, const AutomationStep& step ) const;
        void runExpectVisited( IAutomationStepContext& context, const AutomationStep& step );
        void runRecord( IAutomationStepContext& context, const AutomationStep& step );
        void runStore( IAutomationStepContext& context, const AutomationStep& step );
        void runExpectLog( IAutomationStepContext& context, const AutomationStep& step );
        /**
         * @brief `<ExpectImage>` 를 미뤄 둡니다 - 인자와 그때의 백엔드(골든이 백엔드마다 따로다)만 지금 읽고, 비교는 시나리오 끝(`evaluateDeferredImages`)에서 한다.
         * @details 판정은 다음 단계 진행에 쓰이지 않는다(실패를 적을 뿐). 예전에는 단계마다 스크린샷 쓰기를 기다려 프레임을 붙잡았다. 같은 파일을 두 번 찍는 시나리오는
         *          읽을 때 거절한다(`AutomationStepValidation::validateScreenshotFiles`) - 미룬 비교가 덮어쓴 그림을 보지 않게.
         */
        void deferExpectImage( IAutomationStepContext& context, const AutomationStep& step );
        /** @brief `<ExpectImagesDiffer>` 를 미뤄 둡니다. 스크린샷은 렌더 스레드가 나중에 쓰므로 `<ExpectImage>` 와 같이 시나리오 끝에서 견준다. */
        void deferExpectImagesDiffer( const AutomationStep& step );
        /** @brief 워커가 낼 값 @p pValue 가 @p limit 이하인지를 시나리오 끝(`evaluateDeferred`)으로 미룹니다(`IAutomationStepContext::deferExpectAtMost`). */
        void deferExpectAtMost( const AutomationStep& step, string description, float64 limit, shared_ptr<const AutomationDeferredValue> pValue );
        /** @brief 미룬 `<ExpectImage>` 와 값 상한을 차례로 판정합니다. 스크린샷과 끝 차단 조건의 뒤의 일이 모두 끝난 뒤(`<Pass/>`) 부른다. */
        void evaluateDeferred( IAutomationStepContext& context );

        /**
         * @brief 로그 게이트입니다. 시작한 시나리오의 처리하지 않은 Warning · Error 줄과 빠진 현지화 키를 모아 보고(`unhandledLogs`)에 싣습니다 — 결과가 실패여도 싣는다.
         *        @p result 가 통과(`Passed`)이고 그 줄이 있으면 결과를 `UnhandledLog`(15)로 바꿀 끝 이유를 돌려줍니다. 이미 진 시나리오는 빈 값이다(원인은 단언 · 시한이다).
         * @details 처리는 `AutomationLogPolicy`(전역 허용 목록의 이 시나리오 항목 + 이 시나리오의 `<ExpectLog>`)가 정한다. id 없는 줄은 허용 목록으로 가릴 수 없다.
         *          빠진 현지화 키는 `LocalizationSubsystem::getMissingKeys` 로 프로세스 전체를 본다(키마다 경고를 한 번만 남기므로 시나리오 앞 기동 구간에 남은 줄도
         *          여기서 잡는다 — id 가 없는 줄이라 `<ExpectLog>` 로만 가릴 수 있다). 허용 항목이 맞은 id 는 `getAllowedLogIDs` 에 남아 보고에 적힌다.
         */
        [[nodiscard]] optional<string> applyLogCheck( AutomationResult result );

        const vector<string>& getFailures() const { return _listFailure; }
        /** @brief 첫 실패 줄의 종류입니다(실패가 없으면 단언 — 읽는 쪽은 `getFailures` 가 비지 않을 때만 쓴다). */
        AutomationFailureKind getFirstFailureKind() const { return _firstFailureKind; }
        /** @brief 기록 실행(`-scenario-update-golden` · `-scenario-record-missing-golden`)이 새로 쓰거나 바꾼 골든 파일(에셋 id)입니다. 리뷰할 목록이다. */
        const vector<string>& getUpdatedGoldens() const { return _listUpdatedGolden; }
        /** @brief 통과했지만 허용치에 가까운 골든의 비교 줄입니다(`GoldenResult::PassNearLimit`, 기록 모드가 아닐 때). 기록 모드로 다시 뜰 목록이다. */
        const vector<string>& getNearLimitGoldens() const { return _listNearLimitGolden; }
        /** @brief 기록 모드가 아닌 실행에서 견준 골든마다의 측정값입니다(보고 `goldenSamples[]` — 실행 사이 흔들림을 모아 잰다). */
        const vector<AutomationGoldenSample>& getGoldenSamples() const { return _listGoldenSample; }
        /** @brief 로그 게이트가 처리하지 않았다고 본 줄입니다. 비어 있지 않으면 실패가 없어도 결과는 `UnhandledLog` 입니다. */
        const vector<string>& getUnhandledLogs() const { return _listUnhandledLog; }
        /** @brief 지금까지 모은 Warning · Error 줄 수입니다(허용 판정 전 — 진행 표시용). */
        uint32 getCapturedWarningErrorCount() const { return _logCapture.getWarningErrorCount(); }
        /** @brief 이 실행에서 허용 항목이 맞은 로그 id 입니다(`scenario-logs --check` 가 낡은 항목을 세는 근거). */
        const vector<string>& getAllowedLogIDs() const { return _listAllowedLogID; }
        /** @brief 이미지 비교 줄들입니다(`park.ppm vs golden 'park' (dx12): 0.4% differing`). */
        const vector<string>& getMetricLines() const { return _listMetricLine; }
        /** @brief 기록 값들입니다(`<Record>` — 측정값이 아니면 백엔드끼리 같아야 한다). */
        const vector<AutomationRecord>& getRecords() const { return _listRecord; }
        /** @brief 시작 때 읽은 판정 정책(`Config/Dev/DevConfig.json:_goldenImage`)입니다. 못 읽었으면 그 이유입니다 — `<AdvanceSimulation>` 의 그리는 끝 프레임 수도 여기서 읽는다. */
        const expected<AutomationGoldenPolicy>& getGoldenPolicy() const { return _goldenPolicy; }

        /** @brief 단계의 감시 값 · 대상 · 키를 읽어 값을 냅니다. 없으면 false 이고(`<SkipUnless>` 같은 단계도 같은 읽기를 쓴다) @p outMessage 에 이유를 씁니다. */
        [[nodiscard]] bool readWatchValue( const IAutomationStepContext& context, const AutomationStep& step, AutomationWatchText text, AutomationWatchValue& outValue, string& outMessage ) const;

    private:
        /**
         * @struct WatchHistory
         * @brief `<ExpectVisited>` 가 보는 감시 값 하나(감시 값 · 대상 · 키)의 값 이력입니다. 시작 프레임부터 프레임마다 읽어 값이 바뀔 때만 적습니다.
         */
        struct WatchHistory
        {
            vector<string> _listValue{}; ///< 바뀐 값(끝의 0 을 정리한 글)
            vector<uint32> _listFrame{}; ///< 그 값이 처음 보인 시나리오 프레임
            string         _watch{};
            string         _target{};
            string         _key{};
        };

        /** @brief 이 실행에서 골든을 처음 가리킨 이미지 단언의 골든 id 와 영역입니다(골든은 그 영역을 줄인 그림이다). */
        struct ReferencedGolden
        {
            string                _goldenID{};
            AutomationImageRegion _region{};
        };

        /** @brief 미룬 `<ExpectImage>` 하나입니다. 단계는 시나리오가 들고 있어 실행 동안 산다. */
        struct DeferredImageCheck
        {
            const AutomationStep* _pStep{ nullptr };
            string                _backendTag{}; ///< 단언한 때의 백엔드(쿠킹 표의 명령줄 이름)
        };

        /** @brief 미룬 값 상한 하나입니다(`deferExpectAtMost`). 값은 워커가 채운다. */
        struct DeferredAtMostCheck
        {
            const AutomationStep*                     _pStep{ nullptr };
            shared_ptr<const AutomationDeferredValue> _pValue{};
            string                                    _description{};
            float64                                   _limit{ 0.0 };
        };

        /** @brief 시작할 때 `<ExpectVisited>` 가 보는 감시 값마다 이력을 만듭니다. */
        void prepareWatches( const AutomationScenario& scenario );
        /** @brief 감시 값 @p watchName 을 대상 · 키로 읽습니다(빈 글은 적지 않은 칸). 단계 판(`readWatchValue( context, step, … )`)과 이력 모으기가 함께 쓴다. */
        [[nodiscard]] bool readWatchValue( const IAutomationStepContext& context, string_view watchName, string_view target, string_view key, AutomationWatchText text,
                                           AutomationWatchValue& outValue, string& outMessage ) const;
        /** @brief 등록된 감시 값 @p registration 을 읽습니다. 글(까닭 · 주어)은 짓지 않는다 — 프레임마다 읽는 이력 모으기가 쓴다. 값이 없으면 false 이고 `outValue._text` 에 이유가 있을 수 있다. */
        [[nodiscard]] bool readRegistered( const IAutomationStepContext& context, const AutomationWatchRegistration& registration, string_view target, string_view key,
                                           AutomationWatchValue& outValue ) const;
        /** @brief (감시 값, 대상, 키)의 이력입니다. 없으면 nullptr 입니다. */
        const WatchHistory* findWatchHistory( string_view watch, string_view target, string_view key ) const;
        /** @brief 미룬 `<ExpectImage>` 하나를 판정합니다(@p backendTag 는 단언한 때의 백엔드). 판정은 `AutomationGoldenUtil::evaluate` · `decide` 한 식이다. */
        void evaluateImage( IAutomationStepContext& context, const AutomationStep& step, string_view backendTag );
        /** @brief 기록 실행에서 골든 @p goldenID 와 그 메타(`*.golden.json`)를 씁니다. @p pPrevious 는 쓰기 전 골든과의 차이(견주지 못했으면 nullptr)입니다. */
        void writeGolden( IAutomationStepContext& context, const AutomationStep& step, const AutomationImage& image, const string& goldenID, string_view backendTag, const utf8* pReason,
                          const AutomationImageDifference* pPrevious, const AutomationGoldenLimits& limits );
        /** @brief 미룬 `<ExpectImagesDiffer>` 하나를 판정합니다. */
        void evaluateImagesDiffer( IAutomationStepContext& context, const AutomationStep& step );

    private:
        AutomationLogCapture              _logCapture;                                           ///< 시나리오 동안의 로그 줄(`<ExpectLog>`, 로그 게이트)
        shared_ptr<AutomationLogPolicy>   _pLogPolicy;                                           ///< 로그 게이트의 선언 · 허용(`<ExpectLog>` · `<AllowLog>`) — 세션이 든 한 벌을 빌린다
        vector<string>                    _listFailure;                                          ///< "frame 40 <Expect> #7: Shooter.WeaponIndex == 1, got 2"
        AutomationFailureKind             _firstFailureKind{ AutomationFailureKind::Assertion }; ///< 첫 실패 줄의 종류(`addFailure`)
        vector<string>                    _listUpdatedGolden;                                    ///< 이 실행이 쓴 골든(에셋 id)
        vector<ReferencedGolden>          _listReferencedGolden;                                 ///< 이 실행의 이미지 단언이 가리킨 골든 — 처음 가리킨 단언만 그 골든을 쓴다
        vector<string>                    _listNearLimitGolden;                                  ///< 통과했지만 허용치에 가까운 골든의 비교 줄
        vector<AutomationGoldenSample>    _listGoldenSample;                                     ///< 기록 모드가 아닌 실행의 골든 측정값
        expected<AutomationGoldenPolicy>  _goldenPolicy;                                         ///< 시작 때 읽은 판정 정책(`Config/Dev/DevConfig.json:_goldenImage`) — 못 읽었으면 이미지 단언마다 그 이유로 진다
        string                            _recordingCommit;                                      ///< 기록 모드가 처음 쓸 때 찾은 커밋(메타에 적는다)
        vector<DeferredImageCheck>        _listDeferredImage;                                    ///< 시나리오 끝에서 판정할 `<ExpectImage>`
        vector<const AutomationStep*>     _listDeferredImagesDiffer;                             ///< 시나리오 끝에서 판정할 `<ExpectImagesDiffer>`
        vector<DeferredAtMostCheck>       _listDeferredAtMost;                                   ///< 시나리오 끝에서 판정할 값 상한(편집기 UI 캡처의 마젠타 비율)
        string                            _goldenFolderID;                                       ///< 골든 폴더(픽스처 도메인의 `golden/<시나리오 폴더>`, 에셋 id)
        string                            _goldenPrefix;                                         ///< 골든 파일 이름의 앞머리(시나리오 이름)
        string                            _goldenScenarioID;                                     ///< 시나리오의 에셋 id — 골든 메타의 `scenario` 칸
        expected<test::BaselineWriteMode> _goldenWriteMode{ test::BaselineWriteMode::Off };      ///< 골든을 쓰는 범위(`-scenario-record-missing-golden` · `-scenario-update-golden`) — 두 깃발을 함께 주면 이미지 단언마다 그 이유로 진다
        vector<string>                    _listUnhandledLog;                                     ///< 로그 게이트가 처리하지 않았다고 본 줄(`[Warning] [호출자] (id=…) 본문`)
        vector<string>                    _listAllowedLogID;                                     ///< 이 실행에서 허용 항목이 맞은 로그 id
        vector<string>                    _listMetricLine;                                       ///< 보고에 적는 지표 값
        vector<AutomationRecord>          _listRecord;                                           ///< 보고에 적는 기록 값(결정성 대조)
        vector<WatchHistory>              _listWatch;                                            ///< `<ExpectVisited>` 가 보는 감시 값 이력
        /// `<Store as="이름">` 이 남긴 감시 값(끝의 0 을 정리한 글). 경계(플레이 · 백엔드 교체 · 모듈 리로드)를 넘긴 뒤 `sameAs` · `differsFrom` 이 비교한다 — 판정은 엔진 쪽이라 리로드 · 교체를 넘어 남고, 시나리오가 시작할 때 비운다
        AutomationTextStore _stored;
    };
} // namespace sw
