#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorAssetSubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"

namespace sw::editor
{
    void EditorAssetSubsystem::resetToFreshEditor()
    {
        _explorerLaunchCount = 0;
        _bExplorerDryRun     = false;
        _lastExplorerCommand.clear();
        _mapScratchSnapshot.clear();
        _lastTempAssetPath = AbsolutePath{};
        _saveFileLock.release();
        _previewMaterial.reset();
        _folderScanCount.reset();
    }

    SW_EDITOR_SUBSYSTEM( EditorAssetSubsystem );
} // namespace sw::editor
