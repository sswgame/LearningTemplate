#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/ParkLayoutPreviewSubsystem.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/IContentFolderWatch.h"
#include "Engine/Scene/Scene.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ParkLayout.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

namespace sw::editor
{
    ParkLayoutPreviewSubsystem* ParkLayoutPreviewSubsystem::find()
    {
        return findSubsystem<ParkLayoutPreviewSubsystem>();
    }

    ParkLayoutPreviewSubsystem::ParkLayoutPreviewSubsystem()
        : _model{}
        , _layoutWatch{}
        , _coasterWatch{}
        , _layoutPath{}
        , _watchedLayoutPath{}
        , _watchedCoasterPath{}
        , _bFolderChanged{ SW_FALSE }
        , _bWarned{ SW_FALSE }
        , _bPathsFresh{ SW_FALSE }
    {
    }

    void ParkLayoutPreviewSubsystem::syncWatch( const string& coasterPath )
    {
        if ( _watchedLayoutPath == _layoutPath && _watchedCoasterPath == coasterPath )
            return;
        _watchedLayoutPath  = _layoutPath;
        _watchedCoasterPath = coasterPath;
        _layoutWatch.reset();
        _coasterWatch.reset();
        IContentFolderWatch* pFolderWatch = findSubsystem<IContentFolderWatch>(); // 개발 도구가 건다 — 없으면 refresh 가 내용을 비교한다
        if ( pFolderWatch == nullptr )
            return;
        const IContentFolderWatch::ChangedDelegate onChanged = SW_DELEGATE_METHOD( IContentFolderWatch::ChangedDelegate, &ParkLayoutPreviewSubsystem::onDataFolderChanged, this );
        const string                               layoutDir{ PathText::getFolderPart( _layoutPath ) };
        const string                               coasterDir{ PathText::getFolderPart( coasterPath ) };
        _layoutWatch = pFolderWatch->watchAssetFolder( layoutDir, { ".xml" }, onChanged );
        if ( coasterDir != layoutDir )
            _coasterWatch = pFolderWatch->watchAssetFolder( coasterDir, { ".xml" }, onChanged );
    }

    const string& ParkLayoutPreviewSubsystem::refreshOwnerOfActiveScene( const string& packRoot, string_view sceneID, bool bForce )
    {
        // 감시 창구가 없는 플랫폼은 변경을 알 수 없어 늘 다시 읽는다(`refresh` 의 내용 비교와 같다). 배치 파일이 없는 팩은 감시를 걸지 않으므로 창구로 본다.
        const bool bSame = bForce == false && _bFolderChanged == false && findSubsystem<IContentFolderWatch>() != nullptr && _ownerCache._bValid != 0 && _ownerCache._packRoot == packRoot && _ownerCache._sceneID == sceneID;
        if ( bSame )
            return _ownerCache._owner;
        _bPathsFresh          = SW_FALSE; // 소유자가 달라질 수 있어 경로를 다시 만든다
        _ownerCache._bValid   = 1;
        _ownerCache._packRoot = packRoot;
        _ownerCache._sceneID  = string( sceneID );
        _ownerCache._owner    = sceneID.empty() ? string{} : MinigameSubsystem::findMinigameOfMap( packRoot, sceneID );
        return _ownerCache._owner;
    }

    bool ParkLayoutPreviewSubsystem::refresh( bool bForce )
    {
        const string& packRoot = editor::getSubsystem<const GameConfig>()._packRoot.get();
        // 미니게임 하나만 쓰는 배치는 그 미니게임 전용 줄이다 — 열린 씬을 맵으로 적은 미니게임이 소유다(런타임 미니게임 범위와 같은 규칙).
        const Scene* const pScene = editor::getActiveScene();
        const string&      owner  = refreshOwnerOfActiveScene( packRoot, pScene != nullptr ? string_view{ pScene->getSourcePath() } : string_view{}, bForce );
        // 패널과 시각화가 프레임마다 부른다 — 소유자 열쇠 · 폴더가 그대로이고 이미 읽었으면 경로 만들기와 파일 확인(디스크 조회)을 건너뛴다.
        const bool bAlreadyRead = _model.getState() != ParkLayoutState::Unread && _model.getState() != ParkLayoutState::Missing;
        const bool bWatchClean  = _layoutWatch.isActive() && _bFolderChanged == SW_FALSE;
        const bool bPathsKept   = _bPathsFresh != SW_FALSE && bAlreadyRead;
        const bool bCanReuse    = bWatchClean && bPathsKept;
        if ( bForce == false && bCanReuse )
            return false;
        string               coasterPath;
        const expected<void> paths = GamePackDataUtil::tryMakeOwnedKindPath( packRoot, owner, ParkLayout::kDataKind, _layoutPath ).and_then( [&]
        { return GamePackDataUtil::tryMakeOwnedKindPath( packRoot, owner, CoasterLayoutCatalog::kDataKind, coasterPath ); } );
        if ( paths.has_value() == false && paths.error().kind() == ErrorKind::NotFound )
        {
            _model.setMissing(); // 이 팩(이 미니게임)의 매니페스트가 공원 배치를 적지 않았다 — 패널이 그 상태를 보인다
            return false;
        }
        if ( paths.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> error;
            error.appendFormat( "%#", paths.error() );
            if ( _bWarned == false )
                SW_LOG_ERROR_ID( "ParkLayoutPreviewSubsystem.ParkLayoutPreviewNo", "The park layout preview has no path in pack '%#': %#", packRoot.c_str(), error.c_str() );
            _bWarned    = SW_TRUE;
            _layoutPath = error.toString();
            _model.setFailed();
            return false;
        }
        if ( AssetIO::hasAsset( AssetID{ _layoutPath } ) == false )
        {
            _model.setMissing(); // 이 게임 팩에는 공원 배치가 없다 — 패널이 그 상태를 보인다
            return false;
        }
        syncWatch( coasterPath );
        _bPathsFresh           = SW_TRUE;
        const bool bWatching   = _layoutWatch.isActive();
        const bool bNothingNew = bForce == false && bWatching && _bFolderChanged == false && bAlreadyRead;
        if ( bNothingNew )
            return false;
        _bFolderChanged = SW_FALSE;

        string layoutText;
        string coasterText;
        if ( AssetIO::readTextAsset( AssetID{ _layoutPath }, layoutText ) == false || AssetIO::readTextAsset( AssetID{ coasterPath }, coasterText ) == false )
        {
            if ( _bWarned == false )
                SW_LOG_WARNING_ID( "ParkLayoutPreviewSubsystem.CouldNotReadPark", "%# or %# could not be read - the park layout preview is empty", _layoutPath.c_str(), coasterPath.c_str() );
            _bWarned = SW_TRUE;
            _model.setFailed();
            return false;
        }
        const bool bReread = _model.applyTexts( layoutText, coasterText, _layoutPath, coasterPath, bForce );
        if ( _model.getState() == ParkLayoutState::Loaded )
            _bWarned = SW_FALSE;
        return bReread;
    }

    void ParkLayoutPreviewSubsystem::appendSegments( vector<EditorVisualizerLine>& outListLine ) const
    {
        ParkLayoutColors colors{};
        colors._gate     = SW_THEME_COLOR( "Viewport", "ParkGate" ).toFloat4();
        colors._track    = SW_THEME_COLOR( "Viewport", "ParkTrack" ).toFloat4();
        colors._selected = SW_THEME_COLOR( "Base", "Highlight" ).toFloat4();
        _model.appendSegments( colors, outListLine );
    }

    SW_EDITOR_SUBSYSTEM( ParkLayoutPreviewSubsystem, 9300 );
} // namespace sw::editor
