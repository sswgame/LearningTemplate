// LocalizationSubsystem — 프로젝트(원문 표 + 번역 표) 올리기 · 문화권 사슬 · 낡은 번역 · 빠진 키 · 다시 읽기 · 범위 · 사본 · 출시 문화권(nogpu).
// 프로젝트는 케이스 폴더에 쓰고 `ScopedScratchDomain` 이 붙인 도메인의 id 로 올린다.
#include "pch.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Text/Localization/LocalizationProject.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/StringTable.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Text/Localization/LocalizationSubsystemTestAccess.h"
#include "Unit/Engine/Text/Localization/LocalizationTestUtil.h"

SW_TEST_FILE_BEGIN( TestLocalizationSubsystem )

using sw::test::LocalizationTestUtil;
using sw::test::ScopedScratchDomain;

namespace
{
    struct LocalizationSubsystemTestInternal
    {
        /** @brief 조회가 준 글입니다(nullptr 이면 `<null>` — 단언 글에 그대로 보인다). */
        static sw::string text( const utf8* pText ) { return pText != nullptr ? sw::string( pText ) : sw::string( "<null>" ); }

        /** @brief en 원문 셋 · ko 번역 둘(하나는 낡음) · ko_kr 번역 하나 · ja 번역 하나(검토 표시)의 프로젝트입니다. 프로젝트 파일의 디스크 경로를 돌려준다. */
        static sw::AbsolutePath writeSampleProject( const sw::AbsolutePath& folder )
        {
            const sw::string projectPath = LocalizationTestUtil::writeProject( folder, "en", R"([ "ko", "ko_kr", "ja" ])" ).str();
            LocalizationTestUtil::writeSourceTable( folder, "en", R"("ui.title": { "source": "Mystery Island", "maxLength": 20 },
                                                                "ui.start": { "source": "Start Game" },
                                                                "ui.quit": { "source": "Quit" })" );
            const sw::string                                 titleHash = sw::HexUtil::encodeUint64( sw::SourceTextEntry::computeSourceHash( "Mystery Island" ) );
            const sw::string                                 staleHash = sw::HexUtil::encodeUint64( sw::SourceTextEntry::computeSourceHash( "Begin" ) );
            sw::StringBuilder<sw::constant::buffer::kMax256> koEntries;
            koEntries.appendFormat( "\"ui.title\": { \"text\": \"신비의 섬\", \"sourceHash\": \"%#\" }, \"ui.start\": { \"text\": \"시작\", \"sourceHash\": \"%#\" }", titleHash, staleHash );
            LocalizationTestUtil::writeTranslation( folder, "ko", koEntries.view() );
            LocalizationTestUtil::writeTranslation( folder, "ko_kr", R"json("ui.quit": { "text": "종료(한국)" })json" );
            LocalizationTestUtil::writeTranslation( folder, "ja", R"("ui.title": { "text": "神秘の島", "review": true }, "ui.quit": { "text": "終了" })" );
            return sw::FileUtil::toDiskPath( projectPath );
        }
    };

    /**
     * @brief 엔진의 관리자를 쓰는 케이스의 픽스처 — 게임 범위 프로젝트 · 빠진 키 · 언어 · 폴백을 소멸자에서 되돌린다(케이스 순서는 섞인다).
     * @details 도메인을 먼저 두어 나중에 뗀다(관리자가 그 도메인의 프로젝트를 내린 뒤).
     */
    struct LocalizationManagerEngineTest
    {

        ScopedScratchDomain        _domain;
        sw::LocalizationSubsystem& _loc;
        sw::string                 _previousLanguage;
        sw::string                 _previousFallback;
        sw::string                 _previousUserLanguage;
        LocalizationManagerEngineTest()
            : _loc{ sw::engine::EngineScopeUtil::getSubsystem<sw::LocalizationSubsystem>() }
            , _previousLanguage{ _loc.getCurrentLanguage() }
            , _previousFallback{ sw::LocalizationSubsystemTestAccess::getFallbackLanguage( _loc ) }
            , _previousUserLanguage{ sw::LocalizationSubsystemTestAccess::getUserLanguage( _loc ) }
        {
            _loc.setUserLanguage( "" ); // 앞 케이스가 고른 언어가 남아 있으면 `initialize` 의 활성 언어가 달라진다
        }
        ~LocalizationManagerEngineTest()
        {
            _loc.setUserLanguage( _previousUserLanguage );
            _loc.unmountProjects( sw::LocalizationScope::Game );
            _loc.unloadLanguage( "qa" );
            _loc.resetGameInstanceState( sw::GameInstanceBoundary::Starting );
            sw::LocalizationSubsystemTestAccess::setFallbackLanguage( _loc, _previousFallback );
            (void)_loc.setCurrentLanguage( _previousLanguage ); // 앞 언어는 이미 쓰던 것이다
        }
        LocalizationManagerEngineTest( const LocalizationManagerEngineTest& )            = delete;
        LocalizationManagerEngineTest& operator=( const LocalizationManagerEngineTest& ) = delete;
    };
} // namespace

using Internal = LocalizationSubsystemTestInternal;

/**
 * @brief [LocalizationManagerTest] 키트 모듈이 등록한 프로젝트는 맞추기(`syncModuleProjects`)가 올리고, 등록이 사라지면(모듈이 내려감) 뗀다
 * @details 음성 대조: 맞추기가 새 등록을 올리지 않으면 첫 조회가 지고, 사라진 등록을 떼지 않으면 마지막 조회가 원문을 그대로 돌려줘 진다.
 */
SW_TEST_CASE( LocalizationManagerTest, ModuleProjectsFollowTheirRegistration )
{
    const ScopedScratchDomain domain;
    const sw::string          projectID = ScopedScratchDomain::toIDText( Internal::writeSampleProject( domain.getFolder() ) );
    sw::LocalizationSubsystem loc;
    // 테스트 실행 파일에 링크된 키트도 제 프로젝트를 등록해 두므로, 그 수를 기준으로 이 등록 하나만큼 늘고 주는지 본다.
    SW_REQUIRE_TRUE( loc.syncModuleProjects() );
    const size_t linkedCount = loc.getMountedProjectNames().size();
    {
        const sw::LocalizationModuleProject               project{ projectID.c_str() };
        const sw::LocalizationModuleProject::AutoRegister autoRegister{ &project };
        SW_REQUIRE_TRUE( loc.syncModuleProjects() );
        SW_EXPECT_EQUAL( linkedCount + 1, loc.getMountedProjectNames().size() );
        SW_EXPECT_EQUAL( sw::string( "Mystery Island" ), Internal::text( loc.findStringByText( "ui.title" ) ) );
        SW_REQUIRE_TRUE( loc.syncModuleProjects() ); // 이미 올린 등록은 다시 올리지 않는다
        SW_EXPECT_EQUAL( linkedCount + 1, loc.getMountedProjectNames().size() );
    }
    SW_REQUIRE_TRUE( loc.syncModuleProjects() );
    SW_EXPECT_EQUAL( linkedCount, loc.getMountedProjectNames().size() );
    SW_EXPECT_NULL( loc.findStringByText( "ui.title" ) );
}

/**
 * @brief [LocalizationManagerTest] 여러 모듈 프로젝트는 한 번에 올라가고 글 바뀜 알림도 한 번이다
 * @details 음성 대조: 하나씩 올리면 알림이 프로젝트마다 나고, 그때마다 올린 프로젝트 전부의 실행 표를 다시 짓는다(기동에서 모듈 수의 제곱).
 */
SW_TEST_CASE( LocalizationManagerTest, ModuleProjectsAreMountedInOneBatch )
{
    const ScopedScratchDomain domain;
    const sw::AbsolutePath    folder = domain.getFolder();
    sw::vector<sw::string>    listID;
    for ( const utf8* pName : { "first", "second" } )
    {
        const sw::AbsolutePath moduleFolder = folder.join( pName );
        const sw::AbsolutePath projectPath  = moduleFolder.join( "module.locproject.xml" );
        SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( moduleFolder ).has_value() );
        sw::StringBuilder<sw::constant::buffer::kMax256> projectText;
        projectText.appendFormat( R"(<LocalizationProject name="%#" sourceCulture="en"><stringTables><item>m.strings.xml</item></stringTables></LocalizationProject>)", pName );
        SW_REQUIRE_TRUE( sw::FileUtil::writeFile( projectPath, projectText.view() ).has_value() );
        sw::StringBuilder<sw::constant::buffer::kMax256> tableText;
        tableText.appendFormat( R"(<SourceStringTable culture="en"><entries><entry key="%#.key" source="%#" /></entries></SourceStringTable>)", pName, pName );
        SW_REQUIRE_TRUE( sw::FileUtil::writeFile( moduleFolder.join( "m.strings.xml" ), tableText.view() ).has_value() );
        listID.push_back( ScopedScratchDomain::toIDText( projectPath ) );
    }

    sw::LocalizationSubsystem loc;
    SW_REQUIRE_TRUE( loc.syncModuleProjects() ); // 링크된 키트의 등록은 먼저 올린다
    uint32                 notifiedCount{ 0 };
    const sw::Subscription subscription = loc.registerLanguageChangedCallback( [&notifiedCount]( sw::string_view, sw::string_view )
    { ++notifiedCount; } );

    const sw::LocalizationModuleProject               first{ listID[0].c_str() };
    const sw::LocalizationModuleProject               second{ listID[1].c_str() };
    const sw::LocalizationModuleProject::AutoRegister registerFirst{ &first };
    const sw::LocalizationModuleProject::AutoRegister registerSecond{ &second };
    SW_REQUIRE_TRUE( loc.syncModuleProjects() );
    SW_EXPECT_EQUAL( uint32( 1 ), notifiedCount );
    SW_EXPECT_EQUAL( sw::string( "first" ), Internal::text( loc.findStringByText( "first.key" ) ) );
    SW_EXPECT_EQUAL( sw::string( "second" ), Internal::text( loc.findStringByText( "second.key" ) ) );
}

/**
 * @brief [LocalizationManagerTest] 독립적인 복수 인스턴스 — 낱개 표는 인스턴스마다 따로다
 */
SW_TEST_CASE( LocalizationManagerTest, NonSingletonIndependence )
{
    sw::LocalizationSubsystem locManager1;
    sw::LocalizationSubsystem locManager2;

    const sw::hashed_string kKeyGreeting{ "GREETING" };

    locManager1.setString( "ko_KR", kKeyGreeting, "안녕하세요" );
    (void)locManager1.setCurrentLanguage( "ko_KR" );

    locManager2.setString( "en_US", kKeyGreeting, "Hello" );
    (void)locManager2.setCurrentLanguage( "en_US" );

    SW_EXPECT_EQUAL( sw::string( "안녕하세요" ), Internal::text( locManager1.getString( kKeyGreeting ) ) );
    SW_EXPECT_EQUAL( sw::string( "Hello" ), Internal::text( locManager2.getString( kKeyGreeting ) ) );

    SW_EXPECT_TRUE( locManager1.hasLanguage( "ko_KR" ) );
    SW_EXPECT_FALSE( locManager1.hasLanguage( "en_US" ) );
    SW_EXPECT_FALSE( locManager2.hasLanguage( "ko_KR" ) );
    SW_EXPECT_TRUE( locManager2.hasLanguage( "en_US" ) );

    SW_EXPECT_EQUAL( size_t( 1 ), locManager1.getAvailableLanguages().size() );
    SW_EXPECT_EQUAL( size_t( 1 ), locManager2.getAvailableLanguages().size() );
}

/**
 * @brief [LocalizationManagerTest] 프로젝트를 올리면 문화권 사슬(ko_kr → ko → 폴백 en → 원문 en)로 찾고, 낡은 · 검토 번역은 화면에 내지 않는다
 * @details 원문이 바뀐 뒤의 번역(해시가 다르다)을 그대로 보이면 바뀐 뜻을 모르는 옛 글이 나온다 — 언리얼처럼 다음 문화권으로 떨어진다.
 *          검토 표시(번역 메모리의 근사 일치)도 같다.
 */
SW_TEST_CASE( LocalizationManagerTest, ProjectCultureChainSkipsStaleAndReviewTranslations )
{
    const ScopedScratchDomain domain;
    const sw::string          projectPath = Internal::writeSampleProject( domain.getFolder() ).str();

    sw::LocalizationSubsystem loc;
    SW_REQUIRE_TRUE( LocalizationTestUtil::loadEngineCultures( loc ) );
    SW_REQUIRE_TRUE( loc.mountProject( ScopedScratchDomain::toID( sw::FileUtil::toDiskPath( projectPath ) ), sw::LocalizationScope::Game ) );
    SW_EXPECT_EQUAL( sw::string( "en" ), loc.getCurrentLanguage() ); // 처음 올린 프로젝트의 원문 문화권

    SW_REQUIRE_TRUE( loc.setCurrentLanguage( "ko-KR" ) );
    const sw::vector<sw::string> listChain = sw::LocalizationSubsystemTestAccess::getLookupChain( loc );
    SW_REQUIRE_TRUE( listChain.size() >= 3u );
    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), listChain[0] );
    SW_EXPECT_EQUAL( sw::string( "ko" ), listChain[1] );

    SW_EXPECT_EQUAL( sw::string( "종료(한국)" ), Internal::text( loc.getString( sw::hashed_string( "ui.quit" ) ) ) );  // ko_kr
    SW_EXPECT_EQUAL( sw::string( "신비의 섬" ), Internal::text( loc.getString( sw::hashed_string( "ui.title" ) ) ) );  // ko
    SW_EXPECT_EQUAL( sw::string( "Start Game" ), Internal::text( loc.getString( sw::hashed_string( "ui.start" ) ) ) ); // ko 번역은 낡음 → 원문

    SW_REQUIRE_TRUE( loc.setCurrentLanguage( "ja" ) );
    SW_EXPECT_EQUAL( sw::string( "Mystery Island" ), Internal::text( loc.getString( sw::hashed_string( "ui.title" ) ) ) ); // 검토 표시 → 원문
}

/**
 * @brief [LocalizationManagerTest] 어디에도 없는 키는 빠진 키로 한 번 기록되고 빈 글이 아니라 키 이름으로 보인다 — 글을 하나도 올리지 않은 실행은 기록하지 않는다
 */
SW_TEST_CASE( LocalizationManagerTest, MissingKeysAreReportedOnce )
{
    sw::LocalizationSubsystem empty;
    SW_EXPECT_EQUAL( sw::string( "nothing.loaded" ), Internal::text( empty.getString( sw::hashed_string( "nothing.loaded" ) ) ) );
    SW_EXPECT_TRUE( sw::LocalizationSubsystemTestAccess::collectMissingKeys( empty ).empty() );

    const ScopedScratchDomain domain;
    sw::LocalizationSubsystem loc;
    SW_REQUIRE_TRUE( loc.mountProject( ScopedScratchDomain::toID( Internal::writeSampleProject( domain.getFolder() ) ), sw::LocalizationScope::Game ) );
    SW_EXPECT_LOG( "Localization.MissingKey" );
    SW_EXPECT_EQUAL( sw::string( "ui.unknown" ), Internal::text( loc.getString( sw::hashed_string( "ui.unknown" ) ) ) );
    SW_EXPECT_EQUAL( sw::string( "ui.unknown" ), Internal::text( loc.getString( sw::hashed_string( "ui.unknown" ) ) ) );
    const sw::vector<sw::string> listMissing = sw::LocalizationSubsystemTestAccess::collectMissingKeys( loc );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMissing.size() );
    SW_EXPECT_EQUAL( sw::string( "ui.unknown" ), listMissing[0] );

    // 없음을 스스로 다루는 길(`findStringByText`, 대사 원문처럼 키가 아닐 수도 있는 글)은 기록하지 않는다.
    SW_EXPECT_NULL( loc.findStringByText( "ui.unknown2" ) );
    SW_EXPECT_NULL( loc.findStringByText( "Hello traveler" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), sw::LocalizationSubsystemTestAccess::collectMissingKeys( loc ).size() );
}

/**
 * @brief [LocalizationManagerTest] 표 파일의 모르는 칸은 로드 오류다 — 오타 난 칸이 조용히 버려지지 않는다
 */
SW_TEST_CASE( LocalizationManagerTest, UnknownPropertiesInTablesAreLoadErrors )
{
    sw::SourceStringTable    source;
    const sw::expected<void> sourceRead = source.loadFromDetachedText( R"(<SourceStringTable culture="en"><entries><entry key="a" source="A" maxLenght="3" /></entries></SourceStringTable>)", "test" );
    SW_EXPECT_FALSE( sourceRead );
    SW_EXPECT_TRUE( sourceRead.has_value() == false && sourceRead.error().detail().find( "maxLenght" ) != sw::string_view::npos );

    sw::TranslationTable translation;
    SW_EXPECT_FALSE( translation.loadFromDetachedText( R"(<TranslationTable culture="ko"><entries><entry key="a" txt="가" /></entries></TranslationTable>)", "test" ) );
    SW_EXPECT_FALSE( translation.loadFromDetachedText( R"(<TranslationTable culture="ko"><entries><entry key="a" text="가" sourceHash="zz" /></entries></TranslationTable>)", "test" ) );

    sw::LocalizationProject project;
    SW_EXPECT_FALSE( project.loadFromDetachedText( R"(<LocalizationProject name="p" sourceCulture="en"><stringTables><item>a.strings.xml</item></stringTables><culture /></LocalizationProject>)", "test" ) );
    SW_EXPECT_TRUE( project.loadFromDetachedText( R"(<LocalizationProject name="p" sourceCulture="en-US"><stringTables><item>a.strings.xml</item></stringTables></LocalizationProject>)", "test" ) );
    SW_EXPECT_EQUAL( sw::string( "en_us" ), project._sourceCulture );
}

/**
 * @brief [LocalizationManagerTest] 원문 표의 줄은 쓰고 다시 읽어도 그대로다 — 속성과 출처 목록(`<origins><item>`)을 함께 본다
 */
SW_TEST_CASE( LocalizationManagerTest, SourceTableRoundTripsItsOrigins )
{
    sw::SourceStringTable written;
    written.setCulture( "en" );
    sw::SourceTextEntry& entry = written.getOrCreateEntry( "ui.title" );
    entry._source              = "Mystery <Island>";
    entry._comment             = "제목";
    entry._maxLength           = 20;
    entry._listOrigin          = { "Source/Game/Title.cpp", "game/ui/title.ui.xml" };

    sw::SourceStringTable    read;
    const sw::expected<void> loaded = read.loadFromDetachedText( written.saveToString(), "test" );
    SW_REQUIRE_TRUE( loaded );
    const sw::SourceTextEntry* pRead = read.findEntry( "ui.title" );
    SW_REQUIRE_NOT_NULL( pRead );
    SW_EXPECT_EQUAL( entry._source, pRead->_source );
    SW_EXPECT_EQUAL( entry._comment, pRead->_comment );
    SW_EXPECT_EQUAL( 20u, pRead->_maxLength );
    SW_EXPECT_TRUE( entry._listOrigin == pRead->_listOrigin );
}

/**
 * @brief [LocalizationManagerTest] 표를 고쳐 쓰고 다시 읽으면(핫 리로드) 새 글이 나오고 글 판이 오른다 — 깨진 파일은 예전 글을 지킨다
 */
SW_TEST_CASE( LocalizationManagerTest, ReloadChangedFilePicksUpNewTextAndKeepsOldOnError )
{
    const ScopedScratchDomain domain;
    const sw::AbsolutePath    folder      = domain.getFolder();
    const sw::string          projectPath = Internal::writeSampleProject( folder ).str();

    sw::LocalizationSubsystem loc;
    SW_REQUIRE_TRUE( loc.mountProject( ScopedScratchDomain::toID( sw::FileUtil::toDiskPath( projectPath ) ), sw::LocalizationScope::Game ) );
    SW_REQUIRE_TRUE( loc.setCurrentLanguage( "ko" ) );
    const utf8* pHeld = loc.getString( sw::hashed_string( "ui.title" ) );
    SW_EXPECT_EQUAL( sw::string( "신비의 섬" ), Internal::text( pHeld ) );

    uint32                 notifiedCount{ 0 };
    const sw::Subscription subscription   = loc.registerLanguageChangedCallback( [&notifiedCount]( sw::string_view, sw::string_view )
    { ++notifiedCount; } );
    const uint32           revisionBefore = loc.getTextRevision();

    LocalizationTestUtil::writeTranslation( folder, "ko", R"("ui.title": { "text": "수수께끼 섬" })" );
    const sw::AssetID changedID = ScopedScratchDomain::toID( folder.join( "ko.translation.xml" ) );
    SW_EXPECT_TRUE( loc.isProjectFile( changedID.view() ) );
    SW_EXPECT_TRUE( loc.reloadChangedFile( changedID ) == sw::ReloadResult::Reloaded );
    SW_EXPECT_EQUAL( sw::string( "수수께끼 섬" ), Internal::text( loc.getString( sw::hashed_string( "ui.title" ) ) ) );
    SW_EXPECT_EQUAL( sw::string( "신비의 섬" ), Internal::text( pHeld ) ); // 들고 있던 포인터는 그대로다
    SW_EXPECT_TRUE( loc.getTextRevision() > revisionBefore );
    SW_EXPECT_EQUAL( uint32( 1 ), notifiedCount );

    // 깨진 파일 — 다시 읽지 않고 예전 글을 지킨다.
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( folder.join( "ko.translation.xml" ), "<TranslationTable culture=\"ko\"><entries>" ).has_value() );
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_LOG( "Localization.TranslationNotLoaded" );
    SW_EXPECT_LOG( "Localization.ReloadFailed" );
    SW_EXPECT_TRUE( loc.reloadChangedFile( changedID ) == sw::ReloadResult::Failed );
    SW_EXPECT_EQUAL( sw::string( "수수께끼 섬" ), Internal::text( loc.getString( sw::hashed_string( "ui.title" ) ) ) );

    // 프로젝트 밖의 파일은 다루지 않는다.
    SW_EXPECT_TRUE( loc.reloadChangedFile( ScopedScratchDomain::makeID( "other.translation.xml" ) ) == sw::ReloadResult::NotTracked );
}

/**
 * @brief [LocalizationManagerTest] 낱개 글 하나를 넣어도 글 판이 오르고 콜백이 불린다 — UI 가 판 번호로 다시 묻는다
 * @details 음성 대조: `setString` 이 판을 올리지 않으면 두 단언이 모두 진다.
 */
SW_TEST_CASE( LocalizationManagerTest, SetStringBumpsTextRevision )
{
    sw::LocalizationSubsystem loc;
    loc.setString( "en", sw::hashed_string( "ui.first" ), "First" );
    uint32                 notifiedCount{ 0 };
    const sw::Subscription subscription   = loc.registerLanguageChangedCallback( [&notifiedCount]( sw::string_view, sw::string_view )
    { ++notifiedCount; } );
    const uint32           revisionBefore = loc.getTextRevision();
    loc.setString( "en", sw::hashed_string( "ui.first" ), "First (changed)" );
    SW_EXPECT_TRUE( loc.getTextRevision() > revisionBefore );
    SW_EXPECT_EQUAL( uint32( 1 ), notifiedCount );
    SW_EXPECT_EQUAL( sw::string( "First (changed)" ), Internal::text( loc.getString( sw::hashed_string( "ui.first" ) ) ) );
}

/**
 * @brief [LocalizationManagerTest] 번역 표 하나를 못 읽은 프로젝트는 올리지 않는다 — 그 문화권 글이 폴백으로 조용히 나오며 기동하지 않는다
 * @details 음성 대조: 일부만 읽힌 채 올리면 올린 프로젝트 이름이 남아 마지막 단언이 진다.
 */
SW_TEST_CASE( LocalizationManagerTest, PartiallyReadProjectIsNotMounted )
{
    const ScopedScratchDomain domain;
    const sw::AbsolutePath    folder      = domain.getFolder();
    const sw::AbsolutePath    projectPath = Internal::writeSampleProject( folder );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( folder.join( "ko.translation.xml" ), "<TranslationTable culture=\"ko\"><entries>" ).has_value() );
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_LOG( "Localization.TranslationNotLoaded" );

    sw::LocalizationSubsystem loc;
    SW_EXPECT_FALSE( loc.mountProject( ScopedScratchDomain::toID( projectPath ), sw::LocalizationScope::Game ) );
    SW_EXPECT_TRUE( loc.getMountedProjectNames().empty() );
}

/**
 * @brief [LocalizationManagerTest] 엔진 범위 프로젝트는 게임 프로젝트를 내려도 남는다
 */
SW_TEST_CASE( LocalizationManagerTest, UnmountingGameProjectsKeepsEngineStrings )
{
    const ScopedScratchDomain domain;
    const sw::AbsolutePath    engineFolder = domain.makeDiskPath( "engine" );
    const sw::AbsolutePath    gameFolder   = domain.makeDiskPath( "game" );
    const sw::AbsolutePath    enginePath   = engineFolder.join( "engine.locproject.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( engineFolder ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( enginePath, R"(<LocalizationProject name="engineTest" sourceCulture="en"><stringTables><item>e.strings.xml</item></stringTables></LocalizationProject>)" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( engineFolder.join( "e.strings.xml" ), R"(<SourceStringTable culture="en"><entries><entry key="e.key" source="Engine" /></entries></SourceStringTable>)" ).has_value() );
    LocalizationTestUtil::writeSourceTable( gameFolder, "en", R"("g.key": { "source": "Game" })" );

    sw::LocalizationSubsystem loc;
    SW_REQUIRE_TRUE( loc.mountProject( ScopedScratchDomain::toID( enginePath ), sw::LocalizationScope::Engine ) );
    SW_REQUIRE_TRUE( loc.mountProject( ScopedScratchDomain::toID( LocalizationTestUtil::writeProject( gameFolder, "en", "[]" ) ), sw::LocalizationScope::Game ) );
    SW_EXPECT_EQUAL( sw::string( "Game" ), Internal::text( loc.getString( sw::hashed_string( "g.key" ) ) ) );

    loc.unmountProjects( sw::LocalizationScope::Game );
    SW_EXPECT_EQUAL( sw::string( "Engine" ), Internal::text( loc.getString( sw::hashed_string( "e.key" ) ) ) );
    SW_EXPECT_TRUE( loc.findStringByText( "g.key" ) == nullptr );
    SW_EXPECT_EQUAL( size_t( 1 ), loc.getMountedProjectNames().size() );
}

/**
 * @brief [LocalizationManagerTest] 언어 변경 콜백 — 바뀔 때만, 해제한 뒤에는 부르지 않는다
 */
SW_TEST_CASE( LocalizationManagerTest, LanguageChangedCallbackNotification )
{
    sw::LocalizationSubsystem loc;
    (void)loc.setCurrentLanguage( "en_US" );

    sw::string recordedOldLang;
    sw::string recordedNewLang;
    uint32     callCount{ 0 };

    sw::Subscription subscription = loc.registerLanguageChangedCallback(
        [&]( sw::string_view oldLang, sw::string_view newLang )
    {
        recordedOldLang = oldLang;
        recordedNewLang = newLang;
        ++callCount;
    } );
    SW_EXPECT_TRUE( subscription.isActive() );

    (void)loc.setCurrentLanguage( "ko_KR" );
    SW_EXPECT_EQUAL( uint32( 1 ), callCount );
    SW_EXPECT_EQUAL( sw::string( "en_us" ), recordedOldLang );
    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), recordedNewLang );

    (void)loc.setCurrentLanguage( "ko_KR" );
    SW_EXPECT_EQUAL( uint32( 1 ), callCount );

    subscription.reset();
    (void)loc.setCurrentLanguage( "ja_JP" );
    SW_EXPECT_EQUAL( uint32( 1 ), callCount );
    SW_EXPECT_EQUAL( sw::string( "ja_jp" ), loc.getCurrentLanguage() );
}

/**
 * @brief [LocalizationManagerTest] 엔진의 관리자가 게임 프로젝트를 올리고(앞의 것은 내린다) 기본 · 폴백 언어를 고르며, 게임 범위를 내리면 게임 프로젝트만 내려간다
 * @details 옛 케이스는 GameFramework 의 게임 서비스로 이 관리자를 찾았다 — 그 바인딩은 GameFramework 층이라 여기서는 엔진 서비스로 바로 쓴다.
 */
SW_TEST_CASE_F( LocalizationManagerEngineTest, InitializeMountsTheGameProject )
{
    const sw::string projectPath = Internal::writeSampleProject( _domain.getFolder() ).str();

    SW_REQUIRE_TRUE( _loc.initialize( ScopedScratchDomain::toID( sw::FileUtil::toDiskPath( projectPath ) ), "ko_KR", "en_US" ) );
    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), _loc.getCurrentLanguage() );
    SW_EXPECT_EQUAL( sw::string( "en_us" ), sw::LocalizationSubsystemTestAccess::getFallbackLanguage( _loc ) );
    SW_EXPECT_EQUAL( sw::string( "신비의 섬" ), Internal::text( _loc.getString( sw::hashed_string( "ui.title" ) ) ) );
    SW_EXPECT_EQUAL( sw::string( "종료(한국)" ), Internal::text( _loc.getString( sw::hashed_string( "ui.quit" ) ) ) );
    SW_EXPECT_TRUE( _loc.hasLanguage( "ja" ) );

    sw::string       notifiedNewLang;
    sw::Subscription subscription = _loc.registerLanguageChangedCallback( [&]( sw::string_view, sw::string_view newLang )
    { notifiedNewLang = newLang; } );
    SW_EXPECT_TRUE( _loc.setCurrentLanguage( "en" ) );
    SW_EXPECT_EQUAL( sw::string( "en" ), notifiedNewLang );
    SW_EXPECT_EQUAL( sw::string( "Start Game" ), Internal::text( _loc.getString( sw::hashed_string( "ui.start" ) ) ) );
    subscription.reset();

    _loc.unmountProjects( sw::LocalizationScope::Game );
    SW_EXPECT_TRUE( _loc.findStringByText( "ui.title" ) == nullptr );
}

/**
 * @brief [LocalizationManagerTest] 같은 게임 프로젝트로 다시 시작하면 다시 올리지 않고, 파일이 바뀌었으면(핫 리로드가 아직 못 봤어도) 새 글을 올린다
 * @details 음성 대조: 늘 내리고 올리면 첫 알림 수가 0 이 아니고, 경로만 보고 건너뛰면 고친 번역이 나오지 않는다.
 */
SW_TEST_CASE_F( LocalizationManagerEngineTest, InitializeKeepsAnUnchangedGameProject )
{
    const sw::AbsolutePath folder    = _domain.getFolder();
    const sw::AssetID      projectID = ScopedScratchDomain::toID( Internal::writeSampleProject( folder ) );
    SW_REQUIRE_TRUE( _loc.initialize( projectID, "ko_KR", "en_US" ) );
    // 첫 시작은 언어를 바꾼다(en → ko_kr). 프로젝트 읽기는 언어 태그를 묻지 않으므로 바로 다음 시작부터 다시 올리지 않는다(`AssetReadDigest::isCurrent`).

    uint32                 notifiedCount{ 0 };
    const sw::Subscription subscription = _loc.registerLanguageChangedCallback( [&notifiedCount]( sw::string_view, sw::string_view )
    { ++notifiedCount; } );
    SW_REQUIRE_TRUE( _loc.initialize( projectID, "ko_KR", "en_US" ) );
    SW_EXPECT_EQUAL( uint32( 0 ), notifiedCount );
    SW_EXPECT_EQUAL( sw::string( "신비의 섬" ), Internal::text( _loc.getString( sw::hashed_string( "ui.title" ) ) ) );

    LocalizationTestUtil::writeTranslation( folder, "ko", R"("ui.title": { "text": "수수께끼 섬" })" );
    SW_REQUIRE_TRUE( _loc.initialize( projectID, "ko_KR", "en_US" ) );
    SW_EXPECT_TRUE( notifiedCount > 0u );
    SW_EXPECT_EQUAL( sw::string( "수수께끼 섬" ), Internal::text( _loc.getString( sw::hashed_string( "ui.title" ) ) ) );
}

/**
 * @brief [LocalizationManagerTest] 사용자가 게임 기본과 다른 언어를 고른 채 게임을 다시 시작하면 언어를 바꾸지 않는다
 * @details 음성 대조: `initialize` 가 기본 언어로 먼저 서면 둘째 시작의 알림 수가 0 이 아니다(그때마다 `locale` 조건으로 읽은 캐시를 버린다).
 */
SW_TEST_CASE_F( LocalizationManagerEngineTest, RestartKeepsTheUserLanguageWithoutSwitching )
{
    const sw::AssetID projectID = ScopedScratchDomain::toID( Internal::writeSampleProject( _domain.getFolder() ) );
    _loc.setUserLanguage( "en" );
    SW_REQUIRE_TRUE( _loc.initialize( projectID, "ko_KR", "en_US" ) );
    SW_EXPECT_EQUAL( sw::string( "en" ), _loc.getCurrentLanguage() );
    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), _loc.getStartupLanguage() ); // 게임 기본은 그대로다

    uint32                 notifiedCount{ 0 };
    const sw::Subscription subscription = _loc.registerLanguageChangedCallback( [&notifiedCount]( sw::string_view, sw::string_view )
    { ++notifiedCount; } );
    SW_REQUIRE_TRUE( _loc.initialize( projectID, "ko_KR", "en_US" ) );
    SW_EXPECT_EQUAL( uint32( 0 ), notifiedCount );
    SW_EXPECT_EQUAL( sw::string( "en" ), _loc.getCurrentLanguage() );

    _loc.setUserLanguage( "" ); // 게임 기본
    SW_REQUIRE_TRUE( _loc.initialize( projectID, "ko_KR", "en_US" ) );
    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), _loc.getCurrentLanguage() );
}

/**
 * @brief [LocalizationManagerTest] `SW_LOCTEXT` 는 `Namespace.Key` 로 찾고, 없으면 원문을 돌려주며 빠진 키로 알린다
 */
SW_TEST_CASE_F( LocalizationManagerEngineTest, LocTextMacroLooksUpNamespaceDotKey )
{
    _loc.setString( "qa", sw::hashed_string( "Menu.Start" ), "Commencer" );
    SW_REQUIRE_TRUE( _loc.setCurrentLanguage( "qa" ) );

    SW_EXPECT_EQUAL( sw::string( "Commencer" ), Internal::text( SW_LOCTEXT( "Menu", "Start", "Start" ) ) );
    SW_EXPECT_LOG( "Localization.MissingKey" );
    SW_EXPECT_EQUAL( sw::string( "Options" ), Internal::text( SW_LOCTEXT( "Menu", "Options", "Options" ) ) );
    bool bReported{ false };
    for ( const sw::string& key : sw::LocalizationSubsystemTestAccess::collectMissingKeys( _loc ) )
    {
        bReported = bReported || key == "Menu.Options";
    }
    SW_EXPECT_TRUE( bReported );

    const sw::string formatted = SW_LOCFORMAT( "Menu", "Count", "{n} items", sw::TextArgumentList().addInteger( "n", 3 ) );
    SW_EXPECT_EQUAL( sw::string( "3 items" ), formatted );

    _loc.unloadLanguage( "qa" );
    SW_EXPECT_FALSE( _loc.hasLanguage( "qa" ) );
}

/**
 * @brief [LocalizationManagerTest] 언어 코드가 값으로 돌아오는지 검증
 * @details `getCurrentLanguage()` 가 `_mutex` 로 지키는 `_currentLanguage` 의 참조를 돌려주면, 락은 함수가 끝나며
 *          풀리므로 받아 든 쪽이 그것을 들고 있는 동안 `setCurrentLanguage` 가 길이가 다른 코드를 넣을 때 `string` 이
 *          버퍼를 새로 잡고 참조는 사라진 메모리를 가리킨다.
 */
SW_TEST_CASE( LocalizationManagerTest, LanguageCodeIsReturnedByValue )
{
    sw::LocalizationSubsystem loc;
    loc.setString( "ko_KR", sw::hashed_string( "K" ), "값" );
    (void)loc.setCurrentLanguage( "ko_KR" );
    sw::LocalizationSubsystemTestAccess::setFallbackLanguage( loc, "en_US" );

    const sw::string& heldCurrent  = loc.getCurrentLanguage();
    const sw::string& heldFallback = sw::LocalizationSubsystemTestAccess::getFallbackLanguage( loc );

    (void)loc.setCurrentLanguage( sw::string( 4096, 'a' ) );
    sw::LocalizationSubsystemTestAccess::setFallbackLanguage( loc, sw::string( 4096, 'b' ) );

    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), sw::string( heldCurrent ) );
    SW_EXPECT_EQUAL( sw::string( "en_us" ), sw::string( heldFallback ) );
}

/**
 * @brief [LocalizationManagerTest] 언어 코드는 철자가 달라도 한 언어다 — `ko-KR` · `ko_KR` · `ko_kr` 는 같다
 * @details 파일 이름(에셋 id 는 소문자만 받는다 → `ko_kr`)과 기본값(`GameSettings` 의 "ko_KR") · 명령줄(`-lang=ko-KR`)의 철자가 다를 수 있다.
 */
SW_TEST_CASE( LocalizationManagerTest, LanguageCodeSpellingsNameOneLanguage )
{
    const ScopedScratchDomain domain;
    const sw::AbsolutePath    folder      = domain.getFolder();
    const sw::string          projectPath = LocalizationTestUtil::writeProject( folder, "en_us", R"([ "ja-JP", "KO_kr" ])" ).str();
    LocalizationTestUtil::writeSourceTable( folder, "en_us", R"("UI_PLAY": { "source": "Play" }, "UI_ONLY_EN": { "source": "English" })" );
    LocalizationTestUtil::writeTranslation( folder, "ja_jp", R"("UI_PLAY": { "text": "プレイ" })" );
    LocalizationTestUtil::writeTranslation( folder, "ko_kr", R"("UI_PLAY": { "text": "플레이" })" );

    sw::LocalizationSubsystem loc;
    SW_REQUIRE_TRUE( loc.initialize( ScopedScratchDomain::toID( sw::FileUtil::toDiskPath( projectPath ) ), "ko_KR", "en_US" ) );
    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), loc.getCurrentLanguage() );
    SW_EXPECT_EQUAL( sw::string( "플레이" ), Internal::text( loc.getString( sw::hashed_string( "UI_PLAY" ) ) ) );
    SW_EXPECT_EQUAL( sw::string( "English" ), Internal::text( loc.getString( sw::hashed_string( "UI_ONLY_EN" ) ) ) );

    SW_EXPECT_TRUE( loc.hasLanguage( "ja-JP" ) );
    SW_EXPECT_TRUE( loc.setCurrentLanguage( "JA-jp" ) );
    SW_EXPECT_EQUAL( sw::string( "ja_jp" ), loc.getCurrentLanguage() );
    SW_EXPECT_EQUAL( sw::string( "プレイ" ), Internal::text( loc.getString( sw::hashed_string( "UI_PLAY" ) ) ) );
}

/**
 * @brief [LocalizationManagerTest] 조회가 준 포인터는 표가 바뀐 뒤에도 그때의 문자열을 가리킨다
 * @details 조회는 락을 놓은 뒤 `const utf8*` 를 돌려주고 UI · 워커가 그것을 들고 있다. 표가 문자열을 값으로 가지면 같은 키를
 *          다시 쓸 때 들고 있던 포인터가 새 값을 읽고(제자리 대입), 다른 키를 넣거나 비우면 해제된 메모리를 읽는다.
 */
SW_TEST_CASE( LocalizationManagerTest, LookupPointerOutlivesTableChanges )
{
    sw::LocalizedTextArena arena;
    sw::StringTable        table( arena );
    const uint64           keepHash = sw::LocalizationKeyIndex::computeHash( "KEY_KEEP" );
    table.setStringByHash( keepHash, "Alpha" );
    const utf8* pHeld = table.findByHash( keepHash );
    SW_REQUIRE_NOT_NULL( pHeld );

    table.setStringByHash( keepHash, "Changed" );
    SW_EXPECT_EQUAL( sw::string( "Changed" ), Internal::text( table.findByHash( keepHash ) ) );
    SW_EXPECT_EQUAL( sw::string( "Alpha" ), sw::string( pHeld ) );

    for ( int32 index = 0; index < 200; ++index )
    {
        sw::fixed_string<sw::constant::buffer::kMax32> key;
        formatstring( key, "KEY_FILL_%#", index );
        table.setStringByHash( sw::LocalizationKeyIndex::computeHash( key.view() ), "Fill" );
    }
    table.clear();
    SW_EXPECT_EQUAL( sw::string( "Alpha" ), sw::string( pHeld ) );
}

/**
 * @brief [LocalizationManagerTest] `copyStateFrom` 사본은 원본과 독립이라 사본만 다른 언어(의사 문화권 포함)로 볼 수 있다
 * @details 문화권이 전역이라 게임 UI 의 언어를 바꾸지 않고 에디터 UI 미리보기 화면만 다른 언어로 보려면 관리자 사본이 필요하다.
 *          사본은 원본의 프로젝트 · 문화권 표를 받아 의사 문화권 표도 새로 만든다. 사본의 언어를 바꿔도 원본과 그 텍스트 버전은 그대로다.
 */
SW_TEST_CASE( LocalizationManagerTest, CopyStateGivesAnIndependentManagerWithItsOwnLanguage )
{
    const ScopedScratchDomain domain;
    sw::LocalizationSubsystem original;
    SW_REQUIRE_TRUE( LocalizationTestUtil::loadEngineCultures( original ) );
    SW_REQUIRE_TRUE( original.mountProject( ScopedScratchDomain::toID( Internal::writeSampleProject( domain.getFolder() ) ), sw::LocalizationScope::Game ) );
    SW_REQUIRE_TRUE( original.setCurrentLanguage( "ko" ) );
    const uint32 originalRevision = original.getTextRevision();

    sw::LocalizationSubsystem copy;
    copy.copyStateFrom( original );
    SW_EXPECT_EQUAL( sw::string( "ko" ), copy.getCurrentLanguage() );
    SW_EXPECT_EQUAL( sw::string( "신비의 섬" ), Internal::text( copy.getString( sw::hashed_string( "ui.title" ) ) ) );
    SW_EXPECT_EQUAL( original.getMountedProjectNames().size(), copy.getMountedProjectNames().size() );

    // 사본만 의사 문화권으로 옮긴다 — 원문을 변환한 글이라 원문 · 번역과 다르다.
    SW_REQUIRE_TRUE( copy.setCurrentLanguage( "qps-ploc" ) );
    const sw::string pseudoTitle = Internal::text( copy.getString( sw::hashed_string( "ui.title" ) ) );
    SW_EXPECT_TRUE( pseudoTitle != "Mystery Island" );
    SW_EXPECT_TRUE( pseudoTitle != "신비의 섬" );
    SW_EXPECT_EQUAL( sw::string( "ko" ), original.getCurrentLanguage() );
    SW_EXPECT_EQUAL( sw::string( "신비의 섬" ), Internal::text( original.getString( sw::hashed_string( "ui.title" ) ) ) );
    SW_EXPECT_EQUAL( originalRevision, original.getTextRevision() );

    // 자기 자신에게 복사하는 것은 아무 일도 하지 않는다.
    copy.copyStateFrom( copy );
    SW_EXPECT_EQUAL( sw::string( "qps_ploc" ), copy.getCurrentLanguage() );
}

using namespace sw;

/** @brief [LocalizedMessageTest] 메시지는 키와 인자로 남아 풀 때의 언어로 보인다 — 글 하나를 들고 언어를 바꾸면 패턴도 키 인자(아이템 이름)도 새 언어다. 이은 글 · 겹친 메시지도 같다 */
SW_TEST_CASE( LocalizedMessageTest, ResolvesInTheLanguageOfTheMoment )
{
    LocalizationSubsystem localization;
    localization.setString( "en", hashed_string( "Shop.Confirm" ), "Buy {item} for {price}?" );
    localization.setString( "ko", hashed_string( "Shop.Confirm" ), "{item}: {price}에 살까요?" );
    localization.setString( "en", hashed_string( "Item.Axe" ), "Axe" );
    localization.setString( "ko", hashed_string( "Item.Axe" ), "도끼" );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "en" ) );
    const string message = LocalizedMessage( "Shop.Confirm" ).addKey( "item", "Item.Axe" ).addInteger( "price", 30 ).str();
    const string lines   = LocalizedMessage::join( "\n", { "Item.Axe", string{}, message } );
    SW_EXPECT_TRUE( LocalizedMessage::isMessage( message ) );
    SW_EXPECT_EQUAL( string( "Buy Axe for 30?" ), LocalizedText::resolve( &localization, message ) );
    SW_EXPECT_EQUAL( string( "Axe\nBuy Axe for 30?" ), LocalizedText::resolve( &localization, lines ) );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ko" ) );
    SW_EXPECT_EQUAL( string( "도끼: 30에 살까요?" ), LocalizedText::resolve( &localization, message ) );
    SW_EXPECT_EQUAL( string( "도끼\n도끼: 30에 살까요?" ), LocalizedText::resolve( &localization, lines ) );
    SW_EXPECT_EQUAL( string( "도끼" ), LocalizedText::resolve( &localization, "Item.Axe" ) ); // 인자 없는 키
    SW_EXPECT_EQUAL( string( "plain" ), LocalizedText::resolve( &localization, "plain" ) );   // 표에 없는 글은 그대로
}

/**
 * @brief [LocalizationManagerEngineTest] 열거값의 보일 글 — 키는 `Enum.<열거형>.<열거자>` 이고, 표에서 찾고, 표에 없으면 빠진 키로 알린 뒤 원문(DisplayName)을, 원문도 없으면 열거자 이름을 돌려준다
 * @details 테스트가 제 낱개 표(`qa`)에 키를 세운다 — 수집기가 쓴 엔진 표에 기대지 않는다. 픽스처가 `qa` 표 · 빠진 키 · 언어를 되돌린다.
 *          음성 대조: 키를 열거형 정규 이름(`sw::TestMetaEnum`)으로 만들면 표 조회가 지고 빠진 키가 하나 더 생겨 예상 로그가 맞지 않는다. 범위 밖 값이 공통 키로 가지 않으면 마지막 두 기대가 진다.
 */
SW_TEST_CASE_F( LocalizationManagerEngineTest, EnumeratorDisplayTextUsesEnumKey )
{
    _loc.setString( "qa", hashed_string( "Enum.TestMetaEnum.First" ), "QA First" );
    _loc.setString( "qa", hashed_string( "Enum.Unknown" ), "QA unknown" );
    SW_REQUIRE_TRUE( _loc.setCurrentLanguage( "qa" ) );

    SW_EXPECT_EQUAL( string( "Enum.TestMetaEnum.First" ), LocalizedText::makeEnumKey( TestMetaEnum::First ) );
    SW_EXPECT_EQUAL( string( "QA First" ), string( LocalizedText::findEnum( TestMetaEnum::First ) ) );
    // 표에 없는 키는 빠진 키로 알리고 원문을 보인다 — `Second` 는 DisplayName 도 없어 열거자 이름이다.
    SW_EXPECT_LOG( "Localization.MissingKey" );
    SW_EXPECT_EQUAL( string( "Second" ), string( LocalizedText::findEnum( TestMetaEnum::Second ) ) );
    const vector<string> listMissing = sw::LocalizationSubsystemTestAccess::collectMissingKeys( _loc );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMissing.size() );
    SW_EXPECT_EQUAL( string( "Enum.TestMetaEnum.Second" ), listMissing[0] );
    SW_EXPECT_EQUAL( string( "QA unknown" ), string( LocalizedText::findEnum( static_cast<TestMetaEnum>( 7 ) ) ) ); // 범위 밖 값은 공통 키
    SW_EXPECT_EQUAL( string( "Enum.Unknown" ), LocalizedText::makeEnumKey( static_cast<TestMetaEnum>( 7 ) ) );
}

/** @brief [LocalizedMessageTest] 화면이 든 열거값 키는 그릴 때의 표로 풀린다(배포는 메타 없이 이 길만 쓴다) */
SW_TEST_CASE( LocalizedMessageTest, EnumeratorKeyResolvesInTheLanguageOfTheMoment )
{
    LocalizationSubsystem localization;
    localization.setString( "ko", hashed_string( "Enum.TestMetaEnum.First" ), "첫째" );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ko" ) );
    SW_EXPECT_EQUAL( string( "첫째" ), LocalizedText::resolve( &localization, LocalizedText::makeEnumKey( TestMetaEnum::First ) ) );
}

/** @brief [LocalizedMessageTest] 글 인자와 글 그대로인 조각은 키로 풀지 않고, 안에 든 구분 문자는 지워져 다른 메시지가 되지 않는다(플레이어가 친 글) */
SW_TEST_CASE( LocalizedMessageTest, PlayerTextStaysText )
{
    LocalizationSubsystem localization;
    localization.setString( "en", hashed_string( "Chat.Line" ), "[{name}] {text}" );
    localization.setString( "en", hashed_string( "Item.Axe" ), "Axe" );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "en" ) );
    const string nested  = LocalizedMessage( "Item.Axe" ).str();
    const string message = LocalizedMessage( "Chat.Line" ).addText( "name", "Item.Axe" ).addText( "text", nested ).str();
    SW_EXPECT_EQUAL( string( "[Item.Axe] MItem.Axe" ), LocalizedText::resolve( &localization, message ) );
    SW_EXPECT_EQUAL( string( "Item.Axe" ), LocalizedText::resolve( &localization, LocalizedMessage::literal( "Item.Axe" ) ) );
}

/** @brief [LocalizedMessageTest] 겹친 메시지는 상한(16 단)까지만 풀고 그 안쪽은 버린다 — 밖에서 온 글이 재귀로 스택을 다 쓰지 않는다 */
SW_TEST_CASE( LocalizedMessageTest, NestingIsBounded )
{
    const auto wrap = []( uint32 count )
    {
        string message = LocalizedMessage::literal( "leaf" );
        for ( uint32 index = 0; index < count; ++index )
        {
            message = LocalizedMessage( "({x})" ).addKey( "x", message ).str();
        }
        return message;
    };
    SW_EXPECT_EQUAL( string( "(((leaf)))" ), LocalizedText::resolve( nullptr, wrap( 3 ) ) );
    SW_EXPECT_LOG( "LocalizedText.MessageTooDeep" );
    SW_EXPECT_EQUAL( string( "((((((((((((((((("
                             ")))))))))))))))))" ),
                     LocalizedText::resolve( nullptr, wrap( 40 ) ) );
}

/** @brief [LocalizationManagerTest] 엔진의 관리자가 아닌 것(UI 미리보기 · 도구 · 테스트)이 언어를 바꿔도 엔진의 에셋 조건(`locale` 축)은 그대로다 */
SW_TEST_CASE( LocalizationManagerTest, SeparateManagerLeavesTheEngineLocaleTag )
{
    const vector<string>  listTag = engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().getTags();
    LocalizationSubsystem separate;
    separate.setString( "ja_jp", hashed_string( "Probe" ), "probe" );
    SW_REQUIRE_TRUE( separate.setCurrentLanguage( "ja_jp" ) );
    SW_EXPECT_EQUAL( string( "ja_jp" ), separate.getCurrentLanguage() );
    SW_EXPECT_TRUE( listTag == engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().getTags() );
}

/** @brief [LocalizationManagerEngineTest] 엔진의 에셋 조건은 늘 엔진의 지금 언어다 — 프로젝트를 올리며 정해진 처음 언어도 바꾼 언어도 되돌린 언어도 */
SW_TEST_CASE_F( LocalizationManagerEngineTest, LocaleTagFollowsTheEngineLanguage )
{
    const auto hasLocaleTag = []( string_view language )
    {
        string tag = "locale.";
        tag.append( language );
        return engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( tag );
    };
    SW_REQUIRE_FALSE( _previousLanguage.empty() );
    SW_EXPECT_TRUE( hasLocaleTag( _previousLanguage ) );
    SW_REQUIRE_TRUE( _loc.setCurrentLanguage( "qa" ) );
    SW_EXPECT_TRUE( hasLocaleTag( "qa" ) );
    SW_EXPECT_FALSE( hasLocaleTag( _previousLanguage ) );
    SW_REQUIRE_TRUE( _loc.setCurrentLanguage( _previousLanguage ) );
    SW_EXPECT_TRUE( hasLocaleTag( _previousLanguage ) );
}

SW_TEST_FILE_END()
