#include "pch.h"

#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Sequencer/ISequencePlaybackListener.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/UI/Interface/IUILayerVisibility.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "sw/config/CutsceneInputActions.gen.h" // 컷씬 입력 맵(`EngineDefaultAssets::_cutsceneInputMap`)의 레이어 · 액션 이름

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kSequencePlayerStateFormat{ "SEQP" };
    } // namespace

    SW_COMPONENT_STATE_CODEC( SequencePlayerComponent )

    SequencePlayerComponent::SequencePlayerComponent( GameObject& owner )
        : Component{ owner }
        , _openedSequence{}
        , _pendingStep{}
        , _bAutoPlay{ SW_TRUE }
        , _bHideHUD{ SW_FALSE }
        , _bSkippable{ SW_FALSE }
        , _bAllowFastForward{ SW_FALSE }
        , _bTimelineOnly{ SW_FALSE }
        , _bRemoteDriven{ SW_FALSE }
        , _bSkipRequested{ SW_FALSE }
        , _bPlaybackActive{ SW_FALSE }
        , _cutscene{}
        , _player{}
        , _playback{}
        , _restore{}
        , _sequenceEventMulticast{}
        , _cameraSignalMulticast{}
        , _finishedMulticast{}
    {
    }

    SequencePlayerComponent::~SequencePlayerComponent()
    {
        SW_DEV_CALL( _sequencePlayback, onPlayerDestroyed( *this ) );
    }

    void SequencePlayerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        loadSequenceFromPath();
        if ( _sequencePath.empty() == false )
        {
            // 스폰할 프리팹을 지금 워커에 맡긴다 — 없으면 구간에 드는 프레임이 읽는다. 읽은 것은 프리팹 캐시가 붙들고, 끝나기 전에 스폰하면 그 읽기를 잇는다.
            for ( const SequenceTrackItem& item : _player.getAsset()._listItem )
            {
                (void)item._spawnPrefab.request();
            }
        }
        // 복원한 재생은 스스로 틀지 않고 실린 진행에서 잇는다(멈춰 있었거나 읽지 못했으면 멈춘 채).
        const bool bHeld = _restore.hasHeldBytes();
        (void)_restore.open( *this );
        if ( bHeld == false && _bAutoPlay == SW_TRUE )
            play();
    }

    void SequencePlayerComponent::serializeState( StateIO& io )
    {
        // 원격 구동 표지는 상태에 싣지 않는 클라이언트 쪽 표지다. 아래 끝내기가 풀므로 들고 있다가 복원한 재생이 이어지면 다시 세운다.
        const uint8 bRemoteDriven = _bRemoteDriven;
        if ( io.isReading() )
        {
            // 오브젝트 값은 이미 복원한 값이다. 그 위에 시작 전 값을 쓰지 않도록 되돌림을 버리고 쥔 것(스폰 · 구간 · 컷 · 입력)만 놓는다.
            _playback.discardRestore();
            endPlayback( SequenceHistoryType::Stopped );
        }
        io.header( kSequencePlayerStateFormat );
        _playback.serializeState( io, _player );
        const bool bRestored = io.isReading() && io.isOk();
        if ( bRestored == false || _player.isPlaying() == false )
            return;
        _bPlaybackActive = SW_TRUE;
        _bRemoteDriven   = bRemoteDriven;
    }

    void SequencePlayerComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored )
            resumePlayback();
    }

    void SequencePlayerComponent::resumePlayback()
    {
        if ( _player.isPlaying() == false )
            return;
        // 시작과 같은 검사다. 지면 틀지 않는다(바인딩이 빈 채 잇는 길은 없다).
        const bool bRateSet = validateBindings() && _player.setPlayRate( _playRate ) && _player.setFramesPerSecond( _framesPerSecond );
        if ( bRateSet == false || validateConfine() == false )
        {
            _player.stop();
            _playback.discardRestore();
            _bPlaybackActive = SW_FALSE;
            _bRemoteDriven   = SW_FALSE; // `serializeState` 가 다시 세운 표지다 — 잇지 못한 재생의 것이다
            return;
        }
        _player.setLoopMode( _loopMode );
        acquireCutscene();
        // 구간 없는 시작 갱신이다. 지난 이벤트는 키 전에 이미 쐈으니 다시 쏘지 않고, 덮는 컷 · 구간 · 스폰은 지금 프레임으로 다시 세운다.
        SequencePlaybackStep step = SequencePlaybackStep::makeEmpty( _player.getCurrentFrame() );
        step._type                = SequencePlaybackStepType::Start;
        applyTimeline( step );
    }

    void SequencePlayerComponent::onPostLoad()
    {
        Component::onPostLoad();
        loadSequenceFromPath();
    }

    void SequencePlayerComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( SequencePlayerComponent, _sequencePath ) )
            loadSequenceFromPath();
    }

    void SequencePlayerComponent::setSequencePath( string_view path )
    {
        _sequencePath = string( path );
        loadSequenceFromPath();
    }

    void SequencePlayerComponent::loadSequenceFromPath()
    {
        if ( _sequencePath.empty() )
            return;
        // 못 읽으면 지금 시퀀스와 재생을 그대로 둔다(읽기 실패가 도는 재생을 끊지 않는다). 미리 읽었으면 캐시에서 받는다.
        SharedAssetRef<SequenceAsset> sequence = SharedAssetCache<SequenceAsset>::load( _sequencePath.path() );
        if ( sequence == nullptr )
        {
            SW_LOG_WARNING_ID( "SequencePlayer.SequenceCouldNotLoaded", "Sequence '%#' could not be loaded - '%#' keeps its current sequence", _sequencePath.c_str(),
                               getOwnerName().c_str() );
            return;
        }
        _openedSequence = std::move( sequence );
        setSequence( *_openedSequence ); // 쥔 것(스폰 · 구간)은 지금 시퀀스의 항목 번호로 기억했으니 바꾸기 전에 끝낸다
    }

    void SequencePlayerComponent::onEndPlay()
    {
        _restore.close();
        stop();
        Component::onEndPlay();
    }

    void SequencePlayerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _player.isPlaying() == false )
            return;
        // 건너뛰기는 남의 오브젝트에 끝 상태를 쓰므로 틱 뒤에 한다. 빨리감기 배율은 이번 갱신 전에 건다.
        if ( readCutsceneInput() )
        {
            context.deferPostTickOnComponent( *this, []( SequencePlayerComponent& self )
            { (void)self.skipToEnd(); } );
            return;
        }
        _pendingStep = _player.update( context.getDeltaTime().count() );
        // 묶인 오브젝트(남의 오브젝트)에 값 · 스폰 · 구간을 적용하는 것은 틱 뒤(같은 프레임)에 한다 — 틱은 시간만 민다.
        context.deferPostTickOnComponent( *this, []( SequencePlayerComponent& self )
        { self.applyPendingStep(); } );
    }

    void SequencePlayerComponent::applyPendingStep()
    {
        // 틱과 이 작업 사이에 재생을 멈추거나 다시 틀었으면 민 구간이 없다.
        if ( _pendingStep.has_value() == false )
            return;
        const SequencePlaybackStep step = *_pendingStep;
        _pendingStep.reset(); // 알림을 들은 쪽이 `advance` 를 불러도 같은 구간을 다시 적용하지 않는다
        applyTimeline( step );
        applyConfine();
        finishIfAtEnd();
    }

    void SequencePlayerComponent::finishIfAtEnd()
    {
        // 루프가 아니면 끝 프레임을 적용한 갱신에서 플레이어가 멈춘다 — 그때 끝낸다.
        if ( _bPlaybackActive == SW_TRUE && _player.isPlaying() == false )
            endPlayback( SequenceHistoryType::Finished );
    }

    void SequencePlayerComponent::advance( float32 seconds )
    {
        applyPendingStep(); // 틱이 민 구간을 덮어쓰면 그 구간의 이벤트를 잃는다
        if ( _player.isPlaying() == false || seconds <= 0.0f )
            return;
        _pendingStep = _player.update( seconds );
        applyPendingStep();
    }

    void SequencePlayerComponent::play( PlayDirection direction )
    {
        startPlayback( nullopt, direction );
    }

    bool SequencePlayerComponent::playRemote( int32 frame )
    {
        startPlayback( frame, PlayDirection::Forward );
        if ( _player.isPlaying() == false )
            return false;
        _bRemoteDriven = SW_TRUE;
        return true;
    }

    void SequencePlayerComponent::startPlayback( optional<int32> startFrame, PlayDirection direction )
    {
        // 다시 틀기는 지금 재생을 끝내고 시작한다 — 되돌릴 값은 이번 재생의 시작 상태여야 한다.
        endPlayback( SequenceHistoryType::Stopped );
        if ( _bTimelineOnly == SW_FALSE && validateBindings() == false )
            return;
        // 속도 · fps 가 0 이하면 데이터 결함이다. 오류를 남기고 틀지 않는다(기본값으로 도는 길은 없다).
        const bool bRateSet = _player.setPlayRate( _playRate ) && _player.setFramesPerSecond( _framesPerSecond );
        if ( bRateSet == false || validateConfine() == false )
            return;
        _player.setLoopMode( _loopMode );
        if ( _bTimelineOnly == SW_FALSE )
        {
            acquireCutscene();
            if ( _player.getAsset()._whenFinished == SequenceFinishPolicy::RestoreState )
                _playback.captureRestore( makePlaybackContext() );
        }
        if ( startFrame.has_value() )
            _player.playFromFrame( *startFrame, direction );
        else
            _player.play( direction );
        _bPlaybackActive = SW_TRUE;
        SW_DEV_CALL( _sequencePlayback, onPlaybackRecorded( *this, SequenceHistoryType::Started, _player.getCurrentFrame(), kSequenceNoBinding, _sequencePath.path(), 0 ) );
        applyTimeline( _player.getStartStep() );
    }

    void SequencePlayerComponent::stop()
    {
        endPlayback( SequenceHistoryType::Stopped );
    }

    bool SequencePlayerComponent::skipToEnd()
    {
        if ( _player.isPlaying() == false )
            return false;
        // 끝 프레임으로 점프해 그 상태를 적용하고(이벤트는 쏘지 않는다) 정상 끝을 지난다 — 덮던 컷이 있으면 끝내기가 시네마틱 끝을 낸다.
        applyTimeline( _player.skipToEnd() );
        finishIfAtEnd();
        return true;
    }

    bool SequencePlayerComponent::requestSkip()
    {
        if ( _player.isPlaying() == false )
            return false;
        if ( _bRemoteDriven == SW_FALSE )
            return skipToEnd();
        _bSkipRequested = SW_TRUE;
        return true;
    }

    bool SequencePlayerComponent::consumeSkipRequest()
    {
        const bool bRequested = _bSkipRequested == SW_TRUE;
        _bSkipRequested       = SW_FALSE;
        return bRequested;
    }

    bool SequencePlayerComponent::setPlayRate( float32 playRate )
    {
        // 빨리감기 중이면 배율을 곱한 값을 건다 — 놓으면 이 값으로 돌아온다.
        if ( _player.setPlayRate( playRate * _cutscene.getRateScale() ) == false )
            return false;
        _playRate = playRate;
        return true;
    }

    bool SequencePlayerComponent::validateConfine() const
    {
        if ( _playerMovement != SequencePlayerMovement::Confined )
            return true;
        const GameObjectManager* pManager   = findManager();
        const bool               bTarget    = pManager != nullptr && pManager->resolveGameObject( _confineTarget ) != nullptr;
        const bool               bCenter    = pManager != nullptr && pManager->resolveGameObject( _confineCenter ) != nullptr;
        const bool               bBothFound = bTarget && bCenter;
        if ( bBothFound && _confineRadius > 0.0f )
            return true;
        const utf8* pMissing = bTarget == false ? "a live _confineTarget" : ( bCenter == false ? "a live _confineCenter" : "a _confineRadius above 0" );
        SW_LOG_ERROR_ID( "SequencePlayer.ConfineIncomplete", "Sequence '%#' on '%#' confines the player but lacks %# - the sequence does not play", _sequencePath.c_str(),
                         getOwnerName().c_str(), pMissing );
        return false;
    }

    void SequencePlayerComponent::acquireCutscene()
    {
        CutsceneControl::Params params{};
        params._bHideHUD    = _bHideHUD == SW_TRUE;
        params._bBlockInput = _playerMovement == SequencePlayerMovement::Blocked;
        params._bReadInput  = params._bBlockInput || _bSkippable == SW_TRUE || _bAllowFastForward == SW_TRUE;
        _cutscene.acquire( params, _sequencePath.path() );
    }

    bool SequencePlayerComponent::readCutsceneInput()
    {
        const optional<CutsceneControl::Input> input = _cutscene.readInput( getOwner() );
        if ( input.has_value() == false )
            return false;
        if ( _bSkippable == SW_TRUE && input->_bSkip )
        {
            if ( _bRemoteDriven == SW_FALSE )
                return true;
            _bSkipRequested = SW_TRUE;
        }
        // 원격 재생의 상태는 서버 것이다. 로컬 입력은 건너뛰기 요청만 남기고 속도를 바꾸지 않는다(언리얼 컷씬 스킵도 서버 권한 RPC 다).
        if ( _bRemoteDriven == SW_TRUE )
            return false;
        // 배율을 곱한 속도를 걸고, 놓으면 컴포넌트의 속도로 돌아온다(방향 · 왕복 표지는 플레이어가 그대로 든다).
        if ( _cutscene.updateFastForward( input->_bFastForward && _bAllowFastForward == SW_TRUE, _sequencePath.path() ) )
            (void)_player.setPlayRate( _playRate * _cutscene.getRateScale() ); // 거절되면 플레이어가 오류를 남기고 지금 속도를 둔다
        return false;
    }

    void SequencePlayerComponent::applyConfine()
    {
        if ( _playerMovement != SequencePlayerMovement::Confined || _player.isPlaying() == false )
            return;
        GameObjectManager* pManager      = findMutableManager();
        GameObject*        pTarget       = pManager != nullptr ? pManager->resolveGameObject( _confineTarget ) : nullptr;
        const GameObject*  pCenter       = pManager != nullptr ? pManager->resolveGameObject( _confineCenter ) : nullptr;
        SceneComponent*    pScene        = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        const bool         bCenterPlaced = pCenter != nullptr && pCenter->getPrimarySceneComponent() != nullptr;
        if ( pScene == nullptr || bCenterPlaced == false )
            return;
        // 바닥 평면의 원이다(반지름 칸) — 다른 모양으로 가두려면 그 씬에 막는 콜라이더를 둔다(언리얼 BlockingVolume 자리).
        const float3  center   = pCenter->getPrimarySceneComponent()->getWorldPosition();
        const float3  position = pScene->getWorldPosition();
        const float32 dx       = position._x - center._x;
        const float32 dz       = position._z - center._z;
        const float32 distance = MathUtil::sqrt( dx * dx + dz * dz );
        if ( distance <= _confineRadius )
            return;
        // 경계에서 멈춘다 — 이어진 움직임으로 옮겨(`setWorldPosition`, 순간이동이 아니다) 물리 · 이동 기록이 따라온다.
        const float32 scale = _confineRadius / distance;
        pScene->setWorldPosition( float3{ center._x + dx * scale, position._y, center._z + dz * scale } );
    }

    void SequencePlayerComponent::setLoopMode( LoopMode loopMode )
    {
        _loopMode = loopMode;
        _player.setLoopMode( loopMode );
    }

    bool SequencePlayerComponent::validateBindings()
    {
        vector<uint32> listUnbound;
        SequenceTimelineUtil::collectUnboundBindings( findMutableManager(), _player.getAsset(), makeBindingView(), listUnbound );
        for ( const uint32 bindingID : listUnbound )
        {
            const SequenceBinding* pBinding = _player.getAsset().findBinding( bindingID );
            const utf8*            pName    = pBinding != nullptr ? pBinding->_name.c_str() : "?";
            SW_LOG_ERROR_ID( "SequencePlayer.BindingUnbound", "Sequence '%#' on '%#': binding %# ('%#') is not bound to a live object - the sequence does not play", _sequencePath.c_str(),
                             getOwnerName().c_str(), bindingID, pName );
            SW_DEV_CALL( _sequencePlayback, onPlaybackRecorded( *this, SequenceHistoryType::UnboundBinding, _player.getCurrentFrame(), bindingID, pName, 0 ) );
        }
        return listUnbound.empty();
    }

    void SequencePlayerComponent::endPlayback( SequenceHistoryType type )
    {
        const bool bWasPlaying = _bPlaybackActive == SW_TRUE;
        const bool bHoldsState = _playback.isHolding() || _cutscene.isHolding();
        _bPlaybackActive       = SW_FALSE; // 알리기 전에 내린다 — 들은 쪽이 다시 멈춰도 끝내기가 되돌아 들어오지 않는다
        _pendingStep.reset();
        _bSkipRequested = SW_FALSE; // 끝난 재생의 요청은 다음 재생에 넘기지 않는다
        // 원격 표지도 끝난 재생의 것이다. 서버의 끝보다 로컬 끝(끝 프레임 · 다시 틀기)이 먼저 오면 다음 로컬 재생의 건너뛰기가 서버 요청으로만 남았다.
        if ( bWasPlaying )
            _bRemoteDriven = SW_FALSE;
        if ( bWasPlaying == false && bHoldsState == false )
            return;
        if ( _bTimelineOnly == SW_TRUE )
        {
            // 아무것도 적용하지 않았다 — 되돌리거나 풀 것이 없다. 씬의 컷은 적용하는 재생의 것이라 풀지 않는다.
            const int32 endFrame = _player.getCurrentFrame();
            if ( type != SequenceHistoryType::Finished )
                _player.stop();
            SW_DEV_CALL( _sequencePlayback, onPlaybackRecorded( *this, type, endFrame, kSequenceNoBinding, _sequencePath.path(), 0 ) );
            if ( type == SequenceHistoryType::Finished )
                _finishedMulticast.broadcast();
            return;
        }
        const SequenceAsset& asset = _player.getAsset();
        const int32          frame = _player.getCurrentFrame();

        // 컷이 덮던 중에 끝나면 시네마틱 끝을 알린다 — 듣는 쪽이 게임 카메라로 섞어 나온다. 끝내기 전의 프레임으로 본다.
        const SequenceTrackItem*     pCoveringCut = bWasPlaying ? asset.findCameraCut( frame ) : nullptr;
        vector<SequenceCameraSignal> listSignal;
        if ( pCoveringCut != nullptr )
        {
            SequenceCameraSignal signal;
            signal._item  = *pCoveringCut;
            signal._blend = asset._cameraBlendOut;
            signal._type  = SequenceCameraSignalType::CinematicEnd;
            listSignal.push_back( signal );
        }
        broadcastCameraSignals( listSignal ); // 컷 카메라가 아직 살아 있을 때 알린다(듣는 쪽이 그 화면에서 섞는다)
        if ( bWasPlaying && _bPlaybackActive == SW_FALSE )
        {
            SequenceCameraSignal endSignal;
            endSignal._type = SequenceCameraSignalType::PlaybackEnd;
            _cameraSignalMulticast.broadcast( endSignal ); // 컷이 덮지 않은 때 끝나도 예고한 것(대기 뷰)을 거둔다. 항목이 없는 신호라 기록에 남기지 않는다
        }
        // 신호를 들은 쪽이 다시 틀었으면 그 시작이 앞 재생의 것을 이미 거뒀다. 지금 쥔 것은 새 재생의 것이라 놓지 않는다.
        if ( _bPlaybackActive == SW_FALSE )
        {
            if ( _cutscene.getRateScale() != 1.0f )
                (void)_player.setPlayRate( _playRate ); // 빨리감기를 놓은 속도다(거절되면 플레이어가 오류를 남긴다)
            _cutscene.release();
            // 정상 끝(끝 프레임 · 건너뛰기)은 위치를 끝에 둔다(언리얼 OnFinished · GoToEndAndStop) — 멈춤(Stop)만 처음으로 되감는다.
            if ( type != SequenceHistoryType::Finished )
                _player.stop();
            _playback.release( makePlaybackContext() );
        }
        if ( bWasPlaying == false )
            return;
        SW_DEV_CALL( _sequencePlayback, onPlaybackRecorded( *this, type, frame, kSequenceNoBinding, _sequencePath.path(), 0 ) );
        if ( type == SequenceHistoryType::Finished )
            _finishedMulticast.broadcast(); // 마지막 — 듣는 쪽이 다른 시퀀스를 틀어도 이 끝내기는 이미 마쳤다
    }

    void SequencePlayerComponent::pause()
    {
        _player.pause();
    }

    void SequencePlayerComponent::resume()
    {
        _player.resume();
    }

    void SequencePlayerComponent::copyTimelineFrom( const SequencePlayerComponent& source )
    {
        setSequence( source._player.getAsset() ); // 파일 경로가 아니라 열린 시퀀스를 옮긴다 — 경로를 옮기면 시작(onBeginPlay)이 다시 열며 재생을 끝낸다
        _listBinding.clear();
        _framesPerSecond = source._framesPerSecond;
        _playRate        = source._playRate;
        _loopMode        = source._loopMode;
        _playerMovement  = SequencePlayerMovement::Free;
        _bAutoPlay       = SW_FALSE;
        _bTimelineOnly   = SW_TRUE;
    }

    void SequencePlayerComponent::setSequence( const SequenceAsset& asset )
    {
        endPlayback( SequenceHistoryType::Stopped );
        _player.setAsset( asset );
    }

    void SequencePlayerComponent::setBinding( uint32 bindingID, GameObjectHandle object )
    {
        // 0 은 "바인딩 없음" 이라 시퀀스의 어느 바인딩도 이 칸을 찾지 않는다. 받으면 쓸 수 없는 칸이 표에 남는다.
        if ( bindingID == kSequenceNoBinding )
        {
            SW_LOG_ERROR_ID( "SequencePlayer.BindingIDNone", "바인딩 id 0(바인딩 없음)에는 오브젝트를 묶을 수 없다" );
            return;
        }
        for ( auto it = _listBinding.begin(); it != _listBinding.end(); ++it )
        {
            if ( it->_binding != bindingID )
                continue;
            if ( object.isValid() )
                it->_object = object;
            else
                _listBinding.erase( it );
            return;
        }
        if ( object.isValid() == false )
            return;
        SequenceBindingSlot slot;
        slot._binding = bindingID;
        slot._object  = object;
        _listBinding.push_back( slot );
    }

    SequenceBindingView SequencePlayerComponent::makeBindingView() const
    {
        return _playback.makeBindingView( makePlaybackContext() );
    }

    SequencePlayback::Context SequencePlayerComponent::makePlaybackContext() const
    {
        return SequencePlayback::Context{ findMutableManager(), _player.getAsset(), _listBinding, _player.getFramesPerSecond(), _player.getPlayRate() };
    }

    GameObject* SequencePlayerComponent::findBoundObject( uint32 bindingID ) const
    {
        return SequenceTimelineUtil::findTarget( findMutableManager(), makeBindingView(), bindingID );
    }

    Subscription SequencePlayerComponent::registerSequenceEvent( const OnSequenceEventDelegate& delegate )
    {
        return _sequenceEventMulticast.add( delegate );
    }

    Subscription SequencePlayerComponent::registerCameraSignal( const OnSequenceCameraSignalDelegate& delegate )
    {
        return _cameraSignalMulticast.add( delegate );
    }

    Subscription SequencePlayerComponent::registerFinished( const OnSequenceFinishedDelegate& delegate )
    {
        return _finishedMulticast.add( delegate );
    }

    void SequencePlayerComponent::broadcastCameraSignals( vector<SequenceCameraSignal>& inoutListSignal )
    {
        if ( inoutListSignal.empty() )
            return;
        const SequenceBindingView view  = makeBindingView();
        const int32               frame = _player.getCurrentFrame();
        // 프레임 칸은 모두 같은 식으로 벽시계 초가 된다. 2 배속이면 대기 뷰 · 흔들림 · 컷 섞임이 모두 반 시간이다.
        const auto toWallSeconds = [this]( int32 frames )
        { return SequenceTimelineUtil::toWallSeconds( frames, _player.getFramesPerSecond(), _player.getPlayRate() ); };
        for ( SequenceCameraSignal& signal : inoutListSignal )
        {
            signal._secondsUntil = static_cast<float32>( toWallSeconds( signal._framesUntil ).toSeconds() );
            signal._duration     = toWallSeconds( signal._item.getFrameCount() );
            if ( signal._type == SequenceCameraSignalType::CutBegin )
                signal._blend = toWallSeconds( signal._blendFrames );
            signal._target = view.findHandle( signal._item._binding );
            SW_DEV_CALL( _sequencePlayback, onPlaybackRecorded( *this, SequenceHistoryType::CameraSignal, frame, signal._item._binding, signal._item._name, static_cast<uint8>( signal._type ) ) );
        }
        for ( const SequenceCameraSignal& signal : inoutListSignal )
        {
            _cameraSignalMulticast.broadcast( signal );
        }
    }

    void SequencePlayerComponent::applyTimeline( const SequencePlaybackStep& step )
    {
        if ( _bTimelineOnly == SW_TRUE )
            return;
        const SequencePlayback::Context context = makePlaybackContext();
        if ( context._pManager == nullptr )
            return;

        const SequencePlayback::AppliedItems applied = _playback.apply( context, step, this );
        for ( const SequenceTrackItem* pItem : applied._listEnteredSpan )
        {
            SW_DEV_CALL( _sequencePlayback, onPlaybackRecorded( *this, SequenceHistoryType::Span, _player.getCurrentFrame(), pItem->_binding, pItem->_name, 0 ) );
        }

        // 알림은 모두 사본으로 한다. 지난 항목은 플레이어가 가진 에셋의 원소라, 카메라 신호나 이벤트를 들은 쪽이 다른 시퀀스를 설정하면(`setSequence`) 포인터가 무효가 된다.
        const SequenceBindingView view = _playback.makeBindingView( context );
        vector<FiredEvent>        listEvent;
        listEvent.reserve( applied._listCrossedEvent.size() );
        for ( const SequenceTrackItem* pItem : applied._listCrossedEvent )
        {
            FiredEvent event;
            event._item   = *pItem;
            event._target = view.findHandle( pItem->_binding );
            listEvent.push_back( std::move( event ) );
        }
        // 카메라 신호는 듣는 쪽이 있거나 기록할 때만 모은다.
        bool bCollectSignals = _cameraSignalMulticast.isBound();
        SW_DEV_CALL( _sequencePlayback, onCameraSignalsCollecting( bCollectSignals ) );
        if ( bCollectSignals )
        {
            vector<SequenceCameraSignal> listSignal;
            SequenceTimelineUtil::collectPlaybackCameraSignals( _player.getAsset(), step, listSignal );
            broadcastCameraSignals( listSignal );
        }
        for ( const FiredEvent& event : listEvent )
        {
            SW_DEV_CALL( _sequencePlayback, onPlaybackRecorded( *this, SequenceHistoryType::Event, step._frame, event._item._binding, event._item._name, 0 ) );
        }
        for ( const FiredEvent& event : listEvent )
        {
            _sequenceEventMulticast.broadcast( event );
        }
    }

    SequencePlayerComponent::CutsceneControl::CutsceneControl()
        : _hudHide{}
        , _cutsceneLayer{}
        , _cutsceneBlock{}
        , _rateScale{ 1.0f }
    {
    }

    void SequencePlayerComponent::CutsceneControl::acquire( const Params& params, const string& sequencePath )
    {
        // HUD 를 숨기는 일은 레이어 숨김 창구(구현은 UI 시스템)가 한다. 창구가 없으면(전용 서버) 가릴 화면도 없다.
        IUILayerVisibility* pLayerVisibility = engine::EngineScopeUtil::findSubsystem<IUILayerVisibility>();
        if ( params._bHideHUD && pLayerVisibility != nullptr )
            _hudHide = pLayerVisibility->addLayerHideRequest( UILayerMask::HUD );
        InputSubsystem* pInput = params._bReadInput ? engine::EngineScopeUtil::findSubsystem<InputSubsystem>() : nullptr;
        if ( pInput == nullptr )
            return; // 쓸 입력이 없거나 입력이 없는 구성이다(전용 서버 · 하네스)
        // 컷씬 레이어는 엔진 맵이다(포토 모드 맵과 같은 꼴 — 게임마다 액션을 더하지 않는다). 처음 쓸 때 사용자마다의 맵에 더한다.
        const hashed_string layerName( CutsceneInputActions::Layer::kCutscene );
        for ( uint32 userIndex = 0; userIndex < pInput->getUsers().getCount(); ++userIndex )
        {
            InputMap* const pInputMap = pInput->getUsers().findMap( userIndex );
            if ( pInputMap == nullptr || pInputMap->getDef().hasLayer( layerName ) )
                continue;
            // 씬 전환이 붙들어 둔 맵이다(`ScenePreloadSet`) — 첫 컷씬의 프레임이 파일을 읽지 않는다.
            const EngineDefaultAssets* const pDefaults = engine::EngineScopeUtil::findSubsystem<EngineDefaultAssets>();
            const shared_ptr<const InputMap> pShared   = pDefaults != nullptr ? SharedAssetCache<InputMap>::load( pDefaults->_cutsceneInputMap.get() ).snapshot() : nullptr;
            const bool                       bAppended = pShared != nullptr && pInputMap->appendMap( *pShared );
            if ( bAppended == false )
            {
                SW_LOG_ERROR_ID( "SequencePlayer.CutsceneInputMap", "Cutscene input map could not be added to the player's map - '%#' plays without blocking, skip or fast forward",
                                 sequencePath.c_str() );
                return;
            }
        }
        // 컷씬 레이어는 늘 켜지는 덧층(alwaysOn — cutscene.input.xml)이라 켜기만 하면 건너뛰기 · 빨리감기가 듣는다. 레이어 스택은 문맥 바꾸기라(스택에 무엇이 있으면 스택 밖 레이어가 꺼진다)
        // 막지 않는 재생(Free · Confined)이 스택에 올리면 게임 이동 레이어까지 꺼져 플레이어가 서 버렸다. 막기(Blocked)만 스택에 올려 아래 레이어(이동 · 시선 · 게임 동작)를 막는다.
        // 일시정지 · 메뉴는 UI 맵이라 막히지 않는다. 언리얼 Enhanced Input 의 매핑 문맥 더하기(우선순위 덧층)와 같은 자리다.
        _cutsceneLayer = pInput->getUsers().enableSharedLayer( layerName );
        if ( params._bBlockInput )
            _cutsceneBlock = pInput->getUsers().pushSharedLayer( layerName, true );
    }

    void SequencePlayerComponent::CutsceneControl::release()
    {
        _hudHide.reset();
        _cutsceneBlock.reset();
        _cutsceneLayer.reset();
        _rateScale = 1.0f;
    }

    optional<SequencePlayerComponent::CutsceneControl::Input> SequencePlayerComponent::CutsceneControl::readInput( const GameObject& owner ) const
    {
        if ( _cutsceneLayer.isActive() == false )
            return nullopt;
        // 게임이 멈춘 동안(일시정지 메뉴 — 게임 시간과 같은 원천)은 컷씬 입력도 쉰다. 재생도 멈춘 시간으로 서 있다가 재개하면 그 자리부터 이어 간다.
        const GameTimeScaleSubsystem* pTimeScale   = engine::EngineScopeUtil::findSubsystem<GameTimeScaleSubsystem>();
        InputSubsystem*               pInput       = engine::EngineScopeUtil::findSubsystem<InputSubsystem>();
        const GameObjectManager*      pManager     = owner.getManager();
        const bool                    bClockHeld   = pManager != nullptr && pManager->getTimeClocks().computeScale( owner.getTimeClock() ) <= 0.0f;
        const bool                    bTimeStopped = ( pTimeScale != nullptr && pTimeScale->get() <= 0.0f ) || bClockHeld;
        if ( pInput == nullptr || bTimeStopped )
            return nullopt;
        // 한 화면의 누구나 넘기고 빨리 감는다(막기도 모두에게 걸린다).
        static const hashed_string s_skipAction( CutsceneInputActions::kSkip ); // 컷씬 동안 틱마다 묻는다
        static const hashed_string s_fastForwardAction( CutsceneInputActions::kFastForward );
        optional<Input>            input{ std::in_place };
        for ( uint32 userIndex = 0; userIndex < pInput->getUsers().getCount(); ++userIndex )
        {
            const InputMap* const pInputMap = pInput->getUsers().findMap( userIndex );
            if ( pInputMap == nullptr )
                continue;
            input->_bSkip        = input->_bSkip || pInputMap->wasActionTriggered( s_skipAction );
            input->_bFastForward = input->_bFastForward || pInputMap->isActionDown( s_fastForwardAction );
        }
        return input;
    }

    bool SequencePlayerComponent::CutsceneControl::updateFastForward( bool bHeld, const string& sequencePath )
    {
        float32 rateScale = 1.0f;
        if ( bHeld )
        {
            const EngineConfig* pConfig = engine::EngineScopeUtil::findSubsystem<EngineConfig>();
            if ( pConfig == nullptr )
            {
                SW_LOG_ERROR_ID( "SequencePlayer.FastForwardNoConfig", "Fast forward needs EngineConfig _sequencer._fastForwardRate - '%#' keeps its rate", sequencePath.c_str() );
                return false;
            }
            rateScale = pConfig->_sequencer._fastForwardRate;
        }
        const bool bChanged = rateScale != _rateScale;
        _rateScale          = rateScale;
        return bChanged;
    }
} // namespace sw
