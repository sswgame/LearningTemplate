/**
 * @file PropertyEditRequest.h
 * @brief 인스펙터 프로퍼티 칸 편집 요청입니다 — (프로퍼티 경로, 편집 종류, 새 값). 값만 들어 프레임을 넘길 수 있고, 적용은 대상 인스턴스에 경로를 그때 풀어 한다.
 * @details 그리드 모델(`PropertyGridViewModel`)은 View 가 행 번호로 낸 명령을 이 요청으로 바꾸고, 씬 대상이면 (범위, 오브젝트 id, 컴포넌트 id)와 함께 게임 단계에 넘긴다
 *          (`EditorCommandSubsystem::requestSceneEdit`) — UI 프레임은 씬 메모리에 쓰지 않는다. 씬 밖 대상(환경설정 · 문서)은 주인 패널이 수명을 들어 바로 적용한다.
 *          언리얼 `IPropertyHandle::SetValue`(프로퍼티 노드 경로로 대상을 찾아 쓰고 `NotifyPostChange`) · 유니티 `SerializedProperty.propertyPath` 와 같은 단위다.
 *          경로는 깊이 0 프로퍼티 이름과 그 아래 마디(구조체 필드 이름 · 시퀀스 원소 자리 · 맵 항목 키 글)다 — 행 번호와 달리 다음 모으기 뒤에도 뜻이 같다.
 *          끌기 중의 쓰기는 프레임마다 요청이고 되돌리기는 편집 구간(`PropertyEditTransactionSet`)이 한 단계로 묶는다(언리얼 `InteractiveChange` 뒤 한 트랜잭션과 같다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskArgs.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypedAddress.h"

namespace sw
{
    struct PropertyInfo;
    struct TypeInfo;

    class TypeRegistry;
} // namespace sw

namespace sw::editor
{
    /** @brief 경로 마디 하나의 종류입니다. 그리드의 자식 행이 부모 아래 놓이는 갈래(`PropertyValueRow::_child`)이기도 하다 — 빈 값은 표의 한 줄입니다. */
    ENUM()
    enum class PropertyPathStep : uint8
    {
        Field,    ///< 구조체 필드 — `_name`
        Element,  ///< 시퀀스 원소 — `_ordinal` 번째
        MapValue, ///< 맵 항목의 값 — 키 글이 `_keyText` 인 항목
    };

    /** @brief 대상 인스턴스에서 값 자리까지의 경로입니다 — 깊이 0 프로퍼티(`_root`)와 그 아래 마디. 되돌리기 · 알림의 단위는 `_root` 다. */
    struct PropertyEditPath
    {
        /**
         * @brief 경로 마디 하나입니다.
         * @details 맵 항목은 순번 대신 키 글로 가리킨다. 요청은 한 틱 뒤 게임 단계에 적용되고 그 사이 맵 순회 차례가 같다는 계약이 없다(유니티 `SerializedProperty` 도 사전 항목은 키로 찾는다).
         */
        struct Node
        {
            hashed_string    _name{};       ///< `Field` 의 필드 이름
            uint32           _ordinal{ 0 }; ///< `Element` 의 자리
            PropertyPathStep _step{ PropertyPathStep::Field };
            string           _keyText{}; ///< `MapValue` 의 키 글(`tryGetMapKeyText` 로 짓는다)
        };

        hashed_string _root{};
        vector<Node>  _listNode{};
    };

    /** @brief 편집 종류입니다 — 그리드 모델의 쓰기 명령 하나에 하나. */
    ENUM()
    enum class PropertyEditType : uint8
    {
        SetValue,            ///< 내장 값 사본 `_value`(비트필드는 bool)
        SetNumber,           ///< 숫자 `_number` — 허용 범위(`Min` · `Max`)로 자른다
        SetText,             ///< 값 글 `_text`(`PropertySerializer::formatPropertyText` 꼴)
        SetEnum,             ///< 열거형 값 `_integer`
        AddElement,          ///< 시퀀스 끝에 기본값 원소
        ClearElements,       ///< 시퀀스 비우기
        RemoveMapEntry,      ///< 키 글이 `_text` 인 맵 항목 지우기(`tryGetMapKeyText` 로 짓는다)
        AddMapEntry,         ///< 키 글 `_text` 로 기본값 항목 더하기(같은 키가 있으면 아무것도 하지 않는다)
        ReplaceKeyedElement, ///< 원소가 곧 키인 시퀀스의 `_ordinal` 번째 원소를 글 `_text` 로
        RemoveKeyedElement,  ///< 원소가 곧 키인 시퀀스의 `_ordinal` 번째 원소 지우기
        AddKeyedElement,     ///< 원소가 곧 키인 시퀀스에 글 `_text` 의 원소 더하기
    };

    /** @brief 편집 적용 결과입니다. 부르는 쪽이 경로 결함(`Unresolved`)과 값이 받아들여지지 않은 경우(`Rejected`)를 달리 다룬다. */
    ENUM()
    enum class PropertyEditResult : uint8
    {
        Applied,    ///< 썼다
        Rejected,   ///< 경로는 풀렸지만 쓰지 않았다(읽지 못한 글 · 이미 있는 키 · 없는 키 · 범위 밖 순번)
        Unresolved, ///< 경로가 풀리지 않았다(없는 프로퍼티 · 그 사이 사라진 원소)
    };

    /**
     * @struct PropertyEditRequest
     * @brief 프로퍼티 편집 하나입니다(값만). `applyTo` 가 대상 인스턴스에 경로를 풀고 편집을 적용한다 — 알림(`onPropertyChanged`)은 부르는 쪽이 `_path._root` 로 한다.
     */
    struct SW_EDITOR_API PropertyEditRequest
    {
        PropertyEditPath _path{};
        TaskValue        _value{};
        string           _text{};
        float64          _number{ 0.0 };
        int64            _integer{ 0 };
        uint32           _ordinal{ 0 };
        PropertyEditType _type{ PropertyEditType::SetValue };

        /**
         * @brief 인스턴스 @p root(타입 @p type)에서 경로를 풀어 편집을 적용합니다.
         * @details 비우기 · 기본 원소 더하기는 컨테이너가 풀리면 `Applied` 다(빈 시퀀스 비우기처럼 바뀐 것이 없어도). 지우기 · 고치기 · 더하기는 실제로 했을 때만 `Applied` 다.
         */
        [[nodiscard]] PropertyEditResult applyTo( MutableObjectAddress root, const TypeInfo& type, const TypeRegistry& registry ) const;

        /**
         * @brief 맵 프로퍼티 @p prop 의 컨테이너 @p pContainer 에서 순회 순번 @p ordinal 항목의 키 글입니다(`RemoveMapEntry` 의 `_text` · `MapValue` 마디의 `_keyText`). 없으면 false 입니다.
         * @details UI 프레임이 그린 순번은 그 프레임에서만 뜻이 있어, 요청에 담기 전에 키 글로 바꾼다. 적용 쪽은 키 글로만 찾는다.
         */
        [[nodiscard]] static bool tryGetMapKeyText( const PropertyInfo& prop, const void* pContainer, size_t ordinal, string& outKeyText );
    };
} // namespace sw::editor
