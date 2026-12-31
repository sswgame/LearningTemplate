#include "pch.h"

#include "Core/Subsystem/Subsystem.h"

#include "Dev/Tools/World/Interface/IDevSceneCommandHandler.h"

#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Commands/Scene/EditorSceneFileCommands.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"

namespace sw::editor
{
    /**
     * @class EditorDevSceneCommandHandler
     * @brief 개발 명령 `scene.open` · `prefab.spawn` 을 에디터의 길로 합니다(`IDevSceneCommandHandler`). 스폰은 콘텐츠 브라우저에서 끌어 놓기와 같아 되돌리기 하나를 남기고 고른다.
     * @details 상태가 없다. 이름 해시가 함수 서명 글이라 익명 이름공간에 두지 않는다(`HUDViewModelBinder` 와 같다).
     */
    class EditorDevSceneCommandHandler final : public IDevSceneCommandHandler
    {
    public:
        static constexpr const utf8* kModuleProviderName = "EditorDevSceneCommandHandler";

        // 미저장 씬이 있어도 대화상자를 띄우는 길(`tryOpenScene`)을 쓰지 않는다 — 무인 실행에서는 대화상자를 아무도 닫지 않는다.
        bool openScene( string_view sceneID ) override { return EditorSceneFileCommands::loadSceneWithoutPrompt( sceneID ); }

        GameObject* spawnPrefab( GameObjectManager& manager, string_view prefabID ) override
        {
            return EditorAssetCommands::spawnPrefab( &manager, string( prefabID ).c_str(), EditorAssetCommands::PrefabSpawnDesc{} );
        }
    };

    SW_MODULE_PROVIDER( Engine, EditorDevSceneCommandHandler, IDevSceneCommandHandler );
} // namespace sw::editor
