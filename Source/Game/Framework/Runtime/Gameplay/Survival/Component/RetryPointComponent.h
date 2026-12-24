/**
 * @file RetryPointComponent.h
 * @brief 즉사 뒤 직전 지점에서 바로 다시 하는 자리입니다(리틀 나이트메어 · INSIDE 의 빠른 재시도).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class RetryPointComponent
     * @brief 처음 자리(또는 `setPointHere` 를 부른 자리)를 기억하고 `retry` 가 그리로 되돌립니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Retry Point", Tooltip = "Sends the object back to its last checkpoint when a threat catches it" )
    class SW_GAME_API RetryPointComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit RetryPointComponent( GameObject& owner );
        ~RetryPointComponent() override = default;

        void onBeginPlay() override;
        void onWorldOriginShifted( const float3& delta ) override { _point += delta; }

        /** @brief 지금 자리를 되돌아올 지점으로 삼습니다. */
        void setPointHere();
        /** @brief 지점으로 되돌리고 횟수를 셉니다. 씬 컴포넌트가 없으면 아무것도 하지 않습니다. */
        void  retry();
        int32 getRetryCount() const { return _retryCount; }

    private:
        // shortcut: 지점은 저장하지 않는다(불러오면 불러온 자리가 지점). 저장에 싣게 되면 원점 변환을 거쳐 싣는다.
        PROPERTY( Transient )
        float3 _point{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _retryCount{ 0 };
    };
} // namespace sw
