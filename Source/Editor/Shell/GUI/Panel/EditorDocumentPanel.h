/**
 * @file EditorDocumentPanel.h
 * @brief 포커스한 애셋 경로와 연동되어 필요할 때 여는 도구 패널의 기반 클래스입니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanelBase.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <utility>

namespace sw
{
    class CommandStack;
} // namespace sw

namespace sw::editor
{
    class DocumentEditRecorder;
    class EditorStateTextHistory;
    class EditorWorkspaceSubsystem;
    struct EditorAssetMoveEvent;

    /** @brief 문서 패널 파일 막대의 단추입니다(`EditorDocumentPanel::drawDocumentFileButton`). */
    ENUM()
    enum class EditorDocumentFileAction : uint8
    {
        Save,   ///< `saveDocumentAndClearDirty` — 저장 길은 하나다. 실패하면 dirty 가 남고 까닭은 상태 줄 · 로그에 있다
        Reload, ///< `reloadDocument` — 편집을 버리고 디스크에서 다시 읽는다
    };

    /** @brief 문서를 언제 읽는지입니다(`EditorDocumentPanel` 생성자). */
    ENUM()
    enum class EditorDocumentLoadPolicy : uint8
    {
        OnFocus, ///< 워크스페이스 포커스가 이 종류의 문서를 가리킬 때 읽는다
        OnOpen,  ///< 포커스가 없어도 첫 draw 에서 읽는다 - 기본 문서를 여는 용도
    };

    /**
     * @class EditorDocumentPanel
     * @brief 워크스페이스 포커스 경로가 지정한 애셋 종류와 맞으면 문서를 바꿉니다.
     * @details 닫기 확인(Save / Don't Save / Cancel)은 `EditorPanel::requestClose` 가 문서 패널이 아닌 패널과 함께 한다. 저장하지 않고 닫으면
     *          `revertDocument` 로 편집을 버린다(기본은 `reloadDocument`).
     *          파일 하나를 문서로 고치는 패널은 모두 이 기반으로 연다(언리얼 `FAssetEditorToolkit` 의 자리) — 콘텐츠 브라우저 · 패널 안 목록 · 경로 칸 · 시나리오(`asset.openScratch`)가
     *          같은 길(워크스페이스 포커스 → `canAcceptDocumentPath` → `loadDocument`)로 열고, 저장 왕복 시나리오(`panel.saveDocument` · `panel.reloadDocument`)가 사본 문서를 다룬다.
     *          자체 열기 길을 둔 패널(카탈로그 · 입력 맵 · 오디오 이벤트 · UI Preview · 어빌리티 카탈로그 · 데이터 테이블)은 시나리오가 사본을 가리킬 수 없어 이 기반으로 옮겼다.
     *          연 문서 경로가 없는 문서 패널(전역 변수 · 프로젝트 설정 · 메시 모디파이어)은 `EditorStateDocumentPanel` 이고, `EditorDocumentPanelBase` 은 이 둘만 상속할 수 있다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API EditorDocumentPanel : public EditorDocumentPanelBase
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 쌓여 있는 되돌리기 항목이 사라진 패널을 부르지 않게 표지를 비우고, 포커스가 이 문서의 스택을 겨누고 있으면 풉니다.
         * @details 기반(`EditorPanel` · `EditorDocumentPanelBase`)과 같이 공개 가상이다 — 패널은 `EditorPanel` 포인터로 지운다. 직접 만들기는 protected 생성자와 순수 가상이 막는다.
         */
        ~EditorDocumentPanel() override;

        const utf8*     getPanelTitle() const override;
        EditorDockSlot  getDefaultDockSlot() const override { return EditorDockSlot::Center; }
        EditorAssetType getDocumentType() const override { return _type; }
        /** @brief 지금 문서 글을 되돌리기와 같은 길(`restoreDocumentFromUndo`)로 적용하고 다시 직렬화한 글이 같은지 봅니다. 읽은 문서가 없거나 문서 글이 비면(글 되돌리기가 없다) 실패입니다. */
        [[nodiscard]] expected<void> validateUndoRoundTrip() final;
        /**
         * @brief 연 문서가 dirty 이고 지난 사본과 글이 다르면 그 id 와 글을 꺼냅니다. 상호작용 구간 중이면 미룹니다. 읽지 못한 문서 · 문서 글이 없는 패널은 사본이 없다.
         * @details 글은 주기(`EditorToolDefaults::_documentAutosave`)마다 한 번만 만든다 — 편집 알림마다 직렬화하지 않는다(감사 E-9).
         */
        [[nodiscard]] DocumentAutosaveResult takeAutosaveCopies( vector<EditorDocumentAutosaveEntry>& inoutListEntry ) final;
        /** @brief @p documentPath 가 지금 연 문서면 쓴 사본의 글 해시를 기억합니다. */
        void confirmAutosaveCopy( string_view documentPath, uint64 textHash ) final;

        // ------------------------------------------------------------------------------
        // 어떤 문서를 열지 정하는 판정 — "Open..." 후보 · 최근 목록 · 포커스 교체(ImGui 없음). 팝업과 콤보를 그리는 일은 패널이 한다.
        // ------------------------------------------------------------------------------

        /** @brief 종류가 맞고 `canAcceptDocumentPath` 가 받는 경로면 true 입니다. 포커스 매칭과 같은 판정이다. */
        [[nodiscard]] bool isDocumentPathAccepted( string_view assetPath ) const final;

        // 기반(`EditorDocumentPanelBase`)이 공개로 선언한 순수 가상이라 같은 공개로 겹쳐 쓴다.
        [[nodiscard]] string_view getDocumentAssetPath() const final { return _loadedAssetPath; }
        /** @brief 저장이 쓸 문서(`getSaveAssetPath`)의 디스크 자리입니다. 여러 파일을 쓰는 패널(캐릭터 · 데이터 테이블)이 재정의한다. 풀지 못하면 더하지 않는다 — 저장 자신이 이유를 남기고 진다. */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const override;
        /** @brief 문서 글(`captureDocumentText`)입니다 — 저장하지 않은 편집까지 담는다. */
        string captureUnsavedText() const override { return captureDocumentText(); }

    private:
        friend struct EditorDocumentPanelTestAccess; ///< 테스트만 비공개 멤버를 본다

        static constexpr uint32 kMaxRecentDocumentCount = 8;

    protected:
        /**
         * @param type 이 패널이 다루는 애셋 종류입니다.
         * @param loadPolicy `OnOpen` 이면 포커스가 없어도 첫 draw 에서 로드를 요청합니다. 기본 문서를 여는 용도입니다.
         * @param initialSize 떠 있는 창으로 처음 열 때의 크기입니다.
         */
        explicit EditorDocumentPanel( const EditorAssetType& type, EditorDocumentLoadPolicy loadPolicy, EditorTextExtent initialSize = kDefaultSize );

        /** @brief 패널 본문을 그립니다. */
        virtual void drawDocumentContent() = 0;

        /** @brief 포커스가 이 종류이고 현재 로드 경로와 다르면 true 입니다. */
        bool hasNewFocusedDocument() const;
        /** @brief 매칭된 포커스 경로를 반환합니다. 종류가 맞고 `canAcceptDocumentPath` 가 받는 경로만이며, 매칭이 없으면 빈 문자열입니다. */
        string_view getMatchingFocusedPath() const;
        /**
         * @brief 이 패널이 @p assetPath(에셋 id)를 문서로 받으면 true 입니다. 기본은 종류만 맞으면 받습니다.
         * @details 한 종류 안의 일부만 다루는 패널이 좁힌다(Data 종류 중 `*.vfx.xml` 만 보는 VFX 미리보기). "Open..." 목록은 이 판정에 더해 파일의 첫 종류가 이 패널의 종류여야 한다 — 포커스는 그보다 넓다(스프라이트 클립은 포커스한 이미지를 아틀라스로 열지만, 이미지를 모두 목록에 넣지는 않는다).
         */
        virtual bool canAcceptDocumentPath( string_view /*assetPath*/ ) const
        {
            return true;
        }
        /**
         * @brief 포커스 경로를 읽을 문서로 받아들이고 로드가 필요함을 표시합니다.
         * @details 열린 경로(`getLoadedAssetPath`)는 다음 `reloadDocument` 가 읽기에 성공한 뒤에야 바뀐다. 읽지 못하면 앞 문서의 경로가 그대로다.
         */
        void acceptFocusedDocument();
        /**
         * @brief 문서를 엽니다. 워크스페이스 포커스로 넘기며, 문서 교체와 미저장 확인은 다음 그리기의 `updateFocusedDocument` 가 한다.
         * @details 없는 경로를 넘기면 `loadDocument` 가 `ReadResult::Missing` 으로 빈 문서를 열 수 있다 — "새 문서" 단추가 이 길을 쓴다.
         */
        void requestOpenDocument( string_view assetPath );
        /** @brief dirty 이면 확인 팝업을 띄우고, 아니면 포커스 경로를 받아들입니다. */
        void updateFocusedDocument();
        /**
         * @brief "Open..." 버튼(이 종류의 에셋을 찾아 고르는 팝업)과 최근 문서 콤보를 한 줄에 그립니다.
         * @details 고른 문서는 워크스페이스 포커스로 넘긴다. 문서 교체와 미저장 확인은 다음 그리기의 `updateFocusedDocument` 가 한다.
         *          레이블은 `<패널 id>.open`, 팝업 검색 입력란은 `<패널 id>.open.search`, 목록 항목은 `<패널 id>.open.<파일 이름>` 이다.
         */
        void drawDocumentOpenBar( const utf8* pMarkPrefix );
        /**
         * @brief 파일 막대의 저장 · 다시 읽기 단추 하나를 앞 항목 옆에 그리고(자리가 없으면 다음 줄), 눌리면 그 동작을 합니다. 눌렸으면 true 입니다(미리보기 다시 걸기 같은 뒷일).
         * @details 레이블은 `<pMarkPrefix>.save` · `<pMarkPrefix>.reload` 이고 @p pTooltip 이 있으면 툴팁을 붙인다. 켜짐 조건(`BeginDisabled`)은 패널이 정한다.
         *          @p shape 가 `Icon` 이면 Save · Refresh 아이콘만 그리고 글은 툴팁에 둔다(머리 줄을 아이콘으로 줄인 머티리얼 · 머티리얼 그래프). 그 밖은 글 단추다.
         */
        bool drawDocumentFileButton( EditorDocumentFileAction action, const utf8* pMarkPrefix, const utf8* pTooltip, EditorButtonType shape = EditorButtonType::Text );
        /** @brief 최근에 연 문서 목록을 반환합니다. 새 것이 앞이고 최대 `kMaxRecentDocumentCount` 개입니다. */
        const vector<string>& getRecentDocumentPaths() const { return _listRecentPath; }

        const string& getLoadedAssetPath() const { return _loadedAssetPath; }
        /**
         * @brief 열린 문서(에셋 id)의 디스크 자리입니다 - 읽기와 쓰기가 같은 해석이다(R7, `AssetPaths::toDiskPath`: 전역 id 는 아직 없어도 그 도메인 아래, 상대 키는 이긴 있는 파일).
         * @details 읽기와 쓰기가 같은 `AssetPaths::toDiskPath` 해석을 사용한다. 문서가 없거나 경로를 풀 수 없으면 로그를 남기고 빈 값이다.
         */
        [[nodiscard]] optional<DiskPath> getDocumentDiskPath() const { return toDocumentDiskPath( _loadedAssetPath ); }
        /** @brief 문서 @p assetPath(에셋 id)의 디스크 자리입니다(`getDocumentDiskPath` 와 같은 해석). 읽는 동안(`loadDocument`)은 열린 경로가 앞 문서라 이것을 쓴다. 비었거나 풀 수 없으면 빈 값이다. */
        [[nodiscard]] static optional<DiskPath> toDocumentDiskPath( string_view assetPath );
        bool                                    isDocumentLoaded() const;
        bool                                    isDocumentLoadFailed() const { return _bLoadFailed == SW_TRUE; }
        /** @brief 다른 문서로 바꾸려는데 미저장 편집이 있어 "그래도 바꿀까요?" 확인을 기다리는 중이면 true 입니다. 이 동안 새 문서는 열리지 않습니다(자동화 감시 값이 읽는다). */
        bool isSwitchConfirmPending() const { return _bConfirmSwitch == SW_TRUE; }
        bool canSaveDocument() const override { return _bLoadFailed == SW_FALSE; }

        /**
         * @brief 문서를 읽고 결과를 표시합니다. 첫 그리기(`ensureDocumentLoaded`)와 패널의 Load, Reload 버튼이 호출합니다.
         * @details 읽을 경로는 받아들인 새 문서, 없으면 열린 문서다. 열린 문서도 없으면 포커스 문서를 받아들인다(`acceptFocusedDocument`). 그 경로를 `loadDocument` 에 넘기고,
         *          읽기에 성공해야 열린 경로를 바꾸고 최근 목록에 올린다. `Invalid` 면 앞 문서의 경로와 작업 공간 포커스로 되돌리고 저장을 막는다
         *          (파생이 읽기 앞에 상태를 비웠을 수 있어서다). 앞 문서가 없었으면 못 읽은 경로를 열린 경로로 두어 Reload 가 그 파일을 다시 읽는다.
         */
        void reloadDocument();
        /** @brief 아직 읽지 않았으면 읽습니다. 그리기 앞부분(`updateFocusedDocument` 다음)에서 호출합니다. */
        void ensureDocumentLoaded();

        /**
         * @brief 문서 글(`captureDocumentText`)을 저장이 쓸 문서(`getSaveAssetPath`)의 파일에 씁니다. 문서 글이 곧 파일 글인 패널은 이것을 쓴다.
         * @details 차이로 쓰는 문서(`_base`) · 여러 파일 · 다른 파일에 쓰는 패널만 재정의한다. 글이 없는 문서(읽기 전용 패널)는 쓰지 않고 false 다.
         *          저장에 성공하면 기반이 되돌리기 기준 · 미저장 · 자동 저장 사본 · 핫 리로드를 맞춘다(`onDocumentSaved`) — 파생은 쓰기만 한다.
         */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /**
         * @brief 저장하지 않고 닫거나 장면을 바꿀 때 편집을 버립니다. 기본은 디스크에서 문서를 다시 읽습니다(`reloadDocument`).
         * @details 기본이 있어야 한다. 구현이 없으면 "저장 안 함" 뒤에도 편집한 메모리 상태가 남아, 다시 열면 미저장 표시 없이 편집본이 보인다.
         *          문서가 읽기만으로 돌아오지 않는 패널(미리보기 씬을 쓰는 프리팹 창)이 재정의한다.
         */
        void revertDocument() override { reloadDocument(); }
        /** @brief 저장한 문서(`getLoadedAssetPath`)를 그 자리에서 캐시 · 씬 · 그것을 펼쳐 넣은 에셋에 반영합니다(`AssetHotReloadSubsystem::applySavedAsset`). 파일 감시의 늦은 사건을 기다리지 않는다. */
        void onDocumentSaved() override;
        /**
         * @brief 저장이 쓸 문서(에셋 id)입니다. 기본은 열린 문서이고, 다른 이름 저장 자리를 따로 정하는 패널(이미지로 연 스프라이트 클립 · 타일맵 · 캐릭터의 경로 칸)이 재정의한다.
         * @details 다른 이름 저장의 입구는 이것 하나다(언리얼 `FAssetEditorToolkit::SaveAssetAs` 자리). 패널은 이 자리에 쓰기만 한다. 열린 문서가 아니면 기반이 쓰기 전에 빈 자리인지 보고
         *          (`validateSaveAsTarget`), 쓰기가 성공해야 열린 경로 · 최근 목록 · 포커스 · 자동 저장 사본 · 디스크 기준을 이 자리로 옮긴다(`onDocumentSaved`). 실패하면 아무것도 바꾸지 않는다.
         */
        virtual string getSaveAssetPath() const { return _loadedAssetPath; }
        /**
         * @brief 저장할 문서가 새 자리에서 아직 다시 읽히지 않았으면 먼저 읽습니다(옮긴 뒤 그려지지 않은 창) — 모델이 옛 경로를 든 채 쓰지 않는다.
         *        다른 이름 저장(`getSaveAssetPath` 가 열린 문서가 아니다)이 있는 파일을 덮게 되면 false 입니다.
         */
        [[nodiscard]] bool prepareDocumentForSave() override;
        /**
         * @brief 에셋 하나가 @p oldPath 에서 @p newPath 로 옮겨졌습니다(옮긴 짝마다, 열린 문서의 다시 읽기보다 먼저).
         * @details 연 경로(`getLoadedAssetPath`) 말고 저장 · 다시 읽기 자리를 따로 든 패널(타일맵 · 캐릭터의 경로 칸, 프리팹의 격리 단계)이 그것을 고친다.
         */
        virtual void onAssetMoved( string_view /*oldPath*/, string_view /*newPath*/ ) {}
        /**
         * @brief 연 문서가 아닌 @p assetPath 에 쓰는 저장(다른 이름 저장)이 그 자리의 파일을 덮게 되면 알리고 false 입니다(`AssetWriter::validateCreate`). 연 문서 자신이나 빈 자리면 true 입니다.
         * @details 저장 앞(`prepareDocumentForSave`)에 기반이 `getSaveAssetPath` 로 부른다.
         */
        [[nodiscard]] bool validateSaveAsTarget( string_view assetPath ) const;
        /** @brief @p path(에셋 id 또는 절대 경로)의 쓸 자리를 @p outListPath 에 더합니다 — 쓰기와 같은 해석(`AssetPaths::toDiskPath`)이다. 비었거나 풀지 못하면 더하지 않는다. */
        static void appendFileToSave( string_view path, vector<DiskPath>& outListPath );
        /** @brief 끌기 · 글 칸 구간을 쥐고 있으면(아직 단계로 올리지 않았다) true 입니다(`EditorStateTextHistory::isHolding`). */
        bool hasUnsavedEditsOutsideStack() const override;
        /**
         * @brief 이 문서의 편집 알림 창구입니다 — 패널이 만들 때 자기 Model 에 넘기고, Model 이 문서를 바꾼 뒤 알린다(`DocumentEditRecorder::notifyEdited`, 감사 E-16).
         * @details View 는 창구 형식을 앞 선언만 본다(작업 공간 헤더) — 받아서 넘길 수만 있고 알릴 수는 없다. 패널이 쥐어 패널보다 먼저 사라지지 않는다.
         */
        const DocumentEditRecorder& getDocumentEditRecorder() const;
        /**
         * @brief 이 문서의 되돌리기 기록을 비웁니다. 문서를 (다시) 읽으면 부른다 — 쥔 단계는 앞 글의 구간이라 새 글에 붙이면 문서가 깨진다.
         * @details 비운 자리가 스택의 저장 지점이다(`CommandStack::clear`). 스택으로 dirty 를 읽는 파생(미리보기)이 비운 기록을 미저장으로 읽지 않는다.
         */
        void resetDocumentHistory();
        /** @brief 쥐고 있는 상호작용 구간이 끝났으면(활성 위젯이 없다) 그 구간을 한 단계로 기록합니다. */
        void flushDocumentInteraction() override;
        /** @brief 로드나 저장 직후에 Undo 기준 텍스트를 맞춥니다. */
        void syncDocumentUndoBaseline();
        /** @brief 현재 문서를 텍스트로 직렬화합니다. */
        virtual string captureDocumentText() const { return {}; }
        /**
         * @brief 텍스트 스냅샷을 문서에 적용합니다. 적용했으면 true 입니다.
         * @details 적용하지 못하면 문서를 부르기 전 그대로 두고 false 를 돌려준다. 되돌리기 스택이 그 결과로 위치를 옮기지 않는다(`CommandStack::undo`).
         *          글 되돌리기가 없는 패널(`captureDocumentText` 가 빈 글)은 기본대로 false 다.
         */
        [[nodiscard]] virtual bool applyDocumentText( string_view /*text*/ ) { return false; }
        /**
         * @brief 문서를 든 모델 @p model 에 @p path 를 읽힙니다(`loadDocument` 를 모델에 넘기는 패널의 몸통). 빈 경로는 고른 문서가 없다는 뜻이라 모델을 건드리지 않고 `Missing` 입니다.
         * @details 빈 경로를 모델에 넘기면 모델마다 다르게 진다. 읽기 없이 `Read` 로 받는 모델(메시 · 클립)은 빈 문서를 넘겨받아 미리보기를 비우고,
         *          캐시로 읽는 모델(머티리얼 · VFX · 래그돌)은 `Invalid` 를 돌려 기반이 저장을 막는다.
         */
        template <typename TModel>
        static ReadResult loadModelDocument( TModel& model, string_view path )
        {
            return path.empty() ? ReadResult::Missing : model.loadDocument( path );
        }
        /** @brief 열린 문서의 디스크 자리(`getDocumentDiskPath`)에 @p model 이 씁니다. 자리를 풀지 못하면 쓰지 않고 false 입니다(까닭은 해석 · 모델이 남긴다). */
        template <typename TModel>
        [[nodiscard]] bool saveModelDocument( TModel& model, AssetWriter& writer ) const
        {
            const optional<DiskPath> diskPath = getDocumentDiskPath();
            return diskPath.has_value() && model.saveDocument( writer, *diskPath );
        }

        template <typename TItem>
        static uint32 nextItemID( const vector<TItem>& list )
        {
            uint32 maxID{ 0 };
            for ( const TItem& item : list )
            {
                maxID = MathUtil::max( maxID, item._id );
            }
            return maxID + 1;
        }
        void drawContent() final { drawDocumentContent(); }

    private:
        /**
         * @brief @p path(에셋 id, 빈 글이면 연 문서 없음)의 문서를 (다시) 읽어 내용을 채웁니다. 기반의 `reloadDocument` 만 부르고, 읽음 · 못 읽음 표시도 기반이 결과를 보고 한다.
         * @details 경로는 이 인자로만 받는다. 읽는 동안 `getLoadedAssetPath` 는 앞 문서이고, 읽기에 성공해야 @p path 가 열린 경로가 된다(언리얼 `FAssetEditorToolkit` 이 연 에셋을 툴킷 하나가 드는 자리).
         *          `Missing` 은 새 문서이며 기본값으로 시작하고 저장하면 파일을 만든다. `Invalid` 는 저장을 막는다. 읽지 못한 파일을 이전 문서로 덮어쓰지 않기 위해서다.
         *          @p path 파일의 디스크 기준은 기반이 읽기 앞에 재어 받는다. 다른 파일도 읽어 고치는 패널(캐릭터의 몸 데이터 · 현지화 표)은 그 파일마다 읽기 앞에 `AssetReadBaseline` 을 만들어 `AssetWriter::acceptRead` 에 넘긴다.
         *          `Invalid` 면 열린 문서를 건드리지 않는다. 문서 모델이 있는 패널은 `EditorDocumentModel::loadDocument` 에 넘겨 이 약속을 형식으로 지킨다.
         */
        virtual ReadResult loadDocument( string_view path ) = 0;
        /**
         * @brief 받아들인 문서 · 열린 문서 · 포커스가 모두 없을 때 처음 읽을 문서(에셋 id)입니다. 기본은 없음입니다.
         * @details 기본 문서를 여는 패널(`EditorDocumentLoadPolicy::OnOpen`)이 데이터의 기본 경로를 돌려준다. 열린 경로는 기반 하나가 들어야 해서 파생이 그 경로를 따로 들지 않게 여기로 받는다.
         */
        virtual string getDefaultDocumentPath() const { return {}; }

        /** @brief 이 종류의 에셋 목록 팝업을 그립니다. */
        void drawOpenDocumentPopup( const utf8* pMarkPrefix );
        void drawUnsavedDocumentPopup();
        /** @brief 열기 팝업의 후보(이 종류이고 받을 수 있는 에셋)를 에디터 에셋 색인에서 모읍니다. */
        void collectOpenCandidates();
        /** @brief 문서 바꾸기를 취소했을 때 작업 공간의 포커스 에셋을 지금 문서로 되돌립니다. */
        void restoreFocusAfterCancel();
        /** @brief 글 @p text 를 되돌리기와 같은 길로 적용하고 쥔 구간의 기준선을 맞춥니다. 적용하지 못했으면 false 이고 문서는 그대로입니다. */
        [[nodiscard]] bool restoreDocumentFromUndo( string_view text );
        /** @brief 이 문서(이미 읽은 문서)의 자동 저장 복원 청이 있으면 사본 글을 되돌릴 수 있는 편집 한 단계로 적용합니다(`updateFocusedDocument` 가 그리기마다 부른다). */
        void applyPendingAutosaveRestore();
        /** @brief 글 기록의 대상(문서 글을 만들고 적용하는 법)을 겁니다. 만들 때와 다른 문서를 받아들일 때(`acceptFocusedDocument` — 앞 문서의 단계를 뺀 뒤) 부른다. */
        void bindTextSource();
        /** @brief 읽었거나 새 문서임을 표시합니다. 저장을 허용하고 되돌리기 기준을 맞추며, 읽기 앞에 잰 @p listBaseline 을 디스크 기준으로 받습니다(자리를 풀지 못한 문서면 비었다). */
        void markDocumentLoaded( const vector<AssetReadBaseline>& listBaseline );
        /** @brief 읽지 못했음을 표시합니다. 다시 읽으려 하지 않고(`isDocumentLoaded`) 저장을 막습니다(`canSaveDocument`). 다른 문서로 바꾸거나 다시 읽어 성공하면 풀립니다. */
        void markDocumentLoadFailed( string_view reason, string_view path );

        /**
         * @brief 색인 항목(`EditorAssetIndexEntry` — 패널 View 가 모델 헤더를 보지 않게 항목 형식은 템플릿 인자다)에서 종류가 @p type 이고 @p accept 가 받는 경로만 골라, 이름순 · 중복 없이 @p outListPath 에 씁니다(이전 내용은 지운다).
         * @details 후보의 경로가 ImGui ID 이기도 해서 같은 경로가 둘이면 한 줄만 눌린다. @p accept 는 패널의 `canAcceptDocumentPath` 이고 포커스 매칭과 같은 판정이다.
         */
        template <typename TEntry, typename TAccept>
        static void collectCandidates( const vector<TEntry>& listEntry, const EditorAssetType& type, TAccept&& accept, vector<string>& outListPath )
        {
            outListPath.clear();
            for ( const TEntry& entry : listEntry )
            {
                if ( entry._type == type && accept( string_view{ entry._path } ) )
                    outListPath.push_back( entry._path );
            }
            VectorUtil::sortUnique( outListPath );
        }

        /** @brief 최근 문서 목록 맨 앞에 @p assetPath 를 둡니다. 중복은 빼고 @p maxCount 개까지 남깁니다. 빈 경로는 무시합니다. */
        FUNCTION( TestCallable )
        static void rememberRecent( vector<string>& inoutListPath, string_view assetPath, size_t maxCount );
        /** @brief 포커스(@p focused, 이 패널이 받는 경로 또는 빈 글)가 지금 문서(@p loaded)와 다른 새 문서이면 true 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isNewFocus( string_view focused, string_view loaded );
        /** @brief 받아들일 문서입니다. 미저장 확인을 기다린 경로(@p pending)가 지금 포커스보다 앞섭니다. 확인하는 동안 포커스가 바뀌어도 사용자가 답한 문서를 연다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static string_view chooseDocumentToAccept( string_view pending, string_view focused );
        /**
         * @brief 문서 교체를 취소한 뒤 포커스를 지금 문서(@p loaded)로 되돌립니다. 열린 문서가 없으면 포커스를 비웁니다.
         * @details 포커스를 그대로 두면 다음 그리기가 또 새 문서로 보고 같은 확인 창을 띄워, 취소가 듣지 않는다.
         */
        FUNCTION( TestCallable )
        static void restoreWorkspaceFocusAfterCancel( EditorWorkspaceSubsystem& workspace, const string& loaded );
        /**
         * @brief 에셋 옮김 @p event 로 연 문서 경로 @p inoutLoaded 와 최근 목록 @p inoutListRecent 를 새 id 로 고칩니다(감사 P0-4).
         * @return 고친 뒤의 연 문서가 글을 고친 참조 파일이면 true 입니다 — 패널은 깨끗하면 디스크에서 다시 읽는다(미저장 참조자는 계획이 거절했다, `findDirtyReferrerDocument`).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool applyAssetMove( const EditorAssetMoveEvent& event, string& inoutLoaded, vector<string>& inoutListRecent );

    private:
        EditorAssetType                         _type;
        string                                  _loadedAssetPath;
        string                                  _pendingFocusPath;
        string                                  _acceptedAssetPath; ///< 받아들였지만 아직 읽지 않은 문서(`acceptFocusedDocument`). `reloadDocument` 가 읽기에 넘기고 비운다
        string                                  _savingAssetPath;   ///< 지금 저장이 쓰는 자리(`prepareDocumentForSave` 가 `getSaveAssetPath` 로 잡고 `onDocumentSaved` 가 열린 경로로 삼는다)
        string                                  _lastSavedDocumentText;
        Subscription                            _assetsMovedSubscription; ///< 작업 공간의 에셋 옮김 알림 — 열린 문서의 경로를 새 id 로 고친다
        unique_ptr<EditorStateTextHistory>      _pTextHistory;            ///< 문서 글 되돌리기(알림 창구 · 쥔 구간 · 단계). 패널이 사라지면 그 단계가 스택에서 빠진다. 작업 공간 형식이라 GUI 헤더는 앞 선언만 본다
        vector<string>                          _listRecentPath;
        vector<string>                          _listOpenCandidate; ///< 열기 팝업을 열 때 모은 이 종류의 에셋(에셋 id)
        fixed_string<constant::buffer::kMax128> _openFilter;
        vector<uint32>                          _listOpenShown;    ///< `_openFilter` 를 통과한 `_listOpenCandidate` 번호(프레임마다 다시 거르지 않는다)
        optional<string>                        _openShownFilter;  ///< `_listOpenShown` 을 만든 필터 글. 비면 후보를 다시 모은 것이라 다시 건다
        string                                  _movedText;        ///< 문서를 옮길 때의 글 — 새 자리에서 다시 읽은 뒤 미저장이던 편집을 얹고, 글이 같으면 되돌리기 기록을 잇는다(`markDocumentLoaded`)
        uint64                                  _lastCopyTextHash; ///< 디스크에 쓴 마지막 자동 저장 사본의 글 해시(`confirmAutosaveCopy`). 0 은 사본 없음이고 읽기 · 저장이 비운다
        uint8                                   _bLoaded        : 1;
        uint8                                   _bConfirmSwitch : 1;
        uint8                                   _bLoadFailed    : 1;
        uint8                                   _bMovedUnsaved  : 1; ///< 옮길 때 미저장이었다(`_movedText` 를 얹는다)
        [[maybe_unused]] uint8                  _reserved       : 4;
    };

    /**
     * @class EditorModelDocumentPanel
     * @brief 문서를 모델 하나가 드는 패널의 기반입니다. 모델을 쥐고 편집 알림 창구 · 읽기 · 되돌리기 글을 모델에 잇습니다 — 패널은 그리기와 저장만 적는다.
     * @details 패널마다 같은 넷(창구 걸기 · 읽기 · 글 만들기 · 글 적용)을 따로 적었고, 하나를 빠뜨려도 컴파일되어 되돌리기만 조용히 없었다. 모델에 없으면 이제 컴파일되지 않는다.
     *          앞뒤로 더 할 일이 있는 패널(캔버스 맞춤 · 이름 칸)만 재정의한다. 글이 모델 밖의 값에 달린 패널(머티리얼의 경로 · 리타깃 · 비헤이비어 트리)은 `EditorDocumentPanel` 을 바로 쓴다.
     * @tparam TModel `setDocumentEditRecorder` · `loadDocument( path )` · `captureText()` · `applyText( text )` 를 가진 뷰모델입니다(`EditorDocumentModel` 파생).
     * @tparam TPanel 패널 기반입니다 — 미리보기 씬이 있으면 `EditorPreviewPanel`, 노드 캔버스면 `EditorGraphDocumentPanelBase`.
     */
    template <typename TModel, typename TPanel = EditorDocumentPanel>
    class EditorModelDocumentPanel : public TPanel
    {
    protected:
        /** @brief 인자는 @p TPanel 의 생성자와 같습니다. */
        template <typename... TArgs>
        explicit EditorModelDocumentPanel( const EditorAssetType& type, TArgs&&... args )
            : TPanel{ type, std::forward<TArgs>( args )... }
            , _model{}
        {
            _model.setDocumentEditRecorder( TPanel::getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
        }

        ReadResult         loadDocument( string_view path ) override { return TPanel::loadModelDocument( _model, path ); }
        string             captureDocumentText() const override { return _model.captureText(); }
        [[nodiscard]] bool applyDocumentText( string_view text ) override { return _model.applyText( text ); }

    protected:
        TModel _model;
    };
} // namespace sw::editor
