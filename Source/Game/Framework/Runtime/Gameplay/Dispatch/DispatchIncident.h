/**
 * @file DispatchIncident.h
 * @brief 출동 사건 하나의 상태와 단계 규칙입니다. 오브젝트를 세우고 모는 일은 `DispatchComponent` 가 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DispatchServiceDef;

    /** @brief 사건의 단계입니다. */
    ENUM()
    enum class DispatchPhase : uint8
    {
        Called = 0, ///< 신고를 받았고 아직 떠나지 않았다
        EnRoute,    ///< 가는 중이다
        OnScene,    ///< 닿았다
        Returning,  ///< 거점으로 돌아간다. 다 돌아가면 사건이 끝난다
    };

    /** @brief 사건에 나간 한 사람입니다. */
    REFLECT()
    struct SW_GAME_API DispatchResponder
    {
        REFLECT_BODY();

        PROPERTY()
        GameObjectHandle _unit{};
        PROPERTY()
        float3 _home{}; ///< 떠난 자리(절대 자리)
        PROPERTY()
        int32 _rosterIndex{ 0 }; ///< 명단(`DispatchCatalog::collectUnits`)에서 맡은 자리. 잃으면 같은 자리를 다시 채운다
    };

    /** @brief 도로를 막은 봉쇄 차 한 대입니다. */
    REFLECT()
    struct SW_GAME_API DispatchBlock
    {
        REFLECT_BODY();

        PROPERTY()
        GameObjectHandle _car{};
        PROPERTY()
        GameObjectHandle _road{}; ///< 이 차가 맡은 차로. 다른 봉쇄 차는 이 차로를 고르지 않는다
        PROPERTY()
        int32 _rosterIndex{ 0 };
        PROPERTY()
        bool _bRefused{ false }; ///< 쓸 수 없는 프리팹이라 세우지 않은 자리다. 다시 세우지 않는다
    };

    /** @brief 사건 하나입니다. */
    REFLECT()
    struct SW_GAME_API DispatchIncident
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _serviceID{};
        PROPERTY()
        float3 _position{}; ///< 절대 자리(월드 원점이 옮겨져도 그대로다)
        PROPERTY()
        int32 _severity{ 1 };
        PROPERTY()
        int32 _crew{ 0 }; ///< 0 보다 크면 사람 수(`DispatchCatalog::collectUnits`)
        PROPERTY()
        Countdown _refill{}; ///< 잃은 자리를 다시 채우기까지 남은 시간
        PROPERTY()
        vector<DispatchResponder> _listResponder{};
        PROPERTY()
        vector<DispatchBlock> _listBlock{};
        PROPERTY()
        DispatchPhase _phase{ DispatchPhase::Called };
        PROPERTY()
        bool _bHeld{ false }; ///< 부른 쪽이 풀 때까지 머문다(수배). 쓰러진 사람의 자리도 다시 채운다
        PROPERTY()
        bool _bRosterDirty{ true }; ///< 명단을 다시 모아 빈자리를 채워야 한다(`takeRosterChange`)
        PROPERTY()
        float32 _elapsed{ 0.0f }; ///< 지금 단계에 든 뒤의 시간(초)

        /** @brief 심각도와 사람 수를 바꿉니다. 달라졌으면 명단을 다시 모으게 하고, 늘었으면 채우기를 기다리지 않습니다. */
        void setDemand( int32 severity, int32 crew );
        /** @brief 사람이나 봉쇄 차를 잃었습니다. 붙든 사건이면 `refillDelay` 뒤에 채웁니다. 이미 명단을 다시 모을 참이면(기다리는 중 · 증원) 늦추지 않습니다. */
        void reportLoss( const DispatchServiceDef& service );
        /** @brief 명단을 다시 모을 때면 표시를 지우고 true 입니다. 잃은 자리를 채우기를 기다리는 동안은 false 입니다. */
        bool takeRosterChange();
        /**
         * @brief 시간을 흘리고 단계를 넘깁니다. 넘겼으면 true 입니다(한 번에 한 단계).
         * @param activeCount 아직 일할 수 있는(살아 있고 길이 있는) 사람 수입니다.
         * @param arrivedCount 지금 사건에 닿아 있는 사람 수입니다.
         */
        bool advance( const DispatchServiceDef& service, float32 deltaSeconds, int32 activeCount, int32 arrivedCount );
        /** @brief 거둡니다. 이미 돌아가는 중이면 false 입니다. */
        bool withdraw();
        /** @brief 사람 · 봉쇄 차를 내보내는 단계면 true 입니다. */
        bool isDispatched() const { return _phase == DispatchPhase::EnRoute || _phase == DispatchPhase::OnScene; }

    private:
        bool enter( DispatchPhase phase );
    };
} // namespace sw
