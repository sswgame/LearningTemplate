/**
 * @file TimedEffectComponent.h
 * @brief 잠깐 보이는 탄착 · 터짐 메시 하나 — 쏘는 쪽의 풀에 숨어 있다가 꺼내지고, 수명이 다하면 스스로 숨습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class MeshComponent;
    class PrefabPool;

    /**
     * @class TimedEffectComponent
     * @brief 효과 프리팹의 컴포넌트입니다. 오브젝트를 효과마다 만들고 지우지 않는다 — 쏘는 쪽이 풀로 세워 두고 `spawnFromPool` 로 꺼낸다(게임 스레드).
     * @details 기본 틱 그룹에서 수명을 줄이고, 다하면 자기 메시를 숨긴다(자기 오브젝트에만 쓴다).
     */
    REFLECT( Category = "Combat", DisplayName = "Timed Effect", Tooltip = "Pooled hit / burst sphere that hides itself after its lifetime" )
    class SW_GAME_API TimedEffectComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit TimedEffectComponent( GameObject& owner );
        ~TimedEffectComponent() override = default;

        void onTick( TickContext& context ) override;

        /**
         * @brief 수명이 다해 숨은 효과를 돌려받고 하나를 꺼내 @p lifetimeSeconds 동안 보이는 것으로 켭니다. @p maxBusyCount 를 모두 쓰고 있으면 가장 먼저 꺼낸 것을 다시 씁니다
         *        (연사가 풀보다 빨라도 새 효과가 보인다). 자리 · 색을 넣고 보이는 것은 부른 쪽입니다. 프리팹을 읽지 못하거나 이 컴포넌트 · 메시가 없으면 nullptr 입니다.
         */
        static MeshComponent* spawnFromPool( GameObjectManager& manager, PrefabPool& inoutPool, uint32 maxBusyCount, const utf8* pName, Duration lifetimeSeconds );
        /** @brief 단위 상자 메시를 @p from → @p to 선분 가운데에 두고 진행 방향으로 돌려 두께 @p width 로 늘립니다. 길이가 없으면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] static bool placeSegment( MeshComponent& mesh, const float3& from, const float3& to, float32 width );

        /** @brief @p lifetimeSeconds 동안 보입니다(자리 · 크기 · 색은 꺼낸 쪽이 메시에 넣는다). */
        void activate( Duration lifetimeSeconds );
        /** @brief 숨어 있어 다시 꺼낼 수 있으면 true 입니다. */
        bool isIdle() const { return _bShowing == SW_FALSE; }
        /** @brief 풀 반환: 보이는 중이면 수명이 다한 것처럼 메시를 숨기고 쉬는 상태로 돌립니다(프리팹의 메시는 숨긴 채 스폰한다). */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

    private:
        /** @brief 메시를 숨기고 쉬는 상태로 둡니다(자기 오브젝트). */
        void hide();

    private:
        PROPERTY( NoSave )
        Countdown _remaining;
        PROPERTY( NoSave )
        uint8                  _bShowing : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
