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

#include "Foundation/Object/GameObjectHandle.h"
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
        int32 _sentCount{ 0 }; ///< 거점에서 내보낸 사람 수
        PROPERTY()
        float32 _elapsed{ 0.0f }; ///< 지금 단계에 든 뒤의 시간(초)
        PROPERTY()
        vector<DispatchResponder> _listResponder{};
        PROPERTY()
        vector<GameObjectHandle> _listBlock{}; ///< 세운 봉쇄 차. 쓸 수 없는 프리팹의 자리는 빈 핸들이다
        PROPERTY()
        DispatchPhase _phase{ DispatchPhase::Called };
        PROPERTY()
        bool _bHeld{ false }; ///< 부른 쪽이 풀 때까지 머문다(수배). 쓰러진 사람의 자리도 다시 채운다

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
