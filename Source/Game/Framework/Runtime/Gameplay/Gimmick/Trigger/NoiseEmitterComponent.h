/**
 * @file NoiseEmitterComponent.h
 * @brief 소리를 내는 것(기계 · 삐걱이는 마루 · 뛰는 사람)입니다. 같은 오브젝트의 AI 자극 원천에 소리 반경을 겁니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NoiseEmitterComponent
     * @brief 소리를 냅니다. `emit` 로 직접 낼 수 있고, `_interval` 마다 낼 수 있으며(기계), 같은 오브젝트의 트리거에 새로 올라선 것이 있을 때도 냅니다(삐걱이는 마루).
     *        `_radiusPerSpeed` 가 있으면 0.5 초마다 움직인 빠르기를 재어 빠를수록 큰 소리를 냅니다(`_silentSpeed` 이하로 걸으면 조용하다).
     * @details 반경은 같은 오브젝트의 `AIStimulusSourceComponent::reportNoise` 로 걸어 AI 감각이 색인으로 듣고(필수 — 없으면 시작에서 오류), 다음 프레임 틱에서 거둔다.
     *          들리는 소리는 연출 신호 "Noise"(크기 = 반경)로 낸다(`GimmickUtil::sendCue` — 큐 표가 소리 · 프리팹을 정한다).
     */
    REFLECT( Category = "Gimmick", DisplayName = "Noise Emitter", Tooltip = "Emits noise events AI hearing can use (periodic, on step, or scripted)" )
    class SW_GAME_API NoiseEmitterComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit NoiseEmitterComponent( GameObject& owner )
            : Component{ owner }
            , _bOnStep{ SW_TRUE }
        {
        }
        ~NoiseEmitterComponent() override = default;

        /** @brief 같은 오브젝트에 AI 자극 원천이 없으면 오류를 남깁니다. */
        void  onBeginPlay() override;
        void  onTick( TickContext& context ) override;
        int32 getEmitCount() const { return _emitCount; }

    private:
        /** @brief 0.5 초마다 움직인 거리로 빠르기를 재어 발소리를 냅니다. */
        void stepStride();
        FUNCTION( TestCallable )
        void stepOnce();
        /** @brief 반경 @p radius 의 소리를 냅니다. */
        FUNCTION( TestCallable )
        void emit( float32 radius );

    private:
        PROPERTY( Category = "Noise", DisplayName = "Radius", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _radius{ 8.0f };
        PROPERTY( Category = "Noise", DisplayName = "On Step", Tooltip = "Emit when something steps onto the trigger" )
        uint8 _bOnStep : 1;
        PROPERTY( Category = "Noise", DisplayName = "Interval", Min = 0.0, Tooltip = "0 disables periodic noise", Units = s )
        Duration _interval{};
        PROPERTY( Category = "Noise", DisplayName = "Radius Per Speed", Min = 0.0, Tooltip = "Noise radius (m) per m/s of movement; 0 moves silently" )
        float32 _radiusPerSpeed{ 0.0f };
        PROPERTY( Category = "Noise", DisplayName = "Silent Speed", Min = 0.0, Tooltip = "Moving at or below this speed (m/s) makes no noise" )
        float32 _silentSpeed{ 0.0f };
        PROPERTY( RuntimeState )
        float3 _stridePoint{}; ///< 지난번에 잰 절대 자리
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bHasStridePoint{ SW_FALSE };
        PROPERTY( RuntimeState, Category = "Noise", DisplayName = "Noise Radius", Tooltip = "Runtime: radius of the noise held this frame" )
        float32 _noiseRadius{ 0.0f };
        PROPERTY( RuntimeState, Category = "Noise", DisplayName = "Steps", Tooltip = "Runtime" )
        int32 _steps{ 0 };
        PROPERTY( RuntimeState, Category = "Noise", DisplayName = "Occupants", Tooltip = "Runtime" )
        int32 _lastOccupantCount{ 0 };
        PROPERTY( RuntimeState, Category = "Noise", DisplayName = "Emit Count", Tooltip = "Runtime" )
        int32 _emitCount{ 0 };
    };
} // namespace sw
