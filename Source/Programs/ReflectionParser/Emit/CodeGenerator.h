/**
 * @file CodeGenerator.h
 * @brief 입력 하나에서 모은 타입 · 열거형으로 산출물(.gen.cpp · .gen.meta.cpp · .cpp.gen.inl)의 내용을 만듭니다(글은 모두 C++ 의 CodeEmit · 서식 글로 낸다 — 언리얼 UHT 와 같은 자리).
 * @details 파일에 쓰는 일(내용이 같으면 건너뛰기 · 이름 충돌 검사 · 스탬프)은 `ReflectionPipeline` 이 합니다. 여기는 DTO 를
 *          텍스트로 바꾸기만 하므로 파일 없이 불러 볼 수 있습니다. 이 클래스는 파일의 머리와 순서만 정하고, 글은 산출물마다 있는 생성기가 냅니다:
 *          타입 · 칸은 `TypeDescGenerator`, 함수 · 이벤트는 `FunctionDescGenerator`, 열거는 `EnumDescGenerator`, 에디터 메타데이터는 `EditorMetadataGenerator`,
 *          고정 배치는 `LayoutSchemaGenerator`, 내장 형식은 `BuiltinTypeGenerator` 입니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"

namespace sw
{
    class LayoutSchemaGenerator;
    struct ParserSession;
    struct ParsedHeader;

    /** @brief 입력 하나의 산출물 글을 조립합니다. */
    class CodeGenerator
    {
    public:
        /**
         * @param layoutSchema 계획을 마친(`LayoutSchemaGenerator::makePlan`) 레이아웃 스키마 생성기입니다. 타입마다 스키마 등록과 멤버를 덧붙입니다.
         * @param outputFilePath 등록 코드가 놓일 파일입니다. 열거자 값의 `#line` 뒤에 줄 번호를 이 파일로 되돌립니다.
         * @param moduleName 타입 · 열거형이 오르는 런타임 모듈 이름(`--module`, CMake 가 대상마다 정한다)입니다.
         */
        CodeGenerator( const ParsedHeader& header, const LayoutSchemaGenerator& layoutSchema, string sourceFilePath, string outputFilePath, const ParserSession& session, string moduleName );

        /** @brief .gen.cpp 의 내용을 만듭니다. 리플렉트된 것이 없으면 한 줄짜리 빈 산출물입니다. */
        string makeSourceText() const;

        /**
         * @brief .cpp 입력의 산출물(`<이름>.cpp.gen.inl`)의 내용입니다. 그 .cpp 가 끝에서 include 한다.
         * @details 다른 TU 는 그 형식을 못 보므로 `.gen.cpp` 의 등록 코드와 `.gen.meta.cpp` 의 에디터 메타데이터를 한 파일에 담는다. 에디터 메타데이터는
         *          배포 구성(`SW_SHIPPING`)에서 전처리로 빠진다. 파서가 그 .cpp 를 다시 읽을 때는 전체가 빠진다(`__REFLECT_PARSER__`).
         */
        string makeInlineText() const;

        /**
         * @brief 개발 전용 단위(`<이름>.gen.meta.cpp`)의 내용 — 에디터 메타데이터(표시 · 편집 필드, 슬라이더 범위)의 줄 표와 정적 등록입니다.
         * @details 배포 구성은 이 단위를 짓지 않는다(CMake `sw_add_reflection_step`) — 런타임 메타데이터 구조체의 배치가 구성마다 같다.
         *          언리얼 `WITH_METADATA` 가 같은 칸을 `#if` 로 가르는 자리를 빌드 단위로 가른다. 적은 것이 없으면 한 줄 주석짜리 단위다(산출물 목록은 헤더마다 고정).
         */
        string makeEditorMetadataText() const;

    private:
        /** @brief 등록 코드(필요한 include · `sw::generated` 의 등록기 · StaticType 접근자)를 출력합니다. `.gen.cpp` 와 inl 이 함께 쓴다. */
        void emitRegistrationBody( CodeEmitBuffer& buffer ) const;
        /** @brief 파일 상단 배너·include 를 출력합니다. */
        void emitFileHeader( CodeEmitBuffer& outBuffer ) const;

    private:
        const ParsedHeader&          _header;
        const LayoutSchemaGenerator& _layoutSchema;
        const ParserSession&         _session;
        string                       _sourceFilePath;
        string                       _outputFilePath;
        string                       _moduleName; ///< `--module` 그대로 - 경로 글자로 모듈을 추측하지 않는다(런타임 등록 · 내림이 이 이름을 쓴다)
    };
} // namespace sw
