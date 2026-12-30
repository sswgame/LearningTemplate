#include "pch.h"

#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Cook/Interface/PackConfig.h"

#include "Engine/System/Config/ConfigReader.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAppearanceCookCatalog )

// AppearanceCookTest — 팩 쿠킹의 항목 단위 카탈로그 자리가 런타임(아이템 경로 규칙 · 외형 폴더의 파일 표)이 읽는 자리와 같은지 본다(nogpu).

/**
 * @brief [AppearanceCookTest] 쿠킹의 항목 단위 카탈로그 접미사(`_listEntryCatalog`)는 런타임이 읽는 파일의 것이다 — 어긋나면 고르기가 그 파일을 카탈로그로 보지 못해 항목을 가리지 못한다
 * @details 런타임의 자리는 둘이다: 종류의 경로 규칙(아이템)과 외형 폴더의 파일 표(`AppearanceDatabase::isDataFile`). 둘 다 GameFramework 의 것이고 쿠커(DevTools)는 GameFramework 를 링크하지 않아 데이터로 적는다.
 */
SW_TEST_CASE( AppearanceCookTest, CookEntryCatalogsMatchTheRuntimeFiles )
{
    const sw::expected<sw::PackConfig> loadedConfig = sw::ConfigReader::readConfig( sw::PackConfig::kConfigFile );
    SW_REQUIRE_TRUE( loadedConfig.has_value() );
    const sw::PackConfig& config = *loadedConfig;
    SW_REQUIRE_TRUE( config._cookRules._listEntryCatalog.empty() == false );

    sw::string itemPath;
    SW_REQUIRE_TRUE( sw::GamePackDataUtil::tryMakeTypePath( "common", "items", itemPath ) );
    for ( const sw::PackEntryCatalog& entry : config._cookRules._listEntryCatalog )
    {
        const bool                                      bItems = sw::StringUtil::endsWith( itemPath, entry._suffix );
        const sw::string                                file   = sw::string( "appearance" ) += entry._suffix; // 외형 폴더의 파일 이름은 `appearance.<형식>.xml` 이다
        sw::fixed_string<sw::constant::buffer::kMax512> message;
        formatstring( message, "_listEntryCatalog row '%#' (%#) is no file the runtime reads", entry._type, entry._suffix );
        SW_EXPECT_TRUE_MSG( bItems || sw::AppearanceDatabase::isDataFile( file ), message.view() );
    }
}

SW_TEST_FILE_END()
