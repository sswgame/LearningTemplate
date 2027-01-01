#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/Model/ParkLayoutPreviewSubsystem.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/IDirectoryWatcher.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ParkLayout.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

namespace sw::editor
{
    ParkLayoutPreviewSubsystem::ParkLayoutPreviewSubsystem()
        : _session{}
    {
    }

    void ParkLayoutPreviewSubsystem::syncWatch( const string& coasterPath )
    {
        if ( _session._watchedLayoutPath == _session._layoutPath && _session._watchedCoasterPath == coasterPath )
            return;
        _session._watchedLayoutPath  = _session._layoutPath;
        _session._watchedCoasterPath = coasterPath;
        _session._layoutWatch.reset();
        _session._coasterWatch.reset();
        IDirectoryWatcher* pFolderWatch = EditorSubsystem::findSubsystem<IDirectoryWatcher>(); // 개발 도구가 건다 — 없으면 refresh 가 내용을 비교한다
        if ( pFolderWatch == nullptr )
            return;
        const IDirectoryWatcher::ChangedDelegate onChanged = SW_DELEGATE_METHOD( IDirectoryWatcher::ChangedDelegate, &ParkLayoutPreviewSubsystem::onDataFolderChanged, this );
        const string                             layoutDir{ PathUtil::getFolderPart( _session._layoutPath ) };
        const string                             coasterDir{ PathUtil::getFolderPart( coasterPath ) };
        _session._layoutWatch = pFolderWatch->watchAssetFolder( layoutDir, { ".xml" }, onChanged );
        if ( coasterDir != layoutDir )
            _session._coasterWatch = pFolderWatch->watchAssetFolder( coasterDir, { ".xml" }, onChanged );
    }

    const string& ParkLayoutPreviewSubsystem::refreshOwnerOfActiveScene( const string& packRoot, string_view sceneID, bool bForce )
    {
        // 감시 창구가 없는 플랫폼은 변경을 알 수 없어 늘 다시 읽는다(`refresh` 의 내용 비교와 같다). 배치 파일이 없는 팩은 감시를 걸지 않으므로 창구로 본다.
        OwnerCache& cache = _session._ownerCache;
        const bool  bSame = bForce == false && _session._bFolderChanged == false && EditorSubsystem::findSubsystem<IDirectoryWatcher>() != nullptr && cache._bValid && cache._packRoot == packRoot && cache._sceneID == sceneID;
        if ( bSame )
            return cache._owner;
        _session._bPathsFresh = false; // 소유자가 달라질 수 있어 경로를 다시 만든다
        cache._bValid         = true;
        cache._packRoot       = packRoot;
        cache._sceneID        = string( sceneID );
        cache._owner          = sceneID.empty() ? string{} : MinigameSubsystem::findMinigameOfMap( packRoot, sceneID );
        return cache._owner;
    }

    bool ParkLayoutPreviewSubsystem::refresh( bool bForce )
    {
        const string& packRoot = editor::EditorSubsystem::getSubsystem<const GameConfig>()._packRoot.get();
        // 미니게임 하나만 쓰는 배치는 그 미니게임 전용 줄이다 — 열린 씬을 맵으로 적은 미니게임이 소유다(런타임 미니게임 범위와 같은 규칙).
        const Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        const string&      owner  = refreshOwnerOfActiveScene( packRoot, pScene != nullptr ? string_view{ pScene->getSourcePath() } : string_view{}, bForce );
        // 패널과 시각화가 프레임마다 부른다 — 소유자 열쇠 · 폴더가 그대로이고 이미 읽었으면 경로 만들기와 파일 확인(디스크 조회)을 건너뛴다.
        const bool bAlreadyRead = _session._model.getState() != nullopt && _session._model.getState() != ReadResult::Missing;
        const bool bWatchClean  = _session._layoutWatch.isActive() && _session._bFolderChanged == false;
        const bool bPathsKept   = _session._bPathsFresh && bAlreadyRead;
        const bool bCanReuse    = bWatchClean && bPathsKept;
        if ( bForce == false && bCanReuse )
            return false;
        string               coasterPath;
        const expected<void> paths = GamePackDataUtil::tryMakeOwnedTypePath( packRoot, owner, ParkLayout::kDataType, _session._layoutPath ).and_then( [&]
        { return GamePackDataUtil::tryMakeOwnedTypePath( packRoot, owner, CoasterLayoutCatalog::kDataType, coasterPath ); } );
        if ( paths.has_value() == false && paths.error().type() == Error::Type::NotFound )
        {
            _session._model.setMissing(); // 이 팩(이 미니게임)의 매니페스트가 공원 배치를 적지 않았다 — 패널이 그 상태를 보인다
            return false;
        }
        if ( paths.has_value() == false )
        {
            _session._layoutPath = StringUtil::toString( paths.error() );
            if ( _session._bWarned == false )
                SW_LOG_ERROR_ID( "ParkLayoutPreviewSubsystem.ParkLayoutPreviewNo", "The park layout preview has no path in pack '%#': %#", packRoot.c_str(), _session._layoutPath.c_str() );
            _session._bWarned = true;
            _session._model.setFailed();
            return false;
        }
        if ( AssetIO::hasAsset( AssetID{ _session._layoutPath } ) == false )
        {
            _session._model.setMissing(); // 이 게임 팩에는 공원 배치가 없다 — 패널이 그 상태를 보인다
            return false;
        }
        syncWatch( coasterPath );
        _session._bPathsFresh  = true;
        const bool bWatching   = _session._layoutWatch.isActive();
        const bool bNothingNew = bForce == false && bWatching && _session._bFolderChanged == false && bAlreadyRead;
        if ( bNothingNew )
            return false;
        _session._bFolderChanged = false;

        string layoutText;
        string coasterText;
        if ( AssetIO::readTextAsset( AssetID{ _session._layoutPath }, layoutText ) == false || AssetIO::readTextAsset( AssetID{ coasterPath }, coasterText ) == false )
        {
            if ( _session._bWarned == false )
                SW_LOG_WARNING_ID( "ParkLayoutPreviewSubsystem.CouldNotReadPark", "%# or %# could not be read - the park layout preview is empty", _session._layoutPath.c_str(), coasterPath.c_str() );
            _session._bWarned = true;
            _session._model.setFailed();
            return false;
        }
        const bool bReread = _session._model.applyTexts( layoutText, coasterText, _session._layoutPath, coasterPath, bForce );
        if ( _session._model.getState() == ReadResult::Read )
            _session._bWarned = false;
        return bReread;
    }

    void ParkLayoutPreviewSubsystem::appendSegments( EditorVisualizerDrawList& outDrawList ) const
    {
        ParkLayoutViewModel::Colors colors{};
        colors._gate     = SW_THEME_COLOR( "Viewport", "ParkGate" ).toFloat4();
        colors._track    = SW_THEME_COLOR( "Viewport", "ParkTrack" ).toFloat4();
        colors._selected = SW_THEME_COLOR( "Base", "Highlight" ).toFloat4();
        _session._model.appendSegments( colors, outDrawList );
    }

    SW_EDITOR_SUBSYSTEM( ParkLayoutPreviewSubsystem );
} // namespace sw::editor
