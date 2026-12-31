/**
 * @file FacialAnimationComponent.h
 * @brief 얼굴 애니메이션 — 표정 커브 · 립싱크 · 눈 깜빡임 · 시선(사카드)을 같은 오브젝트 유닛(`SkeletalMeshComponent`)의 모프 가중치 · 눈 본에 겁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Countdown.h"

#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Animation/Facial/VisemeTrack.h"
#include "Engine/Animation/Facial/WrinkleMap.h"
#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FacialRig;
    class LiveLinkFaceSource;
    class MaterialInstance;
    class Mesh;
    class SkeletalAnimatorComponent;
    class Skeleton;
    struct SpeechDecodeJob;

    /**
     * @class FacialAnimationComponent
     * @brief 얼굴 리그(`_facialRigPath`, `.facial.xml`)대로 얼굴을 움직입니다. 자기 onTick 이 아니라 유닛의 단계 일로 돕니다.
     * @details - 표정: `setExpressionWeight` 로 정한 값 + 같은 오브젝트 애니메이터의 같은 이름 커브(표정 커브 — 언리얼 MetaHuman 커브 · Live Link Face
     *            의 자리)를 더해, 리그의 타깃 가중치에 곱해 유닛의 모프 가중치에 더합니다(GPU 모프 풀이 스키닝 앞에 적용).
     *          - 립싱크: `speak( 음성 )` — 임포트가 만든 비즘 트랙(`<음성>.visemes.xml`)이 있으면 그 곡선을, 없으면 PCM 의 진폭을 런타임에 측정해서
     *            리그의 대체 비즘(립싱크 표의 `_fallbackViseme`)을 엽니다. 비즘 → 타깃은 리그 데이터입니다.
     *          - 깜빡임: 간격(최소 ~ 최대, 결정적 난수) · 길이로 눈꺼풀 타깃을 올렸다 내립니다.
     *          - 시선: `setLookAtTarget( 월드 위치 )` — 눈 본을 목표 쪽으로 돌립니다(최대 각으로 자름). 사카드는 간격마다 작은 각으로 튑니다.
     *          - 단계: 시간(타이머 · 말하기 시각, 워커) → 후처리(가중치 · 눈 본, 워커 — 기본 포즈 뒤라 애니메이터 커브가 이미 있다) → 게임 스레드(목표를 모델
     *            공간으로 옮겨 둔다 — 한 프레임 늦다).
     */
    REFLECT( Category = "Animation 3D", DisplayName = "Facial Animation Component", Tooltip = "Expression curves, lip sync, blink and gaze on the sibling skeletal mesh", Meta = "Icon=Animation" )
    class SW_API FacialAnimationComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit FacialAnimationComponent( GameObject& owner );
        ~FacialAnimationComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 바라보는 자리를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        void onPropertyChanged( PropertyName propertyName ) override;

        /** @brief 얼굴 리그 경로를 바꾸고 읽습니다. */
        void setFacialRigPath( string_view path );
        /** @brief 리그를 런타임에 정합니다(테스트 · 절차 생성). nullptr 이면 리그 없음(움직이지 않는다)입니다. */
        void setFacialRig( shared_ptr<const FacialRig> pRig );

        /** @brief 표정 가중치를 정합니다(리그에 없는 이름이면 false). 애니메이터의 같은 이름 커브와 더해집니다. */
        bool setExpressionWeight( const hashed_string& expressionName, float32 weight );
        /**
         * @brief 실시간 얼굴 입력을 걸고 그 구독을 돌려줍니다(빌림 — 건 쪽이 입력과 구독을 쥐고, 구독을 놓으면 떨어진다). 표정마다 같은 이름 채널의 값이 명시 가중치 · 애니메이터 커브에 더해진다.
         * @details 값은 게임 스레드에서 프레임마다 옮겨 둔다(`prepareAnimationFrame`) — 워커의 얼굴 단계는 입력을 직접 읽지 않는다.
         *          입력은 하나뿐이라 다시 걸면 교체한다. 교체된 옛 구독은 놓아도 새 입력을 떼지 않는다. nullptr 이면 빈 구독이다.
         */
        [[nodiscard]] Subscription registerLiveSource( const LiveLinkFaceSource* pSource );
        /** @brief 시선 목표(월드)를 정합니다. */
        void setLookAtTarget( const float3& worldPosition );
        /**
         * @brief 음성을 말합니다 — 비즘 트랙이 있으면 그것, 없으면 PCM 진폭으로 입을 엽니다. 오디오가 있으면 소리도 냅니다.
         * @details 트랙은 워커가 읽고 PCM 은 워커가 푼다. 그 동안 말하는 중이고, 끝난 프레임부터 지난 시간 자리에서 입이 움직인다. 둘 다 실패하면 그때 오류를 남기고 멈춘다.
         * @return 트랙이 없고 PCM 을 풀 수도 없으면(오디오 없는 구성 · 없는 에셋) false 입니다.
         */
        bool speak( const AssetID& assetID );
        /** @brief 비즘 트랙을 직접 말합니다(테스트 · 절차 생성 — 소리는 내지 않는다). */
        void speakTrack( const VisemeTrack& track );
        /** @brief 말하기를 멈춥니다. */
        void stopSpeaking();
        /** @brief 말하는 중이면 true 입니다(트랙 · 표본이 끝나거나 `stopSpeaking` 이면 false). */
        bool isSpeaking() const { return _bSpeaking == SW_TRUE; }

        /** @brief 저절로 깜빡일지입니다. */
        void setAutoBlink( bool bBlink ) { _bBlink = bBlink ? SW_TRUE : SW_FALSE; }
        /** @brief 시선에 사카드를 더할지입니다. */
        void setSaccades( bool bSaccades ) { _bSaccades = bSaccades ? SW_TRUE : SW_FALSE; }

        /**
         * @brief 주름 맵 매핑을 겁니다(캐릭터 몸 프로필이 준다). nullptr 이면 주름이 없다. 표정 이름이 리그에 없으면 오류를 남기고 그 출처는 0 이다.
         * @details 후처리 단계(워커)가 표정 가중치로 마스크 가중치를 구하고, 프레임 끝(게임 스레드)에 유닛의 머티리얼 인스턴스 매개변수(`WrinkleMap::kMaskAParameter` · `kMaskBParameter`)로 넣는다.
         */
        void setWrinkleMap( shared_ptr<const WrinkleMap> pMap );

    private:
        void prepareAnimationFrame( SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context );
        void finishAnimationFrame( SkeletalMeshComponent& skeletalMesh );
        void onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh );
        /** @brief 같은 오브젝트의 유닛에 붙습니다. */
        void linkToUnit();
        /** @brief 리그를 경로에서 다시 읽습니다. */
        void loadRig();
        /** @brief 음성 PCM 을 푸는 작업을 워커에 겁니다. 창구나 에셋이 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool startVoiceDecode( const AssetID& assetID );
        /** @brief 게임 스레드 — 비즘 트랙을 다 읽었으면 트랙 말하기로 바꿉니다. 읽지 못했으면 PCM 을 푼다. */
        void applyLoadedTrack();
        /** @brief 이 오브젝트가 속한 씬의 소리 창구입니다. 오디오를 짓지 않는 구성은 nullptr 입니다. */
        ISoundPlayer* findSoundPlayer() const;
        /** @brief 게임 스레드 — 워커가 다 푼 음성이 있으면 표본 말하기로 바꿉니다. */
        void applyDecodedVoice();
        /** @brief 말하는 트랙의 비즘 순서를 지금 리그의 비즘 번호로 잇습니다(`_listTrackToRigViseme`). 리그에 없는 비즘은 경고를 남깁니다. */
        void remapTrackVisemes();
        /** @brief 유닛의 메시 · 스켈레톤에 맞춰 타깃 번호 · 눈 본 번호를 다시 짓습니다(바뀌었을 때만). */
        void refreshBindings( const SkeletalMeshComponent& skeletalMesh );
        /** @brief 시간 단계 — 깜빡임 · 사카드 · 말하기 시각을 흘립니다. */
        void advanceTime( float32 deltaSeconds );
        /** @brief 같은 오브젝트의 애니메이터(표정 커브의 출처)입니다. 찾을 수 없으면 nullptr 입니다. */
        const SkeletalAnimatorComponent* findAnimator( const SkeletalMeshComponent* pSkeletalMesh ) const;
        /** @brief 표정 하나의 이번 프레임 가중치입니다(명시 + 실시간 입력 + 애니메이터 커브). */
        float32 computeExpressionWeight( size_t poseIndex, const SkeletalAnimatorComponent* pAnimator ) const;
        /**
         * @brief 이번 프레임 얼굴이 모프 가중치나 눈 본을 쓸지 반환합니다(시간 단계 뒤에 읽는다 — 깜빡임 정도 · 말하기 · 애니메이터 커브가 그 단계에서 정해진다).
         * @details 포즈 접근 선언(`getPoseAccess`)과 `applyFace` 가 같은 판정을 쓴다. 타깃 번호 표(`refreshBindings`)는 첫 후처리에서야 짓기 때문에
         *          리그 데이터만 본다 — 번호가 안 맞아 실제로는 아무것도 안 쓰는 경우도 쓴다고 센다(공유만 놓칠 뿐 쓰기를 놓치지는 않는다).
         */
        bool isDrivingFace() const;
        /** @brief 후처리 단계 — 모프 가중치 · 눈 본을 겁니다. 메시가 아직 없으면(읽는 중) 아무것도 하지 않습니다. */
        void applyFace( SkeletalMeshComponent& skeletalMesh );
        /** @brief 포즈 하나(표정 · 비즘)를 가중치만큼 유닛에 더합니다. */
        void addPose( SkeletalMeshComponent& skeletalMesh, const vector<optional<uint32>>& listTargetIndex, const FacialPose& pose, float32 weight ) const;
        /** @brief 눈 본을 목표 쪽으로 돌립니다. */
        void applyGaze( SkeletalMeshComponent& skeletalMesh );
        /** @brief 후처리 단계 — 표정 가중치로 주름 마스크 가중치를 구합니다(얼굴을 움직이지 않는 프레임은 0). */
        void computeWrinkles( const SkeletalAnimatorComponent* pAnimator, bool bDriving );
        /** @brief 프레임 끝(게임 스레드) — 주름 가중치를 유닛의 머티리얼 인스턴스에 넣습니다. */
        void applyWrinkles( SkeletalMeshComponent& skeletalMesh );
        /** @brief 지금 입력이 @p pSource 이면 뗍니다(입력 구독이 풀릴 때 — 교체된 옛 구독이면 할 일이 없다). */
        void unregisterLiveSource( const LiveLinkFaceSource* pSource );
        /** @brief 진폭 표본(모노 float)을 직접 말합니다(테스트 — 소리는 내지 않는다). */
        void speakSamples( vector<float32> listSample, uint32 sampleRate );
        // 유닛 단계 작업의 훅(`AnimationPhaseTaskTable`, `linkToUnit` 이 표를 짓는다). 단계 훅은 테스트가 직접 부르므로 공개한다.
        bool isAnimationActive() const;
        /** @brief 이번 프레임에 모프 가중치나 눈 본을 쓸 일이 있을 때(`isDrivingFace`)만 포즈를 쓴다. 표정 · 말하기 · 깜빡임 · 시선이 모두 쉬는 얼굴은 읽기만 한다. */
        AnimationPoseAccess getPoseAccess() const;
        FUNCTION( TestCallable )
        const string& getFacialRigPath() const { return _facialRigPath.path(); }
        /** @brief 쥔 리그입니다. 없으면 빈 리그(표정 · 비즘 · 깜빡임 · 시선 없음)입니다. */
        FUNCTION( TestCallable )
        const FacialRig& getFacialRig() const;
        FUNCTION( TestCallable )
        void runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context );

    private:
        PROPERTY( Category = "Facial", DisplayName = "Facial Rig", Tooltip = "Facial rig (.facial.xml): expressions, visemes, blink, gaze" )
        AssetRef<FacialRig> _facialRigPath;

        SharedAssetRef<FacialRig>       _pRig;     ///< 쥔 얼굴 리그(경로로 받았으면 공유 캐시의 한 벌). 없으면 nullptr
        SharedAssetRef<LipSyncSettings> _pLipSync; ///< 쥔 립싱크 표(공유 캐시의 한 벌). 받지 못했으면 nullptr — 진폭 립싱크를 하지 않는다
        PROPERTY( NoSave )
        shared_ptr<SpeechDecodeJob> _pVoiceDecode; ///< 푸는 중인 음성. 없으면 nullptr
        PROPERTY( NoSave )
        SharedAssetHandle<VisemeTrack> _trackLoad; ///< 읽는 중인 비즘 트랙. 없으면 빈 핸들
        PROPERTY( NoSave )
        AssetID _speechAssetID; ///< `_trackLoad` 의 음성 — 트랙을 읽지 못하면 이 소리의 PCM 을 푼다
        PROPERTY( NoSave )
        VisemeTrack _speechTrack;
        PROPERTY( NoSave )
        vector<float32> _listSpeechSample; ///< 트랙이 없을 때의 진폭 립싱크 표본(모노)
        PROPERTY( NoSave )
        vector<float32> _listExpressionWeight; ///< 리그 표정 순서의 명시 가중치
        PROPERTY( NoSave )
        vector<float32> _listLiveWeight; ///< 리그 표정 순서의 실시간 입력 값(게임 스레드가 프레임마다 옮겨 둔다, 입력이 없으면 0)
        PROPERTY( NoSave )
        vector<optional<uint32>> _listLiveInput; ///< 리그 표정 순서 → 실시간 입력 번호(입력이 안 내는 표정은 없음). 리그 · 입력 · 입력의 세대가 바뀔 때만 다시 짓는다
        PROPERTY( NoSave )
        uint32                                         _liveInputGeneration;          ///< `_listLiveInput` 을 지을 때의 `LiveLinkFaceSource::getGeneration`
        const LiveLinkFaceSource*                      _pLiveSource;                  ///< 실시간 얼굴 입력(빌림, `registerLiveSource`)
        Subscription::Target<const LiveLinkFaceSource> _liveSourceSubscriptionTarget; ///< `_pLiveSource` 의 등록 구독을 내준다(풀리면 `unregisterLiveSource`). 리플렉션 클래스라 기반을 더하지 않고 멤버로 둔다
        PROPERTY( NoSave )
        vector<vector<optional<uint32>>> _listExpressionTarget; ///< 표정마다 타깃 → 메시 타깃 번호(메시에 없으면 없음)
        PROPERTY( NoSave )
        vector<vector<optional<uint32>>> _listVisemeTarget; ///< 비즘마다 타깃 → 메시 타깃 번호(메시에 없으면 없음)
        PROPERTY( NoSave )
        vector<optional<uint32>> _listBlinkTarget; ///< 깜빡임 타깃 → 메시 타깃 번호(메시에 없으면 없음)
        PROPERTY( NoSave )
        vector<uint32> _listEyeBone; ///< 눈 본 번호(스켈레톤에 있는 것만)
        PROPERTY( NoSave )
        vector<optional<uint32>> _listTrackToRigViseme; ///< 립싱크 비즘 순서 → 리그 비즘 번호(리그에 없으면 없음)
        PROPERTY( NoSave )
        vector<float32>              _listScratchVisemeWeight;
        shared_ptr<const WrinkleMap> _pWrinkleMap; ///< 주름 매핑(몸 프로필이 준다). 없으면 nullptr
        PROPERTY( NoSave )
        vector<hashed_string> _listScratchExpressionName; ///< 주름 계산의 표정 이름(리그 표정 순서)
        PROPERTY( NoSave )
        vector<float32> _listScratchExpressionWeight; ///< 주름 계산의 표정 가중치
        PROPERTY( NoSave )
        WrinkleWeights _wrinkleWeights; ///< 이번 프레임 주름 마스크 가중치(워커가 쓰고 프레임 끝에 게임 스레드가 넣는다)
        PROPERTY( NoSave )
        WrinkleWeights             _pushedWrinkleWeights;  ///< 마지막으로 머티리얼에 넣은 값(같은 인스턴스에 같은 값이면 다시 넣지 않는다)
        weak_ptr<MaterialInstance> _pushedWrinkleInstance; ///< 그 값을 넣은 인스턴스 — 외형이 인스턴스를 갈면 새 것에 다시 넣는다
        PROPERTY( NoSave )
        TComponentHandle<SkeletalAnimatorComponent> _animator;        ///< 같은 오브젝트의 애니메이터(표정 커브 — 게임 스레드가 프레임마다 찾아 둔다)
        AnimationPhaseTaskLink                      _phaseTaskLink;   ///< 같은 오브젝트의 유닛에 건 단계 작업
        IdentityToken                               _boundMeshID;     ///< 번호를 지은 메시의 내용 토큰(`Mesh::getContentID`, 메시가 없으면 빈 토큰)
        IdentityToken                               _boundSkeletonID; ///< 번호를 지은 스켈레톤의 내용 토큰(`Skeleton::getContentID`)
        PROPERTY( NoSave )
        float3 _lookAtWorld;
        PROPERTY( NoSave )
        float3 _lookAtModel; ///< 게임 스레드가 옮겨 둔 모델 공간 목표
        PROPERTY( NoSave )
        float2 _saccadeOffset;
        PROPERTY( NoSave )
        float32 _speechTime;
        PROPERTY( NoSave )
        uint32 _speechSampleRate;
        PROPERTY( NoSave )
        SoundPlayingID _voicePlayingID; ///< `speak` 가 낸 음성의 재생 번호
        PROPERTY( NoSave )
        Countdown _blinkTimer; ///< 다음 깜빡임까지 남은 시간
        PROPERTY( NoSave )
        float32 _blinkElapsed; ///< 깜빡이는 중 지난 시간(음수 = 깜빡이지 않음)
        PROPERTY( NoSave )
        float32 _blinkAmount;
        PROPERTY( NoSave )
        Countdown _saccadeTimer; ///< 다음 사카드까지 남은 시간
        PROPERTY( NoSave )
        DeterministicRandom32 _random; ///< 깜빡임 · 사카드 박자(씨앗은 주인의 이름)
        PROPERTY( Category = "Facial", DisplayName = "Blink", Tooltip = "Blink automatically with the rig's interval and duration" )
        uint8 _bBlink : 1;
        PROPERTY( Category = "Facial", DisplayName = "Saccades", Tooltip = "Add small random eye jumps while looking at a target" )
        uint8 _bSaccades : 1;
        PROPERTY( NoSave )
        uint8 _bLookAt : 1;
        PROPERTY( NoSave )
        uint8 _bLookAtModelReady : 1;
        PROPERTY( NoSave, ReadOnly, Watch = "Facial.Speaking", Tooltip = "1 while the target object's face speaks" )
        uint8 _bSpeaking : 1; ///< 말하는 중이다(트랙 · 표본 끝까지)
        PROPERTY( NoSave )
        uint8 _bLipSyncSettingsReady : 1;
        PROPERTY( NoSave )
        uint8                  _bLiveInputReady : 1; ///< `_listLiveInput` 이 지금 리그 · 입력에 맞는지(리그 · 입력이 바뀌면 내린다)
        [[maybe_unused]] uint8 _reserved        : 1;
    };
} // namespace sw
