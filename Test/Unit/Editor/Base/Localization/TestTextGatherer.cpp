// TextGathererTest — 번역 글 수집: 코드 매크로(`SW_LOCTEXT` · `SW_LOCFORMAT` · `SW_LOCKEY`) 읽기, 같은 키의 다른 원문 · 틀린 메시지 구문, 원문 표에 합치기(nogpu).
// 리플렉션 XML 수집 케이스는 손으로 만든 타입을 전역 TypeRegistry 에 영구히 올려야 해 아직 옮기지 않았다(반사 테스트 타입 자리로 옮길 일).
#include "pch.h"

#include "Editor/Base/Localization/TextGatherer.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Text/Localization/LocalizationProject.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Localization/TextGathererTestAccess.h"

namespace sw
{
    /** @struct TextGatherReportTestAccess @brief `TextGatherReport` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextGatherReportTestAccess
    {
        static bool hasTextChanges( const TextGatherReport& self ) { return self._listAdded.empty() == false || self._listChanged.empty() == false || self._listRemoved.empty() == false; }
    };

    /** @brief 수집 테스트의 동작 칸 구조체입니다. 글 칸 하나는 번역하고 하나는 번역하지 않는다. */
    REFLECT( HideInMenu )
    struct TextGathererTestHintParams
    {
        REFLECT_BODY();

        PROPERTY( Meta = "Localizable" )
        string _text;
        PROPERTY( Meta = "NotLocalizable" )
        string _style;
    };

    struct TextGathererTestHintAction
    {
        static ActionResult run( ActionContext& /*context*/, const TextGathererTestHintParams& /*params*/ ) { return ActionResult::Succeeded; }
    };

    SW_GAME_ACTION( TextGathererTestHint, "test.gatherhint", TextGathererTestHintParams, &TextGathererTestHintAction::run );
} // namespace sw

SW_TEST_FILE_BEGIN( TestTextGatherer )

namespace
{
    struct TextGathererTestInternal
    {
        static const sw::GatheredText* tryGetText( const sw::TextGatherer& gatherer, sw::string_view key )
        {
            for ( const sw::GatheredText& text : sw::TextGathererTestAccess::getTexts( gatherer ) )
            {
                if ( text._key == key )
                    return &text;
            }
            return nullptr;
        }

        static void gatherXML( sw::TextGatherer& gatherer, sw::string_view xmlText, sw::string_view originName )
        {
            sw::XMLDocument document;
            SW_REQUIRE_TRUE( document.parse( xmlText, originName ) );
            gatherer.gatherReflectedXML( document.getRoot(), originName );
        }

        static bool hasIssueContaining( const sw::vector<sw::TextGatherIssue>& listIssue, sw::string_view fragment, sw::LogLevel severity )
        {
            for ( const sw::TextGatherIssue& issue : listIssue )
            {
                const bool bMatches = issue._severity == severity && ( issue._message.find( sw::string( fragment ) ) != sw::string::npos || issue._location.find( sw::string( fragment ) ) != sw::string::npos );
                if ( bMatches )
                    return true;
            }
            return false;
        }

        static bool contains( const sw::vector<sw::string>& listValue, sw::string_view value )
        {
            for ( const sw::string& existing : listValue )
            {
                if ( existing == value )
                    return true;
            }
            return false;
        }
    };
} // namespace

/**
 * @brief [TextGathererTest] 코드의 `SW_LOCTEXT` · `SW_LOCFORMAT` 를 모은다 — 이어 붙인 리터럴 · 이스케이프 · 날 문자열, 주석 · 문자열 · `#define` 안의 것은 건너뛴다
 */
SW_TEST_CASE( TextGathererTest, CodeScannerReadsLiteralMacroCalls )
{
    const sw::string_view kSource = R"code(
        #define SW_LOCTEXT( NamespaceLiteral, KeyLiteral, SourceLiteral ) lookup( NamespaceLiteral "." KeyLiteral, SourceLiteral )
        // SW_LOCTEXT( "Comment", "Line", "not gathered" )
        /* SW_LOCTEXT( "Comment", "Block", "not gathered" ) */
        const utf8* pDoc = "SW_LOCTEXT( \"String\", \"Literal\", \"not gathered\" )";
        label = SW_LOCTEXT( "Menu", "Start", "Start " "Game" );
        title = SW_LOCTEXT( "Menu", "Quote", "Say \"hi\"\tnow" );
        raw   = SW_LOCTEXT( "Menu", "Raw", R"(Use {count} keys)" );
        line  = SW_LOCFORMAT( "HUD", "Ammo", "{n, plural, one {# round} other {# rounds}}", args );
        bad   = SW_LOCTEXT( "Menu", kKey, "dynamic key" );
        shown = SW_LOCALIZED_MESSAGE( "Menu", "Bought" ).addInteger( "count", 1 ).str();
    )code";

    sw::TextGatherer gatherer;
    gatherer.gatherCodeText( kSource, "Source/Test/Probe.cpp" );

    SW_EXPECT_EQUAL( size_t( 5 ), sw::TextGathererTestAccess::getTexts( gatherer ).size() );
    const sw::GatheredText* pBought = TextGathererTestInternal::tryGetText( gatherer, "Menu.Bought" ); // 메시지는 키만 가리킨다 — 표에 없으면 병합이 오류로 멈춘다
    SW_REQUIRE_NOT_NULL( pBought );
    SW_EXPECT_TRUE( pBought->_type == sw::GatheredTextType::KeyReference );
    const sw::GatheredText* pStart = TextGathererTestInternal::tryGetText( gatherer, "Menu.Start" );
    SW_REQUIRE_NOT_NULL( pStart );
    SW_EXPECT_EQUAL( sw::string( "Start Game" ), pStart->_source );
    SW_REQUIRE_TRUE( pStart->_listOrigin.empty() == false );
    SW_EXPECT_EQUAL( sw::string( "Source/Test/Probe.cpp" ), pStart->_listOrigin.front() );
    const sw::GatheredText* pQuote = TextGathererTestInternal::tryGetText( gatherer, "Menu.Quote" );
    const sw::GatheredText* pRaw   = TextGathererTestInternal::tryGetText( gatherer, "Menu.Raw" );
    SW_REQUIRE_TRUE( pQuote != nullptr && pRaw != nullptr );
    SW_EXPECT_EQUAL( sw::string( "Say \"hi\"\tnow" ), pQuote->_source );
    SW_EXPECT_EQUAL( sw::string( "Use {count} keys" ), pRaw->_source );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "HUD.Ammo" ) );
    SW_EXPECT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Comment.Line" ) );
    SW_EXPECT_NULL( TextGathererTestInternal::tryGetText( gatherer, "String.Literal" ) );

    // 리터럴이 아닌 키는 오류로 알린다(줄 번호 포함) — 수집할 수 없는 글이 조용히 빠지지 않게.
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( sw::TextGathererTestAccess::getIssues( gatherer ), "Probe.cpp:10", sw::LogLevel::Error ) );
}

/**
 * @brief [TextGathererTest] 에디터 명령 등록 줄의 라벨과 툴팁을 원문 그대로 키로 모은다 — id 가 상수여도 읽고, 리터럴이 아닌 글은 오류로 알린다
 */
SW_TEST_CASE( TextGathererTest, EditorCommandRegistrationTextsAreGathered )
{
    const sw::string_view kSource = R"code(
        SW_EDITOR_COMMAND( Probe, "probe.run", "Run Probe", "Runs the " "probe",
                           EditorCommandInfo( "Test", SW_EDITOR_ICON_NAME( "Bug" ) ), &run, nullptr, NoScene, nullptr );
        SW_EDITOR_COMMAND( ProbeUndo, EditorCommandIDs::kEditUndo, "Undo Probe", "Undoes the probe", EditorCommandInfo( "Test" ), &run, nullptr, NoScene, nullptr );
        SW_EDITOR_COMMAND( ProbeBad, "probe.bad", kLabel, "Has no literal label", EditorCommandInfo( "Test" ), &run, nullptr, NoScene, nullptr );
    )code";

    sw::TextGatherer gatherer;
    gatherer.gatherCodeText( kSource, "Source/Test/ProbeCommands.cpp" );

    SW_EXPECT_EQUAL( size_t( 4 ), sw::TextGathererTestAccess::getTexts( gatherer ).size() );
    const sw::GatheredText* pLabel = TextGathererTestInternal::tryGetText( gatherer, "Run Probe" );
    SW_REQUIRE_NOT_NULL( pLabel );
    SW_EXPECT_TRUE( pLabel->_type == sw::GatheredTextType::TextOrKey );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Runs the probe" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Undo Probe" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Undoes the probe" ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( sw::TextGathererTestAccess::getIssues( gatherer ), "ProbeCommands.cpp:5", sw::LogLevel::Error ) );
}

/**
 * @brief [TextGathererTest] 에디터 패널 등록 줄의 이름과 툴팁도 같은 길로 모은다 — 매크로를 정의하는 줄은 읽지 않고, 리터럴이 아닌 글은 오류로 알린다
 */
SW_TEST_CASE( TextGathererTest, EditorPanelRegistrationTextsAreGathered )
{
    const sw::string_view kSource = R"code(
#define SW_EDITOR_PANEL( TPanel, pTitle, pTooltip, category, order, info )
        SW_EDITOR_PANEL( ProbePanel, "Probe Window", "Shows the probe", EditorPanelCategory::Level, 10, SW_EDITOR_ICON_NAME( "Bug" ) );
        SW_EDITOR_PANEL( ProbeBadPanel, kTitle, "Has no literal title", EditorPanelCategory::Level, 20, SW_EDITOR_ICON_NAME( "Bug" ) );
    )code";

    sw::TextGatherer gatherer;
    gatherer.gatherCodeText( kSource, "Source/Test/ProbePanel.cpp" );

    SW_EXPECT_EQUAL( size_t( 2 ), sw::TextGathererTestAccess::getTexts( gatherer ).size() );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Probe Window" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Shows the probe" ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( sw::TextGathererTestAccess::getIssues( gatherer ), "ProbePanel.cpp:4", sw::LogLevel::Error ) );
}

/**
 * @brief [TextGathererTest] 도구 모드 등록 줄의 이름과 툴팁도 같은 길로 모은다
 */
SW_TEST_CASE( TextGathererTest, EditorToolModeRegistrationTextsAreGathered )
{
    const sw::string_view kSource = R"code(
        SW_EDITOR_TOOL_MODE( ProbeViewModel, "Probe Mode", "Drags the probe", 100, &process, EditorCommandInfo( "Viewport", SW_EDITOR_ICON_NAME( "Bug" ) ) );
    )code";

    sw::TextGatherer gatherer;
    gatherer.gatherCodeText( kSource, "Source/Test/ProbeTool.cpp" );

    SW_EXPECT_EQUAL( size_t( 2 ), sw::TextGathererTestAccess::getTexts( gatherer ).size() );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Probe Mode" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Drags the probe" ) );
}

/**
 * @brief [TextGathererTest] `ENUM()` 열거형의 `ENUMERATOR( DisplayName · Tooltip )` 을 키 `Enum.<열거형>.<열거자>` 로 모은다 — 값 식 · X 매크로 줄 · 앞 선언은 건너뛴다
 * @details 음성 대조: 스캐너가 열거형 본문을 읽지 않으면 `Enum.GatherStatus.Ok` 가 없어 첫 요구가 지고, 빠진 DisplayName 을 세지 않으면 오류 기대가 진다.
 */
SW_TEST_CASE( TextGathererTest, EnumeratorDisplayNamesAreGatheredUnderEnumKeys )
{
    const sw::string_view kSource = R"code(
        enum class GatherForward : uint8;
        ENUM()
        enum class GatherStatus : uint8
        {
            Ok ENUMERATOR( DisplayName = "Bought " "it.", Tooltip = "The purchase went through" ) = 0,
            Busy ENUMERATOR( DisplayName = "Still {verb}" ) = ( 1 << 0 ),
            Legacy ENUMERATOR( Hidden ),
            Count,
        };
        ENUM()
        enum class GatherPartial : uint8
        {
            Named ENUMERATOR( DisplayName = "Named" ),
#define GATHER_ROW( name ) name,
            Missing, // DisplayName 이 없다
        };
        enum class GatherUnreflected : uint8
        {
            Shown ENUMERATOR( DisplayName = "Shown" ),
        };
        ENUM( Data = "GatherFieldInfo" )
        enum class GatherField : uint8
        {
            None ENUMERATOR( Hidden, Data = { NAME_TEXT( GatherItem, _none ), nullptr } ) = 0,
            Clip ENUMERATOR( DisplayName = "Clip", Data = { NAME_TEXT( GatherItem, _clip ), "a } )", { 1, 2 } }, Tooltip = "The clip to play" ) = GatherValue{ 1 },
            Sound ENUMERATOR( Data = { nullptr }, DisplayName = "Sound" ),
        };
    )code";

    sw::TextGatherer gatherer;
    gatherer.gatherCodeText( kSource, "Source/Test/GatherTypes.h" );

    const sw::GatheredText* pOk = TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherStatus.Ok" );
    SW_REQUIRE_NOT_NULL( pOk );
    SW_EXPECT_TRUE( pOk->_type == sw::GatheredTextType::Keyed );
    SW_EXPECT_EQUAL( sw::string( "Bought it." ), pOk->_source );
    const sw::GatheredText* pTip = TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherStatus.Ok.Tooltip" );
    SW_REQUIRE_NOT_NULL( pTip );
    SW_EXPECT_EQUAL( sw::string( "The purchase went through" ), pTip->_source );
    const sw::GatheredText* pBusy = TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherStatus.Busy" );
    SW_REQUIRE_NOT_NULL( pBusy );
    SW_EXPECT_EQUAL( sw::string( "Still {verb}" ), pBusy->_source );
    SW_EXPECT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherStatus.Legacy" ) ); // 숨긴 열거자 · Count 표식은 글이 없어도 된다
    SW_EXPECT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherStatus.Count" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherPartial.Named" ) );
    // 글이 아닌 값(`Data = { … }`)의 안쪽 쉼표 · 괄호 · 따옴표 안 괄호는 다음 인자나 끝이 아니다
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherField.Clip" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherField.Clip.Tooltip" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherField.Sound" ) );

    // 한 열거자라도 글을 적었으면 나머지도 적어야 한다 — 빠진 줄을 짚는다(16 번째 줄). ENUM() 없는 열거형은 키를 만들 이름이 없어 오류다.
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( sw::TextGathererTestAccess::getIssues( gatherer ), "GatherPartial::Missing", sw::LogLevel::Error ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( sw::TextGathererTestAccess::getIssues( gatherer ), "GatherTypes.h:16", sw::LogLevel::Error ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( sw::TextGathererTestAccess::getIssues( gatherer ), "'GatherUnreflected' has ENUMERATOR( DisplayName ) but no ENUM()", sw::LogLevel::Error ) );
    SW_EXPECT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Enum.GatherUnreflected.Shown" ) );
    SW_EXPECT_EQUAL( size_t( 2 ), sw::TextGathererTestAccess::getIssues( gatherer ).size() );
}

/**
 * @brief [TextGathererTest] UI 문서의 글은 `_bLocalized="false"` 면 모으지 않고, 적지 않았거나 참이면 모은다
 */
SW_TEST_CASE( TextGathererTest, TextThatIsNotLocalizedIsNotGathered )
{
    sw::TextGatherer gatherer;
    TextGathererTestInternal::gatherXML( gatherer, R"(<UIDocument><BoxPanel><TextWidget _text="Debug Title" _bLocalized="false"/><TextWidget _text="Start Game"/><TextWidget _text="Quit Game" _bLocalized="true"/></BoxPanel></UIDocument>)",
                                                    "engine/ui/test.ui.xml" );
    SW_EXPECT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Debug Title" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Start Game" ) );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Quit Game" ) );
}

/**
 * @brief [TextGathererTest] 같은 키에 원문이 둘이면 오류 · 원문이 메시지 구문으로 틀리면 오류
 */
SW_TEST_CASE( TextGathererTest, ConflictingOrBrokenSourceIsAnError )
{
    sw::TextGatherer gatherer;
    gatherer.gatherCodeText( R"(a = SW_LOCTEXT( "UI", "Ok", "OK" ); b = SW_LOCTEXT( "UI", "Ok", "Okay" ); c = SW_LOCTEXT( "UI", "Bad", "{n, plural, one {x}}" );)",
                             "Probe.cpp" );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( sw::TextGathererTestAccess::getIssues( gatherer ), "two different source texts", sw::LogLevel::Error ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( sw::TextGathererTestAccess::getIssues( gatherer ), "not a valid message pattern", sw::LogLevel::Error ) );
    const sw::GatheredText* pOk = TextGathererTestInternal::tryGetText( gatherer, "UI.Ok" );
    SW_REQUIRE_NOT_NULL( pOk );
    SW_EXPECT_EQUAL( sw::string( "OK" ), pOk->_source );
}

/**
 * @brief [TextGathererTest] 합치기 — 더해짐 · 바뀜 · 지워짐을 보고하고, 손으로 넣은 줄 · 맥락 · 설명 · 최대 길이는 지킨다
 * @details 키 참조가 어디에도 없으면 오류다(원문을 지어낼 수 없다). 데이터의 글은 다른 표에 그 키가 있으면 참조, 없으면 글 자체가 키가 된다.
 */
SW_TEST_CASE( TextGathererTest, MergeReportsAddedChangedRemovedAndKeepsManualRows )
{
    sw::SourceStringTable gatherTable;
    SW_REQUIRE_TRUE( gatherTable.loadFromDetachedText( R"(<SourceStringTable culture="en">
 <entries>
  <entry key="Menu.Start" source="Start" comment="Main menu" maxLength="12">
   <origins>
    <item>Old.cpp</item>
   </origins>
  </entry>
  <entry key="Menu.Gone" source="Gone">
   <origins>
    <item>Old.cpp</item>
   </origins>
  </entry>
  <entry key="Manual.Only" source="Hand written" />
 </entries>
</SourceStringTable>)",
                                                       "gather" ) );
    sw::SourceStringTable otherTable;
    SW_REQUIRE_TRUE( otherTable.loadFromDetachedText( R"(<SourceStringTable culture="en"><entries><entry key="settings.title" source="Settings" /></entries></SourceStringTable>)", "other" ) );

    sw::TextGatherer gatherer;
    gatherer.addKeyedText( "Menu.Start", "Start Game", {}, "Menu.cpp" );
    gatherer.addKeyedText( "Menu.Quit", "Quit", {}, "Menu.cpp" );
    gatherer.addKeyReference( "settings.title", "engine/settings/usersettings.schema.xml" );
    gatherer.addKeyReference( "settings.unknown", "engine/settings/usersettings.schema.xml" );
    gatherer.addTextOrKey( "Welcome, traveler!", "Dialogue line", "game/x/intro.dialogue.xml" );
    gatherer.addTextOrKey( "Manual.Only", "Sign.text", "game/x/maps/a.scene.xml" );

    const sw::TextGatherReport report = gatherer.mergeInto( gatherTable, { &otherTable } );
    SW_EXPECT_TRUE( TextGathererTestInternal::contains( report._listAdded, "Menu.Quit" ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::contains( report._listAdded, "Welcome, traveler!" ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::contains( report._listChanged, "Menu.Start" ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::contains( report._listRemoved, "Menu.Gone" ) );
    SW_EXPECT_TRUE( sw::TextGatherReportTestAccess::hasTextChanges( report ) );
    SW_EXPECT_TRUE( report.hasErrors() ); // settings.unknown
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( report._listIssue, "settings.unknown", sw::LogLevel::Error ) );

    const sw::SourceTextEntry* pStart = gatherTable.findEntry( "Menu.Start" );
    SW_REQUIRE_NOT_NULL( pStart );
    SW_EXPECT_EQUAL( sw::string( "Start Game" ), pStart->_source );
    SW_EXPECT_EQUAL( sw::string( "Main menu" ), pStart->_comment );
    SW_EXPECT_EQUAL( uint32( 12 ), pStart->_maxLength );
    SW_REQUIRE_TRUE( pStart->_listOrigin.empty() == false );
    SW_EXPECT_EQUAL( sw::string( "Menu.cpp" ), pStart->_listOrigin.front() );

    const sw::SourceTextEntry* pManual = gatherTable.findEntry( "Manual.Only" );
    SW_REQUIRE_NOT_NULL( pManual ); // 손으로 넣은 줄은 남고, 참조되면 자리를 단다
    SW_EXPECT_EQUAL( sw::string( "Hand written" ), pManual->_source );
    SW_EXPECT_EQUAL( size_t( 1 ), pManual->_listOrigin.size() );

    const sw::SourceTextEntry* pWelcome = gatherTable.findEntry( "Welcome, traveler!" );
    SW_REQUIRE_NOT_NULL( pWelcome );
    SW_EXPECT_EQUAL( sw::string( "Dialogue line" ), pWelcome->_context );
    SW_EXPECT_NULL( gatherTable.findEntry( "settings.title" ) ); // 다른 표의 키는 이 표에 더하지 않는다
}

/**
 * @brief [TextGathererTest] 원문 언어가 영어인 표에는 한글 원문(코드 · 데이터)을 들이지 않고 오류를 낸다. 있던 줄은 고치지도 지우지도 않고, 원문 언어가 한국어인 표는 받는다
 */
SW_TEST_CASE( TextGathererTest, HangulSourceIsRefusedInAnEnglishProject )
{
    sw::SourceStringTable english;
    SW_REQUIRE_TRUE( english.loadFromDetachedText( R"(<SourceStringTable culture="en"><entries><entry key="Menu.Start" source="Start"><origins><item>Old.cpp</item></origins></entry></entries></SourceStringTable>)", "gather" ) );

    sw::TextGatherer gatherer;
    gatherer.addKeyedText( "Menu.Start", "시작", {}, "Menu.cpp" );
    gatherer.addTextOrKey( "어서 오세요, 여행자!", "Dialogue line", "game/x/intro.dialogue.xml" );

    const sw::TextGatherReport report = gatherer.mergeInto( english, {} );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( report._listIssue, "Menu.Start", sw::LogLevel::Error ) );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( report._listIssue, "어서 오세요", sw::LogLevel::Error ) );
    SW_EXPECT_FALSE( sw::TextGatherReportTestAccess::hasTextChanges( report ) );
    const sw::SourceTextEntry* pStart = english.findEntry( "Menu.Start" );
    SW_REQUIRE_NOT_NULL( pStart );
    SW_EXPECT_EQUAL( sw::string( "Start" ), pStart->_source );

    sw::SourceStringTable korean;
    SW_REQUIRE_TRUE( korean.loadFromDetachedText( R"(<SourceStringTable culture="ko"><entries></entries></SourceStringTable>)", "gather" ) );
    SW_EXPECT_FALSE( gatherer.mergeInto( korean, {} ).hasErrors() );
}

/**
 * @brief [TextGathererTest] 코드의 `SW_LOCKEY` · `SW_LOCKEYFORMAT` 은 키만 모은다 — 원문은 표에서 오고, 표에 없는 키는 오류, 표의 원문은 바꾸지 않는다
 */
SW_TEST_CASE( TextGathererTest, KeyOnlyMacrosGatherReferencesAndNeverWriteSource )
{
    const sw::string_view kSource = R"code(
        tip   = SW_LOCKEY( "EditorTip", "Known" );
        line  = SW_LOCKEYFORMAT( "EditorTip", "Counted", args );
        gone  = SW_LOCKEY( "EditorTip", "Missing" );
        bad   = SW_LOCKEY( "EditorTip", kKey );
    )code";

    sw::TextGatherer gatherer;
    gatherer.gatherCodeText( kSource, "Source/Test/Probe.cpp" );
    SW_EXPECT_EQUAL( size_t( 3 ), sw::TextGathererTestAccess::getTexts( gatherer ).size() );
    const sw::GatheredText* pKnown = TextGathererTestInternal::tryGetText( gatherer, "EditorTip.Known" );
    SW_REQUIRE_NOT_NULL( pKnown );
    SW_EXPECT_TRUE( pKnown->_type == sw::GatheredTextType::KeyReference );
    SW_EXPECT_TRUE( TextGathererTestInternal::tryGetText( gatherer, "EditorTip.Counted" ) != nullptr );

    sw::SourceStringTable table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"(<SourceStringTable culture="en">
 <entries>
  <entry key="EditorTip.Known" source="Hand written text" />
  <entry key="EditorTip.Counted" source="{n} items" />
 </entries>
</SourceStringTable>)",
                                                 "gather" ) );
    const sw::TextGatherReport report = gatherer.mergeInto( table, {} );
    SW_EXPECT_TRUE( report._listAdded.empty() );
    SW_EXPECT_TRUE( report._listChanged.empty() );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( report._listIssue, "EditorTip.Missing", sw::LogLevel::Error ) );       // 표가 정의하지 않은 키
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( report._listIssue, "must be string literals", sw::LogLevel::Error ) ); // 동적 키
    const sw::SourceTextEntry* pEntry = table.findEntry( "EditorTip.Known" );
    SW_REQUIRE_NOT_NULL( pEntry );
    SW_EXPECT_EQUAL( sw::string( "Hand written text" ), pEntry->_source ); // 코드가 원문을 덮지 않는다
    SW_REQUIRE_TRUE( pEntry->_listOrigin.empty() == false );
    SW_EXPECT_EQUAL( sw::string( "Source/Test/Probe.cpp" ), pEntry->_listOrigin.front() );
}

/**
 * @brief [TextGathererTest] 바뀌지 않은 줄만 센 결과는 표가 바뀐 것이 아니고, 더함 · 바뀜 · 지움이 하나라도 있으면 바뀐 것이다
 */
SW_TEST_CASE( TextGathererTest, TextChangesCountAddedChangedOrRemovedRows )
{
    sw::TextGatherReport report;
    report._unchangedCount = 4;
    SW_EXPECT_FALSE( sw::TextGatherReportTestAccess::hasTextChanges( report ) );
    report._listRemoved.push_back( "Menu.Gone" );
    SW_EXPECT_TRUE( sw::TextGatherReportTestAccess::hasTextChanges( report ) );
}

/**
 * @brief [TextGathererTest] 수집 오류(읽지 못한 파일)가 있으면 이번에 안 나온 키를 지우지 않고 오류로 알린다 — 진 파일의 키가 표에서 사라지지 않는다
 */
SW_TEST_CASE( TextGathererTest, GatherErrorsKeepStaleRows )
{
    sw::SourceStringTable gatherTable;
    SW_REQUIRE_TRUE( gatherTable.loadFromDetachedText( R"(<SourceStringTable culture="en">
 <entries>
  <entry key="Menu.Broken" source="From the unreadable file">
   <origins>
    <item>Broken.cpp</item>
   </origins>
  </entry>
 </entries>
</SourceStringTable>)",
                                                       "gather" ) );
    sw::TextGatherer gatherer;
    gatherer.addKeyedText( "Menu.Start", "Start", {}, "Menu.cpp" );
    gatherer.addIssue( "Broken.cpp", "file cannot be read", sw::LogLevel::Error );

    const sw::TextGatherReport report = gatherer.mergeInto( gatherTable, {} );
    SW_EXPECT_TRUE( report._listRemoved.empty() );
    SW_EXPECT_NOT_NULL( gatherTable.findEntry( "Menu.Broken" ) );
    SW_EXPECT_TRUE( report.hasErrors() );
    SW_EXPECT_TRUE( TextGathererTestInternal::hasIssueContaining( report._listIssue, "not removed", sw::LogLevel::Error ) );
}

/**
 * @brief [TextGathererTest] 동작 목록 칸(`GameActionList`)의 호출마다 동작 칸 구조체의 `Localizable` 칸을 `동작이름.칸이름` 맥락으로 모은다.
 *        따옴표 안의 `,` · `;` 는 글자이고, 목록 칸 글 전체는 하드코딩 경고를 내지 않는다
 */
SW_TEST_CASE( TextGathererTest, ActionListArgumentsAreGatheredByTheirSchema )
{
    sw::TextGatherer gatherer;
    TextGathererTestInternal::gatherXML( gatherer, R"xml(<TriggerComponent _onEnter="test.gatherhint(text=&quot;Open the gate, then run; quickly&quot;, style=big plain words); test.gatherhint(Press E to talk)"/>)xml",
                                                    "hub/test.scene.xml" );
    const sw::GatheredText* pQuoted = TextGathererTestInternal::tryGetText( gatherer, "Open the gate, then run; quickly" );
    SW_REQUIRE_NOT_NULL( pQuoted );
    SW_EXPECT_EQUAL( sw::string( "test.gatherhint._text" ), pQuoted->_context );
    SW_EXPECT_NOT_NULL( TextGathererTestInternal::tryGetText( gatherer, "Press E to talk" ) );
    SW_EXPECT_NULL( TextGathererTestInternal::tryGetText( gatherer, "big plain words" ) );
    SW_EXPECT_TRUE( sw::TextGathererTestAccess::getIssues( gatherer ).empty() );
}

SW_TEST_FILE_END()

#include "TestTextGatherer.cpp.gen.inl"
