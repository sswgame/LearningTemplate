#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/AnimationClipPreviewViewModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        /** @brief @p animator 가 읽은 클립 @p clipPath 입니다. 아직 읽지 않았거나 읽지 못했으면 nullptr 입니다. */
        const AnimationClip* findOpenClip( const SkeletalAnimatorComponent& animator, string_view clipPath )
        {
            return animator.findClip( hashed_string( PathUtil::removeExtension( clipPath ) ) ); // `playClip` 이 이 열쇠로 파일을 읽어 두었다(`preloadClipFile`)
        }
    } // namespace

    AnimationClipPreviewViewModel::AnimationClipPreviewViewModel()
        : _body{}
        , _playedClipPath{}
        , _clipLength{}
        , _loopMode{ LoopMode::Loop }
    {
    }

    ToolAssetLoadResult AnimationClipPreviewViewModel::readDocument( string_view /*path*/, string& /*outStaged*/, string& outStatus ) const
    {
        // 클립은 몸의 애니메이터가 읽는다 — 읽기 실패는 playClip 이 상태 줄로 알린다.
        outStatus = SW_LOCKEY( "EdStatus", "Loaded" );
        return ToolAssetLoadResult::Loaded;
    }

    void AnimationClipPreviewViewModel::applyDocument( string_view /*path*/, string&& /*staged*/, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _playedClipPath.clear(); // 다른 클립을 열었으니 몸에 다시 걸게 한다
        _clipLength = Duration::zero();
    }

    void AnimationClipPreviewViewModel::setLoopMode( LoopMode loopMode )
    {
        if ( _loopMode == loopMode )
            return;
        _loopMode = loopMode;
        requestReplay();
    }

    void AnimationClipPreviewViewModel::resetForNewScene()
    {
        _body.resetForNewScene(); // 새 씬에는 몸이 없다
        _playedClipPath.clear();
    }

    void AnimationClipPreviewViewModel::commitBodyPrefabPath()
    {
        _body.commitInputPath(); // 다음 그리기가 몸을 다시 놓는다
    }

    SkeletalAnimatorComponent* AnimationClipPreviewViewModel::findAnimator( Scene* pScene ) const
    {
        GameObject* pBody = EditorSceneUtil::findObjectInScene( pScene, _body.getObject() );
        return pBody != nullptr ? pBody->getComponent<SkeletalAnimatorComponent>() : nullptr;
    }

    void AnimationClipPreviewViewModel::syncBody( Scene* pScene, string_view clipPath )
    {
        if ( pScene == nullptr || _body.getActivePath().empty() )
            return;
        GameObjectManager* pManager = pScene->getObjectManager();
        if ( pManager == nullptr )
            return;
        if ( _body.isRespawnPending() )
        {
            _clipLength = Duration::zero();
            _playedClipPath.clear();
            const expected<GameObject*> spawned = _body.respawn( *pManager );
            if ( spawned.has_value() == false )
            {
                _status = SW_LOCKEYFORMAT( "EdStatus", "PreviewPrefabSpawnFailed", TextArgumentList().addText( "path", _body.getActivePath() ) );
                return;
            }
        }

        SkeletalAnimatorComponent* pAnimator = findAnimator( pScene );
        if ( pAnimator == nullptr )
        {
            if ( pManager->resolveGameObject( _body.getObject() ) != nullptr )
                _status = SW_LOCKEYFORMAT( "EdStatus", "ClipBodyHasNoAnimator", TextArgumentList().addText( "path", _body.getActivePath() ) );
            return;
        }
        if ( string_view{ _playedClipPath } != clipPath )
            playClip( *pAnimator, clipPath );
    }

    void AnimationClipPreviewViewModel::playClip( SkeletalAnimatorComponent& animator, string_view clipPath )
    {
        _playedClipPath = clipPath; // 실패해도 같은 클립을 매 프레임 다시 읽지 않는다(Restart 나 다른 클립)
        _clipLength     = Duration::zero();
        // 셋에 없는 클립도 미리 본다 — 고른 파일 하나를 경로로 재생한다.
        const string         stem{ PathUtil::removeExtension( PathUtil::getFileNamePart( clipPath ) ) };
        const hashed_string  clipName{ PathUtil::removeExtension( clipPath ) };
        const AnimationClip* pClip = animator.preloadClipFile( clipName, AssetID{ clipPath } ) ? animator.findClip( clipName ) : nullptr;
        if ( pClip == nullptr )
        {
            _status = SW_LOCKEYFORMAT( "EdStatus", "ClipReadFailed", TextArgumentList().addText( "clip", stem ) );
            return;
        }
        if ( animator.crossfade( clipName, _loopMode, Duration::zero() ) == false )
        {
            _status = SW_LOCKEYFORMAT( "EdStatus", "ClipPlayFailed", TextArgumentList().addText( "clip", stem ) );
            return;
        }
        _clipLength = pClip->getDuration();
        _status     = SW_LOCKEY( "EdStatus", "Playing" );
        SW_LOG_INFO_ID( "AnimationClipPreviewPanel.ClipPreviewPlaying", "Clip Preview playing '%#' on '%#'", _playedClipPath, _body.getActivePath() );
    }

    bool AnimationClipPreviewViewModel::gatherClipInfo( Scene* pScene, string_view clipPath, AnimationClipPreviewInfo& outInfo ) const
    {
        const SkeletalAnimatorComponent* const pAnimator = findAnimator( pScene );
        const AnimationClip* const             pClip     = pAnimator != nullptr ? findOpenClip( *pAnimator, clipPath ) : nullptr;
        if ( pClip == nullptr )
            return false;
        outInfo._duration        = pClip->getDuration();
        outInfo._trackCount      = pClip->getTrackCount();
        outInfo._curveCount      = static_cast<uint32>( pClip->getCurves().size() );
        outInfo._defaultLoopMode = pClip->getDefaultLoopMode();
        outInfo._bHasRootMotion  = pClip->getRootMotionTrack() >= 0 ? SW_TRUE : SW_FALSE;
        outInfo._bHasNotifyTrack = pClip->findNotifyTrack() != nullptr ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool AnimationClipPreviewViewModel::tryGetPlayTime( Scene* pScene, float32& outSeconds ) const
    {
        const SkeletalAnimatorComponent* const pAnimator = findAnimator( pScene );
        if ( pAnimator == nullptr || _clipLength <= Duration::zero() )
            return false;
        outSeconds = wrapPlayTime( pAnimator->getStateTime(), _clipLength.toSecondsFloat32(), _loopMode );
        return true;
    }

    float32 AnimationClipPreviewViewModel::wrapPlayTime( float32 stateTime, float32 length, LoopMode loopMode )
    {
        // 상태 시간은 끝을 지나도 는다. 반복은 길이로 감고, 한 번 재생은 끝에 머문다(감으면 끝난 클립의 막대가 처음으로 돌아간다).
        // PingPong 은 애니메이터가 거절해 재생되지 않는다.
        return loopMode == LoopMode::Once ? MathUtil::clamp( stateTime, 0.0f, length ) : MathUtil::repeat( stateTime, length );
    }

    void AnimationClipPreviewViewModel::seek( Scene* pScene, float32 seconds ) const
    {
        SkeletalAnimatorComponent* const pAnimator = findAnimator( pScene );
        if ( pAnimator != nullptr )
            (void)pAnimator->seekCurrentTime( MathUtil::clamp( seconds, 0.0f, _clipLength.toSecondsFloat32() ) ); // 범위 밖이면 애니메이터가 알린다
    }
} // namespace sw::editor
