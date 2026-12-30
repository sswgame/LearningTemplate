/**
 * @file EditorAssetSubsystem.h
 * @brief 에셋 명령(탐색기 열기 · 임시 에셋 · 사본 견주기 · 저장 파일 잠금 · 미리보기 머티리얼)이 프레임 사이에 남기는 값의 주인입니다(언리얼 `UEditorAssetSubsystem` 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Commands/Asset/EditorSaveFileLock.h"
#include "Editor/Base/EditorSubsystem.h"

#include "Engine/Rendering/Graphics/Material/MaterialCache.h"

namespace sw::editor
{
    /**
     * @class EditorAssetSubsystem
     * @brief 에디터 범위 서브시스템입니다. 명령 · 감시 값은 `editor::EditorSubsystem::findSubsystem<EditorAssetSubsystem>()` 으로 찾는다.
     */
    class EditorAssetSubsystem final : public EditorSubsystem
    {
    public:
        /** @brief 파일 탐색기 명령의 기록입니다. */
        struct ExplorerRecord
        {
            bool   _bDryRun{ false }; ///< true 면 명령을 기록만 하고 탐색기를 띄우지 않는다
            uint32 _launchCount{ 0 };
            string _lastCommand{};
        };

        SW_SUBSYSTEM_NAME( "EditorAssetSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override;

        ExplorerRecord& getExplorerRecord() { return _explorerRecord; }
        /** @brief `asset.snapshotScratch` 가 붙잡은 사본 파일의 글입니다(id → 글). */
        unordered_map<string, string>& getScratchSnapshots() { return _mapScratchSnapshot; }
        /** @brief 마지막으로 `asset.open` 한 임시 에셋의 절대 경로입니다. 연 적이 없으면 비어 있다. */
        AbsolutePath& getLastTempAssetPath() { return _lastTempAssetPath; }
        /** @brief 거절 시나리오가 잠근 저장 파일입니다. 되돌리기 · 소멸이 쓰기를 푼다. */
        EditorSaveFileLock& getSaveFileLock() { return _saveFileLock; }
        /** @brief `EditorFolderListing::collectChildFolders` 가 디스크를 읽은 횟수입니다. */
        DevCounter& getFolderScanCount() { return _folderScanCount; }
        /** @brief 뷰포트 미리보기(`EditorViewportPreview::applyMaterial`)가 빌린 머티리얼입니다. 다른 머티리얼로 바꿀 때는 새 것을 메시에 건 뒤에 옛 것을 놓습니다. */
        MaterialCache::Handle& getPreviewMaterial() { return _previewMaterial; }

    private:
        ExplorerRecord                _explorerRecord{};
        unordered_map<string, string> _mapScratchSnapshot{};
        AbsolutePath                  _lastTempAssetPath{};
        EditorSaveFileLock            _saveFileLock{};
        MaterialCache::Handle         _previewMaterial{};
        SW_DEV_MEMBER( DevCounter )
        _folderScanCount{};
    };
} // namespace sw::editor
