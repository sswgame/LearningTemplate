/**
 * @file ExternalObjectPoolRegistry.h
 * @brief 매니저가 모르는 풀(프리팹 풀)의 사용량입니다. 디버그 HUD 의 `components` 섹션이 읽습니다.
 * @details 적는 것은 `EngineDevTable::_objectPool` 에 건 구현이다(.cpp). 검사가 꺼진 구성(`SW_DO_CHECKS` 없음)에서는 걸지 않아 늘 비어 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"

namespace sw
{
    class GameObjectManager;
    struct ObjectPoolUsage;

    /**
     * @struct ExternalObjectPoolRegistry
     * @brief 매니저 자신의 풀은 `GameObjectManager::collectPoolUsage` 가 모읍니다.
     */
    struct SW_DEV_ENGINE_API ExternalObjectPoolRegistry
    {
        /** @brief @p manager 의 오브젝트를 담는 바깥 풀의 사용량을 @p inoutListUsage 뒤에 더합니다. 빈 풀은 없습니다. */
        static void appendPoolUsage( const GameObjectManager& manager, vector<ObjectPoolUsage>& inoutListUsage );
    };
} // namespace sw
