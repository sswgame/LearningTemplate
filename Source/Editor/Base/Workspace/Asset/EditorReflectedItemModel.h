/**
 * @file EditorReflectedItemModel.h
 * @brief 반사 XML 에셋의 목록 원소(효과의 방출기 · 물리 에셋의 바디 · 얼굴 리그의 포즈)를 그리드로 고치는 뷰모델의 기반입니다(`EditorDocumentModel` 에 편집 사본 `ReflectedXMLDocument` 를 더한다). ImGui 를 모릅니다.
 * @details 파생은 목록 형식(`vector<TItem>`)을 아는 쪽이라 고른 원소 · 표 행 · 보기 상태와, 읽기 · 저장 · 원소 편집 뒤의 일만 맡는다. 원소 편집은 목록 이름을 주고 `_editCopy` 로 한다 —
 *          목록이 여럿인 에셋(표정 · 비즘)도 사본은 하나다. 그리기는 `EditorPropertyGrid::drawItemEditor` 가 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Base/Workspace/Asset/ReflectedXMLDocument.h"

namespace sw::editor
{
    class DocumentEditRecorder;

    /**
     * @class EditorReflectedItemModel
     * @brief 문서 @p TDocument 를 열고 목록 원소를 고치는 뷰모델의 기반입니다. 파일 머리말 참고.
     */
    template <typename TDocument>
    class EditorReflectedItemModel : public EditorDocumentModel<TDocument>
    {
    public:
        /** @brief 편집 알림 창구를 겁니다(패널이 만들 때 한 번). */
        void setDocumentEditRecorder( const DocumentEditRecorder& recorder )
        {
            _editCopy.setDocumentEditRecorder( recorder );
            EditorDocumentModel<TDocument>::setDocumentEditRecorder( recorder );
        }
        /** @brief 문서 원문입니다(되돌리기 단계). 열지 않았으면 빈 글입니다. */
        string captureText() const { return _editCopy.getText(); }
        /** @brief 이 문서를 고칠 수 있으면 true 입니다. 물려받은 문서(`_base`)는 부모와 다른 칸만 쓴다. */
        [[nodiscard]] bool isEditable() const { return _editCopy.isEditable(); }
        /** @brief 물려받은 부모의 에셋 id 입니다. 부모가 없으면 빈 글입니다. */
        const string& getBaseID() const { return _editCopy.getBaseID(); }

    protected:
        EditorReflectedItemModel()  = default;
        ~EditorReflectedItemModel() = default;

        /**
         * @brief 새 문서를 열 때 편집 사본을 맞춥니다. 원문을 못 읽었거나(@p bTextRead 거짓) 열지 못하면 사본을 비웁니다 — 앞 문서의 사본이 새 경로에 저장되지 않게 한다.
         * @return 원문을 읽었는데 열지 못했을 때만 이유입니다(부른 쪽이 경고를 남긴다).
         */
        [[nodiscard]] expected<void> openEditCopy( bool bTextRead, const TypeInfo& type, string_view text, string_view sourceID )
        {
            expected<void> opened{};
            if ( bTextRead )
                opened = _editCopy.load( type, text, sourceID );
            if ( bTextRead == false || opened.has_value() == false )
                _editCopy.clear();
            return opened;
        }

    protected:
        ReflectedXMLDocument _editCopy; ///< 편집 사본(원문이 정본)
    };
} // namespace sw::editor
