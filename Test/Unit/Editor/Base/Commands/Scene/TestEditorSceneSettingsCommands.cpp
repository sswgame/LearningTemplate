#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Commands/Scene/EditorSceneSettingsCommands.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSettings.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorSceneSettingsCommands )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorSceneSettingsCommandsTestAccess @brief `EditorSceneSettingsCommands` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorSceneSettingsCommandsTestAccess
    {
        static constexpr const utf8* kWriteSceneSettingsXML = "writeSceneSettingsXML";

        static string writeSceneSettingsXML( const SceneSettings& sceneSettings ) { return test::ReflectedMethod<string( const SceneSettings& )>::callStatic<EditorSceneSettingsCommands>( kWriteSceneSettingsXML, sceneSettings ); }
    };

    struct EditorSceneSettingsCommandsTestInternal
    {
        static sw::SceneDataLayerDef makeLayer( const utf8* pName, bool bInitiallyActive )
        {
            sw::SceneDataLayerDef layer{};
            layer._name             = pName;
            layer._bInitiallyActive = bInitiallyActive;
            return layer;
        }
    };
} // namespace

// EditorSceneSettingsCommandsTest — 씬 설정 단계의 XML 왕복과 쓸 수 없는 설정의 거절. 활성 씬을 건드리지 않게 지역 씬으로 본다(되돌리기 실행은 DataLayersViewModelTest).

/**
 * @brief [EditorSceneSettingsCommandsTest] 단계에 담은 XML 을 다시 읽으면 같은 설정이다 — 데이터 레이어의 처음 상태까지
 */
SW_TEST_CASE( EditorSceneSettingsCommandsTest, SettingsXMLRoundTrips )
{
    using Commands = sw::editor::EditorSceneSettingsCommands;
    using Internal = EditorSceneSettingsCommandsTestInternal;

    sw::Scene         scene( "SceneSettingsProbe" );
    sw::SceneSettings sceneSettings{};
    sceneSettings._listDataLayer.push_back( Internal::makeLayer( "Winter", true ) );
    sceneSettings._listDataLayer.push_back( Internal::makeLayer( "Night", false ) );
    const sw::string xml = EditorSceneSettingsCommandsTestAccess::writeSceneSettingsXML( sceneSettings );

    SW_REQUIRE_TRUE( Commands::restoreSceneSettingsXML( scene, xml ) );
    const sw::SceneDataLayerDef* pWinter = scene.getSceneSettings().findDataLayer( "Winter" );
    const sw::SceneDataLayerDef* pNight  = scene.getSceneSettings().findDataLayer( "Night" );
    SW_REQUIRE_NOT_NULL( pWinter );
    SW_REQUIRE_NOT_NULL( pNight );
    SW_EXPECT_TRUE( pWinter->_bInitiallyActive );
    SW_EXPECT_FALSE( pNight->_bInitiallyActive );
    SW_EXPECT_TRUE( EditorSceneSettingsCommandsTestAccess::writeSceneSettingsXML( scene.getSceneSettings() ) == xml );
}

/**
 * @brief [EditorSceneSettingsCommandsTest] 쓸 수 없는 설정(겹친 레이어 이름)은 바꾸지 않고 기록도 남기지 않는다
 * @details 메인 스택을 더럽히지 않게 지역 스택을 범위에 건다. 거절은 `SceneSettings::validate` 의 오류 로그를 남긴다(겹친 이름마다).
 */
SW_TEST_CASE( EditorSceneSettingsCommandsTest, InvalidSettingsAreRejectedWithoutRecord )
{
    using Commands = sw::editor::EditorSceneSettingsCommands;
    using Internal = EditorSceneSettingsCommandsTestInternal;

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );

    sw::Scene         scene( "SceneSettingsProbe" );
    sw::SceneSettings duplicated{};
    duplicated._listDataLayer.push_back( Internal::makeLayer( "Winter", true ) );
    duplicated._listDataLayer.push_back( Internal::makeLayer( "Winter", false ) );

    SW_EXPECT_LOG( "SceneSettings.DataLayerNameInvalid" ); // 거절의 까닭을 남긴다
    SW_EXPECT_FALSE( Commands::apply( scene, duplicated, "Probe" ) );
    SW_EXPECT_TRUE( scene.getSceneSettings()._listDataLayer.empty() );
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 0 } );

    // 앞뒤 공백 · 제어 문자도 `layers` 칸에서 같은 이름으로 남지 않아 거절한다.
    for ( const char* pBadName : { " Winter", "Winter ", "Win\tter" } )
    {
        sw::SceneSettings badName{};
        badName._listDataLayer.push_back( Internal::makeLayer( pBadName, true ) );
        SW_EXPECT_LOG( "SceneSettings.DataLayerNameInvalid" );
        SW_EXPECT_FALSE( Commands::apply( scene, badName, "Probe" ) );
    }
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 0 } );

    // 같은 설정은 아무것도 하지 않는다
    SW_EXPECT_FALSE( Commands::apply( scene, scene.getSceneSettings(), "Probe" ) );
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 0 } );
}

SW_TEST_FILE_END()
