/**
 * @file AnnotationLookup.h
 * @brief 커서에 붙은 애노테이션을 AST 에서 찾고, 그 토큰을 Parsed* 필드에 넣습니다. 소스 글을 다시 읽지 않습니다.
 * @details 토큰의 키 철자가 곧 필드 표(`AnnotationFields`, `PredefinedAnnotationField.xxx`)의 줄 이름이고, 값을 넣는 일도 그 표가 합니다.
 *          애노테이션이 놓이는 자리는 두 모양이 있습니다.
 *          - 멤버 · 열거자의 매크로(`PROPERTY` · `FUNCTION` · `ENUMERATOR`)와 본문 표식(`REFLECT_BODY`)은 선언에 붙는 자식 속성(AnnotateAttr)입니다.
 *          - 형식 앞의 매크로(`REFLECT` · `ENUM` · `REFLECT_CONTAINER`)는 파서 모드에서 표식 선언 `static_assert( true, "REFLECT;" #__VA_ARGS__ );` 입니다.
 *            형식 키워드 앞의 GNU 속성은 clang 이 형식 선언에서 버리므로(`-Wignored-attributes`) 속성으로는 남지 않는다. 표식은 바로 다음 형제 선언의 것입니다.
 *          "이 레코드가 REFLECT 인가" 는 본문 표식으로 묻습니다 — REFLECT 와 REFLECT_BODY 는 서로 필수라(`AstVisitor`) 다른 헤더의 선언도 자식만 보면 됩니다.
 */
#pragma once
#include "Engine/EngineMinimal.h"

#include "Programs/ReflectionParser/Parse/AnnotationFields.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"

#include <clang-c/Index.h>

namespace sw
{
    /** @brief 커서에 붙은 애노테이션을 AST 에서 찾고(자식 속성 · 형식 앞 표식 선언) 토큰을 DTO 에 넣습니다. */
    struct AnnotationLookup
    {
        /** @brief `PREFIX;args` 에서 접두사 이후 인자 텍스트만 반환합니다. */
        static string_view annotationArgumentText( string_view spelling, string_view prefix );

        /** @brief 따옴표를 존중하며 쉼표로 인자 토큰을 나눕니다. */
        static vector<string> splitAnnotationArgs( string_view args );

        /**
         * @brief 애노테이션 문자열의 토큰을 대상 DTO 에 넣습니다. 스코프는 DTO 타입이 정합니다.
         * @param outListUnknownToken 필드 표에 없는 토큰을 받습니다(조용히 버리지 않습니다). 호출하는 쪽이 어느 타입 · 멤버인지 붙여 오류로 알립니다.
         */
        template <typename TParsed>
        static void apply( string_view annotationSpelling, TParsed& target, vector<string>& outListUnknownToken );

        /** @brief 자식 속성 중 접두사를 담은 첫 애노테이션의 철자입니다. 없으면 빈 문자열입니다. */
        static string findAnnotateAttr( CXCursor cursor, string_view prefix );

        /**
         * @brief @p cursor 가 @p desc 의 표식 선언(`static_assert( true, "<접두사>…" )`)이면 그 철자(`REFLECT;Abstract, …`)입니다. 아니면 빈 문자열입니다.
         * @details libclang 은 문자열 리터럴 철자를 C 이스케이프로 다시 써서 돌려준다(따옴표 · 역슬래시 · 제어 문자, UTF-8 바이트는 `\ooo` 팔진 — 실측).
         *          그것을 풀어 원본 바이트로 돌려준다.
         */
        static string readMarker( CXCursor cursor, const ReflectAnnotationDesc& desc );

        /**
         * @brief 다른 헤더의 선언 앞에 놓인 표식을 찾습니다 — 선언의 어휘 부모를 따라가 바로 앞 형제가 @p desc 의 표식인지 봅니다.
         * @details 대상 헤더의 선언은 `AstVisitor` 가 순회하며 짝짓는다. 이것은 칸 형식(열거형 · 컨테이너)처럼 순회 밖에서 만나는 선언용이다.
         * @return 표식 철자, 없으면 빈 문자열
         */
        static string findPreviousSiblingMarker( CXCursor declaration, const ReflectAnnotationDesc& desc );

        /** @brief 레코드 본문에 `REFLECT_BODY()` 표식(마커 함수의 자식 속성)이 있는지 봅니다. 정의를 봅니다(다른 헤더의 선언도). */
        static bool isReflectedRecord( CXCursor declaration );

        /**
         * @brief 애노테이션 토큰을 DTO 에 넣고, 필드 표(PredefinedAnnotationField.xxx)에 없는 토큰이 있으면 알립니다.
         * @details 모르는 토큰을 조용히 버리지 않습니다 — 예: 에디터 색 선택기 요청의 철자는 `Meta = "Color"` 인데 `PROPERTY( …, Color, … )`
         *          로 적으면 버려지고, 멤버 이름에 color 가 들어 있으면 인스펙터의 이름 휴리스틱이 증상을 가립니다.
         * @return 모르는 토큰이 없으면 true
         */
        template <typename TParsed>
        [[nodiscard]] static bool applyAnnotation( const string_view spelling, TParsed& target, const string_view owner )
        {
            vector<string> listUnknownToken;
            apply( spelling, target, listUnknownToken );
            reportUnknownTokens( *getAnnotationScope<TParsed>()._pDesc, owner, listUnknownToken );
            return listUnknownToken.empty();
        }

    private:
        /** @brief 모르는 토큰을 알립니다. 템플릿 `applyAnnotation` 이 불러 헤더에 남는다. */
        static void reportUnknownTokens( const ReflectAnnotationDesc& desc, string_view owner, const vector<string>& listUnknownToken );
    };

    // 정의는 AnnotationLookup.cpp 에 있고 다섯 DTO 로만 인스턴스화합니다.
    extern template void AnnotationLookup::apply<ParsedTypeInfo>( string_view, ParsedTypeInfo&, vector<string>& );
    extern template void AnnotationLookup::apply<ParsedEnumInfo>( string_view, ParsedEnumInfo&, vector<string>& );
    extern template void AnnotationLookup::apply<ParsedPropertyInfo>( string_view, ParsedPropertyInfo&, vector<string>& );
    extern template void AnnotationLookup::apply<ParsedFunctionInfo>( string_view, ParsedFunctionInfo&, vector<string>& );
    extern template void AnnotationLookup::apply<ParsedEnumeratorInfo>( string_view, ParsedEnumeratorInfo&, vector<string>& );
} // namespace sw
