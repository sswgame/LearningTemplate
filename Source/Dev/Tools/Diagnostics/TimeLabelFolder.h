/**
 * @file TimeLabelFolder.h
 * @brief 개발 도구가 시각 이름(`yyyyMMdd-HHmmss`, 같은 초는 `-2` …)으로 남긴 폴더 가운데 가장 최근 것을 찾습니다(`bugreport.goto` · `memory.diff`).
 */
#pragma once
#include "Core/Base/Macros.h"

namespace sw
{
    class AbsolutePath;

    /** @struct TimeLabelFolder @brief 시각 이름 폴더의 차례 규칙입니다. 폴더는 `FileUtil::reserveUniquePath` 가 잡는다. */
    struct SW_DEV_TOOLS_API TimeLabelFolder
    {
        /** @brief @p root 바로 아래 폴더 가운데 이름이 가장 늦은 것입니다. 숫자 묶음은 수로 견준다(`-10` 이 `-9` 뒤). 폴더가 없거나 훑지 못하면 빈 경로입니다. */
        [[nodiscard]] static AbsolutePath findLatest( const AbsolutePath& root );
    };
} // namespace sw
