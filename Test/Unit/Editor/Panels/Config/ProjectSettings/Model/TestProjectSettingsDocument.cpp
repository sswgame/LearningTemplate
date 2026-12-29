#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsDocument.h"
#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsJSONDocument.h"

#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestProjectSettingsDocument )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ProjectSettingsDocumentTestAccess @brief `ProjectSettingsDocument` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProjectSettingsDocumentTestAccess
    {
        static constexpr const utf8* kMakeDifferenceText = "makeDifferenceText";
        static constexpr const utf8* kCaptureText = "captureText";
        static constexpr const utf8* kApplyText = "applyText";

        static string makeDifferenceText( const ProjectSettingsDocument& self ) { return test::ReflectedMethod<string()>::call( self, kMakeDifferenceText ); }
        static string captureText( const ProjectSettingsDocument& self ) { return test::ReflectedMethod<string()>::call( self, kCaptureText ); }
        static bool   applyText( ProjectSettingsDocument& self, string_view text ) { return test::ReflectedMethod<bool( string_view )>::call( self, kApplyText, text ); }
    };
} // namespace

// ProjectSettingsDocumentTest — 플랫폼 덮어쓰기: 설정 창은 바탕 파일 글을 직접 읽고 그 파일에만 쓴다. 합친 값(바탕 + 덮어쓰기)을 읽어 저장하면 덮어쓰기 값이 바탕으로 샌다.

namespace
{
    /** @brief 테스트마다 새로 만드는 창 스택의 한도입니다. */
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 };

    struct ProjectSettingsDocumentTestUtil
    {
        static constexpr const utf8* kOverrideText = "{\n    \"_maxFixedStepPerFrame\": 2\n}\n";

        /** @brief 케이스 폴더에 저장소의 엔진 설정을 바탕으로, 고정 스텝 수만 바꾸는 덮어쓰기를 그 옆에 둔 프로젝트입니다. */
        struct OverriddenProject
        {
            AbsolutePath _basePath;
            AbsolutePath _overridePath;
            string       _baseText;
        };

        static OverriddenProject makeProject( string_view caseName )
        {
            const AbsolutePath root = test::TestRunner::makeScratchPath( caseName );
            OverriddenProject  project;
            project._basePath     = root.join( "Config/Engine/EngineConfig.json" );
            project._overridePath = root.join( PlatformConfigOverride::makeEngineConfigPath( "Test" ) );
            SW_EXPECT_TRUE( FileUtil::readTextFile( ProcessRoots::get()._project.join( "Config/Engine/EngineConfig.json" ), project._baseText ).has_value() );
            SW_EXPECT_TRUE( FileUtil::writeFile( project._basePath, project._baseText ).has_value() );
            SW_EXPECT_TRUE( FileUtil::writeFile( project._overridePath, kOverrideText ).has_value() );
            return project;
        }

        /** @brief 창의 `EditorWidgets::getEditInteraction` 자리입니다. 테스트가 정한 @p interaction 을 읽는다(끌기는 Continuous). */
        static ProjectSettingsDocument::InteractionDelegate readFrom( const EditInteraction& interaction )
        {
            return SW_DELEGATE_LAMBDA( ProjectSettingsDocument::InteractionDelegate, [&interaction]()
            { return interaction; } );
        }
        /** @brief 위젯을 끌지 않는 창입니다. 편집 알림 하나가 한 단계다. */
        static ProjectSettingsDocument::InteractionDelegate readCommit()
        {
            return SW_DELEGATE_LAMBDA( ProjectSettingsDocument::InteractionDelegate, []()
            { return EditInteraction::Commit; } );
        }

        static EngineConfig readEngineConfig( const AbsolutePath& path )
        {
            string text;
            SW_EXPECT_TRUE( FileUtil::readTextFile( path, text ).has_value() );
            EngineConfig config;
            SW_EXPECT_TRUE( ConfigSubsystem::readConfigJSON( config, text, path.c_str() ) );
            return config;
        }
    };
} // namespace

/**
 * @brief [ProjectSettingsDocumentTest] 저장소의 게임 설정(`Config/Game` 의 JSON)마다 열어 고치고 저장하면 엄격한 읽기로 고친 값이 돌아오고, 고치지 않은 칸은 그대로다(손 확인 "게임 설정 열어 저장" 을 대신한다 — 파일은 사본)
 */
SW_TEST_CASE( ProjectSettingsDocumentTest, EveryGamePresetOpensEditsAndSaves )
{
    vector<AbsolutePath> listPath;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( ProcessRoots::get()._project.join( "Config/Game" ), ".json", listPath, ScanDepth::TopOnly ) );
    SW_REQUIRE_FALSE( listPath.empty() );
    const AbsolutePath root = test::TestRunner::makeScratchPath( "settings_game_presets" );
    for ( const AbsolutePath& sourcePath : listPath )
    {
        string text;
        SW_REQUIRE_TRUE( FileUtil::readTextFile( sourcePath, text ).has_value() );
        const AbsolutePath copyPath = root.join( PathUtil::getFileNamePart( sourcePath.str() ) );
        SW_REQUIRE_TRUE( FileUtil::writeFile( copyPath, text ).has_value() );

        CommandStack            stack{ kTestLimit };
        ProjectSettingsDocument document{ stack, ProjectSettingsDocumentTestUtil::readCommit() };
        SW_REQUIRE_TRUE( document.open( *GameConfig::StaticType(), copyPath ) == ReadResult::Read );
        SW_EXPECT_FALSE( document.isUnsaved() );
        GameConfig* const pConfig    = static_cast<GameConfig*>( document.getInstance() );
        const DataPath    packRoot   = pConfig->_packRoot;
        const size_t      fieldCount = pConfig->_cookRules._listEntryIDProperty.size();
        // 데이터 경로 칸은 읽기만 값을 넣는다(DataPath) — 되돌리기 글로 고친 값을 넣는다.
        // 따옴표까지 견준다 — 팩 루트 글(`game`)은 키 `_gameName` · 쿠킹 규칙 경로에도 들어 있다.
        const string gameName = pConfig->_gameName;
        string       quotedRoot{ "\"" };
        quotedRoot += packRoot.get();
        quotedRoot += "\"";
        const string edited = StringUtil::replace( ProjectSettingsDocumentTestAccess::captureText( document ), quotedRoot, "\"game/savedpack\"" );
        SW_REQUIRE_TRUE( document.applyEdit( "Edit _packRoot", SW_DELEGATE_LAMBDA( Delegate<bool()>, [&document, &edited]()
        { return ProjectSettingsDocumentTestAccess::applyText( document, edited ); } ) ) );
        SW_EXPECT_EQUAL( string{ "game/savedpack" }, static_cast<GameConfig*>( document.getInstance() )->_packRoot.get() );
        SW_EXPECT_TRUE( document.isUnsaved() );
        AssetWriter writer{ AssetWriteBaseline::Captured };
        SW_REQUIRE_TRUE( document.saveDocument( writer ) );
        SW_EXPECT_FALSE( document.isUnsaved() );

        ProjectSettingsDocument reopened{ stack, ProjectSettingsDocumentTestUtil::readCommit() };
        SW_REQUIRE_TRUE( reopened.open( *GameConfig::StaticType(), copyPath ) == ReadResult::Read );
        GameConfig* const pSaved = static_cast<GameConfig*>( reopened.getInstance() );
        SW_EXPECT_EQUAL( string{ "game/savedpack" }, pSaved->_packRoot.get() );
        SW_EXPECT_EQUAL( gameName, pSaved->_gameName );
        SW_EXPECT_EQUAL( fieldCount, pSaved->_cookRules._listEntryIDProperty.size() );
        SW_EXPECT_TRUE( packRoot.get() != pSaved->_packRoot.get() );
    }
}

/**
 * @brief [ProjectSettingsDocumentTest] 끌기 한 구간은 되돌리기 한 단계이고, 되돌리면 값과 미저장이 함께 돌아오며, 같은 창 스택의 다른 페이지 편집은 이 문서의 미저장이 아니다
 */
SW_TEST_CASE( ProjectSettingsDocumentTest, UndoRestoresTheEditedInstanceAndItsSavePoint )
{
    const ProjectSettingsDocumentTestUtil::OverriddenProject project = ProjectSettingsDocumentTestUtil::makeProject( "ProjectSettingsUndoText" );
    CommandStack                                             stack{ kTestLimit };
    EditInteraction                                          interaction = EditInteraction::Commit;
    ProjectSettingsDocument                                  document{ stack, ProjectSettingsDocumentTestUtil::readFrom( interaction ) };
    ProjectSettingsDocument                                  otherPage{ stack, ProjectSettingsDocumentTestUtil::readCommit() };
    SW_REQUIRE_TRUE( document.open( *EngineConfig::StaticType(), project._basePath ) == ReadResult::Read );
    SW_REQUIRE_TRUE( otherPage.open( *EngineConfig::StaticType(), project._basePath ) == ReadResult::Read );
    const string before = ProjectSettingsDocumentTestAccess::captureText( document );
    SW_EXPECT_FALSE( before.empty() );

    EngineConfig* const pConfig   = static_cast<EngineConfig*>( document.getInstance() );
    interaction                   = EditInteraction::Continuous; // 그리드 칸을 끄는 중이다
    const Delegate<bool()> stepUp = SW_DELEGATE_LAMBDA( Delegate<bool()>, [pConfig]()
    {
        pConfig->_maxFixedStepPerFrame += 1;
        return true;
    } );
    SW_EXPECT_TRUE( document.applyEdit( "Edit _maxFixedStepPerFrame", stepUp ) );
    SW_EXPECT_TRUE( document.applyEdit( "Edit _maxFixedStepPerFrame", stepUp ) );
    document.flushEdit();
    SW_EXPECT_TRUE( document.isUnsaved() ); // 쥔 구간도 미저장이다
    interaction = EditInteraction::Commit;  // 놓았다
    document.flushEdit();
    const string after = ProjectSettingsDocumentTestAccess::captureText( document );
    SW_EXPECT_TRUE( before != after );
    SW_EXPECT_TRUE( document.isUnsaved() );
    SW_EXPECT_FALSE( otherPage.isUnsaved() );

    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( before, ProjectSettingsDocumentTestAccess::captureText( document ) );
    SW_EXPECT_FALSE( document.isUnsaved() );
    SW_EXPECT_FALSE( stack.canUndo() ); // 끌기 두 번이 한 단계였다
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_EQUAL( after, ProjectSettingsDocumentTestAccess::captureText( document ) );
    SW_EXPECT_TRUE( document.isUnsaved() );
}

/**
 * @brief [ProjectSettingsDocumentTest] 기본값과 다른 키 수는 캐시해 두되(창이 프레임마다 부른다) 편집 · 되돌리기 · 다시 하기가 값을 바꾸면 바로 다시 센다
 * @details 결함: 창이 프레임마다 이 수를 세려고 값 전체를 글로 쓰고 다시 읽었다. 캐시를 비우는 자리가 빠지면 이 케이스가 지난 수를 본다.
 */
SW_TEST_CASE( ProjectSettingsDocumentTest, NonDefaultKeyCountFollowsEdits )
{
    const ProjectSettingsDocumentTestUtil::OverriddenProject project = ProjectSettingsDocumentTestUtil::makeProject( "ProjectSettingsKeyCount" );
    CommandStack                                             stack{ kTestLimit };
    ProjectSettingsDocument                                  document{ stack, ProjectSettingsDocumentTestUtil::readCommit() };
    SW_REQUIRE_TRUE( document.open( *EngineConfig::StaticType(), project._basePath ) == ReadResult::Read );
    const uint32 opened = document.countNonDefaultKeys();
    SW_EXPECT_EQUAL( opened, document.countNonDefaultKeys() ); // 캐시를 거쳐도 같다

    EngineConfig* const pConfig = static_cast<EngineConfig*>( document.getInstance() );
    SW_REQUIRE_TRUE( document.applyEdit( "Edit _maxFixedStepPerFrame", SW_DELEGATE_LAMBDA( Delegate<bool()>, [pConfig]()
    {
        pConfig->_maxFixedStepPerFrame += 1;
        return true;
    } ) ) );
    const uint32 edited = document.countNonDefaultKeys();
    // 캐시를 거치지 않은 값: 같은 글을 처음 여는 문서가 새로 센다.
    CommandStack            probeStack{ kTestLimit };
    ProjectSettingsDocument probe{ probeStack, ProjectSettingsDocumentTestUtil::readCommit() };
    SW_REQUIRE_TRUE( probe.open( *EngineConfig::StaticType(), project._basePath ) == ReadResult::Read );
    const string editedText = ProjectSettingsDocumentTestAccess::captureText( document );
    SW_REQUIRE_TRUE( probe.applyEdit( "Edit", SW_DELEGATE_LAMBDA( Delegate<bool()>, [&probe, &editedText]()
    { return ProjectSettingsDocumentTestAccess::applyText( probe, editedText ); } ) ) );
    SW_EXPECT_EQUAL( probe.countNonDefaultKeys(), edited );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( opened, document.countNonDefaultKeys() );
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_EQUAL( edited, document.countNonDefaultKeys() );
}

/**
 * @brief [ProjectSettingsDocumentTest] 덮어쓰기가 있는 엔진 설정을 열면 바탕 값을 보이고, 고쳐 저장하면 바탕 파일에는 고친 키만 바뀌며 덮어쓰기 값은 가지 않고 덮어쓰기 파일은 그대로인지 검증
 */
SW_TEST_CASE( ProjectSettingsDocumentTest, SavingTheBaseDoesNotLeakThePlatformOverride )
{
    using Util                                = ProjectSettingsDocumentTestUtil;
    const Util::OverriddenProject project     = Util::makeProject( "settings_override_typed" );
    const EngineConfig            baseBefore  = Util::readEngineConfig( project._basePath );
    const uint32                  baseStep    = baseBefore._maxFixedStepPerFrame;
    const uint32                  editedDepth = EngineConfig{}._dataInheritanceMaxDepth + 1; // 기본값과 달라야 차이 글에 남는다
    SW_REQUIRE_TRUE( baseStep != 2u ); // 덮어쓰기와 같으면 샜는지 가릴 수 없다

    CommandStack            stack{ kTestLimit };
    ProjectSettingsDocument document{ stack, Util::readCommit() };
    SW_REQUIRE_TRUE( document.open( *EngineConfig::StaticType(), project._basePath ) == ReadResult::Read );
    EngineConfig* const pConfig = static_cast<EngineConfig*>( document.getInstance() );
    SW_REQUIRE_TRUE( pConfig != nullptr );
    SW_EXPECT_EQUAL( baseStep, pConfig->_maxFixedStepPerFrame ); // 합친 값이 아니라 바탕 파일 값

    SW_EXPECT_TRUE( document.applyEdit( "Edit _dataInheritanceMaxDepth", SW_DELEGATE_LAMBDA( Delegate<bool()>, [pConfig, editedDepth]()
    {
        pConfig->_dataInheritanceMaxDepth = editedDepth;
        return true;
    } ) ) );
    SW_EXPECT_TRUE( ProjectSettingsDocumentTestAccess::makeDifferenceText( document ).find( "_dataInheritanceMaxDepth" ) != string::npos ); // 편집이 기본값에 닿지 않아 기본값과 다른 키로 남는다
    SW_EXPECT_TRUE( document.isUnsaved() );
    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_REQUIRE_TRUE( document.saveDocument( writer ) );

    const EngineConfig baseAfter = Util::readEngineConfig( project._basePath );
    SW_EXPECT_EQUAL( editedDepth, baseAfter._dataInheritanceMaxDepth );
    SW_EXPECT_EQUAL( baseStep, baseAfter._maxFixedStepPerFrame );
    string overrideAfter;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( project._overridePath, overrideAfter ).has_value() );
    SW_EXPECT_EQUAL( string( Util::kOverrideText ), overrideAfter );
}

/**
 * @brief [ProjectSettingsDocumentTest] 덮어쓰기 파일을 표 페이지로 고쳐 저장하면 그 파일만 바뀌고 바탕 파일은 바이트까지 그대로인지 검증
 */
SW_TEST_CASE( ProjectSettingsDocumentTest, SavingTheOverrideLeavesTheBaseUntouched )
{
    using Util                            = ProjectSettingsDocumentTestUtil;
    const Util::OverriddenProject project = Util::makeProject( "settings_override_table" );

    CommandStack                tableStack{ UndoBufferLimit::makeDraft() };
    ProjectSettingsJSONDocument table{ tableStack };
    SW_REQUIRE_TRUE( table.open( project._overridePath ).has_value() );
    SW_REQUIRE_TRUE( table.isReadOnly() == false );
    const ProjectSettingsJSONDocument::Node& root = table.getNode( ProjectSettingsJSONDocument::kRootNode );
    SW_REQUIRE_EQUAL( root._listChild.size(), size_t{ 1 } );
    SW_REQUIRE_TRUE( table.setLeafText( root._listChild[0], "3" ) );
    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_REQUIRE_TRUE( table.saveDocument( writer ) );

    string overrideAfter;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( project._overridePath, overrideAfter ).has_value() );
    SW_EXPECT_EQUAL( string( "{\n    \"_maxFixedStepPerFrame\": 3\n}\n" ), overrideAfter );
    string baseAfter;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( project._basePath, baseAfter ).has_value() );
    SW_EXPECT_TRUE( baseAfter == project._baseText );
}

SW_TEST_FILE_END()
