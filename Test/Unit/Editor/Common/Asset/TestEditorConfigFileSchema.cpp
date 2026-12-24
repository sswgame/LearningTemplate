// EditorConfigFileSchema — `Config/Editor/` · `Config/Dev/` 의 설정 파일이 실제 로더로 엄격하게 읽히는지 본다(nogpu). 엔진 쪽 `ConfigFileSchemaTest` 의 짝이다:
// 이 두 폴더의 형식은 에디터 · DevTools 이미지에만 있어 엔진 테스트가 읽지 못한다. 개발 정책 파일(`DevConfig.json`)은 섹션마다 그 형식으로 읽고, 모르는 섹션도 실패다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Tools/AssetReload/AutomationHotReloadSteps.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunPolicy.h"
#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"
#include "Dev/Tools/Console/DebugHUDBudgetPolicy.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/Material/MaterialGraphCompileResult.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

#include "Editor/Common/Asset/AssetSourceLocator.h"
#include "Editor/Common/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Config/EditorToolDefaults.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/System/Config/ConfigFileID.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorConfigFileSchema )

namespace
{
    struct EditorConfigFileSchemaInternal
    {
        /** @brief 개발 정책 파일의 섹션 하나 — 이름과 그 형식의 엄격 읽기입니다. 읽기가 nullptr 이면 다른 테스트가 맡는다(까닭을 적는다). */
        struct DevSection
        {
            const utf8* _pName;
            const utf8* _pCheckedBy;
            bool ( *_pRead )( const utf8* pSection );
        };

        /** @brief 형식이 선언한 섹션 이름이 표의 이름과 같고, 그 섹션이 엄격하게 읽히는지 봅니다. */
        template <typename T>
        [[nodiscard]] static bool readSection( const utf8* pSection )
        {
            SW_EXPECT_TRUE_MSG( sw::string_view( T::kConfigFile.getSection() ) == sw::string_view( pSection ), pSection );
            const sw::expected<T> config = sw::ConfigSubsystem::readConfig( T::kConfigFile );
            SW_EXPECT_TRUE_MSG( config.has_value(), pSection ); // 까닭(칸 이름)은 읽기가 로그에 남겼다
            return config.has_value();
        }

        static constexpr DevSection kArrDevSection[] = {
            {        "_cacheEviction",             "Scripts/verify/preflight/clean_dev_caches.py reads and checks it",                                          nullptr},
            {              "_comment", "table head: Scripts/common/config_file.py require_table_head (not a section)",                                          nullptr},
            {       "_debugHUDBudget",                                                                             "",           &readSection<sw::DebugHUDBudgetPolicy>},
            {          "_derivedData",                                                                             "",            &readSection<sw::DerivedDataSettings>},
            {            "_fileWatch",                                                                             "",                &readSection<sw::FileWatchPolicy>},
            {          "_goldenImage",                                                                             "",         &readSection<sw::AutomationGoldenPolicy>},
            {       "_materialLayers",                                                                             "",       &readSection<sw::MaterialGraphLayerLimits>},
            {       "_memorySnapshot",                                                                             "",           &readSection<sw::MemorySnapshotPolicy>},
            {"_moduleRebuildVariants",                                                                             "",      &readSection<sw::ModuleRebuildVariantTable>},
            {         "_outputCleanup",              "OutputCleanupSettingsTest (the type is private to its subsystem)",                                          nullptr},
            {          "_scenarioRun",                                                                             "",            &readSection<sw::AutomationRunPolicy>},
            {     "_shaderCookSample",                                                                             "",           &readSection<sw::ShaderCookSampleRule>},
            {        "_shaderWarning",                                                                             "",            &readSection<sw::ShaderWarningPolicy>},
            {          "_sourceStore",                                                                             "", &readSection<sw::editor::AssetSourceStoreConfig>},
        };

        /** @brief 개발 정책 파일을 섹션마다 읽고, 표에 없는 섹션 · 파일에 없는 섹션을 실패로 셉니다. */
        [[nodiscard]] static bool loadDevConfig( const sw::AbsolutePath& absolutePath )
        {
            sw::string       text;
            sw::JSONDocument document;
            const bool       bObjectRead = sw::FileUtil::readTextFile( absolutePath, text ).has_value() && document.parse( text, absolutePath.str() ) && document.getRoot().isObject();
            if ( bObjectRead == false )
                return false;
            bool bAllRead = true;
            for ( const sw::string& name : document.getRoot().getMemberNames() )
            {
                bool bListed = false;
                for ( const DevSection& section : kArrDevSection )
                {
                    bListed = bListed || name == section._pName;
                }
                sw::fixed_string<sw::constant::buffer::kMax256> message;
                formatTruncated( message, "%#: section '%#' has no reader in the section table", absolutePath.str(), name );
                SW_EXPECT_TRUE_MSG( bListed, message );
                bAllRead = bAllRead && bListed;
            }
            for ( const DevSection& section : kArrDevSection )
            {
                SW_EXPECT_TRUE_MSG( document.getRoot().get( section._pName ).isValid(), section._pName );
                if ( section._pRead != nullptr )
                    bAllRead = section._pRead( section._pName ) && bAllRead;
            }
            return bAllRead;
        }

        [[nodiscard]] static bool loadModelImportConfig( const sw::AbsolutePath& absolutePath )
        {
            sw::editor::ModelImportConfig config;
            return config.loadFromFile( absolutePath );
        }

        [[nodiscard]] static bool loadTextureImportConfig( const sw::AbsolutePath& absolutePath )
        {
            sw::editor::TextureImportConfig config;
            return config.loadFromFile( absolutePath );
        }

        /** @brief 에디터 도구 시드는 정한 자리 하나에서만 읽는다(`EditorToolDefaults::getHostPath` — 표가 찾은 파일과 같은 자리다). */
        [[nodiscard]] static bool loadEditorToolDefaults( const sw::AbsolutePath& absolutePath )
        {
            SW_EXPECT_TRUE_MSG( sw::PathText::isSameDiskPath( absolutePath.str(), sw::editor::EditorToolDefaults::getHostPath().str() ), absolutePath.c_str() );
            sw::editor::EditorToolDefaults defaults;
            return defaults.loadFromHost();
        }

        /** @brief 파일 한 종류 — 프로젝트 루트 기준 경로와 실제 로더입니다. 로더가 nullptr 이면 다른 검사가 맡거나 설정이 아닌 파일입니다(까닭을 적는다). */
        struct ConfigKind
        {
            const utf8* _pPath;
            const utf8* _pCheckedBy;
            bool ( *_pLoad )( const sw::AbsolutePath& absolutePath );
        };

        static constexpr ConfigKind kArrKind[] = {
            {          "Config/Editor/ModelImportConfig.json",                                                                           "",   &loadModelImportConfig},
            {        "Config/Editor/TextureImportConfig.json",                                                                           "", &loadTextureImportConfig},
            {         "Config/Editor/EditorToolDefaults.json",                                                                           "",  &loadEditorToolDefaults},
            {          "Config/Editor/ContentCollections.txt",                 "content browser shared collections (a name list, not keys)",                  nullptr},
            {                     "Config/Dev/DevConfig.json",                                                                           "",           &loadDevConfig},
            {                 "Config/Dev/AssetIdentity.json",                      "AssetIdentityRules::load (AssetDatabaseTest reads it)",                  nullptr},
            {          "Config/Dev/AssetReferenceFields.json",                     "AssetReferenceFieldsTest reads it with the field rules",                  nullptr},
            {          "Config/Dev/AutomationReportKeys.json", "Scripts/generators/report_keys_header.py (configure) and Scripts read it",                  nullptr},
            {                "Config/Dev/ScriptReadKeys.json", "Scripts/generators/script_read_keys_header.py (configure) and Scripts read it",                  nullptr},
            {                "Config/Dev/CookCodeInputs.json",              "Scripts/generators/cook_code_digest.py (configure) reads it",                  nullptr},
            {        "Config/Dev/EntryIDFieldExemptions.json",                                           "PackEntryIDParamsTest reads it",                  nullptr},
            {                    "Config/Dev/TimeLimits.json", "Scripts/generators/time_limits_header.py (configure) and Scripts read it",                  nullptr},
            {                        "Config/Dev/Verify.json",                                                  "Scripts/verify reads it",                  nullptr},
            {                   "Config/Dev/LoadBudgets.json",  "Scripts/verify/preflight/load_budget.py reads it (preflight load stage)",                  nullptr},
        };
    };
} // namespace

/**
 * @brief [EditorConfigFileSchemaTest] Config/Editor · Config/Dev 의 설정 파일은 모두 실제 로더로 엄격하게 읽힌다 — 개발 정책 파일은 섹션마다 그 형식으로 읽는다
 * @details 표에 없는 파일도 실패다(새 설정 파일이 검사를 비켜 가지 않게).
 */
SW_TEST_CASE( EditorConfigFileSchemaTest, EveryEditorAndDevConfigFileLoadsStrictly )
{
    const sw::AbsolutePath projectRoot = sw::ProcessRoots::get()._project;
    SW_REQUIRE_FALSE( projectRoot.empty() );

    static constexpr const utf8* kArrFolder[] = { "Config/Editor", "Config/Dev" };
    uint32                       loadedCount{ 0 };
    for ( const utf8* pFolder : kArrFolder )
    {
        sw::vector<sw::AbsolutePath> listFilePath;
        SW_REQUIRE_TRUE( sw::FileUtil::collectFiles( projectRoot.join( pFolder ), "", listFilePath, sw::ScanDepth::Recursive ) );
        for ( const sw::AbsolutePath& filePath : listFilePath )
        {
            const EditorConfigFileSchemaInternal::ConfigKind* pKind = nullptr;
            for ( const EditorConfigFileSchemaInternal::ConfigKind& kind : EditorConfigFileSchemaInternal::kArrKind )
            {
                if ( sw::PathText::isSameDiskPath( filePath.str(), projectRoot.join( kind._pPath ).str() ) )
                    pKind = &kind;
            }
            sw::fixed_string<sw::constant::buffer::kMax512> kindMessage;
            formatTruncated( kindMessage, "the config file is not in the kind table: %#", filePath.str() );
            SW_EXPECT_TRUE_MSG( pKind != nullptr, kindMessage );
            if ( pKind == nullptr || pKind->_pLoad == nullptr )
                continue;
            sw::fixed_string<sw::constant::buffer::kMax512> loadMessage;
            formatTruncated( loadMessage, "%# could not be read strictly (the reason is in the log above)", pKind->_pPath );
            SW_EXPECT_TRUE_MSG( pKind->_pLoad( filePath ), loadMessage );
            ++loadedCount;
        }
    }
    // 임포트 규칙 둘 + 도구 시드 + 개발 정책 — 경로를 못 찾아 0 이면 이 테스트는 아무것도 보지 않은 것이다.
    SW_EXPECT_EQUAL( 4u, loadedCount );
}

/**
 * @brief [EditorConfigFileSchemaTest] 필수 키가 빠진 도구 시드는 엄격한 JSON 읽기가 거절한다
 * @details 형식마다 따로 두던 빠짐 검사 없이 `readConfigJSON` 하나가 막는지 본다. 거절되면 대상은 그대로다.
 */
SW_TEST_CASE( EditorConfigFileSchemaTest, EditorToolDefaultsMissingRequiredKeyIsRejected )
{
    sw::editor::EditorToolDefaults defaults;
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    // 하한(Min = 1)이 있는 칸은 적는다 — 비우면 형식의 초기값 0 이 범위 검사에도 걸려 빠짐 하나만 보지 못한다
    SW_EXPECT_FALSE( sw::ConfigSubsystem::readConfigJSON( defaults, R"({"_fileDropMaxMegabytes": 512, "_fileDropMaxCount": 256})", "missing-required" ) );
}

SW_TEST_FILE_END()
