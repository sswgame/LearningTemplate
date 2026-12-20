/**
 * @file EditorReflectedItemModel.h
 * @brief 반사 XML 에셋의 목록 원소를 그리드로 고치는 뷰모델의 기반입니다(`EditorDocumentModel` 에 편집 사본 `ReflectedItemListEditor` 를 더한다). ImGui 를 모릅니다.
 * @details 파생은 목록 형식(`vector<TItem>`)을 아는 쪽이라 고른 원소 · 표 행 · 보기 상태와, 읽기 · 저장 · 원소 편집 뒤의 일(`_items` 로 편집 사본을 고친다)만 맡는다.
 */
#pragma once
#include "Core/Container/string.h"

#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Common/Workspace/Asset/ReflectedItemListEditor.h"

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
        void registerDocumentEditRecorder( const DocumentEditRecorder& recorder )
        {
            _items.registerDocumentEditRecorder( recorder );
            EditorDocumentModel<TDocument>::registerDocumentEditRecorder( recorder );
        }
        /** @brief 문서 원문입니다(되돌리기 단계). 열지 않았으면 빈 글입니다. */
        string captureText() const { return _items.captureText(); }
        /** @brief 이 문서를 고칠 수 있으면 true 입니다. 물려받은 문서(`_base`)는 부모와 다른 칸만 쓴다. */
        [[nodiscard]] bool isEditable() const { return _items.isEditable(); }
        /** @brief 물려받은 부모의 에셋 id 입니다. 부모가 없으면 빈 글입니다. */
        const string& getBaseID() const { return _items.getBaseID(); }

    protected:
        EditorReflectedItemModel( string_view listName, string_view keyAttribute )
            : _items{ listName, keyAttribute }
        {
        }
        ~EditorReflectedItemModel() = default;

    protected:
        ReflectedItemListEditor _items;
    };
} // namespace sw::editor
