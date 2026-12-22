/**
 * @file BuildTarget.h
 * @brief 빌드 타깃(실행 파일 · 팩 한 벌의 종류: Game · Client · Server)의 열거형과 이름 표입니다. 열거자와 이름은 쿠킹 표의 생성 X-macro(`SW_BUILD_TARGET_TABLE`) 하나에서 나온다.
 * @details 타깃을 받는 자리(호스트의 에셋 제외 `AssetPaths::setHostTarget`, 팩 쿠킹 `PackCookParams::_buildTarget`)는 이 열거형을 받는다. 이름은 쿠킹 키 · 스테이징 폴더 · 진입점 스크립트 인자에
 *          쓰는 철자 그대로다(`BuildTargetInfo::getName`). 모듈 매니페스트의 대상 비트(`ModuleTarget`, Engine/System/Module)는 모듈이 어느 실행 파일에 드는지의 비트 집합이라
 *          Game 을 두 비트의 합으로 적고, 이 열거형은 실행 파일 하나의 종류다(언리얼 `EBuildTargetType` 자리).
 *          이 빌드의 타깃 이름(`build::kTargetName`)은 CMake 경계라 `BuildConfig.h` 에 글로 남는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "sw/config/CookContract.gen.h"

namespace sw
{
    /** @brief 빌드 타깃입니다. Game 은 클라이언트 · 서버 코드를 함께 담고 에셋 묶음을 빼지 않는다. 타깃이 빼는 묶음은 쿠킹 표 `target_excluded_asset_kinds` 에 있다. */
    enum class BuildTarget : uint8
    {
#define SW_BUILD_TARGET_ENUMERATOR( Target ) Target,
        SW_BUILD_TARGET_TABLE( SW_BUILD_TARGET_ENUMERATOR )
#undef SW_BUILD_TARGET_ENUMERATOR
            Count
    };

    /** @brief 빌드 타깃의 정적 사실 표입니다. */
    struct BuildTargetInfo
    {
        /** @brief 열거자 순서의 이름입니다(대소문자 그대로). */
        static constexpr const utf8* kArrName[] = {
#define SW_BUILD_TARGET_NAME( Target ) #Target,
            SW_BUILD_TARGET_TABLE( SW_BUILD_TARGET_NAME )
#undef SW_BUILD_TARGET_NAME
        };
        static_assert( SW_COUNT_OF( kArrName ) == static_cast<size_t>( BuildTarget::Count ), "one name per BuildTarget enumerator" );

        /** @brief @p target 의 이름(`Game` · `Client` · `Server`)입니다. 쿠킹 키 · 스테이징 폴더 이름에 들어가 철자를 바꾸면 모든 팩을 다시 굽는다. 범위 밖 값이면 `"Unknown"` 입니다. */
        [[nodiscard]] static constexpr const utf8* getName( BuildTarget target )
        {
            const size_t index = static_cast<size_t>( target );
            return index < SW_COUNT_OF( kArrName ) ? kArrName[index] : "Unknown";
        }
    };
} // namespace sw
