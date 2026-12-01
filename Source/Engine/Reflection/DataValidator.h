/**
 * @file DataValidator.h
 * @brief 리플렉션 형식의 에디터 데이터 검증 함수를 형식 · 프로퍼티별로 올리는 등록 줄입니다. 리플렉션 검증(`ReflectionValidation::validateObject`)이 이 목록을 찾아 부릅니다.
 * @details 검증 본문은 개발 전용 모듈(EngineDev · GameFrameworkDev · 키트의 `Dev/`)이 올리고, 엔진은 창구(이 목록)만 둔다. 배포 구성은 그 모듈을 짓지 않아 목록이 비고 검증도 없다.
 *          언리얼 DataValidation 플러그인의 `UEditorValidatorBase`(에디터 모듈이 클래스별 검증기를 올린다)와 같은 자리다. `UObject::IsDataValid` · 유니티 `OnValidate` ·
 *          Godot `_get_configuration_warnings` 처럼 형식의 멤버로 두면 본문이 그 형식의 DLL 에 함께 지어져 개발 전용 모듈로 떼지 못한다.
 *          검증은 결과를 적기만 하고 값을 고치지 않는다(고침은 `ValidationPropertyEdit` 로 적어 에디터가 사람 확인 뒤 적용한다). 그래서 배포에서 빠져도 런타임 동작은 같다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Reflection/ReflectMetadataBox.h"

namespace sw
{
    struct TypeInfo;
} // namespace sw

namespace sw
{
    /** @struct DataValidator @brief 형식 하나(또는 그 프로퍼티 하나)의 에디터 데이터 검증 함수 등록 줄입니다(파일 머리말). 줄은 올린 모듈이 소유한다. */
    struct SW_API DataValidator
    {
        /** @brief 검증할 형식을 찾는 함수입니다. `&findStaticType<T>` 를 넣어 철자가 아니라 C++ 형식으로 묶는다. */
        using FindTypeFunction = const TypeInfo* (*)();

        static constexpr const utf8* kEntryKind = "Data validator";

        const utf8*             _pName{ nullptr };         ///< 겹침 판정 · 거절 로그의 이름(`"PointLightComponent._radius"`)
        FindTypeFunction        _pFindType{ nullptr };     ///< 검증할 형식(파생 형식의 인스턴스에도 돈다)
        const utf8*             _pPropertyName{ nullptr }; ///< 결과 범위 · 고침의 프로퍼티 이름(`_radius`). nullptr 이면 형식 검증이다
        ReflectValidateFunction _pValidate{ nullptr };

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pFindType != nullptr && _pValidate != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). 정적 초기화 · 게임 스레드에서만 만진다. */
        static RegistrationList<const DataValidator>& getEntries();
    };

    /** @brief 데이터 검증 함수 하나를 올리는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( DataValidatorRegistrar, DataValidator );
} // namespace sw
