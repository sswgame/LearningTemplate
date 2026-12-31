/**
 * @file IDevSceneCommandHandler.h
 * @brief 개발 명령 `scene.open` · `prefab.spawn` 의 동작을 에디터가 대신 맡는 창구입니다 — 에디터가 떠 있으면 플레이 중 거절 · 되돌리기 · 선택이 붙고, 없으면 명령이 런타임 길로 합니다.
 * @details 명령(이름 · 인자 읽기 · 답)은 `SceneDevCommands.cpp` 하나다. 구현은 에디터 모듈이 `SW_MODULE_PROVIDER` 로 공개하고, 모듈이 내려가면 함께 사라진다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /** @class IDevSceneCommandHandler @brief 씬 열기 · 프리팹 스폰 개발 명령을 맡는 쪽입니다. 게임 스레드에서 부릅니다. */
    class IDevSceneCommandHandler
    {
    public:
        virtual ~IDevSceneCommandHandler() = default;

        /** @brief 씬 에셋 @p sceneID 를 엽니다. @return 열기 요청이 받아들여지면 true 입니다(실패의 까닭은 구현이 로그에 남긴다). */
        [[nodiscard]] virtual bool openScene( string_view sceneID ) = 0;
        /** @brief 프리팹 에셋 @p prefabID 를 @p manager 의 씬 루트에 놓습니다. @return 놓은 오브젝트입니다. 실패면 nullptr 입니다. */
        [[nodiscard]] virtual GameObject* spawnPrefab( GameObjectManager& manager, string_view prefabID ) = 0;
    };
} // namespace sw
