/**
 * @file UndoRecorder.h
 * @brief 패널 인스턴스에 묶인 편집을 명령 스택(`CommandStack`)에 올리는 기록기입니다. 코드 단계를 만드는 곳은 이것 하나다(형식 없는 절반 — 헤더가 스택 형식을 끌지 않는다).
 * @details 상태 기록(`EditSnapshotHistory` — 편집 모델 · 상태 패널 · 문서 패널) · 미리보기 위젯 편집이 이것을 멤버로 든다.
 *          주인 교체(비우기), 편집 단계 번호(파일마다 저장 지점), 끄는 구간 동안의 상호작용 쥐기를 한 곳에서 한다.
 *          언리얼 `FScopedTransaction` 이 `UTransBuffer` 하나에만 쓰고, 유니티가 `Undo.RecordObject` 로만 기록하는 것과 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/Workspace/Undo/EditInteraction.h"

namespace sw
{
    class CommandStack;
    class ScopedCommandStackInteraction;
} // namespace sw

namespace sw::editor
{
    class DocumentEditRecorder;
    class UndoStepOwner;

    /**
     * @class UndoRecorder
     * @brief 명령 하나(되돌리기 · 다시 하기)를 스택에 올리고, 끄는 구간(끌기)의 편집을 한 단계로 올립니다. 사라지거나 비우면 자기 명령을 스택에서 뺍니다.
     */
    class SW_EDITOR_API UndoRecorder final
    {
    public:
        ~UndoRecorder();
        UndoRecorder( const UndoRecorder& )            = delete;
        UndoRecorder& operator=( const UndoRecorder& ) = delete;

        /** @brief 명령을 @p stack(문서 패널의 스택)에 올립니다. 스택은 이 기록기보다 오래 산다. 스택 없이는 만들 수 없다(묶지 않으면 Ctrl+Z · History 창이 닿지 않는 자기 스택에 쌓였다). */
        explicit UndoRecorder( CommandStack& stack );

        /**
         * @brief 명령을 올리고 새 편집 단계로 갑니다(`getEditStep`). @p heldBytes 는 @p undo · @p redo 가 함께 쥔 자료의 바이트입니다(되돌리기 바이트 한도가 센다, 다른 곳의 기록을 가리키기만 하면 0).
         * @details @p undo · @p redo 는 적용했으면 true 를 돌려준다. 적용하지 못하면 대상을 그대로 두어야 한다 — 스택이 위치를 옮기지 않는다(`CommandStack::undo`).
         *          적용한 뒤에만 편집 단계를 그 명령 앞 · 뒤 번호로 옮긴다. 콜백 안에서 미저장을 물으면 옮기기 전 상태의 답이다.
         */
        void push( string_view label, const Delegate<bool()>& undo, const Delegate<bool()>& redo, uint64 heldBytes );
        /** @brief 이 기록기가 올린 명령을 스택에서 모두 빼고 쥔 구간을 놓습니다(다른 기록기의 명령은 남는다). */
        void clear();
        /** @brief 명령이 올라가는 스택입니다. 되돌리기 · 다시 하기는 이 스택에만 있다(기록기에 두면 스택을 나눠 쓸 때 남의 맨 위 명령을 되돌린다). */
        CommandStack& getStack() const { return _stack; }

        /**
         * @brief 이 기록기 문서의 지금 편집 단계 번호입니다. 새 편집(`push`)마다 새 번호이고, 이 기록기의 명령을 되돌리거나 다시 하면 그 명령 앞 · 뒤 번호로 돌아간다.
         * @details 저장 지점은 스택이 아니라 이 번호로 둔다. 창 하나에 파일 여럿이 스택 하나를 쓰면(캐릭터 편집 창) 스택 판 번호로는 파일을 가를 수 없다.
         *          언리얼은 트랜잭션 버퍼 하나에 패키지마다 dirty 를, Godot `EditorUndoRedoManager` 는 history 마다 저장한 판을 둔다. 파일마다 저장 지점을 두는 쪽이다.
         */
        uint64 getEditStep() const { return _editStep; }
        /** @brief @p editStep 을 저장 지점으로 삼습니다. 비동기 저장은 맡길 때의 번호를 넘긴다. */
        void markSavedAt( uint64 editStep ) { _savePoint = EditSavePoint{ editStep }; }
        /** @brief 지금 단계를 저장 지점으로 삼습니다(읽은 직후 · 저장 직후). */
        void markSaved() { markSavedAt( _editStep ); }
        /** @brief 기록 없이 문서를 바꿨습니다. 새 단계로 가서 다음 저장까지 미저장이다. */
        void markUnsaved();
        /**
         * @brief 지금 단계가 저장 지점이 아니거나 끄는 구간을 쥐고 있으면 true 입니다. 같은 값으로 고쳐 써도 편집 한 번은 미저장이다(언리얼 · Godot 과 같다).
         * @details 쥔 구간의 편집은 문서를 이미 바꿨고 놓을 때 단계가 된다. 그동안도 미저장으로 답해야 끄는 중에 저장 표시 · 닫기 확인이 빠지지 않는다.
         */
        [[nodiscard]] bool isUnsaved() const { return isHolding() || _savePoint.isAt( _editStep ) == false; }

        // --- 끄는 구간 ------------------------------------------------------------------------------------------------

        /** @brief 지금 위젯 · 기즈모를 끄는 중인지 답합니다. 패널은 `EditorWidgets::getEditInteraction`(기즈모가 있으면 그 상태도)을, 테스트는 자기 값을 건다. */
        using InteractionDelegate = Delegate<EditInteraction()>;
        /**
         * @brief 편집 창구(`getEditRecorder`)가 부를 일입니다. @p captureBefore 는 편집 전 값을 잡고, @p pushBefore 는 잡은 값을 이름과 함께 한 단계로 올린다. 주인의 생성자가 한 번 부른다.
         * @param captureBefore 묶지 않으면 전 값을 주인이 늘 들고 있는 문서(글 문서)다. 그때만 창구가 고친 뒤의 알림(`DocumentEditRecorder::notifyEdited`)을 받는다.
         * @param readInteraction 끄는 구간을 쥘지 정할 때 읽습니다. 묶지 않으면 편집마다 한 단계다(끌기가 없는 초안 문서).
         */
        void bindEdit( Delegate<void()> captureBefore, Delegate<void( string_view )> pushBefore, InteractionDelegate readInteraction );
        /**
         * @brief Model 의 편집 함수가 쓰는 창구입니다. `edit` 이 mutate 앞에서 전 값을 잡고, 바뀌었으면 단계로 올린다(`bindEdit` 이 먼저다).
         * @details 끄는 중(Continuous)이면 구간을 쥐고 올리지 않는다. 구간의 전 값은 첫 편집의 것이고 `flush` 가 위젯을 놓은 뒤 한 단계로 올린다.
         *          끌기 한 번이 한 단계다(언리얼이 누를 때 `FScopedTransaction` 을 열고 뗄 때 닫는 것, Godot `MERGE_ENDS`).
         */
        const DocumentEditRecorder& getEditRecorder() const
        {
            SW_ASSERT( _pEditRecorder != nullptr ); // 주인이 `bindEdit` 하지 않았다
            return *_pEditRecorder;
        }
        /** @brief 쥔 구간이 있고 위젯 · 기즈모를 놓았으면 한 단계로 올립니다. 패널이 그리기마다 부른다. */
        void flush();
        /** @brief 쥔 구간이 있으면 위젯을 놓지 않았어도 한 단계로 올립니다. 기록할 대상을 바꾸기 앞에 부른다. */
        void commitHeld();
        /** @brief 쥔 구간을 올리지 않고 버립니다(구간의 전 값이 낡았다 — 문서를 새로 읽었다). */
        void dropHeld() { setHolding( false ); }
        /** @brief 끄는 구간을 쥐고 있으면 true 입니다(쥔 동안 이 스택은 되돌리기를 거절한다). */
        [[nodiscard]] bool isHolding() const { return _bHolding != 0; }

    private:
        /** @brief 구간을 쥐거나 놓습니다. 쥐면 스택 상호작용을 열고, 놓으면 닫는다. 단계를 올리기 앞에 놓아야 다음 Ctrl+Z 가 그 단계를 되돌린다. */
        void setHolding( bool bHolding );
        void beginEdit();
        void finishEdit( string_view label );
        void pushHeld( string_view label );

    private:
        CommandStack&                             _stack;         ///< 명령을 올릴 스택(문서 패널의 것)
        unique_ptr<UndoStepOwner>                 _pOwner;        ///< 올린 명령의 주인. 바꾸면 앞 주인의 명령이 스택에서 빠진다
        unique_ptr<DocumentEditRecorder>          _pEditRecorder; ///< `getEditRecorder`(`bindEdit` 이 만든다) — 헤더가 창구를 값으로 들면 View 가 막힌 헤더를 끈다
        unique_ptr<ScopedCommandStackInteraction> _pInteraction;  ///< 구간을 쥔 동안 되돌리기를 거절한다
        Delegate<void()>                          _captureBefore;
        Delegate<void( string_view )>             _pushBefore;
        InteractionDelegate                       _readInteraction;
        string                                    _heldLabel;    ///< 쥔 구간의 되돌리기 이름(구간의 마지막 편집)
        uint64                                    _editStep;     ///< `getEditStep`
        EditSavePoint                             _savePoint;    ///< 저장 지점의 편집 단계 번호
        uint64                                    _nextEditStep; ///< 다음 편집에 매길 번호(늘기만 한다)
        uint8                                     _bHolding : 1; ///< 끄는 구간을 쥐고 있다
        [[maybe_unused]] uint8                    _reserved : 7;
    };
} // namespace sw::editor
