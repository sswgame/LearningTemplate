/**
 * @file AutomationScaleText.h
 * @brief 부하 시나리오 문서의 규모 자리 표시(`{scale}` · `{scale*K}`)를 글로 바꿉니다. 바꾼 문서의 값은 `AutomationScenario` 가 형식으로 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

namespace sw
{
    class XMLNode;

    /**
     * @struct AutomationScaleText
     * @brief 규모 자리 표시의 가공 함수입니다(전부 static).
     */
    struct AutomationScaleText
    {
        /** @brief @p node 의 속성 글마다 자리 표시를 규모 @p scale 로 바꿉니다. @p scale 이 0(부하 시나리오가 아니다)인데 자리 표시가 있거나 모양이 틀리면 오류입니다. */
        [[nodiscard]] static expected<void> expandAttributes( const XMLNode& node, uint32 scale );
    };
} // namespace sw
