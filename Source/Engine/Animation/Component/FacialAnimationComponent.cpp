#include "pch.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"

#include "Core/Base/atomic.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Animation/Facial/LiveLinkFaceLayout.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Audio/Interface/IMonoAudioDecoder.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

namespace sw
{
    /** @brief 워커가 푸는 음성 하나입니다. 컴포넌트와 작업이 함께 쥐어, 컴포넌트가 먼저 사라지거나 다른 말을 시작해도 작업은 제 칸에만 쓴다. */
    struct SpeechDecodeJob
    {
        AssetID         _assetID{};
        vector<float32> _listSample{};
        uint32          _sampleRate{ 0 };
        bool            _bDecoded{ false };
        atomic<bool>    _bDone{ false }; ///< 워커가 위 칸을 다 쓴 뒤 올린다(release / acquire)
    };

    namespace
    {
        struct FacialAnimationComponentInternal
        {
            /** @brief 이름들을 그리는 메시의 타깃 번호로 바꿉니다(없으면 없음 — 검증 `FacialRig::validate` 가 이미 알렸고 적용이 건너뛴다). */
            static void mapTargets( const SkeletalMeshComponent& skeletalMesh, const vector<FacialPose>& listPose, vector<vector<optional<uint32>>>& outListPoseIndex )
            {
                outListPoseIndex.resize( listPose.size() );
                for ( size_t poseIndex = 0; poseIndex < listPose.size(); ++poseIndex )
                {
                    vector<optional<uint32>>& listIndex = outListPoseIndex[poseIndex];
                    listIndex.clear();
                    for ( const FacialTargetWeight& target : listPose[poseIndex]._listTarget )
                    {
                        listIndex.push_back( skeletalMesh.findMorphTargetIndex( target._target ) );
                    }
                }
            }

            /** @brief 0 ~ 1 사이 @p random 으로 고른 [min, max] 의 길이입니다. */
            static Duration pickBetween( Duration minValue, Duration maxValue, float32 random ) { return minValue + Duration::fromSeconds( ( maxValue - minValue ).toSeconds() * random ); }

            /** @brief 깜빡임 정도입니다 — 길이의 앞 절반에 감고 뒤 절반에 뜬다. */
            static float32 computeBlinkAmount( float32 elapsed, Duration duration )
            {
                const float32 length              = duration.toSecondsFloat32(); // 경과 누적기가 float 라 초로 견준다
                const bool    bOutsideBlinkWindow = elapsed < 0.0f || length <= 0.0f || elapsed >= length;
                if ( bOutsideBlinkWindow )
                    return 0.0f;
                return 1.0f - MathUtil::abs( 2.0f * elapsed / length - 1.0f );
            }
        };
    } // namespace

    bool FacialAnimationComponent::isAnimationActive() const
    {
        const FacialRig& rig = getFacialRig();
        return rig.getExpressions().empty() == false || rig.getVisemes().empty() == false || rig.getBlink()._listTarget.empty() == false ||
               rig.getGaze()._listEyeBone.empty() == false;
    }

    AnimationPoseAccess FacialAnimationComponent::getPoseAccess() const
    {
        return isDrivingFace() ? AnimationPoseAccess::Writes : AnimationPoseAccess::ReadsOnly;
    }

    void FacialAnimationComponent::prepareAnimationFrame( SkeletalMeshComponent& /*skeletalMesh*/, const AnimationFrameContext& /*context*/ )
    {
        // 실시간 입력은 게임 스레드에서 표정 순서대로 옮겨 둔다 — 워커의 얼굴 단계는 이 값만 읽는다.
        const vector<FacialPose>& listExpression = getFacialRig().getExpressions();
        _listLiveWeight.assign( listExpression.size(), 0.0f );
        applyLoadedTrack();
        applyDecodedVoice();
        if ( _pLiveSource == nullptr )
            return;
        // 표정 이름 → 입력 번호 표는 리그 · 입력 · 입력 세대가 바뀔 때만 다시 짓는다 — 프레임마다는 번호로 값만 읽는다.
        if ( _bLiveInputReady == SW_FALSE || _liveInputGeneration != _pLiveSource->getGeneration() )
        {
            _listLiveInput.clear();
            for ( const FacialPose& pose : listExpression )
            {
                _listLiveInput.push_back( _pLiveSource->findInputIndex( pose._name ) );
            }
            _liveInputGeneration = _pLiveSource->getGeneration();
            _bLiveInputReady     = SW_TRUE;
        }
        if ( _pLiveSource->hasFrame() == false )
            return;
        for ( size_t poseIndex = 0; poseIndex < listExpression.size(); ++poseIndex )
        {
            if ( _listLiveInput[poseIndex].has_value() )
                _listLiveWeight[poseIndex] = _pLiveSource->getInputValue( *_listLiveInput[poseIndex] );
        }
    }

    void FacialAnimationComponent::runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context )
    {
        if ( phase == AnimationPhase::Time )
            advanceTime( context._deltaSeconds );
        else if ( phase == AnimationPhase::PostProcess )
            applyFace( skeletalMesh );
    }

    void FacialAnimationComponent::finishAnimationFrame( SkeletalMeshComponent& skeletalMesh )
    {
        // 시선 목표를 모델 공간으로 옮겨 둔다(게임 스레드 — 트랜스폼을 읽는다). 다음 프레임의 후처리가 쓴다.
        if ( _bLookAt == SW_TRUE )
        {
            _lookAtModel       = float3::transform( _lookAtWorld, skeletalMesh.getWorldMatrix().inverseAffine() );
            _bLookAtModelReady = SW_TRUE;
        }
        // 같은 오브젝트의 애니메이터(표정 커브)를 다시 찾는다 — 컴포넌트가 붙고 떨어질 수 있다.
        SkeletalAnimatorComponent* pAnimator = skeletalMesh.getOwner().getComponent<SkeletalAnimatorComponent>();
        _animator                            = TComponentHandle<SkeletalAnimatorComponent>{ pAnimator };
        applyWrinkles( skeletalMesh );
    }

    void FacialAnimationComponent::onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh )
    {
        _phaseTaskLink.onMeshDetached( skeletalMesh );
    }

    FacialAnimationComponent::FacialAnimationComponent( GameObject& owner )
        : Component{ owner }
        , _pRig{}
        , _pLipSync{}
        , _pVoiceDecode{}
        , _trackLoad{}
        , _speechAssetID{}
        , _speechTrack{}
        , _listSpeechSample{}
        , _listExpressionWeight{}
        , _listLiveWeight{}
        , _listLiveInput{}
        , _liveInputGeneration{ 0 }
        , _pLiveSource{ nullptr }
        , _liveSourceSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<const LiveLinkFaceSource>::ReleaseFunction, &FacialAnimationComponent::unregisterLiveSource, this ) }
        , _listExpressionTarget{}
        , _listVisemeTarget{}
        , _listBlinkTarget{}
        , _listEyeBone{}
        , _listTrackToRigViseme{}
        , _listScratchVisemeWeight{}
        , _pWrinkleMap{}
        , _listScratchExpressionName{}
        , _listScratchExpressionWeight{}
        , _wrinkleWeights{}
        , _pushedWrinkleWeights{}
        , _pushedWrinkleInstance{}
        , _animator{}
        , _phaseTaskLink{}
        , _boundMeshID{}
        , _boundSkeletonID{}
        , _lookAtWorld{}
        , _lookAtModel{}
        , _saccadeOffset{}
        , _speechTime{ 0.0f }
        , _speechSampleRate{ 0 }
        , _voicePlayingID{}
        , _blinkTimer{ Duration::fromSeconds( 1 ) }
        , _blinkElapsed{ -1.0f }
        , _blinkAmount{ 0.0f }
        , _saccadeTimer{}
        , _random{}
        , _bBlink{ SW_TRUE }
        , _bSaccades{ SW_TRUE }
        , _bLookAt{ SW_FALSE }
        , _bLookAtModelReady{ SW_FALSE }
        , _bSpeaking{ SW_FALSE }
        , _bLipSyncSettingsReady{ SW_FALSE }
        , _bLiveInputReady{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    FacialAnimationComponent::~FacialAnimationComponent()
    {
        _phaseTaskLink.unlink();
    }

    void FacialAnimationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 깜빡임 · 사카드가 캐릭터마다 다른 박자로 돌게 씨앗을 주인의 이름으로 정한다 — 이름은 씬 안에서 겹치지 않고 씬이 정한다. 컴포넌트 id 는 앞서 돈 씬이 몇 개를 만들었는지에 달렸다.
        const string_view name = getOwnerName().view();
        _random.setSeed( Hash::compute<HashAlgorithm::FNV1a32>( name.data(), name.size(), TextCase::Exact ) | 1u ); // `| 1` — 0 이 아닌 씨앗
        // 경로로 이미 읽었으면(`setFacialRigPath` · `setFacialRig`) 그대로 둔다 — 시작 전에 정한 표정 · 말하기를 지우지 않게.
        if ( isAnimationActive() == false )
            loadRig();
        linkToUnit();
        _blinkTimer.start( FacialAnimationComponentInternal::pickBetween( getFacialRig().getBlink()._minInterval, getFacialRig().getBlink()._maxInterval, _random.nextFloat() ) );
    }

    void FacialAnimationComponent::onEndPlay()
    {
        stopSpeaking(); // 얼굴이 사라진 뒤에는 음성을 멈출 길이 없다
        _phaseTaskLink.unlink();
        Component::onEndPlay();
    }

    void FacialAnimationComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( FacialAnimationComponent, _facialRigPath ) )
            loadRig();
    }

    void FacialAnimationComponent::setFacialRigPath( string_view path )
    {
        _facialRigPath = string( path );
        loadRig();
    }

    const FacialRig& FacialAnimationComponent::getFacialRig() const
    {
        // 리그가 없는 상태는 빈 리그로 읽는다 — 값을 지어내는 대체가 아니라 "움직일 것 없음" 이다(모든 목록이 빈다).
        static const FacialRig s_noRig{};
        return _pRig != nullptr ? *_pRig : s_noRig;
    }

    void FacialAnimationComponent::setFacialRig( shared_ptr<const FacialRig> pRig )
    {
        _pRig = SharedAssetRef<FacialRig>{ std::move( pRig ) };
        _listExpressionWeight.assign( getFacialRig().getExpressions().size(), 0.0f );
        _boundMeshID.reset();
        _boundSkeletonID.reset();
        _bLiveInputReady = SW_FALSE;
        // 말하는 중인 트랙의 비즘 번호를 새 리그로 다시 잇는다.
        remapTrackVisemes();
        linkToUnit();
    }

    void FacialAnimationComponent::loadRig()
    {
        // 리그는 공유 캐시의 한 벌이다 — 다시 읽기 뒤 핫 리로드가 이 칸을 알리면 새 객체를 다시 받고 번호를 다시 짓는다.
        shared_ptr<const FacialRig> pRig = _facialRigPath.load().snapshot();
        if ( _facialRigPath.empty() == false && pRig == nullptr )
            SW_LOG_ERROR_ID( "FacialAnimation.FacialRigCouldNot", "Facial rig '%#' could not be loaded", getFacialRigPath().c_str() );
        setFacialRig( std::move( pRig ) );
    }

    void FacialAnimationComponent::linkToUnit()
    {
        SkeletalMeshComponent*     pSkeletalMesh = getOwner().getComponent<SkeletalMeshComponent>();
        SkeletalAnimatorComponent* pAnimator     = getOwner().getComponent<SkeletalAnimatorComponent>();
        // 표정 커브를 낼 애니메이터 — 첫 평가부터 읽게 지금 찾는다(뒤에 붙으면 게임 스레드 마무리가 찾는다).
        _animator = TComponentHandle<SkeletalAnimatorComponent>{ pAnimator };
        static constexpr AnimationPhaseTaskTable kPhaseTask =
            AnimationPhaseTaskTable::make<&FacialAnimationComponent::isAnimationActive, &FacialAnimationComponent::getPoseAccess, &FacialAnimationComponent::runAnimationPhase>()
                .with<&AnimationPhaseTaskTable::_prepare, &FacialAnimationComponent::prepareAnimationFrame>()
                .with<&AnimationPhaseTaskTable::_finish, &FacialAnimationComponent::finishAnimationFrame>()
                .with<&AnimationPhaseTaskTable::_meshDetached, &FacialAnimationComponent::onAnimationMeshDetached>();
        const bool bLostMesh = _phaseTaskLink.link( pSkeletalMesh, kPhaseTask, *this ) && pSkeletalMesh == nullptr;
        if ( bLostMesh )
            SW_LOG_WARNING_ID( "FacialAnimation.FacialAnimationNoSkeletalMeshComponent", "'%#': facial animation has no SkeletalMeshComponent on its object", getOwnerName().c_str() );
    }

    bool FacialAnimationComponent::setExpressionWeight( const hashed_string& expressionName, float32 weight )
    {
        const optional<uint32> expressionIndex = getFacialRig().findExpressionIndex( expressionName );
        if ( expressionIndex.has_value() == false )
            return false;
        _listExpressionWeight[*expressionIndex] = weight;
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
        return true;
    }

    Subscription FacialAnimationComponent::registerLiveSource( const LiveLinkFaceSource* pSource )
    {
        if ( pSource == nullptr )
            return {};
        _pLiveSource     = pSource;
        _bLiveInputReady = SW_FALSE;
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
        return _liveSourceSubscriptionTarget.makeSubscription( pSource );
    }

    void FacialAnimationComponent::unregisterLiveSource( const LiveLinkFaceSource* pSource )
    {
        if ( _pLiveSource != pSource )
            return;
        _pLiveSource = nullptr;
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void FacialAnimationComponent::onWorldOriginShifted( const float3& delta )
    {
        _lookAtWorld += delta;
    }

    void FacialAnimationComponent::setLookAtTarget( const float3& worldPosition )
    {
        _lookAtWorld = worldPosition;
        _bLookAt     = SW_TRUE;
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
        {
            _lookAtModel       = float3::transform( worldPosition, _phaseTaskLink.findSkeletalMesh()->getWorldMatrix().inverseAffine() );
            _bLookAtModelReady = SW_TRUE;
        }
    }

    bool FacialAnimationComponent::speak( const AssetID& assetID )
    {
        const string_view audioPath = assetID.view();
        stopSpeaking(); // 지난 음성의 소리까지 멈춘다 — 두 줄이 겹쳐 들리지 않는다
        if ( _bLipSyncSettingsReady == SW_FALSE )
        {
            const string& lipSyncPath = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._lipSyncSettings.get();
            _pLipSync                 = SharedAssetCache<LipSyncSettings>::load( lipSyncPath ); // 얼굴마다 다시 읽지 않는다 — 엔진 기본 표 한 벌
            if ( _pLipSync == nullptr )
                SW_LOG_ERROR_ID( "FacialAnimation.LipSyncSettingsCould", "Lip sync settings '%#' could not be loaded", lipSyncPath );
            _bLipSyncSettingsReady = SW_TRUE;
        }
        // 임포트가 만든 비즘 트랙이 먼저다. 없으면 PCM 을 풀어 진폭으로 입을 연다.
        // 트랙은 에셋 id 로 읽는다 — 글을 읽어 글 입구로 넘기면 덮어쓰기 층 · 다시 읽기 기록을 받지 못한다. 트랙이 없는 것은 오류가 아니다.
        const string trackPath = VisemeTrack::makePathForAudio( audioPath ); // `voice/` 밖의 소리는 트랙이 없다
        if ( trackPath.empty() == false && AssetIO::hasAsset( AssetID{ trackPath } ) )
        {
            _speechAssetID = assetID;
            _trackLoad     = SharedAssetCache<VisemeTrack>::request( trackPath );
            _speechTime    = 0.0f;
            _bSpeaking     = SW_TRUE;
            applyLoadedTrack(); // 이미 읽어 둔 트랙 · 결정적 실행(요청이 그 자리에서 끝난다)은 이 프레임부터 움직인다
        }
        else
        {
            (void)startVoiceDecode( assetID );
        }
        if ( _bSpeaking == SW_FALSE )
            return false; // 까닭은 `startVoiceDecode` 가 남겼다
        // 소리는 이 오브젝트가 속한 씬이 받은 엔진 범위의 소리 창구로 낸다(`SceneEngineSubsystems::_pEngineSubsystems` — 전역 표를 다시 찾지 않는다).
        ISoundPlayer* pSound = findSoundPlayer();
        if ( pSound != nullptr )
            _voicePlayingID = pSound->play( assetID, hashed_string{}, &getOwner() );
        return true;
    }

    ISoundPlayer* FacialAnimationComponent::findSoundPlayer() const
    {
        const GameObjectManager* pManager = findManager();
        return pManager != nullptr ? ISubsystemLocator::findSubsystemFrom<ISoundPlayer>( pManager->getSceneEngineSubsystems()._pEngineSubsystems ) : nullptr;
    }

    bool FacialAnimationComponent::startVoiceDecode( const AssetID& assetID )
    {
        // 음성 디코드는 오디오의 창구다 — 오디오를 짓지 않는 구성(전용 서버)은 트랙만 쓴다.
        IMonoAudioDecoder*          pDecoder = IMonoAudioDecoder::find();
        shared_ptr<SpeechDecodeJob> pJob     = make_shared<SpeechDecodeJob>();
        pJob->_assetID                       = assetID;
        // 음성 클립 하나의 디코드는 수 ms 라 게임 스레드에서 풀지 않는다(언리얼 `FAsyncAudioDecompress`)
        if ( pDecoder == nullptr || AssetIO::hasAsset( assetID ) == false )
        {
            SW_LOG_ERROR_ID( "FacialAnimation.NeitherVisemeTrackNor", "'%#': neither a viseme track nor decodable audio", string( assetID.view() ).c_str() );
            return false;
        }
        // 디코드가 끝날 때까지 말하는 중으로 둔다 — 소리는 바로 나가고, 입은 지난 시간 자리에서 따라붙는다. 지난 말은 부른 쪽이 멈췄다.
        _speechSampleRate = 0;
        _speechTime       = 0.0f;
        _bSpeaking        = SW_TRUE;
        _listTrackToRigViseme.clear();
        _pVoiceDecode = pJob;
        // 로드 작업으로 낸다: 프레임 안의 합류가 집지 않고, 모듈 언로드 · 종료가 기다리고, 결정적 실행은 이 자리에서 풀어 입이 움직이는 프레임이 워커 속도에 달리지 않는다.
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "VoiceDecode", SW_DELEGATE_LAMBDA( TaskDelegate, [pDecoder, pJob]()
        {
            pJob->_bDecoded = pDecoder->decodeMono( pJob->_assetID, pJob->_listSample, pJob->_sampleRate );
            pJob->_bDone.store( true, std::memory_order_release );
        } ) );
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
        return true;
    }

    void FacialAnimationComponent::applyLoadedTrack()
    {
        if ( _trackLoad.isValid() == false || _trackLoad.isLoading() )
            return;
        const SharedAssetHandle<VisemeTrack> load    = std::move( _trackLoad );
        const shared_ptr<const VisemeTrack>  pTrack  = load.get();
        const float32                        elapsed = _speechTime;
        _trackLoad.reset();
        if ( pTrack != nullptr )
            speakTrack( *pTrack );
        else if ( startVoiceDecode( _speechAssetID ) == false ) // 트랙을 읽지 못한 까닭은 읽기가 남겼다
            _bSpeaking = SW_FALSE;
        _speechTime = elapsed;
    }

    void FacialAnimationComponent::applyDecodedVoice()
    {
        if ( _pVoiceDecode == nullptr || _pVoiceDecode->_bDone.load( std::memory_order_acquire ) == false )
            return;
        const shared_ptr<SpeechDecodeJob> pJob = std::move( _pVoiceDecode );
        if ( pJob->_bDecoded == false )
        {
            _bSpeaking = SW_FALSE; // 입만 멈춘다 — 이미 낸 소리는 입 해석 실패와 무관하다
            SW_LOG_ERROR_ID( "FacialAnimation.VoiceDecodeFailed", "'%#': voice audio could not be decoded for lip sync", string( pJob->_assetID.view() ).c_str() );
            return;
        }
        const float32 elapsed = _speechTime;
        speakSamples( std::move( pJob->_listSample ), pJob->_sampleRate );
        _speechTime = elapsed;
    }

    void FacialAnimationComponent::speakTrack( const VisemeTrack& track )
    {
        _pVoiceDecode.reset();
        _trackLoad.reset();
        _speechTrack = track;
        _listSpeechSample.clear();
        _speechSampleRate = 0;
        _speechTime       = 0.0f;
        _bSpeaking        = SW_TRUE;
        // 리그가 바뀌면 `setFacialRig` 가 다시 잇는다.
        remapTrackVisemes();
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void FacialAnimationComponent::remapTrackVisemes()
    {
        // 트랙의 비즘 순서 → 리그 비즘 번호. 리그에 없는 비즘은 알리고 적용에서 건너뛴다(리그가 없으면 움직일 것이 없으니 알리지 않는다).
        _listTrackToRigViseme.clear();
        for ( const hashed_string& visemeName : _speechTrack._listViseme )
        {
            const optional<uint32> visemeIndex = getFacialRig().findVisemeIndex( visemeName );
            if ( visemeIndex.has_value() == false && _pRig != nullptr )
            {
                SW_LOG_WARNING_ID( "FacialAnimation.TrackVisemeNotInRig", "'%#': viseme track names viseme '%#' the facial rig does not have - it is skipped", getFacialRigPath().c_str(),
                                   visemeName.c_str() );
            }
            _listTrackToRigViseme.push_back( visemeIndex );
        }
    }

    void FacialAnimationComponent::speakSamples( vector<float32> listSample, uint32 sampleRate )
    {
        _pVoiceDecode.reset();
        _trackLoad.reset();
        _speechTrack      = VisemeTrack{};
        _listSpeechSample = std::move( listSample );
        _speechSampleRate = sampleRate;
        _speechTime       = 0.0f;
        _bSpeaking        = ( _speechSampleRate > 0 && _listSpeechSample.empty() == false ) ? SW_TRUE : SW_FALSE;
        _listTrackToRigViseme.clear();
        // 진폭 립싱크는 표의 대체 비즘 하나를 연다 — 리그에 없으면 여기서 한 번 알리고 적용(`applyFace`)이 건너뛴다.
        const bool bFallbackMissing = _bSpeaking == SW_TRUE && _pLipSync != nullptr && _pRig != nullptr && getFacialRig().findVisemeIndex( _pLipSync->_fallbackViseme ).has_value() == false;
        if ( bFallbackMissing )
        {
            SW_LOG_WARNING_ID( "FacialAnimation.FallbackVisemeNotInRig", "'%#': lip sync fallback viseme '%#' is not in the facial rig - amplitude lip sync does not open the mouth", getFacialRigPath().c_str(),
                               _pLipSync->_fallbackViseme.c_str() );
        }
    }

    void FacialAnimationComponent::stopSpeaking()
    {
        ISoundPlayer* pSound = _voicePlayingID.isValid() ? findSoundPlayer() : nullptr;
        if ( pSound != nullptr )
            pSound->stop( _voicePlayingID, ISoundPlayer::kEventFade );
        _voicePlayingID = SoundPlayingID{};
        _pVoiceDecode.reset();
        _trackLoad.reset();
        _bSpeaking        = SW_FALSE;
        _speechSampleRate = 0;
        _speechTrack      = VisemeTrack{};
        _listSpeechSample.clear();
    }

    void FacialAnimationComponent::advanceTime( float32 deltaSeconds )
    {
        // 깜빡임: 타이머가 다 되면 길이만큼 감았다 뜨고, 다음 간격을 뽑는다.
        const FacialBlinkDef& blink         = getFacialRig().getBlink();
        const float32         blinkDuration = blink._duration.toSecondsFloat32();
        if ( _bBlink == SW_TRUE && blink._listTarget.empty() == false )
        {
            if ( _blinkElapsed >= 0.0f )
            {
                _blinkElapsed += deltaSeconds;
                if ( _blinkElapsed >= blinkDuration )
                {
                    _blinkElapsed = -1.0f;
                    _blinkTimer.start( FacialAnimationComponentInternal::pickBetween( blink._minInterval, blink._maxInterval, _random.nextFloat() ) ); // 간격은 깜빡임이 끝난 뒤부터 잰다
                }
            }
            else
            {
                (void)_blinkTimer.update( GameSeconds{ deltaSeconds } ); // 끝났는지는 아래 isActive 로 본다 — 0 간격도 깜빡인다
                if ( _blinkTimer.isActive() == false )
                    _blinkElapsed = 0.0f;
            }
            _blinkAmount = FacialAnimationComponentInternal::computeBlinkAmount( _blinkElapsed, blink._duration );
        }
        else
        {
            _blinkAmount = 0.0f;
        }

        // 사카드: 간격마다 최대 크기 안의 작은 요 · 피치로 튄다(시선 목표가 있을 때만).
        const FacialGazeDef& gaze           = getFacialRig().getGaze();
        const bool           bSaccadeActive = _bSaccades == SW_TRUE && _bLookAt == SW_TRUE && gaze._listEyeBone.empty() == false;
        if ( bSaccadeActive )
        {
            (void)_saccadeTimer.update( GameSeconds{ deltaSeconds } ); // 다음 간격은 끝난 뒤에 뽑으므로 updateRepeat 에 미리 넘길 수 없다
            if ( _saccadeTimer.isActive() == false )
            {
                const float32 amplitude = gaze._saccadeAmplitude.radians();
                _saccadeOffset          = float2{ ( _random.nextFloat() * 2.0f - 1.0f ) * amplitude, ( _random.nextFloat() * 2.0f - 1.0f ) * amplitude };
                _saccadeTimer.restart( FacialAnimationComponentInternal::pickBetween( gaze._saccadeMinInterval, gaze._saccadeMaxInterval, _random.nextFloat() ) ); // 늦음을 다음 간격에서 뺀다
            }
        }
        else
        {
            _saccadeOffset = float2{};
        }

        if ( _bSpeaking == SW_TRUE )
        {
            _speechTime += deltaSeconds;
            const float32 duration = _speechSampleRate > 0 ? static_cast<float32>( _listSpeechSample.size() ) / static_cast<float32>( _speechSampleRate )
                                                           : _speechTrack.getDuration().toSecondsFloat32();
            const bool    bReading = _pVoiceDecode != nullptr || _trackLoad.isValid(); // 길이를 아직 모른다
            if ( bReading == false && _speechTime >= duration )
                _bSpeaking = SW_FALSE;
        }
    }

    void FacialAnimationComponent::refreshBindings( const SkeletalMeshComponent& skeletalMesh )
    {
        const Mesh*     pMesh     = skeletalMesh.getRawMesh();
        const Skeleton* pSkeleton = &skeletalMesh.getSkeleton();
        const uint64    meshKey   = pMesh != nullptr ? pMesh->getContentID().getKey() : 0u; // 토큰을 복사하면 함께 쓰는 메시의 참조 수를 워커들이 다툰다
        if ( meshKey == _boundMeshID.getKey() && pSkeleton->getContentID() == _boundSkeletonID )
            return;
        _boundMeshID     = pMesh != nullptr ? pMesh->getContentID() : IdentityToken{};
        _boundSkeletonID = pSkeleton->getContentID();

        vector<hashed_string> listMorphTargetName;
        if ( pMesh != nullptr )
        {
            for ( const MeshMorphTarget& target : pMesh->getMorphTargets() )
            {
                listMorphTargetName.push_back( target._name );
            }
        }
        (void)getFacialRig().validate( listMorphTargetName, *pSkeleton, _facialRigPath.empty() ? string_view( "(runtime rig)" ) : string_view( _facialRigPath ) );

        FacialAnimationComponentInternal::mapTargets( skeletalMesh, getFacialRig().getExpressions(), _listExpressionTarget );
        FacialAnimationComponentInternal::mapTargets( skeletalMesh, getFacialRig().getVisemes(), _listVisemeTarget );
        _listBlinkTarget.clear();
        for ( const hashed_string& target : getFacialRig().getBlink()._listTarget )
        {
            _listBlinkTarget.push_back( skeletalMesh.findMorphTargetIndex( target ) );
        }
        _listEyeBone.clear();
        for ( const hashed_string& bone : getFacialRig().getGaze()._listEyeBone )
        {
            // 스켈레톤에 없는 눈 본은 위 검증(`FacialRig::validate`)이 알렸다 — 시선에서 뺀다.
            const optional<uint32> boneIndex = pSkeleton->findBoneIndex( bone );
            if ( boneIndex.has_value() )
                _listEyeBone.push_back( *boneIndex );
        }
    }

    void FacialAnimationComponent::addPose( SkeletalMeshComponent& skeletalMesh, const vector<optional<uint32>>& listTargetIndex, const FacialPose& pose, float32 weight ) const
    {
        if ( weight == 0.0f )
            return;
        for ( size_t targetIndex = 0; targetIndex < listTargetIndex.size() && targetIndex < pose._listTarget.size(); ++targetIndex )
        {
            if ( listTargetIndex[targetIndex].has_value() )
                skeletalMesh.addMorphWeight( *listTargetIndex[targetIndex], pose._listTarget[targetIndex]._weight * weight );
        }
    }

    const SkeletalAnimatorComponent* FacialAnimationComponent::findAnimator( const SkeletalMeshComponent* pSkeletalMesh ) const
    {
        const GameObjectManager* pManager = ( pSkeletalMesh != nullptr && _animator.isValid() ) ? pSkeletalMesh->findManager() : nullptr;
        return pManager != nullptr ? pManager->resolveComponent( _animator ) : nullptr;
    }

    float32 FacialAnimationComponent::computeExpressionWeight( size_t poseIndex, const SkeletalAnimatorComponent* pAnimator ) const
    {
        float32 weight = _listExpressionWeight[poseIndex];
        if ( poseIndex < _listLiveWeight.size() )
            weight += _listLiveWeight[poseIndex]; // 실시간 입력(게임 스레드가 옮겨 둔 값)
        if ( pAnimator != nullptr )
            weight += pAnimator->getCurveValue( getFacialRig().getExpressions()[poseIndex]._name );
        return weight;
    }

    bool FacialAnimationComponent::isDrivingFace() const
    {
        const SkeletalAnimatorComponent* pAnimator = findAnimator( _phaseTaskLink.findSkeletalMesh() );
        for ( size_t poseIndex = 0; poseIndex < getFacialRig().getExpressions().size(); ++poseIndex )
        {
            if ( computeExpressionWeight( poseIndex, pAnimator ) != 0.0f )
                return true;
        }
        const bool bSpeakingVisemes = _bSpeaking == SW_TRUE && getFacialRig().getVisemes().empty() == false;
        const bool bBlinking        = _blinkAmount > 0.0f && getFacialRig().getBlink()._listTarget.empty() == false;
        const bool bGazing          = _bLookAt == SW_TRUE && _bLookAtModelReady == SW_TRUE && getFacialRig().getGaze()._listEyeBone.empty() == false;
        return bSpeakingVisemes || bBlinking || bGazing;
    }

    void FacialAnimationComponent::setWrinkleMap( shared_ptr<const WrinkleMap> pMap )
    {
        _pWrinkleMap = std::move( pMap );
        if ( _pWrinkleMap == nullptr )
            return;
        vector<hashed_string> listName;
        for ( const FacialPose& pose : getFacialRig().getExpressions() )
        {
            listName.push_back( pose._name );
        }
        vector<hashed_string> listMissing;
        if ( _pWrinkleMap->validateExpressions( span<const hashed_string>( listName.data(), listName.size() ), &listMissing ) )
            return;
        for ( const hashed_string& missing : listMissing )
        {
            SW_LOG_ERROR_ID( "Facial.WrinkleExpressionUnknown", "Facial rig '%#': wrinkle source expression '%#' is not one of its expressions - it adds nothing", getFacialRigPath().c_str(), missing.c_str() );
        }
    }

    void FacialAnimationComponent::computeWrinkles( const SkeletalAnimatorComponent* pAnimator, bool bDriving )
    {
        if ( _pWrinkleMap == nullptr || bDriving == false )
        {
            _wrinkleWeights = WrinkleWeights{};
            return;
        }
        const vector<FacialPose>& listExpression = getFacialRig().getExpressions();
        _listScratchExpressionName.resize( listExpression.size() );
        _listScratchExpressionWeight.resize( listExpression.size() );
        for ( size_t poseIndex = 0; poseIndex < listExpression.size(); ++poseIndex )
        {
            _listScratchExpressionName[poseIndex]   = listExpression[poseIndex]._name;
            _listScratchExpressionWeight[poseIndex] = computeExpressionWeight( poseIndex, pAnimator );
        }
        _pWrinkleMap->evaluate( span<const hashed_string>( _listScratchExpressionName.data(), _listScratchExpressionName.size() ),
                                span<const float32>( _listScratchExpressionWeight.data(), _listScratchExpressionWeight.size() ), _wrinkleWeights );
    }

    void FacialAnimationComponent::applyWrinkles( SkeletalMeshComponent& skeletalMesh )
    {
        const WrinkleWeights noWrinkle{};
        const bool           bSameWeights = _wrinkleWeights._maskA == _pushedWrinkleWeights._maskA && _wrinkleWeights._maskB == _pushedWrinkleWeights._maskB;
        const bool           bNoWrinkle   = _wrinkleWeights._maskA == noWrinkle._maskA && _wrinkleWeights._maskB == noWrinkle._maskB;
        // 값이 같아도 인스턴스가 갈렸으면(외형을 다시 조립했다) 새 인스턴스에는 아직 넣지 않았다. 주름이 없으면 새 인스턴스에 넣을 것도 없다.
        const bool bAlreadyPushed = bSameWeights && ( bNoWrinkle || _pushedWrinkleInstance.lock() == skeletalMesh.getMaterialInstance() );
        if ( bAlreadyPushed )
            return;
        // 메시 컴포넌트는 머티리얼 하나다(구간 머티리얼이 없다) — 얼굴이 따로 머티리얼이면 따로 메시 컴포넌트이고, 그 메시가 이 컴포넌트가 모프를 모는 얼굴 메시다.
        MaterialInstance* pInstance = skeletalMesh.getOrCreateMaterialInstance();
        if ( pInstance == nullptr )
            return;
        pInstance->setVectorParameter( hashed_string( WrinkleMap::kMaskAParameter ), _wrinkleWeights._maskA );
        pInstance->setVectorParameter( hashed_string( WrinkleMap::kMaskBParameter ), _wrinkleWeights._maskB );
        _pushedWrinkleWeights  = _wrinkleWeights;
        _pushedWrinkleInstance = skeletalMesh.getMaterialInstance();
    }

    void FacialAnimationComponent::applyFace( SkeletalMeshComponent& skeletalMesh )
    {
        // 메시 에셋을 읽는 중이면(비동기 — `MeshComponent::isMeshLoading`) 이을 모프 타깃이 없다. 빈 목록과 견줘 리그를 틀렸다고 하지 않고 도착한 프레임에 잇는다.
        if ( skeletalMesh.getRawMesh() == nullptr )
            return;
        refreshBindings( skeletalMesh );
        const bool                       bDriving  = isDrivingFace();
        const SkeletalAnimatorComponent* pAnimator = findAnimator( &skeletalMesh );
        computeWrinkles( pAnimator, bDriving );
        if ( bDriving == false )
            return;

        // 표정 — 명시 가중치 + 같은 오브젝트 애니메이터의 같은 이름 커브(애니메이터의 시간 단계가 이미 이번 프레임 커브를 냈다).
        const vector<FacialPose>& listExpression = getFacialRig().getExpressions();
        for ( size_t poseIndex = 0; poseIndex < listExpression.size(); ++poseIndex )
        {
            addPose( skeletalMesh, _listExpressionTarget[poseIndex], listExpression[poseIndex], computeExpressionWeight( poseIndex, pAnimator ) );
        }

        // 립싱크 — 트랙이면 그 프레임의 비즘 가중치, 아니면 진폭이 대체 비즘을 연다.
        if ( _bSpeaking == SW_TRUE )
        {
            const vector<FacialPose>& listViseme = getFacialRig().getVisemes();
            if ( _speechSampleRate > 0 && _pLipSync != nullptr ) // 표를 받지 못했으면 진폭으로 입을 열지 않는다(읽기가 오류를 남겼다)
            {
                const LipSyncSettings& lipSync       = *_pLipSync;
                const float32          windowSeconds = 1.0f / MathUtil::max( lipSync._frameRate, 1.0f );
                const float32          openness      = VisemeTrack::computeOpenness( VisemeTrack::computeRms( _listSpeechSample, _speechSampleRate, _speechTime, Duration::fromSeconds( windowSeconds ) ), lipSync );
                const optional<uint32> visemeIndex   = getFacialRig().findVisemeIndex( lipSync._fallbackViseme ); // 없음은 `speakSamples` 가 알렸다
                if ( visemeIndex.has_value() )
                    addPose( skeletalMesh, _listVisemeTarget[*visemeIndex], listViseme[*visemeIndex], openness );
            }
            else
            {
                _speechTrack.sample( _speechTime, _listScratchVisemeWeight );
                for ( size_t trackViseme = 0; trackViseme < _listScratchVisemeWeight.size() && trackViseme < _listTrackToRigViseme.size(); ++trackViseme )
                {
                    const optional<uint32> visemeIndex = _listTrackToRigViseme[trackViseme]; // 없음은 `remapTrackVisemes` 가 알렸다
                    if ( visemeIndex.has_value() )
                        addPose( skeletalMesh, _listVisemeTarget[*visemeIndex], listViseme[*visemeIndex], _listScratchVisemeWeight[trackViseme] );
                }
            }
        }

        // 깜빡임
        for ( const optional<uint32> targetIndex : _listBlinkTarget )
        {
            if ( targetIndex.has_value() && _blinkAmount > 0.0f )
                skeletalMesh.addMorphWeight( *targetIndex, _blinkAmount );
        }

        applyGaze( skeletalMesh );
    }

    void FacialAnimationComponent::applyGaze( SkeletalMeshComponent& skeletalMesh )
    {
        const bool bGazeUnavailable = _bLookAt == SW_FALSE || _bLookAtModelReady == SW_FALSE || _listEyeBone.empty();
        if ( bGazeUnavailable )
            return;
        const FacialGazeDef&    gaze       = getFacialRig().getGaze();
        const vector<float4x4>& listModel  = skeletalMesh.getModelSpaceTransforms();
        const vector<int32>&    listParent = skeletalMesh.getSkeleton().getParentIndices();
        Pose&                   pose       = skeletalMesh.getLocalPose();
        quaternion*             pRotation  = pose.getRotationData();
        const float32           maxAngle   = gaze._maxAngle.radians();
        const quaternion        saccade    = quaternion::makeFromYawPitchRoll( _saccadeOffset._x, _saccadeOffset._y, 0.0f );
        for ( const uint32 boneIndex : _listEyeBone )
        {
            const bool bInvalidEyeBone = boneIndex >= listModel.size() || boneIndex >= pose.getBoneCount();
            if ( bInvalidEyeBone )
                continue;
            // 부모 공간에서 돌린다 — 지금 로컬 회전의 앞 방향을 목표 방향으로 돌리는 가장 작은 회전을 최대 각으로 자르고 로컬 회전 뒤에 붙인다.
            const int32    parentIndex = listParent[boneIndex];
            const float4x4 toParent    = parentIndex >= 0 ? pose.computeChildFrame( static_cast<uint32>( parentIndex ), listModel ).inverseAffine() : float4x4::Identity;
            const float3   eyePosition = listModel[boneIndex].getTranslation();
            float3         desired     = float3::transformVector( _lookAtModel - eyePosition, toParent );
            if ( desired.getLengthSquared() <= MathUtil::kEpsilon )
                continue;
            desired                         = float3::transform( desired.normalized(), saccade );
            const quaternion localRotation  = pRotation[boneIndex];
            const float3     currentForward = float3::transform( gaze._forwardAxis, localRotation ).normalized();
            const quaternion delta          = quaternion::rotateTowards( quaternion::Identity, quaternion::fromToRotation( currentForward, desired ), maxAngle );
            pRotation[boneIndex]            = quaternion::concatenate( localRotation, delta ).normalized();
        }
    }
} // namespace sw
