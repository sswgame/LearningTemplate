/**
 * @file CatalogPanelBase.h
 * @brief 카탈로그 XML 창의 틀입니다. 툴바(저장 · 되돌리기 · 실행 취소) · 상태 줄 · 검증 결과 · 왼쪽 목록과 오른쪽 편집의 차례와 저장 · 저장한 글로 되돌리기 · 미저장 판정을 이 틀이 쥡니다.
 * @details 파생은 정책만 채운다: 열린 파일의 세션이 어디 있는지, 왼쪽 목록 · 오른쪽 편집에 무엇을 그리는지, 무엇으로 검증하는지.
 *          카탈로그 편집기(`CatalogPanel`, 모든 카탈로그 종류의 표) · 도메인 창(`CatalogDomainPanel`) · 어빌리티 카탈로그 창(`AbilityCatalogPanel`, 항목 · 참조)이 같은 세션
 *          (`CatalogFileSession` — 원문 · 상태 줄 · 검증 결과)을 고치므로 저장 · 되돌리기 차례가 갈라지지 않게 여기 하나만 둔다. 언리얼 `FAssetEditorToolkit` 이 툴바 · 저장 · 되돌리기를 쥐고 탭 내용만 파생이 채우는 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogFileSession.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

namespace sw::editor
{
    class CatalogDocument;

    /** @brief 카탈로그 창 하나의 틀 설정입니다. */
    struct CatalogPanelDesc
    {
        EditorTextExtent _initialSize;                                 ///< 떠 있는 창으로 처음 열 때의 크기
        const utf8*      _pMarkPrefix = nullptr;                       ///< 툴바 단추 표식의 앞말(`<앞말>.save` · `.revert` · `.undo`)
        EditorWidth      _listWidth   = EditorWidth::columns( 43.0f ); ///< 왼쪽 목록의 처음 폭(글자 칸 수)
    };

    /**
     * @class CatalogPanelBase
     * @brief 파일 머리말 참고.
     */
    class SW_EDITOR_API CatalogPanelBase : public EditorDocumentPanel
    {
    public:
        /** @brief 도구 창이라 문서 기반의 기본(가운데 탭) 대신 떠 있는 창으로 연다. */
        EditorDockSlot getDefaultDockSlot() const final { return EditorDockSlot::Floating; }

        /** @brief 마지막 검증의 결과입니다(감시 값). */
        CatalogValidationState getValidationState() const { return getCatalogSession().getValidationState(); }

    protected:
        explicit CatalogPanelBase( const CatalogPanelDesc& desc );

        /** @brief 문서의 저장 지점(편집 단계 번호)이 정본이다. 문서가 깨끗하면 스택 저장 지점을 지금 판으로 따라 찍는다(저장한 글로 되돌리기 · 저장 전 글 되살리기). */
        void syncDocumentDirty() final;

        /** @brief 파일을 열었으면 true 입니다(문서 패널의 열린 경로가 있다). */
        bool hasFile() const { return getLoadedAssetPath().empty() == false; }
        /** @brief 항목 `_base` 의 부모 파일을 읽는 곳입니다. 파생이 문서에 건다. */
        DataInheritanceAssetSource& getInheritanceSource() { return _inheritanceSource; }

        // 정책 — 파생이 채운다.
        /** @brief 열린 파일의 상태(원문 · 상태 줄 · 검증 결과 · 저장 직전 글)입니다. 파생이나 그 편집 모델이 하나를 든다. */
        virtual const CatalogFileSession& getCatalogSession() const = 0;
        virtual CatalogFileSession&       editCatalogSession()      = 0;
        const CatalogDocument&            getCatalogDocument() const { return getCatalogSession().getDocument(); }
        CatalogDocument&                  editCatalogDocument() { return editCatalogSession().editDocument(); }
        const string&                     getCatalogStatus() const { return getCatalogSession().getStatus(); }
        /** @brief 저장한 파일을 실제 로더로 읽어 결과를 세션에 남깁니다. 저장 뒤 틀이 부른다. 기본은 세션이 아는 종류의 로더입니다(`CatalogFileSession::validateSavedFile`). */
        virtual void validateSavedFile();
        /** @brief 원문이 통째로 바뀐 뒤(저장한 글로 되돌리기) 부릅니다. 원문에서 지은 표 · 항목을 다시 맞춘다. */
        virtual void onCatalogTextReplaced() = 0;
        /** @brief 왼쪽 목록입니다(파일 · 항목). 파일이 없어도 그린다. */
        virtual void drawCatalogList() = 0;
        /** @brief 오른쪽 편집입니다. 파일이 열렸을 때만 부른다. */
        virtual void drawCatalogEditor() = 0;
        /** @brief 파일이 없을 때 오른쪽에 보일 안내입니다. 그릴 때마다 읽어 현지화 언어를 따른다. */
        virtual const utf8* getNoFileHint() const = 0;
        /** @brief 그리기 앞에 한 번 돕니다(백그라운드 잡 꺼내기). */
        virtual void updateCatalog() {}
        /** @brief 툴바에서 저장 단추 앞입니다. */
        virtual void drawToolbarLead() {}
        /** @brief 툴바 끝입니다. 파일이 없으면 저장 단추와 함께 꺼진다. */
        virtual void drawToolbarTail() {}
        /** @brief 검증 실패 문장 바로 뒤입니다(이전 파일 되쓰기 단추). */
        virtual void drawValidationDetail() {}

        /** @brief 툴바 Revert. 마지막으로 저장한 글로 되돌린다. 되돌리기 기록은 남아 Undo 가 편집을 되살린다(디스크를 다시 읽는 문서 되돌리기와 다르다). */
        void revertToSavedText();
        void drawDocumentContent() final;
        /** @brief 문서 글은 카탈로그 원문이다. 편집 단계는 문서가 자기 기록으로 올리고, 이 글은 자동 저장 사본 · 옮긴 문서의 편집 · 되돌리기 왕복 점검이 쓴다. */
        string             captureDocumentText() const final;
        [[nodiscard]] bool applyDocumentText( string_view text ) final;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) final;

    private:
        void drawToolbar();
        void drawResult();

    private:
        DataInheritanceAssetSource _inheritanceSource; ///< 항목 상속의 부모 파일을 읽는 곳
        const utf8*                _pMarkPrefix;
        EditorWidth                _listWidth;
    };
} // namespace sw::editor
