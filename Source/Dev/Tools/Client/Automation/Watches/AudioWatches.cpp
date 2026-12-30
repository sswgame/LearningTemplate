/**
 * @file AudioWatches.cpp
 * @brief 오디오의 자동화 감시 값(리버브 세기 · 에미터 거리 · 인스턴스 · 언더런 · 클립 캐시)입니다.
 * @details 개발 도구(DevTools)가 짓는 파일이라 배포 엔진에는 없다. 공개 조회에 없는 값은 `PrivateField` 로 읽는다.
 */
#include "pch.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAudioWatchField{};
        template <>
        constexpr PrivateField<&SceneAudioSubsystem::_pAudioSubsystem> kAudioWatchField<struct SceneAudioOwner>{};
        template <>
        constexpr PrivateField<&SceneAudioSubsystem::_primaryListenerPosition> kAudioWatchField<struct PrimaryListenerPosition>{};
        template <>
        constexpr PrivateField<&AudioEngine::_retireOverflowCount> kAudioWatchField<struct RetireOverflowCount>{};

        struct AudioWatchesInternal
        {
            /** @brief 활성 씬 오디오의 오디오 엔진입니다. 씬이나 엔진이 없으면 nullptr 입니다. */
            [[nodiscard]] static const AudioEngine* findEngine( const GameObjectManager* pManager )
            {
                const SceneAudioSubsystem* const pAudio = ISceneSubsystem::findSceneSubsystem<SceneAudioSubsystem>( pManager );
                return pAudio != nullptr ? pAudio->findAudioEngine() : nullptr;
            }

            /** @brief 활성 씬 오디오가 쓰는 오디오 서비스입니다. 씬이나 서비스가 없으면 nullptr 입니다. */
            [[nodiscard]] static const AudioSubsystem* findService( const GameObjectManager* pManager )
            {
                const SceneAudioSubsystem* const pAudio = ISceneSubsystem::findSceneSubsystem<SceneAudioSubsystem>( pManager );
                return pAudio != nullptr ? kAudioWatchField<SceneAudioOwner>.read( *pAudio ) : nullptr;
            }

            /** @brief `Audio.InstanceCount` · `Audio.RenderedSeconds` 의 활동 수 — 오디오 스레드가 지금까지 렌더한 프레임 수입니다(게시가 멈추면 값도 멈춘다). */
            [[nodiscard]] static uint64 getAudioActivity( const GameObjectManager* pManager )
            {
                const AudioEngine* pEngine = findEngine( pManager );
                return pEngine != nullptr ? pEngine->getStats()._renderedFrameCount : 0u;
            }

            /** @brief 감시 값 `Audio.ClipCacheBytes` 입니다. 클립 캐시에 든 디코드 바이트의 합입니다(예산은 `EngineConfig::_audio._clipCacheMegabytes`). 활동 수도 이 값이다. */
            [[nodiscard]] static bool tryGetClipCacheBytes( const GameObjectManager* pManager, float64& outValue )
            {
                const AudioEngine* pEngine = findEngine( pManager );
                if ( pEngine == nullptr )
                    return false;
                outValue = static_cast<float64>( pEngine->getClipCache().getCachedBytes() );
                return true;
            }

            /** @brief 감시 값 `Audio.EmitterDistance` 입니다. 대상 에미터가 지난 프레임에 엔진에 넣은 소리 자리와 리스너 사이 거리(m)입니다 — 영역 앰비언트는 안에 서면 0 입니다. */
            [[nodiscard]] static bool tryGetEmitterDistance( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GameObject*            pTarget  = query.findTargetObject();
                const AudioEmitterComponent* pEmitter = pTarget != nullptr ? pTarget->getComponent<AudioEmitterComponent>() : nullptr;
                if ( pEmitter == nullptr || pEmitter->_lastAudioPosition.has_value() == false )
                {
                    outValue.setText( query.describeMissing( "audio emitter updated by the scene audio" ) );
                    return false;
                }
                const float3& listener = kAudioWatchField<PrimaryListenerPosition>.read( query._pManager->getSubsystem<SceneAudioSubsystem>() );
                outValue.setNumber( float3::getDistance( *pEmitter->_lastAudioPosition, listener ) );
                return true;
            }

            /** @brief 감시 값 `Audio.InstanceCount` 입니다. 오디오 엔진에 살아 있는 이벤트 인스턴스 수입니다. */
            [[nodiscard]] static bool tryGetInstanceCount( const GameObjectManager* pManager, float64& outValue )
            {
                const AudioEngine* pEngine = findEngine( pManager );
                if ( pEngine == nullptr )
                    return false;
                outValue = static_cast<float64>( pEngine->getStats()._instanceCount );
                return true;
            }

            /** @brief 감시 값 `Audio.OutputUnderruns` 입니다. 지금 스트림이 연 뒤 장치가 알린 언더런 수입니다(출력이 닫혀 있으면 0). */
            [[nodiscard]] static bool tryGetOutputUnderruns( const GameObjectManager* pManager, float64& outValue )
            {
                const AudioSubsystem* pService = findService( pManager );
                if ( pService == nullptr )
                    return false;
                outValue = static_cast<float64>( pService->getOutput().getUnderrunCount() );
                return true;
            }

            /** @brief 감시 값 `Audio.RenderedSeconds` 입니다. 오디오 스레드가 지금까지 렌더한 시간(초)입니다 — 멈춘 소리와 견줄 벽시계 쪽 시간이다. */
            [[nodiscard]] static bool tryGetRenderedSeconds( const GameObjectManager* pManager, float64& outValue )
            {
                const AudioEngine* pEngine = findEngine( pManager );
                if ( pEngine == nullptr )
                    return false;
                outValue = static_cast<float64>( pEngine->getStats()._renderedFrameCount ) / static_cast<float64>( AudioBlockView::kSampleRate );
                return true;
            }

            /** @brief 감시 값 `Audio.RetireOverflows` 입니다. 반납 큐가 차서 오디오 스레드가 직접 놓은 명령 수입니다. */
            [[nodiscard]] static bool tryGetRetireOverflows( const GameObjectManager* pManager, float64& outValue )
            {
                const AudioSubsystem* pService = findService( pManager );
                if ( pService == nullptr )
                    return false;
                outValue = static_cast<float64>( kAudioWatchField<RetireOverflowCount>.read( pService->getEngine() ).get() );
                return true;
            }

            /** @brief 감시 값 `Audio.ListenerCount` 입니다. 씬 오디오가 지난 프레임에 켠 리스너 수입니다(분할 화면은 뷰마다 하나). */
            [[nodiscard]] static bool tryGetListenerCount( const GameObjectManager* pManager, float64& outValue )
            {
                const SceneAudioSubsystem* const pAudio = ISceneSubsystem::findSceneSubsystem<SceneAudioSubsystem>( pManager );
                if ( pAudio == nullptr )
                    return false;
                outValue = static_cast<float64>( pAudio->getActiveListenerCount() );
                return true;
            }

            /** @brief 감시 값 `Audio.ReverbIntensity` 입니다. 리버브 존들이 스냅샷 `key` 에 건 세기입니다. */
            [[nodiscard]] static bool tryGetReverbIntensity( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SceneAudioSubsystem* const pAudio = query.findSceneSubsystem<SceneAudioSubsystem>();
                if ( pAudio == nullptr )
                    return false;
                outValue.setNumber( pAudio->getZoneIntensity( hashed_string{ query._key } ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( audioReverbIntensity, "Audio.ReverbIntensity", "Intensity the reverb zones put on the mix snapshot named key (0..1)", &AudioWatchesInternal::tryGetReverbIntensity, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( audioEmitterDistance, "Audio.EmitterDistance", "Distance from the listener to where the target emitter sounds (m); 0 inside an ambient volume", &AudioWatchesInternal::tryGetEmitterDistance, true,
                               false, Simulation );
    // 오디오 스레드가 명령을 옮겨야 값이 바뀐다 — 벽시계 시한으로 기다린다.
    SW_AUTOMATION_WALL_WATCH( audioInstanceCount, "Audio.InstanceCount", "Sound event instances alive in the audio engine", &AudioWatchesInternal::tryGetInstanceCount, &AudioWatchesInternal::getAudioActivity, Simulation );
    SW_AUTOMATION_WALL_WATCH( audioRenderedSeconds, "Audio.RenderedSeconds", "Seconds the audio engine rendered since it started, paused sounds included", &AudioWatchesInternal::tryGetRenderedSeconds, &AudioWatchesInternal::getAudioActivity, Simulation );
    // 장치 콜백의 할당 · 잠금은 감시 값이 아니라 단언이다(`AudioRenderThread::read` 의 실시간 구간).
    SW_AUTOMATION_WATCH( audioOutputUnderruns, "Audio.OutputUnderruns", "Underruns (xruns, glitches) the output device reported since the stream opened", &AudioWatchesInternal::tryGetOutputUnderruns, Simulation );
    SW_AUTOMATION_WATCH( audioListenerCount, "Audio.ListenerCount", "Listeners the scene audio turned on last frame (one per screen view without listener components)", &AudioWatchesInternal::tryGetListenerCount, Simulation );
    SW_AUTOMATION_WATCH( audioRetireOverflows, "Audio.RetireOverflows", "Commands whose shared objects the audio thread freed itself because the retire queue was full", &AudioWatchesInternal::tryGetRetireOverflows, Simulation );
    // 디코드 결과는 워커가 넣는다 — 같은 까닭으로 벽시계 시한이다.
    SW_AUTOMATION_WALL_WATCH( audioClipCacheBytes, "Audio.ClipCacheBytes", "Decoded bytes held by the audio clip cache", &AudioWatchesInternal::tryGetClipCacheBytes,
                              &AutomationWatchUtil::readValueAsActivity<&AudioWatchesInternal::tryGetClipCacheBytes>, Simulation );
} // namespace sw
