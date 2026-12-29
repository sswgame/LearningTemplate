/**
 * @file EditorAssetCommands.h
 * @brief 애셋 열기와 프리팹 · 스프라이트 스폰 커맨드를 제공합니다.
 * @details 씬 문서 흐름은 `EditorSceneFileCommands`, 프리팹 격리는 `EditorPrefabIsolation`(프리팹 창 `PrefabEditorPanel` 이 가진다), 디스크의 파일 작업은
 *          `EditorAssetFileCommands`, 폴더 목록은 `EditorFolderListing` 이 맡습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
} // namespace sw

namespace sw::editor
{
    struct EditorPlacementPose;

    /** @brief 프리팹 스폰이 되돌리기 · 선택을 기록하는지입니다(`EditorAssetCommands::PrefabSpawnDesc::_undo`). */
    ENUM()
    enum class EditorSpawnUndo : uint8
    {
        Record, ///< 편집 잠금을 확인하고 생성 기록 · 선택을 남긴다(씬 편집)
        Skip,   ///< 기록하지 않는다. 프리팹 창이 격리 루트를 임시로 만들 때 쓴다
    };

    /**
     * @class EditorAssetCommands
     * @brief Content Browser, 뷰포트 드롭, 메뉴가 함께 쓰는 애셋 열기 · 스폰 동작입니다.
     */
    class SW_EDITOR_API EditorAssetCommands
    {
    public:
        /**
         * @brief 프리팹 스폰의 인자 묶음입니다(`EditorAssetCommands::spawnPrefab`). 언리얼 `FActorSpawnParameters` 자리입니다.
         * @details 자세는 생성 기록보다 먼저 입혀 되돌리기 → 다시 실행해도 같은 자리 · 회전으로 돌아온다.
         */
        struct PrefabSpawnDesc
        {
            GameObject*                _pParent{ nullptr }; ///< 이 아래에 붙인다. 붙지 못하면 루트에 남고 경고한다
            const EditorPlacementPose* _pPose{ nullptr };   ///< 뷰포트에 놓는 자세(자리 · 회전). nullptr 이면 프리팹의 자세 그대로다
            EditorSpawnUndo            _undo{ EditorSpawnUndo::Record };
        };

        /** @brief 등록된 애셋 에디터를 열거나 씬과 머티리얼을 처리합니다. */
        [[nodiscard]] static bool openPath( string_view relativePath );
        /** @brief 포커스 애셋 경로만 바꿉니다. */
        static void focusPath( string_view relativePath );
        /**
         * @brief 프리팹을 스폰하고 워크스페이스에 프리팹 경로를 적습니다. 부모 · 자세 · 되돌리기 기록은 @p desc 가 정합니다.
         * @details 실패하면 로그를 남기고 nullptr 을 반환합니다. 기록하면(`EditorSpawnUndo::Record`) 플레이 중 편집 잠금에서 거절하고, 만든 것을 선택합니다.
         */
        static GameObject* spawnPrefab( GameObjectManager* pManager, const utf8* pPath, const PrefabSpawnDesc& desc );
        /** @brief 텍스처 에셋 id 로 스프라이트 오브젝트를 만들고 되돌리기 · 선택을 기록합니다. 콘텐츠 트리 밖 경로면 경고하고 만들지 않는다(nullptr). */
        static GameObject* spawnSprite( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose );
        /** @brief 메시(`.mesh`) 경로로 그 메시를 그리는 오브젝트를 만들고 되돌리기 · 선택을 기록합니다. 이름은 파일 이름(확장자 뺌)입니다. 콘텐츠 트리 밖이면 `spawnSprite` 와 같이 만들지 않는다. */
        static GameObject* spawnMesh( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose );
        /** @brief @p relativePath 의 종류가 씬 뷰에 놓아 만드는 종류면 true 입니다(`IEditorAssetTypeActions::canPlaceInViewport`). false 면 놓을 때 연다. */
        [[nodiscard]] static bool canPlaceInViewport( string_view relativePath );
        /** @brief 놓을 수 있는 종류(`canPlaceInViewport`)를 @p pose 로 만듭니다. 자리는 부른 쪽이 표면에서 구하고, 구하지 못했으면 부르지 않는다. */
        static void placeInViewport( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose );
    };
} // namespace sw::editor
