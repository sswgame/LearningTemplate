/**
 * @file AnnotationLookup.h
 * @brief 커서에 붙은 애노테이션을 AST 에서 찾고, 그 토큰을 필드 표(`PredefinedAnnotationField.xxx`)로 Parsed* 필드에 넣습니다. 소스 글을 다시 읽지 않습니다.
 * @details `.xxx` 한 줄이 필드 하나의 적용 · 코드젠 · 검증을 모두 정합니다. 스코프(REFLECT · ENUM · PROPERTY · FUNCTION)마다 표가 하나 있고,
 *          수집 DTO 타입으로 꺼냅니다(`getAnnotationScope<ParsedPropertyInfo>()`). 토큰을 넣는 쪽(`AnnotationLookup::apply`)과 생성 코드를 쓰는 쪽
 *          (`CodeGenerator`)이 같은 표를 돌고, 둘 다 필드 이름을 손으로 들지 않습니다. 그래서 `.xxx` 한 줄과 DTO 멤버만 더하면 읽기와 코드젠이
 *          함께 따라옵니다(코드젠이 필드를 손으로 나열하면 파서는 값을 읽고 코드젠은 아무 말 없이 버린다).
 *          애노테이션이 놓이는 자리는 두 모양이 있습니다.
 *          - 멤버 · 열거자의 매크로(`PROPERTY` · `FUNCTION` · `ENUMERATOR`)와 본문 표식(`REFLECT_BODY`)은 선언에 붙는 자식 속성(AnnotateAttr)입니다.
 *          - 형식 앞의 매크로(`REFLECT` · `ENUM` · `REFLECT_CONTAINER`)는 파서 모드에서 표식 선언 `static_assert( true, "REFLECT;" #__VA_ARGS__ );` 입니다.
 *            형식 키워드 앞의 GNU 속성은 clang 이 형식 선언에서 버리므로(`-Wignored-attributes`) 속성으로는 남지 않는다. 표식은 바로 다음 형제 선언의 것입니다.
 *          "이 레코드가 REFLECT 인가" 는 본문 표식으로 묻습니다. REFLECT 와 REFLECT_BODY 는 서로 필수라(`AstVisitor`) 다른 헤더의 선언도 자식만 보면 됩니다.
 */
#pragma once
#include "Engine/EngineMinimal.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"

#include <clang-c/Index.h>

namespace sw
{
    /** @brief 필드 줄들이 모은 코드젠 값입니다 — 생성 코드의 상수 표(플래그 비트 · 글 줄)가 된다. 이름은 엔진 쪽 상수 이름이다(멤버 `_bX` · `_x` 의 X). */
    struct AnnotationOutput
    {
        vector<string>               _listFlag; ///< 켜진 플래그의 이름
        vector<pair<string, string>> _listText; ///< 글 칸의 이름 → 글
        vector<pair<string, string>> _listCustomMeta;
        FunctionNetRole              _netRole{ FunctionNetRole::Local };

        /** @brief Runtime 필드를 표 순서대로 모읍니다(등록 단위 .gen.cpp 의 상수 표). 프로퍼티 · 메서드만 Runtime 필드를 갖는다(AnnotationLookup.cpp 의 `static_assert`). */
        template <typename TParsed>
        static AnnotationOutput collectRuntime( const TParsed& parsed );
        /** @brief Display · Editor 필드를 표 순서대로 모읍니다(개발 전용 단위 `<이름>.gen.meta.cpp` 의 줄 표). 배포 구성은 그 단위를 짓지 않는다 — 구조체 칸을 `#if` 로 가르지 않는다. */
        template <typename TParsed>
        static AnnotationOutput collectEditor( const TParsed& parsed );
    };

    // ------------------------------------------------------------------------------
    // 1) 필드 한 줄
    // ------------------------------------------------------------------------------
    /** @brief 필드 값이 생성 코드의 어디로 가는지입니다(PredefinedAnnotationField.xxx 의 Emit 열). */
    enum class AnnotationEmit : uint8
    {
        Display, ///< Editor 와 같은 자리에 쓰는 표시 메타 — 어느 멤버(이벤트 포함)에나 붙는다
        Editor,  ///< 개발 전용 단위(`<이름>.gen.meta.cpp`)의 에디터 메타데이터 줄(엔진 `EditorMetadataField`)
        Runtime, ///< 등록 단위(.gen.cpp)의 런타임 메타데이터 칸(엔진 `PropertyMetadataFlag` · `PropertyMetadataTextKind` · `FunctionMetadataFlag`)
        Manual,  ///< CodeGenerator 가 직접 쓴다(템플릿 변수 · 별칭 등록 · 범위처럼 메타데이터 멤버가 아닌 자리)
    };

    /** @brief 필드가 받는 값의 종류입니다. DTO 멤버 타입에서 나오며, 토큰의 꼴(단독 · `키 = 값`)을 정합니다. */
    enum class AnnotationValue : uint8
    {
        Bool,    ///< uint8 비트필드 플래그 ← flag · bool
        String,  ///< string · 목록 ← string
        Float,   ///< float32 ← float
        NetRole, ///< FunctionNetRole ← netrole
        Range,   ///< ParsedRangeExpr ← float. 숫자 하나, 또는 숫자 · 필드 이름(`-_halfSize`)을 쉼표로 나눈 목록입니다
        Count,   ///< uint32 ← count. 1 이상의 정수입니다
    };

    /** @brief 필드 한 줄입니다. 함수 포인터 둘은 `.xxx` 의 한 줄에서 만들어집니다. */
    template <typename TParsed>
    struct AnnotationField
    {
        string_view _id; ///< 소스에 적는 키 철자(`PredefinedAnnotationField.xxx` 의 Key)
        /** @brief 토큰 값을 대상에 넣습니다. 단독 토큰이면 값은 빈 문자열입니다(bool 로는 참). */
        void ( *_pApply )( TParsed& target, string_view value );
        /** @brief 값을 @p outOutput 에 모읍니다(값이 없으면 아무것도 안 모읍니다). Manual 이면 nullptr 입니다. */
        void ( *_pCollect )( AnnotationOutput& outOutput, const TParsed& parsed );
        AnnotationValue _value;
        AnnotationEmit  _emit;
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) 스코프 — 애노테이션 계약 한 벌 + 필드 표
    // ------------------------------------------------------------------------------
    /** @brief 한 스코프(REFLECT · ENUM · PROPERTY · FUNCTION)의 애노테이션 계약과 필드 표입니다. */
    template <typename TParsed>
    struct AnnotationScope
    {
        const ReflectAnnotationDesc*    _pDesc; ///< 매크로 · 애노테이션 접두사 · 스코프 이름
        const AnnotationField<TParsed>* _pField;
        uint32                          _fieldCount;

        const AnnotationField<TParsed>* begin() const noexcept { return _pField; }
        const AnnotationField<TParsed>* end() const noexcept { return _pField + _fieldCount; }

        /** @brief 키 철자로 줄을 찾습니다. 없으면 nullptr 입니다. */
        const AnnotationField<TParsed>* findField( const string_view id ) const noexcept
        {
            for ( const AnnotationField<TParsed>& field : *this )
            {
                if ( field._id == id )
                    return &field;
            }
            return nullptr;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 수집 DTO 타입의 스코프를 돌려줍니다. 네 DTO 에 대해서만 정의됩니다. */
    template <typename TParsed>
    const AnnotationScope<TParsed>& getAnnotationScope();

    template <>
    const AnnotationScope<ParsedTypeInfo>& getAnnotationScope<ParsedTypeInfo>();
    template <>
    const AnnotationScope<ParsedEnumInfo>& getAnnotationScope<ParsedEnumInfo>();
    template <>
    const AnnotationScope<ParsedPropertyInfo>& getAnnotationScope<ParsedPropertyInfo>();
    template <>
    const AnnotationScope<ParsedFunctionInfo>& getAnnotationScope<ParsedFunctionInfo>();
    template <>
    const AnnotationScope<ParsedEnumeratorInfo>& getAnnotationScope<ParsedEnumeratorInfo>();

    // ------------------------------------------------------------------------------
    // 3) 찾기 · 넣기 · 검증 — 표를 도는 일
    // ------------------------------------------------------------------------------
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

        /** @brief 이벤트 필드의 PROPERTY 가 받는 필드인지 봅니다 — 표에서 Display 인 PROPERTY 줄과 이름(`Name`)입니다. */
        static bool canAcceptOnEvent( string_view propertyFieldID );
        /** @brief 이벤트가 받는 필드 이름을 ", " 로 이은 글입니다(오류 글). */
        static string makeEventFieldList();

    private:
        /** @brief 모르는 토큰을 알립니다. 템플릿 `applyAnnotation` 이 불러 헤더에 남는다. */
        static void reportUnknownTokens( const ReflectAnnotationDesc& desc, string_view owner, const vector<string>& listUnknownToken );
    };

    // 정의는 AnnotationLookup.cpp 에 있고 이 DTO 들로만 인스턴스화합니다.
    extern template void             AnnotationLookup::apply<ParsedTypeInfo>( string_view, ParsedTypeInfo&, vector<string>& );
    extern template void             AnnotationLookup::apply<ParsedEnumInfo>( string_view, ParsedEnumInfo&, vector<string>& );
    extern template void             AnnotationLookup::apply<ParsedPropertyInfo>( string_view, ParsedPropertyInfo&, vector<string>& );
    extern template void             AnnotationLookup::apply<ParsedFunctionInfo>( string_view, ParsedFunctionInfo&, vector<string>& );
    extern template void             AnnotationLookup::apply<ParsedEnumeratorInfo>( string_view, ParsedEnumeratorInfo&, vector<string>& );
    extern template AnnotationOutput AnnotationOutput::collectRuntime<ParsedPropertyInfo>( const ParsedPropertyInfo& );
    extern template AnnotationOutput AnnotationOutput::collectRuntime<ParsedFunctionInfo>( const ParsedFunctionInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedTypeInfo>( const ParsedTypeInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedEnumInfo>( const ParsedEnumInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedPropertyInfo>( const ParsedPropertyInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedFunctionInfo>( const ParsedFunctionInfo& );
    extern template AnnotationOutput AnnotationOutput::collectEditor<ParsedEnumeratorInfo>( const ParsedEnumeratorInfo& );
} // namespace sw
