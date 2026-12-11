#include "pch.h"

#include "Host/ModuleManager/ModuleCatalogLoader.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/expected.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleCatalog.h"

namespace sw
{
    namespace
    {
        struct ModuleCatalogLoaderInternal
        {
            /** @brief 매니페스트 파일 하나를 읽습니다. 못 읽거나 틀리면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool readManifest( const AbsolutePath& manifestPath, ModuleManifest& outManifest )
            {
                string text;
                if ( FileUtil::readTextFile( manifestPath, text ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModuleCatalog.ModuleCatalogCannotRead", "Module catalog: cannot read %#", manifestPath.c_str() );
                    return false;
                }
                const expected<void> parsed = ModuleCatalog::parseManifest( text, manifestPath.str(), outManifest );
                if ( parsed.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModuleCatalog.ModuleCatalog", "Module catalog: %# (%#)", parsed.error().message(), parsed.error().detail() );
                    return false;
                }
                return true;
            }

            /** @brief 폴더 바로 아래의 `*.module.json` 을 경로 순으로 읽습니다. */
            [[nodiscard]] static bool readManifestFolder( const AbsolutePath& folderPath, vector<ModuleManifest>& outListManifest )
            {
                vector<AbsolutePath> listFile;
                if ( FileUtil::collectFiles( folderPath, ".json", listFile, ScanDepth::TopOnly ) == false )
                {
                    SW_LOG_ERROR_ID( "ModuleCatalog.ModuleCatalogCannotList", "Module catalog: cannot list %#", folderPath.c_str() );
                    return false;
                }
                VectorUtil::sort( listFile );
                for ( const AbsolutePath& filePath : listFile )
                {
                    if ( StringUtil::endsWith( filePath.str(), ModuleCatalog::kManifestExtension, TextCase::IgnoreCase ) == false )
                        continue;
                    ModuleManifest manifest;
                    if ( readManifest( filePath, manifest ) == false )
                        return false;
                    outListManifest.push_back( std::move( manifest ) );
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool ModuleCatalogLoader::loadAndResolve( uint8 targetMask, ModuleCatalog& outCatalog, ModuleResolution& outResolution )
    {
        // 무엇을 올릴지는 모듈 매니페스트가 정한다 — 빌드가 실행 파일 옆 `Modules/` 에 복사해 둔 것을 CMake 와 같은 규칙으로 해석한다.
        const AbsolutePath     catalogFolder = DynamicLibrary::getModuleFolder();
        vector<ModuleManifest> listManifest;
        if ( FileUtil::isFolder( catalogFolder ) == false )
        {
            SW_LOG_ERROR_ID( "ModuleCatalog.ModuleCatalogModuleCatalog", "Module catalog: Module catalog folder does not exist: %#", catalogFolder.c_str() );
            return false;
        }
        if ( ModuleCatalogLoaderInternal::readManifestFolder( catalogFolder, listManifest ) == false )
            return false;

        for ( ModuleManifest& manifest : listManifest )
        {
            const expected<void> added = outCatalog.addManifest( std::move( manifest ) );
            if ( added.has_value() == false )
            {
                SW_LOG_ERROR_ID( "ModuleCatalog.ModuleCatalog", "Module catalog: %# (%#)", added.error().message(), added.error().detail() );
                return false;
            }
        }
        ModuleResolveContext resolveContext{};
        resolveContext._platform      = ModuleCatalog::getCurrentPlatform();
        resolveContext._configuration = ModuleCatalog::getCurrentConfiguration();
        resolveContext._targetMask    = targetMask;
        const expected<void> resolved = outCatalog.resolve( resolveContext, outResolution );
        if ( resolved.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModuleCatalog.ModuleManifests", "Module manifests: %# (%#)", resolved.error().message(), resolved.error().detail() );
            return false;
        }
        VectorUtil::sort( outResolution._listInactive, []( const ModuleInactiveEntry& lhs, const ModuleInactiveEntry& rhs )
        { return lhs._name < rhs._name; } );
        SW_LOG_INFO_ID( "ModuleCatalog.ModulesActiveOff", "Modules: %# active, %# off", outResolution._listLoadOrder.size(), outResolution._listInactive.size() );
        for ( [[maybe_unused]] const ModuleInactiveEntry& inactive : outResolution._listInactive ) // Shipping 은 로그가 빠진다
        {
            SW_LOG_INFO_ID( "ModuleCatalog.ModuleOff", "Module %# is off — %#", inactive._name.c_str(), inactive._reason.c_str() );
        }
        return true;
    }
} // namespace sw
