/**
 * @file EditorDocumentState.h
 * @brief 편집 모델 하나의 문서 상태 한 벌입니다: 저장한 값(저장한 값으로 되돌리기), 저장 지점(편집 단계 번호)과 창 안 되돌리기 기록.
 * @details 모델마다 `_savedText` 칸 · 되돌리기 스택 · "읽을 때 둘을 함께 비우기" 를 손으로 적었다. 한쪽을 빠뜨리면 읽은 뒤에도 옛 문서로 되돌아간다. 모델은 "어떻게 읽고 쓰나" 만 답한다.
 *          되돌리기 기록은 명령 스택(`CommandStack`)이다(`EditSnapshotHistory`) — 모델은 생성자에서 `bind` 로 지금 값을 만들고 넣는 법을 준다.
 *          편집을 알림으로만 내는 모델(`AudioEventEditModel` · `InputMapViewModel` · `DataTableViewModel` — 문서 패널의 편집 알림 창구 `DocumentEditRecorder`, `UIPreviewViewModel`)은 이 형식을 쓰지 않는다 —
 *          되돌리기와 미저장은 문서 패널이 문서 글로 든다(글로 대조하려고 프레임마다 표를 직렬화하지 않는다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Editor/Common/Workspace/Undo/EditSnapshotHistory.h"

namespace sw::editor
{
    /**
     * @class EditorDocumentState
     * @brief 저장한 값과 되돌리기 기록을 함께 듭니다. 새 문서를 읽으면(`reset`) 둘이 같이 바뀌어 옛 문서의 기록이 남지 않습니다.
     * @details 되돌리기 기록의 함수(`bind` · `getStack` · `getEditRecorder` · `flush` · `isUnsaved` …)는 기반(`EditSnapshotHistory`)의 것이다. 저장 지점을 옮기는 함수만
     *          저장한 값을 함께 받도록 가린다 — 값 없이 저장 지점만 옮기면 저장한 값으로 되돌리기가 옛 문서로 간다.
     * @tparam TSnapshot 되돌리기 한 단계의 값입니다(`EditSnapshotHistory`).
     * @tparam TSaved 저장한 값의 형식입니다(저장한 값으로 되돌리기 · 비동기 저장이 쓴다). 글이 정본인 문서는 `string`(기본)입니다.
     */
    template <typename TSnapshot, typename TSaved = string>
    class EditorDocumentState : public EditSnapshotHistory<TSnapshot>
    {
    public:
        /** @brief 되돌리기 명령을 @p stack(문서 패널의 스택, 테스트는 자기 스택)에 올리고 저장한 값을 @p saved 로 둡니다. 스택은 이 상태보다 오래 산다. */
        explicit EditorDocumentState( CommandStack& stack, TSaved saved = TSaved{} )
            : EditSnapshotHistory<TSnapshot>{ stack }
            , _saved{ std::move( saved ) }
        {
        }

        /**
         * @brief 문서를 새로 읽었습니다. 저장한 값이 @p saved 이고 이 문서의 되돌리기 기록을 비우며, 지금이 저장 지점이다.
         * @details 저장 지점은 스택이 아니라 이 문서의 편집 단계 번호다(`EditSnapshotHistory::getEditStep`). 스택을 같이 쓰는 다른 문서(같은 창의 다른 파일)의 미저장은 그대로다.
         */
        void reset( TSaved saved )
        {
            _saved = std::move( saved );
            this->clear();
            EditSnapshotHistory<TSnapshot>::markSaved();
        }
        /** @brief 저장에 성공했습니다. 되돌리기 기록은 남습니다(저장 뒤에도 되돌릴 수 있다). 이 문서의 지금 단계가 저장 지점이 된다. */
        void markSaved( TSaved saved )
        {
            _saved = std::move( saved );
            EditSnapshotHistory<TSnapshot>::markSaved();
        }
        /** @brief 비동기 저장이 끝났습니다. 맡길 때의 값 @p saved 와 단계 @p editStep(`getEditStep`)이 저장 지점이다(그 사이 편집은 미저장으로 남는다). */
        void markSavedAt( TSaved saved, uint64 editStep )
        {
            _saved = std::move( saved );
            EditSnapshotHistory<TSnapshot>::markSavedAt( editStep );
        }
        const TSaved& getSaved() const { return _saved; }

    private:
        TSaved _saved;
    };
} // namespace sw::editor
