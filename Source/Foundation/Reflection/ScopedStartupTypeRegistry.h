/**
 * @file ScopedStartupTypeRegistry.h
 * @brief 엔진이 타입 표를 묶기 전에 리플렉션 칸을 읽는 자리의 범위입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class TypeRegistry;

    /**
     * @class ScopedStartupTypeRegistry
     * @brief 타입 표가 아직 묶이지 않았으면(코어 범위의 콘텐츠 루트 · 장치 기동) 내장 형식만 든 빈 표를 사는 동안 묶습니다. 이미 묶였으면 아무것도 하지 않습니다.
     * @details 직렬화는 칸마다 묶인 표에 묻고 표가 없으면 멈춘다(`TypeRegistry::getBound`). 이 범위에서 읽는 구조체는 내장 형식과 그 컨테이너만 든 평평한 것이어야 한다 —
     *          반사 구조체 · 열거형 칸은 표에 없어 읽지 못한 값이 된다. 게임 스레드가 다른 스레드를 띄우기 전에만 쓴다.
     */
    class SW_API ScopedStartupTypeRegistry
    {
    public:
        ScopedStartupTypeRegistry();
        ~ScopedStartupTypeRegistry();

        ScopedStartupTypeRegistry( const ScopedStartupTypeRegistry& )            = delete;
        ScopedStartupTypeRegistry& operator=( const ScopedStartupTypeRegistry& ) = delete;

    private:
        unique_ptr<TypeRegistry> _typeRegistry; ///< 이 범위가 묶은 표(이미 묶여 있었으면 비어 있다)
    };
} // namespace sw
