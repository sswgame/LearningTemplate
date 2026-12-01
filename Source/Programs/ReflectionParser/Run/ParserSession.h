/**
 * @file ParserSession.h
 * @brief 파서 실행 한 번이 들고 다니는 표 묶음입니다. `main` 이 소유하고 아래로 내려 줍니다.
 *
 * @details 싱글턴으로 두지 않습니다 — 표를 채우는 곳(ReflectBuiltinsLoader)과 읽는 곳(AstVisitor · CodeGenerator · AnnotationLookup)이
 *          전역을 통해 이어지면 무엇이 언제 채워지는지가 호출 그래프에 드러나지 않습니다. 같은 이유로 `TypeNameMap::normalize` 를
 *          감싸는 자유 함수도 두지 않습니다.
 */
#pragma once
#include "Engine/EngineMinimal.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Emit/EmitTemplateLibrary.h"
#include "Programs/ReflectionParser/TypeMap/ContainerTypeMap.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    /**
     * @struct ParserSession
     * @brief 파서 실행 한 번 동안 살아 있는 표들입니다. 시작할 때 채우고 그 뒤로는 읽기만 합니다.
     */
    struct ParserSession
    {
        ParserConfig        _config;                ///< parser_config · toolchain_config 에서 읽은 설정(clang 인자 · 코드젠 표식 · 규칙)
        TypeNameMap         _typeNameMap;           ///< clang 표기 → canonical
        ContainerTypeMap    _containerTypeMap;      ///< 컨테이너 판별 규칙
        EmitTemplateLibrary _emitTemplateStore;     ///< 코드 방출 템플릿
        bool                _bModuleLocal{ false }; ///< `--module-local`: 대상의 타입이 모듈 경계를 넘지 않아 버스 본문 타입의 내보내기 검사를 하지 않는다(`DeclarationValidator`)

        /**
         * @brief builtins 헤더(`ReflectBuiltins.xxx`)의 등록으로 이름 · 컨테이너 표를 새로 짓습니다(정의는 `TypeMap/ParserSessionBuiltins.cpp`).
         * @details 이름 표의 떼어 낼 수식어는 읽어 둔 `_config` 에서 받는다. 못 읽으면 false 이고 두 표는 부르기 전 그대로입니다.
         */
        [[nodiscard]] bool loadReflectBuiltins( const AbsolutePath& absPath );
        /**
         * @brief builtins 헤더를 훑어 primitive TypeRegistrar .gen.cpp 를 씁니다.
         * @details EmitTemplateLibrary 의 Builtin*.tpl 을 쓴다(--emit-templates 를 먼저 읽는다).
         * @param moduleName 내장 타입이 오르는 런타임 모듈 이름(`--module`)입니다.
         */
        bool emitReflectBuiltinsGen( const AbsolutePath& builtinsAbsPath, const AbsolutePath& outCppAbsPath, const string_view moduleName ) const;
    };
} // namespace sw
