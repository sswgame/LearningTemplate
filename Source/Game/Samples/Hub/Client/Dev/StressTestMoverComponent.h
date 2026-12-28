/**
 * @file StressTestMoverComponent.h
 * @brief 벤치 큐브가 틱 안에서 자기 위치를 쓰게 하는 컴포넌트입니다. `-gv_stressTestTickMovers=N` 으로 붙습니다.
 *
 * @details 게임플레이 코드는 보통 `onTick` 안에서 자기 트랜스폼을 바꿉니다(`ArenaProjectileComponent`).
 *          그런데 기본 벤치는 게임 스레드가 틱 밖에서 배치로 위치를 쓰므로, 틱 안에서 쓰는 경로는 측정하지 못합니다.
 *          병렬 틱 중에 호출한 세터는 지연 경로를 타는데, 그 비용이 기본 벤치 프로파일에는 나오지 않습니다.
 *          이 컴포넌트가 그 경로를 실행합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct StressTestSceneSettings;

    /**
     * @class StressTestMoverComponent
     * @brief 틱마다 같은 오브젝트의 씬 컴포넌트에 위치·스케일 세터를 부릅니다.
     */
    REFLECT()
    class StressTestMoverComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit StressTestMoverComponent( GameObject& owner );
        ~StressTestMoverComponent() override = default;

        /**
         * @brief 움직일 대상과 격자 자리(기준 위치)·위상을 정합니다. 쓰지 않는 무버는 틱만 돈다.
         * @details 사인파의 높이 · 배율은 씬의 배치 쓰기가 읽는 @p settings 의 값이다(두 경로가 같은 그림을 만들어야 견줄 수 있다).
         */
        void setTarget( SceneComponent* pTarget, const float3& basePosition, float32 phase, const StressTestSceneSettings& settings, bool bWritesTransform );

        void onTick( TickContext& context ) override;

    private:
        PROPERTY( Transient )
        SceneTransformSlotRef _target;
        PROPERTY( Transient )
        float3 _basePosition;
        PROPERTY( Transient )
        float32 _phase;
        PROPERTY( Transient )
        float32 _elapsed;
        PROPERTY( Transient )
        float32 _waveHeight;
        PROPERTY( Transient )
        float32 _waveScaleMin;
        PROPERTY( Transient )
        float32 _waveScaleRange;
        PROPERTY( Transient )
        uint8                  _bWritesTransform : 1;
        [[maybe_unused]] uint8 _reserved         : 7;
    };
} // namespace sw
