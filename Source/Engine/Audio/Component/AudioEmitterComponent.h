/**
 * @file AudioEmitterComponent.h
 * @brief 오브젝트 자리에서 사운드 이벤트를 내는 컴포넌트입니다(언리얼 `UAudioComponent` · Wwise `AkGameObj` · 유니티 `AudioSource` 의 자리).
 * @details 에미터 id 는 컴포넌트 id 입니다(프로세스 전체에서 겹치지 않는다). 자리 · 속도(도플러) · 가림은 씬의 `SceneAudioSubsystem` 가 틱 뒤에 프레임마다 엔진에 넣고,
 *          이 컴포넌트는 틱하지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/AudioMath.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AudioEngine;
    class GameObjectManager;

    /**
     * @class AudioEmitterComponent
     * @brief 사운드 이벤트를 내는 자리입니다. `_event` 를 시작할 때 내고(`_bPlayOnBeginPlay`), 끝날 때 멈춥니다(`_bStopOnEndPlay`).
     */
    REFLECT( Category = "Audio", DisplayName = "Audio Emitter", Tooltip = "Posts sound events from this object's position", Meta = "Icon=AudioEmitter, IconColor=Audio, Billboard" )
    class SW_API AudioEmitterComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 지난 프레임에 엔진에 넣은 자리입니다(속도 = 차이 / 시간). 아직 넣은 적이 없으면 비어 있습니다. `SceneAudioSubsystem` 만 씁니다. */
        PROPERTY( Transient )
        optional<float3> _lastAudioPosition;
        /** @brief `_lastAudioPosition` 을 낸 때의 월드 변경 번호입니다(`getWorldTransformVersion`). `SceneAudioSubsystem` 만 씁니다. */
        PROPERTY( Transient )
        uint32 _seenTransformVersion;

        /** @brief 기본 값으로 만듭니다. */
        explicit AudioEmitterComponent( GameObject& owner );
        /** @brief 기본 소멸자입니다. */
        ~AudioEmitterComponent() override = default;

        /** @brief `_bPlayOnBeginPlay` 면 `_event` 를 냅니다. */
        void onBeginPlay() override;
        /** @brief `_bStopOnEndPlay` 면 이 자리의 소리를 이벤트의 페이드로 멈춥니다. */
        void onEndPlay() override;
        /** @brief 지난 프레임 자리를 옮깁니다 — 순간의 속도(도플러)가 튀지 않게. */
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 이 자리에서 이벤트를 냅니다. 엔진이 없으면(헤드리스) 0 입니다. 어느 스레드에서 불러도 됩니다. */
        SoundPlayingID post( const hashed_string& eventName );
        /** @brief 이 자리의 소리를 모두 멈춥니다(음수 페이드는 이벤트의 값). */
        void stopAll( Duration fadeSeconds );
        /** @brief 이 자리에만 걸리는 파라미터 값입니다(엔진 `setEmitterParameter`). */
        void setParameter( const hashed_string& name, float32 value );

        /** @brief 엔진의 에미터 id 입니다(컴포넌트 id). */
        AudioEmitterID getEmitterID() const { return AudioEmitterID{ getComponentID() }; }
        /** @brief 시작할 때 내는 이벤트입니다. */
        const hashed_string& getEvent() const { return _event; }
        /** @brief 시작할 때 낼 이벤트를 정합니다. */
        void setEvent( const hashed_string& eventName ) { _event = eventName; }
        /** @brief 레이캐스트 가림을 측정하는지입니다. */
        bool usesOcclusion() const { return _bOcclusion; }
        /** @brief 레이캐스트 가림을 켜고 끕니다. */
        void setOcclusion( bool bOcclusion ) { _bOcclusion = bOcclusion; }
        /** @brief 시작할 때 낼지 정합니다. */
        void setPlayOnBeginPlay( bool bPlay ) { _bPlayOnBeginPlay = bPlay; }
        /** @brief 마지막 가림 측정에서 링크 너머로 문 쪽에서 들리게 했는지 적습니다. `SceneAudioSubsystem` 만 씁니다. */
        void setHeardThroughLink( bool bThrough ) { _bHeardThroughLink = bThrough; }

        /** @brief 엔진에 넣을 소리의 자리입니다. 점 에미터는 월드 위치이고, 넓은 앰비언트는 리스너 쪽 가장 가까운 점입니다. */
        virtual float3 computeAudioPosition( const float3& listenerPosition ) const;

    protected:
        /** @brief 이 컴포넌트가 쓰는 엔진입니다(씬 오디오가 정한다). 없으면 nullptr 입니다. */
        AudioEngine* findAudioEngine() const;
        /** @brief 씬 오디오에 등록합니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 씬 오디오에서 뺍니다. 이 자리의 소리는 마지막 자리에서 끝까지 갑니다(`_bStopOnEndPlay` 면 끝날 때 멈춤). */
        void onUnregister( GameObjectManager& manager ) override;
        /**
         * @brief 주인이 계층에서 꺼지면 이 자리의 소리를 바로 멈추고, 다시 켜지면 `_bPlayOnBeginPlay` 일 때 `_event` 를 다시 냅니다(시작한 뒤만).
         * @details 유니티 AudioSource 가 GameObject 를 끄면 멈추고 켜면 Play On Awake 로 다시 내는 것과 같다 — 풀에 든 적의 소리가 마지막 자리에서 계속 나지 않게.
         */
        void onOwnerActiveInHierarchyChanged() override;

    private:
        PROPERTY( Category = "Audio", DisplayName = "Event", Tooltip = "Event posted on begin play" )
        hashed_string _event{};
        PROPERTY( Category = "Audio", DisplayName = "Play On Begin Play", Tooltip = "Post the event when play begins" )
        uint8 _bPlayOnBeginPlay : 1;
        PROPERTY( Category = "Audio", DisplayName = "Stop On End Play", Tooltip = "Stop this emitter's sounds when play ends" )
        uint8 _bStopOnEndPlay : 1;
        PROPERTY( Category = "Audio", DisplayName = "Occlusion", Tooltip = "Raycast between listener and emitter to muffle sound behind walls" )
        uint8 _bOcclusion : 1;
        PROPERTY( Transient, ReadOnly )
        uint8 _bHeardThroughLink : 1;
        /** @brief 씬 오디오 등록 구독입니다(`onRegister` 가 받고 `onUnregister` 가 놓는다 — 놓으면 엔진의 에미터도 지운다). */
        Subscription _sceneAudioSubscription;
    };
} // namespace sw
