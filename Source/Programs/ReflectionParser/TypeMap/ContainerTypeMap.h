/**
 * @file ContainerTypeMap.h
 * @brief clang 컨테이너 표기 → ContainerKind + wrapper stem (ReflectBuiltins에서 채움).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/ReflectionSchema/ContainerKind.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) maps — clang 표기 부분 문자열 → ContainerKind + 래퍼 stem
    // ------------------------------------------------------------------------------
    /** @brief clang 표기 부분 문자열과 컨테이너 종류·래퍼 stem 규칙. */
    struct ContainerTypeRule
    {
        string        _match;
        string        _type; ///< Vector | Map | UnorderedMap | …
        ContainerKind _kind{ ContainerKind::Sequence };
        uint8         _bState{ SW_FALSE }; ///< Roles 에 State — `RuntimeState` 칸이 될 수 있다(순서가 정해지고 원소를 제자리에서 쓸 수 있는 시퀀스)
        uint8         _bFixed{ SW_FALSE }; ///< Roles 에 Fixed — 크기가 고정이다(고정 배열 · 열거자 배열)
    };
} // namespace sw

namespace sw
{
    class TypeNameMap;

    class ContainerTypeMap
    {
    public:
        ContainerTypeMap();
        ~ContainerTypeMap() = default;

        /** @brief clang 타입 표기에 맞는 규칙을 찾습니다. 수식어는 @p typeNameMap 의 `stripDecorations` 로 뗀다(수식어 목록은 설정 하나). */
        const ContainerTypeRule* match( string_view clangTypeSpelling, const TypeNameMap& typeNameMap ) const;

        /** @brief 정규 이름(`array` · `vector` …)이 같은 규칙입니다. 없으면 nullptr 입니다. */
        const ContainerTypeRule* findByMatch( string_view match ) const;
        /** @brief 래퍼 줄기(`Vector` · `Array` …)가 같은 첫 규칙입니다. 같은 줄기의 규칙은 종류 · 역할이 같다(파서 빌드의 `static_assert`, `ParserSessionBuiltins.cpp`). 없으면 nullptr 입니다. */
        const ContainerTypeRule* findByWrapperStem( string_view wrapperStem ) const;

        /**
         * @brief 표(`ReflectBuiltins.xxx`)의 CONTAINER 줄 하나를 규칙으로 더합니다.
         * @details 줄의 칸 규칙(래퍼 하나는 모양 하나)은 파서 빌드가 본다. 생성 코드는 래퍼 형식에서 종류 · 역할을 컴파일 때 다시 대조한다(`ContainerWrapperOf::matchesTable`).
         */
        void registerRule( const ContainerTypeRule& rule );

        /** @brief 등록 규칙을 비웁니다. */
        void clear();

    private:
        vector<ContainerTypeRule> _listRule;
    };
} // namespace sw
