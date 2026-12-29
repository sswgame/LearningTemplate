/**
 * @file AutomationHotReloadSteps.h
 * @brief 플레이 중 리로드를 일으키는 시나리오 단계입니다 — `<RebuildModule name variant>`(모듈을 다시 지어 갈아 끼움) · `<OverwriteConfig configFile from>`(설정 파일 덮어쓰기) ·
 *        `<RestoreOverwrites/>`(맡긴 파일을 지금 되돌림).
 * @details 바꾼 파일은 되돌릴 글을 실행기에 맡기고(`IAutomationStepContext::restoreFileAtEnd`) 시나리오가 어떻게 끝나든 되돌린다. 설정은 읽은 원본 글, 판 머리는 판 표의
 *          기본 글(`_baseline`)이다. 추적 소스는 고치지 않는다 — 모듈 판은 빌드 트리의 판 머리(`<빌드>/Intermediate/Generated/…`, CMake 가 없을 때 기본 글로 만든다)를 덮는다. 설정은 쓰기 게이트가 연 폴더(`Config/Editor`)만 쓴다 — 게이트가 그 밖을 거절한다.
 *          셰이더 · 에셋은 `<Scratch>` 사본을 `asset.overwriteScratch` 로 덮는다(원본 쓰기는 게이트가 막는다).
 *          언리얼 Live Coding 자동화와 유니티 Test Framework 의 "고친 뒤 되돌림"(정리 단계) 자리다. 판 표는 데이터(`Config/Dev/DevConfig.json:_moduleRebuildVariants`)이고 없으면 단계가 진다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"

#include "Engine/System/Config/ConfigFileID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /** @struct ModuleRebuildVariant @brief 모듈 다시 짓기 판 하나입니다 — 빌드 트리의 판 머리(`Intermediate/Generated/` 아래 상대 경로)에 쓸 글. */
    REFLECT()
    struct SW_DEV_TOOLS_API ModuleRebuildVariant
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _header; ///< `<빌드>/Intermediate/Generated/` 아래 상대 경로(예: `sw/dev/HotReloadProbeVariant.h`)
        PROPERTY( Required )
        string _text; ///< 그 자리에 쓸 글(컴파일 오류 판은 `#error` 줄)
    };

    /** @struct ModuleRebuildVariantTable @brief 판 표입니다 — `{ "_baseline": { "_header": "sw/dev/…h", "_text": "…" }, "_mapVariant": { "<판>": { "_header": …, "_text": … } } }`. */
    REFLECT()
    struct SW_DEV_TOOLS_API ModuleRebuildVariantTable
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<ModuleRebuildVariantTable> kConfigFile{ kDevConfigFile, "_moduleRebuildVariants" };

        /**
         * @brief 판 머리의 기본 글입니다. CMake 는 파일이 없을 때만 이 글로 만들고(Config/Dev/DevConfig.json), 시나리오 끝에 실행기가 이 글로 되돌린다.
         * @details 디스크에서 읽은 글을 원본으로 맡기지 않는다. 앞 실행이 중간에 죽어 남긴 판을 원본으로 알고 되돌리면 그 판이 다음 실행까지 남는다.
         */
        PROPERTY( Required )
        ModuleRebuildVariant _baseline;
        PROPERTY( Required )
        map<string, ModuleRebuildVariant> _mapVariant;

        /** @brief 기본 글과 판마다 글이 비지 않았고, 머리가 빌드 트리 `Intermediate/Generated/` 아래 상대 경로이며, 판의 머리가 기본 글의 머리와 같은지 봅니다(`ConfigSubsystem::readConfig` 가 부른다). */
        void validate( ValidationContext& context ) const;
        /** @brief 이름이 @p variantName 인 판입니다. 없으면 까닭입니다. */
        [[nodiscard]] expected<ModuleRebuildVariant> find( string_view variantName ) const;
    };

    /**
     * @struct AutomationHotReloadSteps
     * @brief 리로드 단계의 순수 판정입니다(파일 · 실행 없이 단위 테스트가 부른다). `OverwriteConfig` · `RestoreOverwrites` 는 이 .cpp 가, `RebuildModule` 은
     *        `Module/HotReload/ModuleRebuildAutomationSteps.cpp` 가 등록한다 — 정적 모듈 구성(`SW_STATIC_MODULES`)은 모듈 리로드 폴더를 짓지 않아 그 단계가 없다.
     */
    struct SW_DEV_TOOLS_API AutomationHotReloadSteps
    {
        /** @brief 비지 않았고, 절대 경로가 아니며, `..` 마디가 없는 상대 경로면 true 입니다(글 연산 — 판 머리 · 설정 파일 경로의 공통 판정). */
        [[nodiscard]] static bool isPlainRelativePath( string_view path );
        /** @brief `OverwriteConfig configFile` 이 `Config/` 아래 `.json` 상대 경로인지 봅니다(빈 글 · 절대 경로 · `..` · 다른 확장자는 오류). 쓰기 허락은 쓰기 게이트가 따로 본다. */
        [[nodiscard]] static expected<void> validateConfigFile( string_view file );
    };
} // namespace sw
