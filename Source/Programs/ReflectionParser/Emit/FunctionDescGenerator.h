/**
 * @file FunctionDescGenerator.h
 * @brief 메서드(`FunctionDesc`) · 이벤트(`EventDesc`) · 개발 메서드 표의 생성기입니다. 표는 타입 서술자 함수 안에 놓이고 `TypeDescGenerator` 가 부릅니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

namespace sw
{
    class CodeEmit;
    struct ParsedFunctionInfo;
    struct ParserSession;
    struct ParsedTypeInfo;

    /** @brief 타입 하나의 FUNCTION · 이벤트 표를 냅니다. */
    class FunctionDescGenerator
    {
    public:
        explicit FunctionDescGenerator( const ParserSession& session );

        /** @brief 메서드 표의 줄이 모두 개발 구성에만 드는지입니다 — 그러면 표와 서술자 조각을 통째로 감쌉니다. */
        static bool isDevOnlyMethodTable( const ParsedTypeInfo& typeInfo );
        /** @brief 이 타입의 FUNCTION 가운데 타입 핸들 인자(`ParsedParameterInfo::_handleTargetTypeName`)가 있으면 true 입니다. */
        static bool hasHandleArgument( const ParsedTypeInfo& typeInfo );
        /** @brief 생성자 검색을 위한 고유 식별자 문자열(예: `$ctor(int32,float32)`)을 구성합니다. 메서드 표와 에디터 메타데이터가 같은 이름을 쓴다. */
        static string makeCtorLookupName( const ParsedFunctionInfo& method, const ParserSession& session );

        /** @brief 메서드 표(`kArrMethod`)를 출력합니다. */
        void emitMethodList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const;
        /** @brief `FUNCTION( TestCallable )` 메서드 표(`kArrDevMethod`)를 `#if !defined( SW_SHIPPING )` 안에 출력합니다. */
        void emitDevMethodList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const;
        /** @brief 이벤트(멀티캐스트 델리게이트 PROPERTY) 표(`kArrEvent`)를 출력합니다. */
        void emitEventList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const;

    private:
        /** @brief 메서드 호출용 invoker 람다를 출력합니다. */
        void emitMethodInvoker( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedFunctionInfo& method, const string& callArgs ) const;

    private:
        const ParserSession& _session;
    };
} // namespace sw
