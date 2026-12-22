#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/PackConfig.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAppearanceCookCatalog )

// AppearanceCookTest — 팩 쿠킹의 항목 단위 카탈로그 자리가 런타임(아이템 경로 규칙 · 외형 폴더의 파일 표)이 읽는 자리와 같은지 본다(nogpu).

/**
 * @brief [AppearanceCookTest] 쿠킹의 항목 단위 카탈로그 자리(`_listEntryCatalog`)는 런타임이 읽는 자리다 — 어긋나면 고르기가 그 파일을 카탈로그로 보지 못해 항목을 가리지 못한다
 * @details 런타임의 자리는 둘이다: 종류의 경로 규칙(아이템)과 외형 폴더의 파일 표(`AppearanceDatabase::isDataFile`). 쿠킹은 게임 모듈을 올리기 전에 돌아 둘을 보지 못해 데이터로 적는다.
 */
SW_TEST_CASE( AppearanceCookTest, CookEntryCatalogsMatchTheRuntimeFiles )
{
    const sw::expected<sw::PackConfig> loadedConfig = sw::ConfigSubsystem::readConfig( sw::PackConfig::kConfigFile );
    SW_REQUIRE_TRUE( loadedConfig.has_value() );
    const sw::PackConfig& config = *loadedConfig;
    SW_REQUIRE_TRUE( config._cookRules._listEntryCatalog.empty() == false );

    sw::string itemPath;
    sw::string appearanceFolder;
    SW_REQUIRE_TRUE( sw::GamePackDataUtil::tryMakeKindPath( "common", "items", itemPath ) );
    SW_REQUIRE_TRUE( sw::GamePackDataUtil::tryMakeKindPath( "common", "appearance", appearanceFolder ) );
    for ( const sw::PackEntryCatalog& entry : config._cookRules._listEntryCatalog )
    {
        const sw::string                                 entryPath = sw::PathText::joinPath( "common", entry._path );
        sw::StringBuilder<sw::constant::buffer::kMax256> prefixBuilder;
        prefixBuilder.appendFormat( "%#/", appearanceFolder );
        const sw::string_view                           prefix  = prefixBuilder.view();
        const bool                                      bItems  = entryPath == itemPath;
        const bool                                      bFolder = sw::StringUtil::startsWith( entryPath, prefix );
        const sw::string_view                           file    = bFolder ? sw::string_view( entryPath ).substr( prefix.size() ) : sw::string_view{};
        sw::fixed_string<sw::constant::buffer::kMax512> message;
        formatTruncated( message, "_listEntryCatalog row '%#' (%#) is no file the runtime reads", entry._kind, entry._path );
        SW_EXPECT_TRUE_MSG( bItems || ( bFolder && sw::AppearanceDatabase::isDataFile( file ) ), message.view() );
    }
}

SW_TEST_FILE_END()
