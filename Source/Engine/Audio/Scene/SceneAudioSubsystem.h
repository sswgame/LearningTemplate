/**
 * @file SceneAudioSubsystem.h
 * @brief 씬 하나의 오디오 묶기 — 리스너(리스너 컴포넌트, 없으면 게임 카메라) · 에미터 자리와 속도 · 레이캐스트 가림 · 리버브 존 세기를 프레임마다 엔진에 넣습니다.
 * @details 씬 서브시스템(`ISceneSubsystem`)입니다. 이 .cpp 의 `SW_SCENE_SUBSYSTEM` 줄로 매니저마다 하나 생깁니다(`manager.getSubsystem<sw::SceneAudioSubsystem>()`).
 *          프레임 진행은 활성 게임 카메라가 필요해 프레임 단계 목록 밖에서 합니다 — 활성 씬의 틱이 끝난 뒤 `Scene::update` 이 게임 스레드에서
 *          카메라 · 물리 씬을 받는 `update` 를 한 번 부르고, 단계 목록이 부르는 `update( deltaTime )` 은 아무것도 하지 않습니다.
 *          오디오 컴포넌트는 틱하지 않고 여기에 등록합니다. 엔진은 생성자로 받은 오디오 서비스의 것이고, 테스트는 `setAudioEngine` 으로 바꿉니다.
 *
 *          2D 게임: 리스너 컴포넌트가 없고 게임 카메라가 직교면 리스너를 `Screen2D`(화면 평면 팬, 반폭 = 직교 높이 × 16/9 ÷ 2)로 둡니다.
 *          가림: 3D 물리 씬이 있으면 `PhysicsAudioOcclusionQuery`(레이 셋)로, 없고 2D 물리 씬이 있으면 같은 질의의 2D 씬(월드 XY)로,
 *          프레임마다 에미터 `AudioConfig::_occlusionChecksPerFrame` 개씩 돌아가며 측정합니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/Physics/IPhysicsQueryScene.h"

namespace sw
{
    class AudioEmitterComponent;
    class AudioEngine;
    class AudioListenerComponent;
    class AudioReverbZoneComponent;
    class CameraComponent;
    class GameObjectManager;
    class IAudioOcclusionQuery;
    class AudioSubsystem;

    /** @class SceneAudioSubsystem @brief 씬 하나의 오디오 묶기입니다. 파일 머리말 참고. */
    class SW_API SceneAudioSubsystem final : public ISceneSubsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(씬 범위의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName = "SceneAudioSubsystem";

        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        const utf8*                              getSubsystemName() const override { return kSubsystemName; }

        /**
         * @brief 매니저 @p manager 의 서비스 묶음에 든 오디오 서비스로 소리를 낼 씬 오디오를 둡니다(소유하지 않음).
         * @details 오디오 서비스가 없으면(nullptr) `setAudioEngine` 으로 정한 엔진이 없는 한 아무것도 넣지 않습니다.
         */
        explicit SceneAudioSubsystem( GameObjectManager& manager );
        ~SceneAudioSubsystem() override;

        SceneAudioSubsystem( const SceneAudioSubsystem& )            = delete;
        SceneAudioSubsystem& operator=( const SceneAudioSubsystem& ) = delete;

        /**
         * @brief 프레임 하나를 넣습니다 — 리스너 · 에미터 자리와 속도 · 가림 · 리버브 존 세기.
         * @param pCamera 리스너 컴포넌트가 없을 때 리스너가 되는 게임 카메라입니다(nullptr 이면 리스너 0 을 끕니다).
         * @param pScene3D 가림 레이캐스트를 쏠 3D 물리 씬입니다.
         * @param pScene2D 3D 물리 씬이 없을 때 가림 레이캐스트를 쏠 2D 물리 씬입니다(월드 XY 평면). 둘 다 nullptr 이면 가림을 측정하지 않습니다 — 0 으로 둡니다.
         */
        void update( float32 deltaSeconds, const CameraComponent* pCamera, const IPhysicsQueryScene3D* pScene3D, const IPhysicsQueryScene2D* pScene2D = nullptr );
        /**
         * @brief 단계 목록이 부르는 진행입니다(`FlushEnd` — 틱이 옮긴 자리로). 카메라는 매니저의 이번 프레임 게임 카메라(`getFrameCamera`),
         *        가림은 같은 씬의 물리 서비스로 잰다. 미리보기 정책이 끈 씬은 넣지 않는다.
         */
        void update( float32 deltaTime ) override;
        /** @brief 미리보기 정책의 오디오 켜기(`ScenePreviewPolicy::_bAudio`)를 따릅니다 — 미리보기 창이 게임의 소리를 흔들지 않게. */
        void applyPreviewPolicy( const ScenePreviewPolicy& policy ) override;
        /** @brief 씬을 비울 때 부릅니다. 엔진에 걸어 둔 것(리스너 칸 · 리버브 존 스냅샷)을 내립니다. 등록은 컴포넌트가 스스로 푼다. */
        void onSceneCleared() override;
        /** @brief 리스너의 지난 자리와 엔진이 든 자리(리스너 · 에미터 — 끝까지 나는 한 번짜리 소리 포함)를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 쓸 엔진을 정합니다(테스트). nullptr 이면 생성자로 받은 오디오 서비스의 엔진입니다. */
        void setAudioEngine( AudioEngine* pEngine ) { _pEngineOverride = pEngine; }
        /** @brief 쓸 엔진입니다. 받은 서비스가 없거나 오디오가 내려가 있으면 nullptr 입니다. */
        AudioEngine* findAudioEngine() const;
        /** @brief 생성자로 받은 오디오 서비스입니다(빌림). 없으면 nullptr 입니다. 씬 안의 코드(애니메이션 알림)가 소리를 낼 때 씁니다. */
        AudioSubsystem* findAudioSubsystem() const { return _pAudioSubsystem; }
        /** @brief 가림 질의를 바꿉니다(테스트 · 게임의 다른 기하). nullptr 이면 물리 씬의 레이캐스트입니다. */
        void setOcclusionQuery( const IAudioOcclusionQuery* pQuery ) { _pOcclusionOverride = pQuery; }
        /** @brief 마지막 프레임의 첫 리스너 자리입니다(앰비언트 가장 가까운 점 · 리버브 존 판정). */
        const float3& getPrimaryListenerPosition() const { return _primaryListenerPosition; }
        /** @brief 지난 프레임에 리버브 존들이 스냅샷 @p snapshot 에 건 세기(0..1)입니다. 거는 존이 없으면 0 입니다. */
        float32 findZoneIntensity( const hashed_string& snapshot ) const;

        // 세 등록은 구독을 돌려준다. 구독이 사라지면 뺀다. 거절(nullptr · 이미 올라 있음)이면 빈 구독이다.
        /** @brief 리스너 컴포넌트를 올립니다. */
        [[nodiscard]] Subscription addListener( AudioListenerComponent* pListener );
        /** @brief 에미터 컴포넌트를 올립니다. 뺄 때 엔진에서 에미터를 지운다 — 소리는 마지막 자리에서 끝까지 간다. */
        [[nodiscard]] Subscription addEmitter( AudioEmitterComponent* pEmitter );
        /** @brief 리버브 존을 올립니다. */
        [[nodiscard]] Subscription addReverbZone( AudioReverbZoneComponent* pZone );

    private:
        /**
         * @brief 이 씬이 엔진에 걸어 둔 리스너 칸을 끄고 리버브 존 스냅샷을 0 으로 내립니다.
         * @details 엔진은 프로세스에 하나라 씬보다 오래 산다 — 내리지 않으면 동굴을 떠난 다음 씬에도 동굴 리버브가 남고, 화면 분할 리스너 칸이 옛 자리에 남아 소리가 그 자리에서도 들린다.
         */
        void releaseEngineState();

        /** @brief 스냅샷 하나에 지난 프레임에 넣은 세기입니다. */
        struct ZoneValue
        {
            hashed_string _snapshot{};
            float32       _intensity{ 0.0f };
        };

        /** @brief 에미터 하나의 이번 프레임 소리 자리 · 속도입니다(`updateEmitters` 의 병렬 본문이 자기 칸에 쓴다). */
        struct EmitterMotion
        {
            float3 _position{};
            float3 _velocity{};
        };

        // 등록 구독이 풀렸습니다 — 목록마다 해제 함수 하나. 주소로만 찾고 역참조하지 않는다(컴포넌트가 소멸 중에 놓는다).
        /** @brief 리스너를 뺍니다. */
        void releaseListener( AudioListenerComponent* pListener );
        /** @brief 에미터를 빼고, 빠졌으면 잠금 밖에서 엔진의 에미터를 지웁니다. */
        void releaseEmitter( AudioEmitterComponent* pEmitter );
        /** @brief 리버브 존을 뺍니다. */
        void releaseReverbZone( AudioReverbZoneComponent* pZone );

        // `update` 의 단계들 — 잠금을 잡은 채로 부른다.
        /** @brief 리스너 — 리스너 컴포넌트가 있으면 그것들, 없으면 게임 카메라(직교면 2D 화면 팬). 지난 프레임에 켰는데 이번에 없는 칸은 끈다. */
        void updateListeners( AudioEngine& audioEngine, float32 deltaSeconds, const CameraComponent* pCamera ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 쓸 수 있는 에미터를 사본 목록(`_listEmitterSnapshot`)에 모읍니다 — 자리 진행과 가림 측정이 잠금 밖에서 이 사본을 돈다. */
        void collectEmitters() SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 사본의 에미터 자리 · 속도를 구해(워커로 나눈다) 엔진에 넣습니다. @p bListenerMoved 가 거짓이고 에미터 트랜스폼이 그대로면 자리를 다시 구하지 않습니다.
         * @details 잠금 밖에서 부른다 — 병렬 합류를 기다리며 돕는 태스크가 등록으로 같은 잠금을 잡을 수 있다.
         */
        void updateEmitters( AudioEngine& audioEngine, float32 deltaSeconds, bool bListenerMoved );
        /** @brief 가림 — 프레임마다 몇 개씩 돌아가며 측정한다(엔진이 부드럽게 따라간다). */
        void updateOcclusion( AudioEngine& audioEngine, const IPhysicsQueryScene3D* pScene3D, const IPhysicsQueryScene2D* pScene2D );
        /** @brief 리버브 존 — 스냅샷마다 가장 큰 세기를 프레임마다 넣고, 이번에 거는 존이 없는 스냅샷은 0 으로 내린다. */
        void updateReverbZones( AudioEngine& audioEngine ) SW_REQUIRES_LOCK( _mutex );

    private:
        RegistrationList<AudioListenerComponent> _listener SW_GUARDED_BY( _mutex );  /**< 리스너 컴포넌트입니다(구독으로 올린다). 화면 분할 칸마다 하나라 많아야 한 자릿수이므로 선형 등록 목록으로 충분하다. */
        unordered_set<AudioEmitterComponent*> _emitter     SW_GUARDED_BY( _mutex );  /**< 에미터 컴포넌트입니다. 수가 많고 씬 중에 자주 오르내려 넣기 · 빼기가 O(1) 이다(순회 순서는 보존되지 않는다 — 가림 측정이 도는 순서만 달라진다). */
        RegistrationList<AudioReverbZoneComponent> _zone   SW_GUARDED_BY( _mutex );  /**< 리버브 존입니다(구독으로 올린다). 레벨 디자이너가 방 · 구역마다 손으로 놓아 많아야 수십 개이고 씬 중에 오르내리지 않으므로 선형 등록 목록으로 충분하다(수천 개로 자라면 `unordered_set`). */
        vector<AudioEmitterComponent*>                     _listEmitterSnapshot;     /**< 프레임마다 잠금 밖에서 도는 에미터 사본입니다. */
        vector<EmitterMotion>                              _listEmitterMotion;       /**< 사본과 같은 순서의 이번 프레임 자리 · 속도(재사용)입니다. 워커는 자기 칸에만 쓴다. */
        vector<ZoneValue> _listZoneValue                   SW_GUARDED_BY( _mutex );  /**< 지난 프레임의 스냅샷 세기입니다. */
        vector<ZoneValue>                                  _listZoneCurrent;         /**< 이번 프레임의 스냅샷 세기(작업 목록)입니다. */
        GameObjectManager&                                 _manager;                 /**< 이 서비스를 가진 씬의 매니저입니다(카메라 · 물리 서비스를 찾는다). */
        AudioSubsystem*                                    _pAudioSubsystem;         /**< 생성자로 받은 오디오 서비스(빌림)입니다. */
        AudioEngine*                                       _pEngineOverride;         /**< 테스트가 정한 엔진입니다. */
        const IAudioOcclusionQuery*                        _pOcclusionOverride;      /**< 바꾼 가림 질의입니다. */
        float3                                             _primaryListenerPosition; /**< 첫 리스너 자리입니다. */
        optional<float3>                                   _lastCameraPosition;      /**< 카메라 리스너의 지난 자리입니다(속도). 카메라 리스너를 쓴 적이 없거나 비웠으면 비어 있습니다. */
        mutable mutex                                      _mutex;                   /**< 등록 목록을 지킵니다(비동기 씬 로드는 워커에서 등록한다). */
        uint32                                             _occlusionChecksPerFrame; /**< 한 프레임에 가림을 측정하는 에미터 수입니다(`EngineConfig::_audio`). 0 이면 엔진 설정 없는 씬이라 측정하지 않습니다. */
        uint32                                             _occlusionCursor;         /**< 가림을 측정할 다음 에미터 자리입니다. */
        uint32                                             _activeListenerMask;      /**< 지난 프레임에 켠 리스너 칸입니다. */
        uint8                                              _bUpdateEnabled : 1;      /**< 미리보기 정책이 끄면 false 입니다(`applyPreviewPolicy`). */
        /** @brief 에미터 등록의 구독입니다(에미터는 O(1) 목록이라 `RegistrationList::addSubscribed` 가 아니다). 풀리면 `releaseEmitter` 가 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        ItemSubscriptionList<AudioEmitterComponent> _emitterSubscriptions{ SW_DELEGATE_METHOD( ItemSubscriptionList<AudioEmitterComponent>::ReleaseFunction, &SceneAudioSubsystem::releaseEmitter, this ) };
    };
} // namespace sw
