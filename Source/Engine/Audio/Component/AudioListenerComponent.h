/**
 * @file AudioListenerComponent.h
 * @brief 리스너(귀)를 카메라가 아닌 곳에 두는 컴포넌트입니다 — 3인칭에서 캐릭터 머리, 분할 화면의 둘째 플레이어, 2D 화면 팬의 반폭 지정.
 * @details 씬에 이것이 없으면 게임 카메라가 리스너입니다(`SceneAudioSubsystem`). 칸 번호(`_listenerIndex`, 0..3)가 같은 것이 여럿이면 나중 것이 이깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Audio/Spatial/AudioSpatializer.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class AudioListenerComponent
     * @brief 리스너 칸 하나입니다. 앞 · 위는 이 컴포넌트의 월드 회전(+Z 앞, +Y 위)입니다.
     */
    REFLECT( Category = "Audio", DisplayName = "Audio Listener", Tooltip = "Where the player hears from (overrides the game camera)", Meta = "Icon=AudioListener, IconColor=Audio, Billboard" )
    class SW_API AudioListenerComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 지난 프레임에 엔진에 넣은 상태입니다(속도는 자리 차이로, 트랜스폼이 그대로면 자리 · 앞 · 위를 이것에서 잇는다). `SceneAudioSubsystem` 만 씁니다. */
        PROPERTY( Transient )
        AudioListenerState _lastState;
        /** @brief `_lastState` 를 만든 때의 월드 변경 번호입니다(`getWorldTransformVersion`). `SceneAudioSubsystem` 만 씁니다. */
        PROPERTY( Transient )
        uint32 _seenTransformVersion;
        /** @brief `_lastState` 가 유효한지입니다. `SceneAudioSubsystem` 만 씁니다. */
        PROPERTY( Transient )
        uint8 _bHasLastState : 1;

        /** @brief 칸 0 · 3D 로 만듭니다. */
        explicit AudioListenerComponent( GameObject& owner );
        /** @brief 기본 소멸자입니다. */
        ~AudioListenerComponent() override = default;

        /** @brief 지난 프레임 자리를 옮깁니다 — 순간의 속도(도플러)가 튀지 않게. */
        void onWorldOriginShifted( const float3& delta ) override;

        /**
         * @brief 이 리스너의 상태입니다(자리 · 앞 · 위 · 모드 · 반폭). 속도는 `SceneAudioSubsystem` 가 넣습니다.
         * @param bPoseUnchanged 참이면 자리 · 앞 · 위를 지난 상태(`_lastState`)에서 잇고 월드 행렬을 읽지 않습니다(트랜스폼 변경 번호가 같을 때).
         */
        AudioListenerState makeListenerState( bool bPoseUnchanged ) const;

        /** @brief 칸 번호입니다. */
        uint32 getListenerIndex() const { return _listenerIndex; }
        /** @brief 칸 번호를 정합니다(0..3). */
        void setListenerIndex( uint32 listenerIndex ) { _listenerIndex = listenerIndex; }
        /** @brief 모드와 2D 반폭을 정합니다. */
        void setMode( AudioSpatialMode mode, float32 screenHalfWidth );

    protected:
        /** @brief 씬 오디오에 등록합니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 씬 오디오에서 뺍니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        PROPERTY( Category = "Listener", DisplayName = "Screen Half Width", Min = 0.01, Tooltip = "Screen2D: horizontal distance where panning reaches full left/right", Units = m )
        float32 _screenHalfWidth{ 10.0f };
        PROPERTY( Category = "Listener", DisplayName = "Listener Index", Min = 0, Max = 3, Tooltip = "Listener slot (split screen)" )
        uint32 _listenerIndex{ 0 };
        PROPERTY( Category = "Listener", DisplayName = "Mode", Tooltip = "World3D (camera axes) or Screen2D (screen-plane panning, no elevation)" )
        AudioSpatialMode _mode{ AudioSpatialMode::World3D };
        /** @brief 씬 오디오 등록 구독입니다(`onRegister` 가 받고 `onUnregister` 가 놓는다). */
        Subscription _sceneAudioSubscription;
    };
} // namespace sw
