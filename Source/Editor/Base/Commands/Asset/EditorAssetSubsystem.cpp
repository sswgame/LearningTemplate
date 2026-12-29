#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorAssetSubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"

namespace sw::editor
{
    EditorAssetSubsystem::PreviewMaterialHandle::~PreviewMaterialHandle()
    {
        release();
    }

    void EditorAssetSubsystem::PreviewMaterialHandle::release()
    {
        // 선택 조회(②): 종료 경로라 호스트가 서비스 결합을 먼저 풀었을 수 있다 — 그때는 놓을 캐시도 없다.
        AssetManager* const pAssets = _acquiredPath.empty() ? nullptr : editor::EditorSubsystem::findSubsystem<AssetManager>();
        if ( pAssets != nullptr )
            pAssets->getAssetCache<MaterialCache>().release( _acquiredPath );
        _acquiredPath.clear();
    }

    void EditorAssetSubsystem::resetToFreshEditor()
    {
        _explorerRecord = ExplorerRecord{};
        _mapScratchSnapshot.clear();
        _lastTempAssetPath = AbsolutePath{};
        _saveFileLock.release();
        _previewMaterial.release();
        _folderScanCount.reset();
    }

    SW_EDITOR_SUBSYSTEM( EditorAssetSubsystem );
} // namespace sw::editor
