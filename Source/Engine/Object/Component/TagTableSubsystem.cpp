#include "pch.h"

#include "Engine/Object/Component/TagTableSubsystem.h"

#include "Core/Log/Logger.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Object/Component/TagTable.h"

namespace sw
{
    SubsystemInitResult TagTableSubsystem::initializeSubsystem()
    {
        TagTable          table;
        const string_view path = TagTable::getEngineTablePath();
        if ( table.loadFromAsset( AssetID{ path } ) == false || table.declareAll( path ) == false )
        {
            SW_LOG_ERROR_ID( "TagTable.StartupFailed", "tag table '%#' could not be read - stopping startup", path );
            return SubsystemInitResult::Failed;
        }
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> TagTableSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw

namespace sw
{
    // 태그 표는 엔진 파일이다 - 마운트한 뒤에 읽는다. 태그를 담은 데이터를 읽는 단계(씬 · 카탈로그 · 쿠킹)가 이 뒤에 선다.
    SW_ENGINE_SUBSYSTEM( TagTableSubsystem, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        (void)scope.emplaceSubsystem<TagTableSubsystem>();
    } );
} // namespace sw
