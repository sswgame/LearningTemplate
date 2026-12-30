/**
 * @file CodeGenerator.h
 * @brief 입력 하나에서 모은 타입 · 열거형으로 산출물(.gen.cpp · .gen.meta.cpp · .cpp.gen.inl)의 내용을 만듭니다(글은 모두 C++ 의 CodeEmit · 서식 글로 낸다 — 언리얼 UHT 와 같은 자리).
 * @details 파일에 쓰는 일(내용이 같으면 건너뛰기 · 이름 충돌 검사 · 스탬프)은 `ReflectionPipeline` 이 합니다. 여기는 DTO 를
 *          텍스트로 바꾸기만 하므로 파일 없이 불러 볼 수 있습니다. 등록 코드 · 프로퍼티 서술자 표 · 에디터 메타데이터를 모두 CodeGenerator.cpp 가 만든다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"

namespace sw
{
    class LayoutSchemaGenerator;
    struct ParserSession;
    struct ParsedEnumInfo;
    struct ParsedFunctionInfo;
    struct ParsedHeader;
    struct ParsedPropertyInfo;
    struct ParsedTypeInfo;

    // ------------------------------------------------------------------------------
    // 1) generate — 파싱 메타 → .gen.cpp 텍스트
    // ------------------------------------------------------------------------------
    class CodeGenerator
    {
    public:
        /**
         * @param layoutSchema 계획을 마친(`LayoutSchemaGenerator::makePlan`) 레이아웃 스키마 생성기입니다. 타입마다 스키마 등록과 멤버를 덧붙입니다.
         * @param outputFilePath 등록 코드가 놓일 파일입니다. 열거자 값의 `#line` 뒤에 줄 번호를 이 파일로 되돌립니다.
         * @param moduleName 타입 · 열거형이 오르는 런타임 모듈 이름(`--module`, CMake 가 대상마다 정한다)입니다.
         */
        CodeGenerator( const ParsedHeader& header, const LayoutSchemaGenerator& layoutSchema, string sourceFilePath, string outputFilePath, const ParserSession& session, string moduleName );

        /** @brief 정규 이름을 C++ 식별자로 안전하게 바꿉니다. */
        static string sanitizeIdentifier( string_view fullyQualifiedName );

        /**
         * @brief 내장 표의 TYPE 줄마다 primitive TypeAutoRegister 를 담은 `ReflectBuiltins.gen.cpp` 의 내용입니다(`--emit-builtins-gen` 모드).
         * @param moduleName 내장 타입이 오르는 런타임 모듈 이름(`--module`)입니다.
         */
        static string makeReflectBuiltinsText( string_view moduleName );

        /** @brief .gen.cpp 의 내용을 만듭니다. 리플렉트된 것이 없으면 한 줄짜리 빈 산출물입니다. */
        string makeSourceText() const;

        /**
         * @brief 열거형의 센티널(`Invalid` · `Count`)을 검사하고, 비트 연산자 트레이트를 켤 `ENUM(Flags)` 를 `<기반 타입>\t<정규 이름>` 줄로 더합니다(클래스 안 열거형은 뺀다).
         * @return 없는 센티널이나 기반 정수 타입을 모르는 ENUM(Flags) 가 있으면 false 입니다.
         */
        [[nodiscard]] bool collectFlagEnums( vector<string>& outListFlagEnum ) const;

        /** @brief `collectFlagEnums` 의 줄 하나를 전방 선언과 `sw::EnumUtil::IsBitFlagEnum` 특수화로 냅니다(`FlagOps.gen.h` 우산). */
        static void emitFlagTrait( CodeEmit& emit, string_view flagEnum );

        /**
         * @brief 개발 전용 단위(`<이름>.gen.meta.cpp`)의 내용 — 에디터 메타데이터(표시 · 편집 필드, 슬라이더 범위)의 줄 표와 정적 등록입니다.
         * @details 배포 구성은 이 단위를 짓지 않는다(CMake `sw_add_reflection_step`) — 런타임 메타데이터 구조체의 배치가 구성마다 같다.
         *          언리얼 `WITH_METADATA` 가 같은 칸을 `#if` 로 가르는 자리를 빌드 단위로 가른다. 적은 것이 없으면 한 줄 주석짜리 단위다(산출물 목록은 헤더마다 고정).
         */
        string makeEditorMetadataText() const;

        /**
         * @brief .cpp 입력의 산출물(`<이름>.cpp.gen.inl`)의 내용입니다. 그 .cpp 가 끝에서 include 한다.
         * @details 다른 TU 는 그 형식을 못 보므로 `.gen.cpp` 의 등록 코드와 `.gen.meta.cpp` 의 에디터 메타데이터를 한 파일에 담는다. 에디터 메타데이터는
         *          배포 구성(`SW_SHIPPING`)에서 전처리로 빠진다. 파서가 그 .cpp 를 다시 읽을 때는 전체가 빠진다(`__REFLECT_PARSER__`).
         */
        string makeInlineText() const;

    private:
        // ------------------------------------------------------------------------------
        // 2) emit — Type/Property/Method/Enum 골격
        // ------------------------------------------------------------------------------
        /** @brief 파일 상단 배너·include 를 출력합니다. */
        void emitFileHeader( CodeEmitBuffer& outBuffer ) const;
        /** @brief 등록 코드(필요한 include · `sw::generated` 의 등록기 · StaticType 접근자)를 출력합니다. `.gen.cpp` 와 inl 이 함께 쓴다. */
        void emitRegistrationBody( CodeEmitBuffer& buffer ) const;
        /** @brief 에디터 메타데이터(머리 · 줄 표 · 정적 등록)를 출력합니다. `.gen.meta.cpp` 와 inl 이 함께 쓴다. */
        void emitEditorMetadata( CodeEmitBuffer& buffer ) const;
        /** @brief 이 헤더의 FUNCTION 가운데 타입 핸들 인자(`ParsedParameterInfo::_handleTargetTypeName`)가 있으면 true 입니다. */
        bool hasHandleArgument() const;
        /** @brief @p prop 이 값 형식의 상태 코덱(`StateIO::findStateValue`)을 묶을 칸인지입니다 — 내장 표 줄이 아닌 잎을 가진 NoSave 가 아닌 칸(비트필드 · 접근자 제외). */
        bool needsStateValue( const ParsedPropertyInfo& prop ) const;
        /** @brief 이 헤더의 칸 가운데 `needsStateValue` 인 것이 있으면 true 입니다. */
        bool hasStateValueProperty() const;
        /** @brief 타입 서술자(`TypeDesc`)와 등록자를 출력합니다. */
        void emitTypeAutoRegister( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo, size_t typeIndex ) const;
        /** @brief 프로퍼티 서술자 표(`kArrProperty`)와 그 곁 표들 · 값 타입 검사를 출력합니다. */
        void emitPropertyTable( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const;
        /** @brief 칸 하나의 곁 표(메타데이터 · 컨테이너 · 드문 칸)를 출력하고 `kArrProperty` 의 줄 글을 돌려줍니다. 일반 칸과 개발 구성 칸이 같은 줄을 쓴다. */
        string emitPropertyRow( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& prop, uint32 propIndex ) const;
        /** @brief 프로퍼티 메타데이터 표(`kMeta<색인>`)를 출력하고 그 주소 식을 돌려줍니다. 적은 것이 없으면 표 없이 `nullptr` 입니다. 필드 이름 꼴 범위는 @p typeInfo 의 필드를 읽는 함수가 됩니다. */
        string emitPropertyMetadata( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& prop, uint32 propIndex ) const;
        /** @brief 컨테이너 모양 표(`kContainer<색인>`, 중첩 단계는 `kNested<색인>_<단계>`)를 출력하고 그 주소 식을 돌려줍니다. 컨테이너가 아니면 `nullptr` 입니다. */
        string emitPropertyContainer( CodeEmit& emit, const ParsedPropertyInfo& prop, uint32 propIndex ) const;
        /** @brief 드문 칸 표(`kBinding<색인>` — 옛 이름 · 접근자 · 알림 · 검증 · 비트필드)를 출력하고 그 주소 식을 돌려줍니다. 하나도 없으면 `nullptr` 입니다. */
        string emitPropertyBinding( CodeEmit& emit, const ParsedPropertyInfo& prop, uint32 propIndex ) const;
        /** @brief 타입 하나의 에디터 메타데이터 줄(`EditorMetadataRowTable::Row`)들을 모읍니다. 적은 것이 없으면 비어 있습니다. */
        void collectTypeEditorRows( const ParsedTypeInfo& typeInfo, vector<string>& outListRow ) const;
        /** @brief 이벤트(멀티캐스트 델리게이트 PROPERTY) 목록을 출력합니다. */
        void emitEventList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const;
        /** @brief 메서드 목록을 출력합니다. */
        void emitMethodList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const;
        /** @brief `FUNCTION( TestCallable )` 메서드 표(`kArrDevMethod`)를 `#if !defined( SW_SHIPPING )` 안에 출력합니다. */
        void emitDevMethodList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const;
        /** @brief 메서드 호출용 invoker 람다를 출력합니다. */
        void emitMethodInvoker( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedFunctionInfo& method, const string& callArgs ) const;
        /** @brief 열거형 서술자(`EnumInfoDesc`)와 등록자를 출력합니다. */
        void emitEnumAutoRegister( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const;
        /**
         * @brief 열거자 값(`ENUMERATOR( Data = … )`)의 표 `kArrData` 를 출력합니다. 적지 않은 열거형이면 아무것도 쓰지 않습니다. @p outBuffer 는 파일 처음부터 모은 글이어야 합니다(줄 번호를 센다).
         * @details 값마다 상수 하나로 내고 그 앞에 열거자 줄의 `#line` 을 둔다. 표의 줄로 바로 적으면 틀린 값의 오류가 표를 부르는 줄에 난다.
         */
        void emitEnumDataTable( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const;
        /** @brief 틱 모드 등록 줄(`SW_REGISTER_TICK_TYPE( 타입, 모드 )`)을 냅니다. 대상은 `ParsedTypeInfo::needsTickRegistration`. */
        void emitTickBatchRegistration( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo ) const;

        // ------------------------------------------------------------------------------
        // 3) maps — enumerator·식별자 표기
        // ------------------------------------------------------------------------------

        /** @brief 생성자 검색을 위한 고유 식별자 문자열(예: `$ctor(int32,float32)`)을 구성합니다. 메서드 표와 에디터 메타데이터가 같은 이름을 쓴다. */
        static string makeCtorLookupName( const ParsedFunctionInfo& method, const ParserSession& session );
        /** @brief 검증 함수 @p name 을 부르는 `ReflectValidateFunction` 람다입니다. const 든 아니든 부를 수 있게 인스턴스를 그 타입으로 돌려 부른다. */
        static string makeValidateLambda( const string& name );

    private:
        const ParsedHeader&          _header;
        const LayoutSchemaGenerator& _layoutSchema;
        const ParserSession&         _session;
        string                       _sourceFilePath;
        string                       _outputFilePath;
        string                       _moduleName; ///< `--module` 그대로 - 경로 글자로 모듈을 추측하지 않는다(런타임 등록 · 내림이 이 이름을 쓴다)
    };
} // namespace sw
