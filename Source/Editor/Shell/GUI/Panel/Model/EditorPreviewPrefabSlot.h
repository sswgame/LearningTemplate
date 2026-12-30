/**
 * @file EditorPreviewPrefabSlot.h
 * @brief 미리보기 창이 씬에 놓는 프리팹 하나(몸 · 타깃)의 칸입니다. 입력란 경로, Spawn 으로 확정한 경로, 놓은 오브젝트, 다시 놓을 차례를 한 값에 둡니다.
 * @details 클립 · 래그돌 · VFX 미리보기 ViewModel 이 같은 칸을 쓴다(언리얼 `FPreviewScene` 의 미리보기 액터 교체). 놓기에 실패해도 차례를 내려 같은 경로를 프레임마다 다시 스폰하지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorPreviewPrefabSlot
     * @brief 미리보기 씬에 놓는 프리팹 하나의 칸입니다. 파일 머리말 참고.
     */
    class SW_EDITOR_API EditorPreviewPrefabSlot
    {
    public:
        EditorPreviewPrefabSlot();

        /** @brief 입력란이 직접 고치는 경로입니다(`commitInputPath` 를 불러야 적용한다). */
        string& editInputPath() { return _inputPath; }
        /** @brief Spawn 으로 확정한 경로입니다. */
        const string& getActivePath() const { return _activePath; }
        /** @brief 놓은 오브젝트입니다. 놓지 않았으면 빈 핸들입니다. */
        GameObjectHandle getObject() const { return _object; }
        /** @brief 다음 `respawn` 차례입니다. */
        bool isRespawnPending() const { return _bRespawnPending == SW_TRUE; }

        /** @brief 입력란 경로를 확정하고 다시 놓을 차례를 켭니다(같은 경로를 다시 눌러도 새로 놓는다). */
        void commitInputPath();
        /** @brief 다시 놓을 차례를 켭니다(Reset · 저장 뒤 다시 읽기). */
        void requestRespawn() { _bRespawnPending = SW_TRUE; }
        /** @brief 새 미리보기 씬에는 놓은 오브젝트가 없습니다. 핸들을 잊고, 확정한 경로가 있으면 다시 놓을 차례를 켭니다. */
        void resetForNewScene();
        /**
         * @brief @p manager 에서 놓았던 오브젝트를 지우고 확정한 경로의 프리팹을 새로 놓습니다. 다시 놓을 차례는 성공 · 실패와 무관하게 내린다.
         * @return 놓은 오브젝트입니다. 확정한 경로가 비었으면 지우기만 하고 nullptr 값입니다. 스폰하지 못하면 `NotFound` 오류이고 까닭은 프리팹 캐시가 로그에 남겼다.
         */
        [[nodiscard]] expected<GameObject*> respawn( GameObjectManager& manager );

    private:
        string           _inputPath;           ///< 입력란의 경로
        string           _activePath;          ///< Spawn 으로 확정한 경로
        GameObjectHandle _object;              ///< 놓은 오브젝트(없으면 빈 핸들)
        uint8            _bRespawnPending : 1; ///< 다음 `respawn` 차례다
    };
} // namespace sw::editor
