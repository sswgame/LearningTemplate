/**
 * @file ReflectedItemListEditor.h
 * @brief 반사 XML 에셋의 목록 원소(효과의 방출기 · 물리 에셋의 바디)를 그리드로 고치는 편집 연산입니다. ImGui 를 모릅니다.
 * @details 편집 사본(`ReflectedXMLDocument`)을 쥐고 편집 알림 창구 · 원문 · 편집 가능 · 부모 id · 감출 칸 · 원소 프로퍼티 쓰기 · 복사 · 빼기를 한 곳에 둔다.
 *          뷰모델은 이것을 `EditorReflectedItemModel` 기반으로 들고, 목록 형식(`vector<TItem>`)을 아는 고른 원소 · 표 행 · 보기 상태만 맡는다.
 *          그리기는 `EditorPropertyGrid::drawItemEditor` 가 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    struct PropertyInfo;
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    class DocumentEditRecorder;
    class ReflectedXMLDocument;

    /** @class ReflectedItemListEditor @brief 파일 머리말 참고. 편집 사본 하나와 그 안의 목록 칸 하나(이름 · 원소 열쇠 칸)를 맡는다. */
    class ReflectedItemListEditor
    {
    public:
        /** @param listName 목록 칸 이름입니다. @param keyAttribute 원소의 열쇠 칸(`PROPERTY( InheritKey )`)입니다. 둘 다 정적 글(리터럴)이어야 한다. */
        ReflectedItemListEditor( string_view listName, string_view keyAttribute );
        ~ReflectedItemListEditor();
        ReflectedItemListEditor( const ReflectedItemListEditor& )            = delete;
        ReflectedItemListEditor& operator=( const ReflectedItemListEditor& ) = delete;

        /** @brief 편집 사본입니다. 읽기 · 비우기 · 저장 · 인스턴스 접근은 뷰모델이 이것으로 한다. */
        ReflectedXMLDocument&       editDocument() { return *_pDocument; }
        const ReflectedXMLDocument& getDocument() const { return *_pDocument; }

        /**
         * @brief 새 문서를 열 때 편집 사본을 맞춥니다. 원문을 못 읽었거나(@p bTextRead 거짓) 열지 못하면 사본을 비웁니다 — 앞 문서의 사본이 새 경로에 저장되지 않게 한다.
         * @return 원문을 읽었는데 열지 못했을 때만 이유입니다(부른 쪽이 경고를 남긴다).
         */
        [[nodiscard]] expected<void> openText( bool bTextRead, const TypeInfo& type, string_view text, string_view sourceID );
        /** @brief 편집 알림 창구를 겁니다(패널이 만들 때 한 번). */
        void registerDocumentEditRecorder( const DocumentEditRecorder& recorder );
        /** @brief 문서 원문입니다(되돌리기 단계). 열지 않았으면 빈 글입니다. */
        [[nodiscard]] string captureText() const;
        /** @brief 사본을 열었으면(고칠 수 있으면) true 입니다. 물려받은 문서(`_base`)는 부모와 다른 칸만 쓴다. */
        [[nodiscard]] bool isEditable() const;
        /** @brief 물려받은 부모의 에셋 id 입니다. 부모가 없으면 빈 글입니다. */
        [[nodiscard]] const string& getBaseID() const;
        /** @brief 고른 원소 @p selected 의 그리드가 감출 칸입니다 — 부모에도 있는 원소의 열쇠는 바꾸면 다른 원소가 된다. 감출 칸이 없으면 빈 이름입니다. */
        [[nodiscard]] hashed_string findHiddenProperty( optional<uint32> selected ) const;
        /** @brief @p index 번째 원소 @p pItem(형식 @p itemType)의 @p property 를 원문에 씁니다. 원문이 바뀌었으면 true 입니다(같은 글이면 false). */
        bool commitProperty( uint32 index, const void* pItem, const TypeInfo& itemType, const PropertyInfo& property );
        /** @brief @p index 번째 원소를 복사해 바로 뒤에 놓습니다. 바꿨으면 true 입니다. */
        [[nodiscard]] bool duplicate( uint32 index );
        /** @brief @p index 번째 원소를 뺍니다. 바꿨으면 true 입니다. */
        [[nodiscard]] bool remove( uint32 index );

    private:
        unique_ptr<ReflectedXMLDocument> _pDocument; ///< 편집 사본(원문이 정본)
        string_view                      _listName;
        string_view                      _keyAttribute;
    };
} // namespace sw::editor
