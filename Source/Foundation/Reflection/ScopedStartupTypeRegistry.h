/**
 * @file ScopedStartupTypeRegistry.h
 * @brief 엔진이 타입 표를 묶기 전에 리플렉션 칸을 읽는 자리의 범위입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include <initializer_list>

namespace sw
{
    class TypeRegistry;

    /**
     * @class ScopedStartupTypeRegistry
     * @brief 타입 표가 아직 묶이지 않았으면(코어 범위의 콘텐츠 루트 · 장치 기동) 내장 형식과 적은 구조체만 든 표를 사는 동안 묶습니다. 이미 묶였으면 아무것도 하지 않습니다.
     * @details 직렬화는 칸마다 묶인 표에 묻고 표가 없으면 멈춘다(`SerializeContext::getTypeRegistry`). `StaticType()` 도 묶인 표에서 찾으므로 읽을 구조체를 이름으로 받아 올린다.
     *          엔진 형식을 모두 올리면 약 160 ms 라 기동마다 두 번 치르지 않는다. 구조체의 칸은 내장 형식과 그 컨테이너뿐이어야 한다 — 적지 않은 구조체 · 열거형 칸은
     *          표에 없어 읽지 못한 값이 된다. 게임 스레드가 다른 스레드를 띄우기 전에만 쓴다.
     */
    class SW_API ScopedStartupTypeRegistry
    {
    public:
        /** @brief @p listStructFullyQualifiedName 은 이 범위에서 읽고 쓸 구조체의 이름(`ReflectTypeName::typeFullyQualifiedName<T>()`)입니다. 등록자가 없는 이름이면 멈춥니다. */
        ScopedStartupTypeRegistry( std::initializer_list<hashed_string> listStructFullyQualifiedName );
        ~ScopedStartupTypeRegistry();

        ScopedStartupTypeRegistry( const ScopedStartupTypeRegistry& )            = delete;
        ScopedStartupTypeRegistry& operator=( const ScopedStartupTypeRegistry& ) = delete;

    private:
        unique_ptr<TypeRegistry> _typeRegistry; ///< 이 범위가 묶은 표(이미 묶여 있었으면 비어 있다)
    };
} // namespace sw
