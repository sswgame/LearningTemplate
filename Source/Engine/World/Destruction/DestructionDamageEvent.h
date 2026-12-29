/**
 * @file DestructionDamageEvent.h
 * @brief 파괴 피해 사건(맞은 지점, 폭발, 충돌)과 그 기록입니다. 사건은 잎마다 변형을 주고(`DestructionState::applyDamage`), 같은 사건열을 주면 어느 기계에서도 같은 상태가 됩니다.
 *        그래서 네트워크는 변환이 아니라 시드와 사건을 보냅니다(`DestructionEventLog`).
 * @details 위치와 방향은 메시 공간(오브젝트 로컬)이다. 오브젝트가 어디에 놓였든 같은 사건은 같은 조각을 깬다.
 *          충돌 사건은 물리가 만들므로 기계마다 다를 수 있다. 그래서 권한을 가진 쪽(서버)이 만든 사건만 기록에 실어 보낸다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DestructionProfile;
    struct FractureGraph;

    /** @brief 피해의 종류입니다. 변형이 퍼지는 방식은 같고, 런타임이 떨어진 조각에 주는 충격이 다릅니다. */
    ENUM()
    enum class DestructionDamageType : uint8
    {
        Point = 0, ///< 맞은 지점이다(총알, 근접). 반경이 0 이면 가장 가까운 잎 하나(또는 `_leafHint`)가 맞는다.
        Radial,    ///< 폭발이다. 반경 안에서 거리에 따라 감쇠하고, 떨어진 조각을 바깥으로 민다.
        Impact,    ///< 충돌이다. 물리 접촉 충격량에서 만든다(`DestructionDamageEvent::makeImpactEvent`).
        Count,
    };

    struct DestructionLeafStrain;

    /**
     * @brief 피해 사건 하나입니다. 네트워크 파괴 키트가 이 칸 차례 그대로 싣습니다(`DestructionEventBody`).
     * @details 실수는 범위만 적고 양자화하지 않는다(비트 그대로) — 같은 이벤트열이 같은 상태를 만들어야 한다(`DestructionState::computeStateHash`). 범위는 NaN · 무한대를 거절하는 경계다.
     */
    REFLECT()
    struct SW_API DestructionDamageEvent
    {
        REFLECT_BODY();

        /** @brief 잎 힌트가 없다는 값입니다(네트워크로 그대로 보내는 칸이라 optional 로 두지 않는다 — `DestructionReplication`). */
        static constexpr int32 kNoLeafHint = constant::invalid_index::kInt32;

        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float3 _position{}; ///< 중심이다(메시 공간).
        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float3 _direction{}; ///< 맞은 방향이다(메시 공간, 단위 벡터). 폭발은 쓰지 않는다(바깥쪽으로 향한다).
        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float32 _strain{ 0.0f }; ///< 중심의 변형이다.
        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float32 _radius{ 0.0f }; ///< 감쇠 반경이다(미터). 0 이면 잎 하나만 맞는다.
        PROPERTY( Min = -1000000000, Max = 1000000000 )
        float32 _impulse{ 0.0f }; ///< 떨어진 조각에 줄 충격량이다(뉴턴초). 런타임만 쓴다.
        PROPERTY()
        int32 _leafHint{ kNoLeafHint }; ///< 맞은 잎이다(광선이 고른 것). 있으면 그 잎은 감쇠 없이 `_strain` 을 받는다.
        PROPERTY()
        uint32 _groupID{ 0 }; ///< 이 그룹의 잎만 맞는다(떨어져서 다른 곳에 있는 덩어리를 맞힌 경우). 0 이면 모든 잎이 대상이다.
        PROPERTY()
        DestructionDamageType _type{ DestructionDamageType::Point };

        /** @brief 실수 칸이 모두 유한한지입니다. NaN · 무한은 상태와 속도에 그대로 번지므로 적용하기 전에 거절합니다. */
        bool isFinite() const;

        // 피해 계산 도우미입니다. 전부 static 입니다.
        /**
         * @brief 사건이 잎마다 주는 변형을 @p outListStrain 에 채웁니다(잎 번호 순이고 0 은 뺍니다). 반경 안은 선형 감쇠 `1 - 거리 / 반경` 을 쓰고, 반경이 0 이면
         *        `_leafHint` 또는 무게 중심이 가장 가까운 잎 하나가 맞습니다.
         * @param listLeafGroup 잎마다 그룹 번호입니다. 사건에 `_groupID` 가 있으면 그 그룹의 잎만 봅니다(비어 있으면 거르지 않습니다).
         */
        static void computeLeafStrain( const FractureGraph& graph, const DestructionDamageEvent& event, vector_reference<const uint32> listLeafGroup,
                                       vector<DestructionLeafStrain>& outListStrain );
        /**
         * @brief 충돌 충격량(뉴턴초)으로 사건을 만듭니다. `minImpulse` 이하이거나 유한하지 않으면 변형이 0 입니다.
         * @param position 메시 공간 위치입니다. normal 도 메시 공간입니다.
         */
        static DestructionDamageEvent makeImpactEvent( const DestructionProfile& profile, const float3& position, const float3& normal, float32 impulse );
    };

    /** @brief 잎 하나가 받은 변형입니다. */
    struct DestructionLeafStrain
    {
        uint32  _leaf{ 0 };
        float32 _strain{ 0.0f };
    };

    /** @brief 적용한 파괴 기록입니다. 시드와 사건열로 이루어지며, 받는 쪽은 같은 순서로 `applyDamage` 합니다. */
    struct DestructionEventLog
    {
        vector<DestructionDamageEvent> _listEvent;
        uint64                         _seed{ 0 };
        uint32                         _firstEvent{ 0 }; ///< 기록 첫 사건의 상태 번호다 — 떠 둔 상태에서 이어 가면 그 앞 사건은 기록에 없다(상태 스냅샷이 대신한다)
    };
} // namespace sw
