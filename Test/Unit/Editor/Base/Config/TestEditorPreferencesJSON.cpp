// 환경설정 JSON — 기본값과 다른 프로퍼티만 담은 글(makeDifferenceJSON)을 applyJSON 이 그대로 입히고, 모르는 키는 알려 주며, 오브젝트가 아닌 글은 거절한다. 치우지 못한 깨진 파일은 덮지 않는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/Config/EditorUserFile.h"

#include "Engine/System/Config/EngineConfig.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorPreferencesJSON )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorPreferencesStoreTestAccess @brief `EditorPreferencesStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorPreferencesStoreTestAccess
    {
        static constexpr const utf8* kMakeDifferenceJSON = "makeDifferenceJSON";
        static constexpr const utf8* kApplyJSON = "applyJSON";

        static expected<string> makeDifferenceJSON( const TypeInfo& type, const void* pCurrent, const void* pDefault ) { return test::ReflectedMethod<expected<string>( const TypeInfo&, const void*, const void* )>::callStatic<EditorPreferencesStore>( kMakeDifferenceJSON, type, pCurrent, pDefault ); }
        static bool             applyJSON( const TypeInfo& type, void* pInstance, string_view jsonText, vector<string>& outListUnknownKey ) { return test::ReflectedMethod<bool( const TypeInfo&, void*, string_view, vector<string>& )>::callStatic<EditorPreferencesStore>( kApplyJSON, type, pInstance, jsonText, outListUnknownKey ); }
    };
} // namespace

/**
 * @brief [EditorPreferencesJSONTest] 차이 글을 새 인스턴스에 입히면 바꾼 값만 따라오고, 글에 없는 키는 그대로 둔다
 */
SW_TEST_CASE( EditorPreferencesJSONTest, DifferenceTextRoundTripsThroughApply )
{
    const TypeInfo&    type = *EngineConfig::StaticType();
    const EngineConfig defaults{};
    EngineConfig       edited{};
    edited._dataInheritanceMaxDepth = defaults._dataInheritanceMaxDepth + 3;

    const expected<string> jsonText = EditorPreferencesStoreTestAccess::makeDifferenceJSON( type, &edited, &defaults );
    SW_REQUIRE_TRUE( jsonText.has_value() );

    EngineConfig   target{};
    vector<string> listUnknownKey;
    SW_REQUIRE_TRUE( EditorPreferencesStoreTestAccess::applyJSON( type, &target, *jsonText, listUnknownKey ) );
    SW_EXPECT_EQUAL( edited._dataInheritanceMaxDepth, target._dataInheritanceMaxDepth );
    SW_EXPECT_EQUAL( defaults._maxFixedStepPerFrame, target._maxFixedStepPerFrame );
    SW_EXPECT_TRUE( listUnknownKey.empty() );
}

/**
 * @brief [EditorPreferencesJSONTest] 모르는 키는 건너뛰고 목록에 담으며, JSON 오브젝트가 아닌 글은 false 다
 */
SW_TEST_CASE( EditorPreferencesJSONTest, UnknownKeysAreListedAndNonObjectsRefused )
{
    const TypeInfo& type = *EngineConfig::StaticType();
    EngineConfig    target{};
    vector<string>  listUnknownKey;
    SW_REQUIRE_TRUE( EditorPreferencesStoreTestAccess::applyJSON( type, &target, R"({"_noSuchSetting": "1"})", listUnknownKey ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listUnknownKey.size() );
    SW_EXPECT_EQUAL( string( "_noSuchSetting" ), listUnknownKey[0] );

    SW_EXPECT_FALSE( EditorPreferencesStoreTestAccess::applyJSON( type, &target, "[1, 2]", listUnknownKey ) );
}

/**
 * @brief [EditorPreferencesJSONTest] 깨진 파일을 `.corrupt` 로 치우지 못하면 loadAll 은 Failed 이고 saveAll 은 그 파일을 덮지 않는다
 */
SW_TEST_CASE( EditorPreferencesJSONTest, UnmovableCorruptFileIsNotOverwritten )
{
    const AbsolutePath folder   = test::TestRunner::makeScratchPath( "prefs" );
    const AbsolutePath filePath = folder.join( "EditorPreferences.json" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( filePath.appendSuffix( EditorUserFile::kCorruptSuffix ) ).has_value() ); // 같은 이름의 폴더가 있어 옮기기가 진다
    SW_REQUIRE_TRUE( FileUtil::writeFile( filePath, "{ broken" ).has_value() );

    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_LOG( "FileUtil.CopyFileFailed" ); // 치울 자리에 폴더가 있어 복사가 진다
    SW_EXPECT_LOG( "EditorUserFile.UserFileBrokenCould" );
    SW_EXPECT_TRUE( EditorPreferencesStore::loadAll( filePath ) == EditorUserFileResult::Failed );
    SW_EXPECT_LOG( "EditorPreferences.NotOverwritten" );
    SW_EXPECT_FALSE( EditorPreferencesStore::saveAll( filePath ) );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( filePath, text ).has_value() );
    SW_EXPECT_EQUAL( string( "{ broken" ), text );
}

SW_TEST_FILE_END()
