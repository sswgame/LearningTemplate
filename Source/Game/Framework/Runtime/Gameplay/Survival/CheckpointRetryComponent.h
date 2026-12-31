/**
 * @file CheckpointRetryComponent.h
 * @brief 즉사 뒤 직전 지점에서 바로 다시 하는 자리입니다(리틀 나이트메어 · INSIDE 의 빠른 재시도).
 * @details 죽는 연출 시간(`_deathDuration`)을 두면 `retry` 가 그 동안 몸을 잡힌 자리에 붙들고 화면 반응(`TagPostProcessComponent`)을 한 번 건 뒤 되돌립니다. 0 이면 바로 되돌립니다.
 *          지점은 트리거의 진입 동작 `survival.checkpoint` 가 옮기고, 낙사 같은 즉사 구역은 `survival.die` 를 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class CheckpointRetryComponent
     * @brief 처음 자리(또는 `setCheckpoint` 를 부른 자리)를 기억하고 `retry` 가 그리로 되돌립니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Retry Point", Tooltip = "Sends the object back to its last checkpoint when a threat catches it" )
    class SW_GAME_API CheckpointRetryComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics; ///< 이번 프레임에 움직인 몸을 다시 붙든다

        explicit CheckpointRetryComponent( GameObject& owner );
        ~CheckpointRetryComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        void onWorldOriginShifted( const float3& delta ) override
        {
            _point += delta;
            _caughtPoint += delta;
        }

        /** @brief 지금 자리를 되돌아올 지점으로 삼습니다. */
        void setCheckpoint();
        /** @brief 죽는 연출을 시작하고 끝나면 지점으로 되돌립니다. 연출 중이면 아무것도 하지 않습니다. 씬 컴포넌트가 없으면 아무것도 하지 않습니다. */
        void retry();
        /** @brief 죽는 연출 중이면 true 입니다(다시 잡지 않는다). */
        bool isDying() const { return _deathLeft > 0.0f; }

        /** @brief 지점을 절대 자리로 싣습니다(저장한 때와 불러온 때의 월드 원점이 다를 수 있다). */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        /** @brief 연출 시간을 줄이고, 남았으면 몸을 붙들고 끝났으면 지점으로 되돌립니다(게임 스레드, 틱 밖). */
        void advanceDeath();
        /** @brief 지점으로 옮기고 횟수를 셉니다. */
        void sendBack();

    private:
        PROPERTY( Category = "Death", DisplayName = "Death Time", Min = 0.0, Units = s, Tooltip = "Time the caught body is held (screen reaction plays) before it restarts; 0 restarts at once" )
        Duration _deathDuration{};
        PROPERTY( CustomSave, Meta = "Shape=None" )
        float3 _point{};
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bHasPoint{ SW_FALSE }; ///< 불러온 지점을 시작이 덮지 않게 한다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _retryCount{ 0 };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _deathLeft{ 0.0f };
        PROPERTY( RuntimeState )
        float3 _caughtPoint{}; ///< 연출 중에 붙드는 자리(연출 중에만 뜻이 있다)
        PROPERTY( NoSave )
        float32 _frameTime{ 0.0f };
    };
} // namespace sw
