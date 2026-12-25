/**
 * @file CatalogDomainPanel.h
 * @brief 카탈로그 XML 한 종류를 그 데이터의 뜻으로 고치는 창(기술 프레임 · NPC 일정 · 리듬 채보 · 카트 코스)의 틀입니다.
 * @details 카탈로그 창의 틀(`CatalogPanelBase` — 툴바 · 저장 · 저장한 글로 되돌리기 · 검증 결과)에 "열린 파일은 도메인 편집 모델(`CatalogDomainEditModel`)의 세션" 이라는 정책을 채운다.
 *          파생은 모델을 멤버로 들고 목록(`drawCatalogList`)과 편집 화면(`drawCatalogEditor`)만 그린다. 여는 길은 문서 기반(`EditorDocumentPanel`)이라 콘텐츠 브라우저 · "Open..." ·
 *          시나리오(`asset.openScratch`)가 같은 길로 열고, 저장 뒤 검증은 카탈로그 창과 같은 판정(`CatalogFileSession::validateSavedFile`)이다.
 *          언리얼에서 `FAssetEditorToolkit` 위에 에셋 종류마다 편집기를 얹는 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Catalog/CatalogPanelBase.h"

namespace sw
{
    struct AssetTypeDesc;
} // namespace sw

namespace sw::editor
{
    class CatalogDomainEditModel;

    /**
     * @class CatalogDomainPanel
     * @brief 파일 머리말 참고.
     */
    class SW_EDITOR_API CatalogDomainPanel : public CatalogPanelBase
    {
    public:
        CatalogValidationState getValidationState() const final;

    protected:
        /**
         * @param desc 틀 설정입니다(처음 크기 · 표식 앞말 · 목록 폭).
         * @param kind 이 창이 여는 에셋 종류입니다(접미사 · 경로 규칙으로 가른다, `AssetRefBase::isPathOfTarget`). 종류 서술은 프로그램이 끝날 때까지 사는 상수다.
         */
        CatalogDomainPanel( const CatalogPanelDesc& desc, const AssetTypeDesc& kind );

        /** @brief 파생이 든 편집 모델입니다. 모델은 `getDocumentCommandStack()` 으로 만들어 편집이 이 창의 문서 스택에 오른다. */
        virtual CatalogDomainEditModel&       editDomainModel()      = 0;
        virtual const CatalogDomainEditModel& getDomainModel() const = 0;
        /** @brief 다른 문서를 읽은 직후 부릅니다(고름 · 화면 상태를 새 문서에 맞춘다). 기본은 아무 일도 하지 않습니다. */
        virtual void onDomainDocumentLoaded() {}

        /** @brief 편집 명령의 답을 상태 줄에 옮깁니다. 고쳤으면 앞 검증 결과 · 상태 글을 지우고, 거절됐으면 그 이유를 적는다. */
        void reportEdit( bool bEdited );
        /**
         * @brief 행을 그릴 수 없는 문서(읽지 못한 파일 · 깨진 원문 · 런타임 로더가 읽지 못하는 글)면 까닭을 그리고 true 입니다. 파생의 편집 화면이 맨 앞에서 부른다.
         */
        [[nodiscard]] bool drawLoadFailure();

        bool                   canAcceptDocumentPath( string_view assetPath ) const final;
        const CatalogDocument& getCatalogDocument() const final;
        CatalogDocument&       editCatalogDocument() final;
        const string&          getCatalogStatus() const final;
        void                   setCatalogStatus( string_view status ) final;
        const vector<string>&  getValidationWarnings() const final;
        void                   validateSavedFile() final;
        void                   onCatalogSaved( string replacedText ) final;
        void                   onCatalogTextReplaced() final;
        /** @brief 지난 프레임에 끄던 칸을 놓았으면 그 구간의 편집을 되돌리기 한 단계로 올립니다. */
        void updateCatalog() final;
        /** @brief 이 종류의 파일을 고르는 "Open..." 단추와 최근 문서 콤보입니다(`drawDocumentOpenBar`). */
        void drawToolbarLead() final;

    private:
        ToolAssetLoadResult loadDocument( string_view path ) final;

    private:
        const AssetTypeDesc& _kind;
        const utf8*          _pMarkPrefix;
    };
} // namespace sw::editor
