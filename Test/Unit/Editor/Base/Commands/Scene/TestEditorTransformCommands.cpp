// EditorTransformCommandsTest — 컴포넌트 프리셋 이름은 프리셋 폴더 안의 파일 이름 한 마디다(nogpu).
#include "pch.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Scene/EditorTransformCommands.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorTransformCommands )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorTransformCommandsTestAccess @brief `EditorTransformCommands` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorTransformCommandsTestAccess
    {
        static constexpr const utf8* kMakeComponentPresetFileName = "makeComponentPresetFileName";

        static string makeComponentPresetFileName( const Component* pComp, string_view presetName ) { return test::ReflectedMethod<string( const Component*, string_view )>::callStatic<EditorTransformCommands>( kMakeComponentPresetFileName, pComp, presetName ); }
    };
} // namespace

/**
 * @brief [EditorTransformCommandsTest] 경로 글자가 든 프리셋 이름은 파일 이름을 만들지 않고 저장도 거절한다. 이름을 그대로 이으면 "../x" 가 프리셋 폴더 밖에 썼다
 */
SW_TEST_CASE( EditorTransformCommandsTest, PresetNameWithPathCharacterIsRejected )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const SceneComponent* pComp = pObject->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pComp );

    SW_EXPECT_FALSE( EditorTransformCommandsTestAccess::makeComponentPresetFileName( pComp, "fast" ).empty() );
    for ( const string_view name : { string_view{ "../outside" }, string_view{ "sub\\inside" }, string_view{ "C:rooted" }, string_view{ ".." }, string_view{} } )
    {
        SW_EXPECT_TRUE( EditorTransformCommandsTestAccess::makeComponentPresetFileName( pComp, name ).empty() );
    }

    SW_EXPECT_LOG( "EditorTransformCommands.PresetNameNotFileName" );
    SW_EXPECT_TRUE( EditorTransformCommands::saveComponentPreset( pComp, "../outside" ) == AssetWriteResult::Refused );
}

SW_TEST_FILE_END()
