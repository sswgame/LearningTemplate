#include "pch.h"

#include "Dev/Tools/Client/Animation/AnimationRewindRecorder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Component/SpriteAnimatorComponent.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Scene/IAnimationFrameListener.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    /**
     * @brief `-gv_animationRewind=1` — 애니메이션 되감기 기록을 켭니다(기본 꺼짐). 콘솔 `anim.rewind on|off` · 에디터 Animation Rewind 패널도 이것을 바꿉니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_animationRewind, 0, "Record animation rewind history (poses, graph state, notifies, curves, root motion)" );
    /** @brief `-gv_animationRewindSeconds=<초>` — 되감기 기록이 남기는 시간입니다. */
    SW_TEST_GLOBAL_VARIABLE( float32, gv_animationRewindSeconds, 10.0f, "Seconds of animation rewind history kept per skeletalMesh" );

    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAnimationRewindField{};
        template <>
        constexpr PrivateField<&AnimationSubsystem::_frameIndex> kAnimationRewindField<struct FrameIndex>{};
        template <>
        constexpr PrivateField<&AnimationSubsystem::_componentActive> kAnimationRewindField<struct ActiveComponents>{};
        template <>
        constexpr PrivateField<&AnimationSubsystem::_pManager> kAnimationRewindField<struct Manager>{};
        template <>
        constexpr PrivateField<&AnimationSubsystem::_listAnimationListener> kAnimationRewindField<struct FrameListeners>{};

        struct AnimationRewindRecorderInternal
        {
            static constexpr float32 kQuantizeMax = 32767.0f; ///< int16 로 양자화한다

            /** @brief 기록 창 길이의 하한입니다. 기본값은 `gv_animationRewindSeconds` 하나다. */
            static constexpr Duration kMinRecordSpan = Duration::fromMilliseconds( 100 );
            static Duration           clampSpan( Duration window ) { return window < kMinRecordSpan ? kMinRecordSpan : window; }

            /** @brief 본 하나가 차지하는 바이트입니다(회전 넷 + 이동 셋, 스케일을 실으면 셋 더 — 모두 int16). */
            static constexpr uint32 kRotationTranslationBytes = 7 * sizeof( int16 );
            static constexpr uint32 kScaleBytes               = 3 * sizeof( int16 );
            /** @brief 프레임 머리 · 상태의 대략 바이트(진단 표시용)입니다. */
            static constexpr uint64 kFrameOverheadBytes = sizeof( AnimationRewindRecorder::Frame );

            static uint64 computeFrameBytes( const AnimationRewindRecorder::Frame& frame )
            {
                uint64 layerBytes = frame._state._listLayer.size() * sizeof( AnimationDebugLayer );
                for ( const AnimationDebugLayer& layer : frame._state._listLayer )
                {
                    layerBytes += layer._listClip.size() * sizeof( AnimationDebugClip );
                }
                return kFrameOverheadBytes + frame._poseByte.size() + layerBytes + ( frame._state._listNotify.size() + frame._state._listCurveName.size() ) * sizeof( hashed_string ) +
                       frame._state._listCurveValue.size() * sizeof( float32 );
            }

            static int16 quantize( float32 value, float32 range )
            {
                if ( range <= 0.0f )
                    return 0;
                const float32 normalized = MathUtil::clamp( value / range, -1.0f, 1.0f );
                return MathUtil::roundToInt<int16>( normalized * kQuantizeMax );
            }

            static float32 dequantize( int16 value, float32 range ) { return static_cast<float32>( value ) / kQuantizeMax * range; }

            /** @brief 디버그 섹션 `animrewind` 의 순서입니다(`sequence` 바로 뒤). */
            static constexpr int32 kSectionOrder = 295;

            /** @brief 활성 씬의 애니메이션 시스템입니다(없으면 nullptr). */
            static AnimationSubsystem* findActiveAnimationSystem() { return ISceneSubsystem::findSceneSubsystem<AnimationSubsystem>( engine::ActiveSceneUtil::findActiveObjectManager() ); }

            /** @brief 활성 씬 애니메이션 시스템의 되감기 기록기입니다(씬 · 관찰자가 없으면 nullptr). */
            static AnimationRewindRecorder* findActiveRewind()
            {
                AnimationSubsystem* const pSystem = findActiveAnimationSystem();
                return pSystem != nullptr ? AnimationRewindRecorder::find( *pSystem ) : nullptr;
            }

            /** @brief 되감기 상태 한 줄입니다. */
            static string describeRewind( const AnimationRewindRecorder& rewind )
            {
                fixed_string<constant::buffer::kMax64> history;
                formatstring( history, "%# s", static_cast<float32>( rewind.getLatestTime() - rewind.getEarliestTime() ) );
                StringBuilder<constant::buffer::kMax256> line;
                line.appendFormat( "rewind %#, window %# s, %# tracks, %#, history %#", AnimationRewindRecorder::isRecordingRequested() ? "on" : "off",
                                   to_string( AnimationRewindRecorder::getRequestedWindowSeconds().toSecondsFloat32() ), static_cast<uint32>( rewind.getTracks().size() ),
                                   StringUtil::formatByteSize( rewind.getByteCount() ).c_str(), history.c_str() );
                if ( rewind.isScrubbing() )
                    line.appendFormat( ", scrubbing %# s ago", static_cast<float32>( rewind.getLatestTime() - rewind.getScrubTime() ) );
                return line.toString();
            }

            static DevCommandResult runAnimationRewind( const vector<string>& listArgument )
            {
                if ( listArgument.size() == 1 )
                {
                    bool bOn = false;
                    if ( StringUtil::tryParseBool( listArgument[0], bOn ) == false )
                        return DevCommandFailure::invalidArguments();
                    AnimationRewindRecorder::setRecordingRequested( bOn );
                }
                const AnimationRewindRecorder* pRewind = findActiveRewind();
                if ( pRewind != nullptr )
                    return DevCommandReply::ok( describeRewind( *pRewind ) );
                return DevCommandReply::ok( AnimationRewindRecorder::isRecordingRequested() ? "rewind on (no active scene)" : "rewind off (no active scene)" );
            }

            /**
             * @brief 디버그 섹션 `animrewind` — 기록 상태 한 줄과 대상(`debug.target` · 에디터 선택) 이름의 트랙(없으면 첫 트랙)의 프레임 수 · 마지막 프레임 번호.
             * @details 되감기 조작은 에디터 Animation Rewind 창 · `anim.rewind.scrub` 이고, 여기는 다른 디버그 섹션과 같은 대상 · 같은 표에서 읽기만 한다.
             */
            static void writeSection( DebugHUDSectionWriter& writer )
            {
                const AnimationRewindRecorder* pRewind = findActiveRewind();
                if ( pRewind == nullptr )
                {
                    writer.addLine( "rewind", AnimationRewindRecorder::isRecordingRequested() ? "on (no active scene)" : "off (anim.rewind on)" );
                    return;
                }
                writer.addLine( "rewind", describeRewind( *pRewind ) );
                const vector<AnimationRewindRecorder::Track>& listTrack = pRewind->getTracks();
                if ( listTrack.empty() )
                    return;
                const DebugHUDRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<DebugHUDRegistrySubsystem>();
                const GameObjectHandle                 target    = pRegistry != nullptr ? pRegistry->getTarget() : GameObjectHandle{};
                const AnimationRewindRecorder::Track*  pTrack    = listTrack.data();
                for ( const AnimationRewindRecorder::Track& track : listTrack )
                {
                    if ( target.isValid() && track._target.objectID() == target.objectID() )
                    {
                        pTrack = &track;
                        break;
                    }
                }
                writer.addLine( "track", pTrack->_label );
                writer.addLine( "frames", to_string( pTrack->_count ) );
                if ( pTrack->_count > 0 )
                    writer.addLine( "latest frame", to_string( pTrack->getFrame( pTrack->_count - 1 )._frameIndex ) );
            }

            static DevCommandResult runAnimationRewindSeconds( const vector<string>& listArgument )
            {
                float32    seconds                 = 0.0f;
                const bool bInvalidWindowArguments = DevCommandRegistrySubsystem::readPositiveFloatArgument( listArgument[0], seconds ) == false;
                if ( bInvalidWindowArguments )
                    return DevCommandFailure::invalidArguments();
                AnimationRewindRecorder::setRequestedWindowSeconds( Duration::fromSeconds( seconds ) );
                return DevCommandReply::okFormat( "rewind window = %# s", AnimationRewindRecorder::getRequestedWindowSeconds().toSecondsFloat32() );
            }

            static DevCommandResult runAnimationRewindScrub( const vector<string>& listArgument )
            {
                AnimationSubsystem* pSystem = findActiveAnimationSystem();
                if ( pSystem == nullptr )
                    return DevCommandFailure::noActiveScene();
                AnimationRewindRecorder* const pRewind = AnimationRewindRecorder::find( *pSystem );
                if ( pRewind == nullptr )
                    return DevCommandFailure::make( "the active scene's animation system has no rewind observer" );
                AnimationRewindRecorder& rewind = *pRewind;
                if ( listArgument.size() == 1 && StringUtil::equals( listArgument[0], "resume", TextCase::IgnoreCase ) )
                {
                    rewind.clearScrub();
                    return DevCommandReply::ok( describeRewind( rewind ) );
                }
                float32    secondsAgo              = 0.0f;
                const bool bInvalidRewindArguments = DevCommandRegistrySubsystem::readFloatArgument( listArgument[0], 0.0f, MathUtil::kMaxFloat, secondsAgo ) == false;
                if ( bInvalidRewindArguments )
                    return DevCommandFailure::invalidArguments();
                if ( rewind.getTracks().empty() )
                    return DevCommandFailure::make( "nothing recorded - turn on with 'anim.rewind on'" );
                rewind.setScrubTime( rewind.getLatestTime() - static_cast<float64>( secondsAgo ) );
                return DevCommandReply::ok( describeRewind( rewind ) );
            }
        };

        /**
         * @class AnimationRewindListener
         * @brief 애니메이션 시스템 하나에 붙는 되감기 관찰자입니다(`AnimationFrameListenerRegistration`). 평가 앞에서 요청을 따르고 되감는 동안에는 평가 대신 기록된 포즈 · 상태를 걸며,
         *        평가 뒤에 이번 프레임을 기록합니다.
         */
        class AnimationRewindListener final : public IAnimationFrameListener
        {
        public:
            static constexpr const utf8* kListenerName = "AnimationRewind";

            AnimationRewindListener()
                : _recorder{}
                , _scratchPose{}
                , _listHandleScratch{}
                , _bApplied{ SW_FALSE }
            {
            }

            const utf8* getListenerName() const override { return kListenerName; }

            bool tryReplaceEvaluation( AnimationSubsystem& system ) override
            {
                // 요청(콘솔 · 패널 · -gv_animationRewind)을 따르고, 되감는 동안에는 평가 대신 기록된 포즈를 건다.
                _recorder.syncWithRequest();
                if ( _recorder.isScrubbing() )
                {
                    applyScrub( system );
                    return true;
                }
                if ( _bApplied == SW_TRUE )
                {
                    // 되감기가 끝났다 — 걸어 둔 포즈를 지금 상태로 다시 만든다(쉬던 유닛도).
                    _bApplied = SW_FALSE;
                    for ( SkeletalMeshComponent* pSkeletalMesh : system.getSkeletalMeshes() )
                    {
                        pSkeletalMesh->markPoseDirty();
                    }
                }
                return false;
            }

            void onEvaluated( AnimationSubsystem& system, float32 deltaSeconds ) override
            {
                record( system );
                _recorder.endFrame( deltaSeconds );
            }

            bool isReplacingEvaluation() const override { return _recorder.isScrubbing(); }

            AnimationRewindRecorder& getRecorder() { return _recorder; }

        private:
            /** @brief 이번 프레임을 기록합니다. 일한 유닛(포즈와 상태)과, 상태만 남기는 되감기 대상을 기록합니다. */
            void record( AnimationSubsystem& system )
            {
                if ( _recorder.isEnabled() == false )
                    return;
                SW_PROFILE_SCOPE( "GT.Animation.rewindRecord" );
                const uint64 frameIndex = kAnimationRewindField<FrameIndex>.read( system );
                for ( const SkeletalMeshComponent* pSkeletalMesh : kAnimationRewindField<ActiveComponents>.read( system ).getSkeletalMeshes() )
                {
                    _recorder.recordMesh( *pSkeletalMesh, frameIndex );
                }
                AnimationDebugState state;
                kAnimationRewindField<Manager>.read( system )->forEachActiveRegistered<SpriteAnimatorComponent>( _listHandleScratch, [this, &state, frameIndex]( SpriteAnimatorComponent& animator )
                {
                    if ( animator.isPlaying() == false )
                        return;
                    state.reset();
                    animator.collectDebugState( state );
                    _recorder.recordState( animator, AnimationRewindType::Sprite, state, frameIndex );
                } );
            }

            /** @brief 되감는 동안 기록된 포즈를 유닛마다, 기록된 상태를 스프라이트 애니메이터마다 적용합니다(평가하지 않습니다). */
            void applyScrub( AnimationSubsystem& system )
            {
                const float64 scrubTime = _recorder.getScrubTime();
                for ( SkeletalMeshComponent* pSkeletalMesh : system.getSkeletalMeshes() )
                {
                    const AnimationRewindRecorder::Track* pTrack = _recorder.findTrack( pSkeletalMesh->getHandle() );
                    const AnimationRewindRecorder::Frame* pFrame = ( pTrack != nullptr ) ? pTrack->findFrame( scrubTime ) : nullptr;
                    if ( pFrame == nullptr || pFrame->_boneCount == 0 )
                        continue;
                    AnimationRewindRecorder::decodePose( *pFrame, _scratchPose );
                    _scratchPose.setSegmentScales( pTrack->_listSegmentScale );
                    if ( pSkeletalMesh->applyRewindPose( _scratchPose ) )
                        _bApplied = SW_TRUE;
                }
                kAnimationRewindField<Manager>.read( system )->forEachActiveRegistered<SpriteAnimatorComponent>( _listHandleScratch, [this, scrubTime]( SpriteAnimatorComponent& animator )
                {
                    if ( animator.isPlaying() == false )
                        return;
                    const AnimationRewindRecorder::Track* pTrack = _recorder.findTrack( animator.getHandle() );
                    const AnimationRewindRecorder::Frame* pFrame = ( pTrack != nullptr ) ? pTrack->findFrame( scrubTime ) : nullptr;
                    if ( pFrame != nullptr )
                        animator.applyDebugState( pFrame->_state );
                } );
            }

        private:
            AnimationRewindRecorder _recorder;
            Pose                    _scratchPose;       ///< 되감기 포즈를 해석할 임시 포즈다(재사용)
            vector<ComponentHandle> _listHandleScratch; ///< 스프라이트 애니메이터 순회의 핸들 사본이다(재사용)
            uint8                   _bApplied : 1;      ///< 지난 프레임에 되감기 포즈를 적용했다는 표시다. 되감기가 끝나면 다시 평가하게 한다
        };

        unique_ptr<IAnimationFrameListener> createRewindListener()
        {
            return make_unique<AnimationRewindListener>();
        }
    } // namespace

    const AnimationRewindRecorder::Frame* AnimationRewindRecorder::Track::findFrame( float64 time ) const
    {
        if ( _count == 0 )
            return nullptr;
        // 시간 순 고리 — 이분 탐색으로 time 이하의 마지막을 찾는다.
        uint32 low  = 0;
        uint32 high = _count;
        while ( low < high )
        {
            const uint32 middle = ( low + high ) / 2;
            if ( getFrame( middle )._time <= time )
                low = middle + 1;
            else
                high = middle;
        }
        return &getFrame( low > 0 ? low - 1 : 0 );
    }

    SW_STATIC_REGISTRATION( AnimationFrameListenerRegistration, AnimationRewind, AnimationRewindListener::kListenerName, &createRewindListener );

    AnimationRewindRecorder* AnimationRewindRecorder::find( AnimationSubsystem& system )
    {
        for ( const unique_ptr<IAnimationFrameListener>& pListener : kAnimationRewindField<FrameListeners>.read( system ) )
        {
            if ( StringUtil::equals( pListener->getListenerName(), AnimationRewindListener::kListenerName ) )
                return &static_cast<AnimationRewindListener*>( pListener.get() )->getRecorder(); // 이 이름은 이 파일의 등록만 쓴다
        }
        return nullptr;
    }

    const AnimationRewindRecorder* AnimationRewindRecorder::find( const AnimationSubsystem& system )
    {
        return find( const_cast<AnimationSubsystem&>( system ) ); // 관찰자 찾기는 시스템을 바꾸지 않는다 — 몸통은 하나다
    }

    AnimationRewindRecorder::AnimationRewindRecorder()
        : _listTrack{}
        , _mapTrackIndex{}
        , _byteCount{ 0 }
        , _clock{ 0.0 }
        , _scrubTime{ 0.0 }
        , _window{ AnimationRewindRecorderInternal::clampSpan( getRequestedWindowSeconds() ) }
        , _bEnabled{ SW_FALSE }
        , _bScrubbing{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void AnimationRewindRecorder::setRecordingRequested( bool bRecord )
    {
        gv_animationRewind = bRecord ? 1 : 0;
    }

    bool AnimationRewindRecorder::isRecordingRequested()
    {
        return gv_animationRewind != 0;
    }

    void AnimationRewindRecorder::setRequestedWindowSeconds( Duration seconds )
    {
        gv_animationRewindSeconds = AnimationRewindRecorderInternal::clampSpan( seconds ).toSecondsFloat32();
    }

    Duration AnimationRewindRecorder::getRequestedWindowSeconds()
    {
        return Duration::fromSeconds( static_cast<float32>( gv_animationRewindSeconds ) );
    }

    void AnimationRewindRecorder::syncWithRequest()
    {
        const bool bRequested = isRecordingRequested();
        if ( bRequested != isEnabled() )
            setEnabled( bRequested );
        const Duration requestedSeconds = AnimationRewindRecorderInternal::clampSpan( getRequestedWindowSeconds() );
        if ( requestedSeconds != _window )
            setWindowSeconds( requestedSeconds );
    }

    void AnimationRewindRecorder::endFrame( float32 deltaSeconds )
    {
        if ( _bEnabled == SW_FALSE )
            return;
        trimToSpan();
        _clock += static_cast<float64>( deltaSeconds );
    }

    void AnimationRewindRecorder::setEnabled( bool bEnabled )
    {
        _bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
        if ( bEnabled == false )
            clear();
    }

    void AnimationRewindRecorder::setWindowSeconds( Duration seconds )
    {
        _window = AnimationRewindRecorderInternal::clampSpan( seconds );
        trimToSpan();
    }

    AnimationRewindRecorder::Track& AnimationRewindRecorder::getOrCreateTrack( const Component& target, AnimationRewindType type )
    {
        const ComponentHandle handle  = target.getHandle();
        const auto            foundIt = _mapTrackIndex.find( handle );
        if ( foundIt != _mapTrackIndex.end() )
            return _listTrack[foundIt->second];
        Track track{};
        track._target = handle;
        track._type   = type;
        track._label  = string( target.getOwnerName().c_str() );
        _mapTrackIndex.emplace( handle, static_cast<uint32>( _listTrack.size() ) );
        _listTrack.push_back( std::move( track ) );
        return _listTrack.back();
    }

    AnimationRewindRecorder::Frame& AnimationRewindRecorder::appendFrame( Track& track )
    {
        // 가장 오래된 프레임이 창 밖이면 그 자리를 다시 쓴다(용량 · 목록의 할당을 그대로 쓴다). 아니면 고리를 늘린다.
        // 고리가 꽉 찼을 때만 다시 쓴다. 빈 자리가 있는데 다시 쓰면 새 프레임이 살아 있는 범위 밖에 놓여, 버린 옛 프레임이 가장 새 것이 된다.
        const bool bFull          = track._count == track._listFrame.size();
        const bool bOldestExpired = track._count > 0 && _clock - track.getFrame( 0 )._time > _window.toSeconds();
        if ( bFull && bOldestExpired )
        {
            Frame& reused = track._listFrame[track._head];
            _byteCount -= AnimationRewindRecorderInternal::computeFrameBytes( reused ); // 새 내용은 채운 쪽이 더한다
            track._head = ( track._head + 1 ) % static_cast<uint32>( track._listFrame.size() );
            return reused;
        }
        if ( track._count < track._listFrame.size() )
        {
            ++track._count;
            return track._listFrame[( track._head + track._count - 1 ) % track._listFrame.size()];
        }
        // 꽉 찼다 — 순서대로 펴고(머리 = 0) 뒤에 붙인다.
        std::rotate( track._listFrame.begin(), track._listFrame.begin() + track._head, track._listFrame.end() );
        track._head = 0;
        track._listFrame.emplace_back();
        ++track._count;
        return track._listFrame.back();
    }

    void AnimationRewindRecorder::recordMesh( const SkeletalMeshComponent& skeletalMesh, uint64 frameIndex )
    {
        if ( _bEnabled == SW_FALSE || _bScrubbing == SW_TRUE )
            return;
        Track& track = getOrCreateTrack( skeletalMesh, AnimationRewindType::Skeletal );
        if ( track._listParentIndex.size() != skeletalMesh.getSkeleton().getBoneCount() )
            track._listParentIndex = skeletalMesh.getSkeleton().getParentIndices();
        Frame& frame                            = appendFrame( track );
        frame._time                             = _clock;
        frame._frameIndex                       = frameIndex;
        const GameObjectManager* const pManager = skeletalMesh.findManager();
        frame._absoluteMatrix                   = pManager != nullptr ? pManager->getWorldOrigin().toAbsolute( skeletalMesh.getWorldMatrix() ) : skeletalMesh.getWorldMatrix();
        Pose shownPose;
        skeletalMesh.copyLocalPose( shownPose );
        encodePose( shownPose, frame );
        track._listSegmentScale = shownPose.getSegmentScales();
        frame._state.reset();
        skeletalMesh.collectDebugState( frame._state );
        _byteCount += AnimationRewindRecorderInternal::computeFrameBytes( frame );
    }

    void AnimationRewindRecorder::recordState( const Component& target, AnimationRewindType type, const AnimationDebugState& state, uint64 frameIndex )
    {
        if ( _bEnabled == SW_FALSE || _bScrubbing == SW_TRUE )
            return;
        Track& track          = getOrCreateTrack( target, type );
        Frame& frame          = appendFrame( track );
        frame._time           = _clock;
        frame._frameIndex     = frameIndex;
        frame._absoluteMatrix = float4x4::Identity;
        frame._poseByte.clear();
        frame._boneCount = 0;
        frame._state     = state;
        _byteCount += AnimationRewindRecorderInternal::computeFrameBytes( frame );
    }

    void AnimationRewindRecorder::trimToSpan()
    {
        const float64 oldest = _clock - _window.toSeconds();
        for ( Track& track : _listTrack )
        {
            while ( track._count > 0 && track.getFrame( 0 )._time < oldest )
            {
                _byteCount -= AnimationRewindRecorderInternal::computeFrameBytes( track.getFrame( 0 ) );
                track._head = ( track._head + 1 ) % static_cast<uint32>( track._listFrame.size() );
                --track._count;
            }
        }
        const size_t trackCountBefore = _listTrack.size();
        VectorUtil::removeIf( _listTrack, []( const Track& track )
        { return track._count == 0; } );
        if ( _listTrack.size() != trackCountBefore )
            rebuildTrackIndex();
    }

    void AnimationRewindRecorder::rebuildTrackIndex()
    {
        _mapTrackIndex.clear();
        for ( uint32 trackIndex = 0; trackIndex < static_cast<uint32>( _listTrack.size() ); ++trackIndex )
        {
            _mapTrackIndex.emplace( _listTrack[trackIndex]._target, trackIndex );
        }
    }

    void AnimationRewindRecorder::setScrubTime( float64 time )
    {
        _scrubTime  = MathUtil::clamp( time, getEarliestTime(), getLatestTime() );
        _bScrubbing = SW_TRUE;
    }

    float64 AnimationRewindRecorder::getEarliestTime() const
    {
        float64 earliest = _clock;
        for ( const Track& track : _listTrack )
        {
            earliest = MathUtil::min( earliest, track.getFrame( 0 )._time );
        }
        return earliest;
    }

    float64 AnimationRewindRecorder::getLatestTime() const
    {
        float64 latest    = 0.0;
        bool    bAnyFrame = false;
        for ( const Track& track : _listTrack )
        {
            latest    = bAnyFrame ? MathUtil::max( latest, track.getFrame( track._count - 1 )._time ) : track.getFrame( track._count - 1 )._time;
            bAnyFrame = true;
        }
        return bAnyFrame ? latest : _clock;
    }

    const AnimationRewindRecorder::Track* AnimationRewindRecorder::findTrack( const ComponentHandle& target ) const
    {
        const auto foundIt = _mapTrackIndex.find( target );
        return foundIt != _mapTrackIndex.end() ? &_listTrack[foundIt->second] : nullptr;
    }

    void AnimationRewindRecorder::clear()
    {
        _listTrack.clear();
        _mapTrackIndex.clear();
        _byteCount  = 0;
        _bScrubbing = SW_FALSE;
    }

    void AnimationRewindRecorder::encodePose( const Pose& pose, Frame& outFrame )
    {
        const uint32 boneCount = pose.getBoneCount();
        float32      translationRange{ 0.0f };
        float32      scaleRange{ 0.0f };
        bool         bScaled = false;
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const float3& translation = pose.getTranslations()[boneIndex];
            const float3& scale       = pose.getScales()[boneIndex];
            translationRange          = MathUtil::max( translationRange, MathUtil::max( MathUtil::abs( translation._x ), MathUtil::max( MathUtil::abs( translation._y ), MathUtil::abs( translation._z ) ) ) );
            scaleRange                = MathUtil::max( scaleRange, MathUtil::max( MathUtil::abs( scale._x ), MathUtil::max( MathUtil::abs( scale._y ), MathUtil::abs( scale._z ) ) ) );
            bScaled                   = bScaled || MathUtil::abs( scale._x - 1.0f ) > MathUtil::kLooseEpsilon || MathUtil::abs( scale._y - 1.0f ) > MathUtil::kLooseEpsilon ||
                                        MathUtil::abs( scale._z - 1.0f ) > MathUtil::kLooseEpsilon;
        }
        outFrame._boneCount        = boneCount;
        outFrame._translationRange = translationRange;
        outFrame._scaleRange       = bScaled ? scaleRange : 0.0f;
        outFrame._bHasScale        = bScaled;
        outFrame._poseByte.clear();
        outFrame._poseByte.reserve( static_cast<size_t>( boneCount ) *
                                    ( AnimationRewindRecorderInternal::kRotationTranslationBytes + ( bScaled ? AnimationRewindRecorderInternal::kScaleBytes : 0u ) ) );
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            // 회전은 w ≥ 0 쪽으로 맞춰(같은 회전) 성분마다 [-1, 1] 을 int16 으로.
            quaternion rotation          = pose.getRotations()[boneIndex];
            rotation                     = rotation.normalized();
            const float32 sign           = rotation._w < 0.0f ? -1.0f : 1.0f;
            const float32 arrRotation[4] = { rotation._x * sign, rotation._y * sign, rotation._z * sign, rotation._w * sign };
            for ( const float32 component : arrRotation )
            {
                ByteOrderCodec::appendInt16( outFrame._poseByte, AnimationRewindRecorderInternal::quantize( component, 1.0f ) );
            }
            const float3& translation = pose.getTranslations()[boneIndex];
            ByteOrderCodec::appendInt16( outFrame._poseByte, AnimationRewindRecorderInternal::quantize( translation._x, translationRange ) );
            ByteOrderCodec::appendInt16( outFrame._poseByte, AnimationRewindRecorderInternal::quantize( translation._y, translationRange ) );
            ByteOrderCodec::appendInt16( outFrame._poseByte, AnimationRewindRecorderInternal::quantize( translation._z, translationRange ) );
            if ( bScaled == false )
                continue;
            const float3& scale = pose.getScales()[boneIndex];
            ByteOrderCodec::appendInt16( outFrame._poseByte, AnimationRewindRecorderInternal::quantize( scale._x, scaleRange ) );
            ByteOrderCodec::appendInt16( outFrame._poseByte, AnimationRewindRecorderInternal::quantize( scale._y, scaleRange ) );
            ByteOrderCodec::appendInt16( outFrame._poseByte, AnimationRewindRecorderInternal::quantize( scale._z, scaleRange ) );
        }
    }

    void AnimationRewindRecorder::decodePose( const Frame& frame, Pose& outPose )
    {
        outPose.resize( frame._boneCount );
        // 스케일을 실었는지는 표지로 안다. 모든 스케일이 0 이면 범위도 0 이라, 범위로 가르면 보폭을 14 바이트로 읽어 뒤 본이 어긋난다.
        const bool   bScaled   = frame._bHasScale;
        const uint32 boneBytes = AnimationRewindRecorderInternal::kRotationTranslationBytes + ( bScaled ? AnimationRewindRecorderInternal::kScaleBytes : 0u );
        if ( frame._poseByte.size() != static_cast<size_t>( boneBytes ) * frame._boneCount )
            return;
        // 길이는 위에서 맞췄다 — 뼈마다 적은 순서대로 읽는다(중괄호 초기화는 왼쪽부터 평가한다).
        ByteReader reader( frame._poseByte.data(), frame._poseByte.size() );
        for ( uint32 boneIndex = 0; boneIndex < frame._boneCount; ++boneIndex )
        {
            BoneTransform transform{};
            transform._rotation    = quaternion{ AnimationRewindRecorderInternal::dequantize( reader.readInt16(), 1.0f ),
                                                 AnimationRewindRecorderInternal::dequantize( reader.readInt16(), 1.0f ),
                                                 AnimationRewindRecorderInternal::dequantize( reader.readInt16(), 1.0f ),
                                                 AnimationRewindRecorderInternal::dequantize( reader.readInt16(), 1.0f ) }
                                         .normalized();
            transform._translation = float3{ AnimationRewindRecorderInternal::dequantize( reader.readInt16(), frame._translationRange ),
                                             AnimationRewindRecorderInternal::dequantize( reader.readInt16(), frame._translationRange ),
                                             AnimationRewindRecorderInternal::dequantize( reader.readInt16(), frame._translationRange ) };
            if ( bScaled )
            {
                transform._scale = float3{ AnimationRewindRecorderInternal::dequantize( reader.readInt16(), frame._scaleRange ),
                                           AnimationRewindRecorderInternal::dequantize( reader.readInt16(), frame._scaleRange ),
                                           AnimationRewindRecorderInternal::dequantize( reader.readInt16(), frame._scaleRange ) };
            }
            outPose.setBoneTransform( boneIndex, transform );
        }
    }

    void AnimationRewindRecorder::computeAbsoluteBonePositions( const Track& track, const Frame& frame, vector<AbsolutePosition>& outListPosition )
    {
        outListPosition.clear();
        if ( frame._boneCount == 0 || track._listParentIndex.size() != frame._boneCount )
            return;
        Pose pose;
        decodePose( frame, pose );
        pose.setSegmentScales( track._listSegmentScale );
        vector<float4x4> listModel;
        pose.computeModelSpace( track._listParentIndex, listModel );
        for ( const float4x4& model : listModel )
        {
            outListPosition.push_back( AbsolutePosition{ float3::transform( model.getTranslation(), frame._absoluteMatrix ) } );
        }
    }

    SW_DEV_COMMAND( AnimationRewind, "anim.rewind", "anim.rewind [on|off]", "Show or switch animation rewind recording (gv_animationRewind)",
                    &AnimationRewindRecorderInternal::runAnimationRewind );
    SW_DEV_COMMAND( AnimationRewindSeconds, "anim.rewind.seconds", "anim.rewind.seconds <seconds>", "Set how many seconds of animation history are kept",
                    &AnimationRewindRecorderInternal::runAnimationRewindSeconds );
    SW_DEV_COMMAND( AnimationRewindScrub, "anim.rewind.scrub", "anim.rewind.scrub <seconds ago>|resume",
                    "Freeze animation and show the recorded poses of the active scene that many seconds ago, or resume",
                    &AnimationRewindRecorderInternal::runAnimationRewindScrub );
    SW_DEBUG_HUD_SECTION( animrewind, "animrewind", "Animation rewind (recording, target track)", AnimationRewindRecorderInternal::kSectionOrder, DebugHUDSectionFlag::None, &AnimationRewindRecorderInternal::writeSection );
} // namespace sw
