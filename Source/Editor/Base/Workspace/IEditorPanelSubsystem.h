/**
 * @file IEditorPanelSubsystem.h
 * @brief 아래 층(커맨드 · 작업 공간 · 뷰포트)이 패널과 도킹을 부르는 진입점입니다. 구현은 GUI 층의 패널 매니저(`EditorPanelCollectionSubsystem`)입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class CommandStack;
} // namespace sw

namespace sw::editor
{
    struct EditorPanelID;

    /**
     * @brief 열린 패널 창 하나가 Ctrl+Z 에 답하는 스택입니다(`IEditorPanelSubsystem::collectPanelCommandStacks`).
     * @details Ctrl+Z 를 처리하는 순간 키보드 포커스 창을 이 줄들과 맞춰 스택을 고른다(`chooseFocusedCommandStack`) — 미리 걸어 둔 스택은 한 프레임 늦는다.
     */
    struct EditorPanelCommandStack
    {
        uint32        _windowID{ 0 };     ///< 패널 창의 ImGui 창 id(`EditorPanel::getWindowID`)
        CommandStack* _pStack{ nullptr }; ///< 그 창이 답한 스택(`EditorPanel::findPanelCommandStack`). nullptr 이면 메인 스택
        bool          _bKeepFocusedStack{ false };
        string_view   _panelID{}; ///< 패널 등록 id(패널 매니저의 항목 글 — 이 목록을 쓰는 동안 산다). 앞 포커스 패널을 이 id 로 찾는다
    };

    /**
     * @brief 에셋 파일 하나를 연 문서입니다 — 에셋 id 와 미저장 여부(`IEditorPanelSubsystem::collectOpenDocuments`, 활성 씬은 부른 쪽이 더한다).
     * @details 옮기기 · 삭제 계획이 본다(감사 P0-4): 미저장 문서가 옮기는 에셋을 적었으면 디스크에서 고친 참조를 다음 저장이 옛 id 로 덮고, 연 문서를 지우면 다음 저장이 파일을 되살린다.
     */
    struct EditorOpenDocument
    {
        string _assetID;
        bool   _bDirty{ false };
        string _unsavedText{};        ///< 미저장 문서의 글(`EditorDocumentPanelBase::captureUnsavedText`) — 디스크에 아직 없는 참조를 옮기기 계획이 찾는다
        bool   _bFollowsMove{ true }; ///< 이 문서 자신을 옮겨도 미저장 편집이 새 자리를 따라간다
    };

    /** @brief dirty 도구 문서를 저장할 범위입니다(`IEditorPanelSubsystem::saveDirtyDocuments`). */
    ENUM()
    enum class EditorDocumentSaveScope : uint8
    {
        Focused, ///< 열려 있고 포커스된 패널의 문서. 하나를 저장하면 멈춘다(Ctrl+S)
        All,     ///< 열린 패널 · 닫힌 패널의 모든 문서(미저장 확인의 Save)
    };

    /** @brief dirty 도구 문서 저장의 결과입니다. */
    ENUM()
    enum class EditorDocumentSaveResult : uint8
    {
        NothingToSave, ///< 범위 안에 dirty 문서가 없었다
        AllSaved,      ///< 저장한 문서가 있고 실패는 없다(Focused 는 하나를 저장한 순간 이것으로 끝난다)
        SomeFailed,    ///< 저장하지 못한 문서가 있다. 그 문서는 dirty 로 남는다
    };

    /**
     * @class IEditorPanelSubsystem
     * @brief 패널 열기 · 최대화와 도구 문서 저장을 패널 매니저 · 도킹을 모르고 부르는 인터페이스입니다(`editor::EditorSubsystem::getSubsystem<IEditorPanelSubsystem>()`).
     * @details 커맨드는 ImGui 없는 동작이라 패널 매니저(GUI)를 include 하지 않습니다. 언리얼에서 에셋 편집기를 여는 쪽이
     *          `UAssetEditorSubsystem` 진입점만 보고 탭 매니저(Slate)를 모르는 것과 같습니다.
     */
    class IEditorPanelSubsystem : public EditorSubsystem
    {
    public:
        ~IEditorPanelSubsystem() override = default;

        /** @brief 패널을 열고 그 창(탭)을 다음 프레임에 앞으로 둡니다. 그 id 의 패널이 없으면 false 입니다. id 는 형식(`EditorPanelID`)이라 글자를 넘길 수 없습니다. */
        virtual bool focusPanel( EditorPanelID panelID ) = 0;
        /** @brief 지금 배치를 임시 레이아웃으로 저장하고 @p keepPanelID 밖의 패널을 닫은 뒤 그 패널을 앞으로 둡니다. 저장하지 못했으면 false 입니다. */
        [[nodiscard]] virtual bool maximizePanel( EditorPanelID keepPanelID ) = 0;
        /** @brief 최대화 전 배치(임시 레이아웃)를 다음 프레임에 되읽습니다. 그 파일이 없으면 false 입니다. */
        [[nodiscard]] virtual bool restoreMaximizedLayout() = 0;

        /** @brief @p scope 안의 dirty 도구 문서를 저장하고 결과를 돌려줍니다(`EditorPanelCollectionSubsystem::saveDirtyDocuments`). */
        [[nodiscard]] virtual EditorDocumentSaveResult saveDirtyDocuments( EditorDocumentSaveScope scope ) = 0;
        /** @brief 모든 dirty 도구 문서를 저장하지 않고 버립니다. */
        virtual void discardAllDirtyDocuments() = 0;
        /** @brief 열린 패널 · 닫힌 패널을 모두 포함한 dirty 문서 개수입니다. */
        virtual uint32 countDirtyDocuments() const = 0;
        /** @brief 에셋 파일을 연 문서 패널마다 한 줄을 @p outList 끝에 더합니다(연 경로가 없는 상태 문서 · 아직 연 문서가 없는 패널은 빠진다). */
        virtual void collectOpenDocuments( vector<EditorOpenDocument>& outList ) const = 0;
        /** @brief 지금 키보드 포커스가 있는 창의 id(@p outFocusedWindowID, 없으면 0)와 열린 패널마다 그 창이 답하는 스택(@p outList, 비우고 채운다)입니다. */
        virtual void collectPanelCommandStacks( uint32& outFocusedWindowID, vector<EditorPanelCommandStack>& outList ) const = 0;

        /**
         * @brief Ctrl+Z 가 갈 스택을 고릅니다. 포커스 창(@p focusedWindowID)이 패널이면 그 답(메인이면 @p pMain), 패널이 아니거나(메뉴 · 팝업) 겨눈 스택을 지키는 창(History)이면
         *        앞서 포커스였던 패널(@p rememberedPanelID, `EditorFocusUtil::setFocusedPanel`)의 지금 답, 그 패널이 열려 있지 않으면 @p pMain 입니다.
         * @details 처리하는 순간의 포커스로 고른다 — 포커스를 옮긴 바로 그 프레임의 Ctrl+Z 도 새 창의 스택으로 간다. 메뉴의 Edit > Undo 는 메뉴가 포커스라 앞 창의 것이다.
         *          앞 포커스는 스택 포인터가 아니라 패널 id 로 기억한다 — 스택이 사라지거나 창이 닫힐 때 손으로 풀 일이 없고(풀기를 잊으면 사라진 스택을 겨눴다), 닫힌 패널은 목록에 없다.
         */
        static CommandStack* chooseFocusedCommandStack( uint32 focusedWindowID, const vector<EditorPanelCommandStack>& listPanel, string_view rememberedPanelID, CommandStack* pMain )
        {
            if ( focusedWindowID != 0 )
            {
                for ( const EditorPanelCommandStack& panel : listPanel )
                {
                    if ( panel._windowID != focusedWindowID )
                        continue;
                    if ( panel._bKeepFocusedStack )
                        break;
                    return panel._pStack != nullptr ? panel._pStack : pMain;
                }
            }
            for ( const EditorPanelCommandStack& panel : listPanel )
            {
                if ( rememberedPanelID.empty() == false && panel._panelID == rememberedPanelID )
                    return panel._pStack != nullptr ? panel._pStack : pMain;
            }
            return pMain;
        }
    };
} // namespace sw::editor
