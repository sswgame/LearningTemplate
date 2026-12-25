/**
 * @file BuiltModuleImageSource.h
 * @brief 빌드가 낸 모듈 폴더(`Bin/Modules`)에서 이미지를 얻는 `IModuleImageSource` 구현입니다.
 */
#pragma once
#include "Dev/Tools/Module/HotReload/IModuleImageSource.h"

namespace sw
{
    /** @class BuiltModuleImageSource @brief `DynamicLibrary` 의 모듈 폴더, `ModuleShadowCopy`, `ModuleLibrary::open` 으로 잇습니다. */
    class BuiltModuleImageSource final : public IModuleImageSource
    {
    public:
        [[nodiscard]] AbsolutePath  getModuleFolder() const override;
        [[nodiscard]] AbsolutePath  findModulePath( string_view moduleName ) const override;
        [[nodiscard]] bool          writeShadowCopy( const ShadowCopyParams& params, ShadowCopySerials& inoutSerials, ShadowLibraryNameState& inoutLibraryName, AbsolutePath& outShadowPath ) override;
        [[nodiscard]] ModuleLibrary openLibrary( string_view moduleName, const AbsolutePath& libraryPath ) override;
    };
} // namespace sw
