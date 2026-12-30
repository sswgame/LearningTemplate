/**
 * @file FractureBodyCount.h
 * @brief 파괴물이 지금 가진 물리 바디 수입니다. 감시 값 `Fracture.DynamicBodies` · `Fracture.StaticBodies` 와 에디터 파괴 미리보기가 쓴다. EngineDev 에 있어 배포 구성에는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class FractureBaseComponent;

    /** @struct FractureBodyCount @brief 파일 머리말 참고. */
    struct SW_DEV_ENGINE_API FractureBodyCount
    {
        uint32 _dynamic{ 0 }; ///< 떨어진 그룹의 동적 바디 수
        uint32 _static{ 0 };  ///< 붙은 조각의 정적 바디 수

        /** @brief @p fracture 의 살아 있는 바디를 셉니다. */
        [[nodiscard]] static FractureBodyCount count( const FractureBaseComponent& fracture );
    };
} // namespace sw
