/**
 * @file EditorDocumentPanelBase.h
 * @brief 문서를 가진 에디터 패널의 기반입니다. 저장 차례 · 자동 저장 사본 · 닫기 확인을 여기만 가집니다. 문서 상태는 `EditorDocument` 가 듭니다.
 * @details 언리얼 `SDockTab`(패널 UI)과 `FAssetEditorToolkit`(문서)을 나눈 구조다. 문서 없는 패널은 미저장을 표시할 수 없고(`EditorPanel` 에 없다),
 *          문서 패널은 저장 · 되돌리기를 반드시 구현한다(순수 가상).
 */
#pragma once
#include "Core/Base/PassKey.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    struct EditorDocumentAutosaveEntry;
    struct EditorDocumentFileText;
    enum class EditorUnsavedChoice : uint8;
    class EditorDocument;
    class EditorDocumentPanel;
    class EditorStateDocumentPanel;

    /** @brief 문서 자동 저장 사본을 꺼낸 결과입니다(`EditorDocumentPanelBase::takeAutosaveCopies`). */
    ENUM()
    enum class DocumentAutosaveResult : uint8
    {
        Nothing,  ///< 쓸 것이 없다(깨끗하다 · 지난 사본과 같다 · 사본을 두지 않는 문서)
        Deferred, ///< 끌기 · 글 칸 같은 상호작용 구간 중이다 — 구간 중간 상태를 사본으로 두지 않게 다음 프레임으로 미룬다
        Ready,    ///< 사본으로 쓸 문서 id 와 글을 꺼냈다
    };

    /** @brief 문서 패널이 받는 문서의 넓이입니다. 한 파일을 여러 패널이 받으면 좁은 쪽이 연다(`EditorPanelCollectionSubsystem::choosePanelForDocument`). 값이 작을수록 좁다. */
    ENUM()
    enum class EditorDocumentScope : uint8
    {
        Dedicated, ///< 그 종류만 다루는 전용 창
        Catalog,   ///< 등록된 카탈로그 종류를 모두 받는 창(카탈로그 편집기)
        AnyData,   ///< 데이터 XML 이면 모두 받는 창(데이터 테이블)
    };

    /**
     * @class EditorDocumentPanelBase
     * @brief 저장할 문서를 가진 패널입니다. 파생은 `saveDocument` · `revertDocument` 를 구현하고 편집을 문서 스택(`getDocumentCommandStack`)의 단계로 올립니다.
     */
    class SW_EDITOR_API EditorDocumentPanelBase : public EditorPanel
    {
    public:
        ~EditorDocumentPanelBase() override;

        EditorDocumentPanelBase*       asDocumentPanel() final { return this; }
        const EditorDocumentPanelBase* asDocumentPanel() const final { return this; }

        /**
         * @brief 저장되지 않은 편집이 있으면 true 입니다. 문서(`getEditorDocument`)의 판 번호가 저장 지점과 다르거나, 아직 단계로 올리지 않은 편집이 있다(`hasUnsavedEditsOutsideStack`).
         * @details 가상 함수가 아니다. 판정을 기반 클래스가 문서 스택 하나로 하므로, 패널이 "* Unsaved changes" 를 화면에 띄우면서 Ctrl+S 와
         *          종료 확인에는 나타나지 않는 반쪽짜리 구현이 불가능하다.
         */
        bool isDocumentDirty() const;
        /** @brief 이 문서의 되돌리기 스택이다(`getEditorDocument`). 창에 포커스가 오면 Ctrl+Z 가 이리 간다(`EditorPanelCollectionSubsystem::updateFocusedCommandStack`). */
        CommandStack* findPanelCommandStack() final;
        /**
         * @brief 마지막 편집 알림이 문서 전체 글을 만든 시간(us)입니다(감시 값 `Editor.DocumentCaptureUs`). 만든 적이 없으면 0 입니다.
         * @details 되돌리기의 차이 저장(편집당 1 ms 초과 또는 기록 16 MB 초과 때)을 판정할 재는 장치다 — 단계는 이미 바뀐 구간만 들고 글은 한 벌만 든다.
         */
        uint64 getLastCaptureMicroseconds() const;
        /**
         * @brief `saveDocument()` 를 호출하고 성공했을 때만 dirty 를 지웁니다.
         * @details 모든 저장 경로가 이 함수를 거친다. 파생 클래스가 각자 구현하면 실패해도 dirty 를 지워 편집이 조용히 사라지거나, 성공해도 계속 미저장으로 남는다.
         *          저장이 쓸 파일(`collectFilesToSave`)을 모두 먼저 본다(`AssetWriter::validateSave`) — 읽기 전용이거나 연 뒤 밖에서 바뀐 파일이 있으면 `saveDocument` 를 부르지 않고 알린다.
         * @return 저장에 성공했으면 true 입니다. false 이면 dirty 는 그대로 남습니다.
         */
        [[nodiscard]] bool saveDocumentAndClearDirty();
        /** @brief dirty 이면 저장합니다. 이미 깨끗하거나 저장에 실패하면 false 입니다. */
        [[nodiscard]] bool trySaveDirtyDocument()
        {
            if ( isDocumentDirty() == false )
                return false;
            return saveDocumentAndClearDirty();
        }
        /**
         * @brief dirty 와 무관하게 디스크(또는 기본값)에서 문서를 다시 읽고 dirty 를 지웁니다(`revertDocument`).
         * @details 저장 왕복 확인(`panel.reloadDocument` — 저장 → 다시 읽기 → 저장이 같은 바이트인지)이 쓴다. 편집을 버리는 사용자 동작은 `discardDirtyDocument` 다.
         *          이름이 `saveDocumentAndClearDirty` 와 짝이다. 파생(`EditorDocumentPanel::reloadDocument`)과 같은 이름이던 때는 기반 포인터와 파생 형식으로 부른 길이 다른 함수였다.
         */
        void revertDocumentAndClearDirty()
        {
            revertDocument();
            clearDocumentDirty();
        }
        /** @brief dirty 이면 revertDocument() 를 호출하고 dirty 를 지웁니다. */
        void discardDirtyDocument()
        {
            if ( isDocumentDirty() )
                revertDocumentAndClearDirty();
        }
        /**
         * @brief 연 에셋 파일의 에셋 id 입니다. 연 경로가 없는 문서(`EditorStateDocumentPanel`)와 아직 연 문서가 없는 패널은 빈 글입니다.
         * @details 두 기반이 각각 정한다(순수 가상) — 옮기기 · 삭제 계획(`IEditorPanelSubsystem::collectOpenDocuments`)이 연 문서를 묻는 길이다(감사 P0-4).
         */
        [[nodiscard]] virtual string_view getDocumentAssetPath() const = 0;
        /**
         * @brief 지금 `saveDocument` 가 쓸 파일(디스크 절대 경로)을 @p outListPath 에 더합니다. `saveDocumentAndClearDirty` 가 쓰기 전에 하나씩 읽기 전용을 확인하고, 거절 시나리오(`panel.lockSaveFiles`)가 같은 목록을 잠근다.
         * @details 두 기반이 정한다(순수 가상) — 에셋 문서(`EditorDocumentPanel`)는 연 파일이 기본이고 다른 파일을 쓰는 패널이 재정의하며, 상태 문서(`EditorStateDocumentPanel`)는 패널마다 반드시 적는다.
         *          빠뜨리면 그 파일은 확인 없이 Core 원자적 쓰기에서 알림 없이 진다. 유니티 `AssetModificationProcessor.OnWillSaveAssets( paths )` 가 저장할 경로 목록으로 체크아웃을 묻는 자리다.
         */
        virtual void collectFilesToSave( vector<DiskPath>& outListPath ) const = 0;
        /** @brief @p assetPath(에셋 id)를 이 패널이 문서로 받으면 true 입니다. 연 문서 경로가 없는 상태 문서는 늘 false 입니다. */
        [[nodiscard]] virtual bool isDocumentPathAccepted( string_view /*assetPath*/ ) const { return false; }
        /** @brief 받는 문서의 넓이입니다. 기본은 전용이고, 여러 종류를 받는 창(카탈로그 편집기 · 데이터 테이블)만 재정의합니다. */
        virtual EditorDocumentScope getDocumentScope() const { return EditorDocumentScope::Dedicated; }
        /** @brief 저장하지 않은 문서의 글입니다(글이 없는 문서는 빈 글). 옮기기 계획이 디스크에 없는 새 참조를 여기서 찾는다(`EditorOpenDocument`). */
        virtual string captureUnsavedText() const { return {}; }
        /** @brief 닫기 확인(Save / Don't Save / Cancel)을 기다리는 중이면 true 입니다. */
        bool isCloseConfirmPending() const { return _bConfirmClose; }
        /**
         * @brief 되돌리기가 이 문서를 그대로 돌리는지 봅니다 — 지금 문서 글을 되돌리기와 같은 길로 다시 적용하고, 다시 직렬화한 글이 같아야 한다.
         * @details 되돌리기 전수 시나리오(`editor/undo_coverage` 의 문서 패널 단계 — `panel.expectUndoRoundTrip`)가 부른다(감사 E-16). 문서 되돌리기는 구간 전 글을
         *          적용해 돌리므로, 적용 → 직렬화가 같은 글이 아니면 Ctrl+Z 가 문서를 다른 상태로 돌린다. 두 기반이 정한다(순수 가상) — 상태 문서는 기록을
         *          자기 모델에 두어 글 왕복이 없다고 답한다. 언리얼 트랜잭션 테스트 · 유니티 Undo 테스트의 실행 → 되돌리기 → 상태 비교와 같은 자리다.
         */
        [[nodiscard]] virtual expected<void> validateUndoRoundTrip() = 0;
        /**
         * @brief 자동 저장 사본으로 쓸 문서 id · 글 · 글 해시(`_textHash`)를 @p inoutListEntry 끝에 더합니다(감사 E-1 — 문서 패널 자동 저장). 디스크에 쓴 사본(`confirmAutosaveCopy`)과 같은 글은 내지 않는다.
         * @details 낼 파일만 두 기반이 정한다(`collectFileTexts`). 깨끗하면 쓴 사본을 지우고, 상호작용 구간 중이면 미룬다. 글은 주기(`EditorToolDefaults::_documentAutosave`)마다 한 번만 만든다(감사 E-9).
         *          꺼낸 순간 사본이 있다고 보면, 워커가 쓰기에 지거나 주기가 묶음에서 뺀 사본은 글이 다시 바뀔 때까지 나오지 않는다. 그래서 확정은 쓴 뒤에 한다.
         *          언리얼 `FPackageAutoSaver` 가 dirty 패키지를 모두 사본으로 두고, 끌기 같은 상호작용 중이면 미루는 것과 같은 자리다.
         */
        [[nodiscard]] DocumentAutosaveResult takeAutosaveCopies( vector<EditorDocumentAutosaveEntry>& inoutListEntry );
        /**
         * @brief 워커가 사본 @p documentPath(`takeAutosaveCopies` 가 낸 id)를 글 해시 @p textHash 로 디스크에 썼습니다. 다음 꺼내기는 그 글을 다시 내지 않는다.
         * @details 자동 저장 주기(`EditorDocumentAutosaveScheduler`)가 쓰기 잡의 결과를 받아 사본을 낸 패널에만 부른다. 그 사이 저장했거나 다른 문서를 열었으면 다음 꺼내기가 그 사본을 지운다.
         */
        void confirmAutosaveCopy( string_view documentPath, uint64 textHash );

        // --- 셸(`EditorPanel::draw` · `requestClose`)이 부른다 ---------------------------------------------------------------

        /**
         * @brief 닫기 확인과 제목의 미저장 표시보다 먼저 부릅니다. 패널이 접혀 있어도 `draw()` 마다 부릅니다.
         * @details 문서 스택 밖의 값 비교로 미저장을 아는 모델을 든 패널이 여기서 `markDocumentDirty` · `clearDocumentDirty` 를 부른다. 기본은 아무 일도 하지 않는다.
         */
        virtual void syncDocumentDirty() {}
        /** @brief 패널을 그린 뒤 부릅니다(`EditorPanel::draw`). 끝난 끌기 · 글 칸 구간을 되돌리기 한 단계로 올리고, 저장 · 되돌리기로 깨끗해졌으면 자동 저장 사본을 지운다. */
        virtual void flushDocumentInteraction();
        /** @brief 미저장이면서 닫기 확인을 거쳐야 하면 확인을 걸고 true 입니다. */
        bool beginCloseConfirmIfNeeded();
        /** @brief 닫기 확인 모달을 그리고 고른 항목을 적용합니다(창 밖, 접힌 창도). */
        void drawCloseConfirm();

    private:
        /** @brief 닫힌 채 문서 패널을 만듭니다(문서는 열 때 읽는다). 아래 두 생성자의 몸통입니다. */
        explicit EditorDocumentPanelBase( EditorTextExtent initialSize );
        /**
         * @brief 닫기 확인에서 고른 항목을 적용합니다. 선택이 없으면 아무 일도 하지 않습니다.
         * @details Save 는 저장에 성공해야 닫는다(실패하면 열어 두어 편집을 지키고 확인도 끝낸다). Don't Save 는 `revertDocument` 로 편집을 버린 뒤 닫고, Cancel 은 열어 둔다.
         */
        void applyCloseChoice( EditorUnsavedChoice choice );

    protected:
        // 문서 패널의 기반은 이 둘뿐이다 — 열쇠를 둘만 만든다. 에셋 파일 하나를 고치는 패널이 직접 상속해 자체 열기 길과 문서 경로를 따로 들던 모양을 형식으로 막는다.
        /** @brief 에셋 파일 하나(워크스페이스 포커스로 연다)의 기반입니다. */
        EditorDocumentPanelBase( const OwnerKey<EditorDocumentPanel>& /*key*/, EditorTextExtent initialSize )
            : EditorDocumentPanelBase{ initialSize }
        {
        }
        /** @brief 연 문서 경로가 없는 상태 · 설정 묶음의 기반입니다. */
        EditorDocumentPanelBase( const OwnerKey<EditorStateDocumentPanel>& /*key*/, EditorTextExtent initialSize )
            : EditorDocumentPanelBase{ initialSize }
        {
        }

        /** @brief 지금 저장하면 쓸 파일과 그 글을 @p outListFile 에 더합니다(자동 저장 사본). 미저장일 때만 불린다. */
        virtual void collectFileTexts( vector<EditorDocumentFileText>& outListFile ) const = 0;
        /**
         * @brief 이 패널의 문서입니다(되돌리기 스택 · 디스크 기준 · 미저장 판정). 기본은 패널이 든 것이다.
         * @details 패널보다 오래 사는 세션이 문서를 드는 패널(메시 모디파이어)만 재정의한다. 스택 · 쓰기 문 · 미저장을 따로 재정의하던 세 길을 이 하나로 모았다.
         */
        virtual EditorDocument& getEditorDocument() const { return *_pDocument; }
        /** @brief 이 문서의 되돌리기 스택입니다. 문서 글 편집 · 미리보기 씬 편집 · 패널 모델의 명령이 모두 여기 간다. */
        CommandStack& getDocumentCommandStack();
        /**
         * @brief 문서 스택을 한 단계 되돌리거나 다시 합니다. 창의 Undo · Redo 단추가 부른다(View 는 스택 헤더를 보지 않는다).
         * @details Ctrl+Z · History 창과 같은 길이다. 되돌린 뒤 할 일은 단추가 아니라 기록기의 넣기 콜백에 둔다(`CatalogDocument::setUndoAppliedDelegate`). 단추에 두면 Ctrl+Z 로는 돌지 않는다.
         *          언리얼 · Godot 에셋 편집기의 되돌리기도 창(문서) 단위 하나다. 모델마다 되돌리기를 두면 창 스택 맨 위(다른 파일의 편집일 수 있다)를 되돌린다.
         */
        bool canUndoDocument() const;
        bool canRedoDocument() const;
        bool undoDocument();
        bool redoDocument();
        /**
         * @brief 창의 Undo · Redo 단추 한 쌍을 그립니다. Undo 는 @p bSameLineIfFits 면 자리가 있을 때 앞 항목 옆에, 아니면 새 줄에 놓이고 Redo 는 자리가 있으면 그 옆이다.
         * @details 레이블은 `<pMarkPrefix>.undo` · `<pMarkPrefix>.redo` 이고 기록이 없으면 단추가 꺼진다. 언리얼 에셋 편집기 도구 줄의 Undo · Redo 자리다.
         *          단추 글(`EdVerb.Undo` · `EdVerb.Redo`)은 이 함수만 읽는다 — 플러그인 패널이 자리를 재려고 에디터 글 키를 직접 쓰면 그 프로젝트의 글 모으기가 정의 없는 키로 진다.
         */
        void drawUndoRedoButtons( const utf8* pMarkPrefix, bool bSameLineIfFits = false );
        /**
         * @brief 문서(`EditorDocument::isUnsaved` — 스택 · 쥔 글 구간) 밖에 미저장 편집이 있으면 true 입니다. 그동안은 문서가 저장한 상태여도 미저장이다. 기본은 false 다.
         * @details 자기 기록을 따로 든 편집 모델(캐릭터 편집 창)이 답한다. 그동안 저장 지점을 잃게 하면(`markDocumentDirty`)
         *          되돌려 저장한 상태로 돌아와도 미저장으로 남고, 스택의 다른 편집과 섞여 판정이 하나가 아니게 된다. 그래서 판정에 더한다.
         */
        virtual bool hasUnsavedEditsOutsideStack() const { return false; }
        /**
         * @brief 닫을 때 미저장 편집을 확인해야 하면 true 입니다. 기본은 true 입니다.
         * @details 편집이 패널 밖(전역 변수 관리자처럼 바로 적용되는 곳)에 살아 있어서 패널을 닫아도 아무것도 잃지 않는 패널만 false 로 재정의한다.
         */
        virtual bool shouldAskBeforeClose() const { return true; }
        /** @brief 되돌리기 단계 없이 문서가 바뀌었음을 알립니다. 다음 저장까지 미저장이다(`EditorDocument::markUnsaved`). 스택에 단계를 올린 편집은 부르지 않아도 된다. */
        void markDocumentDirty();
        /** @brief 지금 상태가 디스크와 같습니다(읽은 직후 · 저장 직후). 지금 판을 저장 지점으로 삼는다(`EditorDocument::markSaved`). */
        void clearDocumentDirty();
        /** @brief 저장 앞에 부릅니다. false 면 저장하지 않습니다. 기본은 true 입니다(`EditorDocumentPanel` 이 옮긴 문서를 다시 읽고 다른 이름 저장 자리를 확인한다). */
        [[nodiscard]] virtual bool prepareDocumentForSave() { return true; }
        /** @brief 문서를 @p writer 로 디스크에 씁니다(다른 쓰는 길은 컴파일되지 않는다 — `DiskPath`). 성공하면 true 입니다. 부르는 곳은 `saveDocumentAndClearDirty` 하나다. */
        [[nodiscard]] virtual bool saveDocument( AssetWriter& writer ) = 0;
        /** @brief 이 문서가 읽은(쓴) 파일의 기준을 든 쓰기 문입니다(`getEditorDocument`). */
        AssetWriter& getAssetWriter();
        /**
         * @brief 지금 저장해도 되면 true 입니다. false 이면 `saveDocumentAndClearDirty` 가 `saveDocument` 를 호출하지 않고 false 를 반환합니다.
         * @details 문서를 읽지 못한 패널(깨졌거나 새 형식)은 이전 문서의 데이터를 가지고 있다. 그대로 쓰면 읽지 못한 파일을 이전 문서로 덮어쓴다.
         */
        virtual bool canSaveDocument() const { return true; }
        /**
         * @brief 저장에 성공한 직후 부릅니다. 기본은 아무 일도 하지 않습니다.
         * @details 에셋 문서 패널(`EditorDocumentPanel`)이 저장한 에셋을 감시를 기다리지 않고 핫 리로드 · 연쇄 리로드에 넘긴다(`AssetHotReloadSubsystem::applySavedAsset`).
         */
        virtual void onDocumentSaved() {}
        /** @brief 저장하지 않고 디스크나 기본값 상태로 되돌립니다. */
        virtual void revertDocument() = 0;

    private:
        uint8                      _bConfirmClose : 1; ///< 닫으려다 미저장 확인을 기다리는 중
        unique_ptr<EditorDocument> _pDocument;         ///< 이 패널의 문서(`getEditorDocument`). 작업 공간 형식이라 GUI 헤더는 앞 선언만 본다
    };
} // namespace sw::editor
