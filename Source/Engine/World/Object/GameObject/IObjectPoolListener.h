/**
 * @file IObjectPoolListener.h
 * @brief 매니저가 모르는 풀(프리팹 풀)의 사용량을 받는 개발 구현의 인터페이스입니다.
 * @details 거는 대상은 `EngineDevTable::_objectPool` 이고 구현은 `Dev/Engine/World/Object/GameObject/ExternalObjectPoolRegistry.cpp` 다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class IObjectPoolListener
     * @brief 풀의 수가 바뀔 때와 매니저가 사라질 때를 받습니다.
     */
    class IObjectPoolListener
    {
    public:
        virtual ~IObjectPoolListener() = default;

        /**
         * @brief @p manager 의 오브젝트를 담는 풀 @p name 의 꺼낸 수 · 쉬는 수가 바뀌었습니다. 둘 다 0 이면 빈 풀입니다.
         * @param inoutKey 풀이 드는 값입니다(처음이면 0). 풀은 옮겨 다닐 수 있어 주소 대신 이 값으로 가리고, 구현이 매깁니다.
         */
        virtual void onPoolChanged( const GameObjectManager& manager, string_view name, uint32 usedCount, uint32 idleCount, uint64& inoutKey ) = 0;
        /** @brief @p manager 가 사라집니다. 씬 밖 매니저는 워커에서 사라질 수 있습니다. */
        virtual void onManagerDestroyed( const GameObjectManager& manager ) = 0;
    };
} // namespace sw
