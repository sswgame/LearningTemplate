/**
 * @file LayoutSchemaGenerator.h
 * @brief 레이아웃 스키마 생성기입니다. `REFLECT` 타입마다 서술자 표(`::sw::LayoutFieldDesc`)와 정규 문자열 · 의존 목록을 냅니다.
 * @details 런타임은 `Engine/Serialization/Layout/LayoutSerializer.h` 입니다.
 *          쓰기 · 읽기 · 비교 본문은 내지 않는다 — 런타임 해석기 하나가 표로 한다(언리얼 `FRepLayout` 자리).
 *
 *          - 사용자는 스키마를 선언하지 않습니다. 필드 타입이 인코딩 표 안이면 스키마를 만들고, 아니면 이유를 등록합니다(오류가 아닙니다).
 *          - 범위 · 길이는 기존 `PROPERTY` 키 `Min` · `Max` 와 `Step` · `MaxCount` 에서 읽습니다. `Min` · `Max` 는 앞선 필드 이름도 받습니다.
 *          - 키를 잘못 적은 것은 헤더 경로 · 줄 · 필드와 함께 생성 오류로 멈춥니다. 범위 필드가 뒤에 있음, float32 로 정확히 나타낼 수 없는
 *            정수 경계, 실수 필드를 범위로 쓰는 정수 필드, 찾지 못한 범위 이름, 숫자가 아닌 필드의 `Min` · `Max`, 맞지 않는 `Step` · `MaxCount` 입니다.
 *          - 같은 헤더의 중첩 타입은 공개 필드뿐이면 부모 표 안에 펼칩니다(`Inline` 칸). 바깥 필드 이름 범위는 이때만 풀립니다.
 *            펼칠 수 없으면 그 타입의 스키마를 실행 시간에 찾아 부릅니다(`Dependency` 칸).
 *          - 복제 스키마: `PROPERTY( Replicated )` 칸이 있는 타입은 그 칸만 든 두 번째 표와 정규 문자열(`R=` 로 시작)을 내고 `LayoutSchema::_pReplicatedSchema` 에 겁니다
 *            (런타임 `ReplicatedLayout`). 타입 전체가 적격이 아니어도 낸다. `Replicated` 칸의 형식이 인코딩 표 밖이거나, 범위 이름이 앞선 `Replicated` 칸이
 *            아니면 생성 오류다 — 전체 스키마의 "이유 등록" 과 달리 `Replicated` 는 명시한 요청이다.
 */
#pragma once
#include "Core/CoreMinimal.h"
#include "Core/String/StringBuilder.h"

namespace sw
{
    class CodeEmit;
    struct ParsedHeader;
    struct ParsedLayoutEnum;
    struct ParsedPropertyInfo;
    struct ParsedTypeInfo;

    /** @brief 범위 한쪽 끝입니다. 숫자면 `_value` 와 적힌 글이고, 필드 이름이면 그 필드가 사는 범위 깊이 · 타입 · 이름입니다. */
    struct LayoutSchemaBound
    {
        string  _text;      ///< 적힌 글입니다(숫자면 C++ 리터럴로 그대로 낸다)
        string  _ownerFqn;  ///< 필드 이름이면 그 필드를 가진 타입입니다
        string  _fieldName; ///< 필드 이름이면 그 C++ 멤버 이름입니다
        float64 _value;
        uint32  _scopeDepth; ///< 필드 이름이면 그 범위 깊이입니다(0 이 최상위 타입)
        uint8   _bPresent;
        uint8   _bLiteral;
        uint8   _bNegate;

        LayoutSchemaBound() noexcept;
    };
} // namespace sw

namespace sw
{
    /** @brief 값 하나를 쓰는 자리입니다. 서술자 칸의 오프셋 · 값 타입 식 · 원소마다의 범위를 담습니다. */
    struct LayoutSchemaSite
    {
        const ParsedPropertyInfo* _pProp;
        string                    _ownerFqn;   ///< 이 값을 멤버로 가진 타입입니다(비트필드 접근 함수가 씁니다). 원소면 비어 있습니다
        string                    _offsetExpr; ///< 바로 위 묶음 기준 오프셋 식입니다(`offsetof( ::sw::Foo, _x )`, 원소는 `0`)
        string                    _typeExpr;   ///< 값의 C++ 타입 식입니다(`decltype( ::sw::Foo::_x )`, 원소는 `::sw::LayoutElementType< … >`)
        vector<LayoutSchemaBound> _listMin;    ///< 하나면 모든 원소에, 수학 타입 원소 수만큼이면 원소마다 씁니다
        vector<LayoutSchemaBound> _listMax;
        uint8                     _bBitField;
    };
} // namespace sw

namespace sw
{
    /** @brief 서술자 칸 하나입니다. 자식이 있으면 표를 펼 때 그 첫 칸 번호(묶음이면 개수도)를 `_call` 뒤에 붙입니다. */
    struct LayoutSchemaNode
    {
        /** @brief 자식 번호를 붙이는 꼴입니다. */
        enum class ChildArgs : uint8
        {
            None,    ///< 자식이 없습니다
            Element, ///< 원소 한 칸입니다(`, first`)
            Group,   ///< 이어진 칸들입니다(`, first, count`)
        };

        string                   _call; ///< 닫는 괄호 없는 `::sw::LayoutFieldDesc::make…( …` 글입니다
        vector<LayoutSchemaNode> _listChild;
        ChildArgs                _childArgs;

        LayoutSchemaNode() noexcept;
        LayoutSchemaNode( string call, ChildArgs childArgs ) noexcept;
    };
} // namespace sw

namespace sw
{
    /** @brief 범위 이름을 찾는 범위 하나입니다. 타입과 볼 수 있는 필드 수(앞선 필드만)를 담습니다. 범위 깊이는 목록의 자리입니다. */
    struct LayoutSchemaScopeFrame
    {
        const ParsedTypeInfo* _pType;
        size_t                _limit;
    };
} // namespace sw

namespace sw
{
    /** @brief 칸 묶음 하나(전체 스키마 또는 복제 스키마)의 표 재료입니다. 만드는 동안은 `LayoutSchemaEmitState` 가, 계획 뒤에는 `LayoutSchemaGenerator` 가 든다. */
    struct LayoutSchemaTables
    {
        vector<LayoutSchemaNode>        _listRootNode;   ///< 최상위 필드 칸입니다
        vector<const ParsedLayoutEnum*> _listEnum;       ///< 열거자 값 표를 낼 열거형입니다(플래그가 아닌 것)
        vector<pair<string, string>>    _listDependency; ///< (필드 이름, FQN). 실행 시간에 찾는 스키마입니다. 기반이 있으면 0 번입니다
    };

    /** @brief 정규 문자열을 짓는 버퍼입니다. 필드마다 임시 글을 만들지 않고 한 버퍼에 이어 붙인 뒤 끝에 한 번만 `string` 으로 옮깁니다. */
    using LayoutCanonicalBuilder = StringBuilder<constant::buffer::kMax1024>;

    /**
     * @brief 최상위 타입 하나의 스키마를 만드는 동안의 상태입니다. 서술자 칸(`LayoutSchemaNode`)과 진단을 소유합니다.
     * @details 범위 풀기(`LayoutSchemaBoundResolver`)와 값 칸 방출(`emitProperties`, 정의는 `LayoutSchemaEmitState.cpp`)이 함께 씁니다.
     */
    struct LayoutSchemaEmitState
    {
        const ParsedHeader*            _pHeader;
        const string*                  _pSourcePath;
        const ParsedTypeInfo*          _pRoot;
        LayoutSchemaTables             _tables;
        vector<LayoutSchemaScopeFrame> _listScope;
        vector<string>                 _listInlineFqn;   ///< 지금 펼치는 중첩 타입들입니다(순환을 막습니다)
        vector<string>                 _listResolvedFqn; ///< 펼치며 바깥 범위 이름을 푼 중첩 타입입니다
        string                         _reason;
        string                         _unresolvedName;
        string                         _unresolvedMember;
        uint32                         _unresolvedLine;
        uint8                          _bError;

        LayoutSchemaEmitState( const ParsedHeader& header, const string& sourcePath, const ParsedTypeInfo& root );

        /**
         * @brief 타입의 프로퍼티를 선언 순서로 서술자 칸(`::sw::LayoutFieldDesc`)과 정규 문자열에 냅니다. 앞선 필드만 범위 이름으로 볼 수 있고, 펼친 중첩 타입이면 범위 깊이가 하나 늡니다.
         * @details 값의 종류(`LayoutValueKind`)마다 갈립니다. 표 · 등록 줄은 `LayoutSchemaGenerator` 가 짭니다.
         */
        void emitProperties( const ParsedTypeInfo& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaNode>& outListNode );
        void reportError( const ParsedPropertyInfo& prop, string_view message );
        /** @brief 첫 이유만 남깁니다. 타입이 적격이 아닌 까닭은 하나면 충분합니다. 오류와 달리 생성은 계속됩니다. */
        void markIneligible( const ParsedPropertyInfo& prop, string_view reason );
        /** @brief 의존을 더하고(같은 타입은 한 번) 그 번호를 돌려줍니다. 런타임 스키마의 의존 표 차례와 같습니다. */
        uint32 addDependency( const string& fieldName, const string& fqn );
        void   addEnum( const ParsedLayoutEnum& enumInfo );

        /** @brief 플래그가 아닌 열거형의 등록 값 표 이름입니다(`static constexpr int64 …[]`). */
        static string makeEnumValueTableName( const ParsedLayoutEnum& enumInfo );
    };
} // namespace sw

namespace sw
{
    /** @brief 헤더 하나의 타입마다 스키마를 계획하고 그 표를 냅니다. 계획(`makePlan`)을 먼저 부릅니다. */
    class LayoutSchemaGenerator
    {
    public:
        LayoutSchemaGenerator( const ParsedHeader& header, const string& sourceFilePath );

        /** @brief 타입마다 적격 판정 · 서술자 칸을 만듭니다. 생성 오류가 있으면 모두 알리고 false 입니다. */
        [[nodiscard]] bool makePlan();

        /** @brief 타입 서술자 함수(`Registrar<T>::getDesc`) 안, 서술자 앞에 필드 표와 스키마(`s_layoutSchema`)을 씁니다. 읽기 검사는 앞서 낸 `kReadValidate` 다(타입이 `ReadValidate` 를 적었을 때). */
        void emitRegistration( CodeEmit& emit, size_t typeIndex ) const;
        /** @brief `<FQN> | <정규 문자열 또는 이유>` 한 줄(끝 줄바꿈 없음)입니다. 스탬프의 `schema` 줄로 적히고 `LayoutSchemas.gen.txt` 가 그 줄을 모읍니다. */
        [[nodiscard]] string makeSchemaLine( size_t typeIndex ) const;
        /** @brief `--dump` 의 한 줄입니다. */
        string makeDumpLine( size_t typeIndex ) const;

    private:
        struct TypePlan
        {
            string                 _canonical;
            string                 _reason;
            LayoutSchemaTables     _full;
            string                 _replicatedCanonical; ///< 복제 스키마의 정규 문자열입니다. 비면 `Replicated` 칸이 없습니다
            LayoutSchemaTables     _replicated;
            string                 _unresolvedName; ///< 자기 타입에서 찾지 못한 범위 이름입니다(바깥 타입이 펼치며 풀어야 합니다)
            string                 _unresolvedMember;
            uint32                 _unresolvedLine;
            uint8                  _bEligible         : 1;
            uint8                  _bResolvedByParent : 1; ///< 같은 헤더의 부모가 펼치며 바깥 범위 이름을 풀었습니다
            uint8                  _bHasBase          : 1;
            [[maybe_unused]] uint8 _reserved          : 5;

            TypePlan() noexcept;
        };

        /** @brief @p type 의 `Replicated` 칸만으로 복제 스키마를 계획합니다. 생성 오류가 있으면 알리고 false 입니다. */
        [[nodiscard]] bool planReplicated( const ParsedTypeInfo& type, TypePlan& outPlan ) const;

    private:
        const ParsedHeader& _header;
        string              _sourceFilePath;
        vector<TypePlan>    _listPlan;
    };

    namespace layoutschema
    {
        /** @brief 대상마다 정규 문자열을 모아 두는 진단 파일 이름입니다. 빌드는 읽지 않습니다. */
        inline constexpr const utf8* kSchemaListFile = "LayoutSchemas.gen.txt";
    } // namespace layoutschema
} // namespace sw
