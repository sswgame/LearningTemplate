/**
 * @file ReflectionReport.h
 * @brief 타입 · 열거형이 실제로 무엇으로 등록됐는지 사람이 읽을 글로 씁니다(`-gv_dumpReflection`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Foundation/Reflection/FunctionInfo.h"

namespace sw
{
    class TypeRegistry;

    /** @brief 레지스트리 하나를 읽어 등록 내용을 글로 만듭니다. 레지스트리가 살아 있는 동안만 쓴다. */
    class SW_DEV_TOOLS_API ReflectionReport
    {
    public:
        explicit ReflectionReport( const TypeRegistry& registry );

        /**
         * @brief 이 타입이 실제로 무엇으로 등록됐는지 글로 반환합니다.
         * @details 모듈, 크기, 부모 체인을 보여 주고, 체인의 단계마다 선언된 프로퍼티(타입, 이 빌드의 실제 오프셋, 비트필드의 바이트와
         *          마스크, 접근자, 컨테이너, 범위, 플래그, 별칭)와 함수를 보여 준다. "왜 인스펙터에 없나", "왜 씬이 이 값을 못 읽나", "부모가 왜
         *          안 붙나"를 확인할 때 쓴다. 파서 쪽의 짝은 `ReflectionParser --dump` 이다. 등록되지 않았으면 그렇다고 적는다.
         */
        string describeType( const hashed_string& nameOrFullyQualifiedName ) const;
        /** @brief 이 enum 의 등록 내용(모듈, 크기, 부호, 플래그, 열거자별 값)을 글로 반환합니다(`describeType` 의 짝). */
        string describeEnum( const hashed_string& nameOrFullyQualifiedName ) const;

        /** @brief 인자 목록을 `타입 이름 = 기본값, …` 으로 덧붙입니다. 함수 · 이벤트 줄과 API 문서(`ReflectionDocWriter`)가 같은 꼴을 쓴다. */
        template <typename TBuilder>
        static void appendParameterList( TBuilder& outValue, const vector<FunctionParameterInfo>& listParameter )
        {
            for ( size_t paramIndex = 0; paramIndex < listParameter.size(); ++paramIndex )
            {
                const FunctionParameterInfo& parameter = listParameter[paramIndex];
                outValue.appendFormat( "%#%#", paramIndex == 0 ? "" : ", ", parameter._typeName.c_str() );
                if ( parameter._name.empty() == false )
                    outValue.appendFormat( " %#", parameter._name.c_str() );
                if ( parameter.hasDefaultValue() )
                    outValue.appendFormat( " = %#", parameter._defaultValue.c_str() );
            }
        }

    private:
        const TypeRegistry& _registry;
    };
} // namespace sw
