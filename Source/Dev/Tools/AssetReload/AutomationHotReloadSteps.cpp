/**
 * @file AutomationHotReloadSteps.cpp
 * @brief 플레이 중 리로드 단계 `OverwriteConfig` · `RestoreOverwrites` 와 판 표 읽기를 구현합니다. `RebuildModule` 은 모듈 리로드가 있는 구성만 짓는 `Module/HotReload/ModuleRebuildAutomationSteps.cpp` 에 있다.
 */
#include "pch.h"

#include "Dev/Tools/AssetReload/AutomationHotReloadSteps.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @brief `OverwriteConfig` 의 인자입니다. `Config/` 아래 파일(상대 경로)과 그 자리에 쓸 글의 에셋(비우면 지금 글을 그대로 다시 쓴다. 바꾸지 않은 저장이다).
     * @details 칸 이름이 `file` 이 아니라 `configFile` 이다 — `file` · `path` 속성은 에셋 경로로 읽혀(참조 검사) `Config/` 의 파일이 "없는 에셋" 이 된다.
     */
    REFLECT()
    struct AutomationOverwriteConfigParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _configFile{};
        PROPERTY()
        DataPath _from;
    };

    namespace
    {
        struct AutomationHotReloadStepsInternal
        {
            static expected<void> validateOverwriteConfig( const AutomationStep& step )
            {
                const expected<AutomationOverwriteConfigParams> read = step.readProperties<AutomationOverwriteConfigParams>();
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                const AutomationOverwriteConfigParams& params = *read;
                return AutomationHotReloadSteps::validateConfigFile( params._configFile );
            }

            static bool runOverwriteConfig( IAutomationStepContext& context, const AutomationStep& step )
            {
                const AutomationOverwriteConfigParams params     = step.readValidatedProperties<AutomationOverwriteConfigParams>();
                const AbsolutePath                    configRoot = ProcessRoots::get()._project.join( "Config" );
                const AbsolutePath                    configPath = configRoot.join( params._configFile );
                // 글 판정(`validateConfigFile`)은 링크를 못 본다 — 설정 폴더 안 링크가 밖을 가리키면 그 파일을 읽고 덮어 되돌리게 된다. 실제 경로로 가둔다.
                if ( FileUtil::isPathUnderFolder( configRoot, configPath ) == false )
                {
                    context.recordFailureFormat( step, "config file '%#' resolves outside Config/", configPath.str() );
                    return true;
                }
                string original;
                if ( FileUtil::readTextFile( configPath, original ).has_value() == false )
                {
                    context.recordFailureFormat( step, "no config file '%#' to overwrite", configPath.str() );
                    return true;
                }
                string text = original; // from 이 비면 바꾸지 않은 저장이다 — 감시가 같은 글을 다시 읽는다
                if ( params._from.isSet() )
                {
                    const optional<DiskPath> sourcePath = engine::EngineScopeUtil::getSubsystem<AssetPaths>().findLooseFile( params._from.get() );
                    if ( sourcePath.has_value() == false || FileUtil::readTextFile( *sourcePath, text ).has_value() == false )
                    {
                        context.recordFailureFormat( step, "no resource '%#' to copy over the config", params._from.get() );
                        return true;
                    }
                }
                context.restoreFileAtEnd( configPath, std::move( original ) );
                // 쓰기 게이트가 허락한 폴더(`Config/Editor`)만 써진다 — 그 밖은 게이트가 까닭을 남기고 쓰기가 진다.
                if ( FileUtil::writeFile( configPath, text ).has_value() == false )
                    context.recordFailureFormat( step, "could not write '%#' (the automation write gate opens only Config/Editor)", configPath.str() );
                return true;
            }

            static bool runRestoreFiles( IAutomationStepContext& context, const AutomationStep& step )
            {
                if ( context.restoreFilesNow() == false )
                    context.recordFailure( step, "a file overwritten by this scenario could not be restored - see Automation.RestoreFileFailed" );
                return true;
            }

            /** @brief 비지 않았고, 절대 경로가 아니며, `..` 마디가 없는 상대 경로면 true 입니다(글 연산 — 판 머리 · 설정 파일 경로의 공통 판정). */
            static bool isPlainRelativePath( string_view path )
            {
                // `:` 는 드라이브 상대(`C:foo`)와 NTFS 대체 데이터 흐름(`a.json:x`)이라 글로 가둘 수 없어 받지 않는다. 링크를 지나는 탈출은 쓰는 단계가 실제 경로로 한 번 더 본다(`runOverwriteConfig`).
                if ( path.empty() || PathUtil::isAbsolutePath( path ) ) // OS 와 무관하게 같은 판정 — `C:/` 는 Linux 에서도 절대다(시나리오는 OS 사이를 옮겨 다닌다)
                    return false;
                return PathUtil::hasParentComponent( path ) == false && path.find( ':' ) == string_view::npos;
            }
        };
    } // namespace

    void ModuleRebuildVariantTable::validate( ValidationContext& context ) const
    {
        if ( _baseline._text.empty() || AutomationHotReloadStepsInternal::isPlainRelativePath( _baseline._header ) == false )
        {
            context.addError( "ModuleRebuildVariantTable.Invalid", "the module rebuild _baseline needs a non-empty _text and a relative _header under Intermediate/Generated/ (%#)", _baseline._header );
            return;
        }
        for ( const auto& [name, variant] : _mapVariant )
        {
            if ( variant._text.empty() )
            {
                context.addError( "ModuleRebuildVariantTable.Invalid", "a module rebuild variant needs a non-empty _text (%#)", name );
                return;
            }
            // 되돌리는 글은 기본 글 하나다 — 다른 머리를 덮는 판은 되돌릴 글이 없다.
            if ( variant._header != _baseline._header )
            {
                context.addError( "ModuleRebuildVariantTable.Invalid", "a module rebuild variant _header must be the _baseline header (%#: %#)", name, variant._header );
                return;
            }
        }
    }

    expected<ModuleRebuildVariant> ModuleRebuildVariantTable::find( string_view variantName ) const
    {
        const auto variantIt = _mapVariant.find( variantName );
        if ( variantIt == _mapVariant.end() )
            return unexpected( Error{ Error::Type::NotFound, "the module rebuild variant table has no such variant", variantName } );
        return variantIt->second;
    }

    expected<void> AutomationHotReloadSteps::validateConfigFile( string_view file )
    {
        if ( AutomationHotReloadStepsInternal::isPlainRelativePath( file ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "OverwriteConfig configFile is a relative path under Config/ (no '..', not absolute)", file } );
        if ( PathUtil::hasExtension( file, ".json" ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "OverwriteConfig configFile is a .json config", file } );
        return {};
    }

    SW_AUTOMATION_STEP( reloadOverwriteConfig, "OverwriteConfig", &AutomationHotReloadStepsInternal::runOverwriteConfig, AutomationStepSchema::of<AutomationOverwriteConfigParams>( &AutomationHotReloadStepsInternal::validateOverwriteConfig ),
                        AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( reloadRestoreOverwrites, "RestoreOverwrites", &AutomationHotReloadStepsInternal::runRestoreFiles, AutomationStepSchema::of<AutomationNoParams>(),
                        AutomationStepDesc{}, Simulation );
} // namespace sw

#include "AutomationHotReloadSteps.cpp.gen.inl"
