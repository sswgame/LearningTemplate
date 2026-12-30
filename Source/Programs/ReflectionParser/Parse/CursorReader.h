/**
 * @file CursorReader.h
 * @brief libclang 커서에서 글자 · 이름 · 열거자 · 소스 토큰 · 애노테이션 철자를 읽습니다.
 * @details 수집 단계 어디서나 쓰는 바닥입니다. 판단은 하지 않습니다 — 무엇을 모을지는 `AstVisitor` · `MemberCollector` 가 정합니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include <clang-c/Index.h>

namespace sw
{
    struct ParsedEnumeratorInfo;
    struct ReflectAnnotationDesc;

    /** @brief libclang 커서에서 글자 · 이름 · 열거자를 읽습니다. */
    struct CursorReader
    {
        /** @brief libclang 문자열(CXString)을 string 으로 복사한 뒤 해제합니다. */
        static string takeString( CXString cxString );

        /** @brief CXString 을 힙 할당 없이 비교한 뒤 해제합니다. */
        static bool isStringEqual( CXString cxString, string_view target );

        static string getCursorSpelling( CXCursor cursor );

        /** @brief 커서 선언의 위치 `파일:줄` 입니다(`ParsedHeader::makeSourceSite`). 로그 도우미 `SW_PARSER_LOG_ERROR_AT` 가 싣는다. */
        static string makeSourceSite( CXCursor cursor );

        /** @brief 커서의 네임스페이스 포함 이름을 만듭니다. 이름 없는 네임스페이스는 건너뜁니다. */
        static string makeFullyQualifiedName( CXCursor cursor );

        /** @brief 이름공간을 빼고 바깥 형식부터 이은 이름(`Outer::Inner`)입니다. 이름공간 바로 안의 형식이면 자기 이름뿐입니다. */
        static string makeNestedTypeName( CXCursor cursor );

        /** @brief 생성 코드 · 등록부에 적는 형식 글입니다. 클래스 안 열거는 적힌 철자(`Type`)가 아니라 등록 이름(`Outer::Type`), 그 밖은 clang 철자입니다. */
        static string getTypeSpelling( CXType type );

        /**
         * @brief 형식의 정체 — 별칭 · 한정자를 벗긴 정규 형식의 선언 정규 이름이고, 템플릿 특수화면 기본 템플릿의 정규 이름(`sw::AssetRef`)입니다. 레코드 · 열거형이 아니면 빈 문자열입니다.
         * @details 인라인 이름공간(`std::__1`)은 넣지 않는다 — 표(`typeidentity`)가 표준 라이브러리 구현과 무관하게 같은 이름을 쓰게.
         */
        static string getTypeIdentity( CXType type );
        /** @brief 형식이나 그 템플릿 형식 인자 · 배열 원소(끝까지)의 정체가 @p identity 면 true 입니다(`vector<AssetRef<T>>` 은 AssetRef 를 든다). */
        static bool containsTypeIdentity( CXType type, string_view identity );
        /** @brief 문자 원소가 `char` 인 문자열 템플릿(`sw::string` · `std::string`)이면 true 입니다. 넓은 문자열은 아니다. */
        static bool isTextStringType( CXType type );
        /** @brief `char` 글 뷰(`string_view`)면 true 입니다. const · 참조는 벗겨 본다. */
        static bool isTextViewType( CXType type );
        /** @brief 정규 형식 철자입니다. 참조와 앞 `const ` 를 뗀다(인자의 `_canonicalTypeName` 과 기본 생성 판정이 같은 꼴을 쓴다). */
        static string makeCanonicalTypeName( CXType type );
        /** @brief 이름 · 경로 칸 형식(글 · `typeidentity::kArrNameFieldType`)이거나 그 `vector` 면 true 입니다 — 형식의 정체로 가른다(소스 철자를 보지 않는다). */
        static bool isNameFieldType( CXType type );
        /** @brief 템플릿 특수화 @p type 의 @p index 번째 형식 인자를 적힌 철자 그대로(별칭 유지) 돌려줍니다. 없으면 빈 문자열입니다. */
        static string getTemplateArgumentSpelling( CXType type, uint32 index );

        /**
         * @brief 베이스 지정자(`: public X`)가 가리키는 클래스 선언입니다. 별칭(`using` · `typedef`)은 풀어 냅니다.
         * @details 적힌 타입의 선언을 바로 물으면 `using Base = Component; struct X : Base` 의 답은 별칭 선언이다 — 그러면 부모 정규 이름이
         *          별칭 이름(`sw::Base`)이 되어 실행 중에 부모를 못 찾고(상속 병합 · 캐스트가 사슬 중간에서 멈춘다), 컴포넌트 판별도 별칭에서
         *          멈춰 팩토리가 생기지 않는다. 정규 타입(canonical)은 별칭을 벗긴 레코드 타입이다.
         */
        static CXCursor getBaseClassDeclaration( CXCursor baseSpecifier );
        /** @brief @p record 의 기반 지정자마다 `getBaseClassDeclaration` 한 선언입니다(적힌 순서). 풀리지 않는 기반은 뺀다. 자식이 없는 묵시적 템플릿 인스턴스는 템플릿 본체의 기반을 준다. */
        static vector<CXCursor> collectBaseDeclarations( CXCursor record );

        /**
         * @brief @p type 을 선언한 형식의 정의 커서입니다. 정의가 없으면 선언, 선언도 없으면 null 커서입니다.
         * @details 자식(기반 · 열거자 · 애노테이션)을 도는 쪽은 이것을 쓴다. `clang_getTypeDeclaration` 은 첫 선언을 줄 수 있어(libclang 22), 전방 선언이 앞선 형식은 자식이 없다.
         */
        static CXCursor getTypeDefinition( CXType type );

        /** @brief 열거형 선언의 열거자 이름 · 값을 @p outListEnumerator 에 더합니다. 더한 열거자의 커서를 같은 순서로 돌려줍니다(ENUMERATOR 애노테이션을 읽는 쪽이 쓴다). */
        static vector<CXCursor> collectEnumerators( CXCursor enumCursor, vector<ParsedEnumeratorInfo>& outListEnumerator );

        /**
         * @brief 개수 표식 열거자 이름입니다. `ENUM( Count = … )` 에 적은 이름이 있으면 그것, 없으면 끝 열거자가 `Count` 일 때 `Count`(비트 플래그 제외), 아니면 빈 글입니다.
         * @details 등록기(`AstVisitor`)와 레이아웃 스키마(`LayoutTypeAnalyzer`)이 같은 규칙을 쓰도록 한 곳에 둔다 — 갈리면 한쪽만 개수를 안다.
         */
        static string resolveCountEnumerator( string_view annotatedCount, const vector<ParsedEnumeratorInfo>& listEnumerator, bool bIsBitFlag );

        /**
         * @brief 커서 선언이 통째로 매크로 전개 하나에서 나왔는지 봅니다(목록 매크로의 줄이 낸 칸 — `SW_AUTOMATION_WATCH_RULE_LIST`).
         * @details 그런 선언은 범위의 시작과 이름이 같은 전개 위치로 모인다. 형식 · 이름을 소스에 적은 선언은 형식이 이름 앞에 있어 두 자리가 다르다.
         */
        [[nodiscard]] static bool isDeclaredByMacro( CXCursor cursor );

        /**
         * @brief clang 이 상수로 평가한 수입니다(정수는 열거자 · 불리언 포함). 수가 아니거나 @p bIntegerOnly 인데 실수면 없음입니다.
         * @details float64 라 2^53 을 넘는 정수는 반올림된다. 경계 · 상한을 견주는 쪽(`MaxCount` · `Min` · `Max` 상수)만 쓴다.
         */
        [[nodiscard]] static optional<float64> evaluateNumber( CXCursor expression, bool bIntegerOnly );
        /** @brief 글 상수 선언(`static constexpr const utf8* kX = "…"`)이나 식을 clang 이 평가한 글입니다. 글 리터럴로 바로 초기화한 것만 평가된다. 아니면 없음입니다. */
        [[nodiscard]] static optional<string> evaluateText( CXCursor expression );

        // 애노테이션 자리 — 철자만 읽고, 토큰을 DTO 에 넣는 일은 `AnnotationLookup` 이 한다. 자리는 두 모양이다.
        // - 멤버 · 열거자의 매크로(`PROPERTY` · `FUNCTION` · `ENUMERATOR`)와 본문 표식(`REFLECT_BODY`)은 선언에 붙는 자식 속성(AnnotateAttr)이다.
        // - 형식 앞의 매크로(`REFLECT` · `ENUM`)는 파서 모드에서 표식 선언 `static_assert( true, "REFLECT;" #__VA_ARGS__ );` 이다.
        //   형식 키워드 앞의 GNU 속성은 clang 이 형식 선언에서 버리므로(`-Wignored-attributes`) 속성으로는 남지 않는다. 표식은 바로 다음 형제 선언의 것이다.
        /** @brief 자식 속성 중 머리 글 @p prefix 로 시작하는 첫 애노테이션의 철자입니다. 없으면 빈 문자열입니다(글 중간에 든 머리 글은 보지 않는다). */
        static string findAnnotateAttribute( CXCursor cursor, string_view prefix );

        /**
         * @brief @p cursor 가 @p desc 의 표식 선언(`static_assert( true, "<접두사>…" )`)이면 그 철자(`REFLECT;Abstract, …`)입니다. 아니면 빈 문자열입니다.
         * @details libclang 은 문자열 리터럴 철자를 C 이스케이프로 다시 써서 돌려준다(따옴표 · 역슬래시 · 제어 문자, UTF-8 바이트는 `\ooo` 팔진 — 실측).
         *          그것을 풀어 원본 바이트로 돌려준다.
         */
        static string readMarker( CXCursor cursor, const ReflectAnnotationDesc& desc );

        /**
         * @brief 다른 헤더의 선언 앞에 놓인 표식을 찾습니다 — 선언의 어휘 부모를 따라가 바로 앞 형제가 @p desc 의 표식인지 봅니다.
         * @details 대상 헤더의 선언은 `AstVisitor` 가 순회하며 짝짓는다. 이것은 칸 형식(열거형 · 구조체)처럼 순회 밖에서 만나는 선언용이다.
         * @return 표식 철자, 없으면 빈 문자열
         */
        static string findPreviousSiblingMarker( CXCursor declaration, const ReflectAnnotationDesc& desc );

        /**
         * @brief 레코드 본문에 `REFLECT_BODY()` 표식(마커 함수의 자식 속성)이 있는지 봅니다. 정의를 봅니다(다른 헤더의 선언도).
         * @details "이 레코드가 REFLECT 인가" 는 본문 표식으로 묻는다. REFLECT 와 REFLECT_BODY 는 서로 필수라(`AstVisitor`) 다른 헤더의 선언도 자식만 보면 된다.
         */
        static bool isReflectedRecord( CXCursor declaration );
    };

    /**
     * @brief 번역 단위 하나의 소스 토큰을 읽습니다 — 인자 이름 · 기본 인자처럼 AST 타입에 남지 않는 것을 커서 범위의 토큰에서 읽는다.
     * @details 파일마다 처음 한 번만 통째로 토큰화하고 커서 범위는 오프셋으로 찾는다. 줄 · 열이나 오프셋을 위치로 바꾸는 libclang 함수(`clang_getLocation` · `clang_getLocationForOffset`)는
     *          부를 때마다 번역 단위의 파일 목록을 처음부터 훑는다(커서마다 부르면 토큰화의 수백 배였다). 번역 단위보다 먼저 없어져야 한다.
     */
    class SourceTokenReader
    {
    public:
        /** @brief 토큰 하나의 철자 · 종류입니다. */
        struct SourceToken
        {
            string      _spelling;
            CXTokenKind _type;
        };

        explicit SourceTokenReader( CXTranslationUnit translationUnit );
        ~SourceTokenReader();

        SourceTokenReader( const SourceTokenReader& )            = delete;
        SourceTokenReader& operator=( const SourceTokenReader& ) = delete;

        /** @brief 커서 선언의 소스 토큰에 식별자 @p name 이 그대로 적혀 있는지 봅니다(매크로가 만든 이름이면 false). */
        [[nodiscard]] bool isSpelledInSource( CXCursor cursor, const string& name ) const;

        /**
         * @brief 인자 선언 하나의 기본 인자(`= 식`)를 C++ 글 그대로 읽습니다. 없으면 빈 문자열입니다.
         * @details 기본 인자는 타입에 남지 않아 AST 의 인자 커서 범위를 토큰으로 읽는다. 괄호 밖의 첫 `=` 뒤가 식이다.
         */
        string readDefaultArgument( CXCursor parameterCursor ) const;

        /**
         * @brief 기본 인자가 있는 인자 선언의 기본값을 값으로 평가해 런타임이 인자 형식으로 읽는 글로 돌려줍니다. 그 형식의 기본 생성(`{}` · `T{}` · `T()`)이면 빈 글입니다.
         * @details 상수식(정수 · 불리언 · 열거자 · 실수 · 상수 이름)은 clang 이 평가한 값(정수 · 열거자는 십진 정수, 실수는 되돌려도 같은 17 자리), 글 리터럴 하나는 그 바이트다.
         *          기본 생성은 @p canonicalTypeName(인자의 정규 형식, const · 참조를 뗀 철자)의 인자 없는 생성자 호출만 받는다.
         *          식의 끝 글자로 짐작하지 않는다 — `makeDefault()` 는 `()` 로 끝나도 기본 생성이 아니다(언리얼 UHT 의 `CPP_Default_` 검사 자리).
         * @return 값으로 평가할 수 없는 식(함수 호출 · 다른 형식의 생성 · 글이 아닌 객체)이면 없음
         */
        [[nodiscard]] optional<string> evaluateDefaultArgument( CXCursor parameterCursor, string_view canonicalTypeName ) const;

        /**
         * @brief `MulticastDelegate<void( int32 amount, TagID tag )>` 의 인자 이름들을 소스 토큰에서 읽습니다.
         * @details 함수 타입의 인자 이름은 타입에 남지 않는다. 필드 선언에 시그니처가 없으면(별칭 `using DamagedEvent = …` 으로 적었으면)
         *          그 별칭 선언을 읽는다. 못 찾으면 빈 목록이다. 이름은 표시용이라 없어도 묶기 · 호출은 된다.
         */
        vector<string> readEventParameterNames( CXCursor fieldCursor ) const;

        /**
         * @brief 필드 @p name 의 헤더 초기값(`= …` · `{ … }`)에 비어 있지 않은 문자열 리터럴이 있는지 봅니다.
         * @details 필드 커서 범위는 클래스 안 초기값까지 덮는다. 애노테이션 괄호 안의 글(`Tooltip = "…"`)은 이름 앞이라 보지 않는다.
         */
        [[nodiscard]] bool hasStringLiteralDefault( CXCursor fieldCursor, const string& name ) const;
        /** @brief 필드 @p name 의 헤더 초기값(`= …` · `{ … }`)이 열거자 @p enumerator 를 한정 이름(`E::Count`)으로 적는지 봅니다. 보는 범위는 `hasStringLiteralDefault` 와 같다. */
        [[nodiscard]] bool hasEnumeratorDefault( CXCursor fieldCursor, const string& name, const string& enumerator ) const;

        /** @brief 선언에 `[[maybe_unused]]` · `__attribute__( ( unused ) )` 가 붙었는지 봅니다(`annotation::kArrUnusedAttribute`). */
        [[nodiscard]] bool hasUnusedAttribute( CXCursor cursor ) const;

    private:
        /** @brief 파일 하나의 토큰 전부입니다(libclang 이 준 배열). */
        struct FileTokens
        {
            CXToken* _pToken{ nullptr };
            uint32   _count{ 0 };
        };

        FileTokens readFileTokens( CXFile file ) const;
        /**
         * @brief 커서 범위의 소스 토큰입니다.
         * @details 범위의 시작이 애노테이션 매크로(`PROPERTY(...)` 가 전개한 `__attribute__`) 안이면 그 위치는 매크로 정의 쪽이라, 범위를
         *          그대로 토큰으로 읽으면 선언의 토큰이 하나도 나오지 않는다. 양 끝을 전개 위치로 옮겨 읽는다.
         */
        vector<SourceToken> readTokens( CXCursor cursor ) const;

    private:
        CXTranslationUnit                         _translationUnit;
        mutable unordered_map<CXFile, FileTokens> _mapFileToToken; ///< 이미 토큰화한 파일(읽을 때 채운다)
    };

    /**
     * @brief 번역 단위가 읽은 PCH 안의 선언을 이름으로 찾는 입구입니다. PCH 를 번역 단위로 따로 열며, 처음 찾을 때 한 번만 연다.
     * @details PCH 를 읽은 번역 단위의 맨 위 순회에는 PCH 안의 선언이 나오지 않는다(`clang_createIndex` 의 PCH 선언 제외). 여기서 얻은 커서는 이 객체보다 오래 살 수 없다.
     */
    class PCHDeclarations
    {
    public:
        /** @param pchPath 번역 단위가 읽은 PCH 파일. PCH 를 읽지 않았으면 빈 글이다 */
        explicit PCHDeclarations( const string& pchPath );
        ~PCHDeclarations();

        PCHDeclarations( const PCHDeclarations& )            = delete;
        PCHDeclarations& operator=( const PCHDeclarations& ) = delete;

        /** @brief PCH 의 번역 단위 커서입니다. PCH 를 읽지 않았으면 null 커서이고, 열지 못하면 알리고 null 커서입니다. */
        [[nodiscard]] CXCursor getRootCursor() const;

    private:
        string                    _pchPath;
        mutable CXIndex           _index;
        mutable CXTranslationUnit _translationUnit;
    };
} // namespace sw
