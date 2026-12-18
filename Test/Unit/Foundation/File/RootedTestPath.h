/**
 * @file RootedTestPath.h
 * @brief 콘텐츠 원천 테스트가 쓰는, 이 OS 의 뿌리 아래 절대 경로 도우미입니다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/DiskPath.h"

namespace sw::test
{
    struct RootedTestPath
    {
        /** @brief 이 OS 의 뿌리 아래 @p rest 경로입니다. 원천은 엄격한 절대 경로만 받으므로 `/packs` 같은 글은 Windows 에서 경로가 아니다. */
        static DiskPath make( string_view rest )
        {
#if defined( SW_PLATFORM_WINDOWS )
            constexpr const utf8* kRootText = "C:/";
#elif defined( SW_PLATFORM_POSIX )
            constexpr const utf8* kRootText = "/";
#else
    #error "Unsupported platform"
#endif
            return AbsolutePath::tryMake( kRootText ).value_or( AbsolutePath{} ).join( rest );
        }
    };
} // namespace sw::test
