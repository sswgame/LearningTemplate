#include "pch.h"

#include "GameFramework/Kits/Genre/Simulation/ThemePark/Editor/ParkLayoutPreviewSubsystem.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/IContentFolderWatch.h"

#include "GameFramework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"
#include "GameFramework/Kits/Genre/Simulation/ThemePark/ParkLayout.h"
#include "GameFramework/Runtime/Foundation/GameData/GamePackDataUtil.h"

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
        const IContentFolderWatch::ChangedDelegate onChanged  = SW_DELEGATE_METHOD( IContentFolderWatch::ChangedDelegate, &ParkLayoutPreviewSubsystem::onDataFolderChanged, this );
        const string                               layoutDir  = FileUtil::getDirectoryPart( _layoutPath );
        const string                               coasterDir = FileUtil::getDirectoryPart( coasterPath );
        _layoutWatch                                          = pFolderWatch->watchAssetFolder( layoutDir, { ".xml" }, onChanged );
        if ( coasterDir != layoutDir )
            _coasterWatch = pFolderWatch->watchAssetFolder( coasterDir, { ".xml" }, onChanged );
    }

    bool ParkLayoutPreviewSubsystem::refresh( bool bForce )
    {
        const string&        packRoot = editor::getSubsystem<const GameConfig>()._packRoot.get();
        string               coasterPath;
        const expected<void> paths = GamePackDataUtil::tryMakeKindPath( packRoot, ParkLayout::kDataKind, _layoutPath ).and_then( [&]
        {
            return GamePackDataUtil::tryMakeKindPath( packRoot, CoasterLayoutCatalog::kDataKind, coasterPath );
        } );
        if ( paths.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> error;
            error.appendFormat( "%# (%#)", paths.error().message(), paths.error().detail() );
            if ( _bWarned == false )
                SW_LOG_ERROR_ID( "ParkLayoutPreviewSubsystem.ParkLayoutPreviewNo", "The park layout preview has no path in pack '%#': %#", packRoot.c_str(), error.c_str() );
            _bWarned    = SW_TRUE;
            _layoutPath = string( error.view() );
            _model.setFailed();
            return false;
        }
        if ( AssetIO::hasAsset( AssetID{ _layoutPath } ) == false )
        {
            _model.setMissing(); // 이 게임 팩에는 공원 배치가 없다 — 패널이 그 상태를 보인다
            return false;
        }
        syncWatch( coasterPath );
        const bool bWatching   = _layoutWatch.isActive();
        const bool bNothingNew = bForce == false && bWatching && _bFolderChanged == false && _model.getState() != ParkLayoutState::Unread && _model.getState() != ParkLayoutState::Missing;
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

    void ParkLayoutPreviewSubsystem::appendSegments( vector<EditorWorldSegment>& outListSegment ) const
    {
        ParkLayoutColors colors{};
        colors._gate     = SW_THEME_COLOR( "Viewport", "ParkGate" ).toFloat4();
        colors._track    = SW_THEME_COLOR( "Viewport", "ParkTrack" ).toFloat4();
        colors._selected = SW_THEME_COLOR( "Base", "Highlight" ).toFloat4();
        _model.appendSegments( colors, outListSegment );
    }

    SW_EDITOR_SUBSYSTEM( ParkLayoutPreviewSubsystem, 9300 );
} // namespace sw::editor
