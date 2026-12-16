#include "pch.h"

#include "Editor/Panels/Animation/Model/AnimationClipPreviewViewModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Scene/Scene.h"

namespace sw::editor
{
    AnimationClipPreviewViewModel::AnimationClipPreviewViewModel()
        : _bodyPrefabPath{}
        , _activePrefabPath{}
        , _spawnedPrefabPath{}
        , _playedClipPath{}
        , _body{}
        , _clipLength{}
        , _loopMode{ LoopMode::Loop }
    {
    }

    ToolAssetLoadResult AnimationClipPreviewViewModel::readDocument( string_view /*path*/, string& /*outStaged*/, string& outStatus ) const
    {
        // 클립은 몸의 애니메이터가 읽는다 — 읽기 실패는 playClip 이 상태 줄로 알린다.
        outStatus = "Loaded";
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
        _spawnedPrefabPath.clear(); // 새 씬에는 몸이 없다
        _playedClipPath.clear();
        _body = GameObjectHandle{};
    }

    void AnimationClipPreviewViewModel::commitBodyPrefabPath()
    {
        _activePrefabPath = _bodyPrefabPath;
        _spawnedPrefabPath.clear(); // 다음 그리기가 몸을 다시 놓는다
    }

    SkeletalAnimatorComponent* AnimationClipPreviewViewModel::findAnimator( Scene* pScene ) const
    {
        GameObjectManager* pManager = pScene != nullptr ? pScene->getObjectManager() : nullptr;
        GameObject*        pBody    = pManager != nullptr ? pManager->resolveGameObject( _body ) : nullptr;
        return pBody != nullptr ? pBody->getComponent<SkeletalAnimatorComponent>() : nullptr;
    }

    const AnimationClip* AnimationClipPreviewViewModel::findOpenClip( const SkeletalAnimatorComponent& animator, string_view clipPath )
    {
        return animator.findClip( hashed_string( PathText::removeExtension( clipPath ) ) ); // `playClip` 이 이 열쇠로 파일을 읽어 두었다(`preloadClipFile`)
    }

    void AnimationClipPreviewViewModel::syncBody( Scene* pScene, string_view clipPath )
    {
        if ( pScene == nullptr || _activePrefabPath.empty() )
            return;
        GameObjectManager* pManager = pScene->getObjectManager();
        if ( pManager == nullptr )
            return;
        if ( _spawnedPrefabPath != _activePrefabPath )
        {
            pManager->destroyGameObject( _body );
            _body       = GameObjectHandle{};
            _clipLength = Duration::zero();
            _playedClipPath.clear();
            _spawnedPrefabPath     = _activePrefabPath; // 실패해도 같은 경로로 매 프레임 다시 놓지 않는다(경로를 고치고 Spawn 을 다시 누른다)
            AssetManager* pAssets  = pManager->findAssetManager();
            GameObject*   pSpawned = pAssets != nullptr ? pAssets->getAssetCache<PrefabCache>().spawn( pManager, _activePrefabPath, SpawnLifetime::Persistent ) : nullptr;
            if ( pSpawned == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> statusBuilder;
                statusBuilder.appendFormat( "Prefab '%#' could not be spawned - see the log", _activePrefabPath );
                _status = string( statusBuilder.view() );
                return;
            }
            _body = pSpawned->getHandle();
        }

        SkeletalAnimatorComponent* pAnimator = findAnimator( pScene );
        if ( pAnimator == nullptr )
        {
            if ( pManager->resolveGameObject( _body ) != nullptr )
            {
                StringBuilder<constant::buffer::kMax256> statusBuilder;
                statusBuilder.appendFormat( "Prefab '%#' has no skeletal animator on its root - the clip cannot play", _activePrefabPath );
                _status = string( statusBuilder.view() );
            }
            return;
        }
        if ( string_view{ _playedClipPath } != clipPath )
            playClip( *pAnimator, clipPath );
    }

    void AnimationClipPreviewViewModel::playClip( SkeletalAnimatorComponent& animator, string_view clipPath )
    {
        _playedClipPath = clipPath; // 실패해도 같은 클립을 매 프레임 다시 읽지 않는다(Restart 나 다른 클립)
        _clipLength     = Duration::zero();
        // 클립은 공유 저장소에 키 이름으로 있어 폴더가 묶음이 아니다 — 고른 파일 하나를 경로로 재생한다.
        const string         stem{ PathText::removeExtension( PathText::getFileNamePart( clipPath ) ) };
        const hashed_string  clipName{ PathText::removeExtension( clipPath ) };
        const AnimationClip* pClip = animator.preloadClipFile( clipName, AssetID{ clipPath } ) ? animator.findClip( clipName ) : nullptr;
        if ( pClip == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> statusBuilder;
            statusBuilder.appendFormat( "The clip '%#' could not be read - see the log", stem );
            _status = string( statusBuilder.view() );
            return;
        }
        if ( animator.crossfade( clipName, _loopMode, Duration::zero() ) == false )
        {
            StringBuilder<constant::buffer::kMax256> statusBuilder;
            statusBuilder.appendFormat( "The body could not play the clip '%#' - see the log", stem );
            _status = string( statusBuilder.view() );
            return;
        }
        _clipLength = pClip->getDuration();
        _status     = "Playing";
        SW_LOG_INFO_ID( "AnimationClipPreviewPanel.ClipPreviewPlaying", "Clip Preview playing '%#' on '%#'", _playedClipPath, _activePrefabPath );
    }

    bool AnimationClipPreviewViewModel::gatherClipInfo( Scene* pScene, string_view clipPath, AnimationClipPreviewInfo& outInfo ) const
    {
        const SkeletalAnimatorComponent* const pAnimator = findAnimator( pScene );
        const AnimationClip* const             pClip     = pAnimator != nullptr ? findOpenClip( *pAnimator, clipPath ) : nullptr;
        if ( pClip == nullptr )
            return false;
        outInfo._duration        = pClip->getDuration();
        outInfo._trackCount      = static_cast<uint32>( pClip->getTrackCount() );
        outInfo._curveCount      = static_cast<uint32>( pClip->getCurves().size() );
        outInfo._defaultLoopMode = pClip->getDefaultLoopMode();
        outInfo._bHasRootMotion  = pClip->getRootMotionTrack() >= 0 ? SW_TRUE : SW_FALSE;
        outInfo._bHasNotifyTrack = pClip->findNotifyTrack() != nullptr ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool AnimationClipPreviewViewModel::readPlayTime( Scene* pScene, float32& outSeconds ) const
    {
        const SkeletalAnimatorComponent* const pAnimator = findAnimator( pScene );
        if ( pAnimator == nullptr || _clipLength <= Duration::zero() )
            return false;
        outSeconds = foldPlayTime( pAnimator->getStateTime(), _clipLength.toSecondsFloat32(), _loopMode );
        return true;
    }

    float32 AnimationClipPreviewViewModel::foldPlayTime( float32 stateTime, float32 length, LoopMode loopMode )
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
