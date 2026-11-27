/**
 * @file MeshModifiersPanel.h
 * @brief Mesh Modifiers 패널 — 대상 메시 고르기, 모디파이어 스택(추가 · 켜짐 · 위/아래 · 삭제), 매개변수 편집, 미리보기, 사이드카 저장, 베이크.
 * @details 매개변수 입력칸은 모디파이어의 선언(`MeshModifierParamDef`)만 보고 그린다 — 새 모디파이어는 이 패널을 고치지 않는다.
 *          선언의 선택 칸이 모양을 정한다 — 구역(`_pGroup`) · 툴팁 · 단위, NumberList 열 선언(행 × 열 표), 참조의 컴포넌트 걸러 보기, 경로의 확장자.
 *          곡선은 엔진 공용 곡선 편집기(`EditorCurveEditorState`)를 `MeshModifierParamEdit` 의 선형 키 어댑터로 쓴다.
 *          격자(Lattice) 모디파이어만 제어점 목록 입력칸을 더 그린다.
 *          하위 스택 경로 · 곡선 팝업을 연 자리 · 설명 캐시 · 워프 내보내기 경로 · 편집 묶기는 `MeshModifiersViewModel`(Model/, ImGui 없음)이 든다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"

#include "Editor/Common/GUI/Panel/EditorStateDocumentPanel.h"
#include "Editor/Common/Widgets/EditorCurveEditorState.h"

#include "GameFramework/Plugin/Editor/MeshModifiers/Model/MeshModifiersViewModel.h"

namespace sw::editor
{
    struct MeshModifierParamDef;
    struct MeshModifierRegistration;

    class DeformableModifier;
    class LatticeModifier;
    class MeshModifier;
    class MeshModifierEditorSubsystem;
    class MeshModifierStack;

    /**
     * @class MeshModifiersPanel
     * @brief 메시 모디파이어 확장의 도구 패널입니다.
     */
    class MeshModifiersPanel final : public EditorStateDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 열기(`EditorPanelRegistrySubsystem::setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "meshmodifiers.stack";

        MeshModifiersPanel();

        const utf8* getPanelTitle() const override { return "Mesh Modifiers"; }
        /** @brief 스택 목록 · 기즈모 · 매개변수 · 하위 스택이 세로로 길다 - 기본(640 x 420)이면 매개변수가 첫 화면 밖으로 밀린다. */
        EditorTextExtent getInitialPanelSize() const override { return EditorTextExtent::ofText( 75.0f, 47.0f ); }
        void             drawContent() override;
        /** @brief 스택을 사이드카 문서에 씁니다(닫기 · 종료 확인의 Save). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 세션의 사이드카 문서 하나입니다(`MeshModifierEditorSubsystem::findSidecarPath`). */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const override;
        /** @brief 대상을 바꿀 때마다 사이드카를 새로 읽으므로 세션이 기준을 든다(`MeshModifierEditorSubsystem::getSidecarWriter`). */
        AssetWriter& getAssetWriter() override;
        bool         canSaveDocument() const override;
        /** @brief 스택은 패널 밖의 세션(`MeshModifierEditorSubsystem`)에 살아 있어 창을 닫아도 잃지 않는다 — 닫기는 묻지 않고, 종료 확인만 미저장 스택을 묻는다. */
        bool shouldAskBeforeClose() const override { return false; }

    protected:
        [[nodiscard]] expected<string> tryMakeFileText( const DiskPath& absolutePath ) const override;
        /** @brief 지금 고른 메시의 사이드카면 true 입니다 — 다른 메시의 사본은 그 메시를 고를 때까지 기다립니다. */
        [[nodiscard]] bool isEditingFile( const DiskPath& absolutePath ) override;
        [[nodiscard]] bool applyFileText( const DiskPath& absolutePath, const string& text ) override;

    private:
        /** @brief 세션 스택이 사이드카와 다르면 패널 dirty 를 올리고, 같아지면 내립니다(닫기 · 종료 확인 · 제목 표시가 이 값을 본다). 스택이 기준이다. */
        void syncDocumentDirty() override;
        /** @brief 세션의 되돌리기 스택입니다 — Ctrl+Z · History 창이 창 단추와 같은 기록을 움직인다. 세션이 없으면 메인 스택입니다. */
        CommandStack* findPanelCommandStack() override;
        /** @brief "Don't Save" — 스택을 마지막으로 읽거나 쓴 사이드카 상태로 돌립니다. */
        void revertDocument() override;
        void drawTargetRow( MeshModifierEditorSubsystem& session );
        void drawStackList( MeshModifierEditorSubsystem& session );
        /**
         * @brief 추가 단추와 종류 메뉴를 그리고, 고르면 @p stack 맨 아래에 더합니다. 더한 번호를, 아니면 없음을 반환합니다.
         * @param pMarkPrefix 자동화 이름 접두(`<접두>.add` · `<접두>.category.<카테고리>` · `<접두>.item.<id>`)
         */
        optional<int32> drawAddMenu( MeshModifierEditorSubsystem& session, MeshModifierStack& stack, const utf8* pMarkPrefix );
        /**
         * @brief 스택의 줄(켜짐 · 이름 · 위/아래 · 삭제)을 그리고 바뀐 고른 번호를 반환합니다. 목록은 다 그린 뒤 고친다.
         * @param pMarkPrefix    줄 이름 칸의 자동화 이름 접두(`<접두>.<번호>`)
         * @param pOutEnterIndex 주면 묶음(Deformable) 줄에 ">" 단추를 두고, 누른 줄 번호를 받습니다.
         */
        int32 drawStackRows( MeshModifierEditorSubsystem& session, MeshModifierStack& stack, int32 selectedIndex, const utf8* pMarkPrefix, int32* pOutEnterIndex );
        /**
         * @brief 묶음 모디파이어의 하위 스택 편집 — 경로(`MeshModifiersViewModel::resolveNestedStack`)로 들어간 단계의 목록 · 추가 · 고른 하위 모디파이어의 기즈모와 매개변수.
         * @details 번호 경로 모델은 `DeformableModifier::findByPath` 다. 되돌리기는 바깥 스택 문서째(하위 스택은 `extra.stack`) 기록되므로 따로 두지 않는다.
         */
        void drawNestedStack( MeshModifierEditorSubsystem& session, DeformableModifier& root );
        /** @brief 보이는 하위 스택 @p shown 을 워프 정의 파일(`.mfwarp`)로 내보내는 경로 칸과 단추를 그립니다. */
        void drawWarpExport( const MeshModifierStack& shown );
        void drawSelectedModifier( MeshModifierEditorSubsystem& session );
        void drawGizmo( MeshModifierEditorSubsystem& session, MeshModifier& modifier );
        /** @brief 매개변수를 구역(`_pGroup`)별 접히는 머리로 묶어 그립니다. 구역 없는 매개변수는 맨 위입니다. */
        void drawParams( MeshModifierEditorSubsystem& session, MeshModifier& modifier );
        void drawParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex );
        /** @brief 곡선 매개변수를 그립니다(이름 + `drawCurveField`). */
        void drawCurveParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex );
        /**
         * @brief 곡선 미리보기를 그리고, 누르면 공용 곡선 편집기 팝업을 엽니다. 편집을 마칠 때 되돌리기 기록 하나로 값에 넣습니다.
         * @param itemIndex 곡선 목록의 항목 번호입니다. 단일 곡선이면 -1 입니다.
         */
        void drawCurveField( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex, int32 itemIndex, const FloatCurve& curve );
        /** @brief 곡선 목록을 항목마다 곡선 칸 + 위 · 아래 · 복제 · 삭제 단추로 그리고, 끝에 추가 단추를 둡니다. */
        void drawCurveListParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex );
        /** @brief NumberList 를 행 × 열 표로 그립니다(열 선언이 맞으면 이름 · 종류별 입력칸, 아니면 일반 숫자 열). */
        void drawNumberListParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex );
        /** @brief NumberList 의 칸 하나를 열 종류(실수 · 정수 · 콤보 · 벡터3)에 맞는 입력칸으로 그립니다. 값이 바뀌었으면 true 입니다. */
        [[nodiscard]] bool drawNumberCell( MeshModifierEditorSubsystem& session, const MeshModifierParamDef& def, bool bHasColumns, uint32 column, float32* pValue );
        /** @brief 씬 오브젝트 고르기 콤보와 "선택 사용" 단추를 그립니다. */
        void drawReferenceParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex );
        /** @brief 참조 목록을 항목마다 고르기 칸 + 위 · 아래 · 복제 · 삭제 단추로 그리고, 끝에 추가 단추를 둡니다. */
        void drawReferenceListParam( MeshModifierEditorSubsystem& session, MeshModifier& modifier, uint32 paramIndex );
        /** @brief 추가 메뉴 항목에 마우스가 있으면 모디파이어 설명을 툴팁으로 보입니다(설명은 항목마다 한 번 만들어 둡니다). */
        void drawRegistrationTooltip( const MeshModifierRegistration& registration );
        void drawLatticePoints( MeshModifierEditorSubsystem& session, LatticeModifier& lattice );
        void drawFooter( MeshModifierEditorSubsystem& session );
        /** @brief 입력칸이 값을 바꾼 직후 부릅니다. 끌기 한 번에 되돌리기 기록을 한 번만 남기고 미리보기를 다시 걸게 합니다. */
        void recordEdit( MeshModifierEditorSubsystem& session );
        /** @brief 입력칸을 그린 뒤 부릅니다. 끌기가 끝났으면 다음 편집이 새 기록을 남기게 합니다. */
        void finishItem();

    private:
        MeshModifiersViewModel _model;
        EditorCurveEditorState _curveState; ///< 열린 곡선 편집기 팝업 하나의 화면 상태(보기 · 끌기 · 작업 사본). 연 자리는 `_model` 이 든다
    };
} // namespace sw::editor
