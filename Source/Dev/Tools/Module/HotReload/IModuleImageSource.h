/**
 * @file IModuleImageSource.h
 * @brief 리로드 매니저가 모듈 이미지를 얻는 걸음(원본 자리 · 섀도 복사 · 라이브러리 올리기)의 창구 `IModuleImageSource` 입니다.
 * @details 매니저의 연쇄 순서 · 되돌리기 · 집계는 이 걸음 뒤의 규칙이라 실제 DLL 없이 테스트한다(`ModuleHotReloadCascadeTest`). 운영 구현은 `BuiltModuleImageSource` 하나다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    class AbsolutePath;
    class ModuleLibrary;
    struct ShadowCopyParams;
    struct ShadowCopySerials;
    struct ShadowLibraryNameState;

    /**
     * @class IModuleImageSource
     * @brief 모듈 이미지를 찾고, 복사하고, 올리는 창구입니다. 리로드 매니저가 소유하고 게임 스레드에서만 부른다.
     */
    class IModuleImageSource
    {
    public:
        virtual ~IModuleImageSource() = default;

        /** @brief 모듈 원본과 빌드 스탬프가 있는 폴더입니다. 매니저가 바깥 빌드를 보려고 감시한다. */
        [[nodiscard]] virtual AbsolutePath getModuleFolder() const = 0;
        /** @brief 모듈 @p moduleName 의 원본 라이브러리 자리입니다. 없어도 자리를 돌려주고, 부르는 쪽이 그 경로로 "없다"를 알린다. */
        [[nodiscard]] virtual AbsolutePath findModulePath( string_view moduleName ) const = 0;
        /** @brief 원본을 대조하고 섀도 복사본을 씁니다. 계약은 `ModuleShadowCopy::writeShadowCopy` 와 같다. */
        [[nodiscard]] virtual bool writeShadowCopy( const ShadowCopyParams& params, ShadowCopySerials& inoutSerials, ShadowLibraryNameState& inoutLibraryName, AbsolutePath& outShadowPath ) = 0;
        /** @brief @p libraryPath 를 올립니다. 타입은 올리지 않는다. 계약은 `ModuleLibrary::open` 과 같다. */
        [[nodiscard]] virtual ModuleLibrary openLibrary( string_view moduleName, const AbsolutePath& libraryPath ) = 0;
    };
} // namespace sw
