/**
 * @file TimeClockComponent.h
 * @brief 오브젝트(와 그 자식)에 자기 시계를 주는 컴포넌트입니다: 배속 · 정지 · 시간 정지 스킬.
 * @details 언리얼 `CustomTimeDilation` 자리입니다. 언리얼 것은 자식에 물려지지 않고 시뮬레이션 강체에 닿지 않지만, 여기서는 자식이 물려받고
 *          물리(캐릭터 · 강체) · 애니메이션 · 이펙트 · 소리가 같은 시계를 읽습니다(Godot 노드 서브트리 설정 자리).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class TimeClockComponent
     * @brief 시작하면 씬 시계 트리에 자기 시계를 더하고 소유 오브젝트가 읽게 합니다. 끝나면 시계를 지우고 물려받기로 되돌립니다.
     * @details 시계의 부모는 가장 가까운 부모 오브젝트의 시계이고, `_bIgnoreGroup` 이면 세계 시계라 기본 묶음이 멈춰도 움직입니다.
     *          `_bPauseOthers` 는 기본 묶음에 정지 요청을 겁니다(시간 정지 스킬 — 이때 자신은 늘 세계 바로 아래입니다).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Time Clock", Tooltip = "Gives this object and its children their own time scale, pause and time-stop", Meta = "Icon=Sequence" )
    class SW_API TimeClockComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit TimeClockComponent( GameObject& owner );
        ~TimeClockComponent() override = default;

        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        void onStateApplied( bool bRestored ) override;
        void onPropertyChanged( PropertyName propertyName ) override;

        /** @brief 배속을 바꿉니다(음수는 되감기 — `RewindComponent`). 범위 밖이면 그대로 두고 false 입니다. 게임 스레드, 틱 밖. */
        [[nodiscard]] FUNCTION( DevCommand = "time.scale", Tooltip = "Set an object's time scale (negative rewinds)" )
        bool setTimeScale( float32 scale );
        /** @brief 이 오브젝트만 멈추거나 풉니다. */
        void setPaused( bool bPaused );
        /** @brief 다른 모두(기본 묶음)를 멈추거나 풉니다. */
        FUNCTION( DevCommand = "time.stop", Tooltip = "Time stop: freeze everything except this object" )
        void setPauseOthers( bool bStopOthers );

        /** @brief 이 오브젝트의 시계 번호입니다. 시작 전이면 `SceneTimeClocks::kInheritClock` 입니다. */
        uint16 getClock() const { return _clock; }

        /** @brief 지금 실효 배속(조상 · 정지 요청의 곱)입니다. */
        FUNCTION( Watch = "Time.Scale", Tooltip = "Effective time scale of the target's clock (0 while paused, negative while rewinding)" )
        float32 getEffectiveScale() const;

        /** @brief 시작한 뒤 이 오브젝트의 시계로 흐른 시간(초)입니다. */
        FUNCTION( Watch = "Time.LocalSeconds", Tooltip = "Seconds that passed on the target's own clock since play began" )
        float32 getElapsedLocalSeconds() const { return _localTime.toSecondsFloat32(); }

    private:
        /** @brief 지금 설정 · 계층에서 시계의 부모입니다. */
        uint16 computeParentClock() const;
        /** @brief 속성 값을 시계 트리에 옮깁니다. */
        void applyToClock();
        void releaseClock();

    private:
        PROPERTY( Category = "Time", Min = -16.0, Max = 16.0, Tooltip = "Time scale of this object; negative rewinds objects that record history" )
        float32 _timeScale{ 1.0f };
        PROPERTY( Category = "Time", Tooltip = "Freezes only this object and its children" )
        uint8 _bPaused{ SW_FALSE };
        PROPERTY( Category = "Time", Tooltip = "Keeps moving while the rest of the world is time-stopped" )
        uint8 _bIgnoreGroup{ SW_FALSE };
        PROPERTY( Category = "Time", Tooltip = "Time stop: freezes every object without its own clock outside the world" )
        uint8 _bPauseOthers{ SW_FALSE };

        GameObjectManager* _pManager{ nullptr };
        Subscription       _selfPause;
        Subscription       _othersPause;
        PROPERTY( Transient )
        Duration _localTime{};
        PROPERTY( Transient, ReadOnly, Tooltip = "Scene clock index of this object" )
        uint16 _clock{ SceneTimeClocks::kInheritClock };
    };
} // namespace sw
