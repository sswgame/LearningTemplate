/**
 * @file ParsedHeader.h
 * @brief AstVisitor 가 수집하고 CodeGenerator 가 출력하는 파싱 결과 DTO 입니다.
 * @details "헤더에서 무엇을 뽑았는지" 만 보려면 이 파일부터 보면 됩니다.
 *          AST 순회 로직은 AstVisitor, 코드 출력은 CodeGenerator 에 있습니다.
 */
#pragma once
#include "Core/CoreMinimal.h"
#include "Core/ReflectionSchema/ReflectUnit.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringBuilder.h"

/**
 * @brief 선언 위치(`파일:줄`, `ParsedHeader::makeSourceSite`)를 앞에 싣는 오류 로그입니다. 글은 clang 진단 꼴 `<파일>:<줄>: error: <format>` 라 IDE 가 그 줄로 간다.
 * @details @p format 는 위치 · `error:` 없이 적고, 서식 인자가 하나 이상 있어야 합니다. 위치가 없는 로그(설정 · 파이프라인 전체)는 `SW_LOG_ERROR_ID` 를 그대로 씁니다.
 */
#define SW_PARSER_LOG_ERROR_AT( id, site, format, ... ) SW_LOG_ERROR_ID( id, "%#: error: " format, site, __VA_ARGS__ )

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) parse — 애노테이션 값 / 컨테이너 / 프로퍼티 / 함수 / 타입 / 열거형
    // ------------------------------------------------------------------------------

    /** @brief 애노테이션 키 표(`PredefinedAnnotationField.xxx`)의 Type 칸이 파서 중간 자료에서 갖는 형식입니다. 읽기와 코드젠은 `AnnotationLookup.cpp` 가 같은 낱말로 고릅니다. */
    struct AnnotationFieldType
    {
        /**
         * @brief `Min` · `Max` 에 적은 글 그대로입니다. 숫자 하나이거나, 쉼표로 나눈 숫자 · 필드 이름(`-_halfSize`) 목록입니다.
         * @details 숫자 하나면(`_number`) 인스펙터 범위로도 쓰입니다. 같은 타입의 필드 하나면 인스펙터가 그 필드를 읽는 함수(`_pReadMinRange`)로 씁니다.
         *          목록 꼴과 바깥 타입의 필드는 레이아웃 스키마만 씁니다.
         */
        struct Range
        {
            /** @brief `Min` · `Max` 글의 항 하나입니다. 뷰는 나눈 글을 가리킵니다. */
            struct Term
            {
                /** @brief `Min` · `Max` 글의 항 하나의 꼴입니다. */
                enum class Type : uint8
                {
                    Number,   ///< 숫자(`0.5`, `-3`)
                    Field,    ///< 필드 이름(`_halfSize`, `-_halfSize`). 필드 이름은 `_` 로 시작한다
                    Constant, ///< C++ 상수 이름(`kMaxLevel`, `-Ns::kMaxLevel`). 생성 전에 `PropertyResolver` 가 값으로 바꾼다
                    Invalid,  ///< 어느 꼴도 아니다(`0.5f`, `ten + 1`)
                };

                string_view            _text;   ///< 앞뒤 공백을 뗀 항
                string_view            _name;   ///< 이름 항의 `-` 를 뗀 이름
                float64                _number; ///< 숫자 항의 값
                Type                   _type;
                uint8                  _bNegate  : 1; ///< 이름 항 앞에 `-` 가 있다
                [[maybe_unused]] uint8 _reserved : 7;

                Term() noexcept;
            };

            string            _text;
            optional<float32> _number; ///< 글이 숫자 하나일 때의 값입니다. 상수 이름 하나면 `PropertyResolver` 가 찾은 값을 넣습니다

            /**
             * @brief @p text 를 쉼표로 나눠 항마다 꼴을 정합니다. 빈 항은 버립니다.
             * @details 꼴 규칙은 여기 하나다. 애노테이션 검사 · 상수 풀이 · 코드젠 · 레이아웃 스키마가 모두 이것을 읽는다(넷이 따로 판정하면 한쪽만 받는 철자가 생긴다).
             */
            [[nodiscard]] static vector<Term> splitTerms( string_view text );
        };

        /**
         * @brief `MaxCount` · `Version` 처럼 1 이상의 정수를 받는 키의 값입니다. 숫자 대신 C++ 정수 상수 이름을 적을 수 있습니다(`MaxCount = kMaxSlotCount`).
         * @details 애노테이션 단계는 이름만 받아 둡니다. `MaxCount` 는 선언을 아는 `PropertyResolver` 가 그 상수를 찾아 `_value` 에 넣고, 나머지는 생성 코드가 이름을 그대로 씁니다.
         *          상한의 기준을 C++ 상수 하나로 두려는 것입니다 — 숫자를 두 곳에 적으면 둘이 어긋나도 아무도 모릅니다.
         */
        struct Count
        {
            string _constantName; ///< 상수 이름입니다. 숫자로 적었으면 비어 있습니다
            uint32 _value{ 0 };   ///< 0 이면 적지 않았거나 상수 이름을 아직 풀지 않았습니다
        };

        using Flag          = bool;
        using Text          = string;
        using Name          = string;
        using OptionalText  = optional<string>; ///< 단독 토큰으로 적었으면 빈 글이다
        using Number        = optional<float32>;
        using InspectorMode = string;                       ///< 낱말은 `DeclarationValidator::applyDisplayMeta` 가 본다
        using CustomMeta    = vector<pair<string, string>>; ///< (키, 값)
        using NameList      = vector<string>;
        using RedirectList  = vector<pair<string, string>>; ///< (옛 이름, 대신 읽을 지금 이름)
        using NetRole       = FunctionNetRole;
        using Expression    = string; ///< C++ 원문이다. 뜻은 생성 코드를 컴파일할 때 컴파일러가 본다
    };

    // 아래 다섯은 표의 줄마다 멤버 하나다. 키의 뜻은 표의 줄 설명에 있다.
    /** @brief `REFLECT( … )` 에 적은 값입니다. */
    struct ParsedTypeAnnotation
    {
#define REGISTER_REFLECT_FIELD( Key, Type, Member, Emit ) AnnotationFieldType::Type Member{};
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /** @brief `ENUM( … )` 에 적은 값입니다. */
    struct ParsedEnumAnnotation
    {
#define REGISTER_ENUM_FIELD( Key, Type, Member, Emit ) AnnotationFieldType::Type Member{};
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /** @brief `ENUMERATOR( … )` 에 적은 값입니다. */
    struct ParsedEnumeratorAnnotation
    {
#define REGISTER_ENUMERATOR_FIELD( Key, Type, Member, Emit ) AnnotationFieldType::Type Member{};
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /** @brief `PROPERTY( … )` 에 적은 값입니다. */
    struct ParsedPropertyAnnotation
    {
#define REGISTER_PROPERTY_FIELD( Key, Type, Member, Emit ) AnnotationFieldType::Type Member{};
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /** @brief `FUNCTION( … )` 에 적은 값입니다. */
    struct ParsedFunctionAnnotation
    {
#define REGISTER_FUNCTION_FIELD( Key, Type, Member, Emit ) AnnotationFieldType::Type Member{};
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /** @brief 열거형 안의 개별 enumerator 입니다. 표시 메타는 열거자 뒤의 `ENUMERATOR( … )`(언리얼 `UMETA`)에서 읽습니다. */
    struct ParsedEnumeratorInfo : ParsedEnumeratorAnnotation
    {
        string _name;
        int64  _value;
        uint32 _line; ///< 선언 줄입니다. 생성 코드가 `Data` 값 앞에 `#line` 으로 적어 컴파일 오류가 그 줄을 가리킨다

        ParsedEnumeratorInfo() noexcept;
    };

    /**
     * @brief `EditCondition` 글(`name` · `!name` · `name == Value` · `name != Value`)을 나눈 조각입니다. 뷰는 원문을 가리킵니다.
     * @details 나누는 규칙은 `split` 하나다. 꼴 검사(`DeclarationValidator`) · 이름 찾기 · 코드젠(`TypeDescGenerator`)이 이것을 읽는다(셋이 따로 나누면 한쪽만 받는 철자가 생긴다).
     */
    struct ParsedEditCondition
    {
        string_view            _subject;      ///< 조건이 보는 프로퍼티 이름. 앞뒤 공백과 앞의 `!` 를 뗐다
        string_view            _op;           ///< `==` · `!=`. 단독 꼴이면 빈다
        string_view            _value;        ///< 비교 값(앞뒤 공백을 뗐다). 단독 꼴이면 빈다
        uint8                  _bNegate  : 1; ///< 이름 앞에 `!` 가 있다. 비교 꼴에서는 꼴 오류다
        [[maybe_unused]] uint8 _reserved : 7;

        /** @brief 비교 연산자는 `==` 가 있으면 그것, 없으면 `!=` 입니다. */
        [[nodiscard]] static ParsedEditCondition split( string_view text );

        bool isComparison() const noexcept { return _op.empty() == false; }
    };

    /** @brief 필드가 가리키는 열거형 하나입니다. 다른 헤더의 열거형도 선언에서 읽습니다. */
    struct ParsedLayoutEnum
    {
        string                       _fullyQualifiedName;
        string                       _underlyingTypeName; ///< 정규 이름(`uint8`)
        vector<ParsedEnumeratorInfo> _listEnumerator;     ///< 선언 순서, `Count` 포함
        string                       _countEnumerator;    ///< 개수 표식 이름입니다(`ENUM( Count = … )` 또는 끝 열거자 `Count` — `CursorReader::resolveCountEnumerator`). 없으면 비어 있습니다
        uint8                        _bIsBitFlag : 1;
        [[maybe_unused]] uint8       _reserved   : 7;

        ParsedLayoutEnum() noexcept;

        /** @brief 등록 값이 되는 열거자입니다(선언 순서). 개수 표식과, 앞 열거자와 값이 겹친 열거자는 뺀다. */
        vector<const ParsedEnumeratorInfo*> collectDistinctValues() const;
    };

    /** @brief PROPERTY(...) 가 붙은 멤버 필드, 또는 값 참조를 돌려주는 메서드(값이 객체 밖에 있는 프로퍼티) */
    struct ParsedPropertyInfo : ParsedPropertyAnnotation
    {
        /** @brief Sequence/Map 등 중첩 컨테이너 트리 노드 */
        struct ContainerNode
        {
            string                    _containerType; ///< VectorWrapper stem
            string                    _typeName;      ///< TypeInfo 이름 (vector, unordered_map, …)
            string                    _elementTypeName;
            string                    _elementIdentity; ///< 원소 형식의 정체(`CursorReader::getTypeIdentity`). 원소 종류는 이름이 아니라 이것으로 가른다
            string                    _keyTypeName;
            shared_ptr<ContainerNode> _elementNested;
            ContainerCategory         _containerCategory;
            uint8                     _bIsContainer         : 1;
            uint8                     _bInvalid             : 1; ///< 컨테이너인데 인자를 clang 형식으로 읽지 못했다(알림은 이미 했다) — 프로퍼티가 실패한다
            uint8                     _bInPlaceElementWrite : 1; ///< 원소를 제자리에서 쓰는 순서 있는 시퀀스다(표의 State 역할 — 집합 · 맵은 아니다)
            [[maybe_unused]] uint8    _reserved             : 5;
            [[maybe_unused]] uint16   _padding;

            ContainerNode() noexcept;

            /**
             * @brief 한 겹 시퀀스(중첩 · 키 없음)이고 집합이 아니면 true 입니다 — 핸들 · 참조 · 키를 원소로 받거나 자식 원소의 줄로 적을 수 있는 모양입니다.
             * @details 집합은 표에서 State 역할이 없는 시퀀스다(래퍼 형식과 컴파일 때 대조된다) — 철자("Set")로 가르지 않는다.
             */
            bool isFlatOrderedSequence() const;
        };

        /**
         * @brief 필드 타입을 스키마 결합형 인코딩 표에 맞춰 분류한 결과입니다. 컨테이너는 원소를 재귀로 담습니다.
         * @details 선언(clang 타입)에서 읽습니다. 사용자는 스키마를 따로 선언하지 않습니다.
         */
        struct LayoutType
        {
            /** @brief 레이아웃 스키마에서 값 하나를 어떤 꼴로 인코딩하는지 나타냅니다. 종류마다의 성질과 코드젠은 `LayoutSchemaGenerator.cpp` 의 표 하나(`getValueTypeInfo`)입니다. */
            enum class ValueType : uint8
            {
                Ineligible, ///< 인코딩 표 밖입니다. 그 필드를 가진 타입은 스키마가 없습니다(`LayoutType::_reason`)
                Bool,
                Integer,
                Float32,
                Float64,
                Enum,
                String,
                Math,        ///< `float3` 같은 수학 타입입니다. 원소마다 실수 규칙을 씁니다
                Vector,      ///< 가변 길이 시퀀스입니다. `MaxCount` 가 필요합니다
                StaticArray, ///< `T[N]` · `std::array<T, N>` 입니다. 개수 없이 원소 N 개를 씁니다
                Reflect,     ///< 다른 `REFLECT` 타입입니다. 그 타입의 필드를 씁니다
                Bitset,      ///< `DynamicBitset` 입니다. 가변 길이라 `MaxCount` 가 필요하고, 비트를 값으로 읽고 씁니다(원소 주소가 없습니다)
                Count
            };

            string                       _typeName;           ///< 정규 타입 이름입니다. 생성 코드의 타입 철자와 진단에 씁니다
            string                       _reason;             ///< Ineligible 이면 이유입니다(영문, 로그와 생성 주석에 그대로 나갑니다)
            string                       _fullyQualifiedName; ///< Reflect 의 정규 이름
            shared_ptr<LayoutType>       _element;            ///< Vector · StaticArray 의 원소
            shared_ptr<ParsedLayoutEnum> _enum;               ///< Enum 의 열거자
            vector<string>               _listMathMember;     ///< Math 의 성분 멤버(선언 순서) — `ReflectBuiltins.xxx` 에서 Layout 이 f32 · i32 인 줄의 Members 칸
            ValueType                    _type;
            uint8                        _bPacked      : 1; ///< 압축 타입(`ReflectBuiltins.xxx` 의 `packed` 줄)입니다. 스키마 결합형 인코딩 표에 없어 생성 오류로 알립니다
            uint8                        _bIntegerMath : 1; ///< Math 의 성분이 int32 다(Layout `i32`)
            uint8                        _bAngle       : 1; ///< 라디안 float32 하나(Layout `angle`) — 도로 적힌 숫자 경계를 라디안으로 바꾼다
            uint8                        _bDuration    : 1; ///< 시간 길이(int64 나노초 Integer) — `Units` 로 적힌 숫자 경계를 나노초로 바꾼다
            [[maybe_unused]] uint8       _reserved     : 4;

            LayoutType() noexcept;

            /** @brief 쓰기 · 읽기 · 비교 · 정규 문자열이 볼 원소 종류입니다. 컨테이너(Vector · StaticArray, `_element` 가 있는 종류)는 원소까지 내려갑니다. */
            const LayoutType& getLeaf() const noexcept;
            /** @brief 범위와 간격이 견줄 성분 하나의 종류입니다. 수학 타입이면 성분 멤버의 종류(Integer · Float32)이고, 나머지는 `_type` 그대로입니다. */
            ValueType getComponentType() const noexcept;
        };

        /** @brief 리플렉션 이름(직렬화 키)입니다. 기본은 멤버 이름이고 `PROPERTY( Name = "..." )` 로 바꿉니다. */
        string _name;
        /** @brief C++ 식별자입니다. 필드 이름, 또는 접근자 프로퍼티면 값 참조를 돌려주는 메서드 이름입니다. 코드젠이 `offsetof` · `decltype` · 호출에 쓰는 것은 `getMemberPath` 입니다. */
        string _memberName;
        /** @brief 펼친 칸(`PROPERTY( Flatten )`)이 든 바깥 멤버의 경로입니다(`_melee.`, 끝에 점). 이 타입이 바로 선언한 칸이면 비어 있습니다. */
        string _ownerPath;
        string _typeName;
        /** @brief 타입 핸들(`TComponentHandle<T>`)의 대상 타입 `T` 입니다. 타입 핸들이 아니면 비어 있습니다. 이때 위 타입 이름은 타입 없는 `ComponentHandle` 로 바뀌어 있습니다. */
        string _handleTargetTypeName;
        /** @brief 값 형식의 컨테이너 트리 뿌리입니다. 컨테이너가 아니면 `_bIsContainer` 가 꺼진 노드입니다. */
        ContainerNode _container;
        /** @brief 레이아웃 스키마에서의 분류입니다. 필드면 늘 있고, 접근자 프로퍼티는 Ineligible 입니다. */
        shared_ptr<LayoutType> _layoutType;
        uint32                 _line; ///< 선언 줄입니다. 생성 오류 메시지에 씁니다
        uint8                  _bIsBitField : 1;
        /** @brief 선언하지 않은 이름의 속성을 모두 받는 목록 칸(`ExtraAttributeList<T>`)입니다. 형식에서 온 사실이다(애노테이션 줄이 아니다). */
        uint8 _bExtraAttributes : 1;
        /**
         * @brief 값이 객체 밖에 있습니다 — `PROPERTY` 가 필드가 아니라 값 참조(`T&`)를 돌려주는 인자 없는 메서드에 붙었습니다.
         * @details 코드젠은 오프셋 대신 그 메서드를 부르는 `PropertyInfo::_pValueAccessor` 를 냅니다(`_memberName` 이 메서드 이름).
         */
        uint8 _bIsAccessor : 1;
        /** @brief `RepNotify` 함수가 이전 값을 받는다(`void fn( const T& )`). 선언에서 온 사실이다(애노테이션 줄이 아니다). */
        uint8 _bRepNotifyTakesOldValue : 1;
        /** @brief 공개 멤버입니다. 다른 타입의 스키마가 이 필드를 직접 읽고 쓸 수 있는지(중첩 타입 펼치기) 정합니다. */
        uint8 _bPublic : 1;
        /**
         * @brief 이름 · 경로 칸(`CursorReader::isNameFieldType`)인데 헤더 초기값에 비어 있지 않은 문자열 리터럴이 있습니다. 선언에서 온 사실이다(애노테이션 줄이 아니다).
         * @details 데이터가 그 칸을 적지 않으면 그 이름이 조용히 쓰인다 — `Required` · `NoSave` · `DefaultName` 이 없으면 `validatePropertyFlags` 가 멈춘다.
         */
        uint8 _bHasNameLiteralDefault : 1;
        /** @brief 개발 구성 칸의 값이 원소까지 읽힌다 — 생성 코드가 값 형식 묶음(`DevValueTypeOf`)을 함께 낸다(`MemberCollector::collectDevProperties`). */
        uint8                  _bDevValueType : 1;
        [[maybe_unused]] uint8 _reserved      : 1;

        ParsedPropertyInfo() noexcept;

        /** @brief 적은 키가 다른 칸도 정하는 것을 반영합니다 — `Name` 은 리플렉션 이름이고, `RepNotify` 를 적은 칸은 복제 대상입니다. 애노테이션을 다 넣은 뒤 `AnnotationLookup::apply` 가 부릅니다. */
        void applyDerivedValues();
        /** @brief 이 타입의 객체에서 값 자리까지의 멤버 식입니다(`_reach`, 펼친 칸이면 `_melee._reach`). */
        [[nodiscard]] string getMemberPath() const
        {
            string path = _ownerPath;
            path += _memberName;
            return path;
        }

        /**
         * @brief `PROPERTY( Units = … )` 가 시간 단위면 그 한 단위의 나노초 수이고, 아니면 0 입니다. 파서 검사와 생성기(범위 읽기 · 레이아웃 스키마 경계)가 함께 씁니다.
         * @details 생성기(`ReflectionParserEmit`)는 libclang include 경로가 없어 AST 를 읽는 `DeclarationValidator` 를 include 하지 못한다. 그래서 DTO 에 둔다.
         */
        [[nodiscard]] int64 getDurationUnitNanoseconds() const noexcept { return ReflectUnit::getNanosecondsOf( ReflectUnit::getTypeOf( _units ) ); }
        /** @brief 속성으로 읽는 문서(`XMLFields` · JSON 키)에서 이 칸의 이름입니다(런타임 `PropertyInfo::getAttributeName` 과 같은 규칙). */
        [[nodiscard]] string getAttributeName() const { return _exactName.empty() == false ? _exactName : ReflectionNameUtil::makePropertyAttributeName( _name ); }
        /** @brief 인스펙터가 판정할 조건식입니다 — `EditCondition` 과 `VisibleCondition` 가운데 적은 것이고, 둘 다 없으면 빈 글입니다. */
        const string& getConditionText() const noexcept { return _visibleCondition.empty() ? _editCondition : _visibleCondition; }
        /** @brief 값의 정규 타입 이름입니다. 컨테이너면 원소 타입입니다. */
        const string& getLeafTypeName() const noexcept { return _container._bIsContainer == SW_TRUE ? _container._elementTypeName : _typeName; }
        /** @brief 부모 바로 아래 되풀이하는 자식 원소의 목록입니다(`XMLForm = Repeated`). */
        bool isRepeatedElement() const noexcept { return _xmlForm == "Repeated"; }
        /** @brief 원소의 본문 글이 값인 칸입니다(`XMLForm = Text`). */
        bool isElementText() const noexcept { return _xmlForm == "Text"; }
    };

    /**
     * @brief REFLECT 타입이 선언한 메서드 하나의 모양입니다(FUNCTION 이 없어도). 애노테이션이 메서드 이름을 가리킬 때(`RepNotify` 등) 대조합니다.
     */
    struct ParsedMethodSignature
    {
        string         _name;
        vector<string> _listParameterTypeName; ///< 정규 타입 이름 — const · 참조는 벗겼다
    };

    /** @brief 함수 · 이벤트의 인자 하나입니다. */
    struct ParsedParameterInfo
    {
        string _name;     ///< 선언에 적힌 인자 이름. 이름 없이 적었으면 비어 있다
        string _typeName; ///< 정규 타입 이름(`int32` · `string` · `DamageEvent`) — const · 참조는 벗긴다
        /** @brief 기본 인자의 C++ 식 그대로(`1.0f` · `"idle"` · `Mode::Fast`)입니다. 보여 주기만 한다(문서 · 인스펙터 · 사용법 줄). 없으면 비어 있다. */
        string _defaultValue;
        /**
         * @brief 기본 인자를 파서가 값으로 평가한 글입니다(`SourceTokenReader::evaluateDefaultArgument`) — 정수 · 열거자는 십진 정수, 실수는 17 자리, 글은 그 바이트, 기본 생성은 빈 글.
         *        런타임은 이 글을 인자 형식으로 읽는다(`ReflectionInvoke`). 기본 인자가 없거나 반사 인자로 만들 수 없는 인자면 비어 있다.
         */
        string _defaultArgument;
        /**
         * @brief 타입 핸들 인자(`TComponentHandle<T>`)의 대상 `T` 입니다(프로퍼티의 `_handleTargetTypeName` 과 같은 표기). 타입 핸들이 아니면 비어 있다.
         * @details 이때 `_typeName` 은 타입 없는 `ComponentHandle` 로 바꿔 둔다 — 호출 쪽(인스펙터 · 콘솔)은 타입 없는 핸들을 넘기고 호출 썽크가 대상 타입을 확인해 바꾼다.
         */
        string _handleTargetTypeName;
        /** @brief 인자의 C++ 타입 전체 이름(클랭 정규 철자, `sw::TComponentHandle<sw::LightComponent>`)이며 const · 참조는 뗐다. 타입 핸들 인자의 호출 썽크가 이 타입의 지역 변수를 만든다. */
        string _canonicalTypeName;
        /** @brief 인자 형식이 어디든(템플릿 인자 안 포함) 타입 핸들을 든다 — clang 형식의 정체로 읽었다(`CursorReader::containsTypeIdentity`). */
        bool _bHoldsTypedHandle{ false };
        /** @brief 글 뷰(`string_view`) 인자입니다. 호출기가 담긴 글을 가리키는 뷰로 꺼낸다(`ReflectTypeOpsOf<string_view>::read`). */
        bool _bTextView{ false };
    };

    /** @brief FUNCTION(...) 가 붙은 메서드(또는 자동 등록 생성자) */
    struct ParsedFunctionInfo : ParsedFunctionAnnotation
    {
        string                      _name;
        string                      _returnTypeName;
        string                      _optionalValueTypeName; ///< `optional<T>` 를 돌려주면 T 의 정규 이름이다. 반사에는 T 로 오르고, 비면 호출 결과가 값 없음이다(`emitMethodInvoker`)
        vector<ParsedParameterInfo> _listParameter;
        uint8                       _bConstructor         : 1;
        uint8                       _bStatic              : 1;
        uint8                       _bConst               : 1;
        uint8                       _bSynthesized         : 1; ///< 소스에 선언이 없어 파서가 더한 기본 생성자(집합체 · 암시 생성자 타입)
        uint8                       _bReturnsExpected     : 1; ///< optional 이 아닌 `expected<T, E>` 를 돌려준다
        uint8                       _bReturnsExpectedVoid : 1; ///< 그 가운데 `expected<void>` 다(개발 명령이 실패 까닭을 싣는 꼴)
        uint8                       _bReturnsVoid         : 1; ///< 돌려주는 값이 없다(clang 정규 형식이 `void` · 생성자). 반환 형식 철자로 가르지 않는다
        [[maybe_unused]] uint8      _reserved             : 1;

        ParsedFunctionInfo() noexcept;

        /** @brief 자동화 감시 값(`Watch` · `WallWatch`)이면 true 입니다. */
        bool isWatch() const noexcept { return _watch.empty() == false || _wallWatch.empty() == false; }
        /** @brief 이름을 적은 개발 명령(`DevCommand = "…"`)이면 true 입니다. */
        bool hasDevCommandName() const noexcept { return _devCommand.has_value() && _devCommand->empty() == false; }
        /**
         * @brief 메서드 표의 줄이 개발 구성에만 드는지입니다. 부르는 쪽이 개발 도구 · 에디터뿐인 표지(`DevCommand` · `Watch` · `WallWatch` · `EditorPreview`)를 단 메서드입니다.
         * @details 배포에서도 이름으로 부르는 메서드(리플레이 명령 `Command` · 원격 호출)는 그 표지가 있어도 배포에 남습니다. `CallInEditor` 는 인스펙터 버튼을 더할 뿐 배포의 호출을 막는 뜻이 아니라 세지 않습니다(언리얼과 같다).
         */
        bool isDevOnlyRow() const noexcept
        {
            const bool bCalledByDevTool  = _devCommand.has_value() || isWatch() || _editorPreview.empty() == false;
            const bool bCalledInShipping = _bCommand || _netRole != FunctionNetRole::Local;
            return bCalledByDevTool && bCalledInShipping == false;
        }
    };

    /** @brief REFLECT 가 붙은 클래스·구조체 */
    struct ParsedTypeInfo : ParsedTypeAnnotation
    {
        /**
         * @brief `PROPERTY()` 가 붙은 멀티캐스트 델리게이트 필드 — 이름으로 찾아 묶을 수 있는 이벤트입니다.
         * @details 값이 아니라 구독 목록이라 직렬화하지 않습니다. 애노테이션은 프로퍼티 표 그대로 읽고(`_annotation`), 표시 메타
         *          (`Category` · `DisplayName` · `Tooltip` · `Meta` · `Inspector = Hidden`)만 받습니다 — 나머지는 오류입니다.
         */
        struct EventInfo
        {
            string                      _memberName; ///< C++ 필드 이름. 리플렉션 이름은 `_annotation._name`(기본은 이 이름)
            vector<ParsedParameterInfo> _listParameter;
            ParsedPropertyInfo          _annotation; ///< 프로퍼티 표로 읽은 애노테이션(표시 메타만 쓴다)
        };

        /** @brief `PROPERTY( Interface = I )` 포트 멤버 하나입니다 — 컴포넌트가 내보내는 리플렉션 인터페이스. */
        struct InterfaceExport
        {
            string _interfaceSpelling;           ///< 소스에 적은 인터페이스 이름(`IHealthSource`)
            string _interfaceFullyQualifiedName; ///< 포트 형식의 기반에서 찾은 정규 이름(`sw::IHealthSource`). 못 찾으면 비고 검증이 멈춘다
            string _portMember;                  ///< 포트 멤버 이름(`_healthSourcePort`)
        };

        string                     _name;
        string                     _fullyQualifiedName;
        string                     _parentFullyQualifiedName;
        vector<ParsedPropertyInfo> _listProperty;
        /**
         * @brief 개발 구성에서만 칸이 되는 멤버(`PROPERTY( NoSave )` · `PROPERTY( CustomSave )` 단독, 개발 전용 형식의 선언 없는 멤버)입니다(`MemberCollector::collectDevProperties`).
         * @details 생성 코드가 따로 표(`kArrDevProperty` · `withDevProperties`)를 `#if !defined( SW_SHIPPING )` 안에 낸다 — 배포의 칸 · 서술자는 그대로이고, 런타임도 병합 목록에 넣지 않아
         *          직렬화 · 인스펙터 · 되돌리기 같은 칸 걷기가 보지 않는다(`TypeInfo::_listDevProperty`). 일반 칸 목록과 따로 두어 그 목록을 읽는 검사 · 레이아웃 스키마 · 목록 산출물이 바뀌지 않는다.
         */
        vector<ParsedPropertyInfo> _listDevProperty;
        vector<ParsedFunctionInfo> _listMethod;
        /** @brief `FUNCTION( TestCallable )` 메서드입니다(`MemberCollector::collectMethod`). 생성 코드가 개발 구성에만 표(`kArrDevMethod` · `withDevMethods`)를 낸다. `_listMethod` 와 따로라 그 목록을 읽는 검사 · 목록 산출물이 바뀌지 않는다. */
        vector<ParsedFunctionInfo> _listDevMethod;
        vector<EventInfo>          _listEvent;
        vector<InterfaceExport>    _listInterfaceExport; ///< `PROPERTY( Interface = I )` 포트들(선언 차례)
        string                     _site;                ///< 선언 위치 `파일:줄`(`SW_PARSER_LOG_ERROR_AT` 가 싣는다)
        uint32                     _baseCount;           ///< 기반 클래스 수입니다. 둘 이상이면 `collectBase` 가 생성 오류로 멈추므로 코드젠에는 0 이나 1 만 옵니다
        uint8                      _bReflectBody      : 1;
        uint8                      _bComponentFactory : 1;
        /** @brief 첫 기반 클래스에 `REFLECT()` 가 있습니다. 없으면 기반의 필드는 프로퍼티가 아니므로 레이아웃 스키마도 기반을 건너뜁니다. */
        uint8 _bParentReflected : 1;
        /** @brief `Component` 파생입니다(추상 포함). 틱 모드 등록(`needsTickRegistration`)과 `TickMode` 검사가 본다. */
        uint8 _bComponent : 1;
        /** @brief 바깥 형식 사슬에 public 이 아닌 고리가 있습니다(private · protected 중첩). 생성 코드는 이름공간 범위에서 이 이름을 쓰지 않는다(`CodeEmit::makeDescProviderKey`). */
        uint8                  _bHidden  : 1;
        [[maybe_unused]] uint8 _reserved : 3;

        ParsedTypeInfo() noexcept;

        /** @brief 이 타입이 선언한 프로퍼티 중 C++ 이름이 @p memberName 인 것입니다. 없으면(기반의 이름 포함) nullptr 입니다. */
        const ParsedPropertyInfo* findProperty( const string_view memberName ) const;

        bool needsTypeAPI() const noexcept { return _bReflectBody == SW_TRUE; }
        bool needsComponentFactory() const noexcept { return _bComponentFactory == SW_TRUE; }
        /**
         * @brief 이 타입에 틱 등록 줄을 낸다 — `REFLECT( TickMode = … )` 를 단 컴포넌트, 그리고 추상이 아닌 모든 컴포넌트다.
         * @details 모드를 적지 않은 컴포넌트는 `TickBatchOf::makeDeclaredTickEntry` 줄이고, 틱 함수를 직접 선언했는지는 그 줄이 컴파일에서 정한다(생성기는 이름 · 인자 수를 보지 않는다).
         *          추상 타입은 `TickMode` 를 적었을 때만 낸다(파생이 물려받는 모드 — 재정의만으로는 그 타입의 인스턴스가 없다).
         */
        bool needsTickRegistration() const noexcept;
    };

    /** @brief ENUM(...) 가 붙은 열거형 */
    struct ParsedEnumInfo : ParsedEnumAnnotation
    {
        string                       _name;
        string                       _fullyQualifiedName;
        vector<ParsedEnumeratorInfo> _listEnumerator;
        /** @brief 기반 정수 타입의 원본 철자입니다(`uint8` 이 아니라 `unsigned char`). 전방 선언을 코드젠하는 데 씁니다. */
        string _underlyingType;
        string _site; ///< 선언 위치 `파일:줄`(`SW_PARSER_LOG_ERROR_AT` 가 싣는다)
        /** @brief 선언이 이름 있는 이름공간만 지나면 1 입니다. 그래야 밖에서 전방 선언할 수 있습니다(클래스 안 · 이름 없는 이름공간은 0). */
        uint8 _bNamespaceScope : 1;
        /** @brief 바깥 형식 사슬에 public 이 아닌 고리가 있습니다(`ParsedTypeInfo::_bHidden` 과 같다). */
        uint8                  _bHidden  : 1;
        [[maybe_unused]] uint8 _reserved : 6;

        ParsedEnumInfo() noexcept;

        /** @brief 이름 또는 한정 이름(`Mode::Idle`)이 가리키는 열거자입니다. 없거나 빈 글이면 nullptr 입니다. */
        const ParsedEnumeratorInfo* findEnumerator( string_view enumeratorText ) const;
    };

    /**
     * @brief 입력 헤더 하나에서 모은 것입니다. `.gen.cpp` / `.gen.meta.cpp` 한 벌이 이것 하나에서 나옵니다.
     * @details 번역 단위 하나가 헤더 여럿을 담을 수 있으므로(한 TU 로 묶어 파싱) 결과는 헤더 단위로 나눠 둡니다.
     */
    struct ParsedHeader
    {
        vector<ParsedTypeInfo> _listType;
        vector<ParsedEnumInfo> _listEnum;
        /** @brief 이 헤더에서 리플렉션 오류가 났습니다. 산출물을 쓰지 않습니다(같은 TU 의 다른 헤더는 계속 모읍니다). */
        uint8                  _bHasError : 1;
        [[maybe_unused]] uint8 _reserved  : 7;

        ParsedHeader() noexcept;

        /** @brief 로그 위치 `파일:줄` 입니다(`SW_PARSER_LOG_ERROR_AT` 가 싣는다). libclang 없이 만들어 Emit 도 같은 꼴을 쓴다. 커서에서는 `CursorReader::makeSourceSite`. */
        [[nodiscard]] static string makeSourceSite( const string_view path, const uint32 line );
    };
} // namespace sw
