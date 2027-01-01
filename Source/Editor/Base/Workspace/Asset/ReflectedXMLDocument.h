/**
 * @file ReflectedXMLDocument.h
 * @brief 리플렉션 형식 하나로 읽는 XML 에셋(효과 · 물리 에셋)의 편집 사본입니다 — 프로퍼티 그리드가 인스턴스를 고치고, 고친 프로퍼티만 원문에 다시 씁니다. ImGui 를 모릅니다.
 * @details 직렬화기로 통째로 쓰면 주석 · 칸 배치가 사라지고 적지 않은 칸까지 적힌다. 그래서 원문(`CatalogXMLSource`)이 문서이고, 고친 칸의 글만 직렬화기에서 얻어 그 자리에 넣는다 —
 *          저장한 글은 엔진의 같은 직렬화기가 읽는다(카탈로그 편집기와 같은 원칙). 기본값과 같은 칸은 적혀 있지 않으면 적지 않는다.
 *          `_base` 로 물려받은 파일은 부모를 펼친 값을 고치고 부모와 다른 칸만 이 파일에 쓴다(열쇠 목록 원소마다 `AssetSaveUtil::makeCheckedDelta` — 부모 값으로 되돌린 칸은 빠진다).
 *          목록 원소는 열쇠(`PROPERTY( InheritKey )`)로 짚는다 — 열쇠 없는 목록은 통째로 바뀌는 칸이라 물려받은 문서에서 원소를 고치지 않는다.
 *          되돌리기는 문서 패널의 원문 단계다(`getText` · `applyText`, 편집 알림은 `DocumentEditRecorder`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Workspace/Asset/CatalogXMLText.h"

#include "Foundation/Reflection/ReflectedInstance.h"

namespace sw
{
    class DiskPath;
    struct DataInheritanceSchema;
    struct PropertyInfo;
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;
    class DocumentEditRecorder;

    /** @class ReflectedXMLDocument @brief 파일 머리말 참고. */
    class ReflectedXMLDocument
    {
    public:
        ReflectedXMLDocument();

        /** @brief 편집 알림 창구를 겁니다 — 문서 패널이 만들 때 한 번 건다. */
        void setDocumentEditRecorder( const DocumentEditRecorder& recorder ) { _pEditRecorder = &recorder; }

        /** @brief 원문 @p text 를 형식 @p type 의 문서로 엽니다(저장한 원문이 된다). 실패하면 이유이고 문서는 부르기 전 그대로입니다. @p sourceID 는 펼치기 오류에 적는 이름입니다(대개 에셋 id). */
        [[nodiscard]] expected<void> load( const TypeInfo& type, string_view text, string_view sourceID );
        /** @brief 비웁니다. */
        void clear();
        /**
         * @brief 원문을 @p writer 로 @p path 에 씁니다. 문서가 비었거나(`isEditable` 거짓 — 원문을 못 읽었거나 열지 못했다) 경로가 비면 쓰지 않고 경고와 함께 false 입니다.
         * @details 빈 문서를 열린 에셋 경로에 쓰면 에셋이 빈 글로 덮인다. 저장하는 뷰모델이 이 확인을 각자 하지 않게 문서가 쥔다.
         */
        [[nodiscard]] bool saveToFile( AssetWriter& writer, const DiskPath& path ) const;

        /** @brief 고칠 수 있으면(인스턴스가 있으면) true 입니다. */
        [[nodiscard]] bool isEditable() const { return _instance.isValid(); }
        /** @brief 물려받은 부모의 에셋 id(`_base`)입니다. 부모가 없으면 빈 글입니다. */
        const string& getBaseID() const { return _baseID; }
        /** @brief 목록 @p listName 의 @p index 번째 원소가 부모에도 있으면 true 입니다 — 열쇠를 바꾸면 다른 원소가 되므로 그리드가 열쇠 칸을 감춘다. */
        [[nodiscard]] bool isInheritedItem( string_view listName, uint32 index ) const;
        /** @brief 목록 @p listName 에서 고른 원소 @p selected 의 그리드가 감출 칸입니다 — 부모에도 있는 원소의 열쇠다(`isInheritedItem`). 고르지 않았거나 감출 칸이 없으면 빈 이름입니다. */
        [[nodiscard]] hashed_string findHiddenProperty( string_view listName, optional<uint32> selected ) const;
        /** @brief 지금 원문입니다. 미저장은 이 문서가 아니라 문서 패널의 스택 판 번호(`EditorDocumentPanelBase::isDocumentDirty`)로 본다 — 글 전체를 견주지 않는다. */
        const string& getText() const { return _source.getText(); }
        /** @brief 편집할 인스턴스입니다(형식은 `load` 의 것). 고칠 수 없으면 nullptr 입니다. 원문을 다시 읽으면(`applyText` · 원소 더하기 · 빼기) 주소가 바뀐다. */
        void* getInstance() const { return _instance.get(); }

        /** @brief 되돌리기 단계의 원문을 적용합니다(인스턴스를 다시 읽는다). 읽지 못하면 원문 · 인스턴스를 그대로 두고 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );
        /**
         * @brief 목록 @p listName 의 @p index 번째 원소 @p pItem(형식 @p itemType)의 프로퍼티 @p property 를 원문에 씁니다. 그리드가 인스턴스를 고친 직후 부른다.
         * @return 원문이 바뀌었으면 true 이고 알립니다. 적을 것이 없으면(같은 글 · 적지 않은 기본값 · 부모와 같은 값) false 입니다. 쓰지 못했으면 그 이유이고 오류 로그를 남깁니다 — 인스턴스에만 남은 값이라 저장되지 않는다.
         */
        [[nodiscard]] expected<bool> commitItemProperty( string_view listName, uint32 index, const void* pItem, const TypeInfo& itemType, const PropertyInfo& property );
        /** @brief 목록 @p listName 의 @p index 번째 원소를 복사해 바로 뒤에 놓고 열쇠 속성(`PROPERTY( InheritKey )`)을 겹치지 않는 이름(`<이름>_copy`)으로 바꿉니다. 열쇠 없는 목록은 복사하지 않습니다. 바꿨으면 true 입니다. */
        bool duplicateItem( string_view listName, uint32 index );
        /** @brief 목록 @p listName 의 @p index 번째 원소를 뺍니다. 바꿨으면 true 입니다. */
        bool removeItem( string_view listName, uint32 index );

    private:
        [[nodiscard]] bool isInherited() const { return _baseID.empty() == false; }
        /** @brief 목록 @p listName 의 @p index 번째 원소의 원문 자리입니다. 없으면 nullptr 입니다(물려받은 문서에서는 이 파일에 적지 않은 원소도 nullptr 다). */
        const CatalogXMLElement* findItem( string_view listName, uint32 index ) const;
        /** @brief 목록 @p listName 의 열쇠 속성입니다(`PROPERTY( InheritKey )`). 없으면 빈 글입니다. 문서가 쥔 스키마를 가리키므로 `clear` · `load` 전까지 유효합니다. */
        string_view findKeyAttribute( string_view listName ) const;
        /** @brief 펼친 목록 @p listName 의 @p index 번째 원소의 열쇠입니다(물려받은 문서). 없으면 빈 글입니다. 펼친 글(`_flat`)을 가리키므로 원문을 바꾸기 전에 복사해 둡니다. */
        string_view findItemKey( string_view listName, uint32 index ) const;
        /** @brief 부모 문서의 열쇠 @p key 원소입니다. 없으면 nullptr 입니다. */
        const CatalogXMLElement* findParentItem( string_view listName, string_view key ) const;
        /** @brief `commitItemProperty` 의 쓰기입니다(알림 · 로그 없이). 결과의 뜻은 같습니다. */
        [[nodiscard]] expected<bool> writeItemProperty( string_view listName, uint32 index, const void* pItem, const TypeInfo& itemType, const PropertyInfo& property );
        /** @brief 부모에 있는 원소의 프로퍼티를 부모와의 차이로 씁니다(`writeItemProperty` 의 물려받은 쪽). */
        [[nodiscard]] expected<bool> writeInheritedProperty( string_view listName, string_view key, const CatalogXMLElement& parentItem, string_view itemText, const TypeInfo& itemType,
                                                             const PropertyInfo& property );
        /**
         * @brief 새 원문 @p text(원문 고치기의 결과)로 바꿨으면 true, 지금 글과 같으면 false 입니다. 고치기가 실패했거나 훑지 · 읽지 못하는 글이면 앞 글을 그대로 두고 그 이유입니다.
         * @param bReload true 면 인스턴스도 다시 읽는다.
         */
        [[nodiscard]] expected<bool> acceptText( expected<string> text, bool bReload );
        /**
         * @brief 원문을 형식 @p type 의 새 인스턴스로 읽습니다(@p bInherited 이면 펼쳐서). 펼친 글을 @p outFlat 에 둡니다(부모가 없으면 건드리지 않는다).
         * @details 인스턴스를 읽지 못하거나 펼친 글을 훑지 못하면 무효 인스턴스다. 문서 칸을 보지 않는다 — `load` · `applyText` · `acceptText` 가 칸을 바꾸기 전에 새 값으로 부른다.
         */
        [[nodiscard]] static ReflectedInstance readInstance( const TypeInfo& type, bool bInherited, string_view text, string_view sourceID, CatalogXMLSource& outFlat );
        /** @brief 글 @p text 의 부모 사슬을 펼쳐 형식 @p type 의 인스턴스로 읽습니다. 조건(`_when`)은 풀지 않는다 — 원문에 남는 것이 편집 대상이다. */
        [[nodiscard]] static ReflectedInstance readFlattened( const TypeInfo& type, string_view text, string_view sourceID, string& outFlat );
        void                                   notifyEdited( string_view label ) const;

    private:
        const TypeInfo*                         _pType;
        shared_ptr<const DataInheritanceSchema> _pSchema; ///< `_pType` 의 상속 규칙 — 만드는 데 리플렉션을 훑어 열쇠 속성을 찾는 프레임 경로(`isInheritedItem`)가 다시 만들지 않는다
        const DocumentEditRecorder*             _pEditRecorder;
        ReflectedInstance                       _instance;
        CatalogXMLSource                        _source; ///< 이 파일의 원문(정본)
        CatalogXMLSource                        _parent; ///< 부모 문서를 직렬화기로 쓴 글(차이의 기준). 부모가 없으면 비어 있다
        CatalogXMLSource                        _flat;   ///< 부모 위에 펼친 글(원소 번호 → 열쇠). 부모가 없으면 비어 있다
        string                                  _sourceID;
        string                                  _baseID; ///< 물려받은 부모(비면 없음)
    };
} // namespace sw::editor
