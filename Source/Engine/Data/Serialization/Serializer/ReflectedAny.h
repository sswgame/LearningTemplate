/**
 * @file ReflectedAny.h
 * @brief 다형 REFLECT 값을 담는 타입 태그 바이너리 블롭입니다(SerializeReference 스타일).
 * @details 바이트는 BinarySerializer 의 규약으로 채우므로 직렬화기 옆에 둡니다(Foundation 리플렉션은 직렬화기를 보지 않는다 — 거꾸로 두면 두 층이 서로를 참조한다).
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TypeInfo;

    class SerializeContext;

    /**
     * @brief 리플렉트 값을 (typeFullyQualifiedName + BinarySerializer 페이로드)로 저장합니다.
     * @details C# dynamic이 아니라 구체 TypeInfo만 허용합니다.
     */
    REFLECT( DevReflect )
    struct SW_API ReflectedAny
    {
        REFLECT_BODY( DevReflect );
        hashed_string _typeFullyQualifiedName;
        vector<uint8> _bytes;

        /** @brief 비어 있는지 반환합니다. */
        bool empty() const { return _typeFullyQualifiedName.empty() || _bytes.empty(); }

        /** @brief @p context 에 ReflectedAny 의 텍스트 · 바이너리 핸들러를 등록합니다. */
        static void registerHandlers( SerializeContext& context );

    private:
        /** @brief TypeInfo와 값 포인터로 ReflectAny를 만듭니다. */
        FUNCTION( TestCallable )
        static ReflectedAny makeFrom( const TypeInfo& info, const void* pValue );
        /** @brief 저장된 값을 대상 TypeInfo로 꺼냅니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool tryGetFrom( const TypeInfo& info, void* pOut ) const;
    };
} // namespace sw
