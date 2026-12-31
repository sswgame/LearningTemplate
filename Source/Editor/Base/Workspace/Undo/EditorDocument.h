/**
 * @file EditorDocument.h
 * @brief 에디터 문서 하나입니다 — 되돌리기 기록 · 디스크 기준 · 미저장 판정 · 연 에셋 경로와 읽기 상태 · 자동 저장 사본의 해시(ImGui 없음).
 * @details 활성 씬(`EditorSceneSessionSubsystem::getSceneDocument` — 메인 스택) · 문서 패널(`EditorDocumentPanelBase`) · 메시 모디파이어 세션이 하나씩 든다. 미저장은 스택의 판 번호가 저장 지점과 다른 것과 쥔 글 구간으로만 본다.
 *          언리얼은 패키지마다 dirty 를 두고 저장 대화가 dirty 패키지를 모은다. Godot `EditorUndoRedoManager` 는 문서마다 history 와 저장한 판을 둔다.
 *          스택과 쓰기 문을 문서마다 한 벌로 묶는 Godot 쪽을 따른다. 창(패널)은 그리기와 열기 팝업만 든다(언리얼 `FAssetEditorToolkit` 과 `SDockTab` 의 경계).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/Asset/AssetWriter.h"

namespace sw
{
    class CommandStack;
    struct UndoBufferLimit;
} // namespace sw

namespace sw::editor
{
    template <typename TSnapshot, typename TSaved>
    class EditSnapshotHistory;
    struct EditorAssetMoveEvent;

    /**
     * @class IEditorDocumentContent
     * @brief 에셋 문서의 내용을 든 쪽(문서 패널)이 문서에 주는 일입니다. 문서는 경로 · 읽기 상태 · 기록을 들고 내용은 여기로만 묻습니다.
     * @details 작업 공간 층은 명령 층의 자동 저장(`EditorAutosaveSubsystem`)을 부르지 못해 사본을 지우는 일과 복원 청을 꺼내는 일도 여기로 받는다.
     */
    class IEditorDocumentContent
    {
    public:
        virtual ~IEditorDocumentContent() = default;

        /** @brief 로그에 적을 문서 창 이름입니다. */
        virtual const utf8* getTitle() const = 0;
        /** @brief 지금 문서를 글로 씁니다. 글이 없는 문서는 빈 글입니다. */
        virtual string captureText() const = 0;
        /** @brief 글을 문서에 넣습니다. 넣지 못하면 문서를 그대로 두고 false 입니다. */
        [[nodiscard]] virtual bool applyText( string_view text ) = 0;
        /** @brief @p path 의 파일을 읽어 내용을 채웁니다. `Invalid` 면 내용을 건드리지 않는다. */
        virtual ReadResult loadContent( string_view path ) = 0;
        /** @brief 열린 문서가 없을 때 처음 읽을 문서(에셋 id)입니다. 없으면 빈 글입니다. */
        virtual string getDefaultPath() const = 0;
        /** @brief 저장이 쓸 문서(에셋 id)입니다. 열린 문서가 아니면 다른 이름 저장이다. */
        virtual string getSavePath() const = 0;
        /** @brief 문서 밖(내용을 든 모델)까지 본 미저장입니다. */
        virtual bool isUnsaved() const = 0;
        /** @brief 에셋 하나가 옮겨졌습니다. 연 경로 말고 따로 든 자리를 고친다. */
        virtual void onAssetMoved( string_view oldPath, string_view newPath ) = 0;
        /** @brief 문서 @p path 의 자동 저장 사본을 지웁니다. */
        virtual void removeCopy( string_view path ) = 0;
        /** @brief 문서 @p path 의 복원 청이 있으면 사본 글을 @p outText 에 꺼내고 true 입니다. */
        [[nodiscard]] virtual bool takeRestoreText( string_view path, string& outText ) = 0;
    };

    /** @brief 워커가 미리 읽은 문서에 딸린 값입니다(`EditorDocument::read`). 비운 칸은 문서가 게임 스레드에서 만든다. */
    struct EditorDocumentPreparedRead
    {
        optional<AssetReadBaseline> _baseline; ///< 읽기 앞에 잰 디스크 기준
        optional<string>            _text;     ///< 읽은 내용의 글. 넘겨받은 뒤의 `IEditorDocumentContent::captureText` 와 같아야 한다
    };

    /** @class EditorDocument @brief 파일 머리말 참고. 옮기거나 복사하지 않는다(스택의 생존 표지 · 단계 주인 구독이 주소를 든다). */
    class SW_EDITOR_API EditorDocument final
    {
    public:
        /** @brief 빈 기록으로 시작합니다. 한도는 설정 값이다(`EditorUndoHistorySubsystem::makeConfiguredLimit`). */
        explicit EditorDocument( const UndoBufferLimit& limit );
        ~EditorDocument();
        EditorDocument( const EditorDocument& )            = delete;
        EditorDocument& operator=( const EditorDocument& ) = delete;

        // --- 되돌리기 · 미저장 --------------------------------------------------------------------------------------------

        /** @brief 이 문서의 되돌리기 스택입니다. 창에 포커스가 오면 Ctrl+Z 가 이리 간다(`EditorPanel::findPanelCommandStack`). */
        CommandStack& getStack() { return *_pStack; }
        /** @brief 스택의 편집(트랜잭션 · 상호작용)이 열려 있으면 true 입니다. 패널(뷰 층)은 스택 헤더를 include 하지 않고 이것으로 묻는다. */
        bool isEditOpen() const;
        /** @brief 이 문서가 읽은(쓴) 파일의 기준을 든 쓰기 문입니다. */
        AssetWriter&       getWriter() { return _writer; }
        const AssetWriter& getWriter() const { return _writer; }
        /**
         * @brief 문서 글의 되돌리기 기록입니다(단계는 이 문서의 스택에 오른다). 글로 되돌리는 문서만 걸어 쓴다(패널은 `bindBaseline`, 메시 모디파이어 세션은 `bind`).
         * @details 기록을 문서가 들어 창이 사라져도 스택과 함께 사라진다. 스택보다 먼저 사라지며 자기 단계를 뺀다.
         */
        EditSnapshotHistory<string, string>& getTextHistory() { return *_pTextHistory; }

        /** @brief 저장한 뒤 바뀐 것이 있으면 true 입니다(판 번호 != 저장 지점, 또는 아직 단계로 올리지 않은 글 구간을 쥐고 있다). */
        bool isUnsaved() const;
        /** @brief 지금 상태를 저장한 상태로 삼습니다. 저장에 성공한 직후 · 디스크와 같아진 직후에 부른다. */
        void markSaved();
        /** @brief 되돌리기 기록 없이 문서를 바꿨습니다. 다음 저장까지 미저장이다(`CommandStack::markUnsaved`). */
        void markUnsaved();

        /** @brief 스택을 Ctrl+Z 와 같은 판정(편집 잠금)으로 한 단계 되돌리거나 다시 합니다(`EditorUndoCommands`). */
        bool canUndo() const;
        bool canRedo() const;
        bool undo();
        bool redo();

        // --- 자동 저장 사본 -----------------------------------------------------------------------------------------------

        /** @brief 디스크에 쓴 사본 @p copyID 의 글 해시가 @p textHash 면 true 입니다(같은 글을 다시 내지 않는다). */
        bool isCopyWritten( string_view copyID, uint64 textHash ) const;
        /** @brief 워커가 사본 @p copyID 를 글 해시 @p textHash 로 디스크에 썼습니다. 문서가 깨끗해졌거나 바뀐 뒤에 온 확정도 받는다 — 그래야 다음 `takeStaleCopies` 가 그 사본을 지운다. */
        void confirmCopy( string_view copyID, uint64 textHash );
        /** @brief 쓴 사본 가운데 @p listKeptID 에 없는 것을 잊고 그 id 를 돌려줍니다. 부르는 쪽이 디스크에서 지운다. 읽지 못한 문서면 비었다 — 앞 편집의 마지막 사본일 수 있다. */
        [[nodiscard]] vector<string> takeStaleCopies( const vector<string>& listKeptID );

        // --- 에셋 문서(`linkContent`) — 연 경로 · 읽기 · 저장 -----------------------------------------------------------------

        /**
         * @brief 에셋 파일 하나를 여는 문서로 씁니다. 글 기록의 대상을 @p content 로 걸고 에셋 옮김을 따라갑니다. 생성 뒤 한 번 부르고, @p content 는 마지막 호출까지 살아 있어야 한다.
         * @param bReadOnOpen 참이면 포커스가 없어도 창의 첫 그리기가 읽습니다(기본 문서를 여는 창).
         */
        void linkContent( IEditorDocumentContent& content, bool bReadOnOpen );

        /** @brief 열린 문서의 에셋 id 입니다. 읽기에 성공해야 바뀐다. 없으면 빈 글입니다. */
        const string& getAssetPath() const { return _assetPath; }
        /** @brief 받아들인 문서까지 쳐서 가리키는 문서가 없으면 true 입니다. */
        bool hasNoPath() const { return _assetPath.empty() && _acceptedPath.empty(); }
        /** @brief 읽었거나(못 읽음 포함) 읽을 것이 없으면 true 입니다. */
        bool isRead() const { return _bRead == SW_TRUE; }
        /** @brief 마지막 읽기가 졌으면 true 입니다. 그동안 저장을 막는다. */
        bool isReadFailed() const { return _bReadFailed == SW_TRUE; }
        /** @brief 읽은 에셋을 열고 있으면 true 입니다(사본을 두고 되돌리는 문서). */
        bool hasReadAsset() const { return isRead() && isReadFailed() == false && _assetPath.empty() == false; }

        /** @brief 포커스 @p focusedPath(이 문서가 받는 경로 또는 빈 글)가 지금 문서와 다른 새 문서이면 true 입니다. */
        bool isNewPath( string_view focusedPath ) const;
        /** @brief 미저장 편집이 있어 @p focusedPath 로 바꾸기를 사용자 답까지 미룹니다. */
        void requestSwitch( string_view focusedPath );
        /** @brief `requestSwitch` 의 답을 기다리는 중이면 true 입니다. */
        bool isSwitchPending() const { return _pendingPath.empty() == false; }
        /** @brief 미룬 문서 바꾸기를 버립니다. */
        void cancelSwitch() { _pendingPath.clear(); }
        /**
         * @brief 에셋 포커스를 열린 문서로 되돌립니다. 열린 문서가 없으면 비웁니다(셸 없는 호스트면 아무 일도 없다).
         * @details 바꾸기를 취소하고 포커스를 그대로 두면 다음 그리기가 또 새 문서로 보고 같은 확인을 띄워, 취소가 듣지 않는다.
         */
        void restoreFocus() const;
        /**
         * @brief 다음에 읽을 문서를 받아들입니다. 답을 기다린 경로가 @p focusedPath 보다 앞선다 — 확인하는 동안 포커스가 바뀌어도 사용자가 답한 문서를 연다. 둘 다 비면 아무 일도 없다.
         * @details 앞 문서의 글 단계는 여기서 빠진다. 열린 경로는 읽기에 성공해야 바뀐다.
         */
        void acceptPath( string_view focusedPath );

        /** @brief 다음 `read` 가 읽을 문서(에셋 id)입니다 — 받아들인 문서, 없으면 열린 문서, 그것도 없으면 기본 문서. 다 없으면 빈 글입니다. 상태는 바꾸지 않습니다. */
        string getNextReadPath() const;
        /**
         * @brief `getNextReadPath` 의 문서를 읽습니다. 읽었으면 true 입니다.
         * @details `Invalid` 면 앞 문서의 경로와 포커스로 되돌리고 저장을 막는다(내용을 든 쪽이 읽기 앞에 상태를 비웠을 수 있다). 앞 문서가 없었으면 못 읽은 경로를 열린 경로로 두어
         *          다시 읽기가 그 파일을 다시 본다. 디스크 기준은 읽기 앞에 잰다.
         * @param prepared 내용을 든 쪽이 미리 읽어 둔 것으로 채울 때 그 읽기에 딸린 값입니다. 빈 칸은 지금 만듭니다.
         */
        bool read( EditorDocumentPreparedRead prepared = EditorDocumentPreparedRead{} );
        /** @brief 저장 앞에 부릅니다 — 옮긴 뒤 아직 다시 읽지 않았으면 읽고, 저장 자리를 잡습니다. 다른 이름 저장이 있는 파일을 덮게 되면 false 입니다. */
        [[nodiscard]] bool prepareSave();
        /** @brief 저장에 성공했습니다. 다른 이름 저장이면 그 자리가 열린 문서가 되고, 글 기준 · 사본 · 핫 리로드를 맞춥니다. */
        void finishSave();
        /** @brief 연 문서가 아닌 @p path 에 쓰면 있는 파일을 덮게 되는지 봅니다. 덮게 되면 알리고 false 입니다(`AssetWriter::validateCreate`). */
        [[nodiscard]] bool validateSaveTarget( string_view path ) const;

        /** @brief 이미 열린 문서에 자동 저장 복원 청이 있으면 사본 글을 되돌릴 수 있는 편집 한 단계로 적용합니다. 창이 그리기마다 부른다(열지 않은 문서는 읽은 직후에 적용한다). */
        void applyPendingRestore();
        /** @brief 지금 문서 글을 저장한 글 · 다음 편집의 기준으로 삼습니다. 읽은 직후 · 저장 직후에 부른다. */
        void syncTextBaseline();
        /** @brief 되돌리기 기록을 비웁니다. 문서를 새로 읽었다 — 쥔 단계는 앞 글의 구간이라 새 글에 붙이면 문서가 깨진다. */
        void clearHistory();
        /** @brief 지금 문서 글을 되돌리기와 같은 길로 다시 넣고, 다시 쓴 글이 같은지 봅니다. */
        [[nodiscard]] expected<void> validateUndoRoundTrip();
        /** @brief 마지막 편집 알림이 문서 전체 글을 만든 시간(us)입니다. 만든 적이 없으면 0 입니다. */
        uint64 getLastCaptureMicroseconds() const { return _lastCaptureMicroseconds; }

    private:
        void bindTextSource();
        /** @brief 글을 되돌리기와 같은 길로 넣고 쥔 구간의 기준선을 맞춥니다. 넣지 못했으면 false 이고 문서는 그대로입니다. */
        [[nodiscard]] bool restoreText( string_view text );
        void               finishRead( const vector<AssetReadBaseline>& listBaseline, optional<string>&& preparedText );
        void               failRead( string_view path );
        /** @brief 문서 @p path 의 사본을 지우고 쓴 적 없는 것으로 합니다. */
        void removeCopy( string_view path );
        /**
         * @brief 에셋 옮김을 따라 열린 경로를 새 id 로 고칩니다. 옮겼거나 디스크에서 글을 고친 참조 문서면 창의 다음 그리기가 다시 읽게 한다.
         * @details 옛 id 로 남으면 다음 저장이 옛 자리에 파일을 다시 만들거나 고친 참조를 옛 id 로 덮는다(감사 P0-4). 미저장 편집은 글로 들고 있다가 다시 읽은 뒤 얹는다(`finishRead`).
         */
        void followAssetMove( const EditorAssetMoveEvent& event );

    private:
        unique_ptr<CommandStack>                        _pStack;
        AssetWriter                                     _writer;
        unique_ptr<EditSnapshotHistory<string, string>> _pTextHistory;    ///< 스택 뒤에 둔다(먼저 사라지며 자기 단계를 스택에서 뺀다)
        unordered_map<string, uint64>                   _mapCopyTextHash; ///< 디스크에 쓴 사본의 id → 그 글의 해시
        IEditorDocumentContent*                         _pContent;        ///< 에셋 문서만. 씬 · 상태 문서는 nullptr
        Subscription                                    _assetsMovedSubscription;
        string                                          _assetPath;    ///< `getAssetPath`
        string                                          _acceptedPath; ///< 받아들였지만 아직 읽지 않은 문서(`acceptPath`)
        string                                          _pendingPath;  ///< 바꾸기 확인을 기다리는 문서(`requestSwitch`)
        string                                          _savingPath;   ///< 지금 저장이 쓰는 자리(`prepareSave` 가 잡고 `finishSave` 가 열린 경로로 삼는다)
        string                                          _movedText;    ///< 옮길 때의 글 — 새 자리에서 다시 읽은 뒤 미저장이던 편집을 얹고, 글이 같으면 되돌리기 기록을 잇는다
        uint64                                          _lastCaptureMicroseconds;
        uint8                                           _bRead         : 1;
        uint8                                           _bReadFailed   : 1;
        uint8                                           _bMovedUnsaved : 1; ///< 옮길 때 미저장이었다(`_movedText` 를 얹는다)
        [[maybe_unused]] uint8                          _reserved      : 5;
    };
} // namespace sw::editor
