/**
 * @file LayoutSchemaGenerator.h
 * @brief 레이아웃 스키마 생성기입니다. `REFLECT` 타입마다 서술자 표(`::sw::LayoutFieldDesc`)와 정규 문자열 · 의존 목록을 냅니다.
 * @details 런타임은 `Engine/Data/Serialization/Layout/LayoutSerializer.h` 입니다.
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

    /** @brief 정규 문자열을 짓는 버퍼입니다. 필드마다 임시 글을 만들지 않고 한 버퍼에 이어 붙인 뒤 끝에 한 번만 `string` 으로 옮깁니다. */
    using LayoutCanonicalBuilder = StringBuilder<constant::buffer::kMax1024>;

    /** @brief 헤더 하나의 타입마다 스키마를 계획하고 그 표를 냅니다. 계획(`makePlan`)을 먼저 부릅니다. */
    class LayoutSchemaGenerator
    {
    public:
        /** @brief 칸 묶음 하나(전체 스키마 또는 복제 스키마)의 표 재료입니다. 만드는 동안은 `LayoutSchemaEmitState` 가, 계획 뒤에는 `LayoutSchemaGenerator` 가 든다. */
        struct Tables
        {
            /** @brief 서술자 칸 하나입니다. 자식이 있으면 표를 펼 때 그 첫 칸 번호(묶음이면 개수도)를 `_call` 뒤에 붙입니다. */
            struct Node
            {
                /** @brief 자식 번호를 붙이는 꼴입니다. */
                enum class ChildArgs : uint8
                {
                    None,    ///< 자식이 없습니다
                    Element, ///< 원소 한 칸입니다(`, first`)
                    Group,   ///< 이어진 칸들입니다(`, first, count`)
                };

                string       _call; ///< 닫는 괄호 없는 `::sw::LayoutFieldDesc::make…( …` 글입니다
                vector<Node> _listChild;
                ChildArgs    _childArgs;

                Node() noexcept;
                Node( string call, ChildArgs childArgs ) noexcept;
            };

            vector<Node>                    _listRootNode;   ///< 최상위 필드 칸입니다
            vector<const ParsedLayoutEnum*> _listEnum;       ///< 열거자 값 표를 낼 열거형입니다(플래그가 아닌 것)
            vector<pair<string, string>>    _listDependency; ///< (필드 이름, 정규 이름). 실행 시간에 찾는 스키마입니다. 기반이 있으면 0 번입니다
        };

        LayoutSchemaGenerator( const ParsedHeader& header, string sourceFilePath );

        /** @brief 타입마다 적격 판정 · 서술자 칸을 만듭니다. 생성 오류가 있으면 모두 알리고 false 입니다. */
        [[nodiscard]] bool makePlan();

        /** @brief 타입 서술자 함수(`DescProvider<T>::getDesc`) 안, 서술자 앞에 필드 표와 스키마(`s_layoutSchema`)을 씁니다. 읽기 검사는 앞서 낸 `kReadValidate` 다(타입이 `ReadValidate` 를 적었을 때). */
        void emitRegistration( CodeEmit& emit, size_t typeIndex ) const;
        /** @brief `<정규 이름> | <정규 문자열 또는 이유>` 한 줄(끝 줄바꿈 없음)입니다. 스탬프의 `schema` 줄로 적히고 `LayoutSchemas.gen.txt` 가 그 줄을 모읍니다. */
        [[nodiscard]] string makeSchemaLine( size_t typeIndex ) const;
        /** @brief `--dump` 의 한 줄입니다. */
        string makeDumpLine( size_t typeIndex ) const;

    private:
        struct TypePlan
        {
            string                 _canonical;
            string                 _reason;
            Tables                 _full;
            string                 _replicatedCanonical; ///< 복제 스키마의 정규 문자열입니다. 비면 `Replicated` 칸이 없습니다
            Tables                 _replicated;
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
