/**
 * @file TypeNameMap.h
 * @brief ReflectionParser 의 내장 표(ReflectBuiltins)에서 채우는 표 둘: clang 표기 → canonical(TypeNameMap), 컨테이너 표기 → ContainerKind + 래퍼 stem(ContainerTypeMap).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/ReflectionSchema/ContainerKind.h"
#include "Core/ReflectionSchema/ReflectBuiltinTraits.h"

namespace sw
{
    /** @brief `ReflectBuiltins.xxx` 의 TYPE 줄 하나가 파서에 알리는 모양 · 역할입니다. 손 표(고정 배치 수학 표 · Interp 허용 목록)를 대신하는 정본입니다. */
    struct BuiltinTypeTraits
    {
        vector<string>         _listMember; ///< f32 · i32 의 멤버 이름(선언 순서). 레이아웃 스키마가 `offsetof` 로 쓴다
        ReflectBuiltinLayout   _layout;
        ReflectBuiltinRole     _roles;        ///< Roles 칸. Interp 면 `PROPERTY( Interp )`, State 면 `PROPERTY( RuntimeState )` 를 받는다
        uint8                  _bPacked  : 1; ///< 글 처리기가 `packed` 다
        [[maybe_unused]] uint8 _reserved : 7;

        BuiltinTypeTraits()
            : _listMember{}
            , _layout{ ReflectBuiltinLayout::None }
            , _roles{ ReflectBuiltinRole::None }
            , _bPacked{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        bool hasRole( const ReflectBuiltinRole role ) const { return EnumUtil::hasFlag( _roles, role ); }
    };

    // ------------------------------------------------------------------------------
    // 1) maps — clang 표기 alias → canonical
    // ------------------------------------------------------------------------------
    class TypeNameMap
    {
    public:
        /** @brief clang 수식어를 제거한 뒤 alias → canonical 로 정규화합니다. */
        string normalize( const string& clangSpelling ) const;

        /** @brief 이 표기(수식어를 떼고, `sw::` 를 떼고)가 표에 있는 이름인지 — 내장 스칼라 · 문자열 · 수학 타입(`int32` · `string` · `float3` …). */
        bool isKnown( const string& clangSpelling ) const;

        /** @brief canonical·네임스페이스·별칭을 맵에 등록합니다. */
        void registerEntry( const string& canonical, const string& nameSpace,
                            const vector<string>& aliases );

        /** @brief 정규 이름 @p canonical 의 모양 · 역할을 적습니다(`ParserSession::loadReflectBuiltins` 가 줄마다 한 번). */
        void registerTraits( const string& canonical, const BuiltinTypeTraits& traits );
        /** @brief 정규 이름 @p canonical 의 모양 · 역할입니다. 내장 타입이 아니면(열거형 · 구조체) nullptr 입니다. */
        const BuiltinTypeTraits* findTraits( const string& canonical ) const;
        /** @brief 정규 이름 @p canonical 이 압축 타입(글 처리기 `packed`)인지 반환합니다. 레이아웃 스키마가 이 타입을 받지 못하는 것을 오류로 알리는 데 씁니다. */
        bool isPacked( const string& canonical ) const;

        /** @brief 정규화 전에 떼어 낼 clang 수식어(`const ` · `class ` …)를 정합니다. parser_config 의 `type_strip_prefixes` 입니다. */
        void setStripPrefixes( const vector<string>& listPrefix ) { _listStripPrefix = listPrefix; }

        /** @brief clang 수식어(`type_strip_prefixes` — const · class 등)와 참조를 제거합니다. 수식어 목록의 정본이라 컨테이너 규칙 맞추기도 이것을 거친다. */
        string_view stripDecorations( string_view spelling ) const;

    private:
        /** @brief alias 키를 canonical 에 연결합니다. */
        void addKey( const string& key, const string& canonical );

    private:
        unordered_map<string, string>            _mapAliasToCanonical;
        vector<string>                           _listStripPrefix;
        unordered_map<string, BuiltinTypeTraits> _mapTraits;
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) maps — clang 표기의 바깥 템플릿 이름 → ContainerKind + 래퍼 stem
    // ------------------------------------------------------------------------------
    /** @brief 바깥 템플릿 이름과 컨테이너 종류·래퍼 stem 규칙. */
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
    class ContainerTypeMap
    {
    public:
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

    private:
        vector<ContainerTypeRule> _listRule;
    };
} // namespace sw
