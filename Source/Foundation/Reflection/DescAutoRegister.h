/**
 * @file DescAutoRegister.h
 * @brief 생성 코드가 정적 초기화로 타입 · 열거형 서술자를 사슬에 다는 등록자(`TypeAutoRegister` · `EnumAutoRegister`)입니다.
 * @details 생성 단위(`.gen.cpp`)는 서술자 표를 사슬에 달기만 한다 — 레지스트리(`TypeRegistry.h`)도 형식 정보(`TypeInfo.h`)도 읽지 않는다. 그 헤더를 고쳐도 생성 단위가
 *          다시 컴파일되지 않는다(언리얼 생성 코드가 `FRegisterCompiledInInfo` 만 보는 자리).
 */
#pragma once
#include "Core/CoreMinimal.h"
#include "Core/Registry/RegistrationChain.h"

#include "Foundation/Reflection/ReflectionFwd.h"

namespace sw
{
    /**
     * @brief 정적 초기화로 서술자 @p TDesc(`TypeDesc` · `EnumInfoDesc`)를 사슬(`getChain`)에 다는 등록자입니다. 올리는 쪽(`engine::ModuleRegistrationUtil::registerModuleTypes`)이 이미지마다 걷어 간다.
     * @details 사슬과 생성자는 `TypeRegistry.cpp` 가 두 서술자로 명시적 인스턴스화해 Engine 이미지에서만 정의한다 — 헤더에 정의하면 모듈 이미지마다 사슬이 따로 생긴다.
     */
    template <typename TDesc>
    struct DescAutoRegister
    {
        const TDesc& ( *_pGetDesc )(); ///< 서술자(상수 표)를 돌려주는 생성 함수
        DescAutoRegister* _pNext;      ///< 같은 사슬의 다음(먼저 만든) 등록자

        /** @brief 아직 걷히지 않은 등록자 사슬입니다(Engine 이미지가 가진다). */
        static RegistrationChain<DescAutoRegister>& getChain();

        explicit DescAutoRegister( const TDesc& ( *pGetDesc )() ) noexcept; // 사슬에 다는 일뿐이다(정적 초기화 계약)
    };

    extern template struct SW_API_EXTERN_TEMPLATE DescAutoRegister<TypeDesc>;
    extern template struct SW_API_EXTERN_TEMPLATE DescAutoRegister<EnumInfoDesc>;
} // namespace sw
