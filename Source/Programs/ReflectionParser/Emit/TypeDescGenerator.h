/**
 * @file TypeDescGenerator.h
 * @brief 타입 서술자(`TypeDesc`) · 칸 표(`PropertyDesc`) · 틱 등록 줄의 생성기입니다. `CodeGenerator` 가 등록 코드 안에서 타입마다 부릅니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"

namespace sw
{
    class LayoutSchemaGenerator;
    struct ParsedPropertyInfo;
    struct ParserSession;
    struct ParsedTypeInfo;

    /** @brief REFLECT 타입 하나의 등록 코드를 냅니다. 받은 참조와 글은 부르는 쪽(`CodeGenerator`)이 갖고 있습니다. */
    class TypeDescGenerator
    {
    public:
        /** @param layoutSchema 계획을 마친(`LayoutSchemaGenerator::makePlan`) 레이아웃 스키마 생성기입니다. 서술자 앞에 그 타입의 스키마를 냅니다. */
        TypeDescGenerator( const LayoutSchemaGenerator& layoutSchema, const ParserSession& session, string_view moduleName );

        /** @brief 이 타입의 칸 가운데 값 형식의 상태 코덱(`needsStateValue`)을 묶는 것이 있으면 true 입니다. 산출물에 `StateIO.h` 를 넣을지 정합니다. */
        bool hasStateValueProperty( const ParsedTypeInfo& typeInfo ) const;

        /** @brief 타입 서술자(`TypeDesc`)와 등록자를 출력합니다. @p typeIndex 는 레이아웃 스키마 계획의 번호입니다. */
        void emitTypeAutoRegister( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo, size_t typeIndex ) const;
        /** @brief 틱 모드 등록 줄(`TickBatchAutoRegister`, 값은 엔진의 `TickBatchOf<타입>` 이 만든다)을 냅니다. 대상은 `ParsedTypeInfo::needsTickRegistration`. */
        void emitTickBatchRegistration( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo ) const;

    private:
        /** @brief @p prop 이 값 형식의 상태 코덱(`StateIO::findStateValue`)을 묶을 칸인지입니다 — 내장 표 줄이 아닌 잎을 가진 NoSave 가 아닌 칸(비트필드 · 접근자 제외). */
        bool needsStateValue( const ParsedPropertyInfo& prop ) const;
        /** @brief 검증 함수 @p name 을 부르는 `ReflectValidateFunction` 람다입니다. const 든 아니든 부를 수 있게 인스턴스를 그 타입으로 돌려 부른다. */
        static string makeValidateLambda( const string& name );
        /** @brief 프로퍼티 서술자 표(`kArrProperty`)와 그 곁 표들 · 값 타입 검사를 출력합니다. */
        void emitPropertyTable( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const;
        /** @brief 칸 하나의 곁 표(메타데이터 · 컨테이너 · 드문 칸)를 출력하고 `kArrProperty` 의 줄 글을 돌려줍니다. 일반 칸과 개발 구성 칸이 같은 줄을 쓴다. */
        string emitPropertyRow( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& prop, uint32 propIndex ) const;
        /** @brief 프로퍼티 메타데이터 표(`kMeta<색인>`)를 출력하고 그 주소 식을 돌려줍니다. 적은 것이 없으면 표 없이 `nullptr` 입니다. 필드 이름 꼴 범위는 @p typeInfo 의 필드를 읽는 함수가 됩니다. */
        string emitPropertyMetadata( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& prop, uint32 propIndex ) const;
        /** @brief 컨테이너 모양 표(`kNested<색인>_<단계>`)를 출력하고 맨 바깥 단계의 주소 식을 돌려줍니다. 컨테이너가 아니면 `nullptr` 입니다. */
        string emitPropertyContainer( CodeEmit& emit, const ParsedPropertyInfo& prop, uint32 propIndex ) const;
        /** @brief 드문 칸 표(`kBinding<색인>` — 옛 이름 · 접근자 · 알림 · 검증 · 비트필드)를 출력하고 그 주소 식을 돌려줍니다. 하나도 없으면 `nullptr` 입니다. */
        string emitPropertyBinding( CodeEmit& emit, const ParsedPropertyInfo& prop, uint32 propIndex ) const;

    private:
        const LayoutSchemaGenerator& _layoutSchema;
        const ParserSession&         _session;
        string_view                  _moduleName;
    };
} // namespace sw
