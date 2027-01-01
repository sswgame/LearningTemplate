/**
 * @file IAbilityCueSink.h
 * @brief 어빌리티 게임플레이 큐의 연출 항목(`AbilityCueItemDef`)을 내고 멈추는 창구입니다 — 어빌리티는 큐를 정하고 자리를 읽기만 하고, 연출은 클라이언트 전용 구현이 냅니다.
 * @details 구현은 클라이언트 전용 소스(`Game/Framework/Client/View/AbilityCueSink.cpp`)의 모듈 서브시스템이다. 전용 서버에는 창구가 없어 큐 연출을 하지 않는다.
 *          언리얼 GAS 의 게임플레이 큐가 데디케이티드 서버에서 돌지 않는 것과 같다(기억).
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Gameplay/Ability/ActiveEffectHandle.h"

namespace sw
{
    class GameObjectManager;
    struct AbilityCueDef;

    /** @brief 큐 하나를 누가 어디에서 냈는지입니다. */
    struct AbilityCueTarget
    {
        /**
         * @brief 이펙트가 아닌 동작(구간 알림)이 쥐는 연출의 핸들에 켜는 비트입니다. 이펙트 핸들은 1 부터 세므로 겹치지 않습니다.
         * @details 아래 비트는 쥔 쪽이 제 구간을 가리는 값을 적는다 — 같은 큐를 쥔 두 구간(크로스페이드)이 서로의 것을 끄지 않는다.
         */
        static constexpr uint64 kActionHoldBit = uint64{ 1 } << 63;

        GameObjectHandle   _owner{};    ///< 큐가 걸린 오브젝트. 붙은 항목 · 소켓 · 조건이 읽는다(없으면 무효)
        float3             _position{}; ///< 큐의 월드 자리
        ActiveEffectHandle _effect{};   ///< 큐를 쥔 것(지속 이펙트 · 구간 알림). 유효하면 `stopCue` 가 올 때까지의 연출이고, 무효면 한 번 내고 끝난다
    };

    /** @class IAbilityCueSink @brief 큐 연출을 받는 쪽입니다. 틱 워커에서 불러도 된다(구현이 게임 스레드의 틱 뒤로 미룬다). */
    class IAbilityCueSink
    {
    public:
        virtual ~IAbilityCueSink() = default;

        /**
         * @brief @p cueDef 의 항목들을 냅니다. 같은 대상 · 큐 · 이펙트로 이미 나는 것이 있으면 멈추고 처음부터 다시 냅니다.
         * @details 매니저가 const 인 까닭: 틱 워커는 쓰기 가능한 매니저를 꺼낼 수 없고, 스폰은 명령 버퍼로 건다.
         */
        virtual void presentCue( const GameObjectManager& manager, const AbilityCueDef& cueDef, const AbilityCueTarget& target ) = 0;
        /** @brief 같은 대상 · 큐 · 이펙트로 낸 항목을 모두 멈추고(기다리던 항목과 이어진 큐까지) 풀릴 때 내는 항목(`onRemoved`)을 냅니다. */
        virtual void stopCue( const GameObjectManager& manager, const AbilityCueDef& cueDef, const AbilityCueTarget& target ) = 0;
    };
} // namespace sw
