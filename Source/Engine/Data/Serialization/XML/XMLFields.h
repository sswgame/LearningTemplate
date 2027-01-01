/**
 * @file XMLFields.h
 * @brief XML 원소 하나의 속성을 리플렉션 구조체 하나로 읽고 쓰는 창구입니다(`readProperties` · `writeProperties`). 엔진 · 게임 데이터가 모두 이 길로 칸을 읽는다.
 * @details 원소마다 받는 칸 · 필수 · 범위 · 기본값은 그 구조체의 `PROPERTY` 가 정본이다 — 읽는 코드가 속성 이름을 손으로 늘어놓지 않는다.
 *          로더는 이 창구로만 값을 읽는다. 원소의 값을 손으로 읽는 것(`XMLNode` 의 속성 읽기 · `XMLReadUtil`)은 문서를 가공하는 코드(에디터 편집 · 쿠커 · 직렬화 몸통)의 몫이다(`docs/agents/AssetLoading.md`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    struct NamedText;
    struct PropertyInfo;
    struct TypeInfo;
    struct float3;
    class ValidationContext;
    class XMLNode;
    struct XMLSourceText;

    /**
     * @struct PropertyReadResult
     * @brief 스키마 읽기(`XMLFields::readProperties` · `JSONFields::readProperties` 와 그 감싼 판)가 새로 만든 값과 오류 여부입니다. 받는 쪽은 `auto [def, bValid] = …` 로 받는다.
     *        람다가 잡을 값은 구조적 바인딩으로 받지 않는다(바인딩 잡기는 C++20, clang `-Wc++20-extensions`). 결과를 이름 있는 변수로 받고 `_value` · `_bValid` 를 읽는다.
     * @details 새로 읽기는 값을 돌려주므로 미리 채운 인스턴스 위에 부르는 모양을 쓸 수 없다. 지금 값을 지켜야 하면 `overlayProperties` 다
     *          (유니티 `JsonUtility.FromJson` 이 새 객체를, `FromJsonOverwrite` 가 덮어쓰기를 맡는 나눔과 같다. 언리얼 `FJsonObjectConverter` 는 둘을 가르지 않아 지금 값이 남는다).
     *          오류가 있어도 읽을 수 있는 칸은 채운다.
     */
    template <typename TDef>
    struct PropertyReadResult
    {
        TDef _value;
        bool _bValid = false;
    };

    /**
     * @class PropertyWrittenSet
     * @brief 칸 읽기(`XMLFields::readProperties( …, outWritten )`)가 파일에 적힌 칸을 적어 주는 표입니다. 적었는지를 읽는 쪽이 원소에서 엿보지 않는다.
     * @details 파일 형식의 칸은 `optional<T>` 로 둔다. 이 표는 실행 형식을 그대로 파일 형식으로 쓰는 곳(종류에 따라 필수인 칸 · 적어야만 켜지는 칸)이 쓴다.
     */
    class SW_API PropertyWrittenSet
    {
    public:
        /** @brief 칸 @p field(@p def 의 멤버)를 파일이 적었으면 true 입니다. @p def 는 그 읽기가 돌려준 값이다(다른 형식이면 단언). */
        template <typename TDef, typename TField>
        [[nodiscard]] bool isWritten( const TDef& def, const TField& field ) const
        {
            return isWritten( &def, *TDef::StaticType(), &field );
        }

    private:
        friend struct XMLFields;
        [[nodiscard]] bool isWritten( const void* pInstance, const TypeInfo& typeInfo, const void* pField ) const;

    private:
        vector<uint8> _listWritten{}; ///< 형식의 칸 차례(`TypeInfo::getProperties`)마다 적었으면 1
    };

    /**
     * @struct XMLFields
     * @brief 리플렉션 스키마로 원소 속성을 읽고 쓰는 함수 묶음입니다.
     */
    struct SW_API XMLFields
    {
        /** @brief 속성 이름을 다른 읽기가 맡는지 답하는 함수입니다(`XMLNode::AcceptNameFunction` 과 같은 모양). */
        using AcceptAttributeFunction = bool ( * )( const utf8* pName );
        /**
         * @brief @p name 이 어느 형식의 칸도 아니지만 모든 원소 · 객체가 적을 수 있는 공용 머리 이름이면 true 입니다. 칸 읽기(`readProperties` · `JSONFields`)가 모르는 이름으로 보지 않는다.
         * @details 판(`formatVersion`, AssetXMLFormat), 부모(`_base`, DataInheritance), 항목 열쇠(`id`), 판별(`type`, 설정 항목의 형식 고르기)은
         *          형식을 고르거나 펼치는 쪽이 칸 읽기 앞에서 읽는다. 형식마다 칸을 더하면 같은 이름을 형식 수만큼 적게 된다. 칸이 같은 이름이면 칸이 먼저다.
         */
        [[nodiscard]] static bool isCommonHeaderName( string_view name );
        /** @brief @p pName 이 @p typeInfo 의 칸 이름(`getAttributeName`)이면 true 입니다. */
        [[nodiscard]] static bool isFieldName( const TypeInfo& typeInfo, const utf8* pName );
        /** @brief `isFieldName` 의 타입 지정 버전입니다. 한 원소를 두 스키마로 읽을 때 서로의 칸을 넘기는 `AcceptAttributeFunction`(`&XMLFields::isFieldName<TDef>`)으로 쓴다. */
        template <typename TDef>
        [[nodiscard]] static bool isFieldName( const utf8* pName )
        {
            return isFieldName( *TDef::StaticType(), pName );
        }
        /**
         * @brief 칸 읽기의 `pfnOtherChild` 로 넘기는 답입니다 — 부르는 쪽이 같은 원소의 자식을 모두 이어 읽고, 모르는 이름도 그쪽(원소 표 · `XMLNode::reportUnknownChildren`)이 오류로 알립니다.
         * @details 이어 읽는 쪽이 이름 하나만 집고(`findChild`) 나머지를 알리지 않으면 이것 대신 그 이름만 받는 함수를 넘긴다. 아니면 오타 난 자식이 조용히 버려진다.
         */
        [[nodiscard]] static bool isChildReadByCaller( const utf8* ) { return true; }
        /** @brief 칸 @p prop 의 속성 이름입니다(`readProperties` 의 이름 규칙 — 직접 적은 `Name` 은 그대로, C++ 이름은 앞의 `_` · 불리언 `b` 를 뗀다). */
        static string getAttributeName( const PropertyInfo& prop );
        /**
         * @brief 리플렉션 칸 @p field(@p def 의 멤버)의 속성 이름입니다. 오류 글에 칸 이름을 적을 때 글자로 다시 적지 않으려고 쓴다.
         * @details 칸을 적었는지는 여기서 묻지 않는다. 필수면 `PROPERTY( Required )`, 적었는지가 뜻을 가르면 `optional<T>` 칸이다.
         *          @p field 가 @p def 의 PROPERTY 가 아니면 단언이 멈춘다(배포 구성은 빈 글).
         */
        template <typename TDef, typename TField>
        [[nodiscard]] static string getFieldAttributeName( const TDef& def, const TField& field )
        {
            return getFieldAttributeName( &def, *TDef::StaticType(), &field );
        }
        /** @brief `getFieldAttributeName` 의 몸통입니다. */
        [[nodiscard]] static string getFieldAttributeName( const void* pInstance, const TypeInfo& typeInfo, const void* pField );
        /**
         * @brief 읽은 값 없이 멤버 포인터(`&TDef::_field`)로 받는 판입니다. 문서를 고치는 편집 모델이 속성 이름을 글자로 다시 적지 않으려고 쓴다.
         * @details 부를 때마다 기본값 하나를 만든다. 정적 상수로 받지 않는다(정적 초기화 때는 타입이 아직 등록되지 않았다).
         */
        template <typename TDef, typename TField>
        [[nodiscard]] static string getFieldAttributeName( TField TDef::* pMember )
        {
            const TDef def{};
            return getFieldAttributeName( def, def.*pMember );
        }
        /** @brief 표의 함수 칸에 담는 판입니다(`&XMLFields::getMemberAttributeName<&TDef::_field>`). */
        template <auto Member>
        [[nodiscard]] static string getMemberAttributeName()
        {
            return getFieldAttributeName( Member );
        }
        /**
         * @brief 원소 @p node 에 칸 @p field(@p def 의 멤버)를 적은 글입니다. 적지 않았으면 nullptr 입니다.
         * @details 문서를 고쳐 쓰는 가공 코드(에디터 편집 · 상속 펼치기)가 속성 이름을 글자로 다시 적지 않으려고 쓴다(칸 이름을 바꾸면 따라온다).
         *          로더는 쓰지 않는다 — 적었는지는 `optional<T>` 칸이나 적힌 칸 표(`PropertyWrittenSet`)로 묻는다(린트 `code-patterns` 의 로더 손 읽기 판정).
         */
        template <typename TDef, typename TField>
        [[nodiscard]] static const utf8* findFieldText( const XMLNode& node, const TDef& def, const TField& field )
        {
            return findFieldText( node, &def, *TDef::StaticType(), &field );
        }
        /** @brief `findFieldText` 의 짝입니다 — 칸 @p field(@p def 의 멤버) 이름의 속성에 @p text 를 씁니다. 적을지 · 글 꼴을 쓰는 쪽이 정하는 칸이 쓴다(나머지는 `writeProperties`). */
        template <typename TDef, typename TField>
        static void writeFieldText( const XMLNode& node, const TDef& def, const TField& field, string_view text )
        {
            writeFieldText( node, &def, *TDef::StaticType(), &field, text );
        }
        /**
         * @brief 칸 @p field(@p def 의 멤버) 이름의 첫 자식 원소입니다. 없으면 무효 노드입니다.
         * @details 문서를 고쳐 쓰는 가공 코드(에디터의 머티리얼 견본 편집)가 자식 원소 칸의 원소 이름을 글자로 다시 적지 않으려고 쓴다. 로더는 쓰지 않는다(자식 원소는 칸 읽기가 읽는다).
         *          노드 형식을 인자로 받는 것은 이 헤더가 `XMLNode` 를 앞선 선언만 알아서다(값 반환은 완전한 형식이 필요하다).
         */
        template <typename TNode, typename TDef, typename TField>
        [[nodiscard]] static TNode findFieldChild( const TNode& node, const TDef& def, const TField& field )
        {
            return findFieldChild( node, &def, *TDef::StaticType(), &field );
        }
        /** @brief `findFieldChild` 의 짝입니다 — 칸 @p field(@p def 의 멤버) 이름의 자식 원소를 @p node 끝에 더합니다. */
        template <typename TNode, typename TDef, typename TField>
        static TNode appendFieldChild( const TNode& node, const TDef& def, const TField& field )
        {
            return appendFieldChild( node, &def, *TDef::StaticType(), &field );
        }
        /**
         * @brief 원소 @p node 의 속성을 리플렉션 Def(@p pInstance, @p typeInfo) 하나로 엄격하게 읽습니다 — 스키마(필드 표)가 기본값과 필수를 선언하고 이 함수가 로드 시점에 검증합니다.
         * @details 속성 이름은 PROPERTY 이름에서 앞의 `_` 를 뗀 것이고, 불리언은 `b` 도 떼고 첫 글자를 소문자로 쓴다(`_bShootOnSight` → `shootOnSight`, `_runningCost` → `runningCost`).
         *          적지 않은 칸은 형식의 기본값(@p pDefaults, 타입 지정 버전은 `TDef{}`)으로 되돌린다. 미리 채운 값이나 앞서 읽은 값 위에 읽어도 옛 값이 남지 않는다
         *          (언리얼 CDO · 유니티 필드 초기값과 같은 뜻, XMLSerializer · JSONSerializer 의 `applyPropertyDefault` 와 같은 규칙). 표시 없는 컨테이너 칸은 되돌리지 않는다.
         *          적지 않은 칸이 지금 값을 지켜야 하면(물려받기 · 부르는 쪽이 정한 기본값) `overlayProperties` 다.
         *          목록 칸은 속성 하나에 낱말을 잇는다: 벡터 원소는 성분 수만큼이 하나고(`0,0 1,0`), 고정 배열은 칸 수가 맞아야 한다.
         *          칸이 하나뿐인 구조체 값(`TagContainer` · `LedgerAssetID`)은 그 칸의 글로 읽는다(`Required` 면 빈 글은 오류).`PROPERTY( Required )` 칸이 빠지면 오류다. 모르는 속성 · 읽지 못한 값 · `Min`/`Max` 밖 값도 이름과 함께 오류다.
         *          읽는 코드가 리터럴로 기본값을 채우거나 범위를 조용히 자르지 않게 하는 창구다(언리얼 DataTable 행 구조체 · Godot Resource 의 export 칸 자리).
         *          칸이 둘 이상인 구조체와 그 목록 · optional 은 자식 원소다(구조체 하나 `<source …/>`, 감싼 목록 `<nodes><node …/></nodes>` — 줄 이름은 `ItemElement`). 감싸지 않고 부모 아래 되풀이하는 목록은 `PROPERTY( XMLForm = Repeated )`,
         *          글 · 수 목록이나 칸이 하나인 구조체를 원소로 적는 것은 `PROPERTY( ChildElement )` 다. 그 칸 하나가 이름 없는 되풀이 목록이면(`ItemStackList`) 구조체를 든 칸의 이름이 줄 이름이고, 감싼 원소 없이
         *          부모 아래 되풀이한다(`PROPERTY( Name = "In" ) ItemStackList _inputs` → `<In …/><In …/>`).
         *          줄이 구조체면 이 규칙으로 다시 읽고, 아니면 줄의 글 하나가 원소다. 칸이 하나뿐인 구조체 줄은 글로도 적는다(`<Frame>0.1,0.2</Frame>`). 모르는 자식 · 두 번 적은 감싼 원소는 오류고, 빈 단일 원소는 안 적은 것이다.
         *          공용 머리(`isCommonHeaderName`)도 받는다. 오류 없이 읽은 구조체에는 읽은 뒤 처리(`SW_SERIALIZE_POST_READ`)를 부른다.
         *          원소의 본문 글은 `PROPERTY( XMLForm = Text )` 칸이 받는다(`<layer name="cost">1 2 3</layer>` — 목록이면 속성 글 목록과 같은 구분자, 빈 본문은 안 적은 것).
         *          이름의 종류를 데이터가 정하는 원소(능력치 표 · 노드 매개변수)는 `ExtraAttributeList` 칸이 나머지 이름을 모두 받는다(원소의 첫 칸이 이름, 둘째 칸이 값).
         *          @p pfnOtherSchema 는 한 원소를 함께 읽는 다른 스키마의 이름을 답한다(그 이름은 열린 이름 목록에도 들지 않는다).
         *          자식 원소는 칸이 없는 형식도 본다: 자식 원소 칸이 아니고 @p pfnOtherChild 도 받지 않는 이름은 오류(`Xml.UnknownElement`)다. 부르는 쪽이 자식을 이어 읽는 호출만 그것을 밝힌다(`isChildReadByCaller`).
         *          @p pfnOtherSchema 는 속성 이름만 답한다 — 자식에도 쓰면 속성 칸을 자식 원소로 적은 오타(`<stiffness>`)가 통과한다.
         *          목록 원소의 열쇠 칸(`PROPERTY( InheritKey )`) 값이 앞줄과 같은 줄은 오류(`XMLFields.RepeatedKey`)다.
         *          오류(id 와 글)는 @p context 에 적는다. 로그는 읽기를 끝낸 자리의 `report` 다(글 머리의 출처 이름도 report 가 붙인다).
         * @return 오류가 하나도 없으면 true 입니다. 오류가 있어도 읽을 수 있는 칸은 채웁니다.
         */
        [[nodiscard]] static bool readProperties( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, ValidationContext& context,
                                                  AcceptAttributeFunction pfnOtherSchema = nullptr, AcceptAttributeFunction pfnOtherChild = nullptr );
        /**
         * @brief `readProperties` 의 타입 지정 버전입니다. 새 `TDef{}` 에 읽어 돌려준다(`auto [def, bValid] = XMLFields::readProperties<TDef>( node, context )`).
         * @details 출력 인자를 받지 않으므로 값을 먼저 넣고 부르는 모양이 없다. 새 인스턴스라 적지 않은 칸은 이미 기본값이어서 되돌리기를 건너뛴다.
         */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readProperties( const XMLNode& node, ValidationContext& context, AcceptAttributeFunction pfnOtherSchema = nullptr, AcceptAttributeFunction pfnOtherChild = nullptr )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readAttributes( node, &result._value, nullptr, *TDef::StaticType(), context, pfnOtherSchema, nullptr, pfnOtherChild );
            return result;
        }
        /** @brief `readProperties<TDef>` 와 같되 파일에 적힌 칸을 @p outWritten 에 적습니다(`PropertyWrittenSet`). 적었는지가 뜻인 판정이 원소를 다시 보지 않는다. */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readProperties( const XMLNode& node, ValidationContext& context, PropertyWrittenSet& outWritten, AcceptAttributeFunction pfnOtherSchema = nullptr,
                                                                      AcceptAttributeFunction pfnOtherChild = nullptr )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readAttributes( node, &result._value, nullptr, *TDef::StaticType(), context, pfnOtherSchema, &outWritten, pfnOtherChild );
            return result;
        }
        /**
         * @brief 열린 이름 목록 @p listEntry(`ExtraAttributeList` 가 받은 이름 · 글)를 구조체 @p TDef 의 칸으로 읽습니다. 규칙은 원소 하나의 속성 읽기(`readProperties`)와 같다.
         * @details 종류 키가 줄의 형식을 고르는 목록(부하 시나리오 단계)이 머리 칸과 열린 이름을 한 번에 읽은 뒤, 고른 형식으로 나머지를 읽는다.
         *          @p elementName 은 오류 글의 원소 이름이다.
         */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readNamedValues( string_view elementName, const vector<NamedText>& listEntry, ValidationContext& context )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readNamedTexts( elementName, listEntry, &result._value, *TDef::StaticType(), context );
            return result;
        }
        /**
         * @brief 글 @p text 를 값 하나로 읽습니다(칸 읽기와 같은 글 코덱 — 수 · 불리언 · 쉼표나 공백으로 가른 세 수 · 이름). 실패하면 @p outValue 는 그대로입니다.
         * @details 종류를 등록 표가 실행 중에 정하는 인자(알림 처리기 인자)가 열린 이름 목록(`ExtraAttributeList`)의 글을 그 종류로 읽는다. 구조체로 적을 수 있으면 `readNamedValues` 다.
         *          이름은 비었거나 빈 이름의 철자(`none`)면 읽지 못한 값이다.
         */
        [[nodiscard]] static bool readValueText( string_view text, float32& outValue );
        [[nodiscard]] static bool readValueText( string_view text, bool& outValue );
        [[nodiscard]] static bool readValueText( string_view text, float3& outValue );
        [[nodiscard]] static bool readValueText( string_view text, hashed_string& outValue );
        /** @brief `readProperties<TDef>` 와 같되 칸 오류를 원문 @p source 의 @p node 줄에서 난 오류로 @p context 에 적습니다(표 읽기가 함께 쓴다). */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readProperties( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, AcceptAttributeFunction pfnOtherChild = nullptr )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readSourceProperties( node, &result._value, *TDef::StaticType(), source, context, pfnOtherChild );
            return result;
        }
        /**
         * @brief `readProperties` 와 같되 적지 않은 칸은 @p pInstance 의 지금 값을 그대로 둡니다.
         * @details 지금 값이 계약인 곳만 쓴다: 부모 · 기본 항목에서 물려받은 값 위에 읽기(카메라 블렌드 · 상호작용 단계), 부르는 쪽이 데이터로 정한 기본값(구간 · 스폰 자리),
         *          적은 칸을 가르려고 두 벌에 읽기(머티리얼 렌더 상태). 새 값을 읽는 곳은 `readProperties` 다.
         */
        [[nodiscard]] static bool overlayProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context,
                                                     AcceptAttributeFunction pfnOtherSchema = nullptr, AcceptAttributeFunction pfnOtherChild = nullptr );
        /** @brief `overlayProperties` 의 타입 지정 버전입니다. */
        template <typename TDef>
        [[nodiscard]] static bool overlayProperties( const XMLNode& node, TDef& inoutDef, ValidationContext& context, AcceptAttributeFunction pfnOtherSchema = nullptr,
                                                     AcceptAttributeFunction pfnOtherChild = nullptr )
        {
            return overlayProperties( node, &inoutDef, *TDef::StaticType(), context, pfnOtherSchema, pfnOtherChild );
        }
        /** @brief `readPropertiesAndReport` 의 타입 지정 버전입니다. 새 `TDef{}` 에 읽어 돌려준다(`readProperties<TDef>` 와 같은 꼴). */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readPropertiesAndReport( const XMLNode& node, string_view sourceName, AcceptAttributeFunction pfnOtherSchema = nullptr, AcceptAttributeFunction pfnOtherChild = nullptr )
        {
            PropertyReadResult<TDef> result{};
            const TDef               defaults{};
            result._bValid = readPropertiesAndReport( node, &result._value, &defaults, *TDef::StaticType(), sourceName, pfnOtherSchema, pfnOtherChild );
            return result;
        }
        /**
         * @brief `readProperties` 의 짝입니다 — @p pInstance 의 칸을 같은 이름 규칙(앞의 `_` · 불리언 `b` 를 뗀다)의 속성으로 @p node 에 씁니다.
         * @details 필수 칸(`Required`)은 늘 쓰고, 나머지는 @p pDefaults(같은 타입의 기본 인스턴스)와 글이 다를 때만 쓴다 — 손으로 쓴 파일처럼 기본값을 생략한다.
         *          @p pDefaults 가 없으면 모든 칸을 쓴다(`writeEveryField`).
         *          자식 원소 칸은 자식 원소로, 글 · 수 목록 칸은 속성 하나의 글로(`readProperties` 가 읽는 꼴) 쓴다. optional 칸은 값이 있을 때만 쓴다.
         *          열린 이름 목록(`ExtraAttributeList`)은 원소마다 제 이름의 속성으로 쓴다.
         */
        static void writeProperties( const XMLNode& node, const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo );
        /** @brief `writeProperties` 의 타입 지정 버전입니다. 기본값은 `TDef{}` 입니다. */
        template <typename TDef>
        static void writeProperties( const XMLNode& node, const TDef& def )
        {
            const TDef defaults{};
            writeProperties( node, &def, &defaults, *TDef::StaticType() );
        }
        /**
         * @brief 기본값과 같은 칸도 모두 씁니다(@p pDefaults 없는 `writeProperties`).
         * @details 물려받기 형식(머티리얼 부모 펼치기)은 적지 않은 칸이 부모 값을 뜻한다 — 기본값을 생략하면 자식의 기본값이 부모 값으로 바뀐다.
         */
        template <typename TDef>
        static void writeEveryField( const XMLNode& node, const TDef& def )
        {
            writeProperties( node, &def, nullptr, *TDef::StaticType() );
        }
        /**
         * @brief `writeEveryField` 와 같되 자식 원소 칸은 쓰지 않습니다.
         * @details 줄마다 생략할 칸을 주인이 정하는 형식(머티리얼 프로퍼티 줄: 종류가 읽는 범위 · 색 칸만 늘 쓴다)이 자식 원소를 `appendFieldChild` 로 따로 쓴다.
         *          그 밖의 형식은 `writeProperties` · `writeEveryField` 가 자식 원소까지 쓴다.
         */
        template <typename TDef>
        static void writeEveryAttribute( const XMLNode& node, const TDef& def )
        {
            writeProperties( node, &def, nullptr, *TDef::StaticType(), false );
        }

    private:
        friend struct JSONFields; // 열린 이름 목록(`appendExtraAttribute`)을 JSON 키 읽기와 함께 쓴다
        /**
         * @brief `readProperties` · `overlayProperties` 의 몸통입니다. @p pDefaults 가 nullptr 이면 덮어쓰기입니다(공개 입구는 기본값을 빠뜨릴 수 없게 따로 이름을 둔다).
         * @param pOutWritten 있으면 적힌 칸을 적는다(`PropertyWrittenSet`).
         */
        [[nodiscard]] static bool readAttributes( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, ValidationContext& context,
                                                  AcceptAttributeFunction pfnOtherSchema, PropertyWrittenSet* pOutWritten, AcceptAttributeFunction pfnOtherChild = nullptr );
        /** @brief `readNamedValues` 의 몸통입니다 — 이름 · 글 쌍을 원소 하나의 속성으로 읽는다. */
        [[nodiscard]] static bool readNamedTexts( string_view elementName, const vector<NamedText>& listText, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context );
        /** @brief `writeProperties` · `writeEveryAttribute` 의 몸통입니다. @p bElements 가 false 면 자식 원소 칸을 건너뛴다. */
        static void writeProperties( const XMLNode& node, const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, bool bElements );
        /**
         * @brief 선언하지 않은 이름 하나를 열린 이름 목록 칸 @p prop(`ExtraAttributeList`)에 더합니다. 첫 원소를 더할 때 옛 목록을 비웁니다.
         * @return 이름이나 값을 원소 구조체의 첫 두 칸으로 읽지 못하면 false 입니다. 그 원소는 더하지 않습니다.
         */
        [[nodiscard]] static bool appendExtraAttribute( const PropertyInfo& prop, void* pInstance, size_t elementIndex, string_view name, string_view value );
        /** @brief 원문을 아는 `readProperties<TDef>` 의 몸통입니다(템플릿이 `ValidationContext` 정의를 끌지 않게 cpp 에 둔다). */
        [[nodiscard]] static bool readSourceProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, const XMLSourceText& source, ValidationContext& context,
                                                        AcceptAttributeFunction pfnOtherChild );
        /** @brief `findFieldText` 의 몸통입니다. */
        [[nodiscard]] static const utf8* findFieldText( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField );
        /** @brief `writeFieldText` 의 몸통입니다. */
        static void writeFieldText( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField, string_view text );
        /** @brief `findFieldChild` 의 몸통입니다. */
        [[nodiscard]] static XMLNode findFieldChild( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField );
        /** @brief `appendFieldChild` 의 몸통입니다. */
        static XMLNode appendFieldChild( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField );

        /**
         * @brief `readProperties` 를 문맥 하나(출처 이름 @p sourceName)로 돌리고 바로 report 합니다.
         * @details 칸 읽기 하나가 곧 문서 읽기인 입구(설정 원소 하나 · 패치 줄 하나)가 쓴다 — `ValidationContext::validateAndReport` 와 같은 자리다.
         *          다른 판정과 함께 읽는 자리는 문맥을 만들어 `readProperties` 에 넘기고 읽기를 끝낸 자리에서 report 한다.
         */
        [[nodiscard]] static bool readPropertiesAndReport( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                                                           AcceptAttributeFunction pfnOtherSchema, AcceptAttributeFunction pfnOtherChild );
    };
} // namespace sw
