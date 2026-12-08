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
     * @tparam TSnapshot 되돌리기 한 단계의 값입니다(`EditSnapshotHistory`).
     * @tparam TSaved 저장한 값의 형식입니다(저장한 값으로 되돌리기 · 비동기 저장이 쓴다). 글이 정본인 문서는 `string`(기본)입니다.
     */
    template <typename TSnapshot, typename TSaved = string>
    class EditorDocumentState
    {
    public:
        using CaptureDelegate     = typename EditSnapshotHistory<TSnapshot>::CaptureDelegate;
        using ApplyDelegate       = typename EditSnapshotHistory<TSnapshot>::ApplyDelegate;
        using InteractionDelegate = typename EditSnapshotHistory<TSnapshot>::InteractionDelegate;
        using MeasureDelegate     = typename EditSnapshotHistory<TSnapshot>::MeasureDelegate;

        /** @brief 되돌리기 명령을 @p stack(문서 패널의 스택, 테스트는 자기 스택)에 올리고 저장한 값을 @p saved 로 둡니다. 스택은 이 상태보다 오래 산다. */
        explicit EditorDocumentState( CommandStack& stack, TSaved saved = TSaved{} )
            : _saved{ std::move( saved ) }
            , _history{ stack }
        {
        }
        EditorDocumentState( const EditorDocumentState& )            = delete;
        EditorDocumentState& operator=( const EditorDocumentState& ) = delete;

        /**
         * @brief 지금 값을 만드는 법과 되돌린 값을 넣는 법입니다(`EditSnapshotHistory::bind`). 모델의 생성자에서 한 번 겁니다.
         * @param readInteraction 끄는 구간을 쥘지 정할 때 읽는 위젯 · 기즈모 상태입니다. 창은 `EditorWidgets::getEditInteraction` 을 건다. 묶지 않으면 편집마다 한 단계다(초안 사본).
         */
        void bind( CaptureDelegate capture, ApplyDelegate apply, InteractionDelegate readInteraction = {} )
        {
            _history.bind( std::move( capture ), std::move( apply ), std::move( readInteraction ) );
        }
        /** @brief 셀 수 없는 스냅샷의 `bind` 입니다. @p measure 는 스냅샷 하나의 바이트입니다(`EditSnapshotHistory::bindMeasured`). */
        void bindMeasured( CaptureDelegate capture, ApplyDelegate apply, MeasureDelegate measure, InteractionDelegate readInteraction = {} )
        {
            _history.bindMeasured( std::move( capture ), std::move( apply ), std::move( measure ), std::move( readInteraction ) );
        }
        /** @brief 되돌리기 명령이 쌓이는 스택입니다(창이 Ctrl+Z 를 이리 보낸다). */
        CommandStack& getStack() const { return _history.getStack(); }

        /**
         * @brief 문서를 새로 읽었습니다. 저장한 값이 @p saved 이고 이 문서의 되돌리기 기록을 비우며, 지금이 저장 지점이다.
         * @details 저장 지점은 스택이 아니라 이 문서의 편집 단계 번호다(`EditSnapshotHistory::getEditStep`). 스택을 같이 쓰는 다른 문서(같은 창의 다른 파일)의 미저장은 그대로다.
         */
        void reset( TSaved saved )
        {
            _saved = std::move( saved );
            _history.clear();
            _history.markSaved();
        }
        /** @brief 저장에 성공했습니다. 되돌리기 기록은 남습니다(저장 뒤에도 되돌릴 수 있다). 이 문서의 지금 단계가 저장 지점이 된다. */
        void markSaved( TSaved saved )
        {
            _saved = std::move( saved );
            _history.markSaved();
        }
        /** @brief 비동기 저장이 끝났습니다. 맡길 때의 값 @p saved 와 단계 @p editStep(`getEditStep`)이 저장 지점이다(그 사이 편집은 미저장으로 남는다). */
        void markSavedAt( TSaved saved, uint64 editStep )
        {
            _saved = std::move( saved );
            _history.markSavedAt( editStep );
        }
        /** @brief 되돌리기 기록 없이 문서를 바꿨습니다(자동 저장 사본 되살리기). 다음 저장까지 미저장이다(`CommandStack::markUnsaved` 와 같은 자리). */
        void          markUnsaved() { _history.markUnsaved(); }
        const TSaved& getSaved() const { return _saved; }
        uint64        getEditStep() const { return _history.getEditStep(); }
        /**
         * @brief 이 문서의 편집 단계가 저장 지점과 다르면 true 입니다. 같은 값으로 고쳐 써도 편집 한 번은 미저장이다.
         * @details 언리얼은 트랜잭션 버퍼 하나에 패키지마다 dirty 를, Godot 은 history 마다 저장한 판을 둔다. 스택 판 번호로 보면 같은 창의 다른 파일 편집도 이 문서의 미저장이 된다.
         */
        [[nodiscard]] bool isUnsaved() const { return _history.isUnsaved(); }

        /**
         * @brief Model 의 편집 함수가 쓰는 창구입니다. `edit( 이름, mutate )` 가 mutate 앞에서 전 값을 잡고, 바뀌었을 때만 단계를 올린다.
         * @details 창구는 앞 선언으로 받는다 — 이 헤더는 View 가 Model 헤더를 거쳐 보는 허용 헤더라 막힌 작업 공간 헤더(`DocumentEditRecorder.h`)를 끌 수 없다.
         *          부르는 Model .cpp 가 그 헤더를 include 한다.
         */
        const DocumentEditRecorder& getEditRecorder() const { return _history.getEditRecorder(); }
        /** @brief 쥔 끄는 구간이 있고 위젯 · 기즈모를 놓았으면 한 단계로 올립니다. 패널이 그리기마다 부른다. */
        void flush() { _history.flush(); }
        /** @brief 끄는 구간을 쥐고 있으면 true 입니다. */
        [[nodiscard]] bool isHolding() const { return _history.isHolding(); }
        /** @brief 방금 기록한 편집을 되돌리고 다시 하기에서도 지웁니다(편집 거절). 되돌리기 · 다시 하기는 `getStack` 에만 있고, 넣기는 `bind` 의 apply 가 한다. */
        void cancelLast() { _history.cancelLast(); }

    private:
        TSaved                         _saved;
        EditSnapshotHistory<TSnapshot> _history;
    };
} // namespace sw::editor
