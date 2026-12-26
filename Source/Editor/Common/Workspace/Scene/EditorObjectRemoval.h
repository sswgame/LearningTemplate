/**
 * @file EditorObjectRemoval.h
 * @brief 에디터의 오브젝트 삭제(편집 · 되돌리기 · 플레이 정지)가 지나는 창구입니다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    /**
     * @struct EditorObjectRemoval
     * @brief 되감기의 파괴 취소에 묻지 않고 지웁니다. 되돌리기 · 플레이 정지는 같은 id 로 다시 만들므로 꺼 둔 채 남으면 겹칩니다.
     */
    struct EditorObjectRemoval : private PassKeyAccess<ObjectRemovalKey>
    {
        static void remove( GameObjectManager& manager, GameObject* pObject ) { manager.removeGameObject( pObject, makeKey() ); }
    };
} // namespace sw::editor
