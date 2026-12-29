/**
 * @file AnnotationLookup.h
 * @brief 애노테이션 철자의 토큰을 필드 표(`PredefinedAnnotationField.xxx`)로 Parsed* 필드에 넣습니다. 소스 글을 다시 읽지 않습니다.
 * @details `.xxx` 한 줄이 필드 하나의 적용 · 코드젠 · 검증을 모두 정합니다. 스코프(REFLECT · ENUM · PROPERTY · FUNCTION)마다 표가 하나 있고,
 *          수집 DTO 타입이 고릅니다(표는 AnnotationLookup.cpp 안에 있다). 토큰을 넣는 쪽(`AnnotationLookup::apply`)과 생성 코드를 쓰는 쪽
 *          (`CodeGenerator`)이 같은 표를 돌고, 둘 다 필드 이름을 손으로 들지 않습니다. 그래서 `.xxx` 한 줄과 DTO 멤버만 더하면 읽기와 코드젠이
 *          함께 따라옵니다(코드젠이 필드를 손으로 나열하면 파서는 값을 읽고 코드젠은 아무 말 없이 버린다).
 *          커서에서 철자를 찾는 일은 `CursorReader` 가 한다. 이 머리는 libclang 을 읽지 않는다(Emit 이 함께 읽는다).
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"

namespace sw
{
    struct ReflectAnnotationDesc;

    /** @brief 필드 줄들이 모은 코드젠 값입니다 — 생성 코드의 상수 표(플래그 비트 · 글 줄)가 된다. 플래그 이름은 엔진 쪽 상수 이름이다(멤버 `_b<X>` 의 X). */
    struct AnnotationOutput
    {
        vector<string>               _listFlag; ///< 켜진 플래그의 이름
        vector<pair<string, string>> _listText; ///< 글 칸 → 글. 칸은 Runtime 이면 `PropertyMetadata` 의 멤버 이름(`_x`), Editor 면 `EditorMetadataRowTable::Row::Field` 의 이름(X)
        vector<pair<string, string>> _listCustomMeta;
        FunctionNetRole              _netRole{ FunctionNetRole::Local };

        /** @brief Runtime 필드를 표 순서대로 모읍니다(등록 단위 .gen.cpp 의 상수 표). 프로퍼티 · 메서드만 Runtime 필드를 갖는다(AnnotationLookup.cpp 의 `static_assert`). */
        template <typename TParsed>
        static AnnotationOutput collectRuntime( const TParsed& parsed );
        /** @brief Display · Editor 필드를 표 순서대로 모읍니다(개발 전용 단위 `<이름>.gen.meta.cpp` 의 줄 표). 배포 구성은 그 단위를 짓지 않는다 — 구조체 칸을 `#if` 로 가르지 않는다. */
        template <typename TParsed>
        static AnnotationOutput collectEditor( const TParsed& parsed );
    };

    /** @brief 애노테이션 철자(`CursorReader` 가 찾은 것)의 토큰을 검증해 DTO 에 넣습니다. */
    struct AnnotationLookup
    {
        /** @brief `PREFIX;args` 에서 머리 글 뒤 인자 글만 돌려줍니다. 철자가 머리 글로 시작하지 않으면 멈춘다(머리 글로 찾은 철자만 넘긴다). */
        static string_view annotationArgumentText( string_view spelling, string_view prefix );

        /** @brief 따옴표를 존중하며 쉼표로 인자 토큰을 나눕니다. */
        static vector<string> splitAnnotationArgs( string_view args );

        /**
         * @brief `REFLECT_CONTAINER(Type [, WrapperStem])` 철자를 읽습니다. 선언 검사와 칸 읽기가 이 판정 하나를 쓴다.
         * @return 종류가 None 이 아닌 컨테이너 종류이고 인자가 둘 이하면 true. 래퍼를 적지 않으면 종류의 기본 stem 입니다.
         */
        [[nodiscard]] static bool parseReflectContainer( string_view spelling, ContainerCategory& outType, string& outWrapperStem );

        /**
         * @brief 애노테이션 문자열의 토큰을 대상 DTO 에 넣습니다. 스코프는 DTO 타입이 정합니다.
         * @param outListUnknownToken 필드 표에 없는 토큰을 받습니다(조용히 버리지 않습니다). 호출하는 쪽이 어느 타입 · 멤버인지 붙여 오류로 알립니다.
         */
        template <typename TParsed>
        static void apply( string_view annotationSpelling, TParsed& target, vector<string>& outListUnknownToken );

        /**
         * @brief 애노테이션 토큰을 DTO 에 넣고, 필드 표(PredefinedAnnotationField.xxx)에 없는 토큰이 있으면 알립니다.
         * @details 모르는 토큰을 조용히 버리지 않습니다 — 예: 에디터 색 선택기 요청의 철자는 `Meta = "Color"` 인데 `PROPERTY( …, Color, … )`
         *          로 적으면 버려지고, 멤버 이름에 color 가 들어 있으면 인스펙터의 이름 휴리스틱이 증상을 가립니다.
         * @param site 애노테이션이 붙은 선언의 위치(`ParsedHeader::makeSourceSite`). 오류 줄 앞에 싣는다.
         * @return 모르는 토큰이 없으면 true
         */
        template <typename TParsed>
        [[nodiscard]] static bool applyAnnotation( string_view spelling, TParsed& target, string_view owner, string_view site );

        /** @brief 이벤트 필드의 PROPERTY 가 받는 필드인지 봅니다 — 표에서 Display 인 PROPERTY 줄과 이름(`Name`)입니다. */
        static bool canAcceptOnEvent( string_view propertyFieldID );
        /** @brief 이벤트가 받는 필드 이름을 ", " 로 이은 글입니다(오류 글). */
        static string makeEventFieldList();

    private:
        /** @brief 모르는 토큰을 알립니다. */
        static void reportUnknownTokens( const ReflectAnnotationDesc& desc, string_view owner, string_view site, const vector<string>& listUnknownToken );
    };

    // 정의는 AnnotationLookup.cpp 에 있고 이 DTO 들로만 인스턴스화합니다.
    extern template void             AnnotationLookup::apply<ParsedTypeInfo>( string_view, ParsedTypeInfo&, vector<string>& );
    extern template void             AnnotationLookup::apply<ParsedEnumInfo>( string_view, ParsedEnumInfo&, vector<string>& );
    extern template void             AnnotationLookup::apply<ParsedPropertyInfo>( string_view, ParsedPropertyInfo&, vector<string>& );
    extern template void             AnnotationLookup::apply<ParsedFunctionInfo>( string_view, ParsedFunctionInfo&, vector<string>& );
    extern template void             AnnotationLookup::apply<ParsedEnumeratorInfo>( string_view, ParsedEnumeratorInfo&, vector<string>& );
    extern template bool             AnnotationLookup::applyAnnotation<ParsedTypeInfo>( string_view, ParsedTypeInfo&, string_view, string_view );
    extern template bool             AnnotationLookup::applyAnnotation<ParsedEnumInfo>( string_view, ParsedEnumInfo&, string_view, string_view );
    extern template bool             AnnotationLookup::applyAnnotation<ParsedPropertyInfo>( string_view, ParsedPropertyInfo&, string_view, string_view );
    extern template bool             AnnotationLookup::applyAnnotation<ParsedFunctionInfo>( string_view, ParsedFunctionInfo&, string_view, string_view );
    extern template bool             AnnotationLookup::applyAnnotation<ParsedEnumeratorInfo>( string_view, ParsedEnumeratorInfo&, string_view, string_view );
    extern template AnnotationOutput AnnotationOutput::collectRuntime<ParsedPropertyInfo>( const ParsedPropertyInfo& );
    extern template AnnotationOutput AnnotationOutput::collectRuntime<ParsedFunctionInfo>( const ParsedFunctionInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedTypeInfo>( const ParsedTypeInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedEnumInfo>( const ParsedEnumInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedPropertyInfo>( const ParsedPropertyInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedFunctionInfo>( const ParsedFunctionInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedEnumeratorInfo>( const ParsedEnumeratorInfo& );
} // namespace sw
