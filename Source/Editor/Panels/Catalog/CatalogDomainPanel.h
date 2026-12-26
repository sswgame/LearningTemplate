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
#include "Core/Delegate/Delegate.h"

#include "Editor/Common/Widgets/Model/EditorTextFieldDraft.h"
#include "Editor/Panels/Catalog/CatalogPanelBase.h"
#include "Editor/Panels/Catalog/Model/CatalogDomainEditModel.h"

namespace sw
{
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    /** @brief 차례가 뜻인 항목 목록(진동 키 · 플레어 원소) 하나를 그리는 데 드는 것입니다(`CatalogDomainPanel::drawItemList`). */
    struct CatalogItemListDesc
    {
        Delegate<void( uint32, string& )> _makeLabel{};          ///< 항목 번호의 줄 글을 짓는다
        Delegate<bool( uint32 )>          _add{};                ///< 항목 번호 바로 뒤에 더하는 모델 명령
        Delegate<bool( uint32 )>          _remove{};             ///< 항목 번호를 빼는 모델 명령
        const utf8*                       _pItemName{ nullptr }; ///< 단추 표식의 항목 이름(`<앞말>.add<이름>` · `<앞말>.remove<이름>`)
        const utf8*                       _pAddLabel{ nullptr };
        const utf8*                       _pRemoveLabel{ nullptr };
        uint32                            _count{ 0 };
    };

    /**
     * @class CatalogDomainPanel
     * @brief 파일 머리말 참고.
     */
    class SW_EDITOR_API CatalogDomainPanel : public CatalogPanelBase
    {
    public:
        CatalogValidationState getValidationState() const final;

    protected:
        /** @param desc 틀 설정입니다(처음 크기 · 표식 앞말 · 목록 폭). 이 창이 여는 에셋 종류는 편집 모델의 것이다(`CatalogDomainEditModel::getKind`). */
        explicit CatalogDomainPanel( const CatalogPanelDesc& desc );

        /** @brief 파생이 든 편집 모델입니다. 모델은 `getDocumentCommandStack()` 으로 만들어 편집이 이 창의 문서 스택에 오른다. */
        virtual CatalogDomainEditModel&       editDomainModel()      = 0;
        virtual const CatalogDomainEditModel& getDomainModel() const = 0;
        /** @brief 다른 문서를 읽은 직후 부릅니다(고름 · 화면 상태를 새 문서에 맞춘다). 기본은 아무 일도 하지 않습니다. */
        virtual void onDomainDocumentLoaded() {}
        /** @brief 자동화 표식의 앞말입니다(`CatalogPanelDesc::_pMarkPrefix`). */
        const utf8* getMarkPrefix() const { return _pMarkPrefix; }

        /** @brief 편집 명령의 답을 상태 줄에 옮깁니다. 고쳤으면 앞 검증 결과 · 상태 글을 지우고, 거절됐으면 그 이유를 적는다. */
        void reportEdit( bool bEdited );
        /**
         * @brief 행을 그릴 수 없는 문서(읽지 못한 파일 · 깨진 원문 · 런타임 로더가 읽지 못하는 글)면 까닭을 그리고 true 입니다. 파생의 편집 화면이 맨 앞에서 부른다.
         */
        [[nodiscard]] bool drawLoadFailure();
        /**
         * @brief 원소 @p element 를 읽은 런타임 값 @p pValue(형식 @p type)의 칸을 이름표 열 하나로 그립니다. 칸마다 표식 `<앞말>.<pGroup>.<속성 이름>` 이 남는다.
         * @details 글 칸은 칸을 떠날 때(Enter 포함) 확정하고, 체크 상자 · 열거형은 고른 즉시다. 확정한 값은 다음 그리기 앞(`updateCatalog`)에 모델로 넘긴다 —
         *          그리는 중에 문서를 바꾸면 창이 읽던 런타임 값의 주소가 낡고, 그리기를 끊으면 방금 누른 다른 칸이 포커스를 잃는다.
         */
        void drawFieldRows( const utf8* pGroup, int32 element, const TypeInfo& type, const void* pValue );
        /**
         * @brief 항목 목록과 그 아래의 더하기 · 빼기 단추를 그리고, 누른 명령을 부른 뒤 @p inoutSelected 를 옮깁니다. 줄마다 표식 `<앞말>.item.<번호>` 가 남는다.
         * @details 더하면 새 항목(고른 것의 바로 뒤)을, 빼면 앞 항목을 고른다. 고른 항목이 없으면 두 단추가 꺼진다.
         */
        void drawItemList( const CatalogItemListDesc& desc, uint32& inoutSelected );

        bool                   canAcceptDocumentPath( string_view assetPath ) const final;
        const CatalogDocument& getCatalogDocument() const final;
        CatalogDocument&       editCatalogDocument() final;
        const string&          getCatalogStatus() const final;
        void                   setCatalogStatus( string_view status ) final;
        const vector<string>&  getValidationWarnings() const final;
        void                   validateSavedFile() final;
        void                   onCatalogSaved( string replacedText ) final;
        void                   onCatalogTextReplaced() final;
        /** @brief 지난 프레임에 끄던 칸을 놓았으면 그 구간의 편집을 되돌리기 한 단계로 올리고, 반사 칸(`drawFieldRows`)에 확정한 값을 넣습니다. */
        void updateCatalog() final;
        /** @brief 이 종류의 파일을 고르는 "Open..." 단추와 최근 문서 콤보입니다(`drawDocumentOpenBar`). */
        void drawToolbarLead() final;

    private:
        /** @brief 반사 칸에 확정했고 아직 모델에 넘기지 않은 값입니다. */
        struct FieldEdit
        {
            int32           _element{ 0 };
            uint32          _generation{ 0 }; ///< 확정할 때의 문서 판. 그 뒤 원문이 바뀌었으면(되돌리기 · 저장한 글로 되돌리기) 원소 번호가 낡아 버린다
            CatalogFieldRow _row{};
            string          _entered{};
        };

        ToolAssetLoadResult loadDocument( string_view path ) final;
        /** @brief 칸 @p row 의 위젯을 그립니다. 값을 확정한 프레임이면 @p outEntered 에 문서에 적을 글을 넣고 true 입니다. */
        [[nodiscard]] bool drawFieldValue( const CatalogFieldRow& row, string& outEntered );

    private:
        const utf8*             _pMarkPrefix;
        vector<CatalogFieldRow> _listFieldRow; ///< 그리는 반사 칸(그릴 때마다 채운다 — 저장 공간을 다시 쓴다)
        optional<FieldEdit>     _fieldEdit;    ///< 확정한 값. 다음 그리기 앞에 넣는다
        EditorTextFieldDraft    _fieldDraft;   ///< 반사 글 칸들이 나누는 초안
    };
} // namespace sw::editor
