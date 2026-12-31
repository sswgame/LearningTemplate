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
        SW_SUBSYSTEM_NAME( "EditorAssetSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override;

        /** @brief 만든 파일 탐색기 명령을 적습니다(횟수와 마지막 명령 — 감시 값이 읽는다). */
        void recordExplorerCommand( string_view command )
        {
            ++_explorerLaunchCount;
            _lastExplorerCommand = command;
        }
        uint32        getExplorerLaunchCount() const { return _explorerLaunchCount; }
        const string& getLastExplorerCommand() const { return _lastExplorerCommand; }
        /** @brief true 면 명령을 기록만 하고 탐색기를 띄우지 않습니다(`explorer.dryRun`). */
        void setExplorerDryRun( bool bDryRun ) { _bExplorerDryRun = bDryRun; }
        bool isExplorerDryRun() const { return _bExplorerDryRun; }
        /** @brief 사본 파일 @p assetID 의 글을 붙잡습니다(`asset.snapshotScratch`). 다시 붙잡으면 덮습니다. */
        void setScratchSnapshot( const string& assetID, string text ) { _mapScratchSnapshot.insert_or_assign( assetID, std::move( text ) ); }
        /** @brief 붙잡아 둔 글입니다. 붙잡은 적이 없으면 nullptr 입니다. */
        const string* findScratchSnapshot( const string& assetID ) const
        {
            const auto iter = _mapScratchSnapshot.find( assetID );
            return iter != _mapScratchSnapshot.end() ? &iter->second : nullptr;
        }
        /** @brief 마지막으로 `asset.open` 한 임시 에셋의 절대 경로입니다. 연 적이 없으면 비어 있다. */
        AbsolutePath& getLastTempAssetPath() { return _lastTempAssetPath; }
        /** @brief 거절 시나리오가 잠근 저장 파일입니다. 되돌리기 · 소멸이 쓰기를 푼다. */
        EditorSaveFileLock& getSaveFileLock() { return _saveFileLock; }
        /** @brief 콘텐츠 브라우저의 폴더 트리가 디스크에서 읽은 폴더 수입니다(`ContentBrowserViewModel::startFolderTreeScans` 가 센다 — "그릴 때마다 디스크를 읽지 않는다" 확인). */
        DevCounter& getFolderScanCount() { return _folderScanCount; }
        /** @brief 뷰포트 미리보기(`EditorViewportPreview::applyMaterial`)가 빌린 머티리얼입니다. 다른 머티리얼로 바꿀 때는 새 것을 메시에 건 뒤에 옛 것을 놓습니다. */
        MaterialCache::Handle& getPreviewMaterial() { return _previewMaterial; }

    private:
        string                        _lastExplorerCommand{};
        unordered_map<string, string> _mapScratchSnapshot{};
        AbsolutePath                  _lastTempAssetPath{};
        EditorSaveFileLock            _saveFileLock{};
        MaterialCache::Handle         _previewMaterial{};
        SW_DEV_MEMBER( DevCounter )
        _folderScanCount{};
        uint32 _explorerLaunchCount{ 0 };
        bool   _bExplorerDryRun{ false };
    };
} // namespace sw::editor
