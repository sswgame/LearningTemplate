/**
 * @file AssetReferenceTracker.h
 * @brief 에디터 전역의 참조 역색인을 `Content/` 변경에 맞춰 최신으로 유지합니다. 핫 리로드의 연쇄(`AssetReloadCascade`)와 콘텐츠 브라우저의 참조 찾기 · 옮기기가 같은 색인을 읽습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Job/EditorBackgroundJob.h"

namespace sw::editor
{
    class AssetHotReloadSubsystem;

    /**
     * @class AssetReferenceTracker
     * @brief 참조 역색인 하나와 그 스캔 잡입니다. `AssetHotReloadSubsystem` 가 소유하고 에디터 프레임마다 `update` 합니다.
     * @details 핫 리로드와 콘텐츠 브라우저가 함께 쓰므로 에디터 전역에 둔다(언리얼 에셋 레지스트리 · 유니티 AssetDatabase 의 의존 그래프와 같은 역할).
     *          역색인은 처음 한 번, 그리고 `Content/` 의 변경 번호가 바뀔 때마다 워커에서 다시 스캔한다. 스캔은 하나씩만 돌린다. 질의는 UI 스레드에서만 한다.
     *          "색인이 있다"(`EditorAssetIndex::isReady`)와 "색인이 지금 디스크와 맞다"(`isCurrent`)는 다르다. 스캔은 시작한 순간의 트리를 읽으므로,
     *          스캔 도중에 바뀐 파일(시나리오의 `<Scratch>` 복사, 다른 저장)은 그 결과에 없을 수 있다. 결과를 넣은 뒤에도 변경 번호가 앞서 있으면 다시 스캔하고,
     *          그 사이에는 `isCurrent` 가 false 다. 답이 맞아야 하는 쪽(옮기기 · 이름 바꾸기, 자동화 감시 값, 시계 잡기 조건)은 `isCurrent` 를 본다.
     *          남는 틈: 에디터 밖의 쓰기(`<Scratch>` 복사 · 탐색기)는 OS 파일 감시가 알려야 변경 번호가 오른다. 그 알림이 오기 전에는 `isCurrent` 가 낡은 색인을 맞다고 본다
     *          (보통 몇 ms — 스캔 하나(Release 수 초, Debug 수십 초)보다 짧다). 에디터 자신의 이동은 `EditorAssetFileCommands::moveAsset` 이 색인을 그 자리에서 고친다.
     *          시나리오의 사본 쓰기는 시작 차단 조건(`AssetHotReloadSubsystem::pollContentWatchFence`)이 감시 사건을 기다려 막는다.
     *
     *          증분 갱신: 색인이 있고 스캔이 돌지 않을 때 변경 번호가 오르면, 바뀐 파일의 목록(`AssetHotReloadSubsystem::takeChangedPaths`)만 워커가 읽고(`EditorAssetIndexChangeInput::read`)
     *          UI 스레드는 읽은 줄을 넣는다(`EditorAssetIndex::applyReadChanges` — 생김 · 사라짐 · 내용 변경 모두). 목록을 모를 때(한도 초과)만 전체를 다시 스캔한다.
     */
    class AssetReferenceTracker
    {
    public:
        /** @brief 아직 스캔하지 않은 상태로 만듭니다. */
        AssetReferenceTracker();

        /**
         * @brief 워커가 끝낸 스캔이 있으면 역색인에 넣고, 처음이거나 @p contentChangeSerial 이 마지막 스캔 때와 다르면 스캔을 요청합니다. 스캔 중이면 끝날 때까지 미룹니다.
         * @details 결과 꺼내기와 다시 요청할지의 판단은 같은 `take` 결과 하나로 한다 — 따로 다시 읽으면 그 사이 끝난 결과를 버린다.
         */
        void update( uint64 contentChangeSerial, AssetHotReloadSubsystem& changeSource );
        /**
         * @brief 진행 중이거나 끝났지만 아직 넣지 않은 스캔이 있으면 버리고 새로 요청합니다. 이동이 고친 색인을 이전 스캔 결과가 덮어쓰지 않게 합니다.
         * @details 버리기만 하면 그 스캔이 담은 다른 변경(에디터 밖의 쓰기)도 함께 사라진다. 그래서 새 스캔으로 다시 읽고, 끝날 때까지 `isCurrent` 는 false 다.
         */
        void restartPendingScan( uint64 contentChangeSerial, AssetHotReloadSubsystem& changeSource );
        /** @brief 색인이 있고, 넣지 않은 스캔이 없고, 마지막 스캔 뒤로 @p contentChangeSerial 이 오르지 않았으면 true 입니다. */
        bool isCurrent( uint64 contentChangeSerial ) const;
        /**
         * @brief 파일 하나(에셋 id)를 색인에서 그 자리에서 다시 읽습니다. 색인이 아직 없으면 아무것도 하지 않습니다.
         * @details 연쇄 리로드가 바뀐 파일의 참조를 먼저 맞춘다 — 저장이 부모를 바꿨으면 옛 부모가 아니라 새 부모로 사슬을 따라야 한다.
         */
        void refreshFile( string_view assetID );

        /** @brief 참조 역색인을 반환합니다. */
        const EditorAssetIndex& getIndex() const { return _index; }
        /**
         * @brief 이름 바꾸기와 옮기기가 참조를 고치며 갱신할 역색인입니다. `isCurrent` 가 아니면 nullptr 입니다.
         * @details 옮기기는 색인이 아는 참조자만 고친다. 스캔 전의 색인으로 옮기면 그 뒤에 생긴 참조자(사본 폴더의 씬)를 고치지 않고 "0 개 고침" 으로 끝난다 —
         *          그래서 고치는 쪽은 맞는 색인만 받는다.
         */
        EditorAssetIndex* findCurrentIndex( uint64 contentChangeSerial ) { return isCurrent( contentChangeSerial ) ? &_index : nullptr; }
        /** @brief 역색인 스캔이나 바뀐 파일 읽기가 워커에서 진행 중이면 true 입니다. */
        bool isScanPending() const { return _job.isPending() || _changeJob.isPending(); }

    private:
        /** @brief @p contentChangeSerial 시점의 트리를 읽는 스캔을 요청합니다. 그 결과를 넣을 때까지 `isCurrent` 는 false 입니다. */
        void requestScan( uint64 contentChangeSerial, AssetHotReloadSubsystem& changeSource );

    private:
        EditorAssetIndex                                                                 _index;
        EditorBackgroundJob<EditorAssetIndexScanInput, EditorAssetIndexData>             _job;
        EditorBackgroundJob<EditorAssetIndexChangeInput, vector<EditorAssetIndexChange>> _changeJob;           ///< 바뀐 파일의 워커 읽기
        uint64                                                                           _scanSerial;          ///< 색인이 마지막으로 반영한(스캔은 요청한) `AssetHotReloadSubsystem::getContentChangeSerial` 값
        uint64                                                                           _changeSerial;        ///< 도는 바뀐 파일 읽기가 담은 변경 번호 — 결과를 넣으면 `_scanSerial` 이 된다
        uint8                                                                            _bScanRequested  : 1; ///< 스캔을 한 번이라도 요청했다
        uint8                                                                            _bScanInFlight   : 1; ///< 요청한 스캔의 결과를 아직 색인에 넣지 않았다(도는 중이거나 끝나서 꺼내기를 기다린다)
        uint8                                                                            _bChangeInFlight : 1; ///< 바뀐 파일 읽기의 결과를 아직 넣지 않았다
        uint8                                                                            _bDiscardChange  : 1; ///< 그 뒤에 전체 스캔을 요청했다 — 읽기 결과는 버린다
        [[maybe_unused]] uint8                                                           _reservedFlags   : 4;
    };
} // namespace sw::editor
