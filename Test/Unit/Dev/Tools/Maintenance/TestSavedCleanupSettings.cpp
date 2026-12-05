// 보존 규칙 파일(`Config/Dev/DevConfig.json:_savedCleanup`)을 리플렉션 스키마로 읽는다 — 손으로 읽던 키 이름 · 필수 칸이 그대로인지.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Dev/Tools/Maintenance/SavedCleanupSubsystem.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Serialization/Serializer/JSONSerializer.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace sw
{
    /** @brief 규칙 파일 스키마는 서브시스템의 private 중첩 형식이다 — 테스트만 이 창구로 이름을 본다. */
    struct SavedCleanupTestAccess
    {
        using Settings = SavedCleanupSubsystem::RetentionSettings;
    };
} // namespace sw

/** @brief [SavedCleanupSettingsTest] 저장소의 규칙 파일이 읽히고, 쓴 글을 다시 읽어 쓰면 같은 바이트다 */
SW_TEST_CASE( SavedCleanupSettingsTest, ProjectFileReadsAndRoundTrips )
{
    using Settings                  = SavedCleanupTestAccess::Settings;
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

/** @brief [SavedCleanupSettingsTest] 필수 칸이 빠지면 기본값으로 읽지 않고 실패한다(기본값으로 지우지 않는다) */
SW_TEST_CASE( SavedCleanupSettingsTest, MissingRequiredFieldFails )
{
    using Settings = SavedCleanupTestAccess::Settings;
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<Settings>( R"({ "_minAgeSeconds": 1, "_trashFolder": ".Trash", "_listRule": [ { "_folder": "Logs", "_keepCount": 3, "_bPerChild": false } ] })", "test" ).has_value() );
}

/**
 * @brief [SavedCleanupSettingsTest] 지울 폴더가 `Saved` 밖(`..` · 절대 경로)이거나 `Saved` 자신이면, 또는 최소 나이가 음수면 설정째 거절한다
 * @details 변이: 폴더 이름이 비었는지만 봐 `../Content` 가 `Saved` 밖을 옮기고 지웠고, 음수 나이는 나란히 도는 프로세스가 방금 쓴 출력까지 지웠다.
 */
SW_TEST_CASE( SavedCleanupSettingsTest, FoldersOutsideSavedAndNegativeAgeAreRejected )
{
    using Settings        = SavedCleanupTestAccess::Settings;
    const auto makeConfig = []( const utf8* pMinAge, const utf8* pTrash, const utf8* pFolder ) -> string
    {
        string text( R"({ "_minAgeSeconds": )" );
        text += pMinAge;
        text += R"(, "_trashFolder": ")";
        text += pTrash;
        text += R"(", "_listRule": [ { "_folder": ")";
        text += pFolder;
        text += R"(", "_keepCount": 3, "_bPerChild": false, "_listSkipChild": [] } ] })";
        return text;
    };
    SW_EXPECT_TRUE( ConfigSubsystem::parseConfig<Settings>( makeConfig( "60", ".Trash", "Logs" ), "test" ).has_value() );

    // `parseConfig` 는 형식의 `validate` 오류를 로그가 아니라 반환값으로 돌려준다(`SavedCleanup.Invalid` 는 로그에 남지 않는다).
    for ( const utf8* pFolder : { "../Content", "Logs/../..", ".", "Logs/..", "/tmp/x" } )
    {
        SW_EXPECT_TRUE_MSG( ConfigSubsystem::parseConfig<Settings>( makeConfig( "60", ".Trash", pFolder ), "test" ).has_value() == false, pFolder );
    }
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<Settings>( makeConfig( "60", "..", "Logs" ), "test" ).has_value() );

    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<Settings>( makeConfig( "-1", ".Trash", "Logs" ), "test" ).has_value() );
}
