/**
 * @file PathRemovalType.h
 * @brief 파일 · 폴더 목록을 한 번에 지웁니다. 작업 풀이 있으면 나눠 지웁니다(`EngineThreadAccess::parallelFor`).
 * @details 지우기는 경로마다 서로 독립이고 디스크 호출이 대부분이라, 시작 · 종료 · 로드 · 임포트에서 수십~수천 개를 하나씩 지우면 그만큼 직렬로 기다린다.
 *          반복문 안에서 `FileUtil::removeFile` 을 하나씩 부르지 않고 이것을 쓴다. 서비스가 연결되지 않은 곳(테스트 · 도구)과 일이 적을 때는 현재 스레드가 차례로 지운다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::engine
{
    /** @brief 경로 하나를 지우는 방식입니다(`FileUtil` 의 짝). */
    ENUM()
    enum class PathRemovalType : uint8
    {
        File,      ///< `FileUtil::removeFile`. 못 지우면 FileUtil 이 경고를 남긴다. 없는 파일은 지운 것으로 친다
        QuietFile, ///< `FileUtil::tryRemoveFile`. 예상된 실패(아직 매핑된 사본)를 알리지 않는다
        Folder,    ///< `FileUtil::removeFolder`. 안까지 지운다
    };

    /** @brief 파일 · 폴더 여럿을 한 번에 지웁니다. */
    struct SW_API PathRemovalUtil
    {
        /**
         * @brief @p listPath 를 @p type 방식으로 모두 지웁니다.
         * @param outListRemoved @p listPath 와 같은 길이로 채웁니다. 칸이 `SW_TRUE` 면 그 경로를 지웠거나 이미 없었습니다.
         * @return 지운 경로 수(`outListRemoved` 의 `SW_TRUE` 수)입니다.
         */
        static uint32 removePaths( span<const AbsolutePath> listPath, PathRemovalType type, vector<uint8>& outListRemoved );
    };

} // namespace sw::engine
