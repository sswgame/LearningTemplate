// AutomationEvaluatorTest — 판정의 비교마다 통과와 실패를 한 쌍으로 본다. 시나리오는 `<Expect>` 가 통과할 때만 지나서 비교가 늘 참이 돼도 드러나지 않는다.
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationDeferredValue.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationFrameStats.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationEvaluator.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Text/Localization/LocalizationTestUtil.h"

SW_TEST_FILE_BEGIN( TestAutomationEvaluator )

using namespace sw;

namespace
{
    // 감시 함수는 상태 없는 함수 포인터라 낼 값을 파일 정적으로 둔다. `EvaluatorFixture` 가 케이스마다 처음 값으로 되돌린다.
    float64     s_watchNumber    = 0.0;
    const utf8* s_pWatchText     = "";
    bool        s_bWatchHasValue = true;

    bool readNumber( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
    {
        outValue.setNumber( s_watchNumber );
        return true;
    }

    bool readText( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
    {
        if ( s_bWatchHasValue == false )
        {
            outValue.setText( "the panel is closed" ); // 값이 없는 까닭 — 실패 줄에 실린다
            return false;
        }
        outValue.setText( s_pWatchText );
        return true;
    }

    /** @brief 판정이 실패를 적는 곳만 가진 가짜 문맥입니다. 대기 · 입력 · 파일 되돌리기는 판정이 부르지 않는다. */
    class FakeStepContext final : public IAutomationStepContext
    {
    public:
        vector<string> _listFailure{};
        uint32         _frameIndex{ 0 };

    public:
        void                    recordFailure( const AutomationStep& /*step*/, string_view message ) override { _listFailure.emplace_back( message ); }
        AutomationStepReadiness waitUntilReady( const AutomationStep&, InputSubsystem&, bool, uint32, string_view ) override { return AutomationStepReadiness::Run; }
        bool                    isWaitingForDue() const override { return false; }
        IAutomationStepState*   findHeldStepState( const AutomationStep& ) const override { return _pHeldState.get(); }
        IAutomationStepState&   setHeldStepState( const AutomationStep&, unique_ptr<IAutomationStepState> state ) override
        {
            _pHeldState = std::move( state );
            return *_pHeldState;
        }
        void                  giveUpWait( const AutomationStep&, AutomationFailureKind, string_view, string_view ) override {}
        void                  giveUpAfterFrames( const AutomationStep&, AutomationFailureKind, string_view, uint32, string_view ) override {}
        void                  endScenario( AutomationStepEnd, string_view ) override {}
        void                  deferExpectAtMost( const AutomationStep&, string, float64, shared_ptr<const AutomationDeferredValue> ) override {}
        void                  restoreFileAtEnd( const AbsolutePath&, string ) override {}
        bool                  restoreFilesNow() override { return true; }
        const AbsolutePath&   getOutputFolder() const override { return _outputFolder; }
        AbsolutePath          resolveOutputPath( string_view ) const override { return _outputFolder; }
        uint32                getFrameIndex() const override { return _frameIndex; }
        uint32                convertToFrames( Duration ) const override { return 0; }
        GameObjectManager*    findActiveObjectManager() const override { return nullptr; }
        VirtualInputScript&   getInputScript() override { return _inputScript; }
        InputSubsystem*       findInputManager() const override { return nullptr; }
        AutomationFrameStats& getFrameStats() override { return _frameStats; }
        void                  startLoadWindow() override {}

    private:
        unique_ptr<IAutomationStepState> _pHeldState{};
        AbsolutePath                     _outputFolder{};
        VirtualInputScript               _inputScript{};
        AutomationFrameStats             _frameStats{};
    };

    /** @brief `compareWatch` 한 번의 결과입니다. */
    struct WatchCompareResult
    {
        string _message{};
        bool   _bRead{ false };    ///< 값을 읽고 비교까지 갔다
        bool   _bMatched{ false }; ///< 비교가 맞았다
    };

    /** @brief 수 · 글 감시 값 둘을 올리고 판정 하나를 듭니다. 케이스가 끝나면 등록이 풀린다. */
    struct EvaluatorFixture
    {
        const AutomationWatchRegistration _numberWatch;
        const AutomationWatchRegistration _textWatch;
        Subscription                      _numberSubscription;
        Subscription                      _textSubscription;
        FakeStepContext                   _context;
        AutomationEvaluator               _evaluator;

        EvaluatorFixture()
            : _numberWatch{ AutomationWatchRegistration::makeQueryWatch( "EvaluatorTest.Number", "", &readNumber, false, false, AutomationReadSource::Simulation ) }
            , _textWatch{ AutomationWatchRegistration::makeQueryWatch( "EvaluatorTest.Text", "", &readText, false, false, AutomationReadSource::Simulation ) }
            , _numberSubscription{ AutomationWatchRegistry::subscribeEntry( &_numberWatch ) }
            , _textSubscription{ AutomationWatchRegistry::subscribeEntry( &_textWatch ) }
            , _context{}
            , _evaluator{ make_shared<AutomationLogPolicy>() }
        {
            s_watchNumber    = 0.0;
            s_pWatchText     = "";
            s_bWatchHasValue = true;
        }

        /** @brief 속성 쌍으로 단계 하나를 짓습니다(시나리오 읽기가 내는 것과 같은 모양). */
        static AutomationStep makeStep( const utf8* pKind, std::initializer_list<AutomationAttribute> listAttribute )
        {
            AutomationStep step{};
            step._kind = pKind;
            for ( const AutomationAttribute& attribute : listAttribute )
            {
                step.setAttribute( attribute._name, attribute._value );
            }
            return step;
        }

        /** @brief `<Expect>` 의 속성으로 비교 하나를 돌립니다(글을 짓는 길). */
        WatchCompareResult compare( std::initializer_list<AutomationAttribute> listAttribute ) const
        {
            const AutomationStep         step   = makeStep( "Expect", listAttribute );
            const AutomationExpectParams params = step.readValidatedProperties<AutomationExpectParams>();
            WatchCompareResult                 result;
            result._bRead = _evaluator.compareWatch( _context, params, AutomationWatchText::Build, result._bMatched, result._message );
            return result;
        }

        /** @brief 수 감시 값의 비교 @p pRule 이 @p pOperand 와 맞는지입니다. 값을 읽지 못했으면 false 입니다. */
        bool matchesNumber( const utf8* pRule, const utf8* pOperand ) const
        {
            const WatchCompareResult result = compare( {
                AutomationAttribute{ "watch", "EvaluatorTest.Number" },
                AutomationAttribute{   pRule,               pOperand },
            } );
            return result._bRead && result._bMatched;
        }

        /** @brief 글 감시 값의 비교입니다. */
        bool matchesText( const utf8* pRule, const utf8* pOperand ) const
        {
            const WatchCompareResult result = compare( {
                AutomationAttribute{ "watch", "EvaluatorTest.Text" },
                AutomationAttribute{   pRule,             pOperand },
            } );
            return result._bRead && result._bMatched;
        }

        /** @brief 감시 값 @p pWatch 의 지금 값을 @p pName 으로 기억합니다(`<Store>`). */
        void store( const utf8* pWatch, const utf8* pName )
        {
            _evaluator.runStore( _context, makeStep( "Store", {
                                                                  AutomationAttribute{ "watch", pWatch },
                                                                  AutomationAttribute{    "as",  pName },
            } ) );
        }
    };
} // namespace

// 수 비교 넷. 변이: 비교 하나가 늘 참을 내면 그 줄의 실패 쪽이 진다.
SW_TEST_CASE( AutomationEvaluatorTest, NumberRulesPassAndFail )
{
    EvaluatorFixture fixture;
    s_watchNumber = 3.0;
    SW_EXPECT_TRUE( fixture.matchesNumber( "equals", "3" ) );
    SW_EXPECT_FALSE( fixture.matchesNumber( "equals", "4" ) );
    SW_EXPECT_TRUE( fixture.matchesNumber( "atLeast", "3" ) );
    SW_EXPECT_FALSE( fixture.matchesNumber( "atLeast", "3.5" ) );
    SW_EXPECT_TRUE( fixture.matchesNumber( "atMost", "3" ) );
    SW_EXPECT_FALSE( fixture.matchesNumber( "atMost", "2" ) );

    // 변수 이름에 `near` · `far` 를 쓰지 않는다 — Windows 헤더의 매크로다.
    const auto compareNear = [&fixture]( const utf8* pOperand )
    {
        return fixture.compare( {
            AutomationAttribute{     "watch", "EvaluatorTest.Number" },
            AutomationAttribute{      "near",               pOperand },
            AutomationAttribute{ "tolerance",                  "0.1" },
        } );
    };
    SW_EXPECT_TRUE( compareNear( "3.05" )._bMatched );
    const WatchCompareResult outside = compareNear( "3.5" );
    SW_EXPECT_TRUE( outside._bRead ); // 값은 읽혔고 비교가 졌다
    SW_EXPECT_FALSE( outside._bMatched );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Number near 3.5, got 3" ), outside._message );

    // 실패 글은 `<주어> <규칙>, got <값>` 한 꼴이다.
    const WatchCompareResult notEqual = fixture.compare( {
        AutomationAttribute{  "watch", "EvaluatorTest.Number" },
        AutomationAttribute{ "equals",                    "4" },
    } );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Number == 4, got 3" ), notEqual._message );
    const WatchCompareResult tooSmall = fixture.compare( {
        AutomationAttribute{   "watch", "EvaluatorTest.Number" },
        AutomationAttribute{ "atLeast",                  "3.5" },
    } );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Number >= 3.5, got 3" ), tooSmall._message );
}

// 글 비교 둘과, 글 값에 수 비교를 건 단계. 수 값도 `is` 로 견줄 수 있다(끝의 0 을 정리한 글).
SW_TEST_CASE( AutomationEvaluatorTest, TextRulesPassAndFail )
{
    EvaluatorFixture fixture;
    s_pWatchText  = "Harvest";
    s_watchNumber = 3.0;
    SW_EXPECT_TRUE( fixture.matchesText( "is", "Harvest" ) );
    SW_EXPECT_FALSE( fixture.matchesText( "is", "Idle" ) );
    SW_EXPECT_FALSE( fixture.matchesText( "is", "harvest" ) ); // 대소문자를 가린다
    SW_EXPECT_TRUE( fixture.matchesText( "isOneOf", "Idle, Harvest" ) );
    SW_EXPECT_FALSE( fixture.matchesText( "isOneOf", "Idle,Sleep" ) );
    SW_EXPECT_TRUE( fixture.matchesNumber( "is", "3" ) );
    SW_EXPECT_FALSE( fixture.matchesNumber( "is", "3.0" ) );

    const WatchCompareResult wrongState = fixture.compare( {
        AutomationAttribute{ "watch", "EvaluatorTest.Text" },
        AutomationAttribute{    "is",               "Idle" },
    } );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Text is 'Idle', got Harvest" ), wrongState._message );
    const WatchCompareResult notListed = fixture.compare( {
        AutomationAttribute{   "watch", "EvaluatorTest.Text" },
        AutomationAttribute{ "isOneOf",         "Idle,Sleep" },
    } );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Text is one of 'Idle,Sleep', got Harvest" ), notListed._message );

    // 글 값은 수로 견줄 수 없다 — 통과도 실패도 아니고 읽지 못한 것으로 낸다(실행기가 그 글을 실패 줄로 적는다).
    const WatchCompareResult numberRuleOnText = fixture.compare( {
        AutomationAttribute{  "watch", "EvaluatorTest.Text" },
        AutomationAttribute{ "equals",                  "1" },
    } );
    SW_EXPECT_FALSE( numberRuleOnText._bRead );
    SW_EXPECT_FALSE( numberRuleOnText._bMatched );
    SW_EXPECT_TRUE( numberRuleOnText._message.find( "EvaluatorTest.Text is text ('Harvest')" ) == 0 );
}

// `isAsset` 은 GUID 참조를 색인의 경로로 풀어 글 감시와 견준다. 변이: 풀지 않고 `guid:…` 글로 견주면 통과 쪽이 진다.
SW_TEST_CASE( AutomationEvaluatorTest, AssetRulePassesAndFails )
{
    const optional<AssetGUID> watchedGUID = AssetGUID::tryParse( "0000000000000000000000000000a001" );
    const optional<AssetGUID> otherGUID   = AssetGUID::tryParse( "0000000000000000000000000000a002" );
    SW_REQUIRE_TRUE( watchedGUID.has_value() && otherGUID.has_value() );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ *watchedGUID, "common/data/watched.xml" }, AssetIndexEntry{ *otherGUID, "common/data/other.xml" } } } );
    expected<AssetIndex> index = AssetIndex::merge( listLayer );
    SW_REQUIRE_TRUE( index.has_value() );
    const test::ScopedAssetIndex scope{ std::move( *index ) };

    EvaluatorFixture fixture;
    s_pWatchText = "common/data/watched.xml";
    SW_EXPECT_TRUE( fixture.matchesText( "isAsset", "guid:0000000000000000000000000000a001" ) );
    const WatchCompareResult otherAsset = fixture.compare( {
        AutomationAttribute{   "watch",                   "EvaluatorTest.Text" },
        AutomationAttribute{ "isAsset", "guid:0000000000000000000000000000a002" },
    } );
    SW_EXPECT_TRUE( otherAsset._bRead );
    SW_EXPECT_FALSE( otherAsset._bMatched );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Text is asset 'common/data/other.xml', got common/data/watched.xml" ), otherAsset._message );
}

// 기억한 값과 견주는 넷(`sameAs` · `differsFrom` · `oppositeOf` · `increaseBy`). 기억한 적 없는 이름은 비교가 아니라 읽기 실패다.
SW_TEST_CASE( AutomationEvaluatorTest, StoredValueRulesPassAndFail )
{
    EvaluatorFixture fixture;
    s_watchNumber = 3.0;

    const WatchCompareResult nothingStored = fixture.compare( {
        AutomationAttribute{  "watch", "EvaluatorTest.Number" },
        AutomationAttribute{ "sameAs",               "before" },
    } );
    SW_EXPECT_FALSE( nothingStored._bRead );
    SW_EXPECT_TRUE( nothingStored._message.find( "nothing was stored as 'before'" ) != string::npos );
    const WatchCompareResult nothingToNegate = fixture.compare( {
        AutomationAttribute{      "watch", "EvaluatorTest.Number" },
        AutomationAttribute{ "oppositeOf",               "before" },
    } );
    SW_EXPECT_FALSE( nothingToNegate._bRead );
    SW_EXPECT_TRUE( nothingToNegate._message.find( "no number was remembered as 'before'" ) != string::npos );
    const WatchCompareResult nothingToCountFrom = fixture.compare( {
        AutomationAttribute{        "watch", "EvaluatorTest.Number" },
        AutomationAttribute{   "increaseBy",                    "1" },
        AutomationAttribute{ "increaseFrom",               "before" },
    } );
    SW_EXPECT_FALSE( nothingToCountFrom._bRead );
    SW_EXPECT_TRUE( nothingToCountFrom._message.find( "EvaluatorTest.Number (increaseFrom 'before')" ) == 0 );

    fixture.store( "EvaluatorTest.Number", "before" ); // 3
    SW_EXPECT_TRUE( fixture._context._listFailure.empty() );
    SW_EXPECT_TRUE( fixture.matchesNumber( "sameAs", "before" ) );
    SW_EXPECT_FALSE( fixture.matchesNumber( "differsFrom", "before" ) );
    SW_EXPECT_FALSE( fixture.matchesNumber( "oppositeOf", "before" ) );
    const WatchCompareResult unchanged = fixture.compare( {
        AutomationAttribute{       "watch", "EvaluatorTest.Number" },
        AutomationAttribute{ "differsFrom",               "before" },
    } );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Number differs from before ('3'), got 3" ), unchanged._message );

    s_watchNumber = 5.0;
    SW_EXPECT_FALSE( fixture.matchesNumber( "sameAs", "before" ) );
    SW_EXPECT_TRUE( fixture.matchesNumber( "differsFrom", "before" ) );
    const auto increase = [&fixture]( const utf8* pBy )
    {
        return fixture.compare( {
            AutomationAttribute{        "watch", "EvaluatorTest.Number" },
            AutomationAttribute{   "increaseBy",                    pBy },
            AutomationAttribute{ "increaseFrom",               "before" },
        } );
    };
    SW_EXPECT_TRUE( increase( "2" )._bMatched );
    const WatchCompareResult notEnough = increase( "3" );
    SW_EXPECT_TRUE( notEnough._bRead );
    SW_EXPECT_FALSE( notEnough._bMatched );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Number increase by 3 from before ('3'), got 5" ), notEnough._message );

    s_watchNumber = -3.0;
    SW_EXPECT_TRUE( fixture.matchesNumber( "oppositeOf", "before" ) );

    // 허용 폭을 적으면 글이 아니라 수로 견준다.
    s_watchNumber      = 3.05;
    const auto sameAs = [&fixture]( const utf8* pWatch, const utf8* pName, const utf8* pTolerance )
    {
        return fixture.compare( {
            AutomationAttribute{     "watch",     pWatch },
            AutomationAttribute{    "sameAs",      pName },
            AutomationAttribute{ "tolerance", pTolerance },
        } );
    };
    SW_EXPECT_FALSE( fixture.matchesNumber( "sameAs", "before" ) );
    SW_EXPECT_TRUE( sameAs( "EvaluatorTest.Number", "before", "0.1" )._bMatched );
    SW_EXPECT_FALSE( sameAs( "EvaluatorTest.Number", "before", "0.01" )._bMatched );

    // 글 값에 허용 폭을 걸면 읽기 실패다.
    s_pWatchText = "Harvest";
    fixture.store( "EvaluatorTest.Text", "state" );
    SW_EXPECT_TRUE( fixture.matchesText( "sameAs", "state" ) );
    const WatchCompareResult toleranceOnText = sameAs( "EvaluatorTest.Text", "state", "0.1" );
    SW_EXPECT_FALSE( toleranceOnText._bRead );
    SW_EXPECT_TRUE( toleranceOnText._message.find( "tolerance compares numbers" ) != string::npos );
    s_pWatchText = "Idle";
    SW_EXPECT_FALSE( fixture.matchesText( "sameAs", "state" ) );
    SW_EXPECT_TRUE( fixture.matchesText( "differsFrom", "state" ) );
}

// 여러 줄 값(오브젝트별 해시)은 달라진 줄만 적는다. 결함: 기억한 쪽과 지금 쪽의 다른 줄을 더한 수를 "기억한 N 줄 중" 으로 적어, 한 줄이 바뀌면 "2 of 1 stored line(s)" 이 나왔다.
SW_TEST_CASE( AutomationEvaluatorTest, MultiLineDifferenceCountsStoredAndNewLinesApart )
{
    EvaluatorFixture fixture;
    s_pWatchText = "a 1\nb 2";
    fixture.store( "EvaluatorTest.Text", "lines" );
    const auto compareLines = [&fixture]( const utf8* pRule )
    {
        return fixture.compare( {
            AutomationAttribute{ "watch", "EvaluatorTest.Text" },
            AutomationAttribute{   pRule,              "lines" },
        } );
    };
    const WatchCompareResult same = compareLines( "sameAs" );
    SW_EXPECT_TRUE( same._bMatched );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Text same as lines, the text is the same" ), same._message );

    s_pWatchText               = "a 1\nb 3\nc 4";
    const WatchCompareResult changed = compareLines( "sameAs" );
    SW_EXPECT_TRUE( changed._bRead );
    SW_EXPECT_FALSE( changed._bMatched );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Text same as lines, 1 of 2 stored line(s) differ, 2 line(s) are new: stored only 'b 2', now only 'b 3', now only 'c 4'" ), changed._message );
    SW_EXPECT_TRUE( compareLines( "differsFrom" )._bMatched );
}

// 값이 없거나 등록이 빠진 감시 값은 비교까지 가지 않는다. 글을 짓지 않는 길(`WaitUntil` 의 대기 프레임)은 출력 글을 건드리지 않는다.
SW_TEST_CASE( AutomationEvaluatorTest, MissingValueAndUnregisteredWatchAreNotComparisons )
{
    EvaluatorFixture fixture;
    const WatchCompareResult unregistered = fixture.compare( {
        AutomationAttribute{  "watch", "EvaluatorTest.Gone" },
        AutomationAttribute{ "equals",                  "1" },
    } );
    SW_EXPECT_FALSE( unregistered._bRead );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Gone is no longer registered" ), unregistered._message );

    s_bWatchHasValue           = false;
    const WatchCompareResult noValue = fixture.compare( {
        AutomationAttribute{ "watch", "EvaluatorTest.Text" },
        AutomationAttribute{   "key",               "slot" },
        AutomationAttribute{    "is",               "Idle" },
    } );
    SW_EXPECT_FALSE( noValue._bRead );
    SW_EXPECT_FALSE( noValue._bMatched );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Text(slot) has no value (the panel is closed)" ), noValue._message );

    s_watchNumber                       = 3.0;
    const AutomationStep         step   = EvaluatorFixture::makeStep( "WaitUntil", {
                                                                                       AutomationAttribute{  "watch", "EvaluatorTest.Number" },
                                                                                       AutomationAttribute{ "equals",                    "4" },
    } );
    const AutomationExpectParams params = step.readValidatedProperties<AutomationExpectParams>();
    string                       text   = "untouched";
    bool                         bMatched = true;
    SW_EXPECT_TRUE( fixture._evaluator.compareWatch( fixture._context, params, AutomationWatchText::Skip, bMatched, text ) );
    SW_EXPECT_FALSE( bMatched );
    SW_EXPECT_EQUAL( string( "untouched" ), text );
}

// 단계 함수가 문맥에 적는 실패 줄. 통과는 줄을 남기지 않고, 값이 없으면 `Expect` 접두 없이 까닭 그대로다.
SW_TEST_CASE( AutomationEvaluatorTest, StepsRecordOneFailureLinePerMiss )
{
    using Fixture = EvaluatorFixture;
    Fixture fixture;
    s_watchNumber = 3.0;
    fixture._evaluator.runExpect( fixture._context, Fixture::makeStep( "Expect", {
                                                                                     AutomationAttribute{  "watch", "EvaluatorTest.Number" },
                                                                                     AutomationAttribute{ "equals",                    "3" },
    } ) );
    SW_EXPECT_TRUE( fixture._context._listFailure.empty() );
    fixture._evaluator.runExpect( fixture._context, Fixture::makeStep( "Expect", {
                                                                                     AutomationAttribute{  "watch", "EvaluatorTest.Number" },
                                                                                     AutomationAttribute{ "equals",                    "4" },
    } ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, fixture._context._listFailure.size() );
    SW_EXPECT_EQUAL( string( "Expect EvaluatorTest.Number == 4, got 3" ), fixture._context._listFailure[0] );

    fixture._context._frameIndex = 12;
    const AutomationStep recordNumber = Fixture::makeStep( "Record", {
                                                                         AutomationAttribute{ "watch", "EvaluatorTest.Number" }
    } );
    fixture._evaluator.runRecord( fixture._context, recordNumber );
    SW_REQUIRE_EQUAL( size_t{ 1 }, fixture._evaluator.getRecords().size() );
    SW_EXPECT_TRUE( ( fixture._evaluator.getRecords()[0] == AutomationRecord{ 12, "EvaluatorTest.Number", "3", false } ) );

    s_bWatchHasValue                = false;
    const AutomationStep expectText = Fixture::makeStep( "Expect", {
                                                                       AutomationAttribute{ "watch", "EvaluatorTest.Text" },
                                                                       AutomationAttribute{    "is",               "Idle" },
    } );
    const AutomationStep recordText = Fixture::makeStep( "Record", {
                                                                       AutomationAttribute{ "watch", "EvaluatorTest.Text" }
    } );
    fixture._evaluator.runExpect( fixture._context, expectText );
    fixture._evaluator.runRecord( fixture._context, recordText );
    fixture.store( "EvaluatorTest.Text", "state" );
    SW_REQUIRE_EQUAL( size_t{ 4 }, fixture._context._listFailure.size() );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Text has no value (the panel is closed)" ), fixture._context._listFailure[1] );
    SW_EXPECT_EQUAL( string( "Record EvaluatorTest.Text has no value (the panel is closed)" ), fixture._context._listFailure[2] );
    SW_EXPECT_EQUAL( string( "Store EvaluatorTest.Text has no value (the panel is closed)" ), fixture._context._listFailure[3] );
    SW_EXPECT_EQUAL( size_t{ 1 }, fixture._evaluator.getRecords().size() ); // 값이 없는 기록은 남지 않는다

    // 읽지 못한 `<Store>` 는 이름을 남기지 않는다 — 뒤의 `sameAs` 가 빈 글과 견줘 통과하지 않는다.
    s_bWatchHasValue          = true;
    s_pWatchText              = "";
    const WatchCompareResult sameAs = fixture.compare( {
        AutomationAttribute{  "watch", "EvaluatorTest.Text" },
        AutomationAttribute{ "sameAs",              "state" },
    } );
    SW_EXPECT_FALSE( sameAs._bRead );
}

// `<ExpectLog>` 는 잡은 줄을 id · 담긴 글 · 시작 프레임으로 센다. 변이: `count` 를 "이상" 으로 읽으면 한 번 더 남은 줄을 놓친다.
SW_TEST_CASE( AutomationEvaluatorTest, ExpectLogCountsTheCapturedLines )
{
    using Fixture = EvaluatorFixture;
    Fixture fixture;
    fixture._evaluator.startLogCapture();
    fixture._evaluator.setFrameIndex( 1 );
    SW_LOG_INFO_ID( "Test.EvaluatorLine", "first" );
    fixture._evaluator.setFrameIndex( 2 );
    SW_LOG_INFO_ID( "Test.EvaluatorLine", "second" );
    fixture._evaluator.stopLogCapture();

    const auto expectLog = [&fixture]( std::initializer_list<AutomationAttribute> listAttribute )
    {
        const size_t before = fixture._context._listFailure.size();
        fixture._evaluator.runExpectLog( fixture._context, Fixture::makeStep( "ExpectLog", listAttribute ) );
        return fixture._context._listFailure.size() == before ? string{} : fixture._context._listFailure.back();
    };
    SW_EXPECT_EQUAL( string{}, expectLog( {
                                   AutomationAttribute{    "id", "Test.EvaluatorLine" },
                                   AutomationAttribute{ "count",                  "2" },
    } ) );
    SW_EXPECT_EQUAL( string( "ExpectLog id 'Test.EvaluatorLine' count == 1, got 2" ), expectLog( {
                                                                                          AutomationAttribute{    "id", "Test.EvaluatorLine" },
                                                                                          AutomationAttribute{ "count",                  "1" },
    } ) );
    SW_EXPECT_EQUAL( string{}, expectLog( {
                                   AutomationAttribute{      "id", "Test.EvaluatorLine" },
                                   AutomationAttribute{ "atLeast",                  "2" },
    } ) );
    SW_EXPECT_EQUAL( string( "ExpectLog id 'Test.EvaluatorLine' count >= 3, got 2" ), expectLog( {
                                                                                          AutomationAttribute{      "id", "Test.EvaluatorLine" },
                                                                                          AutomationAttribute{ "atLeast",                  "3" },
    } ) );
    SW_EXPECT_EQUAL( string{}, expectLog( {
                                   AutomationAttribute{    "id", "Test.EvaluatorLine" },
                                   AutomationAttribute{ "since",                  "2" },
                                   AutomationAttribute{ "count",                  "1" },
    } ) );
    SW_EXPECT_EQUAL( string{}, expectLog( {
                                   AutomationAttribute{       "id", "Test.EvaluatorLine" },
                                   AutomationAttribute{ "contains",             "second" },
                                   AutomationAttribute{    "count",                  "1" },
    } ) );
    SW_EXPECT_EQUAL( string( "ExpectLog id 'Test.EvaluatorLine' containing 'third' count >= 1, got 0" ), expectLog( {
                                                                                                             AutomationAttribute{       "id", "Test.EvaluatorLine" },
                                                                                                             AutomationAttribute{ "contains",              "third" },
                                                                                                             AutomationAttribute{  "atLeast",                  "1" },
    } ) );
}

// 미룬 값 상한(`deferExpectAtMost`)은 끝에서 한 번 판정한다. 넘은 값 · 끝내 나오지 않은 값 · 잴 수 없던 값이 모두 실패다 — 나오지 않은 값을 통과로 읽지 않는다.
SW_TEST_CASE( AutomationEvaluatorTest, DeferredLimitFailsWhenOverOrNeverMeasured )
{
    EvaluatorFixture                          fixture;
    const AutomationStep                      step     = EvaluatorFixture::makeStep( "Expect", {} );
    const shared_ptr<AutomationDeferredValue> pUnder   = AutomationDeferredValue::create();
    const shared_ptr<AutomationDeferredValue> pOver    = AutomationDeferredValue::create();
    const shared_ptr<AutomationDeferredValue> pPending = AutomationDeferredValue::create();
    const shared_ptr<AutomationDeferredValue> pFailed  = AutomationDeferredValue::create();
    pUnder->publish( 0.25 );
    pOver->publish( 0.5 );
    pFailed->abandon();
    fixture._evaluator.deferExpectAtMost( step, "under", 0.3, pUnder );
    fixture._evaluator.deferExpectAtMost( step, "over", 0.3, pOver );
    fixture._evaluator.deferExpectAtMost( step, "pending", 0.3, pPending );
    fixture._evaluator.deferExpectAtMost( step, "failed", 0.3, pFailed );
    SW_EXPECT_TRUE( fixture._context._listFailure.empty() ); // 미루는 동안은 판정하지 않는다

    fixture._evaluator.evaluateDeferred( fixture._context );
    SW_REQUIRE_EQUAL( size_t{ 3 }, fixture._context._listFailure.size() );
    SW_EXPECT_EQUAL( string( "over, got 0.5" ), fixture._context._listFailure[0] );
    SW_EXPECT_TRUE( fixture._context._listFailure[1].find( "pending: the value was never measured" ) == 0 );
    SW_EXPECT_EQUAL( string( "failed: the value could not be measured" ), fixture._context._listFailure[2] );

    fixture._evaluator.evaluateDeferred( fixture._context ); // 판정한 것은 비운다 — 두 번 적지 않는다
    SW_EXPECT_EQUAL( size_t{ 3 }, fixture._context._listFailure.size() );
}

// `<ExpectVisited>` 는 프레임마다 모은 값 이력에서 차례를 본다. 같은 값이 이어지는 프레임은 이력에 한 번만 남는다.
SW_TEST_CASE( AutomationEvaluatorTest, ExpectVisitedFollowsTheSampledOrder )
{
    EvaluatorFixture   fixture;
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario
                         .parse( "<Scenario name=\"test.visited\"><ExpectVisited watch=\"EvaluatorTest.Text\" sequence=\"Idle, Harvest\"/>"
                                 "<ExpectVisited watch=\"EvaluatorTest.Text\" sequence=\"Harvest, Idle\"/><ExpectVisited watch=\"EvaluatorTest.Text\" is=\"Harvest\" since=\"4\"/><Pass/></Scenario>",
                                 "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_TRUE( scenario.getSteps().size() >= 3 );
    fixture._evaluator.prepare( scenario );
    const auto sample = [&fixture]( uint32 frameIndex, const utf8* pText )
    {
        fixture._context._frameIndex = frameIndex;
        s_pWatchText                 = pText;
        fixture._evaluator.sampleWatches( fixture._context );
    };
    sample( 1, "Idle" );
    sample( 2, "Idle" );
    sample( 3, "Harvest" );
    fixture._evaluator.stopLogCapture();

    fixture._evaluator.runExpectVisited( fixture._context, scenario.getSteps()[0] );
    SW_EXPECT_TRUE( fixture._context._listFailure.empty() );
    fixture._evaluator.runExpectVisited( fixture._context, scenario.getSteps()[1] );
    SW_REQUIRE_EQUAL( size_t{ 1 }, fixture._context._listFailure.size() );
    SW_EXPECT_EQUAL( string( "EvaluatorTest.Text never went through 'Harvest > Idle' since frame 0 (missing 'Idle'), saw: Idle@1 > Harvest@3" ), fixture._context._listFailure[0] );
    // `since` 프레임에 이미 들어 있던 값(그 앞의 마지막 바뀜)도 거친 것으로 본다.
    fixture._evaluator.runExpectVisited( fixture._context, scenario.getSteps()[2] );
    SW_EXPECT_EQUAL( size_t{ 1 }, fixture._context._listFailure.size() );
}

// 로그 게이트(`applyLogCheck`)는 통과한 시나리오만 뒤집는다. 처리하지 않은 줄은 진 실행에도 남고, 선언한 id 는 줄이 되지 않는다.
// 줄은 시나리오 앞에 빠진 현지화 키로 만든다 — 줄을 직접 남기면 이 실행기의 로그 게이트가 케이스를 먼저 떨어뜨린다. id 없는 줄 · 허용 목록의 판정은 `TestAutomationLogPolicy.cpp` 가 본다.
SW_TEST_CASE( AutomationEvaluatorTest, LogGateTurnsOnlyAPassIntoUnhandled, ._timeout = Duration::fromSeconds( 60 ), ._bIsolated = true )
{
    using test::LocalizationTestUtil;
    SW_EXPECT_LOG( "Localization.MissingKey" );
    const test::ScopedScratchDomain domain;
    LocalizationSubsystem&          localization = engine::getSubsystem<LocalizationSubsystem>();
    LocalizationTestUtil::writeSourceTable( domain.getFolder(), "en", R"("ui.title": { "source": "Title" })" );
    const AbsolutePath projectPath = LocalizationTestUtil::writeProject( domain.getFolder(), "en", "[]" );
    SW_REQUIRE_TRUE( localization.mountProject( test::ScopedScratchDomain::toID( projectPath ), LocalizationScope::Game ) ); // 글이 하나도 없으면 빠진 키를 세지 않는다
    localization.clearMissingKeys();
    (void)localization.getString( hashed_string( "evaluator.missing" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, localization.getMissingKeys().size() );

    constexpr const utf8* kLine = "[Warning] [LocalizationSubsystem] (id=Localization.MissingKey) Missing localized text for key 'evaluator.missing' (before the scenario started)";
    EvaluatorFixture      fixture;
    SW_EXPECT_FALSE( fixture._evaluator.applyLogCheck( AutomationResult::Failed ).has_value() ); // 이미 진 까닭을 덮지 않는다
    SW_REQUIRE_EQUAL( size_t{ 1 }, fixture._evaluator.getUnhandledLogs().size() );
    SW_EXPECT_EQUAL( string( kLine ), fixture._evaluator.getUnhandledLogs()[0] );
    SW_EXPECT_TRUE( fixture._evaluator.getFailures().empty() );

    const optional<string> advice = fixture._evaluator.applyLogCheck( AutomationResult::Passed );
    SW_REQUIRE_TRUE( advice.has_value() );
    SW_EXPECT_TRUE_MSG( advice->find( "1 unhandled Warning/Error log line(s), 0 without a log id" ) == 0, *advice );
    SW_REQUIRE_EQUAL( size_t{ 1 }, fixture._evaluator.getFailures().size() );
    SW_EXPECT_EQUAL( string( "unhandled log: " ) + kLine, fixture._evaluator.getFailures()[0] );

    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.declared\"><ExpectLog id=\"Localization.MissingKey\" count=\"1\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    AutomationEvaluator declared{ make_shared<AutomationLogPolicy>() };
    declared.prepare( scenario );
    declared.stopLogCapture();
    SW_EXPECT_FALSE( declared.applyLogCheck( AutomationResult::Passed ).has_value() );
    SW_EXPECT_TRUE( declared.getUnhandledLogs().empty() );

    localization.unmountProjects( LocalizationScope::Game );
    localization.clearMissingKeys();
}

// 실패 줄은 단계 위치로 시작하고, 판정의 종류는 첫 줄의 것이다(뒤의 단언이 대기 시한을 덮지 않는다).
SW_TEST_CASE( AutomationEvaluatorTest, FirstFailureKindStays )
{
    SW_EXPECT_LOG( "Automation.EvaluationWarning" );
    EvaluatorFixture fixture;
    AutomationStep   step = EvaluatorFixture::makeStep( "WaitUntil", {} );
    step._frameIndex      = 40;
    step._orderInFile     = 6;
    fixture._evaluator.addFailure( step, "gave up", AutomationFailureKind::WaitTimeout );
    fixture._evaluator.addFailure( step, "later" );
    SW_REQUIRE_EQUAL( size_t{ 2 }, fixture._evaluator.getFailures().size() );
    SW_EXPECT_EQUAL( string( "frame 40 <WaitUntil> #7: gave up" ), fixture._evaluator.getFailures()[0] );
    SW_EXPECT_TRUE( fixture._evaluator.getFirstFailureKind() == AutomationFailureKind::WaitTimeout );
}

SW_TEST_FILE_END()
