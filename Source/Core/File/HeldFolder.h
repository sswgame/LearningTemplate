/**
 * @file HeldFolder.h
 * @brief 판정과 쓰기가 함께 쓰는 연 폴더(핸들 + 그 핸들에서 읽은 실제 자리)입니다. `FileWriteTarget` 이 쥐고 `PlatformFileSystem` 의 `*Child*` 연산이 받는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @brief 연 폴더 하나입니다. 여닫기는 `PlatformFileSystem::openHeldFolder` · `closeHeldFolder` 가 한다(복사해도 핸들은 하나라 주인은 `FileWriteTarget` 하나다).
     * @details 폴더를 연 뒤 경로의 링크를 바꿔도 이 핸들 기준 연산은 연 폴더에서 일어난다. 언리얼 `IFileHandle` · Godot `FileAccess` 처럼 연 핸들이 기준이다.
     */
    struct HeldFolder
    {
        /** @brief 열지 않은 핸들입니다(Windows `INVALID_HANDLE_VALUE` · POSIX -1 과 같은 값, `kInvalidNativeFileHandle` 과 같다). */
        static constexpr int64 kClosedHandle = -1;

        int64  _handle{ kClosedHandle }; ///< Windows `HANDLE` · POSIX 서술자
        string _realPath{};              ///< 연 핸들에서 읽은 실제 자리(`/` 구분, 링크 없음)
    };
} // namespace sw
