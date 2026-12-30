// 보존 규칙 파일(`Config/Dev/DevConfig.json:_outputCleanup`)을 리플렉션 스키마로 읽는다 — 손으로 읽던 키 이름 · 필수 칸이 그대로인지.
// 버릴 더미는 주인 파일 세션이 끝났을 때 그 세션의 잠금을 쥔 한 프로세스만 지운다(OutputCleanupTrashTest).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Container/StructRows.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Dev/Tools/Maintenance/OutputCleanupSubsystem.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/FileSessionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @brief 서브시스템의 private 정적 함수를 개발 메서드(`FUNCTION( TestCallable )`)로 부르는 테스트 도우미입니다(friend 가 아니다, `Settings` 는 public 중첩 형식의 짧은 이름). */
    struct OutputCleanupTestAccess
    {
        using Settings = OutputCleanupSubsystem::RetentionSettings;

        static constexpr const utf8* kTrashRecordFileName       = OutputCleanupSubsystem::kTrashRecordFileName;
        static constexpr const utf8* kRemoveEndedTrashPilesName = "removeAbandonedTrashFolders";

        static void removeAbandonedTrashFolders( const AbsolutePath& sessionsRoot, const AbsolutePath& trashRoot )
        {
            test::ReflectedMethod<void( const AbsolutePath&, const AbsolutePath&, const StopToken& )>::callStatic<OutputCleanupSubsystem>( kRemoveEndedTrashPilesName, sessionsRoot, trashRoot, StopToken{} );
        }

        /** @brief @p pile 에 버린 파일 하나를 두고, @p session 의 더미 기록에 @p listRecordedPile 을 한 줄씩 적습니다. */
        static void writePile( const FileSession& session, const AbsolutePath& pile, const vector<AbsolutePath>& listRecordedPile )
        {
            SW_EXPECT_TRUE( FileUtil::writeFile( pile.join( "0/run.log" ), "old run" ).has_value() );
            string record;
            for ( const AbsolutePath& recordedPile : listRecordedPile )
            {
                record.append( recordedPile.str() ).append( 1, '\n' );
            }
            SW_EXPECT_TRUE( FileUtil::writeFile( session.getFolder().join( kTrashRecordFileName ), record ).has_value() );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestOutputCleanupSettings )
using namespace sw;

/** @brief [OutputCleanupSettingsTest] 저장소의 규칙 파일이 읽히고, 쓴 글을 다시 읽어 쓰면 같은 바이트다 */
SW_TEST_CASE( OutputCleanupSettingsTest, ProjectFileReadsAndRoundTrips )
{
    using Settings                  = OutputCleanupTestAccess::Settings;
    const expected<Settings> loaded = ConfigSubsystem::readConfig( Settings::kConfigFile );
    SW_REQUIRE_TRUE( loaded.has_value() );
    const Settings& settings = *loaded;
    SW_EXPECT_TRUE( settings._minAgeSeconds > 0 );
    SW_EXPECT_FALSE( settings._trashFolder.empty() );
    SW_REQUIRE_FALSE( settings._listRule.empty() );
    SW_EXPECT_FALSE( settings._listRule[0]._folder.empty() );

    const expected<string> written = JSONSerializer::serialize( &settings, *Settings::StaticType() );
    SW_REQUIRE_TRUE( written.has_value() );
    Settings again;
    SW_REQUIRE_TRUE( JSONSerializer::deserialize( &again, *Settings::StaticType(), *written ).isRead() );
    const expected<string> rewritten = JSONSerializer::serialize( &again, *Settings::StaticType() );
    SW_REQUIRE_TRUE( rewritten.has_value() );
    SW_EXPECT_EQUAL( *written, *rewritten );
}

/** @brief [OutputCleanupSettingsTest] 필수 칸이 빠지면 기본값으로 읽지 않고 실패한다(기본값으로 지우지 않는다) */
SW_TEST_CASE( OutputCleanupSettingsTest, MissingRequiredFieldFails )
{
    using Settings = OutputCleanupTestAccess::Settings;
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<Settings>( R"({ "_minAgeSeconds": 1, "_trashFolder": ".Trash", "_defaultKeepCount": 5, "_listRule": [ { "_folder": "Logs", "_bPerChild": false } ] })", "test" ).has_value() );
}

/**
 * @brief [OutputCleanupSettingsTest] 제 규칙이 없는 산출물 폴더는 기본 수로 청소되고, 규칙을 적은 폴더는 그 규칙 하나만 받는다
 * @details 변이: 기본 규칙이 없으면 `constant::path::OutputFolders` 에 폴더를 더하고 규칙을 잊었을 때 그 폴더가 실행마다 쌓인다. 적은 폴더에도 기본을 더하면 둘 중 적은 수만 남는다.
 */
SW_TEST_CASE( OutputCleanupSettingsTest, OutputFoldersWithoutARuleGetTheDefault )
{
    using Settings                  = OutputCleanupTestAccess::Settings;
    const expected<Settings> loaded = ConfigSubsystem::parseConfig<Settings>(
        R"({ "_minAgeSeconds": 60, "_trashFolder": ".Trash", "_defaultKeepCount": 7, "_listRule": [ { "_folder": "Logs", "_keepCount": 3, "_bPerChild": true } ] })", "test" );
    SW_REQUIRE_TRUE( loaded.has_value() );
    const vector<OutputCleanupSubsystem::RetentionRule> listRule = loaded->makeFolderRules();
    using OutputFolderRows                                      = StructRows<constant::path::OutputFolders, const utf8*>;
    SW_REQUIRE_EQUAL( OutputFolderRows::kCount, listRule.size() );
    for ( const utf8* pName : OutputFolderRows::view( constant::path::kOutputFolders ) )
    {
        uint32 found = 0;
        for ( const OutputCleanupSubsystem::RetentionRule& rule : listRule )
        {
            if ( rule._folder != pName )
                continue;
            ++found;
            const bool bWritten = string_view( pName ) == constant::path::kOutputFolders._pLogs;
            SW_EXPECT_TRUE_MSG( rule._keepCount == ( bWritten ? 3u : 7u ), pName );
            SW_EXPECT_TRUE_MSG( rule._bPerChild == bWritten, pName );
        }
        SW_EXPECT_TRUE_MSG( found == 1u, pName );
    }
}

/**
 * @brief [OutputCleanupSettingsTest] 지울 폴더가 산출물 폴더가 아니거나(`..` · 절대 경로 · `Packs` · 뿌리 자신), 버릴 자리가 점 폴더 하나가 아니거나, 최소 나이가 음수면 설정째 거절한다
 * @details 변이: 폴더 이름이 비었는지만 봐 `../Content` 가 산출물 밖을 옮기고 지웠고, 음수 나이는 나란히 도는 프로세스가 방금 쓴 출력까지 지웠다.
 */
SW_TEST_CASE( OutputCleanupSettingsTest, FoldersOutsideOutputAndNegativeAgeAreRejected )
{
    using Settings        = OutputCleanupTestAccess::Settings;
    const auto makeConfig = []( const utf8* pMinAge, const utf8* pTrash, const utf8* pFolder ) -> string
    {
        string text( R"({ "_minAgeSeconds": )" );
        text += pMinAge;
        text += R"(, "_trashFolder": ")";
        text += pTrash;
        text += R"(", "_defaultKeepCount": 5, "_listRule": [ { "_folder": ")";
        text += pFolder;
        text += R"(", "_keepCount": 3, "_bPerChild": false } ] })";
        return text;
    };
    SW_EXPECT_TRUE( ConfigSubsystem::parseConfig<Settings>( makeConfig( "60", ".Trash", "Logs" ), "test" ).has_value() );

    // `parseConfig` 는 형식의 `validate` 오류를 로그가 아니라 반환값으로 돌려준다(`OutputCleanup.Invalid` 는 로그에 남지 않는다).
    for ( const utf8* pFolder : { "../Content", "Logs/../..", ".", "Logs/..", "/tmp/x", "Packs", "Modules" } )
    {
        SW_EXPECT_TRUE_MSG( ConfigSubsystem::parseConfig<Settings>( makeConfig( "60", ".Trash", pFolder ), "test" ).has_value() == false, pFolder );
    }
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<Settings>( makeConfig( "60", "..", "Logs" ), "test" ).has_value() );

    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<Settings>( makeConfig( "-1", ".Trash", "Logs" ), "test" ).has_value() );
}

/**
 * @brief [OutputCleanupTrashTest] 버릴 더미는 주인 파일 세션이 끝났을 때만, 그 세션의 잠금을 쥔 한 프로세스가 지운다. 살아 있는 세션의 더미와 버릴 자리 밖을 가리키는 기록 줄은 남긴다
 * @details 더미 이름 머리 `claimed-<pid>-…` 와 시각 창으로 차지 여부를 가르면 이름 글자가 동작을 정하고, 오래된 더미를 둘이 함께 지우면 한쪽이 "비어 있지 않음" 으로 진다.
 */
SW_TEST_CASE( OutputCleanupTrashTest, EndedSessionTrashIsRemovedOnlyByTheClaimHolder )
{
    using Access                    = OutputCleanupTestAccess;
    const AbsolutePath trash        = test::TestRunner::makeScratchPath( ".Trash" );
    const AbsolutePath sessionsRoot = test::TestRunner::makeScratchPath( "Sessions" );
    const AbsolutePath outsidePile  = test::TestRunner::makeScratchPath( "Outside/pile" );
    FileSession        live;
    FileSession        ended;
    SW_REQUIRE_TRUE( live.open( sessionsRoot ).has_value() );
    SW_REQUIRE_TRUE( ended.open( sessionsRoot ).has_value() );
    const AbsolutePath livePile  = trash.join( live.getID() );
    const AbsolutePath endedPile = trash.join( ended.getID() );
    Access::writePile( live, livePile, { livePile } );
    Access::writePile( ended, endedPile, { endedPile, outsidePile } );
    SW_REQUIRE_TRUE( FileUtil::writeFile( outsidePile.join( "keep.txt" ), "not trash" ).has_value() );
    const AbsolutePath endedFolder = ended.getFolder();
    FileSessionTestAccess::close( ended ); // 지우다 끝난 프로세스

    uint32 holdCount = 0;
    FileSession::recoverAbandoned( sessionsRoot, [&]( const AbsolutePath& /*sessionFolder*/ )
    {
        ++holdCount; // 다른 프로세스가 이 세션을 쥔 동안에는 지우지 않는다
        Access::removeAbandonedTrashFolders( sessionsRoot, trash );
        SW_EXPECT_TRUE( FileUtil::isFolder( endedPile ) );
    } );
    SW_REQUIRE_EQUAL( 1u, holdCount );

    Access::removeAbandonedTrashFolders( sessionsRoot, trash );
    SW_EXPECT_FALSE( FileUtil::exists( endedPile ) );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( outsidePile.join( "keep.txt" ) ) ); // 기록 줄이 버릴 자리 밖이다
    SW_EXPECT_TRUE( FileUtil::isFolder( endedFolder ) );                         // 지우지 못한 줄이 남아 기록과 세션 폴더가 남는다
    SW_EXPECT_TRUE( FileUtil::isFolder( livePile ) );
}

SW_TEST_FILE_END()
